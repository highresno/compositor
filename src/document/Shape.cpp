// Shapes drawn with the Shape tool (ShapeTool.swift, from Compositor, MIT).

#include "document/Shape.h"

#include "document/Document.h"

#include <QJsonArray>
#include <QPainter>
#include <QPainterPathStroker>
#include <QTransform>
#include <cmath>
#include <numbers>

namespace pe {

QString shapeKindName(ShapeKind kind) {
    switch (kind) {
    case ShapeKind::Rectangle: return QStringLiteral("Rectangle");
    case ShapeKind::Ellipse: return QStringLiteral("Ellipse");
    case ShapeKind::Line: return QStringLiteral("Line");
    }
    return {};
}

QString shapeLineStyleName(ShapeLineStyle style) {
    switch (style) {
    case ShapeLineStyle::Solid: return QStringLiteral("Solid");
    case ShapeLineStyle::Dotted: return QStringLiteral("Dotted");
    case ShapeLineStyle::Dashed: return QStringLiteral("Dashed");
    case ShapeLineStyle::LongDash: return QStringLiteral("Long Dash");
    }
    return {};
}

QString shapeLineCapName(ShapeLineCap cap) { return cap == ShapeLineCap::Round ? QStringLiteral("Round") : QStringLiteral("Square"); }

namespace {

// A cubic through the arc of `radius` around `center` from angle a0 to a1 (at most a quarter turn), mapped by `t`.
void addArc(QPainterPath& path, const QTransform& t, QPointF center, double radius, double a0, double a1) {
    const double k = 4.0 / 3.0 * std::tan((a1 - a0) / 4);
    const QPointF p0 = center + radius * QPointF(std::cos(a0), std::sin(a0));
    const QPointF p3 = center + radius * QPointF(std::cos(a1), std::sin(a1));
    const QPointF c1 = p0 + k * radius * QPointF(-std::sin(a0), std::cos(a0));
    const QPointF c2 = p3 - k * radius * QPointF(-std::sin(a1), std::cos(a1));
    path.cubicTo(t.map(c1), t.map(c2), t.map(p3));
}

// Figma's cubic–arc–cubic corners at 60% smoothing, backing off when the corners run out of room.
QPainterPath smoothedRectangle(const QRectF& rect, double radius) {
    const double smoothing = std::min(0.6, std::max(0.0, std::min(rect.width(), rect.height()) / (2 * radius) - 1));
    QPainterPath path;
    if (smoothing <= 0) {
        path.addRoundedRect(rect, radius, radius);
        return path;
    }
    const double reach = (1 + smoothing) * radius;
    const double angle = smoothing * std::numbers::pi / 4;
    const double tangent = radius * std::tan(angle / 2);
    const double c = tangent * std::cos(angle), d = tangent * std::sin(angle);
    const double arcLength = radius * std::sqrt(2.0) * std::sin((1 - smoothing) * std::numbers::pi / 4);
    const double b = (reach - arcLength - c - d) / 3, a = 2 * b;
    const QPointF corners[4] = {rect.topRight(), rect.bottomRight(), rect.bottomLeft(), rect.topLeft()};
    for (int index = 0; index < 4; ++index) {
        QTransform t;
        t.translate(corners[index].x(), corners[index].y());
        t.rotateRadians(index * std::numbers::pi / 2);
        const auto point = [&](double x, double y) { return t.map(QPointF(x, y)); };
        if (index == 0) path.moveTo(point(-reach, 0));
        else path.lineTo(point(-reach, 0));
        path.cubicTo(point(-reach + a, 0), point(-reach + a + b, 0), point(-reach + a + b + c, d));
        addArc(path, t, QPointF(-radius, radius), radius, -std::numbers::pi / 2 + angle, -angle);
        path.cubicTo(point(0, reach - a - b), point(0, reach - a), point(0, reach));
    }
    path.closeSubpath();
    return path;
}

QPointF pointFromJson(const QJsonValue& value, bool* ok) {
    const QJsonArray array = value.toArray();
    if (array.size() != 2 || !array[0].isDouble() || !array[1].isDouble()) {
        *ok = false;
        return {};
    }
    return QPointF(array[0].toDouble(), array[1].toDouble());
}

double channel(const QJsonObject& json, const char* key, bool* ok) {
    const QJsonValue value = json.value(QLatin1String(key));
    if (!value.isDouble() || !std::isfinite(value.toDouble())) *ok = false;
    return std::clamp(value.toDouble(), 0.0, 1.0);
}

} // namespace

QPainterPath shapePath(ShapeKind kind, const QRectF& rect, double cornerRadius, bool smoothing) {
    QPainterPath path;
    if (kind == ShapeKind::Line) return path;
    if (kind == ShapeKind::Ellipse) {
        path.addEllipse(rect);
        return path;
    }
    const double radius = std::min({std::max(0.0, cornerRadius), rect.width() / 2, rect.height() / 2});
    if (radius <= 0) {
        path.addRect(rect);
        return path;
    }
    if (smoothing) return smoothedRectangle(rect, radius);
    path.addRoundedRect(rect, radius, radius);
    return path;
}

QList<double> lineStylePattern(ShapeLineStyle style) {
    switch (style) {
    case ShapeLineStyle::Solid: return {};
    case ShapeLineStyle::Dashed: return {3, 2};
    case ShapeLineStyle::LongDash: return {7, 2};
    case ShapeLineStyle::Dotted: return {1, 1};
    }
    return {};
}

double lineCapReach(ShapeLineCap cap, QPointF start, QPointF end, double width) {
    const double length = std::hypot(end.x() - start.x(), end.y() - start.y());
    if (cap != ShapeLineCap::Square || length <= 0) return width / 2;
    const double corner = width / 2 * (std::abs(end.x() - start.x()) + std::abs(end.y() - start.y())) / length;
    return width / 2 + std::ceil(corner - width / 2 - 0.0001);
}

double lineGridShift(double width) {
    const double half = width / 2;
    return half - std::floor(half);
}

void strokeShapeLine(QPainter& painter, QPointF start, QPointF end, double width, ShapeLineStyle style, ShapeLineCap cap,
                     const QColor& color) {
    painter.save();
    const double length = std::hypot(end.x() - start.x(), end.y() - start.y());
    const QPointF direction = length > 0 ? (end - start) / length : QPointF(1, 0);
    // A point `distance` along the line, measured from where its first cap begins, half the width before `start`.
    const auto along = [&](double distance) { return start + direction * (distance - width / 2); };
    const double total = length + width;
    const QList<double> pattern = lineStylePattern(style);
    if (cap == ShapeLineCap::Square) {
        QPen pen(color, width, Qt::SolidLine, Qt::FlatCap);
        if (!pattern.isEmpty()) pen.setDashPattern(QList<qreal>(pattern.begin(), pattern.end())); // In widths, as Qt counts.
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawLine(along(0), along(total));
        painter.restore();
        return;
    }
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap);
    if (pattern.isEmpty()) {
        if (length > 0) {
            painter.setPen(pen);
            painter.drawLine(start, end);
        } else {
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            painter.drawEllipse(start, width / 2, width / 2);
        }
        painter.restore();
        return;
    }
    QPainterPath dashes, dots;
    double distance = 0;
    for (int index = 0; distance < total; ++index) {
        const double next = std::min(total, distance + pattern[index % pattern.size()] * width);
        if (index % 2 == 0) {
            // The dash's own line runs between its two caps' centers.
            const double a = distance + width / 2, b = next - width / 2;
            if (b - a > 0.001) {
                dashes.moveTo(along(a));
                dashes.lineTo(along(b));
            } else {
                dots.addEllipse(along((distance + next) / 2), width / 2, width / 2);
            }
        }
        distance = next;
    }
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(dashes);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawPath(dots);
    painter.restore();
}

void fillShape(QPainter& painter, const QPainterPath& path, const QColor& fill, const std::optional<QColor>& stroke, double strokeWidth) {
    painter.save();
    painter.setPen(Qt::NoPen);
    if (strokeWidth <= 0 || !stroke) {
        painter.setBrush(fill);
        painter.drawPath(path);
        painter.restore();
        return;
    }
    painter.setBrush(*stroke);
    painter.drawPath(path);
    // Inside the stroke: the shape less a band twice the width centered on its edge, half of which falls outside.
    QPainterPathStroker stroker;
    stroker.setWidth(strokeWidth * 2);
    stroker.setCapStyle(Qt::FlatCap);
    stroker.setJoinStyle(Qt::MiterJoin);
    const QPainterPath inside = path.subtracted(stroker.createStroke(path));
    if (!inside.isEmpty()) {
        painter.setBrush(fill);
        painter.drawPath(inside);
    }
    painter.restore();
}

void ShapeStyle::setStroke(double width, const QColor& color) {
    if (kind == ShapeKind::Line || !std::isfinite(width) || width <= 0 || width > 5000 || !color.isValid()) {
        strokeWidth = 0;
        strokeColor = Qt::black;
        return;
    }
    strokeWidth = width;
    strokeColor = color.toRgb();
    strokeColor.setAlpha(255);
}

QJsonObject ShapeStyle::toJson() const {
    QJsonObject json;
    json.insert(QStringLiteral("kind"), shapeKindName(kind));
    const QColor c = color.toRgb();
    json.insert(QStringLiteral("red"), c.redF());
    json.insert(QStringLiteral("green"), c.greenF());
    json.insert(QStringLiteral("blue"), c.blueF());
    json.insert(QStringLiteral("cornerRadius"), cornerRadius);
    if (smoothing) json.insert(QStringLiteral("smoothing"), true);
    if (kind == ShapeKind::Line) {
        json.insert(QStringLiteral("lineWidth"), lineWidth.value_or(4));
        if (start) json.insert(QStringLiteral("start"), QJsonArray{start->x(), start->y()});
        if (end) json.insert(QStringLiteral("end"), QJsonArray{end->x(), end->y()});
        if (lineStyle != ShapeLineStyle::Solid) json.insert(QStringLiteral("lineStyle"), shapeLineStyleName(lineStyle));
        if (lineCap != ShapeLineCap::Round) json.insert(QStringLiteral("lineCap"), shapeLineCapName(lineCap));
    } else if (strokeWidth > 0) {
        const QColor s = strokeColor.toRgb();
        json.insert(QStringLiteral("strokeWidth"), strokeWidth);
        json.insert(QStringLiteral("strokeRed"), s.redF());
        json.insert(QStringLiteral("strokeGreen"), s.greenF());
        json.insert(QStringLiteral("strokeBlue"), s.blueF());
    }
    return json;
}

std::optional<ShapeStyle> ShapeStyle::fromJson(const QJsonObject& json) {
    ShapeStyle style;
    const QString kind = json.value(QStringLiteral("kind")).toString();
    if (kind == QLatin1String("Rectangle")) style.kind = ShapeKind::Rectangle;
    else if (kind == QLatin1String("Ellipse")) style.kind = ShapeKind::Ellipse;
    else if (kind == QLatin1String("Line")) style.kind = ShapeKind::Line;
    else return std::nullopt;
    bool ok = true;
    style.color = QColor::fromRgbF(float(channel(json, "red", &ok)), float(channel(json, "green", &ok)), float(channel(json, "blue", &ok)));
    style.cornerRadius = json.value(QStringLiteral("cornerRadius")).toDouble(0);
    style.smoothing = json.value(QStringLiteral("smoothing")).toBool(false);
    if (json.contains(QStringLiteral("lineWidth"))) style.lineWidth = json.value(QStringLiteral("lineWidth")).toDouble(4);
    if (json.contains(QStringLiteral("start"))) style.start = pointFromJson(json.value(QStringLiteral("start")), &ok);
    if (json.contains(QStringLiteral("end"))) style.end = pointFromJson(json.value(QStringLiteral("end")), &ok);
    const QString lineStyle = json.value(QStringLiteral("lineStyle")).toString();
    for (ShapeLineStyle s : {ShapeLineStyle::Dotted, ShapeLineStyle::Dashed, ShapeLineStyle::LongDash})
        if (lineStyle == shapeLineStyleName(s)) style.lineStyle = s;
    if (json.value(QStringLiteral("lineCap")).toString() == QLatin1String("Square")) style.lineCap = ShapeLineCap::Square;
    if (json.contains(QStringLiteral("strokeWidth"))) {
        const double width = json.value(QStringLiteral("strokeWidth")).toDouble();
        style.setStroke(width, QColor::fromRgbF(float(channel(json, "strokeRed", &ok)), float(channel(json, "strokeGreen", &ok)),
                                                float(channel(json, "strokeBlue", &ok))));
    }
    if (!ok || !std::isfinite(style.cornerRadius) || (style.lineWidth && !std::isfinite(*style.lineWidth))) return std::nullopt;
    return style;
}

void paintShape(QPainter& painter, const ShapeStyle& style, const QRectF& rect, double scale) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor fill = style.color.toRgb();
    if (style.kind == ShapeKind::Line) {
        // The ends sit where they were dragged, as fractions of the box. Lines with none stored ran corner to corner,
        // inset by half their thickness.
        const double thickness = std::max(1.0, style.lineWidth.value_or(4)) * scale;
        const QRectF inset = rect.adjusted(std::min(thickness, rect.width()) / 2, std::min(thickness, rect.height()) / 2,
                                           -std::min(thickness, rect.width()) / 2, -std::min(thickness, rect.height()) / 2);
        const auto placed = [&](QPointF unit) { return QPointF(rect.left() + unit.x() * rect.width(), rect.top() + unit.y() * rect.height()); };
        const QPointF from = style.start ? placed(*style.start) : inset.topLeft();
        const QPointF to = style.end ? placed(*style.end) : inset.bottomRight();
        strokeShapeLine(painter, from, to, thickness, style.lineStyle, style.lineCap, fill);
    } else {
        const QPainterPath path = shapePath(style.kind, rect, style.cornerRadius * scale, style.smoothing);
        fillShape(painter, path, fill, style.stroke(), std::min(style.strokeWidth * scale, std::min(rect.width(), rect.height()) / 2));
    }
    painter.restore();
}

QImage shapeImage(const ShapeStyle& style, QSize size) {
    QImage image(size.expandedTo(QSize(1, 1)), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    paintShape(painter, style, QRectF(QPointF(0, 0), QSizeF(image.size())));
    painter.end();
    return image;
}

std::optional<ShapeStyle> liveShape(const Layer& layer) {
    if (!layer.hasShape() || layer.image.isNull() || layer.image.cacheKey() != layer.shapeImageKey) return std::nullopt;
    return ShapeStyle::fromJson(layer.extra.value(QStringLiteral("shape")).toObject());
}

void setLayerShape(Layer& layer, const std::optional<ShapeStyle>& style) {
    if (!style) {
        layer.extra.remove(QStringLiteral("shape"));
        layer.shapeImageKey = 0;
        return;
    }
    layer.extra.insert(QStringLiteral("shape"), style->toJson());
    layer.shapeImageKey = layer.image.cacheKey();
}

} // namespace pe
