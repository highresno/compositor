#pragma once

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <optional>
#include <vector>

// The Filter menu's filters, ported from Compositor's Filters.swift with NoisePixels.c and AdjustPixels.c (MIT, Robbie
// Tilton). The original runs most of them in Core Image; these are their CPU equivalents on premultiplied pixels, 8- or
// 16-bit, the layer's own format kept.
namespace pe {

// Every filter's settings; each filter reads only its own (FilterSettings in Filters.swift, same defaults and ranges).
struct FilterSettings {
    // Gaussian Blur: the blur's standard deviation in layer pixels, 0.1–250. Preserve Transparency blurs only the
    // colors, from the layer's own pixels, and keeps every pixel's alpha.
    double radius = 5;
    bool preserveTransparency = false;
    // Motion Blur: direction in degrees counterclockwise from horizontal (−90–90) and streak length (1–2000 px).
    double angle = 0;
    double distance = 10;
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
};

namespace Filters {

enum class Kind { GaussianBlur, MotionBlur, Sharpen, AddNoise, Vignette, BloomGlow, TonalContrast };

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
