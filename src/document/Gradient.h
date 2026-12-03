#pragma once

#include <QPointF>

namespace pe {

// The Gradient tool's settings (Gradient.swift, from Compositor, MIT). Linear runs from start to end; radial is
// centered on the start with the end on its rim.
enum class GradientShape { Linear, Radial };
enum class GradientStyle { ForegroundToBackground, ForegroundToTransparent };

struct GradientSettings {
    GradientShape shape = GradientShape::Linear;
    GradientStyle style = GradientStyle::ForegroundToTransparent;
    bool reversed = false;
    double opacity = 1; // 0.01–1
    friend bool operator==(const GradientSettings&, const GradientSettings&) = default;
};

// An uncommitted gradient's line, in document pixels.
struct GradientLine {
    QPointF start, end;
    bool hasLine() const;
};

} // namespace pe
