#pragma once

#include "document/Document.h"

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QTransform>
#include <array>
#include <optional>

namespace pe {

// Layer placement math for the Move tool (LayerTransform.swift: LayerTransform, TransformDrag, TransformSnap).
namespace TransformMath {

// The eight handles in unit coordinates, clockwise from the top-left corner: corners at even indexes.
const std::array<QPointF, 8>& handles();

double radians(const LayerTransform& transform);
// A point of the unit square (0…1, y down) where the transform puts it on the document.
QPointF point(const LayerTransform& transform, QPointF unit);
bool contains(const LayerTransform& transform, QPointF point);
std::array<QPointF, 4> corners(const LayerTransform& transform);
QRectF bounds(const LayerTransform& transform); // Upright box around the corners.
// Whole pixels and whole degrees: what dragging, scaling and rotating leave behind.
LayerTransform rounded(const LayerTransform& transform);
// The unit square mapped where the transform places a layer.
QTransform unitToDocument(const LayerTransform& transform);
// A transform placing the unit square as `map` does (a rotated, maybe flipped rectangle; shear is dropped),
// keeping `like`'s sampling, horizontal flip and nearest rotation.
LayerTransform placing(const QTransform& map, const LayerTransform& like);
// `transform` carried along as the box around it goes from `from` to `to`.
LayerTransform following(const LayerTransform& transform, const LayerTransform& from, const LayerTransform& to);

// One drag with the Move tool.
struct Drag {
    enum class Mode { Move, Resize, Rotate };
    LayerTransform original;
    QPointF start; // Document pixels.
    Mode mode = Mode::Move;
    int handle = 0; // For Resize.

    // `lockRatio`: proportional unless Shift says otherwise; `shift` also keeps a move on one axis and turns in
    // 15° steps; `fromCenter` (Alt) resizes about the middle.
    LayerTransform updated(QPointF point, bool lockRatio, bool shift, bool fromCenter = false) const;
};

// Snapping: how far a box has to move so one of its left, center or right lands on an `xs` target (and the
// same vertically), each axis on its own and only within `tolerance` document pixels.
struct Snap {
    QPointF offset;
    std::optional<double> x;
    std::optional<double> y;
};
Snap snapOffset(const QRectF& box, const QList<double>& xs, const QList<double>& ys, double tolerance);

// The canvas edges and center, and the bounds and centers of the visible pixel layers other than `moving`; without
// `includeCenters` (crop edges) just the edges.
void snapTargets(const Document& document, const QSet<QUuid>& moving, QList<double>& xs, QList<double>& ys,
                 bool includeCenters = true);

} // namespace TransformMath

} // namespace pe
