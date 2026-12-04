#include "document/EditorSession.h"
#include "document/MagicWand.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace pe {

namespace {

bool near(const int rgb[3], const QList<std::array<uchar, 3>>& colors, int fuzziness) {
    for (const auto& c : colors)
        if (std::abs(rgb[0] - c[0]) <= fuzziness && std::abs(rgb[1] - c[1]) <= fuzziness && std::abs(rgb[2] - c[2]) <= fuzziness) return true;
    return false;
}

// Which pixels are near an included color and not an excluded one, matched unpremultiplied (WandPixels.c
// color_range_mask): Grayscale8, 255 where selected. Clear pixels match nothing.
QImage colorRangeMask(const QImage& source, const EditorSession::ColorRangeEdit& edit) {
    const QImage image = source.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    QImage mask(image.size(), QImage::Format_Grayscale8);
    const int fuzziness = int(std::lround(edit.fuzziness));
    for (int y = 0; y < image.height(); ++y) {
        const uchar* row = image.constScanLine(y);
        uchar* out = mask.scanLine(y);
        for (int x = 0; x < image.width(); ++x) {
            const uchar* px = row + x * 4;
            bool matches = false;
            if (px[3]) {
                int rgb[3];
                for (int c = 0; c < 3; ++c) rgb[c] = (px[c] * 255 + px[3] / 2) / px[3];
                matches = near(rgb, edit.include, fuzziness) && !near(rgb, edit.exclude, fuzziness);
            }
            if (edit.invert) matches = !matches;
            out[x] = matches ? 255 : 0;
        }
    }
    return mask;
}

} // namespace

bool EditorSession::canSelectColorRange() const { return document_ && !colorRange_ && canEditSelection(); }

void EditorSession::beginColorRange() {
    if (!canSelectColorRange()) return;
    commitTransform();
    ColorRangeEdit edit;
    edit.image = sampledPixels(SampleLayers::All);
    edit.original = document_->selection;
    colorRange_ = std::move(edit);
    emit colorRangeChanged();
}

bool EditorSession::sampleColorRange(QPointF point, bool shift, bool alt) {
    if (!colorRange_ || !std::isfinite(point.x()) || !std::isfinite(point.y())) return false;
    const QImage& image = colorRange_->image;
    const int px = int(std::floor(point.x())), py = int(std::floor(point.y()));
    if (!image.rect().contains(px, py)) return false;
    // The straight color there, averaged over the 3 × 3 pixels around it.
    const QImage around = image.copy(px - 1, py - 1, 3, 3).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    int sums[4] = {0, 0, 0, 0};
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x)
            for (int c = 0; c < 4; ++c) sums[c] += around.constScanLine(y)[x * 4 + c];
    if (sums[3] <= 0) return false;
    std::array<uchar, 3> color{};
    for (int c = 0; c < 3; ++c) color[c] = uchar(std::min(255, (sums[c] * 255 + sums[3] / 2) / sums[3]));
    switch (alt ? HueSample::Remove : shift ? HueSample::Add : colorRange_->sampleMode) {
    case HueSample::Replace:
        colorRange_->include = {color};
        colorRange_->exclude.clear();
        break;
    case HueSample::Add: colorRange_->include.append(color); break;
    case HueSample::Remove: colorRange_->exclude.append(color); break;
    }
    updateColorRange();
    return true;
}

void EditorSession::setColorRangeFuzziness(double value) {
    if (!colorRange_) return;
    const double clamped = std::clamp(std::round(value), ColorRangeEdit::minFuzziness, ColorRangeEdit::maxFuzziness);
    if (clamped == colorRange_->fuzziness) return;
    colorRange_->fuzziness = clamped;
    updateColorRange();
}

void EditorSession::setColorRangeInvert(bool on) {
    if (!colorRange_ || colorRange_->invert == on) return;
    colorRange_->invert = on;
    updateColorRange();
}

void EditorSession::setColorRangeSampleMode(HueSample mode) {
    if (!colorRange_) return;
    colorRange_->sampleMode = mode;
    emit colorRangeChanged();
}

// The selection as the colors make it, shown without an undo step.
void EditorSession::updateColorRange() {
    if (!colorRange_ || !document_) return;
    ColorRangeEdit& edit = *colorRange_;
    edit.error.clear();
    if (!edit.hasColors()) {
        edit.preview = {};
        document_->selection = edit.original;
    } else {
        edit.preview = colorRangeMask(edit.image, edit);
        const TracedOutline traced = MagicWand::outline(edit.preview);
        if (!traced.error.isEmpty()) {
            edit.error = traced.error;
        } else if (traced.path.isEmpty()) {
            document_->selection.reset();
        } else {
            Selection selection;
            selection.path = traced.path;
            selection.antialiased = selectionAntialiased;
            document_->selection = selection;
        }
    }
    emit colorRangeChanged();
    emit documentChanged();
}

void EditorSession::commitColorRange() {
    if (!colorRange_ || !document_) return;
    const ColorRangeEdit edit = *std::exchange(colorRange_, std::nullopt);
    const std::optional<Selection> result = document_->selection;
    document_->selection = edit.original;
    if (edit.hasColors() && edit.error.isEmpty()) {
        if (result) setSelection(result, QStringLiteral("Color Range"));
        else deselect();
    }
    emit colorRangeChanged();
    emit documentChanged();
}

void EditorSession::cancelColorRange() {
    if (!colorRange_ || !document_) return;
    document_->selection = colorRange_->original;
    colorRange_.reset();
    emit colorRangeChanged();
    emit documentChanged();
}

} // namespace pe
