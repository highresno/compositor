#pragma once

#include <QColor>
#include <QString>
#include <optional>

namespace pe {

// Colors as the palette keeps them: sRGB, 8 bits a channel (ColorPalette.swift, PaletteColor).
QString colorHex(const QColor& color); // "RRGGBB"
// "RRGGBB" or shorthand "RGB", with or without "#".
std::optional<QColor> colorFromHex(const QString& text);
// A hex value part-way through being typed, the missing digits read as zeros: "F" is F00000, "FF8" FF8000.
std::optional<QColor> colorFromTypedHex(const QString& text);

// Hue in degrees, saturation and brightness 0–1: the picker's source of truth, so the hue survives dragging through
// grays and black (PickerHSB).
struct PickerHSB {
    double hue = 0, saturation = 0, brightness = 0;
    QColor rgb() const;
    // From RGB, keeping the previous hue for grays and the previous saturation for black, as Photoshop's field does.
    void setRGB(const QColor& color);
    static PickerHSB of(const QColor& color);
    friend bool operator==(const PickerHSB&, const PickerHSB&) = default;
};

// The Color Picker's working state (ColorPickerState): the color being chosen, the one it opened with, and the
// drafts of its fields, which follow every change except the field being typed in.
class ColorPickerState {
public:
    enum class Channel { Red, Green, Blue };

    ColorPickerState(bool background, const QColor& original);
    bool background() const { return background_; }
    QColor original() const { return original_; }
    QColor color() const; // Rounded to 8 bits.
    const PickerHSB& hsb() const { return hsb_; }
    void setHSB(const PickerHSB& hsb);
    void pick(const QColor& color); // A sample, or the original clicked: every field follows.

    const QString& hexDraft() const { return hexDraft_; }
    void editHex(const QString& draft);
    void finishEditingHex();
    int channelValue(Channel channel) const;
    QString channelDraft(Channel channel) const { return channelDrafts_[int(channel)]; }
    void setChannel(Channel channel, int value);
    void editChannel(Channel channel, const QString& draft);
    void finishEditingChannel(Channel channel);

private:
    enum class Field { None, Hex, Red, Green, Blue };
    QColor replacing(Channel channel, int value) const;
    void update(const QColor& rgb, Field keeping);
    void update(const PickerHSB& hsb, Field keeping);

    bool background_;
    QColor original_;
    PickerHSB hsb_;
    QString hexDraft_;
    QString channelDrafts_[3];
};

} // namespace pe
