#pragma once

#include "document/Filters.h"
#include "document/Selection.h"

#include <QColor>
#include <QImage>
#include <QList>
#include <QMap>
#include <QString>
#include <QTransform>
#include <array>
#include <optional>

// Image › Adjustments: the color changes a layer's pixels go through, ported from Compositor's ImageAdjustments.swift,
// Curves.swift, Levels.swift, LevelsAutomatic.swift, HueSaturation.swift, AdjustPixels.c and LevelsPixels.c
// (MIT, Robbie Tilton). Each works on unpremultiplied color and keeps alpha; 8- and 16-bit layers alike.
namespace pe {

// The order of the Image menu and New Adjustment Layer (LayerAdjustment.swift, imageAdjustments), then the Filter
// menu's filters that can also be adjustment layers (filters), then the Filter menu's others, each in its menu's order.
enum class AdjustmentKind {
    Curves, Levels, HueSaturation, BlackWhite, ColorBalance, Exposure, GradientMap, Grain, Invert,
    GaussianBlur, MotionBlur, ProgressiveBlur, Sharpen, ReduceNoise, AddNoise, Vignette, BloomGlow, RGBSplit, LensEffects, TonalContrast,
    Dither, Scanlines, VolumetricLight, RimLight, LensCorrection, CameraRaw, RemoveBackground,
    ContentAwareFill // Edit › Content-Aware Fill…, which runs as a filter on the selection.
};
constexpr AdjustmentKind lastImageAdjustment = AdjustmentKind::Invert;
constexpr AdjustmentKind lastLayerKind = AdjustmentKind::TonalContrast; // The last that can be an adjustment layer.
constexpr AdjustmentKind lastFilterMenuKind = AdjustmentKind::RemoveBackground; // The Filter menu's last.
constexpr AdjustmentKind lastAdjustmentKind = AdjustmentKind::ContentAwareFill;
// The filters that look for the subject as they open.
inline bool needsSubject(AdjustmentKind kind) {
    return kind == AdjustmentKind::RimLight || kind == AdjustmentKind::VolumetricLight || kind == AdjustmentKind::RemoveBackground;
}
inline bool isLayerable(AdjustmentKind kind) { return int(kind) <= int(lastLayerKind); }
QString adjustmentName(AdjustmentKind kind); // "Curves", "Hue/Saturation", "Black & White" …
// The filter a kind runs, for the Filter menu's kinds.
std::optional<Filters::Kind> filterKind(AdjustmentKind kind);
inline bool isFilter(AdjustmentKind kind) { return filterKind(kind).has_value(); }

// MARK: Levels

enum class LevelsChannel { RGB, Red, Green, Blue };
QString levelsChannelName(LevelsChannel channel);

struct LevelRange {
    double black = 0;
    double gamma = 1;
    double white = 255;
    double outputBlack = 0;
    double outputWhite = 255;
    LevelRange normalized() const;
    double apply(double value) const; // 0–1 in and out.
    friend bool operator==(const LevelRange&, const LevelRange&) = default;
};

struct LevelsSettings {
    LevelsChannel channel = LevelsChannel::RGB;
    std::array<LevelRange, 4> ranges{}; // RGB, then red, green, blue.
    LevelRange current() const { return ranges[size_t(channel)]; }
    void setCurrent(const LevelRange& range) { ranges[size_t(channel)] = range.normalized(); }
    bool isIdentity() const;
    // The color channel's own range, then the composite RGB one.
    double apply(double value, LevelsChannel channel) const;
    friend bool operator==(const LevelsSettings&, const LevelsSettings&) = default;
};

// Four 256-bin histograms (RGB, red, green, blue), each pixel weighted by its alpha and the selection.
using LevelsHistogram = std::array<std::array<double, 256>, 4>;
// Linear, with isolated spikes capped so a large flat background doesn't flatten the rest.
double levelsHistogramScale(const std::array<double, 256>& bins);

enum class LevelsAuto { Contrast, Color, Neutral };
QString levelsAutoName(LevelsAuto mode);
LevelsSettings autoLevels(LevelsAuto mode, const LevelsHistogram& histogram);

enum class LevelsSample { Black, Gray, White };
QString levelsSampleName(LevelsSample mode);
// `rgb` is an unpremultiplied color, 0–1: all three channels are calibrated to it together.
LevelsSettings sampleLevels(const LevelsSettings& settings, const std::array<double, 3>& rgb, LevelsSample mode);

// MARK: Curves

struct CurvePoint {
    double x = 0;
    double y = 0;
    friend bool operator==(const CurvePoint&, const CurvePoint&) = default;
};

struct CurvesSettings {
    LevelsChannel channel = LevelsChannel::RGB;
    std::array<QList<CurvePoint>, 4> channels{QList<CurvePoint>{{0, 0}, {255, 255}}, QList<CurvePoint>{{0, 0}, {255, 255}},
                                              QList<CurvePoint>{{0, 0}, {255, 255}}, QList<CurvePoint>{{0, 0}, {255, 255}}};
    bool isValid() const;
    bool isIdentity() const;
    // Shape-preserving cubic Hermite through the points, 0–255.
    double value(double x, int channel) const;
    static bool isStraight(const QList<CurvePoint>& points);
    friend bool operator==(const CurvesSettings&, const CurvesSettings&) = default;
};

// MARK: Hue/Saturation

enum class ColorRange { Master, Reds, Yellows, Greens, Cyans, Blues, Magentas };
QString colorRangeName(ColorRange range);

// A hue band in degrees, wrapping at 360: full strength from rangeStart to rangeEnd, fading out to the falloffs.
struct HueBand {
    double falloffStart = 0;
    double rangeStart = 0;
    double rangeEnd = 360;
    double falloffEnd = 360;
    static HueBand defaultBand(ColorRange range);
    static double forward(double from, double to); // Degrees from `from` forward to `to`, 0…360.
    double weight(double hue) const;
    HueBand centered(double hue) const;
    void include(double hue);
    void exclude(double hue);
    void setHandle(int index, double degrees);
    std::array<double, 4> handles() const { return {falloffStart, rangeStart, rangeEnd, falloffEnd}; }
    friend bool operator==(const HueBand&, const HueBand&) = default;

private:
    void normalize();
};

struct RangeAdjustment {
    double hue = 0;
    double saturation = 0;
    double lightness = 0;
    bool isZero() const { return hue == 0 && saturation == 0 && lightness == 0; }
    friend bool operator==(const RangeAdjustment&, const RangeAdjustment&) = default;
};

// Hue −180…180 (0…360 colorizing), Saturation −100…100 (0…100 colorizing), Lightness −100…100, for each range.
struct HueSaturationSettings {
    ColorRange range = ColorRange::Master; // Which one the sliders edit.
    bool colorize = false;
    bool invertRange = false; // The selected range applies outside its band instead.
    QMap<int, RangeAdjustment> adjustments;  // By ColorRange.
    std::array<HueBand, 7> bands = defaultBands();

    static std::array<HueBand, 7> defaultBands();
    static HueSaturationSettings colorizeStart();
    RangeAdjustment current() const { return adjustments.value(int(range)); }
    void setCurrent(const RangeAdjustment& value) { adjustments[int(range)] = value; }
    HueBand band() const { return bands[size_t(range)]; }
    void setBand(const HueBand& band) { bands[size_t(range)] = band; }
    bool isIdentity() const;
    double weight(ColorRange colorRange, double hue) const;
    friend bool operator==(const HueSaturationSettings&, const HueSaturationSettings&) = default;
};

namespace HueSaturation {
constexpr int dimension = 33;
// Saturation moved by −100…100 as Photoshop does: scaled toward gray, or divided by what's left.
double adjustedSaturation(double saturation, double amount);
double shiftedHue(double hue, const HueSaturationSettings& settings);
// One color through the settings, 0–1 in and out.
std::array<double, 3> adjust(double red, double green, double blue, const HueSaturationSettings& settings);
// The lookup cube: dimension³ RGB entries, red varying fastest.
QList<float> cube(const HueSaturationSettings& settings);
} // namespace HueSaturation

// MARK: The others (ImageAdjustments.swift)

struct ExposureSettings {
    static constexpr double exposureMin = -20, exposureMax = 20;
    static constexpr double offsetMin = -0.5, offsetMax = 0.5;
    static constexpr double gammaMin = 0.01, gammaMax = 9.99;
    double exposure = 0; // Stops.
    double offset = 0;   // Added in linear light.
    double gamma = 1;
    bool isValid() const;
    ExposureSettings normalized() const;
    bool isIdentity() const { return exposure == 0 && offset == 0 && gamma == 1; }
    friend bool operator==(const ExposureSettings&, const ExposureSettings&) = default;
};

struct GradientMapSettings {
    QColor shadows = Qt::black;
    QColor highlights = Qt::white;
    bool reversed = false;
    std::pair<QColor, QColor> ends() const { return reversed ? std::pair{highlights, shadows} : std::pair{shadows, highlights}; }
    friend bool operator==(const GradientMapSettings&, const GradientMapSettings&) = default;
};

struct BlackWhiteSettings {
    static constexpr double minimum = -200, maximum = 300;
    double reds = 40, yellows = 60, greens = 40, cyans = 60, blues = 20, magentas = 80;
    bool tint = false;
    double tintHue = 40;
    double tintSaturation = 20;
    bool isValid() const;
    friend bool operator==(const BlackWhiteSettings&, const BlackWhiteSettings&) = default;
};

struct ColorBalanceSettings {
    static constexpr double minimum = -100, maximum = 100;
    // Cyan/Red, Magenta/Green, Yellow/Blue for shadows, midtones and highlights.
    std::array<double, 3> shadows{};
    std::array<double, 3> midtones{};
    std::array<double, 3> highlights{};
    bool preserveLuminosity = true;
    bool isValid() const;
    bool isIdentity() const;
    friend bool operator==(const ColorBalanceSettings&, const ColorBalanceSettings&) = default;
};

struct GrainSettings {
    static constexpr double amountMin = 0, amountMax = 100;
    static constexpr double sizeMin = 0.5, sizeMax = 20;
    static constexpr double roughnessMin = 0, roughnessMax = 100;
    double amount = 25;
    double size = 1.5;      // Document pixels.
    double roughness = 50;
    quint32 seed = 0;
    bool isValid() const;
    friend bool operator==(const GrainSettings&, const GrainSettings&) = default;
};

// Everything an adjustment dialog edits, with the kind that applies.
struct AdjustmentSettings {
    AdjustmentKind kind = AdjustmentKind::Levels;
    LevelsSettings levels;
    CurvesSettings curves;
    HueSaturationSettings hueSaturation;
    BlackWhiteSettings blackWhite;
    ColorBalanceSettings colorBalance;
    ExposureSettings exposure;
    GradientMapSettings gradientMap;
    GrainSettings grain;
    FilterSettings filter;
    // Applying changes nothing: OK then records nothing.
    bool isIdentity() const;
    bool isValid() const;
    friend bool operator==(const AdjustmentSettings&, const AdjustmentSettings&) = default;
};

namespace Adjustments {
// The image through the adjustment, in its own format. Grain's pattern is placed by `origin` and `unitsPerPixel`
// (document space; a whole layer at 1:1 is zero and one). A filter runs with `job`, its noise placed by `origin` too.
QImage apply(const QImage& image, const AdjustmentSettings& settings, QPointF origin = {}, double unitsPerPixel = 1,
             const FilterJob& job = {});
// `result` over `original` through the selection's coverage at each pixel (`pixelToDocument` places the pixels).
QImage blendThroughSelection(const QImage& result, const QImage& original, const QTransform& pixelToDocument,
                             const SelectionClip& clip);
// Levels' histogram of the image, inside the selection when there is one.
LevelsHistogram histogram(const QImage& image, const QTransform& pixelToDocument = {}, const SelectionClip* clip = nullptr);
// The tables Levels, Curves and Exposure run each channel through: 3 × 256 outputs, 0–1.
std::array<std::array<float, 256>, 3> tables(const AdjustmentSettings& settings);
} // namespace Adjustments

} // namespace pe
