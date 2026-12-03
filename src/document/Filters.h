#pragma once

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QTransform>
#include "document/LensEffects.h"
#include "document/LightEffects.h"
#include "document/SubjectRemoval.h"
#include "document/CameraRaw.h"
#include <optional>
#include <vector>

// The Filter menu's filters, ported from Compositor's Filters.swift with NoisePixels.c and AdjustPixels.c (MIT, Robbie
// Tilton). The original runs most of them in Core Image; these are their CPU equivalents on premultiplied pixels, 8- or
// 16-bit, the layer's own format kept.
namespace pe {

struct SelectionClip;

// Filter › Dither's looks, as the panel's menu groups them (Dither.swift DitherStyle; DitherPixels.h's order).
enum class DitherStyle { Atkinson, FloydSteinberg, Bayer2, Bayer4, Bayer8, Dots, Lines, Diamonds, Patterns, Ascii };
QString ditherStyleName(DitherStyle style);
// Error diffusion, ordered, halftone, then patterns and characters.
int ditherStyleGroup(DitherStyle style);
enum class DitherPixelShape { Square, Dot };
// The result in black and white, in two chosen colors, or in the picture's own.
enum class DitherColors { BlackWhite, TwoColors, Original };
QString ditherColorsName(DitherColors colors);

struct DitherSettings {
    static constexpr double pixelSizeMin = 1, pixelSizeMax = 32, cellSizeMin = 4, cellSizeMax = 64;
    static constexpr double textSizeMin = 6, textSizeMax = 64, levelsMin = 2, levelsMax = 8;
    static QString defaultCharacters() { return QStringLiteral(" .:-=+*#%@"); }
    DitherStyle style = DitherStyle::Atkinson;
    double pixelSize = 2;  // Each dithered pixel covers this many layer pixels on a side.
    DitherPixelShape pixelShape = DitherPixelShape::Square;
    double cellSize = 8;   // Halftone screen and character cells, in dithered pixels.
    double textSize = 14;  // ASCII's line height in layer pixels.
    double angle = 45;     // Halftone screen angle in degrees.
    double levels = 2;     // Tones per channel for diffusion and ordered styles; 2 is 1-bit.
    double diffusion = 100;
    double density = 0;
    double contrast = 0;
    DitherColors colors = DitherColors::BlackWhite;
    QColor dark = QColor(0, 0, 0);
    QColor light = QColor(255, 255, 255);
    bool lightOnDark = true;
    QString characters = defaultCharacters();

    bool diffuses() const { return ditherStyleGroup(style) == 0; }
    bool hasTones() const { return ditherStyleGroup(style) <= 1; }
    bool isHalftone() const { return ditherStyleGroup(style) == 2; }
    bool drawsMarks() const { return !hasTones(); }
    bool usesPixelSize() const { return style != DitherStyle::Ascii; }
    DitherSettings normalized() const;
    friend bool operator==(const DitherSettings&, const DitherSettings&) = default;
};

// Filter › Scanlines: the picture as a CRT draws it, in lines of light on a dark screen (Scanlines.swift).
struct ScanlinesSettings {
    double lineSpacing = 4; // 2–32 layer pixels.
    double thickness = 70;  // 5–100 %.
    double glow = 0;
    double dots = 0;
    double wobble = 0;      // 0–64 px.
    double displace = 0;    // −100–100 px.
    double smoothness = 50;
    double threshold = 0;
    double split = 0;       // 0–16 px.
    double density = 0;
    double contrast = 0;
    double blackLevel = 0;
    DitherColors colors = DitherColors::BlackWhite;
    QColor dark = QColor(0, 0, 0);
    QColor light = QColor(255, 255, 255);
    ScanlinesSettings normalized() const;
    friend bool operator==(const ScanlinesSettings&, const ScanlinesSettings&) = default;
};

// Every filter's settings; each filter reads only its own (FilterSettings in Filters.swift, same defaults and ranges).
struct FilterSettings {
    // Gaussian Blur: the blur's standard deviation in layer pixels, 0.1–250. Preserve Transparency blurs only the
    // colors, from the layer's own pixels, and keeps every pixel's alpha.
    double radius = 5;
    bool preserveTransparency = false;
    // Motion Blur: direction in degrees counterclockwise from horizontal (−90–90) and streak length (1–2000 px).
    double angle = 0;
    double distance = 10;
    // Progressive Blur: the blur at the start of its line and at its end (0–250 px), changing evenly between them,
    // where the line runs in the document (dragged on the canvas; none until the filter places it). Radial runs from
    // the start out to the circle through the end; Inverted swaps From and To.
    double progressiveFrom = 0;
    double progressiveTo = 20;
    std::optional<QPointF> progressiveStart;
    std::optional<QPointF> progressiveEnd;
    bool progressiveRadial = false;
    bool progressiveInverted = false;
    // RGB Split: how far the spectrum spreads (0–200 px; red one way, blue the other) and smears into streaks
    // (0–400 px), along `rgbSplitAngle`, or for Radial outwards from `rgbSplitCenter` (document), the full distance at
    // `rgbSplitReach` from it.
    double rgbSplitDistance = 10;
    double rgbSplitBlur = 0;
    double rgbSplitAngle = 0;
    bool rgbSplitRadial = false;
    std::optional<QPointF> rgbSplitCenter;
    double rgbSplitReach = 1000;
    // Add Noise: Photoshop's percentage (0.1–400), Gaussian rather than Uniform, brightness only. The seed picks the
    // pattern: each application its own.
    double amount = 10;
    bool gaussian = false;
    bool monochromatic = false;
    quint32 noiseSeed = 0;
    // Vignette: edge color, strength, where its falloff starts, its shape and softness, and how much it spares
    // bright areas.
    double vignetteAmount = 35;
    QColor vignetteColor = QColor(0, 0, 0);
    double vignetteMidpoint = 50;
    double vignetteRoundness = 100;
    double vignetteFeather = 60;
    double vignetteHighlights = 25;
    // Bloom / Glow: strength and blur radius in layer pixels.
    double bloomAmount = 40;
    double bloomRadius = 24;
    // Sharpen: an unsharp mask, how much of the detail to add back (0–300 %) and how fine (0.1–20 px).
    double sharpenAmount = 100;
    double sharpenRadius = 1;
    // Tonal Contrast: one local-detail radius and separate strengths for shadows, midtones and highlights.
    double tonalAmount = 50;
    double tonalRadius = 16;
    double tonalShadows = 40;
    double tonalMidtones = 60;
    double tonalHighlights = 30;
    // Reduce Noise, as Camera Raw's noise reduction: grain smoothed from the brightness, texture kept, colored
    // speckle smoothed, each 0–100.
    double reduceNoiseLuminance = 50;
    double reduceNoiseDetail = 50;
    double reduceNoiseColor = 50;
    // Lens Correction's Remove Distortion, −100–100: positive straightens barrel distortion, negative pincushion.
    double distortion = 0;
    DitherSettings dither;
    ScanlinesSettings scanlines;
    LensEffectSettings lens;
    RimLightSettings rimLight;
    VolumetricLightSettings volumetric;
    BackgroundSettings background; // Remove Background.
    CameraRawSettings cameraRaw;

    // Every value within its range; non-finite ones back at their defaults.
    FilterSettings normalized() const;
    friend bool operator==(const FilterSettings&, const FilterSettings&) = default;
};

// Where and how a filter runs on an image.
struct FilterJob {
    enum Side { Left = 1, Right = 2, Top = 4, Bottom = 8, AllSides = 15 };
    // Image pixels per layer pixel, so a smaller copy blurs proportionally less.
    double scale = 1;
    // The image's sides at the canvas's edge, which the blurs and Sharpen carry on past rather than fading into clear.
    int canvasSides = 0;
    // Add Noise's pattern origin in the image's pixels, so pieces of one canvas share one pattern.
    QPointF noiseOrigin;
    // Vignette's frame in the image's pixels (the whole image when absent); with `fillsClear` it paints the clear
    // pixels too, framing and filling the canvas.
    std::optional<QRectF> frame;
    bool fillsClear = false;
    // From the document into the image's pixels, for the positions the filters keep in the document.
    QTransform toPixels;
    // Content-Aware Fill's hole: the selection, in the document.
    const SelectionClip* hole = nullptr;
    uint32_t seed = 0;
    // Lens Effects' sizes are proportions of this many of the image's pixels: the whole picture's longer side (0, the
    // image's own).
    double side = 0;
    // Rim Light's, Volumetric Light's and Remove Background's subject (white over it) and Volumetric Light's depth (white near), Grayscale8,
    // enlarged or shrunk to the image as needed; null when there's none.
    QImage subject;
    QImage depth;
    // Camera Raw's preview views (clipping, the sharpen mask, a point color), its grain seed and measured brightness.
    CameraRawRun cameraRaw;
};

namespace Filters {

enum class Kind { GaussianBlur, MotionBlur, ProgressiveBlur, Sharpen, ReduceNoise, RGBSplit, LensEffects, AddNoise, Vignette, BloomGlow, TonalContrast, Dither, Scanlines,
                  VolumetricLight, RimLight, LensCorrection, CameraRaw, RemoveBackground, ContentAwareFill };

// Slow enough at full size that its preview runs on a smaller copy.
inline bool isSlow(Kind kind) { return kind == Kind::LensEffects || kind == Kind::RimLight || kind == Kind::VolumetricLight; }
// Why the filter made nothing (its `run` is null): Content-Aware Fill had nothing to draw from, Rim Light no subject.
QString failureMessage(Kind kind);
// The image through the filter, in its own format.
QImage run(Kind kind, const QImage& image, const FilterSettings& settings, const FilterJob& job = {});
// How far the filter reaches past a pixel, in layer pixels: the room a layer needs around it for a blur to spread.
double margin(Kind kind, const FilterSettings& settings);
// Nothing would change.
bool isIdentity(Kind kind, const FilterSettings& settings);

// The building blocks, on premultiplied RGBA floats (0–1), `width` × `height`, rows top-down.
struct Buffer {
    int width = 0, height = 0;
    std::vector<float> pixels; // 4 per pixel.
    float* at(int x, int y) { return pixels.data() + (qsizetype(y) * width + x) * 4; }
    const float* at(int x, int y) const { return pixels.data() + (qsizetype(y) * width + x) * 4; }
};
Buffer toBuffer(const QImage& image);
QImage fromBuffer(const Buffer& buffer, QImage::Format format);
// A Gaussian blur of standard deviation `sigma` pixels: exact for small ones, three box blurs for the rest. Past the
// sides in `clampedSides` the edge pixels carry on; past the others, clear.
Buffer gaussianBlur(const Buffer& source, double sigma, int clampedSides);

} // namespace Filters

} // namespace pe
