#include "document/Adjustments.h"

#include <QObject>
#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

// Ported from Compositor (MIT, Robbie Tilton): ImageAdjustments.swift, Curves.swift, Levels.swift,
// LevelsAutomatic.swift, HueSaturation.swift, AdjustPixels.c and LevelsPixels.c.
namespace pe {

namespace {

double clampTo(double value, double low, double high, double fallback) {
    return std::isfinite(value) ? std::min(high, std::max(low, value)) : fallback;
}

double wrapDegrees(double value) {
    const double remainder = std::fmod(value, 360.0);
    return remainder < 0 ? remainder + 360 : remainder;
}

// Runs `body(first, last)` over rows split across the cores; small images on this thread.
template <typename Body>
void inBands(int rows, qsizetype pixels, Body body) {
    const int cores = int(std::max(1u, std::thread::hardware_concurrency()));
    const int bands = pixels < 65536 ? 1 : std::min(rows, cores * 2);
    if (bands <= 1) {
        body(0, rows);
        return;
    }
    const int size = (rows + bands - 1) / bands;
    std::vector<std::thread> threads;
    threads.reserve(size_t(bands));
    for (int band = 0; band < bands; ++band) {
        const int first = band * size, last = std::min(rows, first + size);
        if (first < last) threads.emplace_back([&body, first, last] { body(first, last); });
    }
    for (std::thread& thread : threads) thread.join();
}

// Every pixel's unpremultiplied color (0–1) through `change(color, x, y)`, alpha kept; transparent pixels skipped.
// `image` is RGBA8888_Premultiplied or RGBA64_Premultiplied.
template <typename Change>
void mapColors(QImage& image, Change change) {
    const int width = image.width();
    const bool deep = image.format() == QImage::Format_RGBA64_Premultiplied;
    uchar* bits = image.bits();
    const qsizetype stride = image.bytesPerLine();
    inBands(image.height(), qsizetype(width) * image.height(), [&](int first, int last) {
        float c[3];
        for (int y = first; y < last; ++y) {
            if (deep) {
                quint16* p = reinterpret_cast<quint16*>(bits + y * stride);
                for (int x = 0; x < width; ++x, p += 4) {
                    const float alpha = p[3];
                    if (!alpha) continue;
                    for (int i = 0; i < 3; ++i) c[i] = std::min(65535.0f, p[i] * 65535.0f / alpha) / 65535.0f;
                    change(c, x, y);
                    for (int i = 0; i < 3; ++i) p[i] = quint16(std::min(alpha, std::max(0.0f, std::round(c[i] * alpha))));
                }
            } else {
                uchar* p = bits + y * stride;
                for (int x = 0; x < width; ++x, p += 4) {
                    const float alpha = p[3];
                    if (!alpha) continue;
                    for (int i = 0; i < 3; ++i) c[i] = std::min(255.0f, p[i] * 255.0f / alpha) / 255.0f;
                    change(c, x, y);
                    for (int i = 0; i < 3; ++i) p[i] = uchar(std::min(alpha, std::max(0.0f, std::round(c[i] * alpha))));
                }
            }
        }
    });
}

// MARK: HSL (HueSaturation.swift)

std::array<double, 3> toHSL(double red, double green, double blue) {
    const double high = std::max({red, green, blue}), low = std::min({red, green, blue});
    const double lightness = (high + low) / 2;
    const double delta = high - low;
    if (!(delta > 0)) return {0, 0, lightness};
    const double saturation = delta / (1 - std::abs(2 * lightness - 1));
    double hue;
    if (high == red) hue = (green - blue) / delta;
    else if (high == green) hue = (blue - red) / delta + 2;
    else hue = (red - green) / delta + 4;
    hue *= 60;
    if (hue < 0) hue += 360;
    return {hue, std::min(1.0, saturation), lightness};
}

std::array<double, 3> toRGB(double hue, double saturation, double lightness) {
    if (!(saturation > 0)) return {lightness, lightness, lightness};
    const double chroma = (1 - std::abs(2 * lightness - 1)) * saturation;
    const double sector = hue / 60;
    const double second = chroma * (1 - std::abs(std::fmod(sector, 2.0) - 1));
    const double base = lightness - chroma / 2;
    double red = 0, green = 0, blue = 0;
    switch (int(sector)) {
    case 0: red = chroma; green = second; break;
    case 1: red = second; green = chroma; break;
    case 2: green = chroma; blue = second; break;
    case 3: green = second; blue = chroma; break;
    case 4: red = second; blue = chroma; break;
    default: red = chroma; blue = second; break;
    }
    auto unit = [](double v) { return std::min(1.0, std::max(0.0, v)); };
    return {unit(red + base), unit(green + base), unit(blue + base)};
}

struct HueResponse {
    double shift = 0, saturation = 0, lightness = 0;
};

// How much every range shifts each whole degree of hue, 0…360.
std::vector<HueResponse> hueResponse(const HueSaturationSettings& settings) {
    std::vector<HueResponse> table(361);
    for (int degree = 0; degree <= 360; ++degree) {
        HueResponse& response = table[size_t(degree)];
        for (auto it = settings.adjustments.cbegin(); it != settings.adjustments.cend(); ++it) {
            if (it.value().isZero()) continue;
            const double weight = settings.weight(ColorRange(it.key()), degree);
            if (!(weight > 0)) continue;
            response.shift += it.value().hue * weight;
            response.saturation += it.value().saturation * weight;
            response.lightness += it.value().lightness * weight;
        }
    }
    return table;
}

std::array<double, 3> adjustHSL(double red, double green, double blue, const HueSaturationSettings& settings,
                                const std::vector<HueResponse>& response) {
    auto [hue, saturation, lightness] = toHSL(red, green, blue);
    double lightnessAmount = 0;
    if (settings.colorize) {
        const RangeAdjustment master = settings.current();
        hue = std::fmod(master.hue, 360.0);
        saturation = std::min(1.0, std::max(0.0, master.saturation / 100));
        lightnessAmount = master.lightness / 100;
    } else {
        const HueResponse& sampled = response[size_t(std::min(int(response.size()) - 1, std::max(0, int(std::round(hue)))))];
        lightnessAmount = sampled.lightness / 100;
        hue = std::fmod(hue + sampled.shift, 360.0);
        if (hue < 0) hue += 360;
        saturation = HueSaturation::adjustedSaturation(saturation, sampled.saturation);
    }
    // Lightness pulls toward white above 0 and toward black below, reaching either at ±100.
    const double amount = std::min(1.0, std::max(-1.0, lightnessAmount));
    lightness = amount >= 0 ? lightness + (1 - lightness) * amount : lightness * (1 + amount);
    return toRGB(hue, saturation, std::min(1.0, std::max(0.0, lightness)));
}

// MARK: Grain (AdjustPixels.c)

inline quint32 mix32(quint32 x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

// A value in −1…1 for an integer lattice point, fixed by the point and the seed: two uniform halves summed give a
// triangular spread, closer to film grain than flat noise.
inline float lattice(qint64 ix, qint64 iy, quint32 seed) {
    const quint32 h = mix32(quint32(ix) * 0x9E3779B1U ^ mix32(quint32(iy) * 0x85EBCA77U ^ seed));
    return float(h & 0xFFFFU) / 65535.0f + float(h >> 16) / 65535.0f - 1.0f;
}

inline float grainField(double u, double v, double scale, quint32 seed) {
    const double cellX = std::floor(u / scale), cellY = std::floor(v / scale);
    float tx = float(u / scale - cellX), ty = float(v / scale - cellY);
    tx = tx * tx * (3.0f - 2.0f * tx);
    ty = ty * ty * (3.0f - 2.0f * ty);
    const qint64 ix = qint64(cellX), iy = qint64(cellY);
    const float n00 = lattice(ix, iy, seed), n10 = lattice(ix + 1, iy, seed);
    const float n01 = lattice(ix, iy + 1, seed), n11 = lattice(ix + 1, iy + 1, seed);
    const float top = n00 + (n10 - n00) * tx, bottom = n01 + (n11 - n01) * tx;
    return (top + (bottom - top) * ty) * 1.6f;
}

// MARK: Black & White and Color Balance (AdjustPixels.c)

// Three overlapping curves for shadows, midtones and highlights that sum to about one across the range.
void tonalWeights(float v, float& shadow, float& mid, float& highlight) {
    const float a = 0.25f, b = 0.333f, scale = 0.7f;
    const float s = std::min(1.0f, std::max(0.0f, (v - b) / -a + 0.5f));
    const float h = std::min(1.0f, std::max(0.0f, (v + b - 1.0f) / a + 0.5f));
    const float m1 = std::min(1.0f, std::max(0.0f, (v - b) / a + 0.5f));
    const float m2 = std::min(1.0f, std::max(0.0f, (v + b - 1.0f) / -a + 0.5f));
    shadow = s * scale;
    mid = m1 * m2 * scale;
    highlight = h * scale;
}

} // namespace

QString adjustmentName(AdjustmentKind kind) {
    switch (kind) {
    case AdjustmentKind::Curves: return QObject::tr("Curves");
    case AdjustmentKind::Levels: return QObject::tr("Levels");
    case AdjustmentKind::HueSaturation: return QObject::tr("Hue/Saturation");
    case AdjustmentKind::BlackWhite: return QObject::tr("Black & White");
    case AdjustmentKind::ColorBalance: return QObject::tr("Color Balance");
    case AdjustmentKind::Exposure: return QObject::tr("Exposure");
    case AdjustmentKind::GradientMap: return QObject::tr("Gradient Map");
    case AdjustmentKind::Grain: return QObject::tr("Grain");
    case AdjustmentKind::Invert: return QObject::tr("Invert");
    case AdjustmentKind::GaussianBlur: return QObject::tr("Gaussian Blur");
    case AdjustmentKind::MotionBlur: return QObject::tr("Motion Blur");
    case AdjustmentKind::Sharpen: return QObject::tr("Sharpen");
    case AdjustmentKind::AddNoise: return QObject::tr("Add Noise");
    case AdjustmentKind::Vignette: return QObject::tr("Vignette");
    case AdjustmentKind::BloomGlow: return QObject::tr("Bloom / Glow");
    case AdjustmentKind::TonalContrast: return QObject::tr("Tonal Contrast");
    case AdjustmentKind::ReduceNoise: return QObject::tr("Reduce Noise");
    case AdjustmentKind::ProgressiveBlur: return QObject::tr("Progressive Blur");
    case AdjustmentKind::RGBSplit: return QObject::tr("RGB Split");
    case AdjustmentKind::LensEffects: return QObject::tr("Lens Effects");
    case AdjustmentKind::Dither: return QObject::tr("Dither");
    case AdjustmentKind::Scanlines: return QObject::tr("Scanlines");
    case AdjustmentKind::LensCorrection: return QObject::tr("Lens Correction");
    case AdjustmentKind::VolumetricLight: return QObject::tr("Volumetric Light");
    case AdjustmentKind::RimLight: return QObject::tr("Rim Light");
    case AdjustmentKind::CameraRaw: return QObject::tr("Camera Raw Filter");
    case AdjustmentKind::RemoveBackground: return QObject::tr("Remove Background");
    case AdjustmentKind::ContentAwareFill: return QObject::tr("Content-Aware Fill");
    }
    return {};
}

std::optional<Filters::Kind> filterKind(AdjustmentKind kind) {
    switch (kind) {
    case AdjustmentKind::GaussianBlur: return Filters::Kind::GaussianBlur;
    case AdjustmentKind::MotionBlur: return Filters::Kind::MotionBlur;
    case AdjustmentKind::Sharpen: return Filters::Kind::Sharpen;
    case AdjustmentKind::AddNoise: return Filters::Kind::AddNoise;
    case AdjustmentKind::Vignette: return Filters::Kind::Vignette;
    case AdjustmentKind::BloomGlow: return Filters::Kind::BloomGlow;
    case AdjustmentKind::TonalContrast: return Filters::Kind::TonalContrast;
    case AdjustmentKind::ReduceNoise: return Filters::Kind::ReduceNoise;
    case AdjustmentKind::ProgressiveBlur: return Filters::Kind::ProgressiveBlur;
    case AdjustmentKind::RGBSplit: return Filters::Kind::RGBSplit;
    case AdjustmentKind::LensEffects: return Filters::Kind::LensEffects;
    case AdjustmentKind::Dither: return Filters::Kind::Dither;
    case AdjustmentKind::Scanlines: return Filters::Kind::Scanlines;
    case AdjustmentKind::LensCorrection: return Filters::Kind::LensCorrection;
    case AdjustmentKind::VolumetricLight: return Filters::Kind::VolumetricLight;
    case AdjustmentKind::RimLight: return Filters::Kind::RimLight;
    case AdjustmentKind::CameraRaw: return Filters::Kind::CameraRaw;
    case AdjustmentKind::RemoveBackground: return Filters::Kind::RemoveBackground;
    case AdjustmentKind::ContentAwareFill: return Filters::Kind::ContentAwareFill;
    default: return std::nullopt;
    }
}

// MARK: Levels

QString levelsChannelName(LevelsChannel channel) {
    switch (channel) {
    case LevelsChannel::RGB: return QStringLiteral("RGB");
    case LevelsChannel::Red: return QObject::tr("Red");
    case LevelsChannel::Green: return QObject::tr("Green");
    case LevelsChannel::Blue: return QObject::tr("Blue");
    }
    return {};
}

LevelRange LevelRange::normalized() const {
    LevelRange result = *this;
    result.black = clampTo(black, 0, 254, 0);
    result.white = clampTo(white, result.black + 1, 255, 255);
    result.gamma = clampTo(gamma, 0.1, 9.99, 1);
    result.outputBlack = clampTo(outputBlack, 0, 255, 0);
    result.outputWhite = clampTo(outputWhite, 0, 255, 255);
    return result;
}

double LevelRange::apply(double value) const {
    const LevelRange s = normalized();
    const double input = std::min(1.0, std::max(0.0, (value * 255 - s.black) / (s.white - s.black)));
    return (s.outputBlack + std::pow(input, 1 / s.gamma) * (s.outputWhite - s.outputBlack)) / 255;
}

bool LevelsSettings::isIdentity() const {
    return std::all_of(ranges.begin(), ranges.end(), [](const LevelRange& range) { return range.normalized() == LevelRange(); });
}

double LevelsSettings::apply(double value, LevelsChannel which) const {
    return ranges[0].apply(ranges[size_t(which)].apply(value));
}

double levelsHistogramScale(const std::array<double, 256>& bins) {
    double peak = 0;
    for (double bin : bins)
        if (std::isfinite(bin) && bin > 0) peak = std::max(peak, bin);
    if (!(peak > 0)) return 0;
    std::vector<double> interior;
    for (size_t i = 1; i + 1 < bins.size(); ++i)
        if (std::isfinite(bins[i]) && bins[i] > 0) interior.push_back(bins[i]);
    if (interior.empty()) return peak;
    std::sort(interior.begin(), interior.end());
    const double typicalPeak = interior[size_t(double(interior.size() - 1) * 0.95)];
    return std::min(peak, typicalPeak * 4);
}

QString levelsAutoName(LevelsAuto mode) {
    switch (mode) {
    case LevelsAuto::Contrast: return QObject::tr("Contrast");
    case LevelsAuto::Color: return QObject::tr("Color");
    case LevelsAuto::Neutral: return QObject::tr("Color + neutral midtones");
    }
    return {};
}

LevelsSettings autoLevels(LevelsAuto mode, const LevelsHistogram& histogram) {
    LevelsSettings result;
    // The tones past the darkest and lightest 0.1%.
    auto endpoints = [](const std::array<double, 256>& bins) -> std::optional<std::pair<double, double>> {
        double total = 0;
        for (double bin : bins) total += bin;
        if (!(total > 0)) return std::nullopt;
        double sum = 0;
        int low = 0, high = 255;
        for (int i = 0; i < 256; ++i) {
            sum += bins[size_t(i)];
            if (sum > total * 0.001) { low = i; break; }
        }
        sum = 0;
        for (int i = 255; i >= 0; --i) {
            sum += bins[size_t(i)];
            if (sum > total * 0.001) { high = i; break; }
        }
        if (low >= high) return std::nullopt;
        return std::pair{double(low), double(high)};
    };
    if (mode == LevelsAuto::Contrast) {
        // A shared interval keeps the channels' relationships.
        std::optional<double> low, high;
        for (int c = 1; c <= 3; ++c)
            if (const auto limits = endpoints(histogram[size_t(c)])) {
                low = low ? std::min(*low, limits->first) : limits->first;
                high = high ? std::max(*high, limits->second) : limits->second;
            }
        if (low && high && *low < *high) {
            LevelRange range;
            range.black = *low;
            range.white = *high;
            result.ranges[0] = range;
        }
    } else {
        for (int c = 1; c <= 3; ++c) {
            const auto limits = endpoints(histogram[size_t(c)]);
            if (!limits) continue;
            LevelRange range;
            range.black = limits->first;
            range.white = limits->second;
            if (mode == LevelsAuto::Neutral) {
                double total = 0, weighted = 0;
                for (int i = 0; i < 256; ++i) {
                    total += histogram[size_t(c)][size_t(i)];
                    weighted += range.apply(i / 255.0) * histogram[size_t(c)][size_t(i)];
                }
                const double mean = weighted / total;
                if (mean > 0 && mean < 1) range.gamma = std::min(9.99, std::max(0.1, std::log(mean) / std::log(0.5)));
            }
            result.ranges[size_t(c)] = range;
        }
    }
    return result;
}

QString levelsSampleName(LevelsSample mode) {
    switch (mode) {
    case LevelsSample::Black: return QObject::tr("Black");
    case LevelsSample::Gray: return QObject::tr("Gray");
    case LevelsSample::White: return QObject::tr("White");
    }
    return {};
}

LevelsSettings sampleLevels(const LevelsSettings& settings, const std::array<double, 3>& rgb, LevelsSample mode) {
    LevelsSettings result = settings;
    result.ranges[0] = LevelRange();
    for (int c = 1; c <= 3; ++c) {
        LevelRange range = result.ranges[size_t(c)];
        const double v = rgb[size_t(c - 1)] * 255;
        switch (mode) {
        case LevelsSample::Black: range.black = std::min(range.white - 1, std::max(0.0, v)); break;
        case LevelsSample::White: range.white = std::max(range.black + 1, std::min(255.0, v)); break;
        case LevelsSample::Gray: {
            const double fraction = (v - range.black) / (range.white - range.black);
            if (!(fraction > 0 && fraction < 1)) continue;
            range.gamma = std::log(fraction) / std::log(0.5);
            break;
        }
        }
        range.outputBlack = 0;
        range.outputWhite = 255;
        result.ranges[size_t(c)] = range.normalized();
    }
    return result;
}

// MARK: Curves

bool CurvesSettings::isStraight(const QList<CurvePoint>& points) {
    return points.size() == 2 && points[0] == CurvePoint{0, 0} && points[1] == CurvePoint{255, 255};
}

bool CurvesSettings::isValid() const {
    for (const QList<CurvePoint>& points : channels) {
        if (points.size() < 2 || points.size() > 32 || points.first().x != 0 || points.last().x != 255) return false;
        for (int i = 0; i < points.size(); ++i) {
            const CurvePoint& p = points[i];
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || p.x < 0 || p.x > 255 || p.y < 0 || p.y > 255) return false;
            if (i > 0 && !(points[i - 1].x < p.x)) return false;
        }
    }
    return true;
}

bool CurvesSettings::isIdentity() const {
    return std::all_of(channels.begin(), channels.end(), [](const QList<CurvePoint>& points) { return isStraight(points); });
}

double CurvesSettings::value(double x, int channel) const {
    const QList<CurvePoint>& p = channels[size_t(channel)];
    const int n = int(p.size());
    int last = -1;
    for (int j = 0; j < n; ++j)
        if (p[j].x <= x) last = j;
    const int i = std::min(n - 2, std::max(0, last));
    std::vector<double> d(size_t(n - 1));
    for (int j = 0; j + 1 < n; ++j) d[size_t(j)] = (p[j + 1].y - p[j].y) / (p[j + 1].x - p[j].x);
    auto slope = [&](int j) {
        if (j == 0) return d[0];
        if (j == n - 1) return d.back();
        if (d[size_t(j - 1)] * d[size_t(j)] <= 0) return 0.0;
        return 2 / (1 / d[size_t(j - 1)] + 1 / d[size_t(j)]);
    };
    const double h = p[i + 1].x - p[i].x, t = std::min(1.0, std::max(0.0, (x - p[i].x) / h));
    const double y = (2 * t * t * t - 3 * t * t + 1) * p[i].y + (t * t * t - 2 * t * t + t) * h * slope(i)
        + (-2 * t * t * t + 3 * t * t) * p[i + 1].y + (t * t * t - t * t) * h * slope(i + 1);
    return std::min(255.0, std::max(0.0, y));
}

// MARK: Hue/Saturation

QString colorRangeName(ColorRange range) {
    switch (range) {
    case ColorRange::Master: return QObject::tr("Master");
    case ColorRange::Reds: return QObject::tr("Reds");
    case ColorRange::Yellows: return QObject::tr("Yellows");
    case ColorRange::Greens: return QObject::tr("Greens");
    case ColorRange::Cyans: return QObject::tr("Cyans");
    case ColorRange::Blues: return QObject::tr("Blues");
    case ColorRange::Magentas: return QObject::tr("Magentas");
    }
    return {};
}

HueBand HueBand::defaultBand(ColorRange range) {
    switch (range) {
    case ColorRange::Master: return {0, 0, 360, 360};
    case ColorRange::Reds: return {315, 345, 15, 45};
    case ColorRange::Yellows: return {15, 45, 75, 105};
    case ColorRange::Greens: return {75, 105, 135, 165};
    case ColorRange::Cyans: return {135, 165, 195, 225};
    case ColorRange::Blues: return {195, 225, 255, 285};
    case ColorRange::Magentas: return {255, 285, 315, 345};
    }
    return {};
}

double HueBand::forward(double from, double to) {
    const double delta = std::fmod(to - from, 360.0);
    return delta < 0 ? delta + 360 : delta;
}

double HueBand::weight(double hue) const {
    const double span = forward(falloffStart, falloffEnd);
    if (!(span > 0)) return 1; // Master covers everything.
    const double position = forward(falloffStart, hue);
    if (position > span) return 0;
    const double rampIn = forward(falloffStart, rangeStart);
    const double plateauEnd = forward(falloffStart, rangeEnd);
    if (position < rampIn) return rampIn > 0 ? position / rampIn : 1;
    if (position <= plateauEnd) return 1;
    const double rampOut = span - plateauEnd;
    return rampOut > 0 ? (span - position) / rampOut : 1;
}

HueBand HueBand::centered(double hue) const {
    const double core = forward(rangeStart, rangeEnd);
    const double leading = forward(falloffStart, rangeStart);
    const double trailing = forward(rangeEnd, falloffEnd);
    const double start = wrapDegrees(hue - core / 2);
    return {wrapDegrees(start - leading), start, wrapDegrees(start + core), wrapDegrees(start + core + trailing)};
}

void HueBand::include(double hue) {
    if (weight(hue) >= 1) return;
    const double shoulderIn = forward(falloffStart, rangeStart);
    const double shoulderOut = forward(rangeEnd, falloffEnd);
    if (forward(hue, rangeStart) <= forward(rangeEnd, hue)) {
        rangeStart = hue;
        falloffStart = hue - shoulderIn;
    } else {
        rangeEnd = hue;
        falloffEnd = hue + shoulderOut;
    }
    normalize();
}

void HueBand::exclude(double hue) {
    if (!(weight(hue) > 0)) return;
    const double shoulderIn = forward(falloffStart, rangeStart);
    const double shoulderOut = forward(rangeEnd, falloffEnd);
    if (forward(falloffStart, hue) <= forward(hue, falloffEnd)) {
        falloffStart = hue + 1;
        rangeStart = hue + 1 + shoulderIn;
    } else {
        falloffEnd = hue - 1;
        rangeEnd = hue - 1 - shoulderOut;
    }
    normalize();
}

void HueBand::normalize() {
    falloffStart = wrapDegrees(falloffStart);
    rangeStart = wrapDegrees(rangeStart);
    rangeEnd = wrapDegrees(rangeEnd);
    falloffEnd = wrapDegrees(falloffEnd);
    if (forward(falloffStart, falloffEnd) > 350) falloffEnd = wrapDegrees(falloffStart + 350);
}

void HueBand::setHandle(int index, double degrees) {
    HueBand updated = *this;
    const double value = std::fmod(std::fmod(degrees, 360.0) + 360, 360.0);
    switch (index) {
    case 0: updated.falloffStart = value; break;
    case 1: updated.rangeStart = value; break;
    case 2: updated.rangeEnd = value; break;
    default: updated.falloffEnd = value; break;
    }
    const double span = forward(updated.falloffStart, updated.falloffEnd);
    const double toStart = forward(updated.falloffStart, updated.rangeStart);
    const double toEnd = forward(updated.falloffStart, updated.rangeEnd);
    if (!(span > 1 && span <= 350 && toStart <= toEnd && toEnd <= span)) return;
    *this = updated;
}

std::array<HueBand, 7> HueSaturationSettings::defaultBands() {
    std::array<HueBand, 7> bands;
    for (int i = 0; i < 7; ++i) bands[size_t(i)] = HueBand::defaultBand(ColorRange(i));
    return bands;
}

HueSaturationSettings HueSaturationSettings::colorizeStart() {
    HueSaturationSettings settings;
    settings.colorize = true;
    settings.adjustments[int(ColorRange::Master)] = RangeAdjustment{0, 25, 0};
    return settings;
}

bool HueSaturationSettings::isIdentity() const {
    if (colorize) return false;
    for (const RangeAdjustment& adjustment : adjustments)
        if (!adjustment.isZero()) return false;
    return true;
}

double HueSaturationSettings::weight(ColorRange colorRange, double hue) const {
    if (colorRange == ColorRange::Master) return 1;
    const double w = bands[size_t(colorRange)].weight(hue);
    return invertRange && colorRange == range ? 1 - w : w;
}

namespace HueSaturation {

double adjustedSaturation(double saturation, double amount) {
    const double a = std::min(1.0, std::max(-1.0, amount / 100));
    if (!(a > 0)) return std::max(0.0, saturation * (1 + a));
    return a >= 1 ? (saturation > 0 ? 1 : 0) : std::min(1.0, saturation / (1 - a));
}

double shiftedHue(double hue, const HueSaturationSettings& settings) {
    double shift = 0;
    for (auto it = settings.adjustments.cbegin(); it != settings.adjustments.cend(); ++it)
        if (it.value().hue != 0) shift += it.value().hue * settings.weight(ColorRange(it.key()), hue);
    const double shifted = std::fmod(hue + shift, 360.0);
    return shifted < 0 ? shifted + 360 : shifted;
}

std::array<double, 3> adjust(double red, double green, double blue, const HueSaturationSettings& settings) {
    return adjustHSL(red, green, blue, settings, hueResponse(settings));
}

QList<float> cube(const HueSaturationSettings& settings) {
    const auto response = hueResponse(settings);
    QList<float> values(dimension * dimension * dimension * 3);
    qsizetype index = 0;
    const double step = dimension - 1;
    for (int blue = 0; blue < dimension; ++blue)
        for (int green = 0; green < dimension; ++green)
            for (int red = 0; red < dimension; ++red) {
                const auto color = adjustHSL(red / step, green / step, blue / step, settings, response);
                values[index++] = float(color[0]);
                values[index++] = float(color[1]);
                values[index++] = float(color[2]);
            }
    return values;
}

} // namespace HueSaturation

// MARK: The others

bool ExposureSettings::isValid() const {
    return exposure >= exposureMin && exposure <= exposureMax && offset >= offsetMin && offset <= offsetMax && gamma >= gammaMin
        && gamma <= gammaMax;
}

ExposureSettings ExposureSettings::normalized() const {
    return {clampTo(exposure, exposureMin, exposureMax, 0), clampTo(offset, offsetMin, offsetMax, 0), clampTo(gamma, gammaMin, gammaMax, 1)};
}

bool BlackWhiteSettings::isValid() const {
    for (double value : {reds, yellows, greens, cyans, blues, magentas})
        if (!std::isfinite(value) || value < minimum || value > maximum) return false;
    return std::isfinite(tintHue) && tintHue >= 0 && tintHue <= 360 && std::isfinite(tintSaturation) && tintSaturation >= 0
        && tintSaturation <= 100;
}

bool ColorBalanceSettings::isValid() const {
    for (const auto* group : {&shadows, &midtones, &highlights})
        for (double value : *group)
            if (!std::isfinite(value) || value < minimum || value > maximum) return false;
    return true;
}

bool ColorBalanceSettings::isIdentity() const {
    for (const auto* group : {&shadows, &midtones, &highlights})
        for (double value : *group)
            if (value != 0) return false;
    return true;
}

bool GrainSettings::isValid() const {
    return amount >= amountMin && amount <= amountMax && size >= sizeMin && size <= sizeMax && roughness >= roughnessMin
        && roughness <= roughnessMax;
}

bool AdjustmentSettings::isIdentity() const {
    if (const auto filterKind = pe::filterKind(kind)) return Filters::isIdentity(*filterKind, filter);
    switch (kind) {
    case AdjustmentKind::Curves: return curves.isIdentity();
    case AdjustmentKind::Levels: return levels.isIdentity();
    case AdjustmentKind::HueSaturation: return hueSaturation.isIdentity();
    case AdjustmentKind::ColorBalance: return colorBalance.isIdentity();
    case AdjustmentKind::Exposure: return exposure.isIdentity();
    case AdjustmentKind::Grain: return !(grain.amount > 0);
    case AdjustmentKind::BlackWhite:
    case AdjustmentKind::GradientMap:
    default: return false;
    }
}

bool AdjustmentSettings::isValid() const {
    switch (kind) {
    case AdjustmentKind::Curves: return curves.isValid();
    case AdjustmentKind::Exposure: return exposure.isValid();
    case AdjustmentKind::BlackWhite: return blackWhite.isValid();
    case AdjustmentKind::ColorBalance: return colorBalance.isValid();
    case AdjustmentKind::Grain: return grain.isValid();
    case AdjustmentKind::GradientMap: return gradientMap.shadows.isValid() && gradientMap.highlights.isValid();
    default: return !isFilter(kind) || filter == filter.normalized();
    }
}

namespace Adjustments {

std::array<std::array<float, 256>, 3> tables(const AdjustmentSettings& settings) {
    std::array<std::array<float, 256>, 3> result{};
    if (settings.kind == AdjustmentKind::Exposure) {
        const ExposureSettings& e = settings.exposure;
        const double scale = std::pow(2.0, e.exposure);
        for (int index = 0; index < 256; ++index) {
            const double encoded = index / 255.0;
            double linear = encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
            linear = std::pow(std::max(0.0, linear * scale + e.offset), 1 / e.gamma);
            const double output = linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
            for (auto& table : result) table[size_t(index)] = float(std::min(1.0, std::max(0.0, output)));
        }
    } else if (settings.kind == AdjustmentKind::Curves) {
        for (int channel = 1; channel <= 3; ++channel)
            for (int index = 0; index < 256; ++index)
                result[size_t(channel - 1)][size_t(index)] = float(settings.curves.value(settings.curves.value(index, channel), 0) / 255);
    } else {
        const LevelsChannel channels[] = {LevelsChannel::Red, LevelsChannel::Green, LevelsChannel::Blue};
        for (int channel = 0; channel < 3; ++channel)
            for (int index = 0; index < 256; ++index)
                result[size_t(channel)][size_t(index)] = float(settings.levels.apply(index / 255.0, channels[channel]));
    }
    return result;
}

QImage apply(const QImage& image, const AdjustmentSettings& settings, QPointF origin, double unitsPerPixel,
             const FilterJob& job) {
    if (image.isNull()) return image;
    if (const auto kind = filterKind(settings.kind)) {
        FilterJob placed = job;
        if (unitsPerPixel > 0) placed.noiseOrigin += origin / unitsPerPixel;
        return Filters::run(*kind, image, settings.filter, placed);
    }
    const bool deep = image.depth() > 32;
    QImage result = image.convertToFormat(deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_RGBA8888_Premultiplied);
    switch (settings.kind) {
    case AdjustmentKind::Levels:
    case AdjustmentKind::Curves:
    case AdjustmentKind::Exposure: {
        const auto lookup = tables(settings);
        mapColors(result, [&](float* c, int, int) {
            for (int i = 0; i < 3; ++i) {
                const float x = std::min(255.0f, std::max(0.0f, c[i] * 255.0f));
                const int lo = int(x), hi = lo < 255 ? lo + 1 : 255;
                const auto& table = lookup[size_t(i)];
                c[i] = table[size_t(lo)] + (table[size_t(hi)] - table[size_t(lo)]) * (x - lo);
            }
        });
        break;
    }
    case AdjustmentKind::HueSaturation: {
        const QList<float> cube = HueSaturation::cube(settings.hueSaturation);
        const int dimension = HueSaturation::dimension;
        const float* entries = cube.constData();
        const qsizetype dy = dimension, dz = qsizetype(dimension) * dimension;
        mapColors(result, [&](float* c, int, int) {
            float fraction[3];
            int lo[3];
            for (int i = 0; i < 3; ++i) {
                const float position = std::min(1.0f, c[i]) * float(dimension - 1);
                lo[i] = std::min(dimension - 2, int(position));
                fraction[i] = position - float(lo[i]);
            }
            const float* base = entries + (lo[0] + lo[1] * dy + lo[2] * dz) * 3;
            const qsizetype sx = 3, sy = dy * 3, sz = dz * 3;
            for (int i = 0; i < 3; ++i) {
                const float* e = base + i;
                const float x00 = e[0] + (e[sx] - e[0]) * fraction[0];
                const float x10 = e[sy] + (e[sy + sx] - e[sy]) * fraction[0];
                const float x01 = e[sz] + (e[sz + sx] - e[sz]) * fraction[0];
                const float x11 = e[sz + sy] + (e[sz + sy + sx] - e[sz + sy]) * fraction[0];
                const float y0 = x00 + (x10 - x00) * fraction[1];
                const float y1 = x01 + (x11 - x01) * fraction[1];
                c[i] = y0 + (y1 - y0) * fraction[2];
            }
        });
        break;
    }
    case AdjustmentKind::BlackWhite: {
        const BlackWhiteSettings& s = settings.blackWhite;
        // Red, yellow, green, cyan, blue, magenta.
        const float weights[6] = {float(s.reds / 100), float(s.yellows / 100), float(s.greens / 100),
                                  float(s.cyans / 100), float(s.blues / 100), float(s.magentas / 100)};
        const double tintSaturation = s.tintSaturation / 100;
        mapColors(result, [&](float* c, int, int) {
            const float r = c[0], g = c[1], b = c[2];
            const float mx = std::max({r, g, b}), mn = std::min({r, g, b});
            const float md = r + g + b - mx - mn;
            int primary, secondary;
            if (mx == r) { primary = 0; secondary = g >= b ? 1 : 5; }
            else if (mx == g) { primary = 2; secondary = r >= b ? 1 : 3; }
            else { primary = 4; secondary = g >= r ? 3 : 5; }
            float gray = mn + (md - mn) * weights[secondary] + (mx - md) * weights[primary];
            gray = std::min(1.0f, std::max(0.0f, gray));
            c[0] = c[1] = c[2] = gray;
            if (s.tint && tintSaturation > 0) {
                // The gray becomes the lightness of a color at the chosen hue.
                const double chroma = (1.0 - std::abs(2.0 * gray - 1.0)) * tintSaturation;
                const double hp = std::fmod(s.tintHue, 360.0) / 60.0;
                const double xx = chroma * (1.0 - std::abs(std::fmod(hp, 2.0) - 1.0));
                double r1 = 0, g1 = 0, b1 = 0;
                if (hp < 1) { r1 = chroma; g1 = xx; }
                else if (hp < 2) { r1 = xx; g1 = chroma; }
                else if (hp < 3) { g1 = chroma; b1 = xx; }
                else if (hp < 4) { g1 = xx; b1 = chroma; }
                else if (hp < 5) { r1 = xx; b1 = chroma; }
                else { r1 = chroma; b1 = xx; }
                const double m = gray - chroma / 2.0;
                c[0] = float(std::min(1.0, std::max(0.0, r1 + m)));
                c[1] = float(std::min(1.0, std::max(0.0, g1 + m)));
                c[2] = float(std::min(1.0, std::max(0.0, b1 + m)));
            }
        });
        break;
    }
    case AdjustmentKind::ColorBalance: {
        if (settings.colorBalance.isIdentity()) break;
        const ColorBalanceSettings& s = settings.colorBalance;
        float shadows[3], midtones[3], highlights[3];
        for (int i = 0; i < 3; ++i) {
            shadows[i] = float(s.shadows[size_t(i)] / 100);
            midtones[i] = float(s.midtones[size_t(i)] / 100);
            highlights[i] = float(s.highlights[size_t(i)] / 100);
        }
        mapColors(result, [&](float* c, int, int) {
            const float before = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
            for (int i = 0; i < 3; ++i) {
                float sh, mid, hi;
                tonalWeights(c[i], sh, mid, hi);
                c[i] = std::min(1.0f, std::max(0.0f, c[i] + shadows[i] * sh + midtones[i] * mid + highlights[i] * hi));
            }
            if (s.preserveLuminosity) {
                const float after = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
                if (after > 0.0001f) {
                    const float ratio = before / after;
                    for (int i = 0; i < 3; ++i) c[i] = std::min(1.0f, std::max(0.0f, c[i] * ratio));
                }
            }
        });
        break;
    }
    case AdjustmentKind::GradientMap: {
        const auto [dark, light] = settings.gradientMap.ends();
        const float from[3] = {float(dark.redF()), float(dark.greenF()), float(dark.blueF())};
        const float to[3] = {float(light.redF()), float(light.greenF()), float(light.blueF())};
        mapColors(result, [&](float* c, int, int) {
            const float level = std::min(1.0f, 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]);
            for (int i = 0; i < 3; ++i) c[i] = from[i] + (to[i] - from[i]) * level;
        });
        break;
    }
    case AdjustmentKind::Grain: {
        const GrainSettings& s = settings.grain;
        if (!(s.amount > 0) || !(unitsPerPixel > 0)) break;
        const double size = s.size > 0 ? s.size : 1;
        const float strength = float(std::min(1.0, s.amount / 100.0)) * 0.35f * 255.0f;
        const float rough = float(std::min(1.0, std::max(0.0, s.roughness / 100.0)));
        const quint32 fineSeed = mix32(s.seed ^ 0xA511E9B3U);
        // Roughness adds smaller, less regular particles that stay in proportion to Size.
        const double detailSize = std::max(0.5, size * 0.35);
        mapColors(result, [&](float* c, int x, int y) {
            const double u = origin.x() + (x + 0.5) * unitsPerPixel, v = origin.y() + (y + 0.5) * unitsPerPixel;
            const float smooth = grainField(u, v, size, s.seed);
            const float fine = grainField(u, v, detailSize, fineSeed);
            const float noise = smooth + (fine - smooth) * rough;
            const float level = std::min(1.0f, 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]);
            // Film grain shows most in the midtones.
            const float delta = noise * strength * (0.4f + 2.4f * level * (1.0f - level)) / 255.0f;
            for (int i = 0; i < 3; ++i) c[i] = std::min(1.0f, std::max(0.0f, c[i] + delta));
        });
        break;
    }
    case AdjustmentKind::Invert:
        mapColors(result, [](float* c, int, int) {
            for (int i = 0; i < 3; ++i) c[i] = 1 - c[i];
        });
        break;
    default: break;
    }
    return result.convertToFormat(image.format());
}

QImage blendThroughSelection(const QImage& result, const QImage& original, const QTransform& pixelToDocument,
                             const SelectionClip& clip) {
    QImage blended = original.convertToFormat(result.format());
    if (blended.size() != result.size()) return result;
    const int channels = result.depth() / 8;
    if (result.depth() > 32) {
        forEachCovered(result.size(), pixelToDocument, clip, [&](int x, int y, double c) {
            const quint16* in = reinterpret_cast<const quint16*>(result.constScanLine(y)) + x * 4;
            quint16* out = reinterpret_cast<quint16*>(blended.scanLine(y)) + x * 4;
            for (int i = 0; i < 4; ++i) out[i] = quint16(std::lround(in[i] * c + out[i] * (1 - c)));
        });
    } else {
        forEachCovered(result.size(), pixelToDocument, clip, [&](int x, int y, double c) {
            const uchar* in = result.constScanLine(y) + x * channels;
            uchar* out = blended.scanLine(y) + x * channels;
            for (int i = 0; i < channels; ++i) out[i] = uchar(std::lround(in[i] * c + out[i] * (1 - c)));
        });
    }
    return blended;
}

LevelsHistogram histogram(const QImage& image, const QTransform& pixelToDocument, const SelectionClip* clip) {
    LevelsHistogram bins{};
    if (image.isNull()) return bins;
    const QImage pixels = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const bool identity = pixelToDocument.isIdentity();
    for (int y = 0; y < pixels.height(); ++y) {
        const uchar* p = pixels.constScanLine(y);
        for (int x = 0; x < pixels.width(); ++x, p += 4) {
            if (!p[3]) continue;
            double weight = p[3] / 255.0;
            if (clip) {
                weight *= identity ? clip->at(x, y) : clip->at(pixelToDocument.map(QPointF(x + 0.5, y + 0.5)));
                if (!(weight > 0)) continue;
            }
            for (int channel = 0; channel < 3; ++channel) {
                const int value = int(std::min(255.0, std::round(p[channel] * 255.0 / p[3])));
                bins[size_t(channel + 1)][size_t(value)] += weight;
                bins[0][size_t(value)] += weight / 3.0;
            }
        }
    }
    return bins;
}

} // namespace Adjustments

} // namespace pe
