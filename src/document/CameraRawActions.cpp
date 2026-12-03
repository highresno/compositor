// Camera Raw Filter's panel and canvas tools on the session (CameraRaw.swift's EditorSession extension and
// CameraRawReset.swift, from Compositor, MIT).

#include "document/EditorSession.h"

#include <algorithm>
#include <cmath>

namespace pe {

namespace {

// The straight color (0–1) of `image`'s pixel under a document point, or none outside it or over a clear pixel.
std::optional<std::array<double, 3>> sample(const QImage& image, const QTransform& pixelToDocument, QPointF documentPoint) {
    if (image.isNull()) return std::nullopt;
    const QPointF pixel = pixelToDocument.inverted().map(documentPoint);
    const QPoint at(int(std::floor(pixel.x())), int(std::floor(pixel.y())));
    if (!image.rect().contains(at)) return std::nullopt;
    const QColor color = image.pixelColor(at);
    if (color.alpha() == 0) return std::nullopt;
    return std::array<double, 3>{color.redF(), color.greenF(), color.blueF()};
}

struct Sampled {
    double tone, hue, saturation, luminance;
};

Sampled describe(const std::array<double, 3>& c) {
    const double high = std::max({c[0], c[1], c[2]}), low = std::min({c[0], c[1], c[2]});
    return {0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2], CameraRaw::hueDegrees(c[0], c[1], c[2]), high == 0 ? 0 : (high - low) / high,
            (high + low) / 2};
}

// A point in the layer's own pixels as 0–1 image coordinates from the lower left, as the guides keep them.
std::optional<QPointF> normalizedPoint(const EditorSession::AdjustmentEdit& edit, QPointF documentPoint) {
    const QPointF pixel = edit.pixelToDocument.inverted().map(documentPoint);
    const QSize size = edit.original.size();
    if (pixel.x() < 0 || pixel.y() < 0 || pixel.x() >= size.width() || pixel.y() >= size.height()) return std::nullopt;
    return QPointF(pixel.x() / size.width(), 1 - pixel.y() / size.height());
}

} // namespace

void EditorSession::setCameraRawGroupShown(CameraRawGroup group, bool shown) {
    updateCameraRawView([&](CameraRawView& view) { view.shown[size_t(group)] = shown; });
}

// A section back to its defaults shows again, since its eye only appears while it changes something: left hidden, the
// next change to it would be made unseen.
void EditorSession::resetCameraRaw(CameraRawGroup group) {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::CameraRaw) return;
    CameraRawView& view = adjustment_->cameraRaw;
    view.shown[size_t(group)] = true;
    if (group == CameraRawGroup::Mixer) view.pointIndex = 0;
    if (group == CameraRawGroup::Geometry) view.guideDraft.reset();
    AdjustmentSettings settings = adjustment_->settings;
    settings.filter.cameraRaw = settings.filter.cameraRaw.resetting(group);
    if (settings == adjustment_->settings) {
        renderAdjustmentPreview();
        emit adjustmentChanged();
        return;
    }
    updateAdjustment(settings, adjustment_->preview);
}

void EditorSession::updateCameraRawView(const std::function<void(CameraRawView&)>& change) {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::CameraRaw) return;
    CameraRawView& view = adjustment_->cameraRaw;
    const auto before = std::tuple(view.shown, view.clipping, view.sharpenMask, view.showsShadowClipping, view.showsHighlightClipping,
                                   view.visualizedPoint(adjustment_->settings.filter.cameraRaw));
    change(view);
    const auto after = std::tuple(view.shown, view.clipping, view.sharpenMask, view.showsShadowClipping, view.showsHighlightClipping,
                                  view.visualizedPoint(adjustment_->settings.filter.cameraRaw));
    if (before != after) renderAdjustmentPreview();
    emit adjustmentChanged();
}

void EditorSession::applyCameraRawAutoWhiteBalance() {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::CameraRaw) return;
    AdjustmentSettings settings = adjustment_->settings;
    settings.filter.cameraRaw.whiteBalance = CameraRawWhiteBalance::Auto;
    if (const auto solved = CameraRaw::autoBalance(adjustment_->original)) {
        settings.filter.cameraRaw.temperature = solved->first;
        settings.filter.cameraRaw.tint = solved->second;
    }
    updateAdjustment(settings, adjustment_->preview);
}

bool EditorSession::cameraRawCanvasPress(QPointF point) {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::CameraRaw) return false;
    AdjustmentEdit& edit = *adjustment_;
    CameraRawView& view = edit.cameraRaw;
    const QImage& graded = edit.shown.isNull() ? edit.original : edit.shown;
    if (view.samplesWhiteBalance) {
        // The clicked pixel of the original layer becomes neutral.
        if (const auto c = sample(edit.original, edit.pixelToDocument, point)) {
            if (const auto solved = CameraRaw::neutralize(c->at(0), c->at(1), c->at(2))) {
                AdjustmentSettings settings = edit.settings;
                settings.filter.cameraRaw.temperature = solved->first;
                settings.filter.cameraRaw.tint = solved->second;
                settings.filter.cameraRaw.whiteBalance = CameraRawWhiteBalance::Custom;
                updateAdjustment(settings, edit.preview);
            }
        }
        return true;
    }
    if (view.samplesDefringe) {
        // Centers the purple or green hue range on the clicked fringe color.
        if (const auto c = sample(edit.original, edit.pixelToDocument, point)) {
            const double hue = CameraRaw::hueDegrees(c->at(0), c->at(1), c->at(2));
            AdjustmentSettings settings = edit.settings;
            CameraRawOpticsSettings& optics = settings.filter.cameraRaw.optics;
            constexpr double span = 25;
            if (std::abs(hue - 290) < std::abs(hue - 90)) {
                optics.purpleHueLow = hue - span, optics.purpleHueHigh = hue + span;
                if (optics.purpleAmount == 0) optics.purpleAmount = 50;
            } else {
                optics.greenHueLow = hue - span, optics.greenHueHigh = hue + span;
                if (optics.greenAmount == 0) optics.greenAmount = 50;
            }
            optics = optics.normalized();
            updateAdjustment(settings, edit.preview);
        }
        return true;
    }
    if (view.samplesPointColor) {
        if (const auto c = sample(graded, edit.pixelToDocument, point)) {
            const Sampled s = describe(*c);
            AdjustmentSettings settings = edit.settings;
            std::vector<CameraRawPointColor>& points = settings.filter.cameraRaw.mixer.points;
            CameraRawPointColor color;
            color.hue = s.hue, color.saturation = s.saturation, color.luminance = s.luminance;
            if (view.pointIndex >= 0 && view.pointIndex < int(points.size())) {
                const CameraRawPointColor& old = points[size_t(view.pointIndex)];
                color.hueShift = old.hueShift, color.saturationShift = old.saturationShift, color.luminanceShift = old.luminanceShift;
                points[size_t(view.pointIndex)] = color;
            } else if (int(points.size()) < CameraRawMixerSettings::maximumPoints) {
                points.push_back(color);
                view.pointIndex = int(points.size()) - 1;
            }
            updateAdjustment(settings, edit.preview);
        }
        return true;
    }
    if (view.targetsCurve || view.targetsMixer) {
        if (const auto c = sample(graded, edit.pixelToDocument, point)) {
            const Sampled s = describe(*c);
            view.drag = CameraRawView::Drag{point.y(), edit.settings.filter.cameraRaw, s.tone, s.hue};
        }
        return true;
    }
    if (view.drawingGuide) {
        if (const auto p = normalizedPoint(edit, point)) view.guideDraft = std::pair(*p, *p);
        emit adjustmentChanged();
        return true;
    }
    return false;
}

void EditorSession::cameraRawCanvasDrag(QPointF point) {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::CameraRaw) return;
    AdjustmentEdit& edit = *adjustment_;
    CameraRawView& view = edit.cameraRaw;
    if (view.guideDraft) {
        if (const auto p = normalizedPoint(edit, point)) view.guideDraft->second = *p;
        emit adjustmentChanged();
        return;
    }
    if (!view.drag) return;
    // Up raises what's under the pointer, down lowers it, in the curve region or the colors it falls in.
    const CameraRawView::Drag& drag = *view.drag;
    const double delta = (drag.startY - point.y()) * 0.35;
    AdjustmentSettings settings = edit.settings;
    CameraRawSettings& raw = settings.filter.cameraRaw;
    raw = drag.settings;
    if (view.targetsCurve) {
        if (!view.pointCurve) {
            double& value = raw.curve.regionValue(drag.settings.curve.region(drag.tone));
            value = std::clamp(value + delta, -100.0, 100.0);
        } else {
            raw.curve = drag.settings.curve.nudged(view.pointChannel, drag.tone, delta / 100);
        }
    } else if (view.targetsMixer) {
        const auto weights = CameraRawMixerSettings::weights(drag.hue);
        std::array<double, 8>& values = view.mixerTab == 0 ? raw.mixer.hue : view.mixerTab == 1 ? raw.mixer.saturation : raw.mixer.luminance;
        for (size_t i = 0; i < 8; ++i)
            if (weights[i] > 0) values[i] = std::clamp(values[i] + delta * weights[i], -100.0, 100.0);
    }
    updateAdjustment(settings, edit.preview);
}

void EditorSession::cameraRawCanvasRelease() {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::CameraRaw) return;
    AdjustmentEdit& edit = *adjustment_;
    CameraRawView& view = edit.cameraRaw;
    view.drag.reset();
    if (const auto draft = view.guideDraft) {
        view.guideDraft.reset();
        AdjustmentSettings settings = edit.settings;
        settings.filter.cameraRaw.geometry.guides.push_back({draft->first.x(), draft->first.y(), draft->second.x(), draft->second.y()});
        settings.filter.cameraRaw.geometry.upright = CameraRawUpright::Guided;
        updateAdjustment(settings, edit.preview);
        emit adjustmentChanged();
    }
}

void EditorSession::updateCameraRawReadout(std::optional<QPointF> point) {
    if (!adjustment_ || adjustment_->settings.kind != AdjustmentKind::CameraRaw) return;
    AdjustmentEdit& edit = *adjustment_;
    std::optional<std::array<int, 3>> readout;
    if (point) {
        if (const auto c = sample(edit.shown.isNull() ? edit.original : edit.shown, edit.pixelToDocument, *point))
            readout = std::array<int, 3>{int(std::lround(c->at(0) * 255)), int(std::lround(c->at(1) * 255)), int(std::lround(c->at(2) * 255))};
    }
    if (readout == edit.cameraRaw.readout) return;
    edit.cameraRaw.readout = readout;
    emit cameraRawReadoutChanged();
}

} // namespace pe
