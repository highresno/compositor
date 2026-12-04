#include "document/EditorSession.h"
#include "document/LightEffects.h"
#include "document/AdjustmentJson.h"
#include "document/Flatten.h"

#include <QPainter>
#include <QtConcurrent/QtConcurrentRun>
#include <QRandomGenerator>
#include <cmath>

// Image › Adjustments on the active layer (Levels.swift LevelsEdit, HueSaturation.swift HueSaturationEdit and
// Filters.swift FilterEdit for the rest, from Compositor, MIT): the dialog edits settings, the canvas shows them on the
// layer's untouched pixels, and OK writes them in as one undo step.
namespace pe {

namespace {

FilterJob filterJob(const EditorSession::AdjustmentEdit& edit) {
    FilterJob job;
    job.canvasSides = edit.canvasSides;
    job.frame = edit.frame;
    job.fillsClear = edit.startedEmpty;
    job.toPixels = edit.pixelToDocument.inverted();
    job.hole = edit.clip ? &*edit.clip : nullptr;
    job.seed = edit.settings.filter.noiseSeed;
    job.subject = edit.subject;
    job.depth = edit.depth;
    return job;
}

} // namespace

void EditorSession::moveProgressiveBlur(std::optional<QPointF> start, std::optional<QPointF> end) {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::ProgressiveBlur) return;
    AdjustmentSettings settings = adjustment_->settings;
    if (start) settings.filter.progressiveStart = start;
    if (end) settings.filter.progressiveEnd = end;
    updateAdjustment(settings, adjustment_->preview);
}

void EditorSession::moveVolumetricLight(QPointF point) {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::VolumetricLight) return;
    AdjustmentSettings settings = adjustment_->settings;
    settings.filter.volumetric.center = point;
    updateAdjustment(settings, adjustment_->preview);
}

void EditorSession::moveRGBSplitCenter(QPointF point) {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::RGBSplit || !adjustment_->settings.filter.rgbSplitRadial) return;
    AdjustmentSettings settings = adjustment_->settings;
    settings.filter.rgbSplitCenter = point;
    updateAdjustment(settings, adjustment_->preview);
}

bool EditorSession::canRepeatLastFilter() const {
    return lastFilter_ && canFilter(lastFilter_->kind) && !adjustment_;
}

void EditorSession::repeatLastFilter() {
    if (!canRepeatLastFilter()) return;
    const AdjustmentSettings settings = *lastFilter_;
    if (!beginAdjustment(settings.kind)) return;
    AdjustmentSettings again = settings;
    again.filter.noiseSeed = adjustment_->settings.filter.noiseSeed;
    adjustment_->settings = again;
    commitAdjustment();
}

bool EditorSession::canAdjustColors() const {
    if (adjustment_ || !canPaint() || isMaskSelected()) return false;
    const Layer* layer = activeLayer();
    return layer && !layer->isGroup && !layer->hasAdjustment() && !layer->image.isNull();
}

bool EditorSession::canContentAwareFill() const {
    if (!canAdjustColors() || !document_ || !document_->selection || document_->selection->isEmpty()) return false;
    const Layer* layer = activeLayer();
    return layer && !layer->mask;
}

bool EditorSession::canFilter(AdjustmentKind kind) const {
    if (kind == AdjustmentKind::ContentAwareFill) return canContentAwareFill();
    if (canAdjustColors()) return true;
    // Vignette also starts an empty layer, framing the canvas.
    if (kind != AdjustmentKind::Vignette || adjustment_ || !canPaint() || isMaskSelected()) return false;
    const Layer* layer = activeLayer();
    return layer && !layer->isGroup && !layer->hasAdjustment() && layer->image.isNull() && !layer->transform.size.isEmpty();
}

bool EditorSession::beginAdjustment(AdjustmentKind kind) {
    if (kind == AdjustmentKind::Invert) {
        invertPixels();
        return false;
    }
    commitTransform();
    if (isFilter(kind) ? !canFilter(kind) : !canAdjustColors()) {
        if (const QString refusal = paintRefusal(); !refusal.isEmpty()) emit paintRefused(refusal);
        return false;
    }
    finishOpacityEdit();
    const Layer& layer = *activeLayer();
    AdjustmentEdit edit;
    edit.layerID = layer.id;
    edit.layerKey = layer.image.cacheKey();
    edit.layerTransform = layer.transform;
    edit.original = layer.image;
    // An empty layer has no pixels until something is put on it; Vignette starts it with clear ones covering the canvas.
    if (edit.original.isNull()) {
        edit.startedEmpty = true;
        edit.original = QImage(std::max(1, int(std::lround(layer.transform.size.width()))),
                               std::max(1, int(std::lround(layer.transform.size.height()))), QImage::Format_RGBA8888_Premultiplied);
        edit.original.fill(Qt::transparent);
        edit.transform = layer.transform;
    }
    edit.layerImage = edit.original;
    edit.pixelToDocument = layerToDocument(layer.transform, edit.original.size());
    edit.clip = currentSelectionClip();
    edit.settings.kind = kind;
    // Each application its own grain or noise pattern (FilterEdit's seed); a filter opens as it was last applied.
    edit.settings.grain.seed = QRandomGenerator::global()->generate();
    if (isFilter(kind)) {
        edit.settings.filter = filterSettings_;
        edit.settings.filter.noiseSeed = QRandomGenerator::global()->generate();
        // The sides at the canvas's edge, which a blur carries on past (Filters.swift canvasSides).
        if (document_) {
            const QRectF canvas(QPointF(0, 0), QSizeF(document_->size()));
            const QSizeF size = edit.original.size();
            const auto atEdge = [&](QPointF pixel) {
                const QPointF point = edit.pixelToDocument.map(pixel);
                return point.x() <= 0.5 || point.y() <= 0.5 || point.x() >= canvas.width() - 0.5 || point.y() >= canvas.height() - 0.5;
            };
            if (atEdge({0, size.height() / 2})) edit.canvasSides |= FilterJob::Left;
            if (atEdge({size.width(), size.height() / 2})) edit.canvasSides |= FilterJob::Right;
            if (atEdge({size.width() / 2, 0})) edit.canvasSides |= FilterJob::Top;
            if (atEdge({size.width() / 2, size.height()})) edit.canvasSides |= FilterJob::Bottom;
            if (edit.startedEmpty) edit.frame = edit.pixelToDocument.inverted().mapRect(canvas);
            // Progressive Blur starts sharp a third of the way down the layer's visible part, blurring to its foot; RGB
            // Split's center starts in its middle, reaching to its corners.
            QRectF shown = edit.pixelToDocument.mapRect(QRectF(QPointF(0, 0), size)).intersected(canvas);
            if (shown.isEmpty()) shown = canvas;
            FilterSettings& f = edit.settings.filter;
            f.progressiveStart = QPointF(shown.center().x(), shown.top() + shown.height() * 0.35);
            f.progressiveEnd = QPointF(shown.center().x(), shown.bottom());
            f.rgbSplitCenter = shown.center();
            f.rgbSplitReach = std::max(1.0, std::hypot(shown.width(), shown.height()) / 2);
        }
    }
    // Rim Light, Volumetric Light and Remove Background: the subject (and the depth) found once, as the panel opens;
    // the light starts on the layer's brightest area.
    const bool lights = needsSubject(kind);
    if (lights) edit.subject = SubjectFinder::fromTransparency(edit.original);
    if (kind == AdjustmentKind::VolumetricLight)
        edit.settings.filter.volumetric.center = edit.pixelToDocument.map(LightEffects::brightestPoint(edit.original));
    if (kind == AdjustmentKind::Levels)
        edit.histogram = Adjustments::histogram(edit.original, edit.pixelToDocument, edit.clip ? &*edit.clip : nullptr);
    adjustment_ = std::move(edit);
    if (lights) findSubject();
    renderAdjustmentPreview();
    emit adjustmentChanged();
    return true;
}

// The models take seconds, so they look off the main thread, the layer's transparency standing in until they answer
// (the original's Volumetric Light also lights from a guess until its depth model is ready).
void EditorSession::findSubject() {
    if (!adjustment_) return;
    const AdjustmentKind kind = adjustment_->settings.kind;
    const bool subject = SubjectFinder::hasSubjectModel();
    const bool depth = kind == AdjustmentKind::VolumetricLight && SubjectFinder::hasDepthModel();
    if (!subject && !depth) return;
    adjustment_->finding = true;
    const QImage image = adjustment_->original;
    const qint64 key = adjustment_->layerKey;
    auto* watcher = new QFutureWatcher<Found>(this);
    finding_ = watcher;
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, key, kind] {
        watcher->deleteLater();
        if (finding_ == watcher) finding_ = nullptr;
        if (!adjustment_ || !adjustment_->finding || adjustment_->layerKey != key || adjustment_->settings.kind != kind) return;
        takeFound(watcher->result());
        renderAdjustmentPreview();
        emit adjustmentChanged();
    });
    watcher->setFuture(QtConcurrent::run([image, subject, depth] {
        Found found;
        if (subject) found.subject = SubjectFinder::subject(image);
        if (depth) found.depth = SubjectFinder::depth(image);
        return found;
    }));
}

bool EditorSession::canExtractDepth() const {
    return adjustment_ && adjustment_->settings.kind == AdjustmentKind::VolumetricLight && !adjustment_->layerEdit &&
           !adjustment_->finding && !adjustment_->depth.isNull() && canEditLayers();
}

bool EditorSession::extractDepth() {
    if (!canExtractDepth()) return false;
    const QImage map = LightEffects::depthMap(adjustment_->depth, adjustment_->subject, adjustment_->settings.filter.volumetric);
    const QUuid sourceID = adjustment_->layerID;
    const LayerTransform placement = adjustment_->transform.value_or(adjustment_->layerTransform);
    cancelAdjustment();
    const Layer* source = document_ ? document_->layer(sourceID) : nullptr;
    if (map.isNull() || !source || !placement.isValid()) return false;
    Layer layer;
    layer.id = QUuid::createUuid();
    layer.name = QStringLiteral("Depth");
    layer.parentID = source->parentID;
    layer.image = map.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    layer.transform = placement;
    edit(QStringLiteral("Extract Depth"), [&](Document& doc) {
        const int index = doc.indexOf(sourceID);
        if (index < 0) return;
        doc.layers.insert(index + 1, layer);
        doc.activeLayerID = layer.id;
    });
    selectLayers({layer.id}, layer.id);
    return true;
}

void EditorSession::takeFound(const Found& found) {
    if (!adjustment_) return;
    if (!found.subject.isNull()) adjustment_->subject = found.subject;
    if (!found.depth.isNull()) adjustment_->depth = found.depth;
    adjustment_->finding = false;
}

void EditorSession::refindSubject() {
    if (!adjustment_ || adjustment_->finding) return;
    const AdjustmentKind kind = adjustment_->settings.kind;
    if (!needsSubject(kind)) return;
    findSubject();
    emit adjustmentChanged();
}

// Camera Raw previews at full size (Filters.swift prepared: native detail through slider drags), and measures the
// graded pixels for its histogram before any clipping paint.
void EditorSession::renderCameraRawPreview(AdjustmentEdit& edit) {
    CameraRawView& view = edit.cameraRaw;
    if (!view.brightness) view.brightness = CameraRaw::brightness(edit.original);
    const CameraRawSettings rendered = edit.settings.filter.cameraRaw.showing(view.shown);
    FilterJob job = filterJob(edit);
    job.cameraRaw.brightness = view.brightness;
    AdjustmentSettings grade = edit.settings;
    grade.filter.cameraRaw = rendered;
    const bool active = edit.preview && edit.settings.isValid();
    QImage graded = active ? Adjustments::apply(edit.original, grade, {}, 1, job) : edit.original;
    if (graded.isNull()) graded = edit.original;
    view.scope = CameraRawScope::make(graded);
    QImage shown = graded;
    if (active) {
        if (view.clipping || view.sharpenMask || view.visualizedPoint(rendered) >= 0) {
            job.cameraRaw.clipping = view.clipping;
            job.cameraRaw.sharpenMask = view.sharpenMask;
            job.cameraRaw.visualizePointColor = view.visualizedPoint(rendered);
            shown = Adjustments::apply(edit.original, grade, {}, 1, job);
        } else if (view.showsShadowClipping || view.showsHighlightClipping) {
            shown = CameraRaw::clippingOverlay(graded, view.showsShadowClipping, view.showsHighlightClipping);
        }
    }
    if (!active || (shown.cacheKey() == edit.original.cacheKey())) {
        edit.shown = QImage();
        return;
    }
    if (edit.clip) shown = Adjustments::blendThroughSelection(shown, edit.original, edit.pixelToDocument, *edit.clip);
    edit.shown = shown;
}

// Pads the layer out so a blur has somewhere to spread, on the sides that aren't at the canvas's edge; only ever grows,
// so easing the amount back off doesn't rebuild anything (FilterEdit.growForBlur). Not for a masked layer, whose mask
// covers its pixels as they are.
void EditorSession::growForFilter(AdjustmentEdit& edit) {
    const auto kind = filterKind(edit.settings.kind);
    const Layer* layer = document_ ? document_->layer(edit.layerID) : nullptr;
    if (!kind || !layer || layer->mask || edit.startedEmpty) return;
    const QSize size = edit.layerImage.size();
    int left = 0, right = 0, top = 0, bottom = 0, room = 0;
    if (*kind == Filters::Kind::ContentAwareFill) {
        // Content-Aware Fill covers all of the selection on the canvas, past the layer's edge too (growingTo: area).
        if (edit.grownMargin || !edit.clip || !document_ || !document_->selection) return;
        const QRectF area = document_->selection->path.boundingRect().intersected(QRectF(QPointF(0, 0), QSizeF(document_->size())));
        if (area.isEmpty()) return;
        const QRectF inPixels = layerToDocument(edit.layerTransform, size).inverted().mapRect(area);
        left = std::max(0, int(std::ceil(-inPixels.left() - 0.01)));
        top = std::max(0, int(std::ceil(-inPixels.top() - 0.01)));
        right = std::max(0, int(std::ceil(inPixels.right() - size.width() - 0.01)));
        bottom = std::max(0, int(std::ceil(inPixels.bottom() - size.height() - 0.01)));
        room = 1;
    } else {
        room = int(std::ceil(Filters::margin(*kind, edit.settings.filter)));
        if (room <= edit.grownMargin) return;
        left = edit.canvasSides & FilterJob::Left ? 0 : room, right = edit.canvasSides & FilterJob::Right ? 0 : room;
        top = edit.canvasSides & FilterJob::Top ? 0 : room, bottom = edit.canvasSides & FilterJob::Bottom ? 0 : room;
    }
    if (!(left || right || top || bottom)) return;
    const QSize grown(size.width() + left + right, size.height() + top + bottom);
    if (grown.width() > DocumentLimits::maxSide || grown.height() > DocumentLimits::maxSide
        || qint64(grown.width()) * grown.height() > DocumentLimits::maxSurfacePixels)
        return;
    QImage padded(grown, edit.layerImage.format());
    padded.fill(Qt::transparent);
    {
        QPainter painter(&padded);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.drawImage(left, top, edit.layerImage);
    }
    const QTransform toDocument = layerToDocument(edit.layerTransform, size);
    LayerTransform placed = edit.layerTransform;
    placed.size = QSizeF(grown.width() * edit.layerTransform.size.width() / size.width(),
                         grown.height() * edit.layerTransform.size.height() / size.height());
    const QPointF middle = toDocument.map(QPointF(-left + grown.width() / 2.0, -top + grown.height() / 2.0));
    placed.origin = middle - QPointF(placed.size.width() / 2, placed.size.height() / 2);
    edit.original = padded;
    edit.transform = placed;
    edit.pixelToDocument = layerToDocument(placed, grown);
    edit.grownMargin = room;
}

void EditorSession::renderAdjustmentPreview() {
    if (!adjustment_) return;
    AdjustmentEdit& edit = *adjustment_;
    if (edit.layerEdit) {
        const QUuid id = edit.layerID;
        const QJsonObject record = AdjustmentJson::encode(edit.settings, edit.originalRecord);
        this->edit(QStringLiteral("Adjustment"), [&](Document& doc) {
            if (Layer* layer = doc.layer(id)) layer->extra.insert(QStringLiteral("adjustment"), record);
        });
        return;
    }
    if (edit.settings.kind == AdjustmentKind::CameraRaw) {
        renderCameraRawPreview(edit);
        emit canvasPreviewChanged();
        return;
    }
    if (!edit.preview || edit.settings.isIdentity() || !edit.settings.isValid()) {
        edit.shown = QImage();
    } else {
        growForFilter(edit);
        // The slow ones preview on a smaller copy, which looks the same since their sizes are proportions of the
        // picture (Filters.swift previewLimit); OK runs them at full size.
        const QImage* source = &edit.original;
        QImage small;
        FilterJob job = filterJob(edit);
        QTransform mapping = edit.pixelToDocument;
        edit.previewScaled = false;
        if (const auto kind = filterKind(edit.settings.kind); kind && Filters::isSlow(*kind)) {
            constexpr int previewLimit = 1024;
            const int side = std::max(edit.original.width(), edit.original.height());
            if (side > previewLimit) {
                small = edit.original.scaled(edit.original.size() * (double(previewLimit) / side), Qt::KeepAspectRatio, Qt::SmoothTransformation);
                source = &small;
                mapping = layerToDocument(edit.transform.value_or(edit.layerTransform), small.size());
                job.toPixels = mapping.inverted();
                job.scale = double(small.width()) / edit.original.width();
                edit.previewScaled = true;
            }
        }
        QImage result = Adjustments::apply(*source, edit.settings, {}, 1, job);
        edit.failed = result.isNull();
        if (edit.failed) {
            edit.shown = QImage();
            emit canvasPreviewChanged();
            return;
        }
        if (edit.clip) result = Adjustments::blendThroughSelection(result, *source, mapping, *edit.clip);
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
    next.filter = next.filter.normalized();
    if (next == adjustment_->settings && preview == adjustment_->preview) return;
    adjustment_->settings = next;
    adjustment_->preview = preview;
    renderAdjustmentPreview();
    emit adjustmentChanged();
}

void EditorSession::cancelAdjustment() {
    if (!adjustment_) return;
    if (adjustment_->layerEdit) {
        const QUuid id = adjustment_->layerID;
        const QJsonObject record = adjustment_->originalRecord;
        adjustment_.reset();
        hueTarget_.reset();
        edit(QStringLiteral("Adjustment"), [&](Document& doc) {
            if (Layer* layer = doc.layer(id)) layer->extra.insert(QStringLiteral("adjustment"), record);
        });
        endEdit();
        emit adjustmentChanged();
        return;
    }
    adjustment_.reset();
    hueTarget_.reset();
    emit canvasPreviewChanged();
    emit adjustmentChanged();
}

void EditorSession::commitAdjustment() {
    if (!adjustment_) return;
    if (adjustment_->layerEdit) {
        adjustment_.reset();
        hueTarget_.reset();
        endEdit();
        emit adjustmentChanged();
        return;
    }
    // OK while a model is still looking: its answer is waited for, so the result is what the finished preview shows.
    if (adjustment_->finding && finding_) {
        finding_->waitForFinished();
        takeFound(finding_->result());
        adjustment_->shown = QImage();
    }
    AdjustmentEdit job = std::move(*adjustment_);
    adjustment_.reset();
    if (job.settings.kind == AdjustmentKind::CameraRaw) {
        // What OK writes is the grade as the preview shows it: a hidden section's amounts left out, no clipping paint.
        job.settings.filter.cameraRaw = job.settings.filter.cameraRaw.showing(job.cameraRaw.shown);
        if (job.cameraRaw.hasOverlay(job.settings.filter.cameraRaw)) job.shown = QImage();
    }
    hueTarget_.reset();
    const Layer* layer = document_ ? document_->layer(job.layerID) : nullptr;
    // Only onto the pixels the dialog opened on.
    if (layer && layer->image.cacheKey() == job.layerKey && !job.settings.isIdentity() && job.settings.isValid()) {
        // Remove Background hides the background behind a layer mask rather than erasing it.
        if (job.settings.kind == AdjustmentKind::RemoveBackground) {
            if (job.subject.isNull()) emit paintRefused(SubjectRemoval::noSubjectMessage());
            else commitBackgroundMask(job);
            emit canvasPreviewChanged();
            emit adjustmentChanged();
            return;
        }
        const bool fresh = !job.preview || job.shown.isNull() || job.previewScaled;
        if (fresh) growForFilter(job);
        QImage result = fresh ? Adjustments::apply(job.original, job.settings, {}, 1, filterJob(job)) : job.shown;
        if (result.isNull()) {
            emit paintRefused(Filters::failureMessage(filterKind(job.settings.kind).value_or(Filters::Kind::ContentAwareFill)));
            emit canvasPreviewChanged();
            emit adjustmentChanged();
            return;
        }
        if (fresh && job.clip) result = Adjustments::blendThroughSelection(result, job.original, job.pixelToDocument, *job.clip);
        const QUuid id = job.layerID;
        const std::optional<LayerTransform> placed = job.transform;
        edit(adjustmentName(job.settings.kind), [&](Document& doc) {
            if (Layer* target = doc.layer(id)) {
                target->image = result;
                if (placed) target->transform = *placed;
            }
        });
        if (isFilter(job.settings.kind) && job.settings.kind != AdjustmentKind::ContentAwareFill) {
            lastFilter_ = job.settings;
            filterSettings_ = job.settings.filter;
        }
    }
    emit canvasPreviewChanged();
    emit adjustmentChanged();
}

// Remove Background as a layer mask (Filters.swift commitBackgroundMask): the subject stays white, the background
// black. A mask already on the layer is kept, hiding whatever either one hides; with a selection, only the selected
// part of the mask changes. The pixels stay, so the background can be painted back at any time.
void EditorSession::commitBackgroundMask(const AdjustmentEdit& job) {
    const Layer* layer = document_ ? document_->layer(job.layerID) : nullptr;
    if (!layer) return;
    const QImage& source = job.layerImage;
    QImage existing;
    if (layer->mask) {
        existing = layer->mask->pixels.convertToFormat(QImage::Format_Grayscale8);
        if (existing.size() != source.size()) existing = existing.scaled(source.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    QImage made = SubjectRemoval::combined(SubjectRemoval::mask(source, job.subject, job.settings.filter.background), existing);
    if (made.isNull()) return;
    if (job.clip) {
        QImage base = existing;
        if (base.isNull()) {
            base = QImage(source.size(), QImage::Format_Grayscale8);
            base.fill(Qt::white);
        }
        made = Adjustments::blendThroughSelection(made, base, layerToDocument(job.layerTransform, source.size()), *job.clip);
    }
    const QUuid id = job.layerID;
    const bool before = isMaskSelected();
    maskTarget_ = id;
    edit(adjustmentName(AdjustmentKind::RemoveBackground), [&](Document& doc) {
        if (Layer* target = doc.layer(id)) target->mask = LayerMask{made, true};
    });
    lastFilter_ = job.settings;
    filterSettings_ = job.settings.filter;
    if (before != isMaskSelected()) emit activeLayerChanged();
    emit paletteChanged();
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

QUuid EditorSession::addAdjustmentLayer(AdjustmentKind kind) {
    if (!document_ || document_->layers.size() >= DocumentLimits::maxLayers || adjustment_) return {};
    commitTransform();
    finishOpacityEdit();
    AdjustmentSettings settings;
    settings.kind = kind;
    if (kind == AdjustmentKind::GradientMap) {
        settings.gradientMap.shadows = paletteColor(false).toRgb();
        settings.gradientMap.highlights = paletteColor(true).toRgb();
    }
    if (kind == AdjustmentKind::Grain) settings.grain.seed = QRandomGenerator::global()->generate();
    if (kind == AdjustmentKind::AddNoise) settings.filter.noiseSeed = QRandomGenerator::global()->generate();
    settings.filter.radius = 10;
    Layer layer;
    settings.filter.radius = 10;
    layer.id = QUuid::createUuid();
    layer.name = AdjustmentJson::kindName(kind);
    layer.transform.size = QSizeF(document_->width, document_->height);
    layer.extra.insert(QStringLiteral("adjustment"), AdjustmentJson::encode(settings));
    if (const Layer* active = activeLayer()) layer.parentID = active->isGroup ? active->id : active->parentID;
    if (!layer.parentID.isNull()) collapsed_.remove(layer.parentID);
    const int index = document_->indexOf(document_->activeLayerID);
    edit(QStringLiteral("New %1 Adjustment").arg(AdjustmentJson::kindName(kind)), [&](Document& doc) {
        doc.layers.insert(index >= 0 ? index + 1 : int(doc.layers.size()), layer);
        doc.activeLayerID = layer.id;
    });
    return layer.id;
}

std::optional<AdjustmentSettings> EditorSession::layerAdjustment(const QUuid& id) const {
    const Layer* layer = document_ ? document_->layer(id) : nullptr;
    if (!layer || !layer->hasAdjustment()) return std::nullopt;
    return AdjustmentJson::decode(layer->extra.value(QStringLiteral("adjustment")).toObject());
}

bool EditorSession::canEditLayerAdjustment() const {
    const Layer* layer = activeLayer();
    if (adjustment_ || !layer || editDepth_ > 0) return false;
    const auto settings = layerAdjustment(layer->id);
    return settings && settings->kind != AdjustmentKind::Invert;
}

bool EditorSession::beginLayerAdjustmentEdit(const QUuid& id) {
    if (adjustment_ || !document_ || editDepth_ > 0) return false;
    const auto settings = layerAdjustment(id);
    if (!settings || settings->kind == AdjustmentKind::Invert) return false;
    commitTransform();
    finishOpacityEdit();
    // What's under it: it and everything above hidden.
    Document under = *document_;
    const int index = under.indexOf(id);
    for (int i = index; i < under.layers.size(); ++i)
        if (!under.layers[i].isGroup) under.layers[i].visible = false;
    AdjustmentEdit edit;
    edit.layerID = id;
    edit.layerEdit = true;
    edit.originalRecord = document_->layer(id)->extra.value(QStringLiteral("adjustment")).toObject();
    edit.settings = *settings;
    if (settings->kind == AdjustmentKind::Levels || settings->kind == AdjustmentKind::HueSaturation) {
        edit.original = flattenDocument(under);
        if (settings->kind == AdjustmentKind::Levels) edit.histogram = Adjustments::histogram(edit.original);
    }
    adjustment_ = std::move(edit);
    beginEdit(QStringLiteral("Edit %1 Adjustment").arg(AdjustmentJson::kindName(settings->kind)));
    emit adjustmentChanged();
    return true;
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
