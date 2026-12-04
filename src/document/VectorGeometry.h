#pragma once

#include "document/Vector.h"

#include <QList>
#include <QPointF>

namespace pe {

// Geometry on vector paths: smooth curves fitted through points (the Pencil, and the results of path operations,
// which Qt computes as polygons), the boolean operations on paths, and a stroke turned into a filled outline.

// Bézier curves through `points` that stay within `tolerance` pixels of them (Schneider's method); sharp turns of
// more than `cornerAngle` degrees stay corners. Closed: the last point joins the first.
VectorContour fitCurve(const QList<QPointF>& points, double tolerance, bool closed, double cornerAngle = 65);
// Each contour of a polygon path (lines only) as fitted curves.
VectorPath fitPolygons(const QPainterPath& polygons, double tolerance);

enum class PathOperation { Unite, Subtract, Intersect, Exclude };
// `a` combined with `b`, as fitted curves; empty when nothing is left.
VectorPath combinePaths(const VectorPath& a, const VectorPath& b, PathOperation operation);
// A stroke's outline as a filled path (Layer › Expand Stroke).
VectorPath expandStroke(const VectorPath& path, const VectorStroke& stroke);
// The two sides of a straight cut from `from` to `to` through a path (the Knife): the parts left and right of it.
// None when the line doesn't cross the path.
std::optional<std::pair<VectorPath, VectorPath>> cutPath(const VectorPath& path, QPointF from, QPointF to);

} // namespace pe
