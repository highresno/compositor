#pragma once

#include <QColor>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUuid>
#include <Qt>
#include <optional>

namespace pe {

// Non-printing layout grid: a major line every `spacing` px, split into `subdivisions` (64 px and eight, every 8 px,
// until changed in View › Grid Settings…). Guides.swift: LayoutGrid.
struct LayoutGrid {
    static constexpr int minSpacing = 2, maxSpacing = 4096;
    static constexpr int minSubdivisions = 1, maxSubdivisions = 64;

    LayoutGrid(int spacing = 64, int subdivisions = 8);
    int spacing() const { return spacing_; }
    int subdivisions() const { return subdivisions_; }
    double step() const { return double(spacing_) / subdivisions_; }
    // Every line along a document edge, subdivisions included, in whole pixels; counted from the origin rather than
    // added up, so an uneven step doesn't drift off the majors.
    QList<double> lines(double length) const;
    bool isMajor(double value) const;
    friend bool operator==(const LayoutGrid&, const LayoutGrid&) = default;

private:
    int spacing_;
    int subdivisions_;
};

// How the grid is drawn (Grid Settings…, after Photoshop's): majors at the chosen opacity in the chosen pattern,
// subdivisions dotted and fainter. Guides.swift: GridAppearance.
struct GridAppearance {
    enum class Preset { LightGray, LightBlue, LightRed, Green, MediumBlue, Yellow, Magenta, Cyan, Black, Custom };
    enum class Style { Lines, DashedLines, Dots };
    static constexpr int minOpacity = 1, maxOpacity = 100;

    Preset preset = Preset::LightGray;
    QColor customColor = QColor::fromRgbF(0.7f, 0.7f, 0.7f); // Kept while another preset is chosen.
    Style style = Style::Lines;
    int opacity = 45; // The majors', in percent.

    static QStringList presetNames();
    static QStringList styleNames();
    static std::optional<QColor> presetColor(Preset preset); // Nothing for Custom.
    QColor color() const;
    double majorAlpha() const;
    double subdivisionAlpha() const { return majorAlpha() * 28 / 45; } // 28% beside the default 45%.
    // On and off lengths in screen points; empty for a solid line.
    QList<double> dashes() const;
    friend bool operator==(const GridAppearance&, const GridAppearance&) = default;
};

// A guide being made or moved; the document changes only when the drag finishes.
struct GuideDrag {
    QUuid id;
    Qt::Orientation axis = Qt::Horizontal; // Horizontal guides sit at a y, vertical ones at an x.
    double position = 0;
    bool isNew = false;
    std::optional<double> original;
};

} // namespace pe
