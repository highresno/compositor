// Edit, Image and Layer menu commands: Fill, Copy and Paste, Layer via Copy, loading selections from pixels and masks,
// rotating and flipping the canvas and layers, and merging (SelectionEdits.swift, SelectionClipboard.swift,
// MaskTracing.swift, CanvasRotation.swift, LayerFlip.swift, LayerMerge.swift).

#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "document/LightEffects.h"
#include "document/SubjectRemoval.h"

#include <QPainter>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <cmath>

namespace pe {

// MARK: - Fill

void EditorSession::fillSelection(bool background) {
    if (!canEditPixels()) {
        if (const QString refusal = paintRefusal(); !refusal.isEmpty()) emit paintRefused(refusal);
        return;
    }
    commitTransform();
    finishOpacityEdit();
    const bool mask = isMaskSelected();
    BrushSettings settings;
    settings.color = paletteColor(background);
    if (mask) settings.color = qGray(settings.color.rgb()) >= 128 ? QColor(Qt::white) : QColor(Qt::black);
    const Layer& layer = *activeLayer();
    BrushStroke fill = mask ? BrushStroke::onMask(layer, document_->size(), settings) : BrushStroke(layer, document_->size(), settings);
    if (!fill.isValid()) return;
    if (auto clip = currentSelectionClip()) fill.setSelectionClip(std::move(*clip));
    fill.fillCanvas();
    const QUuid id = layer.id;
    const BrushStroke::Result result = fill.result(layer.mask);
    edit(mask ? QStringLiteral("Fill Mask") : QStringLiteral("Fill"), [&](Document& doc) {
        Layer* target = doc.layer(id);
        if (!target) return;
        if (mask) {
            if (target->mask) target->mask->pixels = result.image;
            return;
        }
        target->image = result.image;
        target->transform = result.transform;
        if (result.grownMask && target->mask) target->mask->pixels = *result.grownMask;
    });
}

// MARK: - Selections from pixels and masks

bool EditorSession::canLoadLayerSelection() const {
    const Layer* layer = activeLayer();
    return canEditSelection() && layer && !layer->isGroup && !layer->image.isNull();
}

bool EditorSession::canLoadMaskSelection() const {
    const Layer* layer = activeLayer();
    return canEditSelection() && layer && layer->mask;
}

void EditorSession::loadLayerSelection(const QUuid& id, SelectionMode mode) {
    const Layer* layer = document_ ? document_->layer(id) : nullptr;
    if (!canEditSelection() || !layer || layer->isGroup || layer->image.isNull()) return;
    // Pixels at least half opaque, ignoring the mask, as in Photoshop.
    const QPainterPath traced = tracePixels(layer->image, true, [](int a) { return a >= 128; });
    if (traced.isEmpty()) return;
    applySelection(layerToDocument(layer->transform, layer->image.size()).map(traced), mode, QStringLiteral("Load Layer Selection"));
}

void EditorSession::loadMaskSelection(const QUuid& id, SelectionMode mode) {
    const Layer* layer = document_ ? document_->layer(id) : nullptr;
    if (!canEditSelection() || !layer || !layer->mask) return;
    const QImage pixels = expandedMaskPixels(*layer);
    const QPainterPath traced = tracePixels(pixels, false, [](int v) { return v < 128; });
    if (traced.isEmpty()) return;
    applySelection(layerToDocument(maskTransform(*layer), pixels.size()).map(traced), mode, QStringLiteral("Load Mask Selection"));
}

bool EditorSession::canSelectSubject() const { return canEditSelection() && document_ && !selectingSubject_; }

void EditorSession::selectSubject(SelectionMode mode) {
    if (!canSelectSubject()) return;
    const QImage shown = flattenDocument(*document_);
    const QUuid documentID = document_->id;
    auto* watcher = new QFutureWatcher<QImage>(this);
    selectingSubject_ = watcher;
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, documentID, mode] {
        watcher->deleteLater();
        selectingSubject_ = nullptr;
        const QImage subject = watcher->result();
        if (document_ && document_->id == documentID && canEditSelection()) {
            // White where the subject is, so its outline is the selection.
            const QPainterPath traced = subject.isNull() ? QPainterPath() : tracePixels(subject, false, [](int v) { return v >= 128; });
            if (traced.isEmpty()) emit paintRefused(SubjectRemoval::noSubjectMessage());
            else applySelection(traced, mode, QStringLiteral("Select Subject"));
        }
        emit subjectSelected();
    });
    watcher->setFuture(QtConcurrent::run([shown] { return SubjectFinder::subject(shown); }));
}

// MARK: - The Magic tool

QImage EditorSession::sampledPixels(SampleLayers sample, const QRect& region) const {
    if (!document_) return {};
    const QRect canvas(QPoint(0, 0), document_->size());
    const QRect area = region.isNull() ? canvas : region.intersected(canvas);
    if (area.isEmpty()) return {};
    const Layer* layer = activeLayer();
    // Without an active layer there is nothing to read below either, so the canvas stands in.
    if (sample == SampleLayers::All || (sample == SampleLayers::CurrentAndBelow && !layer))
        return area == canvas ? flattenDocument(*document_) : flattenDocument(*document_, area);
    if (sample == SampleLayers::CurrentAndBelow) {
        const Document through = documentThrough(*document_, layer->id);
        return area == canvas ? flattenDocument(through) : flattenDocument(through, area);
    }
    QImage pixels(area.size(), QImage::Format_ARGB32_Premultiplied);
    if (pixels.isNull()) return pixels;
    pixels.fill(Qt::transparent);
    if (layer && !layer->isGroup && !layer->image.isNull()) {
        QPainter painter(&pixels);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setTransform(layerToDocument(layer->transform, layer->image.size()) * QTransform::fromTranslate(-area.x(), -area.y()));
        painter.drawImage(QPointF(0, 0), layer->image);
    }
    return pixels;
}

std::optional<QColor> EditorSession::sampledColor(QPoint pixel, SampleLayers sample) const {
    const QImage pixels = sampledPixels(sample, QRect(pixel, QSize(1, 1)));
    if (pixels.isNull() || pixels.size() != QSize(1, 1)) return std::nullopt;
    const QColor color = pixels.pixelColor(0, 0).toRgb();
    if (color.alpha() == 0) return std::nullopt;
    return color;
}

namespace {
// A click's pixel, when it's on the canvas.
std::optional<QPoint> canvasPixel(const Document& document, QPointF point) {
    if (!std::isfinite(point.x()) || !std::isfinite(point.y()) || point.x() < 0 || point.y() < 0 || point.x() >= document.width ||
        point.y() >= document.height)
        return std::nullopt;
    return QPoint(int(std::floor(point.x())), int(std::floor(point.y())));
}
} // namespace

void EditorSession::setWandMode(WandMode mode) {
    if (wandMode_ == mode) return;
    cancelLasso();
    wandMode_ = mode;
    emit wandModeChanged();
    emit selectionDraftChanged();
}

void EditorSession::magicWand(QPointF point, SelectionMode mode) {
    if (!document_ || !canEditSelection() || selectingObject_ || selectionMoveOrigin_) return;
    const auto pixel = canvasPixel(*document_, point);
    if (!pixel) return;
    const TracedOutline traced = MagicWand::select(sampledPixels(wandSettings.sample), *pixel, wandSettings);
    if (!traced.error.isEmpty()) {
        emit paintRefused(traced.error);
        return;
    }
    if (traced.path.isEmpty()) {
        // Nothing matched: New clears the selection, as a lasso click enclosing nothing does.
        if (mode == SelectionMode::Replace) deselect();
        return;
    }
    applySelection(traced.path, mode, QStringLiteral("Magic Wand"));
}

void EditorSession::selectObject(QPointF point, SelectionMode mode) {
    if (!document_ || !canEditSelection() || selectingObject_ || selectionMoveOrigin_) return;
    const auto pixel = canvasPixel(*document_, point);
    if (!pixel) return;
    const QImage sample = sampledPixels(objectSelectionSettings.sample);
    const QUuid documentID = document_->id;
    const int offset = std::clamp(objectSelectionSettings.edgeOffset, -10, 10);
    const bool smooth = selectionAntialiased;
    auto* watcher = new QFutureWatcher<TracedOutline>(this);
    selectingObject_ = watcher;
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, documentID, mode] {
        watcher->deleteLater();
        selectingObject_ = nullptr;
        const TracedOutline traced = watcher->result();
        if (document_ && document_->id == documentID && canEditSelection()) {
            if (!traced.error.isEmpty()) emit paintRefused(traced.error);
            else if (!traced.path.isEmpty()) applySelection(traced.path, mode, QStringLiteral("Object Selection"));
            else if (mode == SelectionMode::Replace) deselect();
        }
        emit objectSelected();
    });
    const QPoint seed = *pixel;
    watcher->setFuture(QtConcurrent::run([sample, seed, offset, smooth] {
        return ObjectSelection::select(sample, SubjectFinder::subject(sample), seed, offset, smooth);
    }));
}

// MARK: - Rotating and flipping

namespace {

LayerTransform quarterTurned(LayerTransform t, bool clockwise, QSizeF canvas) {
    const QPointF center = t.center();
    const QPointF middle = clockwise ? QPointF(canvas.height() - center.y(), center.x()) : QPointF(center.y(), canvas.width() - center.x());
    t.origin = middle - QPointF(t.size.width() / 2, t.size.height() / 2);
    t.rotation = std::fmod(t.rotation + (clockwise ? 90 : -90), 360.0);
    return t;
}

LayerTransform mirrored(LayerTransform t, bool horizontally, double axis) {
    const QPointF center = t.center();
    if (horizontally) {
        t.flipX = !t.flipX;
        t.origin.setX(2 * axis - center.x() - t.size.width() / 2);
    } else {
        t.flipY = !t.flipY;
        t.origin.setY(2 * axis - center.y() - t.size.height() / 2);
    }
    t.rotation = t.rotation == 0 ? 0 : -t.rotation;
    return t;
}

} // namespace

void EditorSession::rotateCanvas(bool clockwise) {
    commitTransform();
    if (!document_ || !canEditLayers()) return;
    finishOpacityEdit();
    const QSizeF canvas(document_->width, document_->height);
    edit(clockwise ? QStringLiteral("Rotate Canvas 90° Clockwise") : QStringLiteral("Rotate Canvas 90° Counterclockwise"), [&](Document& doc) {
        for (Layer& layer : doc.layers) {
            layer.transform = quarterTurned(layer.transform, clockwise, canvas);
            if (layer.mask && layer.mask->placement) layer.mask->placement = quarterTurned(*layer.mask->placement, clockwise, canvas);
        }
        for (Guide& guide : doc.guides) {
            // A vertical guide becomes horizontal and the other way round, on the same content.
            const bool vertical = guide.axis == Qt::Vertical;
            if (vertical && !clockwise) guide.position = canvas.width() - guide.position;
            if (!vertical && clockwise) guide.position = canvas.height() - guide.position;
            guide.axis = vertical ? Qt::Horizontal : Qt::Vertical;
        }
        if (doc.selection) {
            const QTransform turn = clockwise ? QTransform(0, 1, -1, 0, canvas.height(), 0) : QTransform(0, -1, 1, 0, 0, canvas.width());
            doc.selection->path = turn.map(doc.selection->path);
        }
        std::swap(doc.width, doc.height);
    });
}

void EditorSession::flipCanvas(bool horizontally) {
    commitTransform();
    if (!document_ || !canEditLayers()) return;
    finishOpacityEdit();
    const double axis = horizontally ? document_->width / 2.0 : document_->height / 2.0;
    edit(horizontally ? QStringLiteral("Flip Canvas Horizontal") : QStringLiteral("Flip Canvas Vertical"), [&](Document& doc) {
        for (Layer& layer : doc.layers) {
            layer.transform = mirrored(layer.transform, horizontally, axis);
            if (layer.mask && layer.mask->placement) layer.mask->placement = mirrored(*layer.mask->placement, horizontally, axis);
        }
        for (Guide& guide : doc.guides)
            if ((guide.axis == Qt::Vertical) == horizontally) guide.position = 2 * axis - guide.position;
        if (doc.selection) {
            const QTransform mirror = horizontally ? QTransform(-1, 0, 0, 1, doc.width, 0) : QTransform(1, 0, 0, -1, 0, doc.height);
            doc.selection->path = mirror.map(doc.selection->path);
        }
    });
}

void EditorSession::flipLayers(bool horizontally) {
    commitTransform();
    if (!document_ || !canTransform()) return;
    QList<QUuid> members;
    double axis = 0;
    if (transformsAsGroup()) {
        const auto box = groupTransformBox();
        if (!box) return;
        members = groupTransformMembers();
        axis = horizontally ? box->center().x() : box->center().y();
    } else {
        const Layer* layer = activeLayer();
        if (!layer) return;
        members = {layer->id};
        axis = horizontally ? layer->transform.center().x() : layer->transform.center().y();
    }
    if (members.isEmpty()) return;
    finishOpacityEdit();
    edit(horizontally ? QStringLiteral("Flip Horizontal") : QStringLiteral("Flip Vertical"), [&](Document& doc) {
        for (Layer& layer : doc.layers)
            if (members.contains(layer.id)) moveLayer(layer, mirrored(layer.transform, horizontally, axis));
    });
}

// MARK: - Merge

namespace {

struct MergePlan {
    QList<QUuid> ids; // In stacking order.
    QSet<QUuid> removed;
    QString name;
    QUuid parent;
    QUuid anchor;
    QString action;
};

std::optional<MergePlan> planMerge(const Document& doc, const Layer* active, const QSet<QUuid>& selected) {
    if (!active) return std::nullopt;
    const QList<Layer>& layers = doc.layers;
    if (selected.size() > 1) {
        QSet<QUuid> picked = selected;
        for (const QUuid& id : selected) picked.unite(doc.descendantIDs(id));
        MergePlan plan;
        const Layer* top = nullptr;
        bool pixels = false;
        for (const Layer& layer : layers) {
            if (!picked.contains(layer.id)) continue;
            plan.ids.append(layer.id);
            pixels = pixels || !layer.isGroup;
            if (selected.contains(layer.id)) top = &layer;
        }
        if (!pixels || !top) return std::nullopt;
        plan.removed = picked;
        plan.name = top->name;
        plan.parent = top->parentID;
        plan.anchor = top->id;
        plan.action = QStringLiteral("Merge Layers");
        return plan;
    }
    if (active->isGroup) {
        const QSet<QUuid> inside = doc.descendantIDs(active->id);
        MergePlan plan;
        bool pixels = false;
        for (const Layer& layer : layers) {
            if (!inside.contains(layer.id) && layer.id != active->id) continue;
            plan.ids.append(layer.id);
            pixels = pixels || (!layer.isGroup && inside.contains(layer.id));
        }
        if (!pixels) return std::nullopt;
        plan.removed = QSet<QUuid>(plan.ids.begin(), plan.ids.end());
        plan.name = active->name;
        plan.parent = active->parentID;
        plan.anchor = active->id;
        plan.action = QStringLiteral("Merge Group");
        return plan;
    }
    const int index = doc.indexOf(active->id);
    for (int i = index - 1; i >= 0; --i) {
        if (layers[i].parentID != active->parentID) continue;
        if (layers[i].isGroup) return std::nullopt;
        MergePlan plan;
        plan.ids = {layers[i].id, active->id};
        plan.removed = {layers[i].id, active->id};
        plan.name = layers[i].name;
        plan.parent = active->parentID;
        plan.anchor = active->id;
        plan.action = QStringLiteral("Merge Down");
        return plan;
    }
    return std::nullopt;
}

} // namespace

bool EditorSession::canMergeLayers() const {
    return document_ && canEditLayers() && planMerge(*document_, activeLayer(), selectedLayerIDs()).has_value();
}

QString EditorSession::mergeTitle() const {
    const auto plan = document_ ? planMerge(*document_, activeLayer(), selectedLayerIDs()) : std::nullopt;
    return plan ? plan->action : QStringLiteral("Merge Down");
}

void EditorSession::mergeLayers() {
    commitTransform();
    if (!document_ || !canEditLayers()) return;
    const auto plan = planMerge(*document_, activeLayer(), selectedLayerIDs());
    if (!plan) return;
    // Only the merged layers, cut loose from anything outside the merge, composited as the canvas shows them.
    Document subset = *document_;
    subset.selection.reset();
    subset.layers.clear();
    const QSet<QUuid> kept(plan->ids.begin(), plan->ids.end());
    for (const Layer& layer : document_->layers) {
        if (!kept.contains(layer.id)) continue;
        Layer copy = layer;
        if (!copy.parentID.isNull() && !kept.contains(copy.parentID)) copy.parentID = QUuid();
        if (!copy.maskSourceID.isNull() && !kept.contains(copy.maskSourceID)) copy.maskSourceID = QUuid();
        subset.layers.append(copy);
    }
    // Any 16-bit layer among them keeps the result at 16 bits.
    const QImage full = hasDeepLayers(subset) ? flattenDocumentDeep(subset) : flattenDocument(subset);
    const QRect bounds = opaqueBounds(full);
    Layer merged;
    merged.id = QUuid::createUuid();
    merged.name = plan->name;
    merged.parentID = plan->parent;
    if (bounds.isEmpty()) {
        merged.transform.size = QSizeF(document_->width, document_->height);
    } else {
        merged.image = full.copy(bounds);
        merged.transform.origin = bounds.topLeft();
        merged.transform.size = bounds.size();
    }
    finishOpacityEdit();
    edit(plan->action, [&](Document& doc) {
        const int slot = doc.indexOf(plan->anchor);
        int removedBelow = 0;
        for (int i = 0; i < slot; ++i)
            if (plan->removed.contains(doc.layers[i].id)) ++removedBelow;
        QList<Layer> next;
        for (const Layer& layer : doc.layers)
            if (!plan->removed.contains(layer.id)) next.append(layer);
        // Layers clipped to anything that was merged now clip to the result.
        for (Layer& layer : next)
            if (plan->removed.contains(layer.maskSourceID)) layer.maskSourceID = merged.id;
        next.insert(std::clamp(slot - removedBelow, 0, int(next.size())), merged);
        doc.layers = next;
        doc.activeLayerID = merged.id;
    });
    selectLayers({merged.id}, merged.id);
}

// MARK: - Copy and Paste

bool EditorSession::canCopyPixels() const {
    const Layer* layer = activeLayer();
    if (!canEditLayers() || !layer || (layer->isGroup && !isMaskSelected())) return false;
    if (document_->selection && document_->selection->isEmpty()) return false;
    return isMaskSelected() ? layer->mask.has_value() : !layer->image.isNull();
}

bool EditorSession::canCopyMerged() const {
    if (!canEditLayers() || (document_->selection && document_->selection->isEmpty())) return false;
    return std::any_of(document_->layers.begin(), document_->layers.end(), [](const Layer& l) { return !l.image.isNull(); });
}

bool EditorSession::canCopyLayer() const {
    return canEditLayers() && activeLayer() && !document_->selection && !isMaskSelected();
}

namespace {

// Whole-pixel bounds of what Copy takes: the selection, or the whole canvas without one. Path operations leave float
// noise (59.9999999), so the rounding allows for it.
QRect copyRegion(const Document& doc) {
    const QRectF canvas(0, 0, doc.width, doc.height);
    const QRectF bounds = doc.selection ? doc.selection->coverageBounds() : canvas;
    const double tolerance = 0.001;
    const double minX = std::floor(bounds.left() + tolerance), minY = std::floor(bounds.top() + tolerance);
    const QRectF region = QRectF(minX, minY, std::ceil(bounds.right() - tolerance) - minX, std::ceil(bounds.bottom() - tolerance) - minY)
                              .intersected(canvas);
    if (region.width() < 1 || region.height() < 1) return {};
    return region.toRect();
}

// `image` (region-sized) with everything outside the selection taken away, its soft edge kept.
void clipToSelection(QImage& image, QPoint origin, const std::optional<SelectionClip>& clip) {
    if (!clip) return;
    for (int y = 0; y < image.height(); ++y) {
        QRgb* row = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const double c = clip->at(origin.x() + x, origin.y() + y);
            if (c >= 1) continue;
            const QRgb p = row[x];
            row[x] = qRgba(int(std::lround(qRed(p) * c)), int(std::lround(qGreen(p) * c)), int(std::lround(qBlue(p) * c)),
                           int(std::lround(qAlpha(p) * c)));
        }
    }
}

} // namespace

std::optional<EditorSession::PixelClipboard> EditorSession::renderSelectedPixels() const {
    if (!canCopyPixels()) return std::nullopt;
    const QRect region = copyRegion(*document_);
    if (region.isEmpty()) return std::nullopt;
    const Layer& layer = *activeLayer();
    QImage image(region.size(), QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) return std::nullopt;
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.translate(-region.topLeft());
        if (isMaskSelected()) {
            // The mask as opaque gray; around it, the color its edge carries on with.
            const QImage pixels = layer.mask->pixels.convertToFormat(QImage::Format_Grayscale8);
            const int edge = pixels.size() == QSize(1, 1) ? qGray(pixels.pixel(0, 0)) : 0;
            painter.fillRect(region, QColor(edge, edge, edge));
            painter.setTransform(layerToDocument(maskTransform(layer), pixels.size()), true);
            painter.drawImage(QPointF(0, 0), pixels.convertToFormat(QImage::Format_RGB32));
        } else {
            painter.setTransform(layerToDocument(layer.transform, layer.image.size()), true);
            painter.drawImage(QPointF(0, 0), layer.image);
        }
    }
    clipToSelection(image, region.topLeft(), currentSelectionClip());
    return PixelClipboard{image, region.topLeft()};
}

std::optional<EditorSession::PixelClipboard> EditorSession::renderMergedPixels() const {
    if (!canCopyMerged()) return std::nullopt;
    const QRect region = copyRegion(*document_);
    if (region.isEmpty()) return std::nullopt;
    QImage image = flattenDocument(*document_, region).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (image.size() != region.size()) return std::nullopt;
    clipToSelection(image, region.topLeft(), currentSelectionClip());
    return PixelClipboard{image, region.topLeft()};
}

QList<QUuid> EditorSession::wholeLayerIDs() const {
    QList<QUuid> ids;
    if (!document_) return ids;
    const QSet<QUuid> selected = selectedLayerIDs();
    QSet<QUuid> nested;
    for (const QUuid& id : selected) nested.unite(document_->descendantIDs(id));
    for (const Layer& layer : document_->layers)
        if (selected.contains(layer.id) && !nested.contains(layer.id)) ids.append(layer.id);
    return ids;
}

std::optional<QImage> EditorSession::copySelection() {
    if (canCopyPixels()) {
        auto copied = renderSelectedPixels();
        if (!copied) return std::nullopt;
        pixelClipboard_ = copied;
        if (canCopyLayer()) copyLayersWhole(wholeLayerIDs());
        else layerClipboard().reset();
        // Without a selection the layer is copied whole as well: Paste brings back the layer, other apps get pixels.
        return copied->image;
    }
    if (!canCopyLayer()) return std::nullopt;
    pixelClipboard_.reset();
    copyLayersWhole(wholeLayerIDs());
    return QImage();
}

std::optional<QImage> EditorSession::copyMergedSelection() {
    auto copied = renderMergedPixels();
    if (!copied) return std::nullopt;
    pixelClipboard_ = copied;
    layerClipboard().reset();
    return copied->image;
}

std::optional<QImage> EditorSession::cutSelection() {
    if (!selection() || !canCopyPixels()) return std::nullopt;
    auto copied = copySelection();
    clearSelectedPixels();
    return copied;
}

void EditorSession::forgetCopy() {
    pixelClipboard_.reset();
    layerClipboard().reset();
}

std::optional<EditorSession::CopiedLayers>& EditorSession::layerClipboard() {
    static std::optional<CopiedLayers> clipboard;
    return clipboard;
}

// Layers (folders with all they hold) from another project, as one step here (ProjectWorkspace.copyLayers): on top,
// keeping where they sit relative to each other, centered on the canvas. With no canvas here yet, one is made the size
// of the pixels dragged in.
void EditorSession::receiveLayers(const EditorSession& source, const QList<QUuid>& ids) {
    if (!source.document_ || &source == this || ids.isEmpty()) return;
    const Document& from = *source.document_;
    QSet<QUuid> included;
    for (const QUuid& id : ids) {
        included.insert(id);
        included.unite(from.descendantIDs(id));
    }
    QList<Layer> copied;
    qint64 added = 0;
    for (const Layer& layer : from.layers)
        if (included.contains(layer.id)) {
            copied.append(layer);
            added += qint64(layer.image.width()) * layer.image.height();
        }
    if (copied.isEmpty()) return;
    if ((document_ ? document_->layers.size() : 0) + copied.size() > DocumentLimits::maxLayers) return;
    if (added > DocumentLimits::remainingPixels(document_ ? &*document_ : nullptr)) {
        emit paintRefused(tr("The copied layers exceed this project\u2019s %1-megapixel limit.")
                              .arg(DocumentLimits::documentPixelBudget() / 1'000'000));
        return;
    }
    // A new canvas fits what's drawn (layers with pixels or text of their own), turned as it's shown.
    std::optional<QRectF> drawn;
    QList<QRectF> pictured;
    for (const Layer& layer : copied) {
        if (layer.isGroup) continue;
        const QRectF box = TransformMath::bounds(layer.transform);
        pictured.append(QRectF(layer.transform.origin, layer.transform.size));
        if (!layer.hasAdjustment() && (!layer.image.isNull() || layer.hasText())) drawn = drawn ? drawn->united(box) : box;
    }
    const bool fresh = !document_;
    std::optional<QRect> fitted;
    if (fresh && drawn) fitted = drawn->toAlignedRect();
    const QSize size = document_ ? QSize(document_->width, document_->height)
                       : fitted ? QSize(std::min(fitted->width(), DocumentLimits::maxSide), std::min(fitted->height(), DocumentLimits::maxSide))
                                : QSize(from.width, from.height);
    QPointF anchor;
    if (fitted) anchor = QRectF(*fitted).center();
    else if (ids.size() == 1 || pictured.isEmpty()) {
        anchor = QPointF(from.width / 2.0, from.height / 2.0);
        for (const Layer& layer : copied)
            if (layer.id == ids.first()) anchor = layer.transform.center();
    } else {
        QRectF all = pictured.first();
        for (const QRectF& box : pictured) all = all.united(box);
        anchor = all.center();
    }
    const QPointF shift = QPointF(size.width() / 2.0, size.height() / 2.0) - anchor;

    QHash<QUuid, QUuid> mapping;
    for (const Layer& layer : copied) mapping.insert(layer.id, QUuid::createUuid());
    QList<Layer> layers;
    for (Layer layer : copied) {
        layer.id = mapping.value(layer.id);
        layer.parentID = mapping.value(layer.parentID);
        // Clipped to a layer left behind: it stands on its own here.
        layer.maskSourceID = mapping.value(layer.maskSourceID);
        layer.transform.origin += shift;
        if (layer.mask && layer.mask->placement) layer.mask->placement->origin += shift;
        layers.append(std::move(layer));
    }
    QSet<QUuid> selected;
    for (const QUuid& id : ids) selected.insert(mapping.value(id));
    const QUuid active = mapping.value(ids.first());

    if (fresh) {
        Document doc;
        doc.width = size.width();
        doc.height = size.height();
        doc.resolution = from.resolution;
        doc.layers = layers;
        doc.activeLayerID = active;
        releaseDetachedClipping(doc.layers);
        resetEditing();
        collapsed_.clear();
        document_ = std::move(doc);
        history_ = History();
        savedPosition_ = -1; // New and unsaved.
        filePath_.clear();
        emit fileChanged();
        emit documentChanged();
    } else {
        commitTransform();
        finishOpacityEdit();
        edit(tr("Copy Layers from Project"), [&](Document& doc) {
            doc.layers.append(layers);
            doc.activeLayerID = active;
            releaseDetachedClipping(doc.layers);
        });
    }
    selectLayers(selected, active);
}

void EditorSession::copyLayersWhole(const QList<QUuid>& ids) {
    if (!document_ || ids.isEmpty()) {
        layerClipboard().reset();
        return;
    }
    QSet<QUuid> included;
    for (const QUuid& id : ids) {
        included.insert(id);
        included.unite(document_->descendantIDs(id));
    }
    CopiedLayers copied{document_->id, ids, {}};
    for (const Layer& layer : document_->layers)
        if (included.contains(layer.id)) copied.layers.append(layer);
    layerClipboard() = std::move(copied);
}

// Layers copied in another project: new ones, above the active layer (in its folder), keeping their own folders and
// clipping among themselves.
void EditorSession::pasteLayers(const CopiedLayers& copied) {
    if (copied.layers.isEmpty() || document_->layers.size() + copied.layers.size() > DocumentLimits::maxLayers) return;
    commitTransform();
    finishOpacityEdit();
    QHash<QUuid, QUuid> mapping;
    for (const Layer& layer : copied.layers) mapping.insert(layer.id, QUuid::createUuid());
    QList<QUuid> roots;
    for (const QUuid& id : copied.roots)
        if (mapping.contains(id)) roots.append(mapping.value(id));
    edit(QStringLiteral("Paste"), [&](Document& doc) {
        const Layer* active = doc.layer(doc.activeLayerID);
        const QUuid parent = active ? (active->isGroup ? active->id : active->parentID) : QUuid();
        int index = std::clamp(newLayerIndex(doc), 0, int(doc.layers.size()));
        for (Layer layer : copied.layers) {
            const QUuid oldID = layer.id;
            layer.id = mapping.value(oldID);
            layer.parentID = mapping.contains(layer.parentID) ? mapping.value(layer.parentID) : parent;
            layer.maskSourceID = mapping.value(layer.maskSourceID);
            doc.layers.insert(index++, layer);
        }
        if (!roots.isEmpty()) {
            adoptClipping(roots.first(), doc.layers);
            doc.activeLayerID = roots.last();
        }
        releaseDetachedClipping(doc.layers);
    });
    if (!roots.isEmpty()) selectLayers(QSet<QUuid>(roots.begin(), roots.end()), roots.last());
}

void EditorSession::addPixelLayer(const QImage& image, QPoint origin, const QString& label, bool besideFolder) {
    if (!document_ || image.isNull() || document_->layers.size() >= DocumentLimits::maxLayers) return;
    commitTransform();
    finishOpacityEdit();
    Layer layer;
    layer.id = QUuid::createUuid();
    layer.name = nextLayerName();
    layer.image = image.convertToFormat(image.depth() > 32 ? QImage::Format_RGBA64_Premultiplied : QImage::Format_ARGB32_Premultiplied);
    layer.transform.origin = origin;
    layer.transform.size = QSizeF(image.size());
    edit(label, [&](Document& doc) {
        const Layer* active = doc.layer(doc.activeLayerID);
        int index = newLayerIndex(doc);
        if (active && active->isGroup && besideFolder) {
            // With a folder selected, just above the folder rather than inside it.
            layer.parentID = active->parentID;
            index = doc.indexOf(active->id) + 1;
        } else if (active) {
            layer.parentID = active->isGroup ? active->id : active->parentID;
        }
        doc.layers.insert(std::clamp(index, 0, int(doc.layers.size())), layer);
        adoptClipping(layer.id, doc.layers);
        doc.activeLayerID = layer.id;
    });
    selectLayers({layer.id}, layer.id);
}

void EditorSession::paste() {
    if (!document_ || !canEditLayers()) return;
    if (const auto& copied = layerClipboard()) {
        if (copied->documentID == document_->id) {
            QList<QUuid> present;
            for (const QUuid& id : copied->roots)
                if (document_->layer(id)) present.append(id);
            if (!present.isEmpty()) {
                duplicateLayers(present, QStringLiteral("Paste"));
                return;
            }
        }
        // From another project, or deleted here since: the copies as they were.
        const CopiedLayers layers = *copied;
        pasteLayers(layers);
        return;
    }
    if (pixelClipboard_) addPixelLayer(pixelClipboard_->image, pixelClipboard_->origin, QStringLiteral("Paste"), true);
}

void EditorSession::pasteImage(const QImage& image) {
    if (!document_ || image.isNull() || image.width() > DocumentLimits::maxSide || image.height() > DocumentLimits::maxSide) return;
    const QPoint origin(int(std::floor((document_->width - image.width()) / 2.0)), int(std::floor((document_->height - image.height()) / 2.0)));
    addPixelLayer(image, origin, QStringLiteral("Paste"), true);
}

void EditorSession::layerViaCopy() {
    const Layer* layer = activeLayer();
    if (!canEditLayers() || !layer || (document_->selection && document_->selection->isEmpty())) return;
    // Without a selection it duplicates, folders included; with one it copies pixels, which a folder has none of.
    if (!document_->selection) {
        duplicateLayers(wholeLayerIDs());
        return;
    }
    if (layer->isGroup && !isMaskSelected()) return;
    if (const auto copied = renderSelectedPixels()) addPixelLayer(copied->image, copied->origin, QStringLiteral("Layer via Copy"), false);
}

} // namespace pe
