#pragma once

#include <QImage>
#include <QPointF>
#include <QString>
#include <array>
#include <optional>
#include <vector>

// Filter › Camera Raw Filter (CameraRaw.swift, CameraRawTables.swift, CameraRawShadows.swift, CameraRawColor.swift,
// CameraRawDetailOptics.swift, CameraRawGeometryCalibration.swift and CameraRawReset.swift, from Compositor, MIT):
// Photoshop's Camera Raw sliders on an already-rendered layer. Light, Color, Calibration, the Color Mixer, Color
// Grading and the parametric curve come from color tables measured from Photoshop's own Camera Raw Filter
// (resources/cameraraw), Shadows from coefficients fitted to its renders; the rest are the original's own C passes
// (pixels/AdjustPixels.c). Defaults leave the image unchanged.
namespace pe {

enum class CameraRawWhiteBalance { Custom, Auto };
// Glow's three looks. Warmth tints Diffusion and Bloom from cool to warm; Halation's fringe stays red.
enum class CameraRawGlowStyle { Diffusion, Bloom, Halation };
// Post-crop vignette. Highlight Priority is the style whose Highlights slider protects bright pixels.
enum class CameraRawVignetteStyle { HighlightPriority, ColorPriority, PaintOverlay };
// The clipping view while Alt is held on a Light slider, never written into the layer: clipped channels lit on black
// (Exposure, Highlights, Whites) or dark on white (Shadows, Blacks).
enum class CameraRawClipping { Highlights = 1, Shadows = 2 };
enum class CameraRawUpright { Off, Guided };
enum class CameraRawProjection { Perspective, Rectilinear };
enum class CameraRawPointChannel { RGB, Red, Green, Blue };

QString cameraRawWhiteBalanceName(CameraRawWhiteBalance value);
QString cameraRawGlowStyleName(CameraRawGlowStyle value);
QString cameraRawVignetteStyleName(CameraRawVignetteStyle value);
QString cameraRawProcessName(int version); // "Version 1"…"Version 6".
QString cameraRawProcessSummary(int version);

// Parametric regions and point curves. Amounts are −100–100; curve points are 0–1 on both axes.
struct CameraRawCurveSettings {
    double shadows = 0, darks = 0, lights = 0, highlights = 0;
    // Dividers, 0–100, kept in order: where each parametric slider hands off to the next.
    double shadowSplit = 25, darkSplit = 50, lightSplit = 75;
    std::vector<QPointF> rgb = linear(), red = linear(), green = linear(), blue = linear();
    // How much the composite curve also changes saturation; 0 keeps it to brightness.
    double refineSaturation = 0;

    static std::vector<QPointF> linear() { return {{0, 0}, {1, 1}}; }
    static std::vector<QPointF> mediumContrast() { return {{0, 0}, {0.25, 0.18}, {0.75, 0.82}, {1, 1}}; }
    static std::vector<QPointF> strongContrast() { return {{0, 0}, {0.25, 0.10}, {0.75, 0.90}, {1, 1}}; }
    static bool isLinear(const std::vector<QPointF>& points);
    bool adjusts() const;
    // Camera Raw's parametric curve, matched to Photoshop's.
    double parametric(double tone) const;
    // Whether Photoshop's measured tables draw the parametric curve: dividers where measured, no Refine Saturation.
    bool hasMeasuredDividers() const { return shadowSplit == 25 && darkSplit == 50 && lightSplit == 75 && refineSaturation == 0; }
    std::vector<float> toneTable() const;
    std::vector<float> channelTable(const std::vector<QPointF>& points) const;
    std::vector<QPointF>& points(CameraRawPointChannel channel);
    const std::vector<QPointF>& points(CameraRawPointChannel channel) const;
    // The point nearest `tone` on `channel` raised by `delta` (the targeted adjustment tool).
    CameraRawCurveSettings nudged(CameraRawPointChannel channel, double tone, double delta) const;
    // The parametric slider a tone belongs to: 0 Shadows, 1 Darks, 2 Lights, 3 Highlights.
    int region(double tone) const;
    double& regionValue(int region);
    // Each curve's value at `x` (0–1), through the same smooth curve as Image › Curves.
    static double evaluate(const std::vector<QPointF>& points, double x);
    CameraRawCurveSettings normalized() const;
    friend bool operator==(const CameraRawCurveSettings&, const CameraRawCurveSettings&) = default;
};

// One picked color and how far its adjustment reaches.
struct CameraRawPointColor {
    double hue = 0, saturation = 0, luminance = 0;
    double hueShift = 0, saturationShift = 0, luminanceShift = 0;
    double hueRange = 30, saturationRange = 0.4, luminanceRange = 0.4;
    bool visualize = false;
    CameraRawPointColor normalized() const;
    friend bool operator==(const CameraRawPointColor&, const CameraRawPointColor&) = default;
};

// Eight color families (reds, oranges, yellows, greens, aquas, blues, purples, magentas), each with hue, saturation and
// luminance shifts of −100–100, and up to eight picked point colors.
struct CameraRawMixerSettings {
    static constexpr int familyCount = 8;
    static constexpr int maximumPoints = 8;
    static const std::array<const char*, 8> names;
    static const std::array<double, 8> centers;
    std::array<double, 8> hue{}, saturation{}, luminance{};
    std::vector<CameraRawPointColor> points;
    bool adjusts() const;
    // How much each family shares a hue (degrees); neighbors overlap.
    static std::array<double, 8> weights(double degrees);
    std::vector<float> pointFloats() const;
    CameraRawMixerSettings normalized() const;
    friend bool operator==(const CameraRawMixerSettings&, const CameraRawMixerSettings&) = default;
};

struct CameraRawGradeWheel {
    double hue = 0;        // 0–360
    double saturation = 0; // 0–100
    double luminance = 0;  // −100–100
    CameraRawGradeWheel normalized() const;
    friend bool operator==(const CameraRawGradeWheel&, const CameraRawGradeWheel&) = default;
};

// Four color wheels, how the three tonal ones overlap (Blending, 0–100) and which end they favor (Balance, −100–100).
struct CameraRawGradingSettings {
    CameraRawGradeWheel shadows, midtones, highlights, global;
    double blending = 50;
    double balance = 0;
    bool adjusts() const;
    CameraRawGradeWheel& wheel(int index); // 0 shadows, 1 midtones, 2 highlights, 3 global.
    const CameraRawGradeWheel& wheel(int index) const;
    CameraRawGradingSettings normalized() const;
    friend bool operator==(const CameraRawGradingSettings&, const CameraRawGradingSettings&) = default;
};

// Sharpening and manual noise reduction. Amount is 0–150; the rest 0–100.
struct CameraRawDetailSettings {
    double sharpenAmount = 0, sharpenRadius = 10, sharpenDetail = 25, sharpenMasking = 0;
    double noiseLuminance = 0, noiseLuminanceDetail = 50, noiseLuminanceContrast = 0;
    double noiseColor = 0, noiseColorDetail = 50, noiseColorSmoothness = 50;
    bool adjusts() const { return sharpenAmount != 0 || noiseLuminance != 0 || noiseColor != 0; }
    CameraRawDetailSettings normalized() const;
    friend bool operator==(const CameraRawDetailSettings&, const CameraRawDetailSettings&) = default;
};

// Lens profile toggles, manual distortion, defringe and lens-vignetting correction. A rendered layer has no profile
// metadata, so the profile sliders scale a generic correction.
struct CameraRawOpticsSettings {
    bool removeChromaticAberration = false;
    bool enableLensProfile = false;
    double profileDistortion = 100, profileVignetting = 100;
    double distortion = 0; // −100–100, as Lens Correction.
    double purpleAmount = 0, purpleHueLow = 270, purpleHueHigh = 310;
    double greenAmount = 0, greenHueLow = 60, greenHueHigh = 120;
    double vignetteAmount = 0, vignetteMidpoint = 50;
    bool adjusts() const;
    double distortionK(double profileStrength) const;
    CameraRawOpticsSettings normalized() const;
    friend bool operator==(const CameraRawOpticsSettings&, const CameraRawOpticsSettings&) = default;
};

// A guide line in 0–1 image coordinates, from the lower left of the pixel grid.
struct CameraRawGeometryGuide {
    double startX = 0, startY = 0, endX = 0, endY = 0;
    friend bool operator==(const CameraRawGeometryGuide&, const CameraRawGeometryGuide&) = default;
};

struct CameraRawGeometrySettings {
    CameraRawUpright upright = CameraRawUpright::Off;
    CameraRawProjection projection = CameraRawProjection::Perspective;
    double vertical = 0, horizontal = 0, rotate = 0, aspect = 0, scale = 0, offsetX = 0, offsetY = 0;
    bool constrainCrop = false;
    std::vector<CameraRawGeometryGuide> guides;
    bool adjusts() const;
    CameraRawGeometrySettings normalized() const;
    // Perspective and affine geometry on the pixel grid, the image's size kept.
    QImage apply(const QImage& image) const;
    friend bool operator==(const CameraRawGeometrySettings&, const CameraRawGeometrySettings&) = default;
};

struct CameraRawCalibrationSettings {
    int process = 6; // Process version 1–6.
    double shadowTint = 0, redHue = 0, redSaturation = 0, greenHue = 0, greenSaturation = 0, blueHue = 0, blueSaturation = 0;
    bool adjusts() const;
    CameraRawCalibrationSettings normalized() const;
    friend bool operator==(const CameraRawCalibrationSettings&, const CameraRawCalibrationSettings&) = default;
};

// The panel's sections, each of which can be hidden in the preview or put back to its defaults on its own.
enum class CameraRawGroup { Light, Color, Effects, Curve, Mixer, Grading, Detail, Optics, Geometry, Calibration };
constexpr int cameraRawGroupCount = 10;
QString cameraRawGroupName(CameraRawGroup group);

// What the adaptive sliders read from the picture (sRGB levels, 0–255).
struct CameraRawBrightness {
    double brightest = 128, luminance = 128, logBrightest = 128;
};

struct CameraRawSettings {
    static constexpr double exposureMin = -5, exposureMax = 5;
    CameraRawWhiteBalance whiteBalance = CameraRawWhiteBalance::Custom;
    double temperature = 0, tint = 0;   // Relative, −100–100: warmer, more magenta.
    double exposure = 0;                // Stops, −5–5.
    double contrast = 0, highlights = 0, shadows = 0, whites = 0, blacks = 0;
    double vibrance = 0, saturation = 0;
    double texture = 0, clarity = 0, dehaze = 0;
    double glow = 0; // 0–100; Range, Spread and Warmth are idle at zero.
    CameraRawGlowStyle glowStyle = CameraRawGlowStyle::Diffusion;
    double glowRange = 0, glowSpread = 0, glowWarmth = 0;
    double vignetteAmount = 0;
    CameraRawVignetteStyle vignetteStyle = CameraRawVignetteStyle::HighlightPriority;
    double vignetteMidpoint = 50, vignetteRoundness = 0, vignetteFeather = 50, vignetteHighlights = 0;
    double grainAmount = 0, grainSize = 25, grainRoughness = 50;
    CameraRawCurveSettings curve;
    CameraRawMixerSettings mixer;
    CameraRawGradingSettings grading;
    CameraRawDetailSettings detail;
    CameraRawOpticsSettings optics;
    CameraRawGeometrySettings geometry;
    CameraRawCalibrationSettings calibration;

    bool adjustsLight() const { return exposure != 0 || contrast != 0 || highlights != 0 || shadows != 0 || whites != 0 || blacks != 0; }
    bool adjustsColor() const { return temperature != 0 || tint != 0 || vibrance != 0 || saturation != 0; }
    bool adjustsEffects() const {
        return texture != 0 || clarity != 0 || dehaze != 0 || glow != 0 || vignetteAmount != 0 || grainAmount != 0;
    }
    bool adjusts(CameraRawGroup group) const;
    bool isIdentity() const;
    CameraRawSettings normalized() const;
    // These settings with `group` back to its defaults; the other sections unchanged.
    CameraRawSettings resetting(CameraRawGroup group) const;
    // The grade with the hidden groups' amounts at zero (`shown` by CameraRawGroup).
    CameraRawSettings showing(const std::array<bool, cameraRawGroupCount>& shown) const;
    double grainKernelSize() const { return 0.5 + grainSize / 100 * 19.5; }
    friend bool operator==(const CameraRawSettings&, const CameraRawSettings&) = default;
};

// Everything the preview asks of a run beyond the settings.
struct CameraRawRun {
    std::optional<CameraRawClipping> clipping; // The Alt-drag view instead of the grade.
    double scale = 1;                          // Pixels here per layer pixel.
    uint32_t seed = 0;                         // Grain's pattern.
    int visualizePointColor = -1;              // Dims pixels outside that point color.
    bool sharpenMask = false;                  // Alt on the Detail sliders: where sharpening lands.
    std::optional<CameraRawBrightness> brightness; // Measured once for the preview; none measures it here.
};

// One RGB histogram (256 bins each) and a hue/saturation vectorscope of the same graded pixels.
struct CameraRawScope {
    static constexpr int binCount = 256;
    static constexpr int scopeSide = 64;
    std::vector<double> red, green, blue, vectorscope;
    double peak() const; // A shared scale, so the three ribbons stay comparable.
    static CameraRawScope make(const QImage& image);
};

// What the open panel shows and which canvas tool it has armed (FilterEdit's cameraRaw state), none of it written into
// the layer.
struct CameraRawView {
    std::array<bool, cameraRawGroupCount> shown{true, true, true, true, true, true, true, true, true, true}; // Each section's eye.
    std::optional<CameraRawClipping> clipping; // Alt held on a Light slider.
    bool sharpenMask = false;                  // Alt held on a Detail slider.
    bool showsShadowClipping = false, showsHighlightClipping = false; // The histogram's triangles.
    bool vectorscope = false;
    CameraRawScope scope;
    std::optional<CameraRawBrightness> brightness;
    std::optional<std::array<int, 3>> readout; // The previewed RGB under the pointer.
    // Canvas tools: the white balance and defringe eyedroppers, picking a point color, the targeted adjustment tool on
    // the curve or the mixer, and drawing an Upright guide.
    bool samplesWhiteBalance = false, samplesDefringe = false, samplesPointColor = false;
    bool targetsCurve = false, targetsMixer = false;
    bool drawingGuide = false;
    std::optional<std::pair<QPointF, QPointF>> guideDraft; // In 0–1 image coordinates, y up.
    // The sections' own pages: the curve's (parametric or point) and its channel, the mixer's page and tab, the point
    // color being edited, Color Grading's page.
    bool pointCurve = false;
    CameraRawPointChannel pointChannel = CameraRawPointChannel::RGB;
    int mixerPage = 0; // 0 HSL, 1 Color, 2 Point Color.
    int mixerTab = 0;  // 0 Hue, 1 Saturation, 2 Luminance.
    int mixerSwatch = 0;
    int pointIndex = 0;
    int gradePage = 0; // 0 Three-Way, then Shadows, Midtones, Highlights, Global.
    // The targeted drag in progress: where it started and the settings then, and the tone and hue under it.
    struct Drag {
        double startY = 0;
        CameraRawSettings settings;
        double tone = 0, hue = 0;
    };
    std::optional<Drag> drag;
    int visualizedPoint(const CameraRawSettings& settings) const {
        return pointIndex >= 0 && pointIndex < int(settings.mixer.points.size()) && settings.mixer.points[size_t(pointIndex)].visualize ? pointIndex : -1;
    }
    bool hasOverlay(const CameraRawSettings& settings) const {
        return clipping || sharpenMask || showsShadowClipping || showsHighlightClipping || visualizedPoint(settings) >= 0;
    }
};

namespace CameraRaw {
// Whether the measured tables loaded (they live in the app's resources).
bool hasTables();
// The settings on `image` (premultiplied; its format kept, a null image for invalid settings).
QImage apply(const QImage& image, const CameraRawSettings& settings, const CameraRawRun& run = {});
CameraRawBrightness brightness(const QImage& image);
// Clipped shadows painted blue and clipped highlights red, over a graded image.
QImage clippingOverlay(const QImage& image, bool shadows, bool highlights);
// Temperature and Tint that turn one straight sRGB color (0–1) as nearly gray as Camera Raw's white balance can.
std::optional<std::pair<double, double>> neutralize(double red, double green, double blue);
// Gray-world balance of the opaque pixels.
std::optional<std::pair<double, double>> autoBalance(const QImage& image);
// The hue in degrees (0–360) of a straight sRGB color.
double hueDegrees(double red, double green, double blue);
} // namespace CameraRaw

} // namespace pe
