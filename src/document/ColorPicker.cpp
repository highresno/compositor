#include "document/ColorPicker.h"

#include <algorithm>
#include <cmath>

namespace pe {

QString colorHex(const QColor& color) {
    const QColor c = color.toRgb();
    return QStringLiteral("%1%2%3")
        .arg(c.red(), 2, 16, QLatin1Char('0'))
        .arg(c.green(), 2, 16, QLatin1Char('0'))
        .arg(c.blue(), 2, 16, QLatin1Char('0'))
        .toUpper();
}

std::optional<QColor> colorFromHex(const QString& hex) {
    QString text = hex.trimmed();
    if (text.startsWith(QLatin1Char('#'))) text.remove(0, 1);
    if (text.size() == 3) text = QString(text[0]) + text[0] + text[1] + text[1] + text[2] + text[2];
    if (text.size() != 6) return std::nullopt;
    bool ok = false;
    const uint value = text.toUInt(&ok, 16);
    if (!ok) return std::nullopt;
    return QColor(int((value >> 16) & 0xFF), int((value >> 8) & 0xFF), int(value & 0xFF));
}

std::optional<QColor> colorFromTypedHex(const QString& typed) {
    QString digits = typed.trimmed();
    if (digits.startsWith(QLatin1Char('#'))) digits.remove(0, 1);
    if (digits.isEmpty() || digits.size() > 6) return std::nullopt;
    for (const QChar c : digits)
        if (!c.isDigit() && !(c.toLower() >= QLatin1Char('a') && c.toLower() <= QLatin1Char('f'))) return std::nullopt;
    return colorFromHex(digits.leftJustified(6, QLatin1Char('0')));
}

QColor PickerHSB::rgb() const {
    const double h = std::fmod(std::fmod(hue, 360) + 360, 360) / 60;
    const double c = brightness * saturation;
    const double x = c * (1 - std::abs(std::fmod(h, 2) - 1));
    const double m = brightness - c;
    double r, g, b;
    switch (int(h)) {
    case 0: r = c, g = x, b = 0; break;
    case 1: r = x, g = c, b = 0; break;
    case 2: r = 0, g = c, b = x; break;
    case 3: r = 0, g = x, b = c; break;
    case 4: r = x, g = 0, b = c; break;
    default: r = c, g = 0, b = x; break;
    }
    return QColor::fromRgbF(float(std::clamp(r + m, 0.0, 1.0)), float(std::clamp(g + m, 0.0, 1.0)), float(std::clamp(b + m, 0.0, 1.0)));
}

void PickerHSB::setRGB(const QColor& color) {
    const QColor c = color.toRgb();
    const double r = c.redF(), g = c.greenF(), b = c.blueF();
    const double high = std::max({r, g, b}), low = std::min({r, g, b}), delta = high - low;
    brightness = high;
    if (high > 0) saturation = delta / high;
    if (delta <= 0) return;
    double h;
    if (high == r) h = (g - b) / delta;
    else if (high == g) h = (b - r) / delta + 2;
    else h = (r - g) / delta + 4;
    h *= 60;
    hue = h < 0 ? h + 360 : h;
}

PickerHSB PickerHSB::of(const QColor& color) {
    PickerHSB hsb;
    hsb.setRGB(color);
    return hsb;
}

ColorPickerState::ColorPickerState(bool background, const QColor& original)
    : background_(background), original_(original.toRgb()), hsb_(PickerHSB::of(original)), hexDraft_(colorHex(original)) {
    for (int i = 0; i < 3; ++i) channelDrafts_[i] = QString::number(channelValue(Channel(i)));
}

QColor ColorPickerState::color() const {
    const QColor c = hsb_.rgb();
    return QColor(c.red(), c.green(), c.blue()); // 8 bits, as the palette keeps colors.
}

void ColorPickerState::setHSB(const PickerHSB& hsb) { update(hsb, Field::None); }
void ColorPickerState::pick(const QColor& color) { update(color, Field::None); }

void ColorPickerState::editHex(const QString& draft) {
    hexDraft_ = draft;
    if (const auto rgb = colorFromTypedHex(draft); rgb && *rgb != color()) update(*rgb, Field::Hex);
}

void ColorPickerState::finishEditingHex() {
    if (const auto rgb = colorFromHex(hexDraft_)) pick(*rgb);
    else hexDraft_ = colorHex(color());
}

int ColorPickerState::channelValue(Channel channel) const {
    const QColor c = color();
    return channel == Channel::Red ? c.red() : channel == Channel::Green ? c.green() : c.blue();
}

void ColorPickerState::setChannel(Channel channel, int value) { pick(replacing(channel, value)); }

void ColorPickerState::editChannel(Channel channel, const QString& draft) {
    channelDrafts_[int(channel)] = draft;
    bool ok = false;
    const int value = draft.trimmed().toInt(&ok);
    if (ok) update(replacing(channel, value), Field(int(Field::Red) + int(channel)));
}

void ColorPickerState::finishEditingChannel(Channel channel) { channelDrafts_[int(channel)] = QString::number(channelValue(channel)); }

QColor ColorPickerState::replacing(Channel channel, int value) const {
    QColor c = color();
    value = std::clamp(value, 0, 255);
    if (channel == Channel::Red) c.setRed(value);
    else if (channel == Channel::Green) c.setGreen(value);
    else c.setBlue(value);
    return c;
}

void ColorPickerState::update(const QColor& rgb, Field keeping) {
    PickerHSB updated = hsb_;
    updated.setRGB(rgb);
    update(updated, keeping);
}

// Only the field that supplied the edit keeps its draft; a sample refreshes every field.
void ColorPickerState::update(const PickerHSB& hsb, Field keeping) {
    hsb_ = hsb;
    if (keeping != Field::Hex) hexDraft_ = colorHex(color());
    for (int i = 0; i < 3; ++i)
        if (keeping != Field(int(Field::Red) + i)) finishEditingChannel(Channel(i));
}

} // namespace pe
