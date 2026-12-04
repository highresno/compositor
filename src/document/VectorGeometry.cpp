#include "document/VectorGeometry.h"

#include <QLineF>
#include <QPainterPathStroker>
#include <QPolygonF>

#include <algorithm>
#include <cmath>

namespace pe {

namespace {

double dot(QPointF a, QPointF b) { return a.x() * b.x() + a.y() * b.y(); }
double length(QPointF a) { return std::hypot(a.x(), a.y()); }
QPointF unit(QPointF a) {
    const double l = length(a);
    return l > 1e-12 ? a / l : QPointF();
}

struct Cubic {
    QPointF p0, p1, p2, p3;
    QPointF at(double t) const {
        const double u = 1 - t;
        return p0 * (u * u * u) + p1 * (3 * u * u * t) + p2 * (3 * u * t * t) + p3 * (t * t * t);
    }
    QPointF d1(double t) const {
        const double u = 1 - t;
        return (p1 - p0) * (3 * u * u) + (p2 - p1) * (6 * u * t) + (p3 - p2) * (3 * t * t);
    }
    QPointF d2(double t) const { return (p2 - p1 * 2 + p0) * (6 * (1 - t)) + (p3 - p2 * 2 + p1) * (6 * t); }
};

// Parameters for the points by the length along them.
QList<double> chordParameters(const QList<QPointF>& points, int first, int last) {
    QList<double> u{0};
    for (int i = first + 1; i <= last; ++i) u.append(u.last() + length(points[i] - points[i - 1]));
    const double total = u.last();
    if (total > 0)
        for (double& value : u) value /= total;
    return u;
}

Cubic generateBezier(const QList<QPointF>& points, int first, int last, const QList<double>& u, QPointF tan1, QPointF tan2) {
    const QPointF p0 = points[first], p3 = points[last];
    double c00 = 0, c01 = 0, c11 = 0, x0 = 0, x1 = 0;
    for (int i = 0; i <= last - first; ++i) {
        const double t = u[i], s = 1 - t;
        const double b0 = s * s * s, b1 = 3 * s * s * t, b2 = 3 * s * t * t, b3 = t * t * t;
        const QPointF a1 = tan1 * b1, a2 = tan2 * b2;
        c00 += dot(a1, a1);
        c01 += dot(a1, a2);
        c11 += dot(a2, a2);
        const QPointF tmp = points[first + i] - (p0 * (b0 + b1) + p3 * (b2 + b3));
        x0 += dot(a1, tmp);
        x1 += dot(a2, tmp);
    }
    const double det = c00 * c11 - c01 * c01;
    double alpha1 = 0, alpha2 = 0;
    if (std::abs(det) > 1e-12) {
        alpha1 = (x0 * c11 - x1 * c01) / det;
        alpha2 = (c00 * x1 - c01 * x0) / det;
    }
    const double segment = length(p3 - p0), epsilon = 1e-6 * segment;
    if (alpha1 < epsilon || alpha2 < epsilon) alpha1 = alpha2 = segment / 3; // Heuristic (Wu/Barsky) fallback.
    return {p0, p0 + tan1 * alpha1, p3 + tan2 * alpha2, p3};
}

double maxError(const QList<QPointF>& points, int first, int last, const Cubic& curve, const QList<double>& u, int* split) {
    double worst = 0;
    *split = (first + last) / 2;
    for (int i = first + 1; i < last; ++i) {
        const double d = length(curve.at(u[i - first]) - points[i]);
        if (d > worst) {
            worst = d;
            *split = i;
        }
    }
    return worst;
}

void reparameterize(const QList<QPointF>& points, int first, const Cubic& curve, QList<double>& u) {
    for (int i = 0; i < u.size(); ++i) {
        const QPointF diff = curve.at(u[i]) - points[first + i];
        const QPointF d1 = curve.d1(u[i]), d2 = curve.d2(u[i]);
        const double denominator = dot(d1, d1) + dot(diff, d2);
        if (std::abs(denominator) > 1e-12) u[i] = std::clamp(u[i] - dot(diff, d1) / denominator, 0.0, 1.0);
    }
}

void fitCubics(const QList<QPointF>& points, int first, int last, QPointF tan1, QPointF tan2, double tolerance, QList<Cubic>& out) {
    if (last - first == 1) {
        const double d = length(points[last] - points[first]) / 3;
        out.append({points[first], points[first] + tan1 * d, points[last] + tan2 * d, points[last]});
        return;
    }
    QList<double> u = chordParameters(points, first, last);
    Cubic curve = generateBezier(points, first, last, u, tan1, tan2);
    int split = 0;
    double error = maxError(points, first, last, curve, u, &split);
    if (error <= tolerance) {
        out.append(curve);
        return;
    }
    if (error <= tolerance * 4) {
        for (int pass = 0; pass < 4; ++pass) {
            reparameterize(points, first, curve, u);
            curve = generateBezier(points, first, last, u, tan1, tan2);
            error = maxError(points, first, last, curve, u, &split);
            if (error <= tolerance) {
                out.append(curve);
                return;
            }
        }
    }
    split = std::clamp(split, first + 1, last - 1);
    QPointF centre = unit(points[split - 1] - points[split + 1]);
    if (centre.isNull()) centre = unit(points[split - 1] - points[split]);
    fitCubics(points, first, split, tan1, centre, tolerance, out);
    fitCubics(points, split, last, -centre, tan2, tolerance, out);
}

// Consecutive duplicates, and points closer than a tenth of the tolerance, add nothing but noise.
QList<QPointF> cleaned(const QList<QPointF>& points, double tolerance, bool closed) {
    QList<QPointF> out;
    const double minimum = std::max(1e-6, tolerance * 0.1);
    for (const QPointF& p : points)
        if (out.isEmpty() || length(p - out.last()) > minimum) out.append(p);
    if (closed && out.size() > 1 && length(out.first() - out.last()) <= minimum) out.removeLast();
    return out;
}

double turn(QPointF before, QPointF at, QPointF after) {
    const QPointF a = unit(at - before), b = unit(after - at);
    if (a.isNull() || b.isNull()) return 0;
    return std::acos(std::clamp(dot(a, b), -1.0, 1.0)) * 180 / M_PI;
}

// Fits one run of points (a corner to the next) and appends its nodes, the first already there.
void appendRun(QList<VectorNode>& nodes, const QList<QPointF>& points, int first, int last, double tolerance) {
    const QPointF tan1 = unit(points[first + 1] - points[first]);
    const QPointF tan2 = unit(points[last - 1] - points[last]);
    QList<Cubic> cubics;
    bool straight = true;
    const QLineF chord(points[first], points[last]);
    for (int i = first + 1; i < last && straight; ++i) {
        const QPointF d = chord.p2() - chord.p1();
        const double l = length(d);
        const double off = l > 0 ? std::abs((points[i] - chord.p1()).x() * d.y() - (points[i] - chord.p1()).y() * d.x()) / l : length(points[i] - chord.p1());
        straight = off <= tolerance;
    }
    if (last - first == 1 || straight) {
        // A straight run stays a line, with no handles.
        nodes.last().out = nodes.last().point;
        nodes.append({points[last], points[last], points[last], NodeKind::Sharp});
        return;
    }
    fitCubics(points, first, last, tan1, tan2, tolerance, cubics);
    for (int i = 0; i < cubics.size(); ++i) {
        nodes.last().out = cubics[i].p1;
        const bool inner = i + 1 < cubics.size();
        nodes.append({cubics[i].p3, cubics[i].p2, cubics[i].p3, inner ? NodeKind::Smooth : NodeKind::Sharp});
    }
}

} // namespace

VectorContour fitCurve(const QList<QPointF>& input, double tolerance, bool closed, double cornerAngle) {
    VectorContour contour;
    contour.closed = closed;
    QList<QPointF> points = cleaned(input, tolerance, closed);
    if (points.size() < 2) {
        if (!points.isEmpty()) contour.nodes.append({points[0], points[0], points[0], NodeKind::Sharp});
        return contour;
    }
    const int n = int(points.size());
    // Corners: where the line turns sharply.
    QList<int> corners;
    for (int i = 0; i < n; ++i) {
        if (!closed && (i == 0 || i == n - 1)) {
            corners.append(i);
            continue;
        }
        const QPointF before = points[(i - 1 + n) % n], after = points[(i + 1) % n];
        if (turn(before, points[i], after) > cornerAngle) corners.append(i);
    }
    if (closed) {
        // A closed run starts at a corner (or anywhere, for a smooth loop) and comes back to it.
        const int start = corners.isEmpty() ? 0 : corners.first();
        QList<QPointF> loop;
        for (int i = 0; i <= n; ++i) loop.append(points[(start + i) % n]);
        QList<int> loopCorners;
        for (int c : corners) loopCorners.append((c - start + n) % n);
        std::sort(loopCorners.begin(), loopCorners.end());
        if (loopCorners.isEmpty() || loopCorners.first() != 0) loopCorners.prepend(0);
        loopCorners.append(n);
        contour.nodes.append({loop[0], loop[0], loop[0], corners.isEmpty() ? NodeKind::Smooth : NodeKind::Sharp});
        for (int i = 0; i + 1 < loopCorners.size(); ++i) appendRun(contour.nodes, loop, loopCorners[i], loopCorners[i + 1], tolerance);
        // The last node is the first again: its in-handle moves to the first.
        const VectorNode end = contour.nodes.takeLast();
        contour.nodes.first().in = end.in;
        if (corners.isEmpty()) {
            // A smooth loop: line up the first point's handles.
            VectorNode& node = contour.nodes.first();
            const QPointF dir = unit(node.out - node.in);
            if (!dir.isNull()) {
                node.in = node.point - dir * length(node.in - node.point);
                node.out = node.point + dir * length(node.out - node.point);
            }
        }
        return contour;
    }
    contour.nodes.append({points[0], points[0], points[0], NodeKind::Sharp});
    for (int i = 0; i + 1 < corners.size(); ++i) appendRun(contour.nodes, points, corners[i], corners[i + 1], tolerance);
    return contour;
}

VectorPath fitPolygons(const QPainterPath& polygons, double tolerance) {
    VectorPath out;
    out.fillRule = polygons.fillRule();
    for (const QPolygonF& polygon : polygons.toSubpathPolygons()) {
        QList<QPointF> points(polygon.begin(), polygon.end());
        if (points.size() > 2 && points.first() == points.last()) points.removeLast();
        if (points.size() < 2) continue;
        // Polygons from flattened curves turn only a few degrees per point, so anything sharper is a real corner.
        VectorContour contour = fitCurve(points, tolerance, true, 20);
        if (contour.nodes.size() >= 2) out.contours.append(contour);
    }
    return out;
}

namespace {

// The tolerance for a path's fitted curves: a fraction of a pixel, finer for small shapes.
double fitTolerance(const QRectF& box) { return std::clamp(std::max(box.width(), box.height()) / 2000, 0.05, 0.35); }

} // namespace

VectorPath combinePaths(const VectorPath& a, const VectorPath& b, PathOperation operation) {
    QPainterPath pa = a.painterPath(), pb = b.painterPath();
    pa.setFillRule(Qt::WindingFill);
    pb.setFillRule(Qt::WindingFill);
    QPainterPath result;
    switch (operation) {
    case PathOperation::Unite: result = pa.united(pb); break;
    case PathOperation::Subtract: result = pa.subtracted(pb); break;
    case PathOperation::Intersect: result = pa.intersected(pb); break;
    case PathOperation::Exclude: result = pa.subtracted(pb).united(pb.subtracted(pa)); break;
    }
    result = result.simplified();
    return fitPolygons(result, fitTolerance(result.boundingRect()));
}

VectorPath expandStroke(const VectorPath& path, const VectorStroke& stroke) {
    QPainterPathStroker stroker;
    stroker.setWidth(stroke.width);
    stroker.setCapStyle(stroke.cap);
    stroker.setJoinStyle(stroke.join);
    stroker.setMiterLimit(stroke.miterLimit);
    if (!stroke.dashes.isEmpty()) stroker.setDashPattern(QVector<qreal>(stroke.dashes.begin(), stroke.dashes.end()));
    QPainterPath outline = stroker.createStroke(path.painterPath());
    outline.setFillRule(Qt::WindingFill);
    outline = outline.simplified();
    return fitPolygons(outline, fitTolerance(outline.boundingRect()));
}

std::optional<std::pair<VectorPath, VectorPath>> cutPath(const VectorPath& path, QPointF from, QPointF to) {
    const QPointF direction = unit(to - from);
    if (direction.isNull() || path.isEmpty()) return std::nullopt;
    const QRectF box = path.painterPath().boundingRect();
    const double reach = 4 * (length(box.bottomRight() - box.topLeft()) + length(from - box.center()) + 10);
    const QPointF normal(-direction.y(), direction.x());
    const QPointF a = from - direction * reach, b = from + direction * reach;
    QPainterPath left, right;
    left.addPolygon(QPolygonF{a, b, b + normal * reach, a + normal * reach});
    left.closeSubpath();
    right.addPolygon(QPolygonF{a, b, b - normal * reach, a - normal * reach});
    right.closeSubpath();
    const VectorPath one = combinePaths(path, VectorPath::fromPainterPath(left), PathOperation::Intersect);
    const VectorPath two = combinePaths(path, VectorPath::fromPainterPath(right), PathOperation::Intersect);
    if (one.isEmpty() || two.isEmpty()) return std::nullopt;
    return std::pair(one, two);
}

} // namespace pe
