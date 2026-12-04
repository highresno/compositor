// The Brush and Eraser on the session: starting, continuing and committing a stroke (EditorSession+Brush.swift).

#include "document/EditorSession.h"

#include "document/Flatten.h"

#include <QRandomGenerator>

#include <algorithm>
#include <cmath>

namespace pe {

bool EditorSession::canPaint() const { return paintRefusal().isEmpty() && canEditLayers(); }

QString EditorSession::paintRefusal() const {
    const Layer* layer = activeLayer();
    if (!document_ || !layer || !canEditLayers()) return {};
    const bool mask = isMaskSelected();
    if (selectedLayerIDs().size() > 1) return tr("Several layers are selected. Select just one to paint on it.");
    if (layer->isGroup && !mask)
        return tr("“%1” is a folder, which has no pixels of its own. Paint on a layer inside it, or on the folder’s mask.").arg(layer->name);
    if (!document_->isEffectivelyVisible(*layer)) return tr("“%1” is hidden, or inside a hidden folder. Show it to paint on it.").arg(layer->name);
    if (mask && !layer->mask->enabled) return tr("The layer mask is turned off. Shift-click its thumbnail to turn it on, then paint.");
    if (!mask && layer->hasAdjustment()) return tr("“%1” is an adjustment layer, with no pixels to paint. Paint on its mask instead.").arg(layer->name);
    if (!mask && layer->isSmartObject())
        return tr("“%1” is a smart object. Double-click its thumbnail to edit its contents, paint on its mask, or choose "
                  "Layer › Smart Objects › Rasterize Layer to paint on it directly.").arg(layer->name);
    if (document_->selection && document_->selection->isEmpty())
        return tr("Nothing is selected, so there’s nowhere to paint. Choose Select › Deselect (Ctrl+D) to paint anywhere.");
    return {};
}

bool EditorSession::beginBrushStroke(QPointF point, double pressure, double zoom, PaintTool tool) {
    Q_UNUSED(zoom);
    cancelBrushStroke();
    commitTransform();
    if (!canPaint()) {
        const QString refusal = paintRefusal();
        if (!refusal.isEmpty()) emit paintRefused(refusal);
        return false;
    }
    const bool mask = isMaskSelected();
    // Spot Healing, Clone Stamp, Smudge and Liquify rework image pixels; they have nothing to do on a mask.
    const bool warping = tool == PaintTool::Blur && blurMode_ != BlurToolMode::Blur;
    if (mask && (tool == PaintTool::SpotHealing || tool == PaintTool::CloneStamp || warping)) {
        emit paintRefused(warping ? tr("Smudge and Liquify work on a layer’s pixels, not its mask.")
                                  : tr("Spot Healing and Clone Stamp work on a layer’s pixels, not its mask."));
        return false;
    }
    finishOpacityEdit();
    if (warping) {
        const Layer* layer = activeLayer();
        const bool sampling = blurMode_ == BlurToolMode::Smudge && blurSample_ != SampleLayers::Current;
        if (layer->image.isNull() && !sampling) return false;
        auto warp = std::make_shared<WarpStroke>(*layer, document_->size(), blurMode_, brushSettings_);
        if (!warp->isValid()) return false;
        // Smudge can drag the colors of the layers below, or of the whole canvas, into the active layer.
        if (sampling) warp->setSource(sampledPixels(blurSample_));
        warp_ = warp;
        warp_->append(point);
        lastBrushPoint_ = std::make_pair(point, layer->id);
        emit canvasPreviewChanged();
        return true;
    }
    std::optional<QPointF> offset;
    if (tool == PaintTool::CloneStamp) {
        offset = cloneStrokeOffset(point);
        if (!offset) {
            emit paintRefused(tr("Alt-click where Clone Stamp should copy from first."));
            return false;
        }
    }
    BrushSettings settings = brushSettings_;
    settings.airbrushFalloff = tool == PaintTool::Brush;
    settings.erasing = tool == PaintTool::Brush && brushErasing_ && !mask;
    // Pressure, the pencil and Smoothing belong to the Brush; the other brush tools paint at full pressure.
    if (tool != PaintTool::Brush) {
        settings.pressureSize = settings.pressureOpacity = false;
        settings.antialiased = true;
        settings.smoothing = 0;
    }
    if (mask) settings.color = maskPaintWhite_ ? QColor(Qt::white) : QColor(Qt::black);
    auto stroke = mask ? std::make_shared<BrushStroke>(BrushStroke::onMask(*activeLayer(), document_->size(), settings))
                       : std::make_shared<BrushStroke>(*activeLayer(), document_->size(), settings);
    if (!stroke->isValid()) return false;
    if (auto clip = currentSelectionClip()) stroke->setSelectionClip(std::move(*clip));
    switch (tool) {
    case PaintTool::Brush: brushLabel_.clear(); break;
    case PaintTool::SpotHealing:
        // From the layer's own pixels, or the others' as shown, the repair landing in the active layer.
        stroke->setHealing(int(spotHealingMode_), spotHealingSample_ == SampleLayers::Current
                                                      ? QImage()
                                                      : stroke->canvasSample(sampledPixels(spotHealingSample_), QPointF()));
        brushLabel_ = QStringLiteral("Spot Healing");
        break;
    case PaintTool::CloneStamp: {
        // Taken when the stroke starts: the layer's own pixels, or the canvas as it shows the layers sampled.
        const QImage sample = cloneSettings_.sample == SampleLayers::Current ? stroke->shiftedSample(*offset)
                                                                            : stroke->canvasSample(sampledPixels(cloneSettings_.sample), *offset);
        if (sample.isNull()) return false;
        stroke->setSample(sample);
        cloneOffset_ = offset;
        brushLabel_ = QStringLiteral("Clone Stamp");
        break;
    }
    case PaintTool::Blur: {
        // A softened copy of the layer (or its mask), or of the layers sampled as shown, in place, through the brush tip.
        const QImage sample = mask || blurSample_ == SampleLayers::Current ? stroke->blurredSample(settings.blurRadius)
                                                                           : stroke->blurredSample(settings.blurRadius, sampledPixels(blurSample_));
        if (sample.isNull()) return false;
        stroke->setSample(sample);
        brushLabel_ = QStringLiteral("Blur");
        break;
    }
    }
    brush_ = stroke;
    brushPressure_ = std::isfinite(pressure) ? pressure : 1;
    appendToBrush(point, brushPressure_);
    brushAnchor_ = point;
    brushPointer_ = point;
    lastBrushPoint_ = std::make_pair(point, stroke->layerID());
    return true;
}

void EditorSession::continueBrushStroke(QPointF point, double pressure, double zoom) {
    if (warp_) {
        const QRectF dirty = warp_->append(point);
        if (lastBrushPoint_) lastBrushPoint_->first = point;
        if (!dirty.isEmpty()) emit brushPainted(dirty);
        return;
    }
    if (!brush_) return;
    brushPointer_ = point;
    if (std::isfinite(pressure)) brushPressure_ = pressure;
    // With Smoothing on, the brush trails the pointer on a string and moves only once the string is taut; the
    // string's length is in screen points, so it feels the same at any zoom.
    if (brush_->settings().smoothing > 0 && brushAnchor_) {
        const double radius = brush_->settings().smoothing / std::max(0.01, zoom);
        const QPointF delta = point - *brushAnchor_;
        const double distance = std::hypot(delta.x(), delta.y());
        if (distance <= radius) return;
        point = *brushAnchor_ + delta * ((distance - radius) / distance);
        brushAnchor_ = point;
    }
    appendToBrush(point, brushPressure_);
    if (lastBrushPoint_) lastBrushPoint_->first = point;
}

void EditorSession::appendToBrush(QPointF point, double pressure) {
    brush_->append(point, pressure);
    const QRectF dirty = brush_->takeDirtyDocumentRect();
    if (!dirty.isEmpty()) emit brushPainted(dirty);
}

void EditorSession::endBrushStroke() {
    if (gradient_) {
        commitGradient(); // Switching layers applies a pending gradient, as in Photoshop.
        return;
    }
    if (warp_) {
        finishWarp();
        return;
    }
    if (!brush_) return;
    const std::shared_ptr<BrushStroke> stroke = brush_;
    // Smoothing leaves the brush short of the pointer; the stroke ends where the hand did.
    if (brushPointer_ && brushAnchor_ && *brushPointer_ != *brushAnchor_ && stroke->settings().smoothing > 0) {
        appendToBrush(*brushPointer_, brushPressure_);
        if (lastBrushPoint_) lastBrushPoint_->first = *brushPointer_;
    }
    stroke->flush();
    // Spot Healing rebuilds the washed-over area from what's around it now.
    if (stroke->isHealing()) stroke->heal(QRandomGenerator::global()->generate());
    stroke->takeDirtyDocumentRect();
    brush_.reset();
    brushAnchor_.reset();
    brushPointer_.reset();
    const QString label = stroke->isMask() ? QStringLiteral("Paint Mask")
                          : stroke->settings().erasing ? QStringLiteral("Erase")
                          : !brushLabel_.isEmpty() ? brushLabel_
                                                   : QStringLiteral("Brush Stroke");
    commitStroke(stroke, label);
}

void EditorSession::commitStroke(const std::shared_ptr<BrushStroke>& stroke, const QString& label) {
    const Layer* layer = document_ ? document_->layer(stroke->layerID()) : nullptr;
    if (!layer) {
        emit canvasPreviewChanged();
        return;
    }
    const BrushStroke::Result result = stroke->result(layer->mask);
    if (!result.transform.isValid()) {
        emit canvasPreviewChanged();
        return;
    }
    const QUuid id = stroke->layerID();
    edit(label, [&](Document& doc) {
        Layer* target = doc.layer(id);
        if (!target) return;
        if (stroke->isMask()) {
            if (target->mask) target->mask->pixels = result.image;
            return;
        }
        target->image = result.image;
        target->transform = result.transform;
        if (result.grownMask && target->mask) target->mask->pixels = *result.grownMask;
    });
}

// The finished Smudge or Liquify, painted into the layer's pixels along the stroke as one undo step.
void EditorSession::finishWarp() {
    const std::shared_ptr<WarpStroke> warp = std::exchange(warp_, nullptr);
    const Layer* layer = document_ ? document_->layer(warp->layerID()) : nullptr;
    if (!layer || warp->points().isEmpty()) {
        emit canvasPreviewChanged();
        return;
    }
    BrushSettings settings = brushSettings_;
    // A hard tip a little wider than the brush covers everything the stroke moved.
    settings.diameter = std::min(BrushSettings::maxDiameter, warp->diameter() + 4);
    settings.hardness = 1;
    settings.opacity = 1;
    settings.airbrushFalloff = settings.erasing = settings.pressureSize = settings.pressureOpacity = false;
    settings.antialiased = true;
    settings.smoothing = 0;
    auto stroke = std::make_shared<BrushStroke>(*layer, document_->size(), settings);
    if (!stroke->isValid()) {
        emit canvasPreviewChanged();
        return;
    }
    if (auto clip = currentSelectionClip()) stroke->setSelectionClip(std::move(*clip));
    stroke->setSample(stroke->canvasSample(warp->image(), QPointF()), true);
    // A point every twentieth of the tip's width covers what every dab did.
    const double spacing = std::max(1.0, warp->diameter() * 0.05);
    std::optional<QPointF> kept;
    const QList<QPointF>& points = warp->points();
    for (qsizetype index = 0; index < points.size(); ++index) {
        const QPointF point = points[index];
        if (kept && index < points.size() - 1 && std::hypot(point.x() - kept->x(), point.y() - kept->y()) < spacing) continue;
        stroke->append(point);
        kept = point;
    }
    stroke->flush();
    commitStroke(stroke, blurToolModeName(warp->mode()));
}

void EditorSession::cancelBrushStroke() {
    if (gradient_) {
        cancelGradient();
        return;
    }
    if (warp_) {
        warp_.reset();
        emit canvasPreviewChanged();
        return;
    }
    if (!brush_) return;
    brush_.reset();
    brushAnchor_.reset();
    brushPointer_.reset();
    emit canvasPreviewChanged();
}

void EditorSession::setBrushSettings(BrushSettings settings) {
    const auto finite = [](double value, double fallback) { return std::isfinite(value) ? value : fallback; };
    settings.diameter = std::clamp(std::round(finite(settings.diameter, 40)), 1.0, 2000.0);
    settings.hardness = std::clamp(finite(settings.hardness, 1), 0.0, 1.0);
    settings.opacity = std::clamp(finite(settings.opacity, 1), 0.01, 1.0);
    settings.smoothing = std::clamp(finite(settings.smoothing, 0), 0.0, 100.0);
    settings.blurRadius = std::clamp(finite(settings.blurRadius, 5), 0.5, 50.0);
    const BrushSettings& old = brushSettings_;
    if (old.diameter == settings.diameter && old.hardness == settings.hardness && old.opacity == settings.opacity &&
        old.smoothing == settings.smoothing && old.color == settings.color && old.pressureSize == settings.pressureSize &&
        old.pressureOpacity == settings.pressureOpacity && old.antialiased == settings.antialiased &&
        old.blurRadius == settings.blurRadius)
        return;
    brushSettings_ = settings;
    emit brushSettingsChanged();
}

void EditorSession::setBrushErasing(bool erasing) {
    if (brushErasing_ == erasing) return;
    brushErasing_ = erasing;
    emit brushSettingsChanged();
}

void EditorSession::changeBrushSize(bool increase) {
    if (brush_) return;
    BrushSettings settings = brushSettings_;
    const double current = settings.diameter;
    // A step of a fifth, but always at least a pixel, so the smallest brushes stay in reach.
    settings.diameter = increase ? std::max(current + 1, std::round(current * 1.2)) : std::min(current - 1, std::round(current / 1.2));
    setBrushSettings(settings);
}

void EditorSession::changeBrushHardness(bool increase) {
    if (brush_) return;
    BrushSettings settings = brushSettings_;
    // To the next quarter up or down, so 80% goes to 100% or 75%.
    const double quarter = settings.hardness * 4;
    const double step = increase ? std::floor(quarter + 0.001) + 1 : std::ceil(quarter - 0.001) - 1;
    settings.hardness = std::clamp(step, 0.0, 4.0) / 4;
    setBrushSettings(settings);
}

void EditorSession::setSpotHealingMode(SpotHealingMode mode) {
    if (spotHealingMode_ == mode) return;
    spotHealingMode_ = mode;
    emit brushSettingsChanged();
}

void EditorSession::setSpotHealingSample(SampleLayers sample) {
    if (spotHealingSample_ == sample) return;
    spotHealingSample_ = sample;
    emit brushSettingsChanged();
}

void EditorSession::setBlurSample(SampleLayers sample) {
    if (blurSample_ == sample || isPainting()) return;
    blurSample_ = sample;
    emit brushSettingsChanged();
}

void EditorSession::setEyedropperSample(SampleLayers sample) {
    if (eyedropperSample_ == sample) return;
    eyedropperSample_ = sample;
    emit brushSettingsChanged();
}

void EditorSession::setBlurMode(BlurToolMode mode) {
    if (blurMode_ == mode || isPainting()) return;
    blurMode_ = mode;
    emit brushSettingsChanged();
}

void EditorSession::setBlurRadius(double radius) {
    BrushSettings settings = brushSettings_;
    settings.blurRadius = radius;
    setBrushSettings(settings);
}

void EditorSession::setCloneSettings(const CloneSettings& settings) {
    if (cloneSettings_ == settings) return;
    cloneSettings_ = settings;
    emit brushSettingsChanged();
}

void EditorSession::setCloneSource(QPointF point) {
    if (!std::isfinite(point.x()) || !std::isfinite(point.y())) return;
    cloneSource_ = point;
    cloneOffset_.reset();
    emit brushSettingsChanged();
}

std::optional<QPointF> EditorSession::cloneStrokeOffset(QPointF point) const {
    if (!cloneSource_) return std::nullopt;
    if (cloneSettings_.aligned && cloneOffset_) return cloneOffset_;
    return QPointF(std::round(cloneSource_->x() - point.x()), std::round(cloneSource_->y() - point.y()));
}

std::optional<QPointF> EditorSession::cloneSamplePoint(QPointF point) const {
    if (!cloneSource_) return std::nullopt;
    if (!cloneOffset_ || !(cloneSettings_.aligned || brush_)) return cloneSource_;
    return point + *cloneOffset_;
}

void EditorSession::cycleRetouchMode(PaintTool tool) {
    if (isPainting()) return;
    switch (tool) {
    case PaintTool::SpotHealing: setSpotHealingMode(SpotHealingMode((int(spotHealingMode_) + 1) % 3)); break;
    case PaintTool::Blur: setBlurMode(BlurToolMode((int(blurMode_) + 1) % 3)); break;
    case PaintTool::CloneStamp: {
        CloneSettings settings = cloneSettings_;
        settings.sample = nextSampleLayers(settings.sample);
        setCloneSettings(settings);
        break;
    }
    case PaintTool::Brush: setBrushErasing(!brushErasing_); break;
    }
}

std::optional<QPointF> EditorSession::shiftLineStart() const {
    if (!lastBrushPoint_ || !document_ || lastBrushPoint_->second != document_->activeLayerID) return std::nullopt;
    return lastBrushPoint_->first;
}

} // namespace pe

namespace pe {

// MARK: - Colors

QColor EditorSession::paletteColor(bool background) const {
    if (isMaskSelected()) return (background ? !maskPaintWhite_ : maskPaintWhite_) ? QColor(Qt::white) : QColor(Qt::black);
    return background ? backgroundColor_ : brushSettings_.color;
}

void EditorSession::setPaletteColor(const QColor& color, bool background) {
    if (!canEditPalette() || !color.isValid()) return;
    if (isMaskSelected()) {
        // A mask is painted black or white: whichever this color is nearer.
        const bool white = qGray(color.rgb()) >= 128;
        const bool next = background ? !white : white;
        if (next != maskPaintWhite_) {
            maskPaintWhite_ = next;
            emit paletteChanged();
        }
        return;
    }
    const QColor rgb(color.toRgb().red(), color.toRgb().green(), color.toRgb().blue());
    if (background) {
        if (backgroundColor_ == rgb) return;
        backgroundColor_ = rgb;
    } else {
        if (brushSettings_.color == rgb) return;
        brushSettings_.color = rgb;
        emit brushSettingsChanged();
    }
    emit paletteChanged();
}

void EditorSession::swapPaletteColors() {
    if (!canEditPalette()) return;
    if (isMaskSelected()) {
        maskPaintWhite_ = !maskPaintWhite_;
        emit paletteChanged();
        return;
    }
    const QColor old = brushSettings_.color;
    setPaletteColor(backgroundColor_, false);
    setPaletteColor(old, true);
}

void EditorSession::resetPaletteColors() {
    if (!canEditPalette()) return;
    if (isMaskSelected()) {
        if (maskPaintWhite_) {
            maskPaintWhite_ = false;
            emit paletteChanged();
        }
        return;
    }
    setPaletteColor(Qt::black, false);
    setPaletteColor(Qt::white, true);
}

void EditorSession::openColorPicker(bool background) {
    if (!canEditPalette() || isMaskSelected()) return;
    colorPicker_ = std::make_unique<ColorPickerState>(background, background ? backgroundColor_ : brushSettings_.color);
    emit colorPickerChanged();
}

void EditorSession::closeColorPicker(bool commit) {
    if (!colorPicker_) return;
    if (pickerShape_) {
        closeShapeColorPicker(commit);
        return;
    }
    if (pickerVector_) {
        closeVectorColorPicker(commit);
        return;
    }
    if (std::exchange(pickerText_, false)) {
        const QColor color = colorPicker_->color();
        colorPicker_.reset();
        if (commit) changeTextStyle([&](TextStyle& style, int start, int length) { style.setColor(color, start, length); });
        emit colorPickerChanged();
        return;
    }
    const std::unique_ptr<ColorPickerState> picker = std::move(colorPicker_);
    // On an effect's color: OK sets it on the effect being edited.
    if (const auto effect = std::exchange(pickerEffect_, std::nullopt)) {
        if (commit) changeEffects([&](LayerEffects& effects) { effects.setColor(*effect, picker->color()); });
        emit colorPickerChanged();
        emit canvasPreviewChanged();
        return;
    }
    if (commit) setPaletteColor(picker->color(), picker->background());
    emit colorPickerChanged();
}

void EditorSession::sampleIntoColorPicker(const QColor& color) {
    if (!colorPicker_ || !color.isValid()) return;
    colorPicker_->pick(color);
    emit colorPickerChanged();
    if (pickerEffect_ || pickerShape_ || pickerVector_) emit canvasPreviewChanged();
}

void EditorSession::sampleForeground(const QColor& color) {
    if (!color.isValid()) return;
    if (colorPicker_) sampleIntoColorPicker(color);
    else if (canEditPalette() && color != foregroundColor()) setPaletteColor(color, false);
}

void EditorSession::setShowsSampleRing(bool shows) {
    if (showsSampleRing_ == shows) return;
    showsSampleRing_ = shows;
    emit viewOptionsChanged();
}

} // namespace pe
