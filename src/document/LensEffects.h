#pragma once

#include <QImage>
#include <QString>
#include <array>

// Filter › Lens Effects (LensEffects.swift, from Compositor, MIT): what light does inside a camera's lens and the
// filters in front of it. Each effect is made from the picture's own light, in linear light as optics work, so only
// real light sources flare and nothing is pasted on. The original builds them in Core Image; this is the same light
// arithmetic on the CPU.
namespace pe {

enum class LensEffect { AnamorphicFlare, Starburst, Mist, Prism, Bokeh };
QString lensEffectName(LensEffect effect); // "Anamorphic Flare" … as the original saves them.

// The shape a lens draws its out-of-focus lights in: wide open, stopped down to a hexagon of blades, an anamorphic
// lens's tall ovals, or clipped into a lemon shape toward the frame's edges.
enum class BokehShape { Round, Hexagon, Oval, CatsEye };
QString bokehShapeName(BokehShape shape);

struct LensEffectSettings {
    static constexpr std::array<int, 5> starPointChoices{4, 6, 8, 12, 14};
    static constexpr double bokehSizeMin = 0.5, bokehSizeMax = 6;

    LensEffect effect = LensEffect::AnamorphicFlare;
    // Anamorphic Flare and Starburst: how bright a light has to be to flare, 50–100%; past 95, how big and solid too.
    double threshold = 90;
    // Anamorphic Flare: strength 0–100, the streak's reach as a percentage of the longer side, and how much the
    // coatings turn it blue along its length.
    double flareAmount = 50;
    double flareLength = 60;
    double flareBlue = 80;
    // Starburst: strength, the spikes' reach (percent of the longer side), how many, and their angle in degrees.
    double starAmount = 50;
    double starLength = 12;
    int starPoints = 6;
    double starAngle = 15;
    // Mist: how much light scatters, and how far, 0–100.
    double mistStrength = 50;
    double mistSize = 30;
    // Prism: the ghosted copies' strength, count, spacing (percent of the longer side), direction (degrees
    // counterclockwise from right), softening and color fringe; both ways or one.
    double prismAmount = 80;
    double prismCopies = 5;
    double prismOffset = 6;
    double prismAngle = 180;
    bool prismBothWays = false;
    double prismBlur = 0;
    double prismFringe = 30;
    // Bokeh, always a full lens blur: disc size (percent of the longer side), how brightly lights open into them, how
    // much of a disc's light gathers at its rim, and the aperture's shape.
    double bokehRadius = 2;
    double bokehBrightness = 50;
    double bokehRing = 100;
    BokehShape bokehShape = BokehShape::Round;

    bool isIdentity() const;
    LensEffectSettings normalized() const;
    friend bool operator==(const LensEffectSettings&, const LensEffectSettings&) = default;
};

namespace LensEffects {
// The effect on `image` (premultiplied, 8- or 16-bit, its format kept), its sizes proportions of `side` pixels: the
// longer side of the whole picture, which an adjustment layer drawn a part at a time is only a piece of. 0 means the
// image's own longer side.
QImage apply(const QImage& image, const LensEffectSettings& settings, double side = 0);
} // namespace LensEffects

} // namespace pe
