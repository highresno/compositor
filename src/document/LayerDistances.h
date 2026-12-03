#pragma once

#include <QList>
#include <QRectF>
#include <QSizeF>

namespace pe {

// A gap shown on the canvas: along x (`horizontal`) or y from `from` to `to`, at `across` on the other axis, in
// document pixels (LayerDistances.swift).
struct DistanceLine {
    bool horizontal = true;
    double from = 0, to = 0, across = 0;
    double length() const { return to - from; }
    friend bool operator==(const DistanceLine&, const DistanceLine&) = default;
};

// The pixel gaps the Move tool shows with View › Show › Distances: while a layer is dragged, and with Ctrl held over
// another layer.
namespace LayerDistances {
// While `box` moves: from each of its sides to the nearest edge facing it, of a layer level with it or the canvas.
QList<DistanceLine> moving(const QRectF& box, const QList<QRectF>& others, QSizeF canvas);
// Between `box` and `other`: the gap across each axis they're apart on; where they overlap, from each side of one to
// the same side of the other.
QList<DistanceLine> between(const QRectF& box, const QRectF& other);
} // namespace LayerDistances

} // namespace pe
