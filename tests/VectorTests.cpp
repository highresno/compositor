// Vector geometry: curves fitted through points, path operations, expanded strokes, the knife.

#include "document/Vector.h"
#include "document/VectorGeometry.h"
#include "document/VectorExport.h"
#include "document/SvgImport.h"
#include "document/Flatten.h"

#include <QPainter>
#include <QProcess>
#include <QStandardPaths>
#include <QSvgRenderer>
#include <QTemporaryDir>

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

namespace {

QByteArray testFile(const QString& name) {
    QFile file(QStringLiteral(PE_TEST_DATA) + QLatin1Char('/') + name);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

Document exportDocument() {
    Document doc;
    doc.width = 200;
    doc.height = 100;
    Layer background;
    background.id = QUuid::createUuid();
    background.name = QStringLiteral("Background");
    background.image = QImage(200, 100, QImage::Format_ARGB32_Premultiplied);
    background.image.fill(QColor(250, 250, 250));
    background.transform.size = QSizeF(200, 100);
    doc.layers.append(background);
    Layer shape;
    shape.id = QUuid::createUuid();
    shape.name = QStringLiteral("Shape");
    VectorStyle style;
    VectorPaint gradient;
    gradient.kind = PaintKind::Linear;
    gradient.stops = {{0, QColor(255, 0, 0)}, {1, QColor(0, 0, 255)}};
    style.fills.append(gradient);
    VectorStroke stroke;
    stroke.width = 4;
    stroke.paint = VectorPaint::solid(QColor(0, 0, 0));
    style.strokes.append(stroke);
    placeVector(shape, rectangle({20, 20, 160, 60}), style);
    doc.layers.append(shape);
    doc.activeLayerID = shape.id;
    return doc;
}

} // namespace (helpers)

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

    void exportsKeepPaths() {
        const Document doc = exportDocument();
        const QList<SceneItem> scene = VectorExport::scene(doc);
        QCOMPARE(scene.size(), 2);
        QCOMPARE(scene[0].kind, SceneItem::Raster);
        QCOMPARE(scene[1].kind, SceneItem::Path);
        // The SVG draws as the canvas does.
        const QByteArray svg = VectorExport::svg(doc);
        QVERIFY(svg.contains("<path") && svg.contains("linearGradient") && svg.contains("<image"));
        QSvgRenderer renderer(svg);
        QVERIFY(renderer.isValid());
        QImage drawn(200, 100, QImage::Format_ARGB32_Premultiplied);
        drawn.fill(Qt::transparent);
        QPainter painter(&drawn);
        renderer.render(&painter);
        painter.end();
        const QImage flat = flattenDocument(doc).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        for (QPoint p : {QPoint(5, 5), QPoint(30, 50), QPoint(100, 50), QPoint(170, 50), QPoint(20, 50), QPoint(100, 20)}) {
            const QColor a = drawn.pixelColor(p), b = flat.pixelColor(p);
            QVERIFY2(std::abs(a.red() - b.red()) < 24 && std::abs(a.green() - b.green()) < 24 && std::abs(a.blue() - b.blue()) < 24,
                     qPrintable(QStringLiteral("%1,%2: %3 vs %4").arg(p.x()).arg(p.y()).arg(a.name(), b.name())));
        }
        // PDF and Illustrator: paths stay paths.
        const QByteArray pdf = VectorExport::pdf(doc, {}, QColor(Qt::white));
        QVERIFY(pdf.startsWith("%PDF"));
        // EPS: PostScript paths, a shading for the gradient, the background as an image.
        const QByteArray eps = VectorExport::eps(doc);
        QVERIFY(eps.startsWith("%!PS-Adobe-3.0 EPSF-3.0"));
        QVERIFY(eps.contains("shfill") && eps.contains("lineto") && eps.contains("/ImageType 3"));
        if (const QString shots = qEnvironmentVariable("PE_TEST_SHOTS"); !shots.isEmpty())
            for (const auto& [name, data] : {std::pair{"export.svg", svg}, std::pair{"export.pdf", pdf}, std::pair{"export.eps", eps}}) {
                QFile file(shots + QLatin1Char('/') + QLatin1String(name));
                if (file.open(QIODevice::WriteOnly)) file.write(data);
            }
        // Where Ghostscript is installed (the Linux CI), the EPS draws as the canvas does too.
        if (const QString gs = QStandardPaths::findExecutable(QStringLiteral("gs")); !gs.isEmpty()) {
            QTemporaryDir dir;
            QFile file(dir.filePath(QStringLiteral("in.eps")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(eps);
            file.close();
            const QString png = dir.filePath(QStringLiteral("out.png"));
            QProcess process;
            process.start(gs, {QStringLiteral("-q"), QStringLiteral("-dNOPAUSE"), QStringLiteral("-dBATCH"), QStringLiteral("-dSAFER"),
                               QStringLiteral("-dEPSCrop"), QStringLiteral("-sDEVICE=png16m"), QStringLiteral("-r72"),
                               QStringLiteral("-sOutputFile=") + png, file.fileName()});
            QVERIFY(process.waitForFinished(60000));
            QCOMPARE(process.exitCode(), 0);
            const QImage printed(png);
            QCOMPARE(printed.size(), QSize(200, 100));
            for (QPoint p : {QPoint(5, 5), QPoint(30, 50), QPoint(170, 50), QPoint(20, 50)}) {
                const QColor a = printed.pixelColor(p), b = flat.pixelColor(p);
                QVERIFY2(std::abs(a.red() - b.red()) < 40 && std::abs(a.blue() - b.blue()) < 40,
                         qPrintable(QStringLiteral("EPS %1,%2: %3 vs %4").arg(p.x()).arg(p.y()).arg(a.name(), b.name())));
            }
        }
        // A path with an effect is merged into pixels instead.
        Document withBlend = doc;
        withBlend.layers[1].blendMode = BlendMode::Multiply;
        QCOMPARE(VectorExport::scene(withBlend).size(), 1);
        QVERIFY(!VectorExport::hasPaths(withBlend));
    }

    void svgOpensAsPaths() {
        const QByteArray svg = testFile(QStringLiteral("vector-sample.svg"));
        const SvgImport::Result read = SvgImport::read(svg, QStringLiteral("Test"));
        QVERIFY2(read.error.isEmpty(), qPrintable(read.error));
        const Document& doc = read.document;
        QCOMPARE(doc.size(), QSize(200, 100));
        QCOMPARE(read.paths, 5);
        int folders = 0, vectors = 0;
        for (const Layer& layer : doc.layers) {
            folders += layer.isGroup;
            vectors += liveVector(layer).has_value();
        }
        QCOMPARE(folders, 1);
        QCOMPARE(vectors, 5);
        // The text came in as pixels, named by its id.
        QVERIFY(std::any_of(doc.layers.cbegin(), doc.layers.cend(), [](const Layer& l) { return l.name == QLatin1String("Label") && !l.image.isNull(); }));
        // The gradient keeps its colors; the clip became a vector mask.
        const Layer* gradientRect = nullptr;
        for (const Layer& layer : doc.layers)
            if (auto object = liveVector(layer); object && !object->style.fills.isEmpty() && object->style.fills.first().kind == PaintKind::Linear) gradientRect = &layer;
        QVERIFY(gradientRect);
        QCOMPARE(liveVector(*gradientRect)->style.strokes.first().width, 4.0); // Half, as the view box is twice the size.
        QVERIFY(std::any_of(doc.layers.cbegin(), doc.layers.cend(), [](const Layer& l) { return vectorMask(l).has_value(); }));
        // Drawn, it matches Qt's own rendering of the file.
        QSvgRenderer renderer(svg);
        QImage reference(200, 100, QImage::Format_ARGB32_Premultiplied);
        reference.fill(Qt::transparent);
        QPainter painter(&reference);
        renderer.render(&painter);
        painter.end();
        const QImage flat = flattenDocument(doc).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        for (QPoint p : {QPoint(15, 25), QPoint(85, 25), QPoint(5, 25), QPoint(125, 70), QPoint(104, 54), QPoint(155, 25), QPoint(170, 25), QPoint(190, 90)}) {
            const QColor a = flat.pixelColor(p), b = reference.pixelColor(p);
            QVERIFY2(std::abs(a.red() - b.red()) < 30 && std::abs(a.green() - b.green()) < 30 && std::abs(a.blue() - b.blue()) < 30,
                     qPrintable(QStringLiteral("%1,%2: %3 vs %4").arg(p.x()).arg(p.y()).arg(a.name(), b.name())));
        }
        // Round trip: exported again, it opens with the same paths.
        const SvgImport::Result again = SvgImport::read(VectorExport::svg(doc), QStringLiteral("Again"));
        QVERIFY(again.error.isEmpty());
        QCOMPARE(again.paths, 5);
    }

    void svgPathDataReadsEveryCommand() {
        const QByteArray svg = testFile(QStringLiteral("vector-path-data.svg"));
        const SvgImport::Result read = SvgImport::read(svg, QStringLiteral("D"));
        QVERIFY(read.error.isEmpty());
        QCOMPARE(read.paths, 1);
        const VectorPath path = documentPath(read.document.layers.first());
        QCOMPARE(path.contours.size(), 2);
        QVERIFY(path.contours[0].closed);
        QCOMPARE(path.contours[0].nodes.size(), 4);
        QVERIFY(!path.contours[1].closed);
        QVERIFY(QLineF(path.contours[1].nodes.last().point, QPointF(90, 10)).length() < 0.5);
    }
};

QTEST_MAIN(VectorTests)
#include "VectorTests.moc"
