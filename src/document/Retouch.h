#pragma once

#include "document/BrushStroke.h"
#include "document/Flatten.h"

#include <QImage>
#include <QList>
#include <QPointF>
#include <QString>
#include <QUuid>
#include <cmath>
#include <optional>
#include <vector>

namespace pe {

// The retouching tools' settings (BrushStroke.swift, CloneStamp.swift, SmudgeLiquify.swift, from Compositor, MIT).
enum class SpotHealingMode { ContentAware, CreateTexture, ProximityMatch };
QString spotHealingModeName(SpotHealingMode mode);

// Which brush tool a stroke is (EditorSession.swift, Tool.isBrushTool).
enum class PaintTool { Brush, SpotHealing, CloneStamp, Blur };

// The Blur tool ("Smear"): Liquify pushes pixels along, Blur softens them, Smudge drags color.
enum class BlurToolMode { Liquify, Blur, Smudge };
QString blurToolModeName(BlurToolMode mode);

struct CloneSettings {
    // The source moves with the brush and keeps its offset between strokes; off, every stroke starts again at the
    // source point.
    bool aligned = true;
    // Copy from the active layer alone, it and the layers below, or every visible layer as shown.
    SampleLayers sample = SampleLayers::Current;
    friend bool operator==(const CloneSettings&, const CloneSettings&) = default;
};

// A Smudge or Liquify stroke in progress (WarpStroke). It works on the layer as the canvas shows it, at document size,
// dab by dab; the canvas shows that working copy in place of the layer. When it ends the result is painted into the
// layer's own pixels along the stroke's path.
class WarpStroke {
public:
    WarpStroke(const Layer& layer, QSize canvas, BlurToolMode mode, const BrushSettings& settings);
    bool isValid() const { return !image_.isNull(); }
    // Smudge from other pixels than the layer's own: an image of the canvas (document size), set before the first
    // append. The finished stroke lays what it moved of them into the layer.
    void setSource(const QImage& canvasImage);
    QUuid layerID() const { return layerID_; }
    BlurToolMode mode() const { return mode_; }
    double diameter() const { return diameter_; }
    // The working copy: canvas-sized, premultiplied; and the layer's mask placed the same way, if it has one.
    const QImage& image() const { return image_; }
    const QImage& maskImage() const { return mask_; }
    // Every dab's center.
    const QList<QPointF>& points() const { return points_; }
    // Continues to `point`; returns where the canvas changed, in document pixels.
    QRectF append(QPointF point);

private:
    int radius() const { return int(std::ceil(diameter_ / 2)); }
    float weight(float u) const;
    void pickUp(QPointF center);
    QRect smudge(QPointF center);
    QRect push(QPointF from, QPointF to);

    QUuid layerID_;
    BlurToolMode mode_;
    double diameter_, hardness_, strength_;
    QImage image_, mask_;
    QList<QPointF> points_;
    std::optional<QPointF> last_;
    std::vector<float> carried_, scratch_;
};

} // namespace pe
