#pragma once

#include "document/Document.h"

#include <QImage>
#include <QPointF>
#include <array>
#include <functional>
#include <optional>

namespace pe {

// Free distortion (Ctrl-drag a transform handle): the layer's four corners move on their own (Distort.swift). Layer
// transforms are affine, so a distortion is previewed live and, on Apply, the pixels and mask are resampled into the
// new shape, leaving an ordinary upright layer over the shape's bounds.
namespace DistortWarp {

using Corners = std::array<QPointF, 4>; // Top-left, top-right, bottom-right, bottom-left.

Corners corners(const LayerTransform& transform);
// Four finite corners with some area to both halves. A convex shape is warped in perspective; a folded one (a corner
// pulled past its neighbours) as two triangles.
bool isUsable(const Corners& corners);
bool isConvex(const Corners& corners);
// The perspective mapping of the unit square onto `corners`.
std::function<QPointF(QPointF)> homography(const Corners& corners);
// Where `placement`'s corners land when the perspective taking `transform`'s corners to `corners` is applied around it
// too: how each layer of a group follows the box.
Corners carried(const LayerTransform& placement, const LayerTransform& transform, const Corners& corners);

struct Warped {
    QImage image;
    LayerTransform transform; // Upright, over the shape's whole-pixel bounds (or the trimmed part).
};
// `image` shown through `transform`, resampled so its corners land on `corners`. `limit` caps the longer side for
// previews. A mask (Grayscale8) is black outside the shape; a 1 × 1 mask passes through, since it covers any shape.
std::optional<Warped> warp(const QImage& image, const LayerTransform& transform, const Corners& corners, bool isMask,
                           std::optional<double> limit = std::nullopt);

} // namespace DistortWarp

} // namespace pe
