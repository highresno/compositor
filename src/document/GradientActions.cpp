// The Gradient tool on the session (Gradient.swift, from Compositor, MIT).

#include "document/EditorSession.h"

#include <cmath>

namespace pe {

bool GradientLine::hasLine() const { return std::hypot(end.x() - start.x(), end.y() - start.y()) >= 0.5; }

void EditorSession::setGradientSettings(const GradientSettings& settings) {
    GradientSettings next = settings;
    next.opacity = std::clamp(std::isfinite(next.opacity) ? next.opacity : 1.0, 0.01, 1.0);
    if (next == gradientSettings_) return;
    gradientSettings_ = next;
    refreshGradient();
    emit gradientChanged();
}

std::pair<QColor, QColor> EditorSession::gradientColors() const {
    const QColor foreground = paletteColor(false);
    QColor last = foreground;
    if (gradientSettings_.style == GradientStyle::ForegroundToBackground) last = paletteColor(true);
    else last.setAlphaF(0);
    return gradientSettings_.reversed ? std::pair(last, foreground) : std::pair(foreground, last);
}

bool EditorSession::beginGradient(QPointF point) {
    const Layer* layer = activeLayer();
    if (!layer) return false;
    // Dragging a new line replaces the pending one on the same target.
    if (gradient_ && brush_ && brush_->layerID() == layer->id && brush_->isMask() == isMaskSelected()) {
        gradient_ = GradientLine{point, point};
        refreshGradient();
        emit gradientChanged();
        return true;
    }
    resolveGradient();
    commitTransform();
    if (!canPaint()) {
        const QString refusal = paintRefusal();
        if (!refusal.isEmpty()) emit paintRefused(refusal);
        return false;
    }
    finishOpacityEdit();
    const bool mask = isMaskSelected();
    BrushSettings settings;
    auto raster = mask ? std::make_shared<BrushStroke>(BrushStroke::onMask(*layer, document_->size(), settings))
                       : std::make_shared<BrushStroke>(*layer, document_->size(), settings);
    if (!raster->isValid()) return false;
    if (auto clip = currentSelectionClip()) raster->setSelectionClip(std::move(*clip));
    brush_ = raster;
    gradient_ = GradientLine{point, point};
    emit gradientChanged();
    emit canvasPreviewChanged();
    return true;
}

void EditorSession::moveGradient(std::optional<QPointF> start, std::optional<QPointF> end) {
    if (!gradient_) return;
    if (start) gradient_->start = *start;
    if (end) gradient_->end = *end;
    refreshGradient();
    emit gradientChanged();
}

// Re-renders the pending gradient from its line, the settings and the palette.
void EditorSession::refreshGradient() {
    if (!gradient_ || !brush_) return;
    if (gradient_->hasLine()) {
        const auto [from, to] = gradientColors();
        brush_->fillGradient(gradientSettings_.shape == GradientShape::Radial, gradient_->start, gradient_->end, from, to,
                             gradientSettings_.opacity);
    }
    emit canvasPreviewChanged();
}

void EditorSession::endGradientDrag() {
    if (gradient_ && !gradient_->hasLine()) cancelGradient();
}

void EditorSession::cancelGradient() {
    if (!gradient_) return;
    gradient_.reset();
    brush_.reset();
    emit gradientChanged();
    emit canvasPreviewChanged();
}

void EditorSession::commitGradient() {
    if (!gradient_ || !brush_) return;
    if (!gradient_->hasLine()) {
        cancelGradient();
        return;
    }
    const std::shared_ptr<BrushStroke> raster = brush_;
    gradient_.reset();
    brush_.reset();
    const Layer* layer = document_ ? document_->layer(raster->layerID()) : nullptr;
    const BrushStroke::Result result = layer ? raster->result(layer->mask) : BrushStroke::Result{};
    if (layer && result.transform.isValid()) {
        const QUuid id = raster->layerID();
        edit(raster->isMask() ? QStringLiteral("Gradient Mask") : QStringLiteral("Gradient"), [&](Document& doc) {
            Layer* target = doc.layer(id);
            if (!target) return;
            if (raster->isMask()) {
                if (target->mask) target->mask->pixels = result.image;
                return;
            }
            target->image = result.image;
            target->transform = result.transform;
            if (result.grownMask && target->mask) target->mask->pixels = *result.grownMask;
        });
    }
    emit gradientChanged();
    emit canvasPreviewChanged();
}

} // namespace pe
