#include "document/Distort.h"
#include "document/EditorSession.h"
#include "document/Flatten.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

// Ctrl+T with a selection: the selected pixels float on a temporary layer, edited with the normal transform handles,
// then merge back into their layer. The whole thing is one "Transform Selection" undo step; Escape restores the
// document exactly (FloatingSelection.swift, from Compositor, MIT).
namespace pe {

namespace {

struct Merged {
    QImage image;
    LayerTransform transform;
    std::optional<LayerMask> mask;
};

// Draws `pixels` (placed by `placement`) onto `source`'s own pixel grid, growing the layer where they now reach past
// it. A mask on the layer's grid grows with it, white, so the new area shows.
std::optional<Merged> mergeInto(const QImage& pixels, const LayerTransform& placement, const Layer& source) {
    if (source.image.isNull() || pixels.isNull() || !placement.isValid() || !source.transform.isValid()) return std::nullopt;
    const QSize size = source.image.size();
    const QTransform toDocument = layerToDocument(source.transform, size);
    bool invertible = false;
    const QTransform toPixels = toDocument.inverted(&invertible);
    if (!invertible) return std::nullopt;
    const QTransform floatingToPixels = layerToDocument(placement, pixels.size()) * toPixels;
    const QRect original(QPoint(0, 0), size);
    const QRect extent = original.united(floatingToPixels.mapRect(QRectF(QPointF(0, 0), QSizeF(pixels.size()))).toAlignedRect());
    if (extent.width() > DocumentLimits::maxSide || extent.height() > DocumentLimits::maxSide ||
        qint64(extent.width()) * extent.height() > DocumentLimits::maxSurfacePixels)
        return std::nullopt;
    const bool deep = source.image.depth() > 32 || pixels.depth() > 32;
    QImage merged(extent.size(), deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_ARGB32_Premultiplied);
    if (merged.isNull()) return std::nullopt;
    merged.fill(Qt::transparent);
    {
        QPainter painter(&merged);
        painter.drawImage(-extent.topLeft(), source.image);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setTransform(floatingToPixels * QTransform::fromTranslate(-extent.x(), -extent.y()));
        painter.drawImage(QPointF(0, 0), pixels);
    }
    Merged result{merged, source.transform, source.mask};
    // The grown grid where the old one sat, as a brush stroke places it.
    result.transform.size = QSizeF(extent.width() * source.transform.size.width() / size.width(),
                                   extent.height() * source.transform.size.height() / size.height());
    const QPointF center = toDocument.map(QRectF(extent).center());
    result.transform.origin = center - QPointF(result.transform.size.width() / 2, result.transform.size.height() / 2);
    if (result.mask && !result.mask->placement && result.mask->pixels.size() == size && extent != original) {
        QImage grown(extent.size(), QImage::Format_Grayscale8);
        grown.fill(Qt::white);
        QPainter painter(&grown);
        painter.drawImage(-extent.topLeft(), result.mask->pixels);
        painter.end();
        result.mask->pixels = grown;
    }
    return result;
}

QPainterPath mapped(const QPainterPath& path, const std::function<QPointF(QPointF)>& map) {
    QPainterPath result;
    result.setFillRule(path.fillRule());
    for (const QPolygonF& polygon : path.toFillPolygons()) {
        QPolygonF moved;
        moved.reserve(polygon.size());
        for (const QPointF& point : polygon) moved.append(map(point));
        result.addPolygon(moved);
        result.closeSubpath();
    }
    return result;
}

} // namespace

bool EditorSession::canTransformSelection() const {
    if (!document_ || transform_ || !canEditPixels() || isMaskSelected() || !document_->selection || document_->selection->isEmpty())
        return false;
    const Layer* layer = activeLayer();
    return layer && !layer->image.isNull() && !layer->isGroup && !layer->hasAdjustment();
}

void EditorSession::transformCommand() {
    if (canTransformSelection()) beginSelectionTransform();
    else beginTransform();
}

bool EditorSession::beginSelectionTransform() {
    if (!canTransformSelection()) return false;
    const Layer* source = activeLayer();
    const auto lifted = renderSelectedPixels();
    if (!lifted || lifted->image.isNull()) return false;
    const auto cleared = withoutSelectedPixels(*source);
    if (!cleared) return false;
    finishOpacityEdit();
    TransformEdit::Floating floating{source->id, std::make_shared<const Document>(*document_), selectedLayerIDs(), {}, lifted->image.size()};
    Layer layer;
    layer.id = QUuid::createUuid();
    layer.name = QStringLiteral("Floating Selection");
    layer.parentID = source->parentID;
    layer.opacity = source->opacity;
    layer.blendMode = source->blendMode;
    layer.image = lifted->image.convertToFormat(lifted->image.depth() > 32 ? QImage::Format_RGBA64_Premultiplied
                                                                           : QImage::Format_ARGB32_Premultiplied);
    layer.transform.origin = lifted->origin;
    layer.transform.size = QSizeF(lifted->image.size());
    floating.original = layer.transform;
    // Outer step: closed by commitTransform (merge) or cancelTransform (restore).
    beginEdit(QStringLiteral("Transform Selection"));
    edit(QStringLiteral("Transform Selection"), [&](Document& doc) {
        const int index = doc.indexOf(floating.sourceID);
        if (index < 0) return;
        doc.layers[index] = *cleared;
        doc.layers.insert(index + 1, layer);
        doc.activeLayerID = layer.id;
    });
    selectLayers({layer.id}, layer.id);
    TransformEdit edit;
    edit.layerID = layer.id;
    edit.draft = layer.transform;
    edit.persistent = true;
    edit.floating = std::move(floating);
    transform_ = std::move(edit);
    emit canvasPreviewChanged();
    emit overlayChanged();
    return true;
}

// Composites the transformed pixels back into their layer, moves the selection with them, and closes the step.
void EditorSession::mergeFloating(const TransformEdit& edit) {
    const TransformEdit::Floating& floating = *edit.floating;
    const auto restore = [&] {
        this->edit(QStringLiteral("Transform Selection"), [&](Document& doc) { doc = *floating.before; });
        selectLayers(floating.beforeSelected, floating.before->activeLayerID);
    };
    const Layer* lifted = document_ ? document_->layer(edit.layerID) : nullptr;
    const Layer* source = document_ ? document_->layer(floating.sourceID) : nullptr;
    const bool unchanged = !edit.corners && samePlacement(edit.draft, floating.original);
    if (unchanged || !lifted || !source || !edit.draft.isValid()) {
        restore();
        endEdit();
        return;
    }
    QImage pixels = lifted->image;
    LayerTransform placement = edit.draft;
    // A distorted selection is warped into its new shape first, then merged like any other.
    if (edit.corners) {
        const auto warped = DistortWarp::warp(pixels, edit.draft, *edit.corners, false);
        if (!warped) {
            restore();
            endEdit();
            return;
        }
        pixels = warped->image;
        placement = warped->transform;
    }
    const auto merged = mergeInto(pixels, placement, *source);
    if (!merged) {
        restore();
        endEdit();
        return;
    }
    std::optional<Selection> moved = document_->selection;
    if (moved) {
        const QTransform from = layerToDocument(floating.original, floating.pixelSize).inverted();
        if (edit.corners) {
            const auto toShape = DistortWarp::homography(*edit.corners);
            const QSizeF size(floating.pixelSize);
            moved->path = mapped(moved->path, [&](QPointF point) {
                const QPointF pixel = from.map(point);
                return toShape(QPointF(pixel.x() / size.width(), pixel.y() / size.height()));
            });
        } else {
            moved->path = (from * layerToDocument(edit.draft, floating.pixelSize)).map(moved->path);
        }
    }
    const QUuid sourceID = floating.sourceID;
    this->edit(QStringLiteral("Transform Selection"), [&](Document& doc) {
        doc.layers.removeIf([&](const Layer& layer) { return layer.id == edit.layerID; });
        if (Layer* target = doc.layer(sourceID)) {
            target->image = merged->image;
            target->transform = merged->transform;
            target->mask = merged->mask;
        }
        doc.selection = moved;
        doc.activeLayerID = sourceID;
    });
    selectLayers({sourceID}, sourceID);
    endEdit();
}

} // namespace pe
