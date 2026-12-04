#pragma once

#include "document/Document.h"

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QSizeF>
#include <QTransform>

#include <optional>

class QPainter;

namespace pe {


// Vector objects (docs/vector-plan in the project's plan): Bézier paths with fills and strokes that stay editable and
// are drawn again at whatever size they are shown or exported. A vector layer keeps its object in the manifest
// ("vector") beside the pixels it was last drawn as, so older copies of the app, and the Mac original, open it as
// those pixels.

// One anchor of a path: where it is and its two handles (equal to the anchor when it has none).
enum class NodeKind { Sharp, Smooth, Symmetric };
struct VectorNode {
    QPointF point, in, out;
    NodeKind kind = NodeKind::Sharp;
    bool hasIn() const { return in != point; }
    bool hasOut() const { return out != point; }
    friend bool operator==(const VectorNode&, const VectorNode&) = default;
};

struct VectorContour {
    QList<VectorNode> nodes;
    bool closed = false;
    friend bool operator==(const VectorContour&, const VectorContour&) = default;
};

struct VectorPath {
    QList<VectorContour> contours;
    Qt::FillRule fillRule = Qt::WindingFill;

    bool isEmpty() const;
    int nodeCount() const;
    QPainterPath painterPath() const;
    // The anchors and handles' box, and the box of the curve itself (tighter).
    QRectF controlBounds() const;
    QRectF bounds() const { return painterPath().boundingRect(); }
    VectorPath mapped(const QTransform& map) const;
    // A Qt path's curves as nodes (lines and cubics; quadratics raised to cubics).
    static VectorPath fromPainterPath(const QPainterPath& path);

    QJsonObject toJson() const;
    static std::optional<VectorPath> fromJson(const QJsonObject& json);
    friend bool operator==(const VectorPath&, const VectorPath&) = default;
};

// A fill or a stroke's paint. Gradient ends are fractions of the object's box, so they scale with it.
enum class PaintKind { None, Solid, Linear, Radial };
struct VectorPaint {
    PaintKind kind = PaintKind::Solid;
    QColor color = Qt::black;
    QList<std::pair<double, QColor>> stops; // Gradients: position 0–1 and color.
    QPointF from{0, 0.5}, to{1, 0.5};       // Linear: start and end; radial: center and a point on the rim.
    double opacity = 1;
    QString swatch; // A solid color tied to the document's global swatch with this id (Swatches.h); empty for none.
    bool isVisible() const { return kind != PaintKind::None && opacity > 0; }
    QBrush brush(const QRectF& box) const;
    static VectorPaint solid(const QColor& color);
    static VectorPaint none();
    QJsonObject toJson() const;
    static VectorPaint fromJson(const QJsonObject& json);
    friend bool operator==(const VectorPaint&, const VectorPaint&) = default;
};

enum class StrokeAlign { Center, Inside, Outside };
struct VectorStroke {
    VectorPaint paint;
    double width = 2;
    Qt::PenCapStyle cap = Qt::FlatCap;
    Qt::PenJoinStyle join = Qt::MiterJoin;
    double miterLimit = 4;
    QList<double> dashes; // In multiples of the width; empty for solid.
    StrokeAlign align = StrokeAlign::Center;
    // A variable width (Illustrator's width profile): positions along each line from 0 to 1 with the width's multiplier
    // there, sorted; empty for the same width all along. A varying stroke is centered and solid.
    QList<QPointF> profile;
    double widthAt(double position) const;
    QJsonObject toJson() const;
    static VectorStroke fromJson(const QJsonObject& json);
    friend bool operator==(const VectorStroke&, const VectorStroke&) = default;
};

// Fills under strokes, each list bottom to top (an appearance stack).
struct VectorStyle {
    QList<VectorPaint> fills;
    QList<VectorStroke> strokes;
    // How far past the path its strokes reach at most.
    double reach() const;
    static VectorStyle filled(const QColor& color);
    QJsonObject toJson() const;
    static VectorStyle fromJson(const QJsonObject& json);
    friend bool operator==(const VectorStyle&, const VectorStyle&) = default;
};

// What a vector layer is: its path in the units of `frame`, the box it was drawn into; drawn into another size the
// path is scaled to fit, so scaling the layer redraws it sharp.
struct VectorObject {
    VectorPath path;
    VectorStyle style;
    QSizeF frame;
    QJsonObject toJson() const;
    static std::optional<VectorObject> fromJson(const QJsonObject& json);
    friend bool operator==(const VectorObject&, const VectorObject&) = default;
};

// A varying stroke's shape as a filled outline, `scale` multiplying its width.
QPainterPath variableStrokeOutline(const QPainterPath& path, const VectorStroke& stroke, double scale = 1);
// The width profiles the Appearance panel offers, by name ("Uniform", "Taper Both", ...), in order.
QList<std::pair<QString, QList<QPointF>>> widthProfiles();

// Draws the path with its style; `scale` multiplies stroke widths (view pixels per document pixel).
void paintVector(QPainter& painter, const VectorPath& path, const VectorStyle& style, double scale = 1);
// The object drawn into an image of `size`, premultiplied RGBA.
QImage vectorImage(const VectorObject& object, QSize size);

// The vector object a layer still is: none once its pixels were changed some other way.
std::optional<VectorObject> liveVector(const Layer& layer);
// Makes the layer the object drawn as its current image; none makes it plain pixels.
void setLayerVector(Layer& layer, const std::optional<VectorObject>& object);
// The layer's path where it sits on the document.
VectorPath documentPath(const Layer& layer);
// A frame unit of the layer's object to the document.
QTransform frameToDocument(const VectorObject& object, const LayerTransform& transform);
// Makes `layer` the object `path` (document coordinates) with `style`: its box fitted around the path and strokes,
// keeping the rotation and flips of `like` (a new layer: upright), and drawn. False when the path is empty.
bool placeVector(Layer& layer, const VectorPath& path, const VectorStyle& style, const std::optional<LayerTransform>& like = std::nullopt);
// Draws the layer's object again at its current size (after scaling).
void redrawVector(Layer& layer);

// A vector mask: a path that clips its layer, sharp at any size and editable with the Node tool. Kept in the layer's
// unit square ("vectorMask" in the manifest), so it moves, scales and turns with the layer.
std::optional<VectorPath> vectorMask(const Layer& layer); // Document pixels; none when the layer has none.
bool vectorMaskEnabled(const Layer& layer);
// Sets the mask from a path in document pixels; none removes it.
void setVectorMask(Layer& layer, const std::optional<VectorPath>& path, bool enabled = true);
// The mask as 8-bit coverage over the layer's own pixel grid (white shows), for turning it into a pixel mask.
QImage vectorMaskPixels(const Layer& layer);
// The path the Node tool edits on a layer: a vector layer's own, else its vector mask's.
VectorPath editablePath(const Layer& layer);

} // namespace pe
