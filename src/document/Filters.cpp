#include "document/Filters.h"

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

} // namespace

bool isIdentity(Kind kind, const FilterSettings& settings) {
    const FilterSettings s = settings.normalized();
    switch (kind) {
    case Kind::Sharpen: return s.sharpenAmount == 0;
    case Kind::Vignette: return s.vignetteAmount == 0;
    case Kind::BloomGlow: return s.bloomAmount == 0;
    case Kind::TonalContrast: return s.tonalAmount == 0 || (s.tonalShadows == 0 && s.tonalMidtones == 0 && s.tonalHighlights == 0);
    default: return false;
    }
}

double margin(Kind kind, const FilterSettings& settings) {
    const FilterSettings s = settings.normalized();
    switch (kind) {
    case Kind::GaussianBlur: return s.preserveTransparency ? 0 : s.radius * 3 + 2;
    case Kind::MotionBlur: return s.distance / 2 + 2;
    case Kind::BloomGlow: return s.bloomRadius * 3 + 2;
    default: return 0;
    }
}

QImage run(Kind kind, const QImage& image, const FilterSettings& settings, const FilterJob& job) {
    if (image.isNull() || isIdentity(kind, settings)) return image;
    const FilterSettings s = settings.normalized();
    Buffer buffer = toBuffer(image);
    switch (kind) {
    case Kind::GaussianBlur: buffer = gaussian(buffer, s, job); break;
    case Kind::MotionBlur: buffer = motion(buffer, s, job); break;
    case Kind::Sharpen: buffer = sharpen(buffer, s, job); break;
    case Kind::BloomGlow: buffer = bloom(buffer, s, job); break;
    case Kind::AddNoise: addNoise(buffer, s, job); break;
    case Kind::Vignette: vignette(buffer, s, job); break;
    case Kind::TonalContrast: tonalContrast(buffer, s, job); break;
    }
    return fromBuffer(buffer, image.format());
}

} // namespace Filters

} // namespace pe
