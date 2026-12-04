// Selections on the session: the Marquee and Lasso outlines, Select menu commands, moving the outline, and edits
// limited to it (Selection.swift, SelectionEdits.swift).

#include "document/EditorSession.h"
#include "document/Flatten.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace pe {

const std::optional<Selection>& EditorSession::selection() const {
    static const std::optional<Selection> none;
    return document_ ? document_->selection : none;
}

std::optional<SelectionClip> EditorSession::currentSelectionClip() const {
    if (!document_ || !document_->selection) return std::nullopt;
    return selectionClip(*document_->selection, document_->size());
}

// MARK: Drawing an outline

void EditorSession::beginLasso(QPointF point, SelectionMode mode, OutlineKind kind) {
    if (!canEditSelection() || selectionMoveOrigin_ || !std::isfinite(point.x()) || !std::isfinite(point.y())) return;
    LassoDraft draft;
    draft.mode = mode;
    draft.kind = kind;
    if (kind == OutlineKind::Rectangle || kind == OutlineKind::Ellipse) {
        const QPointF anchor(std::round(point.x()), std::round(point.y()));
        draft.anchor = anchor;
        draft.points = {anchor};
    } else {
        draft.points = {point};
    }
    lassoDraft_ = draft;
    emit selectionDraftChanged();
}

void EditorSession::dragMarquee(QPointF point, bool square, bool fromCenter) {
    if (!lassoDraft_ || !lassoDraft_->anchor || !std::isfinite(point.x()) || !std::isfinite(point.y())) return;
    const QRectF r = dragBox(*lassoDraft_->anchor, point, square, fromCenter);
    lassoDraft_->points = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
    emit selectionDraftChanged();
}

void EditorSession::moveMarqueeAnchor(QPointF anchor) {
    if (!lassoDraft_ || !lassoDraft_->anchor || !std::isfinite(anchor.x()) || !std::isfinite(anchor.y())) return;
    lassoDraft_->anchor = anchor;
}

void EditorSession::extendLasso(QPointF point) {
    if (!lassoDraft_ || !std::isfinite(point.x()) || !std::isfinite(point.y())) return;
    if (!lassoDraft_->points.isEmpty()) {
        const QPointF last = lassoDraft_->points.last();
        if (std::hypot(point.x() - last.x(), point.y() - last.y()) < 0.25) return;
    }
    lassoDraft_->points.append(point);
    emit selectionDraftChanged();
}

void EditorSession::moveLassoCursor(std::optional<QPointF> point) {
    if (!lassoDraft_) return;
    lassoDraft_->cursor = point;
    emit selectionDraftChanged();
}

void EditorSession::removeLastLassoPoint() {
    if (!lassoDraft_) return;
    lassoDraft_->points.removeLast();
    if (lassoDraft_->points.isEmpty()) lassoDraft_.reset();
    emit selectionDraftChanged();
}

void EditorSession::cancelLasso() {
    if (!lassoDraft_) return;
    lassoDraft_.reset();
    emit selectionDraftChanged();
}

void EditorSession::finishLasso() {
    if (!lassoDraft_) return;
    const LassoDraft draft = *lassoDraft_;
    lassoDraft_.reset();
    emit selectionDraftChanged();
    QPainterPath outline;
    if (draft.kind == OutlineKind::Ellipse && draft.points.size() == 4) {
        // The drag's box, whole pixels like a rectangle; the oval fills it.
        double minX = draft.points[0].x(), maxX = minX, minY = draft.points[0].y(), maxY = minY;
        for (const QPointF& p : draft.points) {
            minX = std::min(minX, p.x()); maxX = std::max(maxX, p.x());
            minY = std::min(minY, p.y()); maxY = std::max(maxY, p.y());
        }
        outline.addEllipse(QRectF(minX, minY, maxX - minX, maxY - minY));
    } else if (!draft.points.isEmpty()) {
        outline.moveTo(draft.points.first());
        for (qsizetype i = 1; i < draft.points.size(); ++i) outline.lineTo(draft.points[i]);
        outline.closeSubpath();
    }
    const QRectF bounds = outline.boundingRect();
    if ((draft.points.size() < 3 && draft.kind != OutlineKind::Ellipse) || bounds.width() <= 0 || bounds.height() <= 0) {
        if (draft.mode == SelectionMode::Replace) deselect();
        return;
    }
    const QString name = draft.kind == OutlineKind::Freehand    ? QStringLiteral("Lasso")
                         : draft.kind == OutlineKind::Polygonal ? QStringLiteral("Polygonal Lasso")
                         : draft.kind == OutlineKind::Ellipse   ? QStringLiteral("Elliptical Marquee")
                                                                : QStringLiteral("Rectangular Marquee");
    applySelection(outline, draft.mode, name);
}

void EditorSession::applySelection(const QPainterPath& shape, SelectionMode mode, const QString& name) {
    if (!document_ || !canEditSelection()) return;
    // Subtracting from no selection selects nothing new, so nothing changes.
    if (mode == SelectionMode::Subtract && !document_->selection) return;
    Selection result;
    result.path = combinedSelectionPath(document_->selection, shape, mode, document_->size());
    result.antialiased = selectionAntialiased;
    setSelection(result, name);
}

void EditorSession::setSelection(const std::optional<Selection>& value, const QString& name) {
    if (!document_ || !canEditSelection() || value == document_->selection) return;
    finishOpacityEdit();
    commitTransform();
    edit(name, [&](Document& doc) { doc.selection = value; });
}

void EditorSession::selectAll() {
    if (!document_) return;
    Selection all;
    all.path.addRect(QRectF(QPointF(0, 0), QSizeF(document_->size())));
    setSelection(all, QStringLiteral("Select All"));
}

void EditorSession::deselect() {
    if (!document_ || !document_->selection) return;
    setSelection(std::nullopt, QStringLiteral("Deselect"));
}

void EditorSession::invertSelection() {
    if (!document_ || !document_->selection) return;
    const Selection& current = *document_->selection;
    QPainterPath canvas;
    canvas.addRect(QRectF(QPointF(0, 0), QSizeF(document_->size())));
    Selection inverse;
    inverse.path = canvas.subtracted(current.path).simplified();
    inverse.antialiased = current.antialiased;
    inverse.feather = current.feather;
    // The inverse of everything is no selection at all, as in Photoshop — not an invisible empty one that quietly stops
    // every brush.
    setSelection(inverse.isEmpty() ? std::nullopt : std::optional<Selection>(inverse), QStringLiteral("Inverse"));
}

// MARK: Moving the outline

bool EditorSession::canMoveSelection(QPointF point) const {
    const auto& current = selection();
    if (!current || current->isEmpty() || !canEditSelection() || lassoDraft_) return false;
    QPainterPath path = current->path;
    path.setFillRule(Qt::WindingFill);
    return path.contains(point);
}

bool EditorSession::beginSelectionMove() {
    const auto& current = selection();
    if (selectionMoveOrigin_ || !current || current->isEmpty() || !canEditSelection()) return false;
    finishOpacityEdit();
    beginEdit(QStringLiteral("Move Selection"));
    selectionMoveOrigin_ = current;
    return true;
}

void EditorSession::moveSelection(QPointF offset) {
    if (!selectionMoveOrigin_ || !document_) return;
    Selection moved = *selectionMoveOrigin_;
    moved.path.translate(std::round(offset.x()), std::round(offset.y()));
    document_->selection = moved;
    changed();
}

void EditorSession::endSelectionMove() {
    if (!selectionMoveOrigin_) return;
    selectionMoveOrigin_.reset();
    endEdit();
}

void EditorSession::nudgeSelection(double dx, double dy) {
    if (!beginSelectionMove()) return;
    moveSelection(QPointF(dx, dy));
    endSelectionMove();
}

// MARK: Expand, Contract, Feather

bool EditorSession::canModifySelection() const {
    const auto& current = selection();
    return current && !current->isEmpty() && canEditSelection() && !lassoDraft_;
}

void EditorSession::expandSelection(int amount) { resizeSelection(amount, QStringLiteral("Expand Selection")); }
void EditorSession::contractSelection(int amount) { resizeSelection(-amount, QStringLiteral("Contract Selection")); }

void EditorSession::resizeSelection(double delta, const QString& name) {
    if (!canModifySelection() || delta == 0 || std::abs(delta) > 500) return;
    Selection result = *selection();
    result.path = resizedSelectionPath(result.path, delta, document_->size());
    setSelection(result, name);
}

void EditorSession::featherSelection(int amount) {
    if (!canModifySelection() || amount <= 0) return;
    Selection result = *selection();
    result.feather = std::min(250.0, result.feather + amount);
    setSelection(result, QStringLiteral("Feather Selection"));
}

// MARK: Clearing the selected pixels

bool EditorSession::canClearSelectedPixels() const {
    if (!selection() || !canPaint()) return false;
    return isMaskSelected() || !activeLayer()->image.isNull();
}

void EditorSession::clearSelectedPixels() {
    if (!canClearSelectedPixels()) {
        if (selection()) {
            if (const QString refusal = paintRefusal(); !refusal.isEmpty()) emit paintRefused(refusal);
        }
        return;
    }
    const auto clip = currentSelectionClip();
    if (!clip) return;
    finishOpacityEdit();
    commitTransform();
    const Layer& layer = *activeLayer();
    const QUuid id = layer.id;
    if (isMaskSelected()) {
        // On a mask the selection fills with the background color, as in Photoshop: black hides, white reveals.
        QImage pixels = expandedMaskPixels(layer);
        if (pixels.isNull()) return;
        const double value = qGray(paletteColor(true).rgb());
        forEachCovered(pixels.size(), layerToDocument(maskTransform(layer), pixels.size()), *clip, [&](int x, int y, double c) {
            uchar& v = pixels.scanLine(y)[x];
            v = uchar(std::lround(value * c + v * (1 - c)));
        });
        edit(QStringLiteral("Fill Mask"), [&](Document& doc) {
            if (Layer* target = doc.layer(id); target && target->mask) target->mask->pixels = pixels;
        });
        return;
    }
    QImage image = layer.image;
    const QTransform toDocument = layerToDocument(layer.transform, image.size());
    if (image.depth() > 32) {
        image = image.convertToFormat(QImage::Format_RGBA64_Premultiplied);
        forEachCovered(image.size(), toDocument, *clip, [&](int x, int y, double c) {
            QRgba64& p = reinterpret_cast<QRgba64*>(image.scanLine(y))[x];
            const auto keep = [&](quint16 v) { return quint16(std::lround(v * (1 - c))); };
            p = QRgba64::fromRgba64(keep(p.red()), keep(p.green()), keep(p.blue()), keep(p.alpha()));
        });
    } else {
        const QImage::Format format = image.format();
        image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        forEachCovered(image.size(), toDocument, *clip, [&](int x, int y, double c) {
            QRgb& p = reinterpret_cast<QRgb*>(image.scanLine(y))[x];
            const auto keep = [&](int v) { return int(std::lround(v * (1 - c))); };
            p = qRgba(keep(qRed(p)), keep(qGreen(p)), keep(qBlue(p)), keep(qAlpha(p)));
        });
        if (format != QImage::Format_ARGB32_Premultiplied) image = image.convertToFormat(format);
    }
    edit(QStringLiteral("Clear"), [&](Document& doc) {
        if (Layer* target = doc.layer(id)) target->image = image;
    });
}

// MARK: - Moving selected pixels (SelectionEdits.swift)

bool EditorSession::canMovePixels() const {
    if (!document_ || pixelMove_ || brush_ || warp_ || !canPaint() || isMaskSelected()) return false;
    if (!document_->selection || document_->selection->isEmpty()) return false;
    const Layer* layer = activeLayer();
    return layer && !layer->image.isNull();
}

std::optional<Layer> EditorSession::withoutSelectedPixels(const Layer& layer) const {
    BrushSettings settings;
    settings.diameter = 1;
    settings.erasing = true;
    Layer cleared = layer;
    BrushStroke stroke(cleared, document_->size(), settings);
    if (!stroke.isValid()) return std::nullopt;
    if (auto clip = currentSelectionClip()) stroke.setSelectionClip(std::move(*clip));
    stroke.fillCanvas();
    const BrushStroke::Result result = stroke.result(cleared.mask);
    if (!result.transform.isValid()) return std::nullopt;
    cleared.image = result.image;
    cleared.transform = result.transform;
    if (result.grownMask && cleared.mask) cleared.mask->pixels = *result.grownMask;
    return cleared;
}

bool EditorSession::beginPixelMove(bool duplicate) {
    if (!canMovePixels()) return false;
    const auto lifted = renderSelectedPixels();
    if (!lifted || lifted->image.isNull()) return false;
    Layer cleared = *activeLayer();
    if (!duplicate) {
        auto without = withoutSelectedPixels(cleared);
        if (!without) return false;
        cleared = std::move(*without);
    }
    finishOpacityEdit();
    pixelMove_ = PixelMove{cleared.id, QUuid::createUuid(), lifted->image, lifted->origin, cleared, *document_->selection, QPoint(), duplicate};
    emit canvasPreviewChanged();
    return true;
}

void EditorSession::movePixels(QPointF offset) {
    if (!pixelMove_ || !std::isfinite(offset.x()) || !std::isfinite(offset.y())) return;
    const QPoint whole(int(std::lround(std::clamp(offset.x(), -1e6, 1e6))), int(std::lround(std::clamp(offset.y(), -1e6, 1e6))));
    if (whole == pixelMove_->offset) return;
    pixelMove_->offset = whole;
    emit canvasPreviewChanged();
}

void EditorSession::cancelPixelMove() {
    if (!pixelMove_) return;
    pixelMove_.reset();
    emit canvasPreviewChanged();
}

void EditorSession::finishPixelMove() {
    if (!pixelMove_) return;
    const PixelMove move = std::move(*pixelMove_);
    pixelMove_.reset();
    if (move.offset.isNull() || !document_ || !document_->layer(move.layerID)) {
        emit canvasPreviewChanged();
        return;
    }
    // The lifted pixels laid over what's left, where they were dropped.
    BrushSettings settings;
    settings.diameter = 1;
    BrushStroke stroke(move.cleared, document_->size(), settings);
    QImage canvas(document_->size(), QImage::Format_ARGB32_Premultiplied);
    if (!stroke.isValid() || canvas.isNull()) {
        emit canvasPreviewChanged();
        return;
    }
    canvas.fill(Qt::transparent);
    {
        QPainter painter(&canvas);
        painter.drawImage(move.origin, move.lifted);
    }
    stroke.setSample(stroke.canvasSample(canvas, -QPointF(move.offset)));
    stroke.fillCanvas();
    const BrushStroke::Result result = stroke.result(move.cleared.mask);
    if (!result.transform.isValid()) {
        emit canvasPreviewChanged();
        return;
    }
    Selection outline = move.outline;
    outline.path.translate(move.offset);
    edit(move.duplicate ? QStringLiteral("Duplicate Pixels") : QStringLiteral("Move Pixels"), [&](Document& doc) {
        Layer* target = doc.layer(move.layerID);
        if (!target) return;
        target->image = result.image;
        target->transform = result.transform;
        target->mask = move.cleared.mask;
        if (result.grownMask && target->mask) target->mask->pixels = *result.grownMask;
        doc.selection = outline;
    });
}

void EditorSession::nudgePixels(double dx, double dy) {
    if (!beginPixelMove()) return;
    movePixels(QPointF(dx, dy));
    finishPixelMove();
}

std::optional<Selection> EditorSession::displayedSelection() const {
    if (!document_) return std::nullopt;
    if (pixelMove_) {
        Selection moved = pixelMove_->outline;
        moved.path.translate(pixelMove_->offset);
        return moved;
    }
    return document_->selection;
}

std::optional<QSize> EditorSession::selectionSize() const {
    if (lassoDraft_ && lassoDraft_->anchor && lassoDraft_->points.size() == 4) {
        const QRectF box = QPolygonF(lassoDraft_->points).boundingRect();
        return QSize(qRound(box.width()), qRound(box.height()));
    }
    const auto& current = selection();
    if (!document_ || !current || current->isEmpty()) return std::nullopt;
    const QRect box = current->path.boundingRect().intersected(QRectF(QPointF(0, 0), QSizeF(document_->size()))).toAlignedRect();
    return box.isEmpty() ? std::nullopt : std::optional(box.size());
}

std::optional<int> EditorSession::selectionFeather() const {
    const auto& current = selection();
    if (lassoDraft_ || !current || current->isEmpty() || current->feather <= 0) return std::nullopt;
    return std::max(1, int(std::lround(current->feather)));
}

} // namespace pe
