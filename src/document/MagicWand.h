#pragma once

#include "document/Flatten.h"

#include <QImage>
#include <QPainterPath>
#include <QString>
#include <optional>

namespace pe {

// The Magic tool's two modes; Tab switches between them (Selection.swift, WandMode).
enum class WandMode { Wand, Object };
QString wandModeName(WandMode mode);

enum class WandSampleSize { Point, ThreeByThree, FiveByFive };
QString wandSampleSizeName(WandSampleSize size);

// The Magic Wand's options-bar settings (MagicWand.swift, WandSettings).
struct WandSettings {
    int tolerance = 32;                         // How far (0–255) each channel may differ from the sampled color.
    WandSampleSize sampleSize = WandSampleSize::Point;
    bool contiguous = true;                     // Only similar pixels connected to the clicked one.
    SampleLayers sample = SampleLayers::Current; // Which layers' pixels are matched.
    friend bool operator==(const WandSettings&, const WandSettings&) = default;
};

// Object mode's settings (ObjectSelection.swift, ObjectSelectionSettings).
struct ObjectSelectionSettings {
    SampleLayers sample = SampleLayers::All;
    int edgeOffset = 0; // −10–10: positive erodes the found mask inward, negative grows it outward.
    friend bool operator==(const ObjectSelectionSettings&, const ObjectSelectionSettings&) = default;
};

// A traced outline, or why there is none.
struct TracedOutline {
    QPainterPath path;     // Empty when nothing matched.
    QString error;         // Set when the outline couldn't be made.
};

namespace MagicWand {
// Which pixels of `image` (any format; matched as premultiplied RGBA, as the original reads them) match the one at
// `seed`: Grayscale8, 255 where selected (WandPixels.c wand_mask). Null when the seed is outside the image.
QImage mask(const QImage& image, QPoint seed, const WandSettings& settings);
// The outline of a Grayscale8 mask's nonzero pixels along exact pixel edges (WandPixels.c wand_trace): outer loops
// clockwise on screen and holes the other way, filled with the winding rule.
TracedOutline outline(const QImage& mask);
// mask() then outline().
TracedOutline select(const QImage& image, QPoint seed, const WandSettings& settings);
QString tooDetailedMessage();
} // namespace MagicWand

namespace ObjectSelection {
// The object under `seed`: the part of `subject` (the subject finder's Grayscale8 mask, any size) connected to the
// clicked pixel, its edge refined against `image`, grown or shrunk by `edgeOffset`, and traced; the outline smoothed
// when `smoothEdges`. Empty when the click is on background (ObjectSelection.swift select).
TracedOutline select(const QImage& image, const QImage& subject, QPoint seed, int edgeOffset, bool smoothEdges);
// Rounds off the stair steps of a traced outline, keeping each loop's direction so holes stay holes.
QPainterPath smoothed(const QPainterPath& path);
} // namespace ObjectSelection

} // namespace pe
