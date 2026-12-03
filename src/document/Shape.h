#pragma once

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <optional>

class QPainter;

namespace pe {

struct Layer;

// The Shape tool's shapes (ShapeTool.swift, from Compositor, MIT). Names are the manifest's.
enum class ShapeKind { Rectangle, Ellipse, Line };
enum class ShapeLineStyle { Solid, Dotted, Dashed, LongDash };
enum class ShapeLineCap { Square, Round };

QString shapeKindName(ShapeKind kind);
QString shapeLineStyleName(ShapeLineStyle style);
QString shapeLineCapName(ShapeLineCap cap);

// The shape filling `rect`. A rectangle's corners round by `cornerRadius`, at most half its shorter side; `smoothing`
// uses Figma's 60% squircle corners. Ellipses ignore both; a line has no fill path.
QPainterPath shapePath(ShapeKind kind, const QRectF& rect, double cornerRadius = 0, bool smoothing = false);

// A line's dashes, in multiples of its width, as they look with their caps on. Empty for solid.
QList<double> lineStylePattern(ShapeLineStyle style);
// How far past its two points a line reaches along each axis (whole pixels for a square cap at an angle).
double lineCapReach(ShapeLineCap cap, QPointF start, QPointF end, double width);
// Half a pixel for an odd width, so a 1-pixel line fills one row rather than two at half strength.
double lineGridShift(double width);

// Strokes a Line shape from `start` to `end` in `color`, with its dashes laid out by hand so 1-pixel dots stay solid.
void strokeShapeLine(QPainter& painter, QPointF start, QPointF end, double width, ShapeLineStyle style, ShapeLineCap cap,
                     const QColor& color);
// Fills `path`, with an inside stroke `strokeWidth` wide when there is one: the whole shape in the stroke color, then
// what lies inside the stroke in the fill color, so the anti-aliased rim is the stroke alone.
void fillShape(QPainter& painter, const QPainterPath& path, const QColor& fill, const std::optional<QColor>& stroke, double strokeWidth);

// What a shape layer draws, kept so it can be drawn again at a new size (LayerShapeStyle).
struct ShapeStyle {
    ShapeKind kind = ShapeKind::Rectangle;
    QColor color = Qt::black;
    double cornerRadius = 0; // Document pixels, whatever size the shape is scaled to.
    bool smoothing = false;
    // A line's thickness, and its two ends as fractions of the layer's box.
    std::optional<double> lineWidth;
    std::optional<QPointF> start, end;
    ShapeLineStyle lineStyle = ShapeLineStyle::Solid;
    ShapeLineCap lineCap = ShapeLineCap::Round; // A line saved without a cap is round, as every line once was.
    // A rectangle's or ellipse's stroke, inside its box. 0 is none.
    double strokeWidth = 0;
    QColor strokeColor = Qt::black;

    // Sets the stroke, or clears it for a width of 0. Lines have none.
    void setStroke(double width, const QColor& color);
    std::optional<QColor> stroke() const { return strokeWidth > 0 ? std::optional(strokeColor) : std::nullopt; }

    QJsonObject toJson() const;
    static std::optional<ShapeStyle> fromJson(const QJsonObject& json);
    friend bool operator==(const ShapeStyle&, const ShapeStyle&) = default;
};

// The shape drawn into a box of `size`, premultiplied RGBA.
QImage shapeImage(const ShapeStyle& style, QSize size);
// Draws the style into `rect` with `painter`, at `scale` (view pixels per document pixel) for the radius and widths.
void paintShape(QPainter& painter, const ShapeStyle& style, const QRectF& rect, double scale = 1);

// The shape a layer still is: none once its pixels were changed some other way.
std::optional<ShapeStyle> liveShape(const Layer& layer);
// Makes the layer the shape `style` drawn as `image` (its pixels from now on); a null style makes it plain pixels.
void setLayerShape(Layer& layer, const std::optional<ShapeStyle>& style);

} // namespace pe
