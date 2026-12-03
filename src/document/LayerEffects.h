#pragma once

#include "document/Document.h"

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <optional>

namespace pe {

// A layer's effects (LayerEffects.swift, from Compositor, MIT): kept with the layer, so they follow every edit and can
// be changed or removed at any time; the pixels themselves are never touched. Colors are 0–1 sRGB, opacities 0–1,
// sizes, distances and blurs in the layer's pixels.

// A line drawn around what the layer shows, outside its edge or inside it.
struct StrokeEffect {
    static constexpr double maxSize = 500;
    bool enabled = true;
    double size = 4;
    double red = 0, green = 0, blue = 0;
    double opacity = 1;
    bool inside = false;
    friend bool operator==(const StrokeEffect&, const StrokeEffect&) = default;
};

// The layer's shape repeated behind it (Drop Shadow) or cut into it (Inner Shadow), offset and softened. The angle is
// where the light comes from, in degrees counterclockwise from the right, as Photoshop's dial is: 90 drops the shadow
// straight down.
struct ShadowEffect {
    bool enabled = true;
    double angle = 90, distance = 20, blur = 20;
    double red = 0, green = 0, blue = 0;
    double opacity = 0.5;
    // Where the shadow sits, in layer pixels (y grows downward).
    QPointF offset() const;
    friend bool operator==(const ShadowEffect&, const ShadowEffect&) = default;
};

// A flat color over everything the layer shows.
struct ColorOverlayEffect {
    bool enabled = true;
    double red = 0, green = 0, blue = 0;
    double opacity = 1;
    friend bool operator==(const ColorOverlayEffect&, const ColorOverlayEffect&) = default;
};

// A soft glow around the outside of what the layer shows, or inward from its edge.
struct GlowEffect {
    bool enabled = true;
    double size = 20;
    double red = 1, green = 1, blue = 1;
    double opacity = 0.75;
    friend bool operator==(const GlowEffect&, const GlowEffect&) = default;
};

enum class LayerEffectKind { Stroke, Shadow, ColorOverlay, InnerShadow, OuterGlow, InnerGlow };
constexpr int layerEffectKindCount = 6;
QString layerEffectName(LayerEffectKind kind); // "Stroke", "Drop Shadow", ...

struct LayerEffects {
    std::optional<StrokeEffect> stroke;
    std::optional<ShadowEffect> shadow;
    std::optional<ColorOverlayEffect> colorOverlay;
    std::optional<ShadowEffect> innerShadow; // Defaults: distance 10, blur 10.
    std::optional<GlowEffect> outerGlow;
    std::optional<GlowEffect> innerGlow;     // Default size 10.

    bool isEmpty() const;
    bool isValid() const;
    bool contains(LayerEffectKind kind) const;
    bool isEnabled(LayerEffectKind kind) const;
    void setEnabled(LayerEffectKind kind, bool enabled);
    void remove(LayerEffectKind kind);
    // A new effect of that kind with its defaults (a stroke or overlay in `color`), unless there is one.
    void add(LayerEffectKind kind, const QColor& color);
    // The kind's effect from `other`, or none.
    void take(LayerEffectKind kind, const LayerEffects& other);
    std::optional<QColor> color(LayerEffectKind kind) const;
    void setColor(LayerEffectKind kind, const QColor& color);
    QList<LayerEffectKind> kinds() const; // In the panel's order.
    LayerEffects visible() const;          // Only the enabled ones.
    // Every size, distance and blur scaled with an image resampled by `factor`, held to the valid ranges.
    LayerEffects scaled(double factor) const;
    friend bool operator==(const LayerEffects&, const LayerEffects&) = default;

    // The manifest's "effects" object, as the original writes it; none when it isn't valid.
    static std::optional<LayerEffects> fromJson(const QJsonObject& json);
    QJsonObject toJson() const;
};

// The effects a layer keeps in its manifest fields; empty when it has none.
LayerEffects layerEffects(const Layer& layer);
void setLayerEffects(Layer& layer, const LayerEffects& effects);

namespace LayerEffectsRenderer {
// How far past the layer's pixels its effects reach, in its pixels.
double margin(const LayerEffects& effects);
struct Rendered {
    QImage image;      // Premultiplied ARGB32: the layer as it should appear, effects around and over it.
    int inset = 0;     // The pixels sit this far in from every side.
};
// `image` (premultiplied) with `effects` around it, shown through `mask` (Grayscale8 over the image's pixels, a 1×1
// mask stretched over them; may be null) first so they follow the shape that is actually shown, as in Photoshop.
// Null when there is nothing to draw or it can't be made.
Rendered render(const QImage& image, const QImage& mask, const LayerEffects& effects);
// The same, reusing the last few results for the same pixels, mask and effects.
Rendered cached(const QImage& image, const QImage& mask, const LayerEffects& effects);
// The layer's transform grown by `inset` on every side of its `pixels`, so the bigger image lands in the same place.
LayerTransform placed(const LayerTransform& transform, QSize pixels, int inset);
} // namespace LayerEffectsRenderer

} // namespace pe
