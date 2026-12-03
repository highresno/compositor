#include "document/LensEffects.h"
#include "document/Filters.h"
#include "pixels/Parallel.h"

#include <QObject>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

namespace pe {

QString lensEffectName(LensEffect effect) {
    switch (effect) {
    case LensEffect::AnamorphicFlare: return QStringLiteral("Anamorphic Flare");
    case LensEffect::Starburst: return QStringLiteral("Starburst");
    case LensEffect::Mist: return QStringLiteral("Mist");
    case LensEffect::Prism: return QStringLiteral("Prism");
    case LensEffect::Bokeh: return QStringLiteral("Bokeh");
    }
    return {};
}

QString bokehShapeName(BokehShape shape) {
    switch (shape) {
    case BokehShape::Round: return QStringLiteral("Round");
    case BokehShape::Hexagon: return QStringLiteral("Hexagon");
    case BokehShape::Oval: return QStringLiteral("Oval");
    case BokehShape::CatsEye: return QStringLiteral("Cat's Eye");
    }
    return {};
}

namespace {

double clampTo(double value, double low, double high, double fallback) {
    return std::isfinite(value) ? std::min(high, std::max(low, value)) : fallback;
}

} // namespace

bool LensEffectSettings::isIdentity() const {
    const LensEffectSettings s = normalized();
    switch (s.effect) {
    case LensEffect::AnamorphicFlare: return s.flareAmount == 0;
    case LensEffect::Starburst: return s.starAmount == 0;
    case LensEffect::Mist: return s.mistStrength == 0;
    case LensEffect::Prism: return s.prismAmount == 0;
    case LensEffect::Bokeh: return false;
    }
    return false;
}

LensEffectSettings LensEffectSettings::normalized() const {
    LensEffectSettings r = *this;
    r.threshold = clampTo(threshold, 50, 100, 90);
    r.flareAmount = clampTo(flareAmount, 0, 100, 50);
    r.flareLength = clampTo(flareLength, 1, 100, 60);
    r.flareBlue = clampTo(flareBlue, 0, 100, 80);
    r.starAmount = clampTo(starAmount, 0, 100, 50);
    r.starLength = clampTo(starLength, 2, 40, 12);
    r.starPoints = std::find(starPointChoices.begin(), starPointChoices.end(), starPoints) != starPointChoices.end() ? starPoints : 6;
    r.starAngle = clampTo(starAngle, -180, 180, 15);
    r.mistStrength = clampTo(mistStrength, 0, 100, 50);
    r.mistSize = clampTo(mistSize, 0, 100, 30);
    r.prismAmount = clampTo(prismAmount, 0, 100, 80);
    r.prismCopies = std::round(clampTo(prismCopies, 1, 8, 5));
    r.prismOffset = clampTo(prismOffset, 0, 50, 6);
    r.prismAngle = clampTo(prismAngle, -180, 180, 180);
    r.prismBlur = clampTo(prismBlur, 0, 100, 0);
    r.prismFringe = clampTo(prismFringe, 0, 100, 30);
    r.bokehRadius = clampTo(bokehRadius, bokehSizeMin, bokehSizeMax, 2);
    r.bokehBrightness = clampTo(bokehBrightness, 0, 100, 50);
    r.bokehRing = clampTo(bokehRing, 0, 100, 100);
    return r;
}

namespace {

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

Buffer blank(int width, int height) {
    Buffer b;
    b.width = width;
    b.height = height;
    b.pixels.assign(size_t(width) * size_t(height) * 4, 0.0f);
    return b;
}

// `body(y)` for each row, across the cores in bands.
template <typename Body>
void rows(int height, Body&& body) {
    const size_t bands = size_t(std::min(height, 64));
    pixels::dispatchApply(bands, [&](size_t band) {
        const int first = int(band * size_t(height) / bands), last = int((band + 1) * size_t(height) / bands);
        for (int y = first; y < last; ++y) body(y);
    });
}

// Box widths whose three passes make a Gaussian of `sigma` (Kovesi, "Fast almost-Gaussian filtering").
std::array<int, 3> boxRadii(double sigma) {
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
void blurLine(float* line, int count, ptrdiff_t stride, double sigma, bool clamp, std::vector<double>& work) {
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
void blurRows(Buffer& b, const std::array<double, 3>& sigma, bool clamp = false) {
    rows(b.height, [&](int y) {
        std::vector<double> work;
        for (int c = 0; c < 3; ++c) blurLine(b.at(0, y) + c, b.width, 4, sigma[size_t(c)], clamp, work);
    });
}

void blurColumns(Buffer& b, double sigma, bool clamp = false) {
    rows(b.width, [&](int x) {
        std::vector<double> work;
        for (int c = 0; c < 3; ++c) blurLine(b.at(x, 0) + c, b.height, ptrdiff_t(b.width) * 4, sigma, clamp, work);
    });
}

Buffer blurred(Buffer b, double sigma) {
    blurRows(b, {sigma, sigma, sigma}, true);
    blurColumns(b, sigma, true);
    return b;
}

void blurPlane(Plane& p, double sigma) {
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
void extremeLine(float* line, int count, ptrdiff_t stride, int size, bool largest, std::vector<float>& work) {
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

void extremeRows(Buffer& b, int size, bool largest) {
    rows(b.height, [&](int y) {
        std::vector<float> work;
        for (int c = 0; c < 3; ++c) extremeLine(b.at(0, y) + c, b.width, 4, size, largest, work);
    });
}

void extremeColumns(Buffer& b, int size, bool largest) {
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

float toLinear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
float toGamma(float v) { return v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f; }

// What the effects work on: each pixel's color unpremultiplied and opaque, as Core Image's settingAlphaOne leaves it.
struct Picture {
    Buffer gamma;  // The colors as they are.
    Buffer linear; // In linear light.
};

Buffer linearOf(const Buffer& gamma) {
    Buffer b = gamma;
    rows(b.height, [&](int y) {
        float* p = b.at(0, y);
        for (int x = 0; x < b.width; ++x)
            for (int c = 0; c < 3; ++c) p[x * 4 + c] = toLinear(p[x * 4 + c]);
    });
    return b;
}

void add(Buffer& into, const Buffer& light, std::array<double, 3> gain = {1, 1, 1}) {
    rows(into.height, [&](int y) {
        float* o = into.at(0, y);
        const float* l = light.at(0, y);
        for (int x = 0; x < into.width; ++x)
            for (int c = 0; c < 3; ++c) o[x * 4 + c] += float(gain[size_t(c)]) * l[x * 4 + c];
    });
}

void scale(Buffer& b, std::array<double, 3> gain) {
    rows(b.height, [&](int y) {
        float* p = b.at(0, y);
        for (int x = 0; x < b.width; ++x)
            for (int c = 0; c < 3; ++c) p[x * 4 + c] *= float(gain[size_t(c)]);
    });
}

void scale(Buffer& b, double gain) { scale(b, {gain, gain, gain}); }

// How far each pixel is above `threshold` in brightness, 0–1.
Plane brightness(const Buffer& gamma, double threshold) {
    const double t = std::min(0.95, std::max(0.0, threshold)), k = 1 - t;
    const ToneCurve curve({0, t, t + k * 0.4, t + k * 0.75, 1}, {0, 0, 0.25, 0.7, 1});
    Plane mask(gamma.width, gamma.height);
    rows(gamma.height, [&](int y) {
        const float* p = gamma.at(0, y);
        for (int x = 0; x < gamma.width; ++x)
            mask.at(x, y) = curve(0.2126 * p[x * 4] + 0.7152 * p[x * 4 + 1] + 0.0722 * p[x * 4 + 2]);
    });
    return mask;
}

Buffer masked(const Buffer& light, const Plane& mask) {
    Buffer b = light;
    rows(b.height, [&](int y) {
        float* p = b.at(0, y);
        for (int x = 0; x < b.width; ++x)
            for (int c = 0; c < 3; ++c) p[x * 4 + c] *= mask.at(x, y);
    });
    return b;
}

// The light brighter than `threshold` (0–1, on the picture's own tones), in linear light, fading in above it.
Buffer highlights(const Picture& picture, double threshold) { return masked(picture.linear, brightness(picture.gamma, threshold)); }

// The lights a flare or starburst is made from, by Threshold (0.5–1). Up to 0.95 it's how bright a light is; past it,
// how big and solid a bright spot is, measured against the picture's own strongest one.
Buffer sources(const Picture& picture, double threshold, double side) {
    if (threshold <= 0.95) return highlights(picture, threshold);
    const double density = std::min(1.0, (threshold - 0.95) / 0.05);
    const Plane lit = brightness(picture.gamma, 0.95);
    Plane around = lit;
    blurPlane(around, side * 0.03 * density);
    const float peak = around.values.empty() ? 0 : *std::max_element(around.values.begin(), around.values.end());
    if (!(peak > 0.001f)) return highlights(picture, 0.95);
    const double cut = 0.25 + 0.6 * density, soft = 0.05;
    const ToneCurve curve({0, std::max(0.0, cut - soft), cut, cut + soft, std::max(1.0, cut + soft * 2)}, {0, 0, 0.5, 1, 1});
    for (float& v : around.values) v = curve(v / peak);
    // A light that qualifies keeps all of itself, not just its middle.
    const int size = 2 * int(std::lround(side * 0.03 * density)) + 1;
    rows(around.height, [&](int y) {
        std::vector<float> work;
        extremeLine(&around.at(0, y), around.width, 1, size, true, work);
    });
    rows(around.width, [&](int x) {
        std::vector<float> work;
        extremeLine(&around.at(x, 0), around.height, around.width, size, true, work);
    });
    for (size_t i = 0; i < around.values.size(); ++i) around.values[i] *= lit.values[i];
    return masked(picture.linear, around);
}

// Only the lights shorter than `height` pixels: the light less its vertical opening, so a wide bright area drops out
// and a lamp or a glint stays.
Buffer compact(const Buffer& light, double height) {
    const int size = std::max(3, int(height) | 1);
    Buffer opened = light;
    extremeColumns(opened, size, false);
    extremeColumns(opened, size, true);
    Buffer result = light;
    for (size_t i = 0; i < result.pixels.size(); ++i) result.pixels[i] = std::max(0.0f, result.pixels[i] - opened.pixels[i]);
    return result;
}

// Light streaked along the rows: a Gaussian of `along` pixels (each channel its own) and `across` pixels across,
// each light first drawn out by `spread` pixels.
Buffer streak(Buffer light, std::array<double, 3> along, double across, double spread = 0) {
    across = std::max(0.5, across);
    if (spread >= 3) extremeRows(light, std::min(301, int(spread) | 1), true);
    for (double& a : along) a = std::max(a, across);
    blurRows(light, along);
    blurColumns(light, across);
    return light;
}

// `light` turned so that the direction `theta` (radians, counterclockwise from right as the picture shows it) runs
// along the rows, in a frame big enough to hold all of it; and back.
struct Turn {
    double c, s;
    int width, height; // The turned frame.
    double sourceWidth, sourceHeight;
};

Turn turnFor(double theta, int width, int height) {
    Turn t{std::cos(theta), std::sin(theta), 0, 0, double(width), double(height)};
    t.width = int(std::ceil(std::abs(width * t.c) + std::abs(height * t.s))) + 2;
    t.height = int(std::ceil(std::abs(width * t.s) + std::abs(height * t.c))) + 2;
    return t;
}

void sample(const Buffer& b, double x, double y, float* out) {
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

// The direction in the picture's pixels (rows run down): (c, −s), and across it (s, c).
Buffer turned(const Buffer& light, const Turn& t) {
    Buffer out = blank(t.width, t.height);
    rows(t.height, [&](int y) {
        for (int x = 0; x < t.width; ++x) {
            const double u = x + 0.5 - t.width / 2.0, v = y + 0.5 - t.height / 2.0;
            sample(light, t.sourceWidth / 2 + u * t.c + v * t.s, t.sourceHeight / 2 - u * t.s + v * t.c, out.at(x, y));
        }
    });
    return out;
}

void addTurnedBack(Buffer& into, const Buffer& turnedLight, const Turn& t) {
    rows(into.height, [&](int y) {
        float value[3];
        for (int x = 0; x < into.width; ++x) {
            const double dx = x + 0.5 - t.sourceWidth / 2, dy = y + 0.5 - t.sourceHeight / 2;
            sample(turnedLight, t.width / 2.0 + dx * t.c - dy * t.s, t.height / 2.0 + dx * t.s + dy * t.c, value);
            float* o = into.at(x, y);
            for (int c = 0; c < 3; ++c) o[c] += value[c];
        }
    });
}

// Light compressed smoothly toward `limit`: nearly unchanged when dim, never past it.
void softClip(Buffer& light, double limit) {
    static const ToneCurve curve({0, 0.0625, 0.125, 0.25, 1}, {0, 0.224, 0.398, 0.638, 1});
    rows(light.height, [&](int y) {
        float* p = light.at(0, y);
        for (int x = 0; x < light.width; ++x)
            for (int c = 0; c < 3; ++c) p[x * 4 + c] = float(limit) * curve(std::max(0.0f, p[x * 4 + c]) / (4 * limit));
    });
}

// Anamorphic Flare: horizontal streaks as an anamorphic lens's cylindrical glass draws them, a thin line inside a
// softer band, a white core and a veil; near the light the light's own color, turning blue along the streak.
Buffer anamorphic(const Picture& picture, const LensEffectSettings& s, double side) {
    const double reach = side * s.flareLength / 100, thin = std::max(0.5, side * 0.0008);
    const double amount = s.flareAmount / 50, blue = s.flareBlue / 100;
    const Buffer spread = blurred(sources(picture, s.threshold / 100, side), side * 0.004);
    Buffer lights = spread;
    rows(lights.height, [&](int y) {
        float* p = lights.at(0, y);
        for (int x = 0; x < lights.width; ++x)
            for (int c = 0; c < 3; ++c) p[x * 4 + c] = 1.6f * p[x * 4 + c] * (p[x * 4 + c] + 0.12f);
    });
    // The thin line comes from compact lights only: drawn from a big one it would be as tall as the light.
    const Buffer lineSources = compact(lights, side * 0.012);
    const std::array<double, 3> lengths{1 - 0.7 * blue, 1 - 0.4 * blue, 1.0}, coat{1 - blue * 0.9, 1 - blue * 0.62, 1.0};
    Buffer flare = blank(lights.width, lights.height);
    Buffer line = streak(lineSources, {reach * lengths[0], reach * lengths[1], reach * lengths[2]}, thin);
    scale(line, 4 * amount);
    softClip(line, 0.6);
    add(flare, line, coat);
    // The band: brightest near the light, fading toward the frame's edges.
    Buffer band = blank(lights.width, lights.height);
    for (const auto [fraction, weight] : {std::pair{0.08, 0.8}, std::pair{0.3, 0.35}, std::pair{0.9, 0.15}}) {
        std::array<double, 3> along{}, gain{};
        for (int c = 0; c < 3; ++c) {
            along[size_t(c)] = reach * fraction * lengths[size_t(c)];
            gain[size_t(c)] = weight * std::pow(along[size_t(c)] / (side * 0.08), 0.5) * amount;
        }
        add(band, streak(lights, along, side * 0.006), gain);
    }
    softClip(band, 0.7);
    add(flare, band, coat);
    const double core = side * 0.015;
    add(flare, streak(lights, {core, core, core}, thin * 3), {1.2 * amount, 1.2 * amount, 1.2 * amount});
    add(flare, blurred(lights, side * 0.04), {0.5 * amount * coat[0], 0.5 * amount * coat[1], 0.5 * amount});
    add(flare, picture.linear);
    return flare;
}

// Starburst: thin spikes from each light, as an aperture's blades diffract it, a little longer in red than in blue.
Buffer starburst(const Picture& picture, const LensEffectSettings& s, double side) {
    const Buffer light = sources(picture, s.threshold / 100, side);
    const double reach = side * s.starLength / 100, thin = std::max(0.5, side * 0.0006);
    const int spokes = std::max(1, s.starPoints / 2);
    Buffer rays = picture.linear;
    for (int spoke = 0; spoke < spokes; ++spoke) {
        const double theta = s.starAngle * std::numbers::pi / 180 + spoke * std::numbers::pi / spokes;
        const Turn turn = turnFor(theta, light.width, light.height);
        const Buffer along = turned(light, turn);
        Buffer spikes = blank(along.width, along.height);
        for (const auto [fraction, weight] : {std::pair{0.04, 1.8}, std::pair{0.12, 0.9}, std::pair{0.35, 0.35}, std::pair{1.0, 0.1}}) {
            // Each light drawn out along the spike first, so a small light spikes as a big one does.
            const double width = std::max(thin * 2, reach * fraction) * 0.8;
            Buffer spread = along;
            if (width >= 3) extremeRows(spread, std::min(301, int(width) | 1), true);
            std::array<double, 3> lengths{};
            for (int c = 0; c < 3; ++c) lengths[size_t(c)] = std::max(thin, std::max(thin * 2, reach * fraction * (1 - 0.1 * c)));
            blurRows(spread, lengths);
            const double gain = weight * s.starAmount / 50;
            add(spikes, spread, {gain, gain, gain});
        }
        blurColumns(spikes, thin);
        addTurnedBack(rays, spikes, turn);
    }
    return rays;
}

// Mist: a share of every pixel's light scatters into a near halo and a wide veil, as a black mist filter does, the
// brightest lights a little extra.
Buffer mist(const Picture& picture, const LensEffectSettings& s, double side) {
    const double size = side * (0.2 + s.mistSize / 100 * 1.8) / 100;
    const double strength = s.mistStrength / 100, scatter = strength * 0.4;
    Buffer result = picture.linear;
    scale(result, 1 - scatter);
    add(result, blurred(picture.linear, size * 0.6), {scatter * 0.6, scatter * 0.6, scatter * 0.6});
    add(result, blurred(picture.linear, size * 4), {scatter * 0.4, scatter * 0.4, scatter * 0.4});
    add(result, blurred(highlights(picture, 0.75), size * 1.5), {strength * 0.35, strength * 0.35, strength * 0.35});
    return result;
}

// Prism: copies of the picture stepped along a line, each fainter, with a color fringe from the glass; a copy shows
// where it's brighter than what's behind it.
Buffer prism(const Picture& picture, const LensEffectSettings& s, double side) {
    const Buffer& light = picture.linear;
    const double theta = s.prismAngle * std::numbers::pi / 180;
    const double dx = std::cos(theta), dy = -std::sin(theta);
    const double shift = side * s.prismOffset / 100, fringe = side * s.prismFringe / 10000;
    Buffer result = light;
    const int ways = s.prismBothWays ? 2 : 1;
    for (int copy = int(s.prismCopies); copy >= 1; --copy) {
        Buffer ghost = blank(light.width, light.height);
        for (int way = 0; way < ways; ++way) {
            const double sign = way == 0 ? 1 : -1, step = shift * copy;
            rows(ghost.height, [&](int y) {
                float value[3];
                for (int x = 0; x < ghost.width; ++x) {
                    float* g = ghost.at(x, y);
                    for (int c = 0; c < 3; ++c) {
                        const double along = s.prismFringe > 0 ? step + fringe * (1 - c) : step;
                        sample(light, x + 0.5 - dx * along * sign, y + 0.5 - dy * along * sign, value);
                        g[c] = std::max(g[c], value[c]);
                    }
                }
            });
        }
        if (s.prismBlur > 0) ghost = blurred(std::move(ghost), side * s.prismBlur / 10000 * copy);
        const float fade = float(std::pow(0.78, copy - 1) * s.prismAmount / 100);
        for (size_t i = 0; i < result.pixels.size(); ++i) result.pixels[i] = std::max(result.pixels[i], fade * ghost.pixels[i]);
    }
    return result;
}

// Bokeh's lens blur: every pixel gathers the light around it within the aperture's shape, more at the rim with Ring
// (MetalBokeh). A big blur runs on a smaller copy, so its cost stays the same however wide the discs.
struct Aperture {
    BokehShape shape;
    double radius, ring;
    double distance(double ox, double oy, double outX, double outY) const {
        switch (shape) {
        case BokehShape::Hexagon: {
            const double qx = std::abs(ox), qy = std::abs(oy);
            return std::max(qx * 0.866025 + qy * 0.5, qy) / 0.866025 * 0.93;
        }
        case BokehShape::Oval: return std::hypot(ox, oy * 0.62);
        case BokehShape::CatsEye: return std::max(std::hypot(ox, oy), std::hypot(ox + outX * 1.25, oy + outY * 1.25));
        case BokehShape::Round: break;
        }
        return std::hypot(ox, oy);
    }
    double weight(double ox, double oy, double outX = 0, double outY = 0) const {
        const auto smooth = [](double a, double b, double v) {
            const double t = std::clamp((v - a) / (b - a), 0.0, 1.0);
            return t * t * (3 - 2 * t);
        };
        const double d = distance(ox, oy, outX, outY);
        const double inside = 1 - smooth(1 - 1 / radius, 1, d);
        if (inside <= 0) return 0;
        return inside * (1 + ring * 2.5 * smooth(0.6, 0.97, d));
    }
};

Buffer resized(const Buffer& b, int width, int height) {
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

Buffer disc(const Buffer& light, double radius, const LensEffectSettings& s) {
    constexpr double largestRadius = 20;
    const double shrink = std::min(1.0, largestRadius / std::max(radius, 0.5));
    const int w = std::max(1, int(std::lround(light.width * shrink))), h = std::max(1, int(std::lround(light.height * shrink)));
    const Buffer small = shrink < 1 ? resized(light, w, h) : light;
    const Aperture aperture{s.bokehShape, std::max(0.5, radius * shrink), s.bokehRing / 100};
    const int reachX = int(std::ceil(aperture.radius)), reachY = int(std::ceil(aperture.radius * (s.bokehShape == BokehShape::Oval ? 1.62 : 1)));
    struct Tap {
        int dx, dy;
        float weight;
    };
    std::vector<Tap> taps;
    if (s.bokehShape != BokehShape::CatsEye) {
        for (int dy = -reachY; dy <= reachY; ++dy)
            for (int dx = -reachX; dx <= reachX; ++dx)
                if (const double weight = aperture.weight(dx / aperture.radius, dy / aperture.radius); weight > 0)
                    taps.push_back({dx, dy, float(weight)});
    }
    Buffer out = blank(w, h);
    const double half = std::max(w, h) * 0.5;
    rows(h, [&](int y) {
        std::vector<Tap> own;
        for (int x = 0; x < w; ++x) {
            const std::vector<Tap>* use = &taps;
            if (s.bokehShape == BokehShape::CatsEye) {
                // Its discs change shape across the frame, clipped toward the middle farther out.
                const double fx = (x + 0.5 - w / 2.0) / half, fy = (y + 0.5 - h / 2.0) / half;
                const double length = std::min(1.0, std::hypot(fx, fy));
                own.clear();
                for (int dy = -reachY; dy <= reachY; ++dy)
                    for (int dx = -reachX; dx <= reachX; ++dx)
                        if (const double weight = aperture.weight(dx / aperture.radius, dy / aperture.radius, fx * length, fy * length); weight > 0)
                            own.push_back({dx, dy, float(weight)});
                use = &own;
            }
            double sum[3] = {0, 0, 0}, total = 0;
            for (const Tap& tap : *use) {
                const float* p = small.at(std::clamp(x + tap.dx, 0, w - 1), std::clamp(y + tap.dy, 0, h - 1));
                for (int c = 0; c < 3; ++c) sum[c] += p[c] * tap.weight;
                total += tap.weight;
            }
            float* o = out.at(x, y);
            for (int c = 0; c < 3; ++c) o[c] = total > 0 ? float(sum[c] / total) : small.at(x, y)[c];
        }
    });
    return shrink < 1 ? resized(out, light.width, light.height) : out;
}

Buffer bokeh(const Picture& picture, const LensEffectSettings& s, double side) {
    const double radius = side * s.bokehRadius / 100;
    // Even at its least, lights open into clear discs: Brightness says how much they glow, not whether.
    Buffer lights = highlights(picture, 0.8);
    scale(lights, 12 + s.bokehBrightness * 0.7);
    Buffer glow = disc(lights, radius, s);
    softClip(glow, 0.8);
    Buffer result = disc(picture.linear, radius, s);
    add(result, glow);
    return result;
}

} // namespace

QImage LensEffects::apply(const QImage& image, const LensEffectSettings& settings, double side) {
    if (image.isNull()) return image;
    const LensEffectSettings s = settings.normalized();
    if (s.isIdentity()) return image;
    if (!(side > 0)) side = std::max(image.width(), image.height());
    const Buffer original = Filters::toBuffer(image);
    // The light arithmetic runs on opaque colors; the layer's own transparency goes back on at the end.
    Picture picture;
    picture.gamma = original;
    rows(original.height, [&](int y) {
        float* p = picture.gamma.at(0, y);
        for (int x = 0; x < original.width; ++x) {
            const float a = p[x * 4 + 3];
            for (int c = 0; c < 3; ++c) p[x * 4 + c] = a > 0 ? std::clamp(p[x * 4 + c] / a, 0.0f, 1.0f) : 0.0f;
            p[x * 4 + 3] = 1;
        }
    });
    picture.linear = linearOf(picture.gamma);
    Buffer light;
    switch (s.effect) {
    case LensEffect::AnamorphicFlare: light = anamorphic(picture, s, side); break;
    case LensEffect::Starburst: light = starburst(picture, s, side); break;
    case LensEffect::Mist: light = mist(picture, s, side); break;
    case LensEffect::Prism: light = prism(picture, s, side); break;
    case LensEffect::Bokeh: light = bokeh(picture, s, side); break;
    }
    rows(light.height, [&](int y) {
        float* p = light.at(0, y);
        const float* o = original.at(0, y);
        for (int x = 0; x < light.width; ++x) {
            const float a = o[x * 4 + 3];
            for (int c = 0; c < 3; ++c) p[x * 4 + c] = std::clamp(toGamma(std::max(0.0f, p[x * 4 + c])), 0.0f, 1.0f) * a;
            p[x * 4 + 3] = a;
        }
    });
    return Filters::fromBuffer(light, image.format());
}

} // namespace pe
