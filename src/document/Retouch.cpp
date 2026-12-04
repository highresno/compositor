#include "document/Retouch.h"

#include "document/Flatten.h"

#include <QPainter>
#include <algorithm>
#include <cmath>

namespace pe {

QString spotHealingModeName(SpotHealingMode mode) {
    switch (mode) {
    case SpotHealingMode::ContentAware: return QStringLiteral("Content-Aware");
    case SpotHealingMode::CreateTexture: return QStringLiteral("Create Texture");
    case SpotHealingMode::ProximityMatch: return QStringLiteral("Proximity Match");
    }
    return {};
}

QString blurToolModeName(BlurToolMode mode) {
    switch (mode) {
    case BlurToolMode::Liquify: return QStringLiteral("Liquify");
    case BlurToolMode::Blur: return QStringLiteral("Blur");
    case BlurToolMode::Smudge: return QStringLiteral("Smudge");
    }
    return {};
}

WarpStroke::WarpStroke(const Layer& layer, QSize canvas, BlurToolMode mode, const BrushSettings& settings)
    : layerID_(layer.id), mode_(mode), diameter_(std::max(2.0, settings.diameter)), hardness_(std::clamp(settings.hardness, 0.0, 0.98)),
      strength_(std::clamp(settings.opacity, 0.01, 1.0)) {
    // A blank layer starts clear: there is nothing to move until setSource gives Smudge other layers' pixels.
    if (canvas.isEmpty() || (!layer.image.isNull() && !layer.transform.isValid())) return;
    image_ = QImage(canvas, QImage::Format_ARGB32_Premultiplied);
    if (image_.isNull()) return;
    image_.fill(Qt::transparent);
    if (!layer.image.isNull()) {
        QPainter painter(&image_);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, layer.transform.sampling != Sampling::Nearest);
        painter.setTransform(layerToDocument(layer.transform, layer.image.size()));
        painter.drawImage(QPointF(0, 0), layer.image);
    }
    if (layer.mask && !layer.mask->pixels.isNull()) {
        mask_ = QImage(canvas, QImage::Format_Grayscale8);
        if (mask_.isNull()) return;
        mask_.fill(Qt::white);
        QPainter masking(&mask_);
        masking.setRenderHint(QPainter::SmoothPixmapTransform);
        masking.setTransform(layerToDocument(maskTransform(layer), layer.mask->pixels.size()));
        masking.drawImage(QPointF(0, 0), layer.mask->pixels.convertToFormat(QImage::Format_Grayscale8));
    }
}

void WarpStroke::setSource(const QImage& canvasImage) {
    if (!isValid() || last_ || canvasImage.size() != image_.size()) return;
    image_ = canvasImage.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

// How much a dab moves pixels at a distance `u` (0 center, 1 rim) from its center.
float WarpStroke::weight(float u) const {
    if (u >= 1) return 0;
    const float h = float(hardness_);
    if (u <= h) return 1;
    const float t = (1 - u) / (1 - h);
    return t * t * (3 - 2 * t);
}

QRectF WarpStroke::append(QPointF point) {
    if (!isValid() || !std::isfinite(point.x()) || !std::isfinite(point.y())) return {};
    if (!last_) {
        last_ = point;
        if (mode_ == BlurToolMode::Smudge) pickUp(point);
        return {};
    }
    const QPointF from = *last_;
    const double distance = std::hypot(point.x() - from.x(), point.y() - from.y());
    // Smudge steps a pixel apart (a little more for a huge brush), so its steps run together into one smear.
    const double spacing = std::max(1.0, diameter_ * (mode_ == BlurToolMode::Smudge ? 0.005 : 0.025));
    if (distance < spacing) return {};
    const int steps = int(std::ceil(distance / spacing));
    QRect changed;
    QPointF previous = from;
    for (int step = 1; step <= steps; ++step) {
        const double t = double(step) / steps;
        const QPointF next = from + (point - from) * t;
        changed = changed.united(mode_ == BlurToolMode::Smudge ? smudge(next) : push(previous, next));
        points_.append(next);
        previous = next;
    }
    last_ = point;
    return QRectF(changed);
}

void WarpStroke::pickUp(QPointF center) {
    const int r = radius(), side = 2 * r + 1, width = image_.width(), height = image_.height();
    carried_.assign(size_t(side) * size_t(side) * 4, 0);
    const int cx = int(std::lround(center.x())), cy = int(std::lround(center.y()));
    for (int dy = -r; dy <= r; ++dy) {
        const int y = cy + dy;
        if (y < 0 || y >= height) continue;
        const uchar* row = image_.constScanLine(y);
        for (int dx = -r; dx <= r; ++dx) {
            const int x = cx + dx;
            if (x < 0 || x >= width) continue;
            const size_t c = (size_t(dy + r) * side + size_t(dx + r)) * 4;
            for (int k = 0; k < 4; ++k) carried_[c + k] = row[x * 4 + k];
        }
    }
}

QRect WarpStroke::smudge(QPointF center) {
    const int r = radius(), side = 2 * r + 1, width = image_.width(), height = image_.height();
    const int cx = int(std::lround(center.x())), cy = int(std::lround(center.y()));
    const float keep = float(strength_), invR = float(1 / (diameter_ / 2));
    for (int dy = -r; dy <= r; ++dy) {
        const int y = cy + dy;
        if (y < 0 || y >= height) continue;
        uchar* row = image_.scanLine(y);
        for (int dx = -r; dx <= r; ++dx) {
            const int x = cx + dx;
            if (x < 0 || x >= width) continue;
            const float w = weight(std::sqrt(float(dx * dx + dy * dy)) * invR);
            if (w <= 0) continue;
            const size_t c = (size_t(dy + r) * side + size_t(dx + r)) * 4;
            for (int k = 0; k < 4; ++k) {
                const float under = row[x * 4 + k];
                // What was under the brush at the last dab, laid down here at the smudge's strength; the brush then
                // carries what it just left, and nothing older, so no ghost copies trail it.
                const float painted = under + (carried_[c + k] - under) * w * keep;
                row[x * 4 + k] = uchar(std::clamp(std::round(painted), 0.0f, 255.0f));
                carried_[c + k] = painted;
            }
            // Premultiplied colors never exceed their alpha.
            const uchar alpha = row[x * 4 + 3];
            for (int k = 0; k < 3; ++k) row[x * 4 + k] = std::min(row[x * 4 + k], alpha);
        }
    }
    return QRect(cx - r, cy - r, side, side).intersected(image_.rect());
}

// Forward warp: pixels under the brush move with it, most at its center, fading to none at its rim.
QRect WarpStroke::push(QPointF a, QPointF b) {
    const int r = radius(), width = image_.width(), height = image_.height();
    const float mx = float((b.x() - a.x()) * strength_), my = float((b.y() - a.y()) * strength_);
    const int margin = int(std::ceil(std::max(std::abs(mx), std::abs(my)))) + 2;
    const int cx = int(std::lround(b.x())), cy = int(std::lround(b.y()));
    // The area as it was before this dab, which the dab samples from.
    const int x0 = std::max(0, cx - r - margin), x1 = std::min(width - 1, cx + r + margin);
    const int y0 = std::max(0, cy - r - margin), y1 = std::min(height - 1, cy + r + margin);
    if (x0 > x1 || y0 > y1) return {};
    const int cw = x1 - x0 + 1, ch = y1 - y0 + 1;
    if (cw < 2 || ch < 2) return {};
    scratch_.resize(size_t(cw) * size_t(ch) * 4);
    for (int y = 0; y < ch; ++y) {
        const uchar* row = image_.constScanLine(y + y0) + size_t(x0) * 4;
        std::copy_n(row, size_t(cw) * 4, scratch_.begin() + ptrdiff_t(size_t(y) * size_t(cw) * 4));
    }
    const float invR = float(1 / (diameter_ / 2));
    for (int dy = -r; dy <= r; ++dy) {
        const int y = cy + dy;
        if (y < y0 || y > y1) continue;
        uchar* row = image_.scanLine(y);
        for (int dx = -r; dx <= r; ++dx) {
            const int x = cx + dx;
            if (x < x0 || x > x1) continue;
            const float w = weight(std::sqrt(float(dx * dx + dy * dy)) * invR);
            if (w <= 0) continue;
            // A bilinear sample of the old pixels, from behind the brush's travel.
            const float sx = std::clamp(float(x - x0) - mx * w, 0.0f, float(cw - 1));
            const float sy = std::clamp(float(y - y0) - my * w, 0.0f, float(ch - 1));
            const int ix = std::min(cw - 2, int(sx)), iy = std::min(ch - 2, int(sy));
            const float fx = sx - ix, fy = sy - iy;
            const size_t s00 = (size_t(iy) * cw + ix) * 4, s10 = s00 + 4, s01 = s00 + size_t(cw) * 4, s11 = s01 + 4;
            for (int k = 0; k < 4; ++k) {
                const float top = scratch_[s00 + k] + (scratch_[s10 + k] - scratch_[s00 + k]) * fx;
                const float bottom = scratch_[s01 + k] + (scratch_[s11 + k] - scratch_[s01 + k]) * fx;
                row[x * 4 + k] = uchar(std::clamp(std::round(top + (bottom - top) * fy), 0.0f, 255.0f));
            }
        }
    }
    return QRect(cx - r, cy - r, 2 * r + 1, 2 * r + 1).intersected(image_.rect());
}

} // namespace pe
