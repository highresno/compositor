#include "document/Vector.h"

#include "document/Document.h"
#include "document/TransformMath.h"

#include <QJsonArray>
#include <QLinearGradient>
#include <QLineF>
#include <QPainter>
#include <QPolygonF>
#include <QPainterPathStroker>
#include <QRadialGradient>

#include <cmath>

namespace pe {

namespace {

const QString vectorKey = QStringLiteral("vector");

QJsonArray pointJson(QPointF p) { return QJsonArray{p.x(), p.y()}; }
QPointF pointFrom(const QJsonValue& v, bool* ok) {
    const QJsonArray a = v.toArray();
    if (a.size() != 2 || !a[0].isDouble() || !a[1].isDouble()) {
        if (ok) *ok = false;
        return {};
    }
    return QPointF(a[0].toDouble(), a[1].toDouble());
}

QJsonArray colorJson(const QColor& color) {
    const QColor c = color.toRgb();
    return QJsonArray{c.redF(), c.greenF(), c.blueF(), c.alphaF()};
}
QColor colorFrom(const QJsonValue& v, const QColor& fallback) {
    const QJsonArray a = v.toArray();
    if (a.size() < 3) return fallback;
    return QColor::fromRgbF(float(a[0].toDouble()), float(a[1].toDouble()), float(a[2].toDouble()),
                            float(a.size() > 3 ? a[3].toDouble(1) : 1.0));
}

QString nodeKindName(NodeKind kind) {
    switch (kind) {
    case NodeKind::Smooth: return QStringLiteral("smooth");
    case NodeKind::Symmetric: return QStringLiteral("symmetric");
    default: return QStringLiteral("sharp");
    }
}

QSize pixelSize(const QSizeF& size) {
    return QSize(std::max(1, int(std::lround(size.width()))), std::max(1, int(std::lround(size.height()))));
}

// Where a stroke's pen draws for its alignment: inside and outside strokes are drawn twice as wide and clipped.
void strokePath(QPainter& painter, const QPainterPath& path, bool closed, const VectorStroke& stroke, const QRectF& box, double scale) {
    if (!stroke.paint.isVisible() || stroke.width <= 0) return;
    if (!stroke.profile.isEmpty()) {
        painter.save();
        painter.setOpacity(painter.opacity() * stroke.paint.opacity);
        painter.fillPath(variableStrokeOutline(path, stroke, scale), stroke.paint.brush(box));
        painter.restore();
        return;
    }
    const StrokeAlign align = closed ? stroke.align : StrokeAlign::Center;
    const double width = stroke.width * scale * (align == StrokeAlign::Center ? 1 : 2);
    QPen pen(stroke.paint.brush(box), width, Qt::SolidLine, stroke.cap, stroke.join);
    pen.setMiterLimit(stroke.miterLimit);
    if (!stroke.dashes.isEmpty()) {
        // Qt's dashes are in multiples of the pen's width; ours are of the stroke's, so a wide inside stroke halves them.
        QList<qreal> pattern;
        for (double d : stroke.dashes) pattern.append(std::max(0.01, align == StrokeAlign::Center ? d : d / 2));
        if (pattern.size() % 2) pattern.append(pattern.last());
        pen.setDashPattern(pattern);
    }
    painter.save();
    painter.setOpacity(painter.opacity() * stroke.paint.opacity);
    if (align == StrokeAlign::Inside) painter.setClipPath(path, Qt::IntersectClip);
    if (align == StrokeAlign::Outside) {
        QPainterPath outside;
        outside.addRect(path.boundingRect().adjusted(-width * 2, -width * 2, width * 2, width * 2));
        painter.setClipPath(outside.subtracted(path), Qt::IntersectClip);
    }
    painter.strokePath(path, pen);
    painter.restore();
}

} // namespace

// MARK: Path

bool VectorPath::isEmpty() const {
    for (const VectorContour& c : contours)
        if (!c.nodes.isEmpty()) return false;
    return true;
}

int VectorPath::nodeCount() const {
    int count = 0;
    for (const VectorContour& c : contours) count += int(c.nodes.size());
    return count;
}

QPainterPath VectorPath::painterPath() const {
    QPainterPath path;
    path.setFillRule(fillRule);
    for (const VectorContour& contour : contours) {
        if (contour.nodes.isEmpty()) continue;
        path.moveTo(contour.nodes.first().point);
        const auto segment = [&](const VectorNode& a, const VectorNode& b) {
            if (!a.hasOut() && !b.hasIn()) path.lineTo(b.point);
            else path.cubicTo(a.out, b.in, b.point);
        };
        for (qsizetype i = 1; i < contour.nodes.size(); ++i) segment(contour.nodes[i - 1], contour.nodes[i]);
        if (contour.closed && contour.nodes.size() > 1) {
            segment(contour.nodes.last(), contour.nodes.first());
            path.closeSubpath();
        }
    }
    return path;
}

QRectF VectorPath::controlBounds() const {
    QRectF box;
    bool first = true;
    for (const VectorContour& contour : contours)
        for (const VectorNode& node : contour.nodes)
            for (QPointF p : {node.point, node.in, node.out}) {
                if (first) box = QRectF(p, QSizeF(0, 0)), first = false;
                else box = box.united(QRectF(p, QSizeF(0, 0)));
                box.setLeft(std::min(box.left(), p.x()));
                box.setTop(std::min(box.top(), p.y()));
                box.setRight(std::max(box.right(), p.x()));
                box.setBottom(std::max(box.bottom(), p.y()));
            }
    return box;
}

VectorPath VectorPath::mapped(const QTransform& map) const {
    VectorPath result = *this;
    for (VectorContour& contour : result.contours)
        for (VectorNode& node : contour.nodes) {
            node.point = map.map(node.point);
            node.in = map.map(node.in);
            node.out = map.map(node.out);
        }
    return result;
}

VectorPath VectorPath::fromPainterPath(const QPainterPath& source) {
    VectorPath result;
    result.fillRule = source.fillRule();
    VectorContour* contour = nullptr;
    for (int i = 0; i < source.elementCount(); ++i) {
        const QPainterPath::Element e = source.elementAt(i);
        if (e.isMoveTo()) {
            if (contour && contour->nodes.size() > 1 && contour->nodes.first().point == contour->nodes.last().point) {
                // Closed by returning to the start: the last node's handle joins the first.
                contour->nodes.first().in = contour->nodes.last().in;
                contour->nodes.removeLast();
                contour->closed = true;
            }
            result.contours.append(VectorContour());
            contour = &result.contours.last();
            contour->nodes.append(VectorNode{e, e, e});
        } else if (e.isLineTo()) {
            if (contour) contour->nodes.append(VectorNode{e, e, e});
        } else if (e.isCurveTo() && contour && i + 2 < source.elementCount()) {
            const QPointF c1 = e, c2 = source.elementAt(i + 1), end = source.elementAt(i + 2);
            contour->nodes.last().out = c1;
            contour->nodes.append(VectorNode{end, c2, end, NodeKind::Smooth});
            i += 2;
        }
    }
    if (contour && contour->nodes.size() > 1 && contour->nodes.first().point == contour->nodes.last().point) {
        contour->nodes.first().in = contour->nodes.last().in;
        contour->nodes.removeLast();
        contour->closed = true;
    }
    return result;
}

QJsonObject VectorPath::toJson() const {
    QJsonArray list;
    for (const VectorContour& contour : contours) {
        QJsonArray nodes;
        for (const VectorNode& node : contour.nodes) {
            QJsonObject n{{QStringLiteral("p"), pointJson(node.point)}};
            if (node.hasIn()) n.insert(QStringLiteral("in"), pointJson(node.in));
            if (node.hasOut()) n.insert(QStringLiteral("out"), pointJson(node.out));
            if (node.kind != NodeKind::Sharp) n.insert(QStringLiteral("kind"), nodeKindName(node.kind));
            nodes.append(n);
        }
        list.append(QJsonObject{{QStringLiteral("nodes"), nodes}, {QStringLiteral("closed"), contour.closed}});
    }
    QJsonObject json{{QStringLiteral("contours"), list}};
    if (fillRule == Qt::OddEvenFill) json.insert(QStringLiteral("fillRule"), QStringLiteral("evenodd"));
    return json;
}

std::optional<VectorPath> VectorPath::fromJson(const QJsonObject& json) {
    VectorPath path;
    bool ok = true;
    for (const QJsonValue& c : json.value(QStringLiteral("contours")).toArray()) {
        VectorContour contour;
        contour.closed = c.toObject().value(QStringLiteral("closed")).toBool();
        for (const QJsonValue& v : c.toObject().value(QStringLiteral("nodes")).toArray()) {
            const QJsonObject n = v.toObject();
            VectorNode node;
            node.point = pointFrom(n.value(QStringLiteral("p")), &ok);
            node.in = n.contains(QStringLiteral("in")) ? pointFrom(n.value(QStringLiteral("in")), &ok) : node.point;
            node.out = n.contains(QStringLiteral("out")) ? pointFrom(n.value(QStringLiteral("out")), &ok) : node.point;
            const QString kind = n.value(QStringLiteral("kind")).toString();
            node.kind = kind == QLatin1String("smooth") ? NodeKind::Smooth : kind == QLatin1String("symmetric") ? NodeKind::Symmetric : NodeKind::Sharp;
            if (!std::isfinite(node.point.x()) || !std::isfinite(node.point.y())) ok = false;
            contour.nodes.append(node);
        }
        path.contours.append(contour);
    }
    if (json.value(QStringLiteral("fillRule")).toString() == QLatin1String("evenodd")) path.fillRule = Qt::OddEvenFill;
    if (!ok) return std::nullopt;
    return path;
}

// MARK: Paint and stroke

VectorPaint VectorPaint::solid(const QColor& color) {
    VectorPaint paint;
    paint.color = color;
    return paint;
}

VectorPaint VectorPaint::none() {
    VectorPaint paint;
    paint.kind = PaintKind::None;
    return paint;
}

QBrush VectorPaint::brush(const QRectF& box) const {
    const auto at = [&](QPointF unit) { return QPointF(box.left() + unit.x() * box.width(), box.top() + unit.y() * box.height()); };
    const auto stopped = [&](QGradient& g) {
        if (stops.isEmpty()) {
            g.setColorAt(0, color);
            g.setColorAt(1, Qt::transparent);
        }
        for (const auto& [position, c] : stops) g.setColorAt(std::clamp(position, 0.0, 1.0), c);
    };
    switch (kind) {
    case PaintKind::Linear: {
        QLinearGradient g(at(from), at(to));
        stopped(g);
        return QBrush(g);
    }
    case PaintKind::Radial: {
        const QPointF center = at(from);
        QRadialGradient g(center, std::max(0.5, QLineF(center, at(to)).length()));
        stopped(g);
        return QBrush(g);
    }
    case PaintKind::None: return QBrush(Qt::NoBrush);
    default: return QBrush(color);
    }
}

QJsonObject VectorPaint::toJson() const {
    static const char* names[] = {"none", "solid", "linear", "radial"};
    QJsonObject json{{QStringLiteral("kind"), QLatin1String(names[int(kind)])}, {QStringLiteral("color"), colorJson(color)}};
    if (opacity != 1) json.insert(QStringLiteral("opacity"), opacity);
    if (!swatch.isEmpty() && kind == PaintKind::Solid) json.insert(QStringLiteral("swatch"), swatch);
    if (kind == PaintKind::Linear || kind == PaintKind::Radial) {
        QJsonArray list;
        for (const auto& [position, c] : stops) list.append(QJsonObject{{QStringLiteral("at"), position}, {QStringLiteral("color"), colorJson(c)}});
        json.insert(QStringLiteral("stops"), list);
        json.insert(QStringLiteral("from"), pointJson(from));
        json.insert(QStringLiteral("to"), pointJson(to));
    }
    return json;
}

VectorPaint VectorPaint::fromJson(const QJsonObject& json) {
    VectorPaint paint;
    const QString kind = json.value(QStringLiteral("kind")).toString();
    paint.kind = kind == QLatin1String("none")     ? PaintKind::None
                 : kind == QLatin1String("linear") ? PaintKind::Linear
                 : kind == QLatin1String("radial") ? PaintKind::Radial
                                                   : PaintKind::Solid;
    paint.color = colorFrom(json.value(QStringLiteral("color")), Qt::black);
    paint.opacity = std::clamp(json.value(QStringLiteral("opacity")).toDouble(1), 0.0, 1.0);
    if (paint.kind == PaintKind::Solid) paint.swatch = json.value(QStringLiteral("swatch")).toString();
    for (const QJsonValue& v : json.value(QStringLiteral("stops")).toArray())
        paint.stops.append({v.toObject().value(QStringLiteral("at")).toDouble(), colorFrom(v.toObject().value(QStringLiteral("color")), Qt::black)});
    bool ok = true;
    if (json.contains(QStringLiteral("from"))) paint.from = pointFrom(json.value(QStringLiteral("from")), &ok);
    if (json.contains(QStringLiteral("to"))) paint.to = pointFrom(json.value(QStringLiteral("to")), &ok);
    return paint;
}

double VectorStroke::widthAt(double position) const {
    if (profile.isEmpty()) return width;
    if (position <= profile.first().x()) return width * profile.first().y();
    for (qsizetype i = 1; i < profile.size(); ++i)
        if (position <= profile[i].x()) {
            const QPointF a = profile[i - 1], b = profile[i];
            const double f = b.x() > a.x() ? (position - a.x()) / (b.x() - a.x()) : 1;
            return width * (a.y() + (b.y() - a.y()) * f);
        }
    return width * profile.last().y();
}

QList<std::pair<QString, QList<QPointF>>> widthProfiles() {
    return {{QStringLiteral("Uniform"), {}},
            {QStringLiteral("Taper Both"), {{0, 0}, {0.5, 1}, {1, 0}}},
            {QStringLiteral("Taper End"), {{0, 1}, {1, 0}}},
            {QStringLiteral("Taper Start"), {{0, 0}, {1, 1}}},
            {QStringLiteral("Bulge"), {{0, 0.35}, {0.5, 1}, {1, 0.35}}},
            {QStringLiteral("Pinch"), {{0, 1}, {0.5, 0.25}, {1, 1}}}};
}

QPainterPath variableStrokeOutline(const QPainterPath& path, const VectorStroke& stroke, double scale) {
    QPainterPath outline;
    outline.setFillRule(Qt::WindingFill);
    for (QPolygonF line : path.toSubpathPolygons()) {
        // Repeated points have no direction.
        QPolygonF clean;
        for (const QPointF& p : line)
            if (clean.isEmpty() || QLineF(clean.last(), p).length() > 1e-6) clean.append(p);
        if (clean.size() < 2) continue;
        const bool closed = QLineF(clean.first(), clean.last()).length() < 1e-6;
        if (closed) clean.removeLast();
        // Long straight runs are split so the width can change along them.
        {
            double length = 0;
            for (qsizetype i = 1; i < clean.size(); ++i) length += QLineF(clean[i - 1], clean[i]).length();
            if (closed && clean.size() > 1) length += QLineF(clean.last(), clean.first()).length();
            const double step = std::max(length / 96, 0.5);
            QPolygonF fine;
            const qsizetype count = clean.size();
            for (qsizetype i = 0; i < count; ++i) {
                fine.append(clean[i]);
                if (i + 1 == count && !closed) break;
                const QPointF a = clean[i], b = clean[(i + 1) % count];
                const int pieces = int(std::ceil(QLineF(a, b).length() / step));
                for (int k = 1; k < pieces; ++k) fine.append(a + (b - a) * (double(k) / pieces));
            }
            clean = fine;
        }
        const int n = int(clean.size());
        if (n < 2) continue;
        QList<double> along{0};
        for (int i = 1; i < n; ++i) along.append(along.last() + QLineF(clean[i - 1], clean[i]).length());
        const double total = along.last() + (closed ? QLineF(clean.last(), clean.first()).length() : 0);
        if (total <= 0) continue;
        QPolygonF left, right;
        for (int i = 0; i < n; ++i) {
            // The normal: across the two segments meeting here (one at an open line's ends).
            const QPointF prev = i > 0 ? clean[i - 1] : closed ? clean[n - 1] : clean[i];
            const QPointF next = i < n - 1 ? clean[i + 1] : closed ? clean[0] : clean[i];
            QPointF d = next - prev;
            const double len = std::hypot(d.x(), d.y());
            if (len <= 0) continue;
            d /= len;
            const QPointF normal(-d.y(), d.x());
            const double half = stroke.widthAt(along[i] / total) * scale / 2;
            left.append(clean[i] + normal * half);
            right.append(clean[i] - normal * half);
        }
        if (closed) {
            outline.addPolygon(left);
            outline.closeSubpath();
            QPolygonF inner(right.rbegin(), right.rend());
            outline.addPolygon(inner);
            outline.closeSubpath();
        } else {
            QPolygonF shape = left;
            for (auto it = right.rbegin(); it != right.rend(); ++it) shape.append(*it);
            outline.addPolygon(shape);
            outline.closeSubpath();
            if (stroke.cap == Qt::RoundCap)
                for (const auto& [at, position] : {std::pair(clean.first(), 0.0), std::pair(clean.last(), 1.0)}) {
                    const double r = stroke.widthAt(position) * scale / 2;
                    if (r > 0) outline.addEllipse(at, r, r);
                }
        }
    }
    return outline;
}

QJsonObject VectorStroke::toJson() const {
    QJsonObject json{{QStringLiteral("paint"), paint.toJson()}, {QStringLiteral("width"), width}};
    json.insert(QStringLiteral("cap"), cap == Qt::RoundCap ? QStringLiteral("round") : cap == Qt::SquareCap ? QStringLiteral("square") : QStringLiteral("butt"));
    json.insert(QStringLiteral("join"), join == Qt::RoundJoin ? QStringLiteral("round") : join == Qt::BevelJoin ? QStringLiteral("bevel") : QStringLiteral("miter"));
    if (miterLimit != 4) json.insert(QStringLiteral("miterLimit"), miterLimit);
    if (!dashes.isEmpty()) {
        QJsonArray list;
        for (double d : dashes) list.append(d);
        json.insert(QStringLiteral("dashes"), list);
    }
    if (align != StrokeAlign::Center) json.insert(QStringLiteral("align"), align == StrokeAlign::Inside ? QStringLiteral("inside") : QStringLiteral("outside"));
    if (!profile.isEmpty()) {
        QJsonArray list;
        for (const QPointF& p : profile) list.append(QJsonArray{p.x(), p.y()});
        json.insert(QStringLiteral("profile"), list);
    }
    return json;
}

VectorStroke VectorStroke::fromJson(const QJsonObject& json) {
    VectorStroke stroke;
    stroke.paint = VectorPaint::fromJson(json.value(QStringLiteral("paint")).toObject());
    stroke.width = std::max(0.0, json.value(QStringLiteral("width")).toDouble(2));
    const QString cap = json.value(QStringLiteral("cap")).toString(), join = json.value(QStringLiteral("join")).toString();
    stroke.cap = cap == QLatin1String("round") ? Qt::RoundCap : cap == QLatin1String("square") ? Qt::SquareCap : Qt::FlatCap;
    stroke.join = join == QLatin1String("round") ? Qt::RoundJoin : join == QLatin1String("bevel") ? Qt::BevelJoin : Qt::MiterJoin;
    stroke.miterLimit = std::max(1.0, json.value(QStringLiteral("miterLimit")).toDouble(4));
    for (const QJsonValue& v : json.value(QStringLiteral("dashes")).toArray()) stroke.dashes.append(std::max(0.0, v.toDouble()));
    const QString align = json.value(QStringLiteral("align")).toString();
    stroke.align = align == QLatin1String("inside") ? StrokeAlign::Inside : align == QLatin1String("outside") ? StrokeAlign::Outside : StrokeAlign::Center;
    for (const QJsonValue& v : json.value(QStringLiteral("profile")).toArray()) {
        const QJsonArray pair = v.toArray();
        if (pair.size() == 2) stroke.profile.append(QPointF(std::clamp(pair[0].toDouble(), 0.0, 1.0), std::clamp(pair[1].toDouble(), 0.0, 10.0)));
    }
    std::sort(stroke.profile.begin(), stroke.profile.end(), [](QPointF a, QPointF b) { return a.x() < b.x(); });
    return stroke;
}

double VectorStyle::reach() const {
    double reach = 0;
    for (const VectorStroke& s : strokes) {
        if (!s.paint.isVisible() || (s.align == StrokeAlign::Inside && s.profile.isEmpty())) continue;
        double most = 1;
        for (const QPointF& p : s.profile) most = std::max(most, p.y());
        if (!s.profile.isEmpty()) {
            reach = std::max(reach, s.width * most / 2 + 1);
            continue;
        }
        const double half = s.align == StrokeAlign::Outside ? s.width : s.width / 2;
        // Miter joins reach further, up to the limit; square caps by √2.
        reach = std::max(reach, half * (s.join == Qt::MiterJoin ? std::max(std::sqrt(2.0), s.miterLimit) : std::sqrt(2.0)));
    }
    return reach;
}

VectorStyle VectorStyle::filled(const QColor& color) {
    VectorStyle style;
    style.fills.append(VectorPaint::solid(color));
    return style;
}

QJsonObject VectorStyle::toJson() const {
    QJsonArray f, s;
    for (const VectorPaint& p : fills) f.append(p.toJson());
    for (const VectorStroke& k : strokes) s.append(k.toJson());
    return QJsonObject{{QStringLiteral("fills"), f}, {QStringLiteral("strokes"), s}};
}

VectorStyle VectorStyle::fromJson(const QJsonObject& json) {
    VectorStyle style;
    for (const QJsonValue& v : json.value(QStringLiteral("fills")).toArray()) style.fills.append(VectorPaint::fromJson(v.toObject()));
    for (const QJsonValue& v : json.value(QStringLiteral("strokes")).toArray()) style.strokes.append(VectorStroke::fromJson(v.toObject()));
    return style;
}

QJsonObject VectorObject::toJson() const {
    return QJsonObject{{QStringLiteral("path"), path.toJson()},
                       {QStringLiteral("style"), style.toJson()},
                       {QStringLiteral("frame"), QJsonArray{frame.width(), frame.height()}}};
}

std::optional<VectorObject> VectorObject::fromJson(const QJsonObject& json) {
    const auto path = VectorPath::fromJson(json.value(QStringLiteral("path")).toObject());
    const QJsonArray frame = json.value(QStringLiteral("frame")).toArray();
    if (!path || frame.size() != 2) return std::nullopt;
    VectorObject object{*path, VectorStyle::fromJson(json.value(QStringLiteral("style")).toObject()),
                        QSizeF(frame[0].toDouble(), frame[1].toDouble())};
    if (!(object.frame.width() > 0) || !(object.frame.height() > 0)) return std::nullopt;
    return object;
}

// MARK: Drawing

void paintVector(QPainter& painter, const VectorPath& path, const VectorStyle& style, double scale) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    const QPainterPath shape = path.painterPath();
    const QRectF box = shape.boundingRect();
    // Only closed parts fill; an open path's fill closes it with a straight line, as in every vector app.
    for (const VectorPaint& fill : style.fills) {
        if (!fill.isVisible()) continue;
        painter.save();
        painter.setOpacity(painter.opacity() * fill.opacity);
        painter.fillPath(shape, fill.brush(box));
        painter.restore();
    }
    bool closed = !path.contours.isEmpty();
    for (const VectorContour& c : path.contours) closed = closed && c.closed;
    for (const VectorStroke& stroke : style.strokes) strokePath(painter, shape, closed, stroke, box, scale);
    painter.restore();
}

QImage vectorImage(const VectorObject& object, QSize size) {
    QImage image(size.expandedTo(QSize(1, 1)), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    // Scaled as a whole, strokes included, as a vector app scales an object with its strokes.
    painter.scale(image.width() / object.frame.width(), image.height() / object.frame.height());
    paintVector(painter, object.path, object.style, 1);
    painter.end();
    return image;
}

std::optional<VectorObject> liveVector(const Layer& layer) {
    if (!layer.extra.contains(vectorKey) || layer.image.isNull() || layer.image.cacheKey() != layer.liveImageKey) return std::nullopt;
    return VectorObject::fromJson(layer.extra.value(vectorKey).toObject());
}

void setLayerVector(Layer& layer, const std::optional<VectorObject>& object) {
    if (!object) {
        layer.extra.remove(vectorKey);
        if (!layer.hasShape() && !layer.hasText()) layer.liveImageKey = 0;
        return;
    }
    layer.extra.insert(vectorKey, object->toJson());
    layer.liveImageKey = layer.image.cacheKey();
}

QTransform frameToDocument(const VectorObject& object, const LayerTransform& transform) {
    return QTransform::fromScale(1 / object.frame.width(), 1 / object.frame.height()) * TransformMath::unitToDocument(transform);
}

VectorPath documentPath(const Layer& layer) {
    const auto object = liveVector(layer);
    if (!object) return {};
    return object->path.mapped(frameToDocument(*object, layer.transform));
}

bool placeVector(Layer& layer, const VectorPath& path, const VectorStyle& style, const std::optional<LayerTransform>& like) {
    if (path.isEmpty()) return false;
    // The layer's orientation (rotation and flips, no size or position), so the box stays turned as it was.
    QTransform orient;
    LayerTransform base;
    if (like && like->size.width() > 0 && like->size.height() > 0) {
        const QTransform unit = TransformMath::unitToDocument(*like);
        orient = QTransform(unit.m11() / like->size.width(), unit.m12() / like->size.width(), unit.m21() / like->size.height(),
                            unit.m22() / like->size.height(), 0, 0);
        base = *like;
    }
    const VectorPath local = path.mapped(orient.inverted());
    const double pad = std::ceil(style.reach()) + 1;
    QRectF box = local.bounds();
    if (box.isNull()) box = local.controlBounds();
    box = box.adjusted(-pad, -pad, pad, pad);
    box.setWidth(std::max(1.0, box.width()));
    box.setHeight(std::max(1.0, box.height()));
    const QTransform unitToDoc = QTransform::fromScale(box.width(), box.height()) * QTransform::fromTranslate(box.left(), box.top()) * orient;
    base.origin = {};
    LayerTransform placed = TransformMath::placing(unitToDoc, base);
    if (!like || (like->rotation == 0 && !like->flipX && !like->flipY)) {
        // Upright: whole-pixel box, so the pixels line up with the document's.
        QRectF whole(std::floor(box.left()), std::floor(box.top()), 0, 0);
        whole.setRight(std::ceil(box.right()));
        whole.setBottom(std::ceil(box.bottom()));
        box = whole;
        placed = LayerTransform{};
        if (like) placed.sampling = like->sampling;
        placed.origin = box.topLeft();
        placed.size = box.size();
    }
    VectorObject object{local.mapped(QTransform::fromTranslate(-box.left(), -box.top())), style, box.size()};
    moveLayer(layer, placed);
    layer.image = vectorImage(object, pixelSize(placed.size));
    setLayerVector(layer, object);
    return true;
}

void redrawVector(Layer& layer) {
    const auto object = liveVector(layer);
    if (!object) return;
    const QSize size = pixelSize(layer.transform.size);
    if (size == layer.image.size()) return;
    if (qint64(size.width()) * size.height() > qint64(DocumentLimits::maxSide) * DocumentLimits::maxSide) {
        setLayerVector(layer, std::nullopt);
        return;
    }
    layer.image = vectorImage(*object, size);
    setLayerVector(layer, object);
}

std::optional<VectorPath> vectorMask(const Layer& layer) {
    const QJsonObject json = layer.extra.value(QStringLiteral("vectorMask")).toObject();
    if (json.isEmpty() || !(layer.transform.size.width() > 0) || !(layer.transform.size.height() > 0)) return std::nullopt;
    const auto path = VectorPath::fromJson(json.value(QStringLiteral("path")).toObject());
    if (!path) return std::nullopt;
    return path->mapped(TransformMath::unitToDocument(layer.transform));
}

bool vectorMaskEnabled(const Layer& layer) {
    const QJsonObject json = layer.extra.value(QStringLiteral("vectorMask")).toObject();
    return !json.isEmpty() && json.value(QStringLiteral("enabled")).toBool(true);
}

void setVectorMask(Layer& layer, const std::optional<VectorPath>& path, bool enabled) {
    if (!path || path->isEmpty() || !(layer.transform.size.width() > 0) || !(layer.transform.size.height() > 0)) {
        layer.extra.remove(QStringLiteral("vectorMask"));
        return;
    }
    const VectorPath unit = path->mapped(TransformMath::unitToDocument(layer.transform).inverted());
    QJsonObject json{{QStringLiteral("path"), unit.toJson()}};
    if (!enabled) json.insert(QStringLiteral("enabled"), false);
    layer.extra.insert(QStringLiteral("vectorMask"), json);
}

QImage vectorMaskPixels(const Layer& layer) {
    QImage coverage(layer.image.size().expandedTo(QSize(1, 1)), QImage::Format_ARGB32_Premultiplied);
    coverage.fill(Qt::transparent);
    const QJsonObject json = layer.extra.value(QStringLiteral("vectorMask")).toObject();
    const auto unit = VectorPath::fromJson(json.value(QStringLiteral("path")).toObject());
    if (unit) {
        QPainter p(&coverage);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(coverage.width(), coverage.height());
        p.fillPath(unit->painterPath(), Qt::black);
    }
    QImage gray(coverage.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < coverage.height(); ++y) {
        const auto* in = reinterpret_cast<const QRgb*>(coverage.constScanLine(y));
        uchar* out = gray.scanLine(y);
        for (int x = 0; x < coverage.width(); ++x) out[x] = uchar(qAlpha(in[x]));
    }
    return gray;
}

VectorPath editablePath(const Layer& layer) {
    if (liveVector(layer)) return documentPath(layer);
    return vectorMask(layer).value_or(VectorPath());
}

} // namespace pe
