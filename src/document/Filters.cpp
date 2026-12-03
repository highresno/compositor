#include "document/Filters.h"

#include "pixels/AdjustPixels.h"
#include "pixels/DitherPixels.h"
#include "pixels/LensPixels.h"
#include "pixels/PatchPixels.h"
#include "document/Selection.h"

#include <QFont>
#include <QFontMetricsF>
#include <QObject>
#include <QPainter>

#include <algorithm>
#include <array>
#include <numbers>
#include <cmath>
#include <thread>

// Ported from Compositor (MIT, Robbie Tilton): Filters.swift (PixelFilter.run), NoisePixels.c and AdjustPixels.c
// (adjust_colored_vignette, adjust_tonal_contrast). Core Image's Gaussian blur, motion blur, unsharp mask and bloom
// are rebuilt here on the CPU.
namespace pe {

namespace {

double clampTo(double value, double low, double high, double fallback) {
    return std::isfinite(value) ? std::min(high, std::max(low, value)) : fallback;
}

// Runs `body(first, last)` over `count` rows or columns split across the cores; small jobs on this thread.
template <typename Body>
void inBands(int count, qsizetype work, Body body) {
    const int cores = int(std::max(1u, std::thread::hardware_concurrency()));
    const int bands = work < 65536 ? 1 : std::min(count, cores * 2);
    if (bands <= 1) {
        body(0, count);
        return;
    }
    const int size = (count + bands - 1) / bands;
    std::vector<std::thread> threads;
    threads.reserve(size_t(bands));
    for (int band = 0; band < bands; ++band) {
        const int first = band * size, last = std::min(count, first + size);
        if (first < last) threads.emplace_back([&body, first, last] { body(first, last); });
    }
    for (std::thread& thread : threads) thread.join();
}

// Box widths whose three passes make a Gaussian of `sigma` (Kovesi, "Fast almost-Gaussian filtering").
std::array<int, 3> boxesFor(double sigma) {
    const double ideal = std::sqrt(12 * sigma * sigma / 3 + 1);
    int lower = int(std::floor(ideal));
    if (lower % 2 == 0) --lower;
    const int upper = lower + 2;
    const double m = (12 * sigma * sigma - 3.0 * lower * lower - 12.0 * lower - 9) / (-4.0 * lower - 4);
    const int lowerCount = int(std::lround(m));
    std::array<int, 3> radii{};
    for (int i = 0; i < 3; ++i) radii[size_t(i)] = ((i < lowerCount ? lower : upper) - 1) / 2;
    return radii;
}

// One line blurred in place: `count` pixels `stride` floats apart. Past the start and end the edge pixel carries on
// when `clampStart` / `clampEnd`, else clear.
struct LineBlur {
    double sigma;
    bool exact;
    std::vector<float> kernel; // Exact: weights from the middle out.
    std::array<int, 3> radii{};
    int pad = 0;

    explicit LineBlur(double sigma) : sigma(sigma), exact(sigma < 2.5) {
        if (exact) {
            const int reach = std::max(1, int(std::ceil(sigma * 3)));
            kernel.resize(size_t(reach + 1));
            double total = 0;
            for (int i = 0; i <= reach; ++i) {
                kernel[size_t(i)] = float(std::exp(-0.5 * i * i / (sigma * sigma)));
                total += i ? 2 * kernel[size_t(i)] : kernel[0];
            }
            for (float& w : kernel) w = float(w / total);
            pad = reach;
        } else {
            radii = boxesFor(sigma);
            pad = radii[0] + radii[1] + radii[2];
        }
    }

    void run(float* line, int count, qsizetype stride, bool clampStart, bool clampEnd, std::vector<float>& work,
             std::vector<double>& sums) const {
        const int length = count + 2 * pad;
        work.resize(size_t(length) * 4);
        for (int i = 0; i < length; ++i) {
            const int source = i - pad;
            float* out = work.data() + size_t(i) * 4;
            if (source < 0 && !clampStart) std::fill(out, out + 4, 0.0f);
            else if (source >= count && !clampEnd) std::fill(out, out + 4, 0.0f);
            else {
                const float* in = line + qsizetype(std::clamp(source, 0, count - 1)) * stride;
                std::copy(in, in + 4, out);
            }
        }
        if (exact) {
            const int reach = int(kernel.size()) - 1;
            for (int i = 0; i < count; ++i) {
                const float* middle = work.data() + size_t(i + pad) * 4;
                float total[4] = {0, 0, 0, 0};
                for (int c = 0; c < 4; ++c) total[c] = middle[c] * kernel[0];
                for (int k = 1; k <= reach; ++k) {
                    const float* before = middle - k * 4;
                    const float* after = middle + k * 4;
                    for (int c = 0; c < 4; ++c) total[c] += (before[c] + after[c]) * kernel[size_t(k)];
                }
                std::copy(total, total + 4, line + qsizetype(i) * stride);
            }
            return;
        }
        // Three running-sum box passes over the padded line; what they smear in from its ends stays in the padding.
        sums.resize(size_t(length + 1) * 4);
        for (int radius : radii) {
            if (radius <= 0) continue;
            std::fill(sums.begin(), sums.begin() + 4, 0.0);
            for (int i = 0; i < length; ++i)
                for (int c = 0; c < 4; ++c) sums[size_t(i + 1) * 4 + c] = sums[size_t(i) * 4 + c] + work[size_t(i) * 4 + c];
            const double width = 2.0 * radius + 1;
            for (int i = 0; i < length; ++i) {
                const int low = std::max(0, i - radius), high = std::min(length, i + radius + 1);
                for (int c = 0; c < 4; ++c)
                    work[size_t(i) * 4 + c] = float((sums[size_t(high) * 4 + c] - sums[size_t(low) * 4 + c]) / width);
            }
        }
        for (int i = 0; i < count; ++i) {
            const float* in = work.data() + size_t(i + pad) * 4;
            std::copy(in, in + 4, line + qsizetype(i) * stride);
        }
    }
};

// Premultiplied colors kept within their alpha, alpha within 0–1.
inline void settle(float* p) {
    p[3] = std::clamp(p[3], 0.0f, 1.0f);
    for (int c = 0; c < 3; ++c) p[c] = std::clamp(p[c], 0.0f, p[3]);
}

double rec709(double r, double g, double b) { return 0.2126 * r + 0.7152 * g + 0.0722 * b; }
double unit(double value) { return std::clamp(value, 0.0, 1.0); }
double smooth(double low, double high, double value) {
    const double t = unit((value - low) / (high - low));
    return t * t * (3.0 - 2.0 * t);
}

// NoisePixels.c: a well-mixed 32-bit hash, so neighbouring pixels get unrelated values.
inline quint32 noiseHash(quint32 x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
inline float noiseUnit(quint32 key) { return float(noiseHash(key) >> 8) * (1.0f / 16777216.0f); }

// AdjustPixels.c vignette_mask_at: 0 in the middle of a `width` × `height` frame, 1 past its edges.
double vignetteMask(double px, double py, double width, double height, double midpoint, double roundness, double feather) {
    const double nx = px / width * 2.0 - 1.0, ny = py / height * 2.0 - 1.0;
    const double square = std::max(std::abs(nx), std::abs(ny));
    const double circle = std::hypot(nx, ny) / std::sqrt(2.0);
    const double shape = (1.0 - roundness / 100.0) * 0.5;
    const double distance = circle + (square - circle) * shape;
    const double start = midpoint / 100.0 * 0.85;
    const double soft = std::max(0.05, feather / 100.0);
    const double t = unit((distance - start) / soft);
    return t * t * (3.0 - 2.0 * t);
}

// A pixel of `buffer`, carried on past the clamped sides and clear past the others; bilinear between pixels.
struct Sampler {
    const Filters::Buffer& buffer;
    int sides;

    bool fetch(int x, int y, const float*& out) const {
        if (x < 0) { if (!(sides & FilterJob::Left)) return false; x = 0; }
        if (x >= buffer.width) { if (!(sides & FilterJob::Right)) return false; x = buffer.width - 1; }
        if (y < 0) { if (!(sides & FilterJob::Top)) return false; y = 0; }
        if (y >= buffer.height) { if (!(sides & FilterJob::Bottom)) return false; y = buffer.height - 1; }
        out = buffer.at(x, y);
        return true;
    }
    void add(double x, double y, float weight, float* total) const {
        const double fx = x - 0.5, fy = y - 0.5;
        const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
        const float tx = float(fx - x0), ty = float(fy - y0);
        const float weights[4] = {(1 - tx) * (1 - ty) * weight, tx * (1 - ty) * weight, (1 - tx) * ty * weight, tx * ty * weight};
        const int dx[4] = {0, 1, 0, 1}, dy[4] = {0, 0, 1, 1};
        for (int i = 0; i < 4; ++i) {
            const float* p;
            if (weights[i] == 0 || !fetch(x0 + dx[i], y0 + dy[i], p)) continue;
            for (int c = 0; c < 4; ++c) total[c] += p[c] * weights[i];
        }
    }
};

} // namespace

FilterSettings FilterSettings::normalized() const {
    FilterSettings s = *this;
    s.radius = clampTo(radius, 0.1, 250, 5);
    s.angle = clampTo(angle, -90, 90, 0);
    s.distance = clampTo(distance, 1, 2000, 10);
    s.progressiveFrom = clampTo(progressiveFrom, 0, 250, 0);
    s.progressiveTo = clampTo(progressiveTo, 0, 250, 20);
    s.rgbSplitDistance = clampTo(rgbSplitDistance, 0, 200, 10);
    s.rgbSplitBlur = clampTo(rgbSplitBlur, 0, 400, 0);
    s.rgbSplitAngle = clampTo(rgbSplitAngle, -180, 180, 0);
    s.rgbSplitReach = clampTo(rgbSplitReach, 1, 100000, 1000);
    for (std::optional<QPointF>* point : {&s.progressiveStart, &s.progressiveEnd, &s.rgbSplitCenter})
        if (*point && !(std::isfinite((*point)->x()) && std::isfinite((*point)->y()))) point->reset();
    s.amount = clampTo(amount, 0.1, 400, 10);
    s.vignetteAmount = clampTo(vignetteAmount, 0, 100, 35);
    s.vignetteColor = vignetteColor.isValid() ? vignetteColor.toRgb() : QColor(0, 0, 0);
    s.vignetteColor.setAlpha(255);
    s.vignetteMidpoint = clampTo(vignetteMidpoint, 0, 100, 50);
    s.vignetteRoundness = clampTo(vignetteRoundness, -100, 100, 100);
    s.vignetteFeather = clampTo(vignetteFeather, 0, 100, 60);
    s.vignetteHighlights = clampTo(vignetteHighlights, 0, 100, 25);
    s.bloomAmount = clampTo(bloomAmount, 0, 100, 40);
    s.bloomRadius = clampTo(bloomRadius, 1, 150, 24);
    s.sharpenAmount = clampTo(sharpenAmount, 0, 300, 100);
    s.sharpenRadius = clampTo(sharpenRadius, 0.1, 20, 1);
    s.tonalAmount = clampTo(tonalAmount, 0, 100, 50);
    s.tonalRadius = clampTo(tonalRadius, 1, 100, 16);
    s.tonalShadows = clampTo(tonalShadows, -100, 100, 40);
    s.tonalMidtones = clampTo(tonalMidtones, -100, 100, 60);
    s.tonalHighlights = clampTo(tonalHighlights, -100, 100, 30);
    s.reduceNoiseLuminance = clampTo(reduceNoiseLuminance, 0, 100, 50);
    s.reduceNoiseDetail = clampTo(reduceNoiseDetail, 0, 100, 50);
    s.reduceNoiseColor = clampTo(reduceNoiseColor, 0, 100, 50);
    s.distortion = clampTo(distortion, -100, 100, 0);
    s.dither = dither.normalized();
    s.scanlines = scanlines.normalized();
    s.lens = lens.normalized();
    s.rimLight = rimLight.normalized();
    s.volumetric = volumetric.normalized();
    s.background = background.normalized();
    s.cameraRaw = cameraRaw.normalized();
    return s;
}

namespace {

QColor opaque(const QColor& color, const QColor& fallback) {
    QColor result = color.isValid() ? color.toRgb() : fallback;
    result.setAlpha(255);
    return result;
}

} // namespace

QString ditherStyleName(DitherStyle style) {
    switch (style) {
    case DitherStyle::Atkinson: return QObject::tr("Atkinson (Classic Mac)");
    case DitherStyle::FloydSteinberg: return QObject::tr("Floyd–Steinberg");
    case DitherStyle::Bayer2: return QObject::tr("Bayer 2 × 2");
    case DitherStyle::Bayer4: return QObject::tr("Bayer 4 × 4");
    case DitherStyle::Bayer8: return QObject::tr("Bayer 8 × 8");
    case DitherStyle::Dots: return QObject::tr("Halftone Dots");
    case DitherStyle::Lines: return QObject::tr("Halftone Lines");
    case DitherStyle::Diamonds: return QObject::tr("Halftone Diamonds");
    case DitherStyle::Patterns: return QObject::tr("Mac Patterns");
    case DitherStyle::Ascii: return QObject::tr("ASCII");
    }
    return {};
}

int ditherStyleGroup(DitherStyle style) {
    switch (style) {
    case DitherStyle::Atkinson:
    case DitherStyle::FloydSteinberg: return 0;
    case DitherStyle::Bayer2:
    case DitherStyle::Bayer4:
    case DitherStyle::Bayer8: return 1;
    case DitherStyle::Dots:
    case DitherStyle::Lines:
    case DitherStyle::Diamonds: return 2;
    default: return 3;
    }
}

QString ditherColorsName(DitherColors colors) {
    switch (colors) {
    case DitherColors::BlackWhite: return QObject::tr("Black & White");
    case DitherColors::TwoColors: return QObject::tr("Two Colors");
    case DitherColors::Original: return QObject::tr("Original");
    }
    return {};
}

DitherSettings DitherSettings::normalized() const {
    DitherSettings s = *this;
    s.pixelSize = std::round(clampTo(pixelSize, pixelSizeMin, pixelSizeMax, 2));
    s.cellSize = std::round(clampTo(cellSize, cellSizeMin, cellSizeMax, 8));
    s.textSize = std::round(clampTo(textSize, textSizeMin, textSizeMax, 14));
    s.angle = clampTo(angle, -90, 90, 45);
    s.levels = std::round(clampTo(levels, levelsMin, levelsMax, 2));
    s.diffusion = clampTo(diffusion, 0, 100, 100);
    s.density = clampTo(density, -100, 100, 0);
    s.contrast = clampTo(contrast, -100, 100, 0);
    s.dark = opaque(dark, QColor(0, 0, 0));
    s.light = opaque(light, QColor(255, 255, 255));
    QString kept;
    for (const QChar c : characters)
        if (c != QLatin1Char('\n') && c != QLatin1Char('\r')) kept.append(c);
    s.characters = kept.left(64);
    return s;
}

ScanlinesSettings ScanlinesSettings::normalized() const {
    ScanlinesSettings s = *this;
    s.lineSpacing = std::round(clampTo(lineSpacing, 2, 32, 4));
    s.thickness = clampTo(thickness, 5, 100, 70);
    s.glow = clampTo(glow, 0, 100, 0);
    s.dots = clampTo(dots, 0, 100, 0);
    s.wobble = clampTo(wobble, 0, 64, 0);
    s.displace = clampTo(displace, -100, 100, 0);
    s.smoothness = clampTo(smoothness, 0, 100, 50);
    s.threshold = clampTo(threshold, 0, 100, 0);
    s.split = std::round(clampTo(split, 0, 16, 0));
    s.density = clampTo(density, -100, 100, 0);
    s.contrast = clampTo(contrast, -100, 100, 0);
    s.blackLevel = clampTo(blackLevel, 0, 100, 0);
    s.dark = opaque(dark, QColor(0, 0, 0));
    s.light = opaque(light, QColor(255, 255, 255));
    return s;
}

namespace Filters {

Buffer toBuffer(const QImage& image) {
    Buffer buffer;
    buffer.width = image.width();
    buffer.height = image.height();
    buffer.pixels.resize(size_t(buffer.width) * size_t(buffer.height) * 4);
    if (image.depth() > 32) {
        const QImage deep = image.convertToFormat(QImage::Format_RGBA64_Premultiplied);
        for (int y = 0; y < buffer.height; ++y) {
            const quint16* in = reinterpret_cast<const quint16*>(deep.constScanLine(y));
            float* out = buffer.at(0, y);
            for (int i = 0; i < buffer.width * 4; ++i) out[i] = in[i] / 65535.0f;
        }
    } else {
        const QImage eight = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < buffer.height; ++y) {
            const uchar* in = eight.constScanLine(y);
            float* out = buffer.at(0, y);
            for (int i = 0; i < buffer.width * 4; ++i) out[i] = in[i] / 255.0f;
        }
    }
    return buffer;
}

QImage fromBuffer(const Buffer& buffer, QImage::Format format) {
    const bool deep = QImage::toPixelFormat(format).bitsPerPixel() > 32;
    QImage image(buffer.width, buffer.height, deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_RGBA8888_Premultiplied);
    if (image.isNull()) return image;
    for (int y = 0; y < buffer.height; ++y) {
        const float* in = buffer.at(0, y);
        if (deep) {
            quint16* out = reinterpret_cast<quint16*>(image.scanLine(y));
            for (int x = 0; x < buffer.width; ++x) {
                const float* p = in + x * 4;
                const int alpha = int(std::lround(std::clamp(p[3], 0.0f, 1.0f) * 65535));
                for (int c = 0; c < 3; ++c) out[x * 4 + c] = quint16(std::clamp(int(std::lround(p[c] * 65535)), 0, alpha));
                out[x * 4 + 3] = quint16(alpha);
            }
        } else {
            uchar* out = image.scanLine(y);
            for (int x = 0; x < buffer.width; ++x) {
                const float* p = in + x * 4;
                const int alpha = int(std::lround(std::clamp(p[3], 0.0f, 1.0f) * 255));
                for (int c = 0; c < 3; ++c) out[x * 4 + c] = uchar(std::clamp(int(std::lround(p[c] * 255)), 0, alpha));
                out[x * 4 + 3] = uchar(alpha);
            }
        }
    }
    return image.format() == format ? image : image.convertToFormat(format);
}

Buffer gaussianBlur(const Buffer& source, double sigma, int clampedSides) {
    Buffer result = source;
    if (!(sigma > 0.2) || source.width == 0 || source.height == 0) return result;
    const LineBlur blur(sigma);
    const qsizetype work = qsizetype(result.width) * result.height * std::max(1, blur.pad / 8);
    inBands(result.height, work, [&](int first, int last) {
        std::vector<float> line;
        std::vector<double> sums;
        for (int y = first; y < last; ++y)
            blur.run(result.at(0, y), result.width, 4, clampedSides & FilterJob::Left, clampedSides & FilterJob::Right, line, sums);
    });
    inBands(result.width, work, [&](int first, int last) {
        std::vector<float> line;
        std::vector<double> sums;
        for (int x = first; x < last; ++x)
            blur.run(result.at(x, 0), result.height, qsizetype(result.width) * 4, clampedSides & FilterJob::Top,
                     clampedSides & FilterJob::Bottom, line, sums);
    });
    return result;
}

namespace {

// Gaussian Blur: Preserve Transparency takes each color from the layer's own pixels (dividing by the blurred alpha
// takes out the pull of the clear ones around them), then puts the original alpha back so the outline stays.
Buffer gaussian(const Buffer& source, const FilterSettings& s, const FilterJob& job) {
    if (!s.preserveTransparency) return gaussianBlur(source, s.radius * job.scale, job.canvasSides);
    Buffer blurred = gaussianBlur(source, s.radius * job.scale, 0);
    for (size_t i = 0; i < blurred.pixels.size(); i += 4) {
        float* p = blurred.pixels.data() + i;
        const float alpha = source.pixels[i + 3];
        for (int c = 0; c < 3; ++c) p[c] = p[3] > 0 ? std::min(1.0f, p[c] / p[3]) * alpha : 0;
        p[3] = alpha;
    }
    return blurred;
}

// Motion Blur: a streak `distance` long through every pixel, along `angle` (counterclockwise, as in Photoshop). Long
// streaks sample at most 129 points along it, from a copy softened by the gap between them so the samples don't
// show as separate ghosts.
Buffer motion(const Buffer& source, const FilterSettings& s, const FilterJob& job) {
    const double length = s.distance * job.scale;
    if (!(length > 1)) return source;
    const int samples = std::min(129, int(std::ceil(length)) + 1);
    const double step = length / (samples - 1);
    const Buffer soft = step > 1.2 ? gaussianBlur(source, step * 0.4, job.canvasSides) : source;
    const double radians = s.angle * std::numbers::pi / 180;
    const double dx = std::cos(radians), dy = -std::sin(radians);
    Buffer result = source;
    const Sampler sampler{soft, job.canvasSides};
    const float weight = 1.0f / float(samples);
    inBands(result.height, qsizetype(result.width) * result.height * samples / 16, [&](int first, int last) {
        for (int y = first; y < last; ++y)
            for (int x = 0; x < result.width; ++x) {
                float total[4] = {0, 0, 0, 0};
                for (int i = 0; i < samples; ++i) {
                    const double t = -length / 2 + i * step;
                    sampler.add(x + 0.5 + dx * t, y + 0.5 + dy * t, weight, total);
                }
                std::copy(total, total + 4, result.at(x, y));
            }
    });
    return result;
}

// Progressive Blur (Filters.swift progressivelyBlurred, Core Image's masked variable blur): each pixel blurred by its
// share of the strongest blur, From's at the line's start, To's at its end and past it. Made from a few Gaussian
// blurs of the whole image, each pixel between the two nearest, one blur in memory at a time.
Buffer progressive(const Buffer& source, const FilterSettings& s, const FilterJob& job) {
    const double width = source.width, height = source.height;
    QPointF start = s.progressiveStart ? job.toPixels.map(*s.progressiveStart) : QPointF(width / 2, 0);
    QPointF end = s.progressiveEnd ? job.toPixels.map(*s.progressiveEnd) : QPointF(width / 2, height);
    if (std::hypot(end.x() - start.x(), end.y() - start.y()) < 1) end = start + QPointF(0, 1);
    double from = s.progressiveFrom, to = s.progressiveTo;
    if (s.progressiveInverted) std::swap(from, to);
    const double strongest = std::max(from, to);
    if (!(strongest > 0)) return source;
    const QPointF line = end - start;
    const double length2 = line.x() * line.x() + line.y() * line.y(), length = std::sqrt(length2);
    // Each pixel's blur, as a share of the strongest.
    std::vector<float> share(source.pixels.size() / 4);
    for (int y = 0; y < source.height; ++y)
        for (int x = 0; x < source.width; ++x) {
            const QPointF p = QPointF(x + 0.5, y + 0.5) - start;
            const double t = s.progressiveRadial ? unit(std::hypot(p.x(), p.y()) / length)
                                                 : unit((p.x() * line.x() + p.y() * line.y()) / length2);
            share[size_t(y) * size_t(source.width) + size_t(x)] = float((from + (to - from) * t) / strongest);
        }
    // The levels: none, then halving down from the strongest.
    const double sigma = strongest * job.scale;
    std::vector<double> levels = {0};
    for (double level = sigma / 32; level < sigma; level *= 2)
        if (level > 0.3) levels.push_back(level);
    levels.push_back(sigma);
    Buffer result;
    result.width = source.width;
    result.height = source.height;
    result.pixels.assign(source.pixels.size(), 0.0f);
    for (size_t k = 0; k < levels.size(); ++k) {
        const Buffer blurred = k == 0 ? source : gaussianBlur(source, levels[k], job.canvasSides);
        const double below = k > 0 ? levels[k - 1] : levels[k], here = levels[k];
        const double above = k + 1 < levels.size() ? levels[k + 1] : levels[k];
        for (size_t i = 0; i < share.size(); ++i) {
            const double want = share[i] * sigma;
            double weight = 0;
            if (want == here || (k + 1 == levels.size() && want >= here) || (k == 0 && want <= here)) weight = 1;
            else if (want < here && want > below) weight = (want - below) / (here - below);
            else if (want > here && want < above) weight = (above - want) / (above - here);
            if (weight <= 0) continue;
            for (int c = 0; c < 4; ++c) result.pixels[i * 4 + size_t(c)] += float(weight) * blurred.pixels[i * 4 + size_t(c)];
        }
    }
    return result;
}

// RGB Split (MetalDispersion.swift, on the CPU): the spectrum spread along the split, red ahead and blue behind, each
// sample smeared into a streak when Blur is on; jittered per pixel so a wide spread fans smoothly rather than in copies.
struct Dispersion {
    QPointF center;
    QPointF direction;
    double distance = 0, blur = 0, reach = 1;
    bool radial = false;
    int spectral = 1, smear = 1;

    QPointF axis(QPointF at) const { return radial ? (at - center) / std::max(reach, 1.0) : direction; }
    static float jitter(int x, int y) {
        const float value = std::sin(float(x) * 12.9898f + float(y) * 78.233f) * 43758.5453f;
        return value - std::floor(value);
    }
    static void weight(float t, float* w) {
        const auto step = [](float edge0, float edge1, float x) {
            const float v = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
            return v * v * (3 - 2 * v);
        };
        w[0] = step(-0.3f, 1.0f, t);
        w[1] = 1.0f - step(0.0f, 1.0f, std::abs(t)) + 0.05f;
        w[2] = step(-0.3f, 1.0f, -t);
    }
};

// The image at `q` (in `origin`'s space), clear past a side that isn't clamped, its edge carried on past one that is.
void tap(const Buffer& image, QPointF q, QPointF origin, int sides, float* out) {
    const double tx = q.x() - origin.x(), ty = q.y() - origin.y();
    if ((tx < 0 && !(sides & FilterJob::Left)) || (tx > image.width && !(sides & FilterJob::Right)) || (ty < 0 && !(sides & FilterJob::Top))
        || (ty > image.height && !(sides & FilterJob::Bottom))) {
        std::fill(out, out + 4, 0.0f);
        return;
    }
    const double fx = std::clamp(tx - 0.5, 0.0, image.width - 1.0), fy = std::clamp(ty - 0.5, 0.0, image.height - 1.0);
    const int x0 = int(fx), y0 = int(fy), x1 = std::min(image.width - 1, x0 + 1), y1 = std::min(image.height - 1, y0 + 1);
    const float ax = float(fx - x0), ay = float(fy - y0);
    const float* a = image.at(x0, y0);
    const float* b = image.at(x1, y0);
    const float* c = image.at(x0, y1);
    const float* d = image.at(x1, y1);
    for (int i = 0; i < 4; ++i) out[i] = (a[i] * (1 - ax) + b[i] * ax) * (1 - ay) + (c[i] * (1 - ax) + d[i] * ax) * ay;
}

Buffer rgbSplit(const Buffer& source, const FilterSettings& s, const FilterJob& job) {
    Dispersion p;
    p.distance = s.rgbSplitDistance * job.scale;
    p.blur = s.rgbSplitBlur * job.scale;
    if (!(p.distance > 0) && !(p.blur > 0)) return source;
    p.center = s.rgbSplitCenter ? job.toPixels.map(*s.rgbSplitCenter) : QPointF(source.width / 2.0, source.height / 2.0);
    p.reach = s.rgbSplitReach * std::hypot(job.toPixels.m11(), job.toPixels.m12());
    const double radians = s.rgbSplitAngle * std::numbers::pi / 180;
    p.direction = QPointF(std::cos(radians), -std::sin(radians));
    p.radial = s.rgbSplitRadial;
    const double spread = p.radial ? p.distance * 2 : p.distance, smear = p.radial ? p.blur * 2 : p.blur;
    p.spectral = p.distance > 0 ? std::clamp(int(spread), 3, 32) : 1;
    p.smear = p.blur > 0 ? std::clamp(int(smear / 2), 2, 24) : 1;
    // With blur, two passes: the streaks into a copy padded by the spectrum's reach, then the spectrum from it.
    Buffer streaks;
    QPointF streakOrigin;
    if (p.smear > 1) {
        double farthest = 0;
        for (const QPointF corner : {QPointF(0, 0), QPointF(source.width, 0), QPointF(0, source.height), QPointF(source.width, source.height)})
            farthest = std::max(farthest, std::hypot(corner.x() - p.center.x(), corner.y() - p.center.y()));
        const int pad = int(std::ceil(p.radial ? p.distance * farthest / std::max(p.reach, 1.0) : p.distance)) + 2;
        streakOrigin = QPointF(-pad, -pad);
        streaks.width = source.width + pad * 2;
        streaks.height = source.height + pad * 2;
        streaks.pixels.assign(size_t(streaks.width) * size_t(streaks.height) * 4, 0.0f);
        inBands(streaks.height, qsizetype(streaks.width) * streaks.height * p.smear / 8, [&](int first, int last) {
            for (int y = first; y < last; ++y)
                for (int x = 0; x < streaks.width; ++x) {
                    const QPointF at = streakOrigin + QPointF(x + 0.5, y + 0.5);
                    const QPointF streak = p.axis(at) * p.blur;
                    const float jitter = Dispersion::jitter(x, y);
                    float sum[4] = {0, 0, 0, 0}, sample[4];
                    for (int j = 0; j < p.smear; ++j) {
                        const float u = (float(j) + jitter) / float(p.smear) - 0.5f;
                        tap(source, at - streak * u, {}, job.canvasSides, sample);
                        for (int c = 0; c < 4; ++c) sum[c] += sample[c];
                    }
                    float* out = streaks.at(x, y);
                    for (int c = 0; c < 4; ++c) out[c] = sum[c] / float(p.smear);
                }
        });
    }
    const Buffer& input = p.smear > 1 ? streaks : source;
    const int sides = p.smear > 1 ? int(FilterJob::AllSides) : job.canvasSides;
    const int smearHere = p.smear > 1 ? 1 : p.smear;
    Buffer result = source;
    inBands(result.height, qsizetype(result.width) * result.height * p.spectral * smearHere / 8, [&](int first, int last) {
        for (int y = first; y < last; ++y)
            for (int x = 0; x < result.width; ++x) {
                const QPointF at(x + 0.5, y + 0.5);
                const QPointF axis = p.axis(at);
                const QPointF spreadBy = axis * p.distance, streak = axis * p.blur;
                const float jitter = Dispersion::jitter(x, y);
                float color[3] = {0, 0, 0}, alpha[3] = {0, 0, 0}, total[3] = {0, 0, 0}, w[3], sample[4];
                for (int i = 0; i < p.spectral; ++i) {
                    // −1 is the blue end, 0 green, 1 red: red lands ahead along the split, blue behind.
                    const float t = p.spectral == 1 ? 0.0f : (float(i) + jitter) / float(p.spectral) * 2.0f - 1.0f;
                    Dispersion::weight(t, w);
                    for (int j = 0; j < smearHere; ++j) {
                        const float u = smearHere == 1 ? 0.0f : (float(j) + jitter) / float(smearHere) - 0.5f;
                        tap(input, at - spreadBy * t - streak * u, input.width == source.width ? QPointF() : streakOrigin, sides, sample);
                        for (int c = 0; c < 3; ++c) {
                            color[c] += w[c] * sample[c];
                            alpha[c] += w[c] * sample[3];
                            total[c] += w[c];
                        }
                    }
                }
                float* out = result.at(x, y);
                float a = 0;
                for (int c = 0; c < 3; ++c) {
                    color[c] /= total[c];
                    a = std::max(a, alpha[c] / total[c]);
                }
                for (int c = 0; c < 3; ++c) out[c] = std::min(color[c], a);
                out[3] = a;
            }
    });
    return result;
}

// Sharpen: an unsharp mask, the difference from a blur of `sharpenRadius` added back at `sharpenAmount` percent.
Buffer sharpen(const Buffer& source, const FilterSettings& s, const FilterJob& job) {
    const Buffer blurred = gaussianBlur(source, s.sharpenRadius * job.scale, job.canvasSides);
    Buffer result = source;
    const float amount = float(s.sharpenAmount / 100);
    for (size_t i = 0; i < result.pixels.size(); i += 4) {
        float* p = result.pixels.data() + i;
        for (int c = 0; c < 4; ++c) p[c] += (p[c] - blurred.pixels[i + size_t(c)]) * amount;
        settle(p);
    }
    return result;
}

// Bloom / Glow: a wide blur of the layer screened over it, so bright areas glow into their surroundings.
Buffer bloom(const Buffer& source, const FilterSettings& s, const FilterJob& job) {
    const Buffer blurred = gaussianBlur(source, s.bloomRadius * job.scale, 0);
    Buffer result = source;
    const float amount = float(s.bloomAmount / 50);
    for (size_t i = 0; i < result.pixels.size(); i += 4) {
        float* p = result.pixels.data() + i;
        for (int c = 0; c < 4; ++c) {
            const float glow = std::min(1.0f, blurred.pixels[i + size_t(c)] * amount);
            p[c] = 1 - (1 - p[c]) * (1 - glow);
        }
        settle(p);
    }
    return result;
}

// Add Noise (NoisePixels.c noise_add_at): the same pattern for the same seed and place.
void addNoise(Buffer& buffer, const FilterSettings& s, const FilterJob& job) {
    const float spread = float(s.amount / 100.0 * 127.5);
    const qint64 originX = qint64(std::floor(job.noiseOrigin.x())), originY = qint64(std::floor(job.noiseOrigin.y()));
    inBands(buffer.height, qsizetype(buffer.width) * buffer.height, [&](int first, int last) {
        for (int y = first; y < last; ++y)
            for (int x = 0; x < buffer.width; ++x) {
                float* p = buffer.at(x, y);
                const float alpha = p[3];
                if (!(alpha > 0)) continue;
                const quint32 px = quint32(originX + x), py = quint32(originY + y);
                const quint32 base = noiseHash(s.noiseSeed ^ noiseHash(px * 0x9e3779b9U ^ noiseHash(py * 0x85ebca6bU)));
                for (int c = 0; c < 3; ++c) {
                    const quint32 key = s.monochromatic ? base : base + quint32(c) * 0x9e3779b9U;
                    float n;
                    if (s.gaussian) {
                        // Box–Muller: two uniform values make one normally distributed one.
                        const float u1 = noiseUnit(key), u2 = noiseUnit(key ^ 0x68e31da4U);
                        n = std::sqrt(-2.0f * std::log(1.0f - u1)) * std::cos(6.2831853f * u2) * spread * (2.0f / 3.0f);
                    } else {
                        n = (noiseUnit(key) * 2.0f - 1.0f) * spread;
                    }
                    const float value = std::clamp(std::min(1.0f, p[c] / alpha) * 255.0f + n, 0.0f, 255.0f);
                    p[c] = value / 255.0f * alpha;
                }
            }
    });
}

// Vignette (adjust_colored_vignette): the edge color blended in toward the frame's edges, sparing bright areas. Over
// clear pixels it paints only with `fillsClear`, which an empty layer's vignette does to frame the canvas.
void vignette(Buffer& buffer, const FilterSettings& s, const FilterJob& job) {
    const QRectF frame = job.frame.value_or(QRectF(0, 0, buffer.width, buffer.height));
    if (!(s.vignetteAmount > 0) || frame.width() <= 0 || frame.height() <= 0) return;
    const double strength = unit(s.vignetteAmount / 100);
    const double red = s.vignetteColor.redF(), green = s.vignetteColor.greenF(), blue = s.vignetteColor.blueF();
    inBands(buffer.height, qsizetype(buffer.width) * buffer.height, [&](int first, int last) {
        for (int y = first; y < last; ++y)
            for (int x = 0; x < buffer.width; ++x) {
                float* p = buffer.at(x, y);
                if (!(p[3] > 0) && !job.fillsClear) continue;
                const double mask = vignetteMask(x + 0.5 - frame.x(), y + 0.5 - frame.y(), frame.width(), frame.height(),
                                                 s.vignetteMidpoint, s.vignetteRoundness, s.vignetteFeather);
                if (mask <= 0) continue;
                const double alpha = p[3];
                double r = 0, g = 0, b = 0, bright = 0;
                if (alpha > 0) {
                    r = std::min(1.0, p[0] / alpha);
                    g = std::min(1.0, p[1] / alpha);
                    b = std::min(1.0, p[2] / alpha);
                    bright = unit((rec709(r, g, b) - 0.45) / 0.55);
                }
                const double effect = strength * mask * (1.0 - s.vignetteHighlights / 100.0 * bright);
                if (!job.fillsClear) {
                    p[0] = float((r + (red - r) * effect) * alpha);
                    p[1] = float((g + (green - g) * effect) * alpha);
                    p[2] = float((b + (blue - b) * effect) * alpha);
                    continue;
                }
                // The color painted over the pixel at `effect`: an opaque pixel moves toward it, a clear one takes it on.
                const double out = alpha + effect * (1.0 - alpha);
                if (out <= 0) continue;
                p[0] = float(red * effect + r * alpha * (1.0 - effect));
                p[1] = float(green * effect + g * alpha * (1.0 - effect));
                p[2] = float(blue * effect + b * alpha * (1.0 - effect));
                p[3] = float(std::min(1.0, out));
                settle(p);
            }
    });
}

// Tonal Contrast (adjust_tonal_contrast): each pixel's difference from a blur of `tonalRadius` pushed further, by
// how dark or bright its surroundings are.
void tonalContrast(Buffer& buffer, const FilterSettings& s, const FilterJob& job) {
    if (!(s.tonalAmount > 0) || (s.tonalShadows == 0 && s.tonalMidtones == 0 && s.tonalHighlights == 0)) return;
    const Buffer blurred = gaussianBlur(buffer, s.tonalRadius * job.scale, 0);
    const double strength = s.tonalAmount / 50.0;
    inBands(buffer.height, qsizetype(buffer.width) * buffer.height, [&](int first, int last) {
        for (int y = first; y < last; ++y)
            for (int x = 0; x < buffer.width; ++x) {
                float* p = buffer.at(x, y);
                const float* base = blurred.at(x, y);
                const double alpha = p[3];
                if (!(alpha > 0) || !(base[3] > 0)) continue;
                const double r = std::min(1.0, p[0] / alpha), g = std::min(1.0, p[1] / alpha), b = std::min(1.0, p[2] / alpha);
                const double lum = rec709(r, g, b);
                const double baseLum = rec709(std::min(1.0, double(base[0]) / base[3]), std::min(1.0, double(base[1]) / base[3]),
                                              std::min(1.0, double(base[2]) / base[3]));
                const double shadowWeight = 1.0 - smooth(0.15, 0.5, baseLum);
                const double highlightWeight = smooth(0.5, 0.85, baseLum);
                const double midtoneWeight = 1.0 - shadowWeight - highlightWeight;
                const double weight =
                    (s.tonalShadows * shadowWeight + s.tonalMidtones * midtoneWeight + s.tonalHighlights * highlightWeight) / 100.0;
                const double delta = 0.18 * std::tanh((lum - baseLum) * 6.0) * weight * strength * (4.0 * lum * (1.0 - lum));
                p[0] = float(unit(r + delta) * alpha);
                p[1] = float(unit(g + delta) * alpha);
                p[2] = float(unit(b + delta) * alpha);
            }
    });
}

// The original's 8-bit routines run on a premultiplied RGBA copy; a 16-bit layer comes back 16-bit.
template <typename Run>
QImage onEightBits(const QImage& image, Run run) {
    QImage pixels = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (pixels.isNull()) return image;
    run(pixels.bits(), size_t(pixels.width()), size_t(pixels.height()), size_t(pixels.bytesPerLine()), pixels);
    return pixels;
}

void bytes(const QColor& color, uint8_t* out) {
    out[0] = uint8_t(color.red());
    out[1] = uint8_t(color.green());
    out[2] = uint8_t(color.blue());
}

// ASCII's characters, each drawn into a cell of monospaced text `lineHeight` tall and one character wide on a shared
// baseline, sorted from least ink to most (Dither.swift glyphs).
struct Glyphs {
    std::vector<uint8_t> maps;
    std::vector<float> coverage;
    int width = 1, height = 1;
};

Glyphs glyphs(const QString& characters, int lineHeight) {
    QFont font(QStringLiteral("monospace"));
    font.setStyleHint(QFont::Monospace);
    font.setFixedPitch(true);
    font.setBold(true);
    font.setPixelSize(std::max(1, int(std::lround(lineHeight / 1.2))));
    const QFontMetricsF metrics(font);
    Glyphs result;
    result.height = lineHeight;
    result.width = std::max(1, int(std::lround(metrics.horizontalAdvance(QLatin1Char('M')))));
    // From the cell's top: the text block centered in the line.
    const double baseline = std::round((lineHeight - (metrics.ascent() + metrics.descent())) / 2 + metrics.ascent());
    std::vector<std::pair<std::vector<uint8_t>, float>> drawn;
    QString seen;
    for (const QChar character : characters) {
        if (seen.contains(character)) continue;
        seen.append(character);
        QImage cell(result.width, result.height, QImage::Format_Grayscale8);
        cell.fill(0);
        {
            QPainter painter(&cell);
            painter.setRenderHint(QPainter::TextAntialiasing);
            painter.setFont(font);
            painter.setPen(Qt::white);
            const double advance = metrics.horizontalAdvance(character);
            painter.drawText(QPointF(std::round((result.width - advance) / 2), baseline), QString(character));
        }
        std::vector<uint8_t> map(size_t(result.width) * size_t(result.height));
        long total = 0;
        for (int y = 0; y < result.height; ++y) {
            const uchar* row = cell.constScanLine(y);
            for (int x = 0; x < result.width; ++x) {
                map[size_t(y) * size_t(result.width) + size_t(x)] = row[x];
                total += row[x];
            }
        }
        drawn.emplace_back(std::move(map), float(total) / float(255 * result.width * result.height));
    }
    std::stable_sort(drawn.begin(), drawn.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    for (auto& [map, coverage] : drawn) {
        result.maps.insert(result.maps.end(), map.begin(), map.end());
        result.coverage.push_back(coverage);
    }
    return result;
}

// Dither (Dither.swift apply): chunky pixels are a copy averaged down by the pixel size, dithered, and blown back up
// without smoothing; Dot draws each as a round dot on the dark color.
QImage dither(const QImage& image, const DitherSettings& s) {
    const int block = s.usesPixelSize() ? int(s.pixelSize) : 1;
    QImage working = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (block > 1) {
        QImage small((image.width() + block - 1) / block, (image.height() + block - 1) / block, QImage::Format_RGBA8888_Premultiplied);
        small.fill(Qt::transparent);
        QPainter painter(&small);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.drawImage(QRectF(0, 0, double(image.width()) / block, double(image.height()) / block), working);
        painter.end();
        working = small;
    }
    const Glyphs cells = s.style == DitherStyle::Ascii
        ? glyphs(s.characters.isEmpty() ? DitherSettings::defaultCharacters() : s.characters, int(s.textSize)) : Glyphs{};
    DitherParams params{};
    params.style = int(s.style);
    params.levels = int(s.levels);
    params.diffusion = float(s.diffusion / 100);
    params.density = float(s.density / 100);
    params.contrast = float(s.contrast / 100);
    params.cell = int(s.cellSize);
    params.angle = float(s.angle * std::numbers::pi / 180);
    params.lightOnDark = s.lightOnDark ? 1 : 0;
    params.originalColors = s.colors == DitherColors::Original ? 1 : 0;
    bytes(s.colors == DitherColors::TwoColors ? s.dark : QColor(0, 0, 0), params.dark);
    bytes(s.colors == DitherColors::TwoColors ? s.light : QColor(255, 255, 255), params.light);
    params.glyphWidth = cells.width;
    params.glyphHeight = cells.height;
    params.glyphs = cells.maps.empty() ? nullptr : cells.maps.data();
    params.glyphCoverage = cells.coverage.empty() ? nullptr : cells.coverage.data();
    params.glyphCount = int(cells.coverage.size());
    if (!dither_apply(working.bits(), size_t(working.width()), size_t(working.height()), size_t(working.bytesPerLine()), &params))
        return image;
    if (block <= 1) return working;
    QImage full(image.size(), QImage::Format_RGBA8888_Premultiplied);
    full.fill(Qt::transparent);
    {
        QPainter painter(&full);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.drawImage(QRect(0, 0, working.width() * block, working.height() * block), working);
    }
    if (s.pixelShape == DitherPixelShape::Dot) {
        uint8_t gap[3];
        bytes(s.colors == DitherColors::TwoColors ? s.dark : QColor(0, 0, 0), gap);
        dither_dots(full.bits(), size_t(full.width()), size_t(full.height()), size_t(full.bytesPerLine()), block, gap);
    }
    return full;
}

// Scanlines (Scanlines.swift apply): the lines drawn, then their light blurred across a few line spacings and added
// back over them, as a CRT's phosphors bloom.
QImage scanlines(const QImage& image, const ScanlinesSettings& s) {
    QImage drawn = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    ScanlinesParams params{};
    params.spacing = int(s.lineSpacing);
    params.thickness = float(s.thickness / 100);
    params.dots = float(s.dots / 100);
    params.wobble = float(s.wobble);
    params.displace = float(s.displace);
    params.threshold = float(s.threshold / 100);
    params.split = float(s.split);
    params.density = float(s.density / 100);
    params.contrast = float(s.contrast / 100);
    params.blackLevel = float(s.blackLevel / 100);
    params.smoothness = float(s.smoothness / 100);
    params.originalColors = s.colors == DitherColors::Original ? 1 : 0;
    bytes(s.colors == DitherColors::TwoColors ? s.dark : QColor(0, 0, 0), params.dark);
    bytes(s.colors == DitherColors::TwoColors ? s.light : QColor(255, 255, 255), params.light);
    if (!scanlines_apply(drawn.bits(), size_t(drawn.width()), size_t(drawn.height()), size_t(drawn.bytesPerLine()), &params)) return image;
    if (!(s.glow > 0)) return drawn;
    const QImage bloom = Filters::fromBuffer(Filters::gaussianBlur(Filters::toBuffer(drawn), s.lineSpacing * 3 + 3, FilterJob::AllSides),
                                             QImage::Format_RGBA8888_Premultiplied);
    if (bloom.bytesPerLine() != drawn.bytesPerLine()) return drawn;
    dither_glow(drawn.bits(), bloom.constBits(), size_t(drawn.width()), size_t(drawn.height()), size_t(drawn.bytesPerLine()),
                float(s.glow / 100 * 2.5));
    return drawn;
}

// Content-Aware Fill (ContentFill.swift): the selected pixels made again from the layer's unselected, opaque ones, by
// the original's multi-scale PatchMatch (PatchPixels.c, the same engine as Spot Healing's Content-Aware mode). Null when
// there aren't enough of those to draw from.
QImage contentAwareFill(const QImage& image, const FilterJob& job) {
    if (!job.hole) return {};
    QImage pixels = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const int w = pixels.width(), h = pixels.height();
    QImage hole(w, h, QImage::Format_Grayscale8);
    hole.fill(0);
    const QTransform toDocument = job.toPixels.inverted();
    for (int y = 0; y < h; ++y) {
        uchar* row = hole.scanLine(y);
        for (int x = 0; x < w; ++x)
            row[x] = job.hole->at(toDocument.map(QPointF(x + 0.5, y + 0.5))) >= 0.5 ? 255 : 0;
    }
    const int result = patch_fill(pixels.bits(), size_t(pixels.bytesPerLine()), hole.constBits(), size_t(hole.bytesPerLine()), w, h,
                                  job.seed);
    if (result != 1) return {};
    return pixels.convertToFormat(image.format());
}

} // namespace

QString failureMessage(Kind kind) {
    if (kind == Kind::RimLight) return LightEffects::noSubjectMessage();
    if (kind == Kind::RemoveBackground) return SubjectRemoval::noSubjectMessage();
    return QObject::tr("Not enough unselected, opaque image pixels to synthesize a fill. Use a smaller selection with some surrounding image.");
}

bool isIdentity(Kind kind, const FilterSettings& settings) {
    const FilterSettings s = settings.normalized();
    switch (kind) {
    case Kind::Sharpen: return s.sharpenAmount == 0;
    case Kind::Vignette: return s.vignetteAmount == 0;
    case Kind::BloomGlow: return s.bloomAmount == 0;
    case Kind::TonalContrast: return s.tonalAmount == 0 || (s.tonalShadows == 0 && s.tonalMidtones == 0 && s.tonalHighlights == 0);
    case Kind::ReduceNoise: return s.reduceNoiseLuminance == 0 && s.reduceNoiseColor == 0;
    case Kind::LensCorrection: return s.distortion == 0;
    case Kind::LensEffects: return s.lens.isIdentity();
    case Kind::RimLight: return s.rimLight.isIdentity();
    case Kind::CameraRaw: return s.cameraRaw.isIdentity();
    case Kind::VolumetricLight: return s.volumetric.isIdentity();
    case Kind::ProgressiveBlur: return std::max(s.progressiveFrom, s.progressiveTo) == 0;
    case Kind::RGBSplit: return s.rgbSplitDistance == 0 && s.rgbSplitBlur == 0;
    default: return false;
    }
}

double margin(Kind kind, const FilterSettings& settings) {
    const FilterSettings s = settings.normalized();
    switch (kind) {
    case Kind::GaussianBlur: return s.preserveTransparency ? 0 : s.radius * 3 + 2;
    case Kind::MotionBlur: return s.distance / 2 + 2;
    case Kind::ProgressiveBlur: return std::max(s.progressiveFrom, s.progressiveTo) * 3 + 2;
    case Kind::RGBSplit: return (s.rgbSplitDistance + s.rgbSplitBlur) * (s.rgbSplitRadial ? 2 : 1) + 2;
    case Kind::BloomGlow: return s.bloomRadius * 3 + 2;
    default: return 0;
    }
}

QImage run(Kind kind, const QImage& image, const FilterSettings& settings, const FilterJob& job) {
    if (image.isNull() || isIdentity(kind, settings)) return image;
    const FilterSettings s = settings.normalized();
    const bool eightBit = kind == Kind::LensEffects || kind == Kind::RimLight || kind == Kind::VolumetricLight || kind == Kind::RemoveBackground || kind == Kind::CameraRaw || kind == Kind::ContentAwareFill || kind == Kind::ReduceNoise || kind == Kind::LensCorrection || kind == Kind::Dither || kind == Kind::Scanlines;
    Buffer buffer = eightBit ? Buffer{} : toBuffer(image);
    switch (kind) {
    case Kind::GaussianBlur: buffer = gaussian(buffer, s, job); break;
    case Kind::MotionBlur: buffer = motion(buffer, s, job); break;
    case Kind::ProgressiveBlur: buffer = progressive(buffer, s, job); break;
    case Kind::RGBSplit: buffer = rgbSplit(buffer, s, job); break;
    case Kind::Sharpen: buffer = sharpen(buffer, s, job); break;
    case Kind::BloomGlow: buffer = bloom(buffer, s, job); break;
    case Kind::AddNoise: addNoise(buffer, s, job); break;
    case Kind::Vignette: vignette(buffer, s, job); break;
    case Kind::TonalContrast: tonalContrast(buffer, s, job); break;
    // The original's own 8-bit routines.
    case Kind::ReduceNoise:
        return onEightBits(image, [&](uint8_t* p, size_t w, size_t h, size_t stride, QImage&) {
                   adjust_camera_raw_detail(p, w, h, stride, 0, 0, 0, 0, s.reduceNoiseLuminance, s.reduceNoiseDetail, 0, s.reduceNoiseColor, 50,
                                            50, job.scale);
               }).convertToFormat(image.format());
    case Kind::LensCorrection: {
        // The warp is relative to the image's own size, so a smaller preview bends the same way.
        const QImage source = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        QImage corrected(source.size(), QImage::Format_RGBA8888_Premultiplied);
        lens_distort(source.constBits(), corrected.bits(), size_t(source.width()), size_t(source.height()), size_t(source.bytesPerLine()),
                     s.distortion / 100 * 0.35);
        return corrected.convertToFormat(image.format());
    }
    case Kind::Dither: return dither(image, s.dither).convertToFormat(image.format());
    case Kind::Scanlines: return scanlines(image, s.scanlines).convertToFormat(image.format());
    case Kind::ContentAwareFill: return contentAwareFill(image, job);
    case Kind::LensEffects: return LensEffects::apply(image, s.lens, job.side);
    case Kind::CameraRaw: {
        CameraRawRun run = job.cameraRaw;
        run.scale = job.scale;
        run.seed = job.seed;
        return CameraRaw::apply(image, s.cameraRaw, run);
    }
    case Kind::RemoveBackground:
        if (job.subject.isNull()) return {};
        return SubjectRemoval::cutOut(image, job.subject, s.background);
    case Kind::RimLight:
        if (job.subject.isNull()) return {};
        return LightEffects::rimLight(image, job.subject, s.rimLight);
    case Kind::VolumetricLight: {
        const QPointF light = s.volumetric.center ? job.toPixels.map(*s.volumetric.center) : LightEffects::brightestPoint(image);
        return LightEffects::volumetricLight(image, job.subject, job.depth, s.volumetric, light);
    }
    }
    return fromBuffer(buffer, image.format());
}

} // namespace Filters

} // namespace pe
