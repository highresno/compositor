#include "document/BlendMode.h"

#include <array>

namespace pe {

namespace {
constexpr std::array<const char*, 24> kNames = {
    "Normal",
    "Darken", "Multiply", "Color Burn", "Linear Burn",
    "Lighten", "Screen", "Color Dodge", "Linear Dodge (Add)",
    "Overlay", "Soft Light", "Hard Light", "Vivid Light", "Linear Light", "Pin Light", "Hard Mix",
    "Difference", "Exclusion", "Subtract", "Divide",
    "Hue", "Saturation", "Color", "Luminosity",
};
} // namespace

QString blendModeName(BlendMode mode) {
    return QString::fromLatin1(kNames[size_t(mode)]);
}

std::optional<BlendMode> blendModeFromName(const QString& name) {
    for (size_t i = 0; i < kNames.size(); ++i)
        if (name == QLatin1String(kNames[i])) return BlendMode(i);
    return std::nullopt;
}

const QList<QList<BlendMode>>& blendModeGroups() {
    using B = BlendMode;
    static const QList<QList<BlendMode>> groups = {
        {B::Normal},
        {B::Darken, B::Multiply, B::ColorBurn, B::LinearBurn},
        {B::Lighten, B::Screen, B::ColorDodge, B::LinearDodge},
        {B::Overlay, B::SoftLight, B::HardLight, B::VividLight, B::LinearLight, B::PinLight, B::HardMix},
        {B::Difference, B::Exclusion, B::Subtract, B::Divide},
        {B::Hue, B::Saturation, B::Color, B::Luminosity},
    };
    return groups;
}

} // namespace pe
