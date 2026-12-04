// Vector geometry: curves fitted through points, path operations, expanded strokes, the knife.

#include "document/Vector.h"
#include "document/VectorGeometry.h"

#include <QPainterPath>
#include <QtTest>

#include <cmath>

using namespace pe;

namespace {

VectorPath circle(QPointF centre, double radius) {
    QPainterPath path;
    path.addEllipse(centre, radius, radius);
    return VectorPath::fromPainterPath(path);
}

VectorPath rectangle(const QRectF& rect) {
    QPainterPath path;
    path.addRect(rect);
    return VectorPath::fromPainterPath(path);
}

// How far the outline of `a` strays from `b`'s, sampled along `a`.
double distanceBetween(const VectorPath& a, const QPainterPath& b) {
    const QPainterPath pa = a.painterPath();
    double worst = 0;
    const QList<QPolygonF> polys = b.toSubpathPolygons();
    for (int i = 0; i <= 400; ++i) {
        const QPointF p = pa.pointAtPercent(i / 400.0);
        double best = 1e9;
        for (const QPolygonF& poly : polys)
            for (int j = 0; j + 1 < poly.size(); ++j) {
                const QLineF edge(poly[j], poly[j + 1]);
                const QPointF d = edge.p2() - edge.p1();
                const double len2 = d.x() * d.x() + d.y() * d.y();
                const double t = len2 > 0 ? std::clamp(((p - edge.p1()).x() * d.x() + (p - edge.p1()).y() * d.y()) / len2, 0.0, 1.0) : 0;
                best = std::min(best, QLineF(p, edge.p1() + d * t).length());
            }
        worst = std::max(worst, best);
    }
    return worst;
}

} // namespace

class VectorTests : public QObject {
    Q_OBJECT
private slots:
    void fittedCurvesFollowThePoints() {
        // A freehand-like quarter circle: a few curves, not a point per sample, and close to the samples.
        QList<QPointF> points;
        for (int i = 0; i <= 60; ++i) {
            const double a = i / 60.0 * M_PI / 2;
            points.append(QPointF(100 * std::cos(a), 100 * std::sin(a)));
        }
        const VectorContour contour = fitCurve(points, 0.5, false);
        QVERIFY(contour.nodes.size() >= 2 && contour.nodes.size() <= 4);
        VectorPath path;
        path.contours.append(contour);
        const QPainterPath painter = path.painterPath();
        for (int i = 0; i <= 20; ++i) {
            const double a = i / 20.0 * M_PI / 2;
            const QPointF expected(100 * std::cos(a), 100 * std::sin(a));
            double best = 1e9;
            for (int j = 0; j <= 200; ++j) best = std::min(best, QLineF(painter.pointAtPercent(j / 200.0), expected).length());
            QVERIFY2(best < 1.0, qPrintable(QString::number(best)));
        }
        // A square's corners stay corners: four lines, no handles.
        const VectorContour square = fitCurve({{0, 0}, {50, 0}, {100, 0}, {100, 100}, {0, 100}}, 0.5, true);
        QCOMPARE(square.nodes.size(), 4);
        for (const VectorNode& node : square.nodes) QVERIFY(!node.hasIn() && !node.hasOut());
    }

    void pathOperations() {
        const VectorPath a = circle({50, 50}, 40), b = circle({90, 50}, 40);
        const VectorPath united = combinePaths(a, b, PathOperation::Unite);
        QCOMPARE(united.contours.size(), 1);
        QVERIFY2(united.nodeCount() <= 24, qPrintable(QString::number(united.nodeCount())));
        // Every point of the outline lies on one of the two circles.
        double off = 0;
        for (int i = 0; i <= 400; ++i) {
            const QPointF p = united.painterPath().pointAtPercent(i / 400.0);
            off = std::max(off, std::min(std::abs(QLineF(p, {50, 50}).length() - 40), std::abs(QLineF(p, {90, 50}).length() - 40)));
        }
        QVERIFY2(off < 0.5, qPrintable(QString::number(off)));
        QVERIFY(united.painterPath().contains(QPointF(10 + 1, 50)));
        QVERIFY(united.painterPath().contains(QPointF(129, 50)));
        const VectorPath subtracted = combinePaths(a, b, PathOperation::Subtract);
        QVERIFY(subtracted.painterPath().contains(QPointF(20, 50)));
        QVERIFY(!subtracted.painterPath().contains(QPointF(70, 50)));
        const VectorPath intersected = combinePaths(a, b, PathOperation::Intersect);
        QVERIFY(intersected.painterPath().contains(QPointF(70, 50)));
        QVERIFY(!intersected.painterPath().contains(QPointF(20, 50)));
        const VectorPath excluded = combinePaths(a, b, PathOperation::Exclude);
        QVERIFY(excluded.painterPath().contains(QPointF(20, 50)));
        QVERIFY(excluded.painterPath().contains(QPointF(120, 50)));
        QVERIFY(!excluded.painterPath().contains(QPointF(70, 50)));
        // Rectangles stay four sharp corners.
        const VectorPath boxes = combinePaths(rectangle({0, 0, 100, 100}), rectangle({50, 0, 100, 100}), PathOperation::Unite);
        QCOMPARE(boxes.nodeCount(), 4);
        // Nothing in common: empty.
        QVERIFY(combinePaths(circle({0, 0}, 10), circle({100, 100}, 10), PathOperation::Intersect).isEmpty());
    }

    void strokesExpandAndPathsCut() {
        VectorPath line;
        line.contours.append(VectorContour{{{{0, 0}, {0, 0}, {0, 0}}, {{100, 0}, {100, 0}, {100, 0}}}, false});
        VectorStroke stroke;
        stroke.width = 10;
        const VectorPath outline = expandStroke(line, stroke);
        QVERIFY(outline.painterPath().contains(QPointF(50, 4)));
        QVERIFY(!outline.painterPath().contains(QPointF(50, 6)));
        QVERIFY(outline.contours.first().closed);
        const auto halves = cutPath(rectangle({0, 0, 100, 100}), {50, -10}, {50, 110});
        QVERIFY(halves);
        const QRectF one = halves->first.bounds(), two = halves->second.bounds();
        QVERIFY(std::abs(one.width() - 50) < 0.5 && std::abs(two.width() - 50) < 0.5);
        QVERIFY(!cutPath(rectangle({0, 0, 100, 100}), {200, 0}, {200, 100}));
    }
};

QTEST_MAIN(VectorTests)
#include "VectorTests.moc"
