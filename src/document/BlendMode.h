#pragma once

#include <QList>
#include <QString>
#include <optional>

namespace pe {

// Photoshop's blend modes in Photoshop's order (LayerAppearance.swift, LayerBlendMode). The names are the ones
// written to project files and must not change.
enum class BlendMode {
    Normal,
    Darken, Multiply, ColorBurn, LinearBurn,
    Lighten, Screen, ColorDodge, LinearDodge,
    Overlay, SoftLight, HardLight, VividLight, LinearLight, PinLight, HardMix,
    Difference, Exclusion, Subtract, Divide,
    Hue, Saturation, Color, Luminosity,
};

QString blendModeName(BlendMode mode);
std::optional<BlendMode> blendModeFromName(const QString& name);
// The menu's groups; a separator goes between each.
const QList<QList<BlendMode>>& blendModeGroups();

} // namespace pe
