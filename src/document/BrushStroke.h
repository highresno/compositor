#pragma once

#include "document/Document.h"

#include <QColor>
#include <QImage>
#include <QList>
#include <QRect>
#include <QTransform>
#include <optional>
#include <vector>

namespace pe {

// The Brush's settings (BrushStroke.swift, BrushSettings).
struct BrushSettings {
    double diameter = 40;
    double hardness = 1;
    double opacity = 1;   // Caps the whole stroke: overlapping dabs never exceed it.
    double smoothing = 0; // 0–100: the brush trails the pointer on a string this long, in screen points.
    QColor color = Qt::black;
    bool erasing = false;
    bool pressureSize = false;
    bool pressureOpacity = false;
    bool antialiased = true; // Off: a pencil, each pixel painted fully or not at all.
    bool airbrushFalloff = false;
    double blurRadius = 5; // The Blur tool's softening, in document pixels (0.5–50).

    double feather() const;
    // The tip reaches a little past the diameter when soft, so a softer stroke keeps its visible width.
    double tipDiameter() const;
    double dabSpacing() const;
    // What a press of `pressure` (0–1) does to the tip: its size as a share of the full diameter, and its strength.
    std::pair<double, double> dynamics(double pressure) const;

    static constexpr double maxDiameter = 2100;
};

// The pixel grid a layer is painted on: its image's, or one pixel per document pixel for a blank layer or folder.
QSize layerPixelGrid(const Layer& layer);
// The layer's mask as 8-bit gray on its own grid; a uniform 1×1 mask is first given the layer's pixel grid.
QImage expandedMaskPixels(const Layer& layer);

// Soft-brush falloff between the hardness radius (u = 0) and the rim (u = 1): a Gaussian that reaches zero at the rim.
double brushFalloff(double u);

// One stroke of the Brush or Eraser on a layer (BrushStroke.swift). Dabs follow a smooth curve through the pointer's
// samples and build up a coverage map for the stroke; the layer shows its original pixels plus the color through that
// coverage (or, erasing, minus it), capped at the stroke's opacity. Paint can go past the layer's edges anywhere on the
// canvas, and the layer grows to hold it.
class BrushStroke {
public:
    BrushStroke(const Layer& layer, QSize canvas, const BrushSettings& settings);
    // Painting the layer's mask: gray on the mask's own grid (a uniform 1×1 mask is first given the layer's pixel
    // grid). It never grows past the layer.
    static BrushStroke onMask(const Layer& layer, QSize canvas, const BrushSettings& settings);
    bool isValid() const { return valid_; }
    bool isMask() const { return mask_; }
    const BrushSettings& settings() const { return settings_; }
    QUuid layerID() const { return layerID_; }

    // Limits the stroke to the document selection's coverage.
    void setSelectionClip(SelectionClip clip) { selection_ = std::move(clip); }

    // Covers the whole canvas (within the selection, when there is one) at once: Fill and Clear.
    void fillCanvas();
    // Lays a gradient over the layer's own pixels across the canvas (within the selection), from `from` at `start` to
    // `to` at `end`, colors mixed unpremultiplied as Core Graphics does; radial spreads out from `start` with `end` on
    // its rim. Each call starts again from the layer's pixels, so the line can be dragged.
    void fillGradient(bool radial, QPointF start, QPointF end, const QColor& from, const QColor& to, double opacity);

    // Clone Stamp and Blur: paint `sample` (on the stroke's grid, the size and format of image()) through the coverage
    // instead of a color. Over the pixels it lays down as paint does; `replaces` puts it in their place instead, as a
    // finished Smudge or Liquify does. Set before the first append.
    void setSample(QImage sample, bool replaces = false);
    // Samples for setSample: the stroke's own pixels as they show `documentOffset` away; an image of the canvas
    // (document pixels) the same way; the stroke's own pixels softened by `radius` document pixels, or, given
    // `canvasImage`, that image of the canvas softened in their place.
    QImage shiftedSample(QPointF documentOffset) const;
    QImage canvasSample(const QImage& canvasImage, QPointF documentOffset) const;
    QImage blurredSample(double radius, const QImage& canvasImage = {}) const;
    // Spot Healing: while painting the area shows as a dark wash; heal() then rebuilds it from what's around it
    // (HealPixels.h; mode 0 Content-Aware, 1 Create Texture, 2 Proximity Match). Not on a mask. With `source` (on the
    // stroke's grid, as canvasSample makes it) the spot is rebuilt from those pixels, and what healing changed
    // there is laid into the layer: on a blank layer, just the repair.
    void setHealing(int mode, QImage source = {});
    bool isHealing() const { return healMode_ >= 0; }
    void heal(quint32 seed = 0);

    void append(QPointF documentPoint, double pressure = 1);
    // Replaces the provisional straight end with the stroke's final curve piece.
    void flush();

    // The painted pixels so far, on the stroke's own grid, placed by transform().
    const QImage& image() const { return image_; }
    const LayerTransform& transform() const { return paintTransform_; }
    // Where the canvas changed since the last call, in document pixels.
    QRectF takeDirtyDocumentRect();

    // The layer's new pixels cut to what they cover, and where they go. A stroke that erased everything leaves a null
    // image. `grownMask` is the layer's mask extended over the new bounds, when it had one and the bounds changed.
    struct Result {
        QImage image;
        LayerTransform transform;
        std::optional<QImage> grownMask;
    };
    Result result(const std::optional<LayerMask>& mask) const;

private:
    void walk(QPointF point, double pressure);
    void curve(QPointF start, QPointF end, QPointF before, QPointF after, double pressureA, double pressureB);
    void dab(QPointF point, double pressure);
    void drawTail(QPointF from, QPointF to, double pressure);
    void removeTail();
    void publish();
    double selectionAt(int x, int y) const {
        return selection_ ? selection_->at(pixelToDocument_.map(QPointF(x + 0.5, y + 0.5))) : 1.0;
    }
    QRect gridRect(const QRectF& documentRect) const;
    QRectF documentRect(const QRect& gridRect) const;

    BrushStroke() = default;
    void setUp(const Layer& layer, QSize canvas, const BrushSettings& settings, const QImage* maskPixels);

    bool valid_ = false;
    bool mask_ = false;
    QUuid layerID_;
    BrushSettings settings_;
    QRectF canvas_;
    QSize gridSize_;
    QRect sourceRect_;           // The layer's original pixels within the grid.
    QSize originalSize_;
    LayerTransform baseTransform_;
    LayerTransform paintTransform_;
    QTransform pixelToDocument_;
    QTransform documentToPixel_;
    double scaleX_ = 1, scaleY_ = 1;
    QImage base_;  // The layer's pixels on the grid, transparent around them.
    QImage image_; // base_ with the stroke composed in.
    std::vector<quint16> coverage_;
    QRect dirtyGrid_;    // Not yet composed into image_.
    QRect dirtyCanvas_;  // Composed, not yet reported.

    // Dab walking.
    std::optional<QPointF> previous_;
    double previousPressure_ = 1;
    double distanceToNext_ = 0;
    QList<QPointF> samples_;
    QList<double> pressures_;
    // The provisional tail: coverage under it before it was drawn, and the walk's state then.
    struct Tail {
        QRect rect;
        std::vector<quint16> coverage;
        std::optional<QPointF> previous;
        double previousPressure;
        double distanceToNext;
    };
    std::optional<Tail> tail_;
    std::optional<SelectionClip> selection_;
    QImage sample_;
    bool replaces_ = false;
    int healMode_ = -1;
    QImage healSource_;
};

} // namespace pe
