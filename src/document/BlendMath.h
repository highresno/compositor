#pragma once

#include "document/BlendMode.h"

namespace pe {

// A color with straight (not premultiplied) channels in 0–1, sRGB-encoded: blending happens in the same gamma
// the canvas is in, as the original does (SeparableBlend.swift).
struct Rgb {
    float r, g, b;
};

// B(backdrop, source) for one blend mode, before transparency is taken into account (W3C Compositing and
// Blending for the modes Core Graphics draws, Core Image's definitions for the rest).
Rgb blendColors(BlendMode mode, Rgb backdrop, Rgb source);

// One pixel, premultiplied RGBA in 0–1: `source` (with its alpha already including opacity and masks) blended
// over `backdrop` in `mode`, then composited source-over. Returns the new backdrop.
void blendPixel(BlendMode mode, const float source[4], float backdrop[4]);

} // namespace pe
