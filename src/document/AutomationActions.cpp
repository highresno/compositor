#include "document/EditorSession.h"

namespace pe {

bool EditorSession::addTextLayerAt(QPointF origin, const TextStyle& style) {
    if (!canEditLayers() || textDraft_ || !std::isfinite(origin.x()) || !std::isfinite(origin.y())) return false;
    commitTransform();
    const qsizetype before = document_->layers.size();
    textDraft_ = TextDraft{QUuid(), origin, std::nullopt, style};
    const bool made = finishText();
    if (textDraft_) cancelText();
    return made && document_ && document_->layers.size() == before + 1;
}

bool EditorSession::addShapeLayerIn(ShapeKind kind, const QRectF& rect, const QColor& color) {
    if (!canEditLayers() || kind == ShapeKind::Line || !rect.isValid()) return false;
    commitTransform();
    const qsizetype before = document_->layers.size();
    ShapeStyle style;
    style.kind = kind;
    style.color = color;
    if (kind == ShapeKind::Rectangle) {
        style.cornerRadius = shapeSettings_.cornerRadius;
        style.smoothing = shapeSettings_.smoothing;
    }
    shapeDraft_ = ShapeDraft{rect.topLeft(), rect, std::nullopt, style};
    finishShape();
    return document_ && document_->layers.size() == before + 1;
}

QString EditorSession::paintStrokeThrough(const QList<QPointF>& points, const BrushSettings& settings) {
    if (points.isEmpty()) return tr("Provide at least one brush point.");
    QString refusal;
    const QMetaObject::Connection listening = connect(this, &EditorSession::paintRefused, this, [&](const QString& why) { refusal = why; });
    const BrushSettings kept = brushSettings_;
    BrushSettings brush = settings;
    brush.erasing = false;
    setBrushSettings(brush);
    if (beginBrushStroke(points.first())) {
        for (qsizetype i = 1; i < points.size(); ++i) continueBrushStroke(points[i]);
        endBrushStroke();
    } else if (refusal.isEmpty()) {
        refusal = tr("Select a paintable layer or mask first.");
    }
    setBrushSettings(kept);
    if (brushSettings_.erasing != kept.erasing) setBrushErasing(kept.erasing);
    disconnect(listening);
    return refusal;
}

} // namespace pe
