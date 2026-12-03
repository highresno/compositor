// The Shape tool on the session (ShapeTool.swift, from Compositor, MIT).

#include "document/EditorSession.h"

#include <cmath>
#include <numbers>

namespace pe {

namespace {

constexpr qint64 maxShapePixels = qint64(DocumentLimits::maxSide) * DocumentLimits::maxSide;

// Puts `width` on a line and rebuilds its box around the same two points, so the stroke still fits.
void relayoutLine(ShapeStyle& style, LayerTransform& transform, double width) {
    width = std::clamp(width, 1.0, 5000.0);
    const double oldWidth = style.lineWidth.value_or(width);
    const double nudge = lineGridShift(width) - lineGridShift(oldWidth);
    const auto placed = [&](QPointF unit) {
        return QPointF(transform.origin.x() + unit.x() * transform.size.width(), transform.origin.y() + unit.y() * transform.size.height());
    };
    QPointF from, to;
    if (style.start && style.end) {
        from = placed(*style.start) + QPointF(nudge, nudge);
        to = placed(*style.end) + QPointF(nudge, nudge);
    } else {
        const double reach = oldWidth / 2;
        const QRectF box = QRectF(transform.origin, transform.size).adjusted(reach, reach, -reach, -reach);
        const double shift = lineGridShift(width);
        from = box.topLeft() + QPointF(shift, shift);
        to = box.bottomRight() + QPointF(shift, shift);
    }
    const double reach = lineCapReach(style.lineCap, from, to, width);
    QRectF rect = QRectF(from, to).normalized().adjusted(-reach, -reach, reach, reach);
    if (rect.width() < 1) rect.setWidth(1);
    if (rect.height() < 1) rect.setHeight(1);
    const auto unit = [&](QPointF point) { return QPointF((point.x() - rect.left()) / rect.width(), (point.y() - rect.top()) / rect.height()); };
    style.lineWidth = width;
    style.start = unit(from);
    style.end = unit(to);
    transform.origin = rect.topLeft();
    transform.size = rect.size();
}

QSize pixelSize(const LayerTransform& transform) {
    return QSize(std::max(1, int(std::lround(transform.size.width()))), std::max(1, int(std::lround(transform.size.height()))));
}

} // namespace

void EditorSession::setShapeKind(ShapeKind kind) {
    if (shapeKind_ == kind) return;
    cancelShape();
    shapeKind_ = kind;
    emit shapeChanged();
}

void EditorSession::toggleShapeKind() {
    setShapeKind(shapeKind_ == ShapeKind::Rectangle ? ShapeKind::Ellipse : shapeKind_ == ShapeKind::Ellipse ? ShapeKind::Line : ShapeKind::Rectangle);
}

void EditorSession::adoptShapeKindFromSelection() {
    const Layer* layer = activeLayer();
    if (selectedLayerIDs().size() > 1 || !layer) return;
    if (const auto shape = liveShape(*layer)) setShapeKind(shape->kind);
}

const Layer* EditorSession::editingShapeLayer() const {
    const Layer* layer = activeLayer();
    if (!layer || isMaskSelected() || selectedLayerIDs().size() > 1) return nullptr;
    const auto shape = liveShape(*layer);
    return shape && shape->kind != ShapeKind::Line ? layer : nullptr;
}

const Layer* EditorSession::editingLineLayer() const {
    const Layer* layer = activeLayer();
    if (!layer || isMaskSelected() || selectedLayerIDs().size() > 1) return nullptr;
    const auto shape = liveShape(*layer);
    return shape && shape->kind == ShapeKind::Line ? layer : nullptr;
}

QColor EditorSession::nextShapeFill() const {
    if (shapeFillChoice_ && shapeFillChoice_->second == foregroundColor()) return shapeFillChoice_->first;
    return foregroundColor();
}

void EditorSession::beginShape(QPointF point) {
    if (!canEditLayers() || !std::isfinite(point.x()) || !std::isfinite(point.y())) return;
    commitTransform();
    const QPointF anchor(std::round(point.x()), std::round(point.y()));
    // A line uses the Line bar's values, the selected line's when one is being edited; a selected rectangle's radius
    // and stroke carry to the next one. Every new shape is the next fill, never the selected shape's.
    const Layer* editing = shapeKind_ == ShapeKind::Line ? nullptr : editingShapeLayer();
    const Layer* line = shapeKind_ == ShapeKind::Line ? editingLineLayer() : nullptr;
    const auto editingStyle = editing ? liveShape(*editing) : std::nullopt;
    const auto lineStyle = line ? liveShape(*line) : std::nullopt;
    ShapeStyle style;
    style.kind = shapeKind_;
    style.color = nextShapeFill();
    if (shapeKind_ == ShapeKind::Rectangle) {
        const bool rectangle = editingStyle && editingStyle->kind == ShapeKind::Rectangle;
        style.cornerRadius = rectangle ? editingStyle->cornerRadius : shapeSettings_.cornerRadius;
        style.smoothing = rectangle ? editingStyle->smoothing : shapeSettings_.smoothing;
    }
    if (shapeKind_ == ShapeKind::Line) {
        style.lineWidth = lineStyle ? lineStyle->lineWidth.value_or(shapeSettings_.lineWidth) : shapeSettings_.lineWidth;
        style.lineStyle = lineStyle ? lineStyle->lineStyle : shapeSettings_.lineStyle;
        style.lineCap = lineStyle ? lineStyle->lineCap : shapeSettings_.lineCap;
    } else if (editingStyle) {
        style.setStroke(editingStyle->strokeWidth, editingStyle->strokeColor);
    } else {
        style.setStroke(shapeSettings_.strokeWidth, shapeSettings_.strokeColor);
    }
    shapeDraft_ = ShapeDraft{anchor, QRectF(anchor, QSizeF(0, 0)), std::nullopt, style};
    emit shapeChanged();
}

void EditorSession::dragShape(QPointF point, bool square, bool fromCenter) {
    if (!shapeDraft_ || !std::isfinite(point.x()) || !std::isfinite(point.y())) return;
    ShapeDraft& draft = *shapeDraft_;
    if (draft.style.kind == ShapeKind::Line) {
        QPointF end(std::round(point.x()), std::round(point.y()));
        // Shift snaps a line's angle to eighths of a turn rather than squaring a box.
        if (square) {
            const QPointF d = point - draft.anchor;
            const double angle = std::round(std::atan2(d.y(), d.x()) / (std::numbers::pi / 4)) * (std::numbers::pi / 4);
            const double length = std::hypot(d.x(), d.y());
            end = QPointF(std::round(draft.anchor.x() + std::cos(angle) * length), std::round(draft.anchor.y() + std::sin(angle) * length));
        }
        draft.end = end;
        draft.rect = dragBox(draft.anchor, end, false, fromCenter);
    } else {
        draft.rect = dragBox(draft.anchor, point, square, fromCenter);
    }
    emit shapeChanged();
}

std::optional<std::pair<QPointF, QPointF>> EditorSession::shapeLineEnds() const {
    if (!shapeDraft_ || shapeDraft_->style.kind != ShapeKind::Line || !shapeDraft_->end) return std::nullopt;
    const double shift = lineGridShift(shapeDraft_->style.lineWidth.value_or(4));
    return std::pair(shapeDraft_->anchor + QPointF(shift, shift), *shapeDraft_->end + QPointF(shift, shift));
}

void EditorSession::cancelShape() {
    if (!shapeDraft_) return;
    shapeDraft_.reset();
    emit shapeChanged();
}

void EditorSession::finishShape() {
    if (!shapeDraft_) return;
    const ShapeDraft draft = *shapeDraft_;
    shapeDraft_.reset();
    emit shapeChanged();
    ShapeStyle style = draft.style;
    QRectF rect = draft.rect;
    // A line keeps the two points it was dragged between; its layer is their box with room for its thickness and caps.
    if (style.kind == ShapeKind::Line) {
        const double thickness = style.lineWidth.value_or(4);
        const double shift = lineGridShift(thickness);
        const QPointF from = draft.anchor + QPointF(shift, shift), to = draft.end.value_or(draft.anchor) + QPointF(shift, shift);
        const double reach = lineCapReach(style.lineCap, from, to, thickness);
        rect = QRectF(from, to).normalized().adjusted(-reach, -reach, reach, reach);
        const auto unit = [&](QPointF p) {
            return QPointF(rect.width() > 0 ? (p.x() - rect.left()) / rect.width() : 0.5, rect.height() > 0 ? (p.y() - rect.top()) / rect.height() : 0.5);
        };
        style.start = unit(from);
        style.end = unit(to);
    }
    if (!canEditLayers() || rect.width() < 1 || rect.height() < 1) return;
    if (qint64(rect.width()) * qint64(rect.height()) > maxShapePixels) {
        emit paintRefused(tr("That shape is too large."));
        return;
    }
    const QSize size(int(std::lround(rect.width())), int(std::lround(rect.height())));
    const QImage image = shapeImage(style, size);
    // The next free "Rectangle 1", "Ellipse 2"…
    QSet<QString> names;
    for (const Layer& layer : document_->layers) names.insert(layer.name);
    int number = 1;
    while (names.contains(shapeKindName(style.kind) + QLatin1Char(' ') + QString::number(number))) ++number;
    const QString name = shapeKindName(style.kind) + QLatin1Char(' ') + QString::number(number);
    beginEdit(shapeKindName(style.kind));
    addPixelLayer(image, QPoint(int(std::floor(rect.left())), int(std::floor(rect.top()))), shapeKindName(style.kind), false);
    if (const Layer* made = activeLayer(); made && made->image.size() == image.size()) {
        const QUuid id = made->id;
        edit(shapeKindName(style.kind), [&](Document& doc) {
            Layer* layer = doc.layer(id);
            layer->name = name;
            // Lines keep their fractional box, so the ends land exactly where they were dragged.
            if (style.kind == ShapeKind::Line) {
                layer->transform.origin = rect.topLeft();
                layer->transform.size = rect.size();
            }
            setLayerShape(*layer, style);
        });
    }
    endEdit();
}

// MARK: - The bar

QColor EditorSession::displayedShapeFill() const {
    if (colorPicker_ && pickerShape_ && pickerShape_->fill) return colorPicker_->color();
    if (const Layer* line = shapeKind_ == ShapeKind::Line ? editingLineLayer() : nullptr)
        if (const auto style = liveShape(*line)) return style->color;
    if (shapeDraft_ && shapeDraft_->style.kind == ShapeKind::Line) return shapeDraft_->style.color;
    return nextShapeFill();
}

QColor EditorSession::displayedShapeStroke() const {
    if (colorPicker_ && pickerShape_ && !pickerShape_->fill) return colorPicker_->color();
    if (const Layer* layer = editingShapeLayer())
        if (const auto style = liveShape(*layer); style && style->strokeWidth > 0) return style->strokeColor;
    return shapeSettings_.strokeColor;
}

double EditorSession::displayedStrokeWidth() const {
    if (const Layer* layer = editingShapeLayer()) return liveShape(*layer)->strokeWidth;
    return shapeSettings_.strokeWidth;
}

double EditorSession::displayedCornerRadius() const {
    if (const Layer* layer = editingShapeLayer())
        if (const auto style = liveShape(*layer); style->kind == ShapeKind::Rectangle) return style->cornerRadius;
    return shapeSettings_.cornerRadius;
}

bool EditorSession::displayedShapeSmoothing() const {
    if (const Layer* layer = editingShapeLayer())
        if (const auto style = liveShape(*layer); style->kind == ShapeKind::Rectangle) return style->smoothing;
    return shapeSettings_.smoothing;
}

double EditorSession::displayedLineWidth() const {
    if (shapeDraft_ && shapeDraft_->style.kind == ShapeKind::Line) return shapeDraft_->style.lineWidth.value_or(4);
    if (const Layer* layer = editingLineLayer()) return liveShape(*layer)->lineWidth.value_or(4);
    return shapeSettings_.lineWidth;
}

ShapeLineStyle EditorSession::displayedLineStyle() const {
    if (const Layer* layer = editingLineLayer()) return liveShape(*layer)->lineStyle;
    return shapeSettings_.lineStyle;
}

ShapeLineCap EditorSession::displayedLineCap() const {
    if (const Layer* layer = editingLineLayer()) return liveShape(*layer)->lineCap;
    return shapeSettings_.lineCap;
}

void EditorSession::beginShapeStyleEdit() {
    const Layer* layer = editingShapeLayer() ? editingShapeLayer() : editingLineLayer();
    if (!shapeStyleEditLayerID_.isNull() || !layer || !canEditLayers()) return;
    if (pickerShape_) closeColorPicker(true);
    finishOpacityEdit();
    beginEdit(QStringLiteral("Shape Style"));
    shapeStyleEditLayerID_ = layer->id;
}

void EditorSession::finishShapeStyleEdit() {
    if (shapeStyleEditLayerID_.isNull()) return;
    shapeStyleEditLayerID_ = QUuid();
    endEdit();
}

// Redraws the selected shape with `change` applied, as one "Shape Style" step unless a drag is already one.
void EditorSession::changeLiveShape(const std::function<void(ShapeStyle&, LayerTransform&)>& change) {
    if (shapeStyleEditLayerID_.isNull() && pickerShape_) closeColorPicker(true);
    const Layer* layer = editingShapeLayer() ? editingShapeLayer() : editingLineLayer();
    if (!canEditLayers() || !layer) return;
    ShapeStyle style = *liveShape(*layer);
    LayerTransform transform = layer->transform;
    const ShapeStyle beforeStyle = style;
    const LayerTransform beforeTransform = transform;
    change(style, transform);
    if ((style == beforeStyle && transform == beforeTransform) || !transform.isValid()) return;
    const QSize size = style.kind == ShapeKind::Line ? pixelSize(transform) : layer->image.size();
    if (qint64(size.width()) * size.height() > maxShapePixels) return;
    if (shapeStyleEditLayerID_.isNull()) finishOpacityEdit();
    const QUuid id = layer->id;
    const QImage image = shapeImage(style, size);
    edit(QStringLiteral("Shape Style"), [&](Document& doc) {
        Layer* target = doc.layer(id);
        target->image = image;
        target->transform = transform;
        setLayerShape(*target, style);
    });
    emit shapeChanged();
}

void EditorSession::setDisplayedStrokeWidth(double width) {
    width = std::isfinite(width) ? std::clamp(width, 0.0, 5000.0) : 0;
    if (!editingShapeLayer()) {
        shapeSettings_.strokeWidth = width;
        emit shapeChanged();
        return;
    }
    changeLiveShape([&](ShapeStyle& style, LayerTransform&) {
        style.setStroke(width, style.strokeWidth > 0 ? style.strokeColor : shapeSettings_.strokeColor);
    });
}

void EditorSession::setDisplayedCornerRadius(double radius) {
    radius = std::isfinite(radius) ? std::clamp(radius, 0.0, 5000.0) : 0;
    const Layer* layer = editingShapeLayer();
    if (!layer || liveShape(*layer)->kind != ShapeKind::Rectangle) {
        shapeSettings_.cornerRadius = radius;
        emit shapeChanged();
        return;
    }
    changeLiveShape([&](ShapeStyle& style, LayerTransform&) { style.cornerRadius = radius; });
}

void EditorSession::setDisplayedShapeSmoothing(bool on) {
    const Layer* layer = editingShapeLayer();
    if (!layer || liveShape(*layer)->kind != ShapeKind::Rectangle) {
        shapeSettings_.smoothing = on;
        emit shapeChanged();
        return;
    }
    changeLiveShape([&](ShapeStyle& style, LayerTransform&) { style.smoothing = on; });
}

void EditorSession::setDisplayedLineWidth(double width) {
    width = std::isfinite(width) ? std::clamp(width, 1.0, 5000.0) : 4;
    if (shapeDraft_ && shapeDraft_->style.kind == ShapeKind::Line) {
        shapeDraft_->style.lineWidth = width;
        shapeSettings_.lineWidth = width;
        emit shapeChanged();
        return;
    }
    if (!editingLineLayer()) {
        shapeSettings_.lineWidth = width;
        emit shapeChanged();
        return;
    }
    changeLiveShape([&](ShapeStyle& style, LayerTransform& transform) { relayoutLine(style, transform, width); });
}

void EditorSession::setDisplayedLineStyle(ShapeLineStyle lineStyle) {
    if (!editingLineLayer()) {
        shapeSettings_.lineStyle = lineStyle;
        emit shapeChanged();
        return;
    }
    changeLiveShape([&](ShapeStyle& style, LayerTransform&) { style.lineStyle = lineStyle; });
}

void EditorSession::setDisplayedLineCap(ShapeLineCap cap) {
    if (!editingLineLayer()) {
        shapeSettings_.lineCap = cap;
        emit shapeChanged();
        return;
    }
    changeLiveShape([&](ShapeStyle& style, LayerTransform& transform) {
        style.lineCap = cap;
        relayoutLine(style, transform, style.lineWidth.value_or(shapeSettings_.lineWidth));
    });
}

// MARK: - Colors

void EditorSession::openShapeFillPicker() {
    if (!canEditPalette() || colorPicker_) return;
    // The line being dragged out is the foreground's.
    if (shapeDraft_ && shapeDraft_->style.kind == ShapeKind::Line) {
        openColorPicker(false);
        return;
    }
    const Layer* layer = shapeKind_ == ShapeKind::Line ? editingLineLayer() : editingShapeLayer();
    if (!layer && shapeKind_ != ShapeKind::Line) layer = nullptr;
    if (layer) {
        colorPicker_ = std::make_unique<ColorPickerState>(false, liveShape(*layer)->color);
        pickerShape_ = ShapePick{true, layer->id};
    } else if (!isMaskSelected()) {
        // Nothing to recolor: it sets the foreground, starting from the color the swatch shows.
        colorPicker_ = std::make_unique<ColorPickerState>(false, nextShapeFill());
    }
    emit colorPickerChanged();
}

void EditorSession::openShapeStrokePicker() {
    if (!canEditPalette() || colorPicker_) return;
    const Layer* layer = editingShapeLayer();
    const bool bound = layer && liveShape(*layer)->strokeWidth > 0;
    colorPicker_ = std::make_unique<ColorPickerState>(false, bound ? liveShape(*layer)->strokeColor : shapeSettings_.strokeColor);
    pickerShape_ = ShapePick{false, bound ? layer->id : QUuid()};
    emit colorPickerChanged();
}

void EditorSession::closeShapeColorPicker(bool commit) {
    const std::unique_ptr<ColorPickerState> picker = std::move(colorPicker_);
    const ShapePick pick = *std::exchange(pickerShape_, std::nullopt);
    if (commit && picker) {
        const QColor color = picker->color();
        if (pick.layerID.isNull()) {
            shapeSettings_.strokeColor = color;
        } else {
            applyShapeColor(color, pick.fill, pick.layerID);
            if (pick.fill) shapeFillChoice_ = std::pair(color, foregroundColor());
        }
    }
    emit colorPickerChanged();
    emit canvasPreviewChanged();
    emit shapeChanged();
}

void EditorSession::applyShapeColor(const QColor& color, bool fill, const QUuid& layerID) {
    const Layer* layer = document_ ? document_->layer(layerID) : nullptr;
    const auto shape = layer ? liveShape(*layer) : std::nullopt;
    if (!shape || (!fill && shape->kind == ShapeKind::Line)) return;
    ShapeStyle style = *shape;
    if (fill) {
        style.color = color;
    } else {
        if (style.strokeWidth <= 0) return;
        style.setStroke(style.strokeWidth, color);
    }
    if (style == *shape) return;
    finishShapeStyleEdit();
    finishOpacityEdit();
    const QImage image = shapeImage(style, layer->image.size());
    edit(QStringLiteral("Shape Style"), [&](Document& doc) {
        Layer* target = doc.layer(layerID);
        target->image = image;
        setLayerShape(*target, style);
    });
}

void EditorSession::redrawScaledShape(Layer& layer) const {
    const auto shape = liveShape(layer);
    if (!shape) return;
    const QSize size = pixelSize(layer.transform);
    if (size == layer.image.size()) return;
    // A line stretches as it looked while being scaled, and is plain pixels from then on.
    if (shape->kind == ShapeKind::Line || qint64(size.width()) * size.height() > maxShapePixels) {
        setLayerShape(layer, std::nullopt);
        return;
    }
    layer.image = shapeImage(*shape, size);
    setLayerShape(layer, shape);
}

} // namespace pe
