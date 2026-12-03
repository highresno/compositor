#include "document/SubjectRemoval.h"
#include "document/LightMath.h"

#include <QObject>
#include <algorithm>
#include <cmath>

namespace pe {

BackgroundSettings BackgroundSettings::normalized() const {
    BackgroundSettings s = *this;
    const auto clamp = [](double v, double low, double high, double fallback) { return std::isfinite(v) ? std::clamp(v, low, high) : fallback; };
    s.refine = clamp(refine, 0, 40, 12);
    s.contrast = clamp(contrast, 0, 100, 25);
    s.shiftEdge = clamp(shiftEdge, -10, 10, 0);
    return s;
}

QString backgroundQualityName(BackgroundQuality quality) {
    return quality == BackgroundQuality::Advanced ? QStringLiteral("Advanced") : QStringLiteral("Basic");
}

namespace {

using light::Plane;

// Mean over a (2r+1)² square, as two running-sum passes: the cost doesn't grow with the radius.
std::vector<float> box(const std::vector<float>& source, int width, int height, int radius) {
    const float span = float(radius * 2 + 1);
    std::vector<float> pass(source.size()), result(source.size());
    light::rows(height, [&](int y) {
        const float* src = source.data() + size_t(y) * size_t(width);
        float* out = pass.data() + size_t(y) * size_t(width);
        double sum = 0;
        for (int x = -radius; x <= radius; ++x) sum += src[std::clamp(x, 0, width - 1)];
        for (int x = 0; x < width; ++x) {
            out[x] = float(sum / span);
            sum -= src[std::clamp(x - radius, 0, width - 1)];
            sum += src[std::clamp(x + radius + 1, 0, width - 1)];
        }
    });
    light::rows(width, [&](int x) {
        const auto at = [&](int y) { return pass[size_t(std::clamp(y, 0, height - 1)) * size_t(width) + size_t(x)]; };
        double sum = 0;
        for (int y = -radius; y <= radius; ++y) sum += at(y);
        for (int y = 0; y < height; ++y) {
            result[size_t(y) * size_t(width) + size_t(x)] = float(sum / span);
            sum -= at(y - radius);
            sum += at(y + radius + 1);
        }
    });
    return result;
}

// The gray levels of `image` at `size`, 0–1; a clear pixel reads as black.
std::vector<float> levels(const QImage& image, QSize size) {
    QImage gray = image.format() == QImage::Format_Grayscale8 ? image : image.convertToFormat(QImage::Format_RGBA8888_Premultiplied)
                                                                             .convertToFormat(QImage::Format_Grayscale8);
    if (gray.size() != size) gray = gray.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    std::vector<float> result(size_t(size.width()) * size_t(size.height()));
    for (int y = 0; y < size.height(); ++y) {
        const uchar* row = gray.constScanLine(y);
        for (int x = 0; x < size.width(); ++x) result[size_t(y) * size_t(size.width()) + size_t(x)] = row[x] / 255.0f;
    }
    return result;
}

QImage grayImage(const std::vector<float>& values, QSize size) {
    QImage image(size, QImage::Format_Grayscale8);
    for (int y = 0; y < size.height(); ++y) {
        uchar* row = image.scanLine(y);
        for (int x = 0; x < size.width(); ++x)
            row[x] = uchar(std::clamp(int(values[size_t(y) * size_t(size.width()) + size_t(x)] * 255 + 0.5f), 0, 255));
    }
    return image;
}

QSize limited(QSize size, int limit) {
    const double factor = std::min(1.0, double(limit) / std::max(size.width(), size.height()));
    return QSize(std::max(1, int(std::lround(size.width() * factor))), std::max(1, int(std::lround(size.height() * factor))));
}

} // namespace

std::vector<float> GuidedMatte::filter(const std::vector<float>& mask, const std::vector<float>& guide, int width, int height, int radius,
                                       float epsilon) {
    const size_t count = size_t(width) * size_t(height);
    const std::vector<float> meanGuide = box(guide, width, height, radius);
    const std::vector<float> meanMask = box(mask, width, height, radius);
    std::vector<float> squares(count), products(count);
    for (size_t i = 0; i < count; ++i) {
        squares[i] = guide[i] * guide[i];
        products[i] = guide[i] * mask[i];
    }
    const std::vector<float> meanSquares = box(squares, width, height, radius);
    const std::vector<float> meanProducts = box(products, width, height, radius);
    std::vector<float> slope(count), offset(count);
    for (size_t i = 0; i < count; ++i) {
        const float variance = meanSquares[i] - meanGuide[i] * meanGuide[i];
        const float covariance = meanProducts[i] - meanGuide[i] * meanMask[i];
        slope[i] = covariance / (variance + epsilon);
        offset[i] = meanMask[i] - slope[i] * meanGuide[i];
    }
    const std::vector<float> meanSlope = box(slope, width, height, radius);
    const std::vector<float> meanOffset = box(offset, width, height, radius);
    std::vector<float> result(count);
    for (size_t i = 0; i < count; ++i) result[i] = std::clamp(meanSlope[i] * guide[i] + meanOffset[i], 0.0f, 1.0f);
    return result;
}

QImage GuidedMatte::refine(const QImage& mask, const QImage& guide, double radius, int limit) {
    const QSize full = guide.size();
    const QSize size = limited(full, limit);
    const double factor = double(size.width()) / full.width();
    const int steps = std::max(1, int(std::lround(radius * factor)));
    const QImage small = grayImage(filter(levels(mask, size), levels(guide, size), size.width(), size.height(), steps, 1e-4f), size);
    return small.size() == full ? small : small.scaled(full, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

QImage SubjectRemoval::mask(const QImage& image, const QImage& subject, const BackgroundSettings& settings, int limit) {
    if (image.isNull() || subject.isNull()) return {};
    const BackgroundSettings s = settings.normalized();
    const QSize full = image.size();
    // Basic is the subject mask as it comes; everything below is Advanced.
    if (s.quality == BackgroundQuality::Basic || (s.refine == 0 && s.shiftEdge == 0 && s.contrast == 0))
        return grayImage(levels(subject, full), full);
    const QSize size = limited(full, limit);
    const double factor = double(size.width()) / full.width();
    std::vector<float> values = levels(subject, size);
    if (s.refine > 0)
        values = GuidedMatte::filter(values, levels(image, size), size.width(), size.height(), std::max(1, int(std::lround(s.refine * factor))), 1e-4f);
    if (s.shiftEdge != 0) {
        // A blur then a hard cut at the matching level moves the edge by the blur's reach.
        Plane plane(size.width(), size.height());
        plane.values = values;
        light::blurPlane(plane, std::abs(s.shiftEdge) * factor / 2);
        const float level = s.shiftEdge < 0 ? 0.75f : 0.25f;
        for (size_t i = 0; i < values.size(); ++i) values[i] = std::clamp((plane.values[i] - level) / 0.001f, 0.0f, 1.0f);
    }
    if (s.contrast > 0) {
        // 0 leaves the mask as it is; 100 is a hard cut at the middle.
        const float slope = float(1 / std::max(0.02, 1 - s.contrast / 100 * 0.98));
        for (float& v : values) v = std::clamp(slope * v + (1 - slope) / 2, 0.0f, 1.0f);
    }
    const QImage small = grayImage(values, size);
    return small.size() == full ? small : small.scaled(full, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

QImage SubjectRemoval::combined(const QImage& mask, const QImage& existing) {
    if (existing.isNull() || existing.size() != mask.size()) return mask;
    const QImage other = existing.convertToFormat(QImage::Format_Grayscale8);
    QImage result = mask.convertToFormat(QImage::Format_Grayscale8);
    for (int y = 0; y < result.height(); ++y) {
        uchar* row = result.scanLine(y);
        const uchar* under = other.constScanLine(y);
        for (int x = 0; x < result.width(); ++x) row[x] = uchar((row[x] * under[x] + 127) / 255);
    }
    return result;
}

QImage SubjectRemoval::cutOut(const QImage& image, const QImage& subject, const BackgroundSettings& settings) {
    // The preview refines on a copy at most this big, so dragging a slider stays responsive.
    const QImage hiding = mask(image, subject, settings, 1400);
    if (hiding.isNull()) return {};
    QImage result = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    for (int y = 0; y < result.height(); ++y) {
        uchar* row = result.scanLine(y);
        const uchar* keep = hiding.constScanLine(y);
        for (int x = 0; x < result.width(); ++x)
            for (int c = 0; c < 4; ++c) row[x * 4 + c] = uchar((row[x * 4 + c] * keep[x] + 127) / 255);
    }
    return result.convertToFormat(image.format());
}

QString SubjectRemoval::noSubjectMessage() {
    return QObject::tr("No foreground subject was detected in this layer. Try an image with a more distinct subject.");
}

} // namespace pe
