#include "document/EditorSession.h"
#include "document/Flatten.h"

#include <QRandomGenerator>
#include <cmath>

// Image › Adjustments on the active layer (Levels.swift LevelsEdit, HueSaturation.swift HueSaturationEdit and
// Filters.swift FilterEdit for the rest, from Compositor, MIT): the dialog edits settings, the canvas shows them on the
// layer's untouched pixels, and OK writes them in as one undo step.
namespace pe {

bool EditorSession::canAdjustColors() const {
    if (adjustment_ || !canPaint() || isMaskSelected()) return false;
    const Layer* layer = activeLayer();
    return layer && !layer->isGroup && !layer->hasAdjustment() && !layer->image.isNull();
}

bool EditorSession::beginAdjustment(AdjustmentKind kind) {
    if (kind == AdjustmentKind::Invert) {
        invertPixels();
        return false;
    }
    commitTransform();
    if (!canAdjustColors()) {
        if (const QString refusal = paintRefusal(); !refusal.isEmpty()) emit paintRefused(refusal);
        return false;
    }
    finishOpacityEdit();
    const Layer& layer = *activeLayer();
    AdjustmentEdit edit;
    edit.layerID = layer.id;
    edit.original = layer.image;
    edit.pixelToDocument = layerToDocument(layer.transform, layer.image.size());
    edit.clip = currentSelectionClip();
    edit.settings.kind = kind;
    // Each application its own grain pattern (FilterEdit's seed).
    edit.settings.grain.seed = QRandomGenerator::global()->generate();
    if (kind == AdjustmentKind::Levels)
        edit.histogram = Adjustments::histogram(edit.original, edit.pixelToDocument, edit.clip ? &*edit.clip : nullptr);
    adjustment_ = std::move(edit);
    renderAdjustmentPreview();
    emit adjustmentChanged();
    return true;
}

void EditorSession::renderAdjustmentPreview() {
    if (!adjustment_) return;
    AdjustmentEdit& edit = *adjustment_;
    if (!edit.preview || edit.settings.isIdentity() || !edit.settings.isValid()) {
        edit.shown = QImage();
    } else {
        QImage result = Adjustments::apply(edit.original, edit.settings);
        if (edit.clip) result = Adjustments::blendThroughSelection(result, edit.original, edit.pixelToDocument, *edit.clip);
        edit.shown = result;
    }
    emit canvasPreviewChanged();
}

void EditorSession::updateAdjustment(const AdjustmentSettings& settings, bool preview) {
    if (!adjustment_) return;
    AdjustmentSettings next = settings;
    next.kind = adjustment_->settings.kind;
    next.levels.ranges[size_t(next.levels.channel)] = next.levels.current().normalized();
    next.exposure = next.exposure.normalized();
    if (next == adjustment_->settings && preview == adjustment_->preview) return;
    adjustment_->settings = next;
    adjustment_->preview = preview;
    renderAdjustmentPreview();
    emit adjustmentChanged();
}

void EditorSession::cancelAdjustment() {
    if (!adjustment_) return;
    adjustment_.reset();
    hueTarget_.reset();
    emit canvasPreviewChanged();
    emit adjustmentChanged();
}

void EditorSession::commitAdjustment() {
    if (!adjustment_) return;
    AdjustmentEdit job = std::move(*adjustment_);
    adjustment_.reset();
    hueTarget_.reset();
    const Layer* layer = document_ ? document_->layer(job.layerID) : nullptr;
    // Only onto the pixels the dialog opened on.
    if (layer && layer->image.cacheKey() == job.original.cacheKey() && !job.settings.isIdentity() && job.settings.isValid()) {
        QImage result = job.preview && !job.shown.isNull() ? job.shown : Adjustments::apply(job.original, job.settings);
        if (job.shown.isNull() && job.clip)
            result = Adjustments::blendThroughSelection(result, job.original, job.pixelToDocument, *job.clip);
        const QUuid id = job.layerID;
        edit(adjustmentName(job.settings.kind), [&](Document& doc) {
            if (Layer* target = doc.layer(id)) target->image = result;
        });
    }
    emit canvasPreviewChanged();
    emit adjustmentChanged();
}

void EditorSession::autoLevelsAdjustment(LevelsAuto mode) {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::Levels) return;
    AdjustmentSettings settings = adjustment_->settings;
    const LevelsChannel channel = settings.levels.channel;
    settings.levels = autoLevels(mode, adjustment_->histogram);
    settings.levels.channel = channel;
    updateAdjustment(settings, adjustment_->preview);
}

bool EditorSession::sampleLevelsAdjustment(QPointF documentPoint, LevelsSample mode) {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::Levels || !document_) return false;
    if (!QRectF(QPointF(0, 0), QSizeF(document_->size())).contains(documentPoint)) return false;
    const QImage& original = adjustment_->original;
    const QPointF pixel = adjustment_->pixelToDocument.inverted().map(documentPoint);
    const QPoint at(int(std::floor(pixel.x())), int(std::floor(pixel.y())));
    if (!original.rect().contains(at)) return false;
    const QColor color = QColor::fromRgba64(qUnpremultiply(original.pixelColor(at).rgba64()));
    if (color.alpha() == 0) return false;
    AdjustmentSettings settings = adjustment_->settings;
    settings.levels = sampleLevels(settings.levels, {color.redF(), color.greenF(), color.blueF()}, mode);
    updateAdjustment(settings, adjustment_->preview);
    return true;
}

void EditorSession::setAdjustmentSampler(std::optional<LevelsSample> levels, std::optional<HueSample> hue, bool targeting) {
    if (!adjustment_) return;
    adjustment_->levelsSample = levels;
    adjustment_->hueSample = hue;
    adjustment_->hueTargeting = targeting;
    emit adjustmentChanged();
}

bool EditorSession::adjustmentSamplerArmed() const {
    return adjustment_ && (adjustment_->levelsSample || adjustment_->hueSample || adjustment_->hueTargeting);
}

namespace {

// The hue of a color shown on the canvas; near-neutral colors have none (HueSaturation.swift sampledHue).
std::optional<double> hueOf(const QColor& color) {
    const QColor hsv = color.toHsv();
    if (!(hsv.hsvSaturationF() > 0.02) || hsv.hsvHueF() < 0) return std::nullopt;
    return hsv.hsvHueF() * 360;
}

} // namespace

bool EditorSession::sampleHueRange(const QColor& color, HueSample mode) {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::HueSaturation) return false;
    AdjustmentSettings settings = adjustment_->settings;
    HueSaturationSettings& hs = settings.hueSaturation;
    const auto hue = hueOf(color);
    if (hs.range == ColorRange::Master || hs.colorize || !hue) return false;
    HueBand band = hs.band();
    switch (mode) {
    case HueSample::Replace: band = band.centered(*hue); break;
    case HueSample::Add: band.include(*hue); break;
    case HueSample::Remove: band.exclude(*hue); break;
    }
    hs.setBand(band);
    updateAdjustment(settings, adjustment_->preview);
    return true;
}

std::optional<ColorRange> EditorSession::beginHueTargeting(const QColor& color) {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::HueSaturation || adjustment_->settings.hueSaturation.colorize)
        return std::nullopt;
    const auto hue = hueOf(color);
    if (!hue) return std::nullopt;
    AdjustmentSettings settings = adjustment_->settings;
    HueSaturationSettings& hs = settings.hueSaturation;
    ColorRange best = ColorRange::Reds;
    double bestWeight = -1;
    for (int i = int(ColorRange::Reds); i <= int(ColorRange::Magentas); ++i) {
        const double weight = hs.weight(ColorRange(i), *hue);
        if (weight > bestWeight) {
            bestWeight = weight;
            best = ColorRange(i);
        }
    }
    hs.range = best;
    hueTarget_ = HueTarget{best, hs.adjustments.value(int(best))};
    updateAdjustment(settings, adjustment_->preview);
    return best;
}

void EditorSession::dragHueTargeting(double viewDelta, bool adjustsHue) {
    if (!adjustment_ || !hueTarget_) return;
    AdjustmentSettings settings = adjustment_->settings;
    RangeAdjustment& value = settings.hueSaturation.adjustments[int(hueTarget_->range)];
    if (adjustsHue) value.hue = std::min(180.0, std::max(-180.0, hueTarget_->start.hue + viewDelta / 2));
    else value.saturation = std::min(100.0, std::max(-100.0, hueTarget_->start.saturation + viewDelta / 2));
    updateAdjustment(settings, adjustment_->preview);
}

} // namespace pe
