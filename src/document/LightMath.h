#pragma once

// The light arithmetic Lens Effects, Rim Light and Volumetric Light share: one-channel planes, Gaussian blurs along rows
// and columns (each color its own amount when asked), running maxima and minima, smooth tone curves, sRGB's curve and
// bilinear sampling, on Filters::Buffer's float pixels, spread across the cores. The original does these in Core Image.
#include "document/Filters.h"
#include "pixels/Parallel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace pe::light {

using Filters::Buffer;

// One channel of light, or a gray mask.
struct Plane {
    int width = 0, height = 0;
    std::vector<float> values;
    Plane() = default;
    Plane(int w, int h, float fill = 0) : width(w), height(h), values(size_t(w) * size_t(h), fill) {}
    float& at(int x, int y) { return values[size_t(y) * size_t(width) + size_t(x)]; }
    float at(int x, int y) const { return values[size_t(y) * size_t(width) + size_t(x)]; }
};

inline Buffer blank(int width, int height) {
    Buffer b;
    b.width = width;
    b.height = height;
    b.pixels.assign(size_t(width) * size_t(height) * 4, 0.0f);
    return b;
}

// `body(y)` for each row, across the cores in bands.
template <typename Body>
inline void rows(int height, Body&& body) {
    const size_t bands = size_t(std::min(height, 64));
    pixels::dispatchApply(bands, [&](size_t band) {
        const int first = int(band * size_t(height) / bands), last = int((band + 1) * size_t(height) / bands);
        for (int y = first; y < last; ++y) body(y);
    });
}

// Box widths whose three passes make a Gaussian of `sigma` (Kovesi, "Fast almost-Gaussian filtering").
inline std::array<int, 3> boxRadii(double sigma) {
    const double ideal = std::sqrt(12 * sigma * sigma / 3 + 1);
    int lower = int(std::floor(ideal));
    if (lower % 2 == 0) --lower;
    const int upper = lower + 2;
    const double m = (12 * sigma * sigma - 3.0 * lower * lower - 12.0 * lower - 9) / (-4.0 * lower - 4);
    const int count = int(std::lround(m));
    std::array<int, 3> radii{};
    for (int i = 0; i < 3; ++i) radii[size_t(i)] = ((i < count ? lower : upper) - 1) / 2;
    return radii;
}

// A Gaussian of `sigma` along one line of `count` values `stride` apart: past its ends, the end values carry on
// (`clamp`) or nothing does.
inline void blurLine(float* line, int count, ptrdiff_t stride, double sigma, bool clamp, std::vector<double>& work) {
    if (!(sigma > 0.2) || count <= 0) return;
    if (sigma < 2.5) {
        const int reach = std::max(1, int(std::ceil(sigma * 3)));
        std::vector<double> kernel(size_t(reach) + 1);
        double total = 0;
        for (int i = 0; i <= reach; ++i) {
            kernel[size_t(i)] = std::exp(-0.5 * i * i / (sigma * sigma));
            total += i ? 2 * kernel[size_t(i)] : kernel[0];
        }
        work.assign(size_t(count + 2 * reach), 0.0);
        for (int i = 0; i < count + 2 * reach; ++i) {
            const int source = i - reach;
            if (source >= 0 && source < count) work[size_t(i)] = line[source * stride];
            else if (clamp) work[size_t(i)] = line[std::clamp(source, 0, count - 1) * stride];
        }
        for (int i = 0; i < count; ++i) {
            double sum = work[size_t(i + reach)] * kernel[0];
            for (int k = 1; k <= reach; ++k) sum += (work[size_t(i + reach - k)] + work[size_t(i + reach + k)]) * kernel[size_t(k)];
            line[i * stride] = float(sum / total);
        }
        return;
    }
    const std::array<int, 3> radii = boxRadii(sigma);
    const int pad = radii[0] + radii[1] + radii[2];
    const int length = count + 2 * pad;
    work.assign(size_t(length) * 2 + 1, 0.0);
    double* values = work.data();
    double* sums = work.data() + length;
    for (int i = 0; i < length; ++i) {
        const int source = i - pad;
        if (source >= 0 && source < count) values[i] = line[source * stride];
        else values[i] = clamp ? line[std::clamp(source, 0, count - 1) * stride] : 0.0;
    }
    for (int radius : radii) {
        if (radius <= 0) continue;
        sums[0] = 0;
        for (int i = 0; i < length; ++i) sums[i + 1] = sums[i] + values[i];
        const double width = 2.0 * radius + 1;
        for (int i = 0; i < length; ++i) {
            const int a = std::max(0, i - radius), b = std::min(length, i + radius + 1);
            values[i] = (sums[b] - sums[a]) / width;
        }
    }
    for (int i = 0; i < count; ++i) line[i * stride] = float(values[i + pad]);
}

// Each color channel along the rows by its own amount.
inline void blurRows(Buffer& b, const std::array<double, 3>& sigma, bool clamp = false) {
    rows(b.height, [&](int y) {
        std::vector<double> work;
        for (int c = 0; c < 3; ++c) blurLine(b.at(0, y) + c, b.width, 4, sigma[size_t(c)], clamp, work);
    });
}

inline void blurColumns(Buffer& b, double sigma, bool clamp = false) {
    rows(b.width, [&](int x) {
        std::vector<double> work;
        for (int c = 0; c < 3; ++c) blurLine(b.at(x, 0) + c, b.height, ptrdiff_t(b.width) * 4, sigma, clamp, work);
    });
}

inline Buffer blurred(Buffer b, double sigma) {
    blurRows(b, {sigma, sigma, sigma}, true);
    blurColumns(b, sigma, true);
    return b;
}

inline void blurPlane(Plane& p, double sigma) {
    rows(p.height, [&](int y) {
        std::vector<double> work;
        blurLine(&p.at(0, y), p.width, 1, sigma, true, work);
    });
    rows(p.width, [&](int x) {
        std::vector<double> work;
        blurLine(&p.at(x, 0), p.height, p.width, sigma, true, work);
    });
}

// The largest (or smallest) value within `size` (odd) along a line, van Herk and Gil–Werman's way; the window stops at
// the line's ends.
inline void extremeLine(float* line, int count, ptrdiff_t stride, int size, bool largest, std::vector<float>& work) {
    if (size <= 1 || count <= 0) return;
    const int half = size / 2;
    const float neutral = largest ? -std::numeric_limits<float>::infinity() : std::numeric_limits<float>::infinity();
    const auto pick = [largest](float a, float b) { return largest ? std::max(a, b) : std::min(a, b); };
    const int length = count + 2 * half;
    work.assign(size_t(length) * 3, neutral);
    float* values = work.data();
    float* forward = values + length;
    float* backward = forward + length;
    for (int i = 0; i < count; ++i) values[i + half] = line[i * stride];
    for (int i = 0; i < length; ++i) forward[i] = i % size == 0 ? values[i] : pick(forward[i - 1], values[i]);
    for (int i = length - 1; i >= 0; --i)
        backward[i] = (i + 1) % size == 0 || i == length - 1 ? values[i] : pick(backward[i + 1], values[i]);
    for (int i = 0; i < count; ++i) line[i * stride] = pick(backward[i], forward[i + 2 * half]);
}

inline void extremeRows(Buffer& b, int size, bool largest) {
    rows(b.height, [&](int y) {
        std::vector<float> work;
        for (int c = 0; c < 3; ++c) extremeLine(b.at(0, y) + c, b.width, 4, size, largest, work);
    });
}

inline void extremeColumns(Buffer& b, int size, bool largest) {
    rows(b.width, [&](int x) {
        std::vector<float> work;
        for (int c = 0; c < 3; ++c) extremeLine(b.at(x, 0) + c, b.height, ptrdiff_t(b.width) * 4, size, largest, work);
    });
}

// A smooth curve through five points, as Core Image's tone curve draws it (monotone cubic), its input held to 0–1.
struct ToneCurve {
    std::array<double, 5> x{}, y{}, slope{};
    ToneCurve(std::array<double, 5> xs, std::array<double, 5> ys) : x(xs), y(ys) {
        std::array<double, 4> secant{};
        for (int i = 0; i < 4; ++i) secant[size_t(i)] = (y[size_t(i + 1)] - y[size_t(i)]) / std::max(1e-9, x[size_t(i + 1)] - x[size_t(i)]);
        slope[0] = secant[0];
        slope[4] = secant[3];
        for (int i = 1; i < 4; ++i)
            slope[size_t(i)] = secant[size_t(i - 1)] * secant[size_t(i)] <= 0 ? 0 : (secant[size_t(i - 1)] + secant[size_t(i)]) / 2;
        for (int i = 0; i < 4; ++i) {
            if (secant[size_t(i)] == 0) {
                slope[size_t(i)] = slope[size_t(i + 1)] = 0;
                continue;
            }
            const double a = slope[size_t(i)] / secant[size_t(i)], b = slope[size_t(i + 1)] / secant[size_t(i)];
            if (a * a + b * b > 9) {
                const double t = 3 / std::sqrt(a * a + b * b);
                slope[size_t(i)] = t * a * secant[size_t(i)];
                slope[size_t(i + 1)] = t * b * secant[size_t(i)];
            }
        }
    }
    float operator()(double v) const {
        v = std::clamp(std::isfinite(v) ? v : 0.0, 0.0, 1.0);
        int i = 0;
        while (i < 3 && v > x[size_t(i + 1)]) ++i;
        const double h = std::max(1e-9, x[size_t(i + 1)] - x[size_t(i)]), t = std::clamp((v - x[size_t(i)]) / h, 0.0, 1.0);
        const double t2 = t * t, t3 = t2 * t;
        return float((2 * t3 - 3 * t2 + 1) * y[size_t(i)] + (t3 - 2 * t2 + t) * h * slope[size_t(i)]
                     + (-2 * t3 + 3 * t2) * y[size_t(i + 1)] + (t3 - t2) * h * slope[size_t(i + 1)]);
    }
};

inline float toLinear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
inline float toGamma(float v) { return v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f; }

inline void sample(const Buffer& b, double x, double y, float* out) {
    x -= 0.5;
    y -= 0.5;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float fx = float(x - x0), fy = float(y - y0);
    out[0] = out[1] = out[2] = 0;
    for (int j = 0; j < 2; ++j) {
        const int yy = y0 + j;
        if (yy < 0 || yy >= b.height) continue;
        for (int i = 0; i < 2; ++i) {
            const int xx = x0 + i;
            if (xx < 0 || xx >= b.width) continue;
            const float w = (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
            const float* p = b.at(xx, yy);
            for (int c = 0; c < 3; ++c) out[c] += w * p[c];
        }
    }
}

inline Buffer resized(const Buffer& b, int width, int height) {
    Buffer out = blank(width, height);
    const double sx = double(b.width) / width, sy = double(b.height) / height;
    rows(height, [&](int y) {
        for (int x = 0; x < width; ++x) {
            float* o = out.at(x, y);
            if (sx > 1 || sy > 1) {
                // An area average when shrinking.
                const int x0 = int(x * sx), x1 = std::max(x0 + 1, int((x + 1) * sx)), y0 = int(y * sy), y1 = std::max(y0 + 1, int((y + 1) * sy));
                double sum[3] = {0, 0, 0};
                int count = 0;
                for (int yy = y0; yy < std::min(y1, b.height); ++yy)
                    for (int xx = x0; xx < std::min(x1, b.width); ++xx, ++count)
                        for (int c = 0; c < 3; ++c) sum[c] += b.at(xx, yy)[c];
                for (int c = 0; c < 3; ++c) o[c] = count ? float(sum[c] / count) : 0;
            } else {
                const double px = std::clamp((x + 0.5) * sx, 0.5, b.width - 0.5), py = std::clamp((y + 0.5) * sy, 0.5, b.height - 0.5);
                sample(b, px, py, o);
            }
        }
    });
    return out;
}


} // namespace pe::light
