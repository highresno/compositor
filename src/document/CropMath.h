#pragma once

#include "document/TransformMath.h"

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <optional>

namespace pe {

// The Crop tool's frame math (Crop.swift: CropGeometry, CropDrag, CropSnap).
namespace CropMath {

// "4:5" (or "2,39:1") as width over height; nothing for text that isn't a positive ratio within the size limits.
std::optional<double> ratio(const QString& text);
// Whole pixels, at least one each way.
QRectF snapped(const QRectF& rect);
bool valid(const QRectF& rect);
// A frame dragged from `start` to `end`, or with `symmetric` (Alt) grown out from `start` as its center.
QRectF create(QPointF start, QPointF end, std::optional<double> ratio, bool symmetric = false);

struct Drag {
    enum class Mode { Create, Move, Resize };
    QPointF start;
    QRectF original;
    Mode mode = Mode::Create;
    int handle = 0; // For Resize: TransformMath::handles() order.
    // `symmetric` (Alt) keeps the frame's center fixed: opposite edges move with the dragged ones.
    QRectF updated(QPointF point, std::optional<double> ratio, bool symmetric = false) const;
};

// Crop edges snap to nearby layer and canvas edges while dragging.
struct Snap {
    QList<double> xs, ys;
    double tolerance = 0; // Document pixels.
    // Moving snaps the closest edges and keeps the size; creating or resizing snaps only the dragged edges, mirrored
    // about the center when `symmetric`. With a fixed ratio only moves snap, so the ratio stays exact.
    QRectF apply(const QRectF& rect, const Drag& drag, QPointF point, std::optional<double> ratio, bool symmetric = false) const;
};

} // namespace CropMath

} // namespace pe
