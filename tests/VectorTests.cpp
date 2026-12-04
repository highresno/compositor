// Vector geometry: curves fitted through points, path operations, expanded strokes, the knife.

#include "document/Vector.h"
#include "document/VectorGeometry.h"
#include "document/VectorExport.h"
#include "document/SvgImport.h"
#include "document/PdfImport.h"
#include "document/Flatten.h"
#include "document/Artboard.h"
#include "document/EditorSession.h"
#include "document/Swatches.h"
#include "document/Symbols.h"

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

    void variableWidthStrokes() {
        // Taper Both: nothing at the ends, the full width in the middle.
        QPainterPath line(QPointF(0, 50));
        line.lineTo(200, 50);
        VectorStroke stroke;
        stroke.width = 20;
        stroke.paint = VectorPaint::solid(QColor(0, 0, 0));
        stroke.profile = widthProfiles()[1].second;
        QCOMPARE(widthProfiles()[1].first, QStringLiteral("Taper Both"));
        QVERIFY(std::abs(stroke.widthAt(0.5) - 20) < 1e-6 && stroke.widthAt(0) < 1e-6);
        const QPainterPath outline = variableStrokeOutline(line, stroke);
        QVERIFY(outline.contains(QPointF(100, 58)));
        QVERIFY(!outline.contains(QPointF(10, 56)));
        QVERIFY(outline.contains(QPointF(10, 50.5)));
        // It is kept with the document.
        const VectorStroke back = VectorStroke::fromJson(stroke.toJson());
        QCOMPARE(back.profile, stroke.profile);
        QCOMPARE(back, stroke);
        // Exported as a filled outline, not an even stroke.
        Document doc = exportDocument();
        doc.layers.removeAt(1);
        VectorStyle style;
        style.strokes.append(stroke);
        Layer curve;
        curve.id = QUuid::createUuid();
        curve.name = QStringLiteral("Taper");
        VectorPath path;
        path.contours.append(VectorContour{{{{20, 50}, {20, 50}, {20, 50}}, {{180, 50}, {180, 50}, {180, 50}}}, false});
        QVERIFY(placeVector(curve, path, style));
        doc.layers.append(curve);
        const QImage flat = flattenDocument(doc).convertToFormat(QImage::Format_ARGB32);
        QVERIFY(qGray(flat.pixel(100, 57)) < 60);
        QVERIFY(qGray(flat.pixel(25, 57)) > 200);
        const QByteArray svg = VectorExport::svg(doc);
        QSvgRenderer renderer(svg);
        QVERIFY(renderer.isValid());
        QImage drawn(200, 100, QImage::Format_ARGB32);
        drawn.fill(Qt::white);
        QPainter painter(&drawn);
        renderer.render(&painter);
        painter.end();
        QVERIFY(qGray(drawn.pixel(100, 57)) < 60);
        QVERIFY(qGray(drawn.pixel(25, 57)) > 200);
        // Pen pressure draws its own profile with the Pencil.
        EditorSession session;
        session.newDocument(300, 200, 72, QColor(255, 255, 255));
        QList<QPointF> points;
        QList<double> pressures;
        for (int i = 0; i <= 40; ++i) {
            points.append(QPointF(20 + i * 6, 100));
            pressures.append(0.2 + 0.8 * std::sin(M_PI * i / 40));
        }
        session.addPencilPath(points, 1.5, pressures);
        const auto made = liveVector(session.document()->layers.last());
        QVERIFY(made && !made->style.strokes.isEmpty());
        QCOMPARE(made->style.strokes.last().profile.size(), 13);
        QVERIFY(made->style.strokes.last().widthAt(0.5) > 0.9 * made->style.strokes.last().width && made->style.strokes.last().widthAt(0) < 0.4 * made->style.strokes.last().width);
        // Even pressure leaves an even stroke.
        session.addPencilPath(points, 1.5, QList<double>(points.size(), 0.7));
        QVERIFY(liveVector(session.document()->layers.last())->style.strokes.last().profile.isEmpty());
    }

    void globalSwatchesFollowTheirPaths() {
        EditorSession session;
        session.newDocument(300, 200, 72, QColor(255, 255, 255));
        VectorStyle style;
        style.fills.append(VectorPaint::solid(QColor(10, 10, 10)));
        session.setPenStyle(style);
        const QUuid a = session.addVectorLayer(rectangle({10, 10, 50, 50}), style, QStringLiteral("A"));
        const QString red = session.addSwatch(QColor(220, 30, 30), true, QStringLiteral("Brand red"));
        const QString plain = session.addSwatch(QColor(30, 30, 220));
        QCOMPARE(session.documentSwatches().size(), 2);
        QCOMPARE(session.documentSwatches()[1].name, QStringLiteral("#1E1EDC"));
        session.selectLayers({a}, a);
        session.useSwatch(red, true);
        const QUuid b = session.addVectorLayer(rectangle({100, 10, 50, 50}), style, QStringLiteral("B"));
        session.selectLayers({b}, b);
        session.useSwatch(red, false);
        const QUuid c = session.addVectorLayer(rectangle({200, 10, 50, 50}), style, QStringLiteral("C"));
        session.selectLayers({c}, c);
        session.useSwatch(plain, true);
        QCOMPARE(swatchUses(*session.document(), red), 2);
        // Changing the global color repaints every path that uses it, in one step.
        session.setSwatchColor(red, QColor(20, 160, 60));
        const auto colorOf = [&](const QUuid& id, bool fill) {
            const auto object = liveVector(*session.document()->layer(id));
            return fill ? object->style.fills.last().color : object->style.strokes.last().paint.color;
        };
        QCOMPARE(colorOf(a, true), QColor(20, 160, 60));
        QCOMPARE(colorOf(b, false), QColor(20, 160, 60));
        QCOMPARE(colorOf(c, true), QColor(30, 30, 220));
        const QImage flat = flattenDocument(*session.document()).convertToFormat(QImage::Format_ARGB32);
        QCOMPARE(QColor(flat.pixel(35, 35)), QColor(20, 160, 60));
        session.undo();
        QCOMPARE(colorOf(a, true), QColor(220, 30, 30));
        session.redo();
        // A plain swatch doesn't tie paths to it.
        session.setSwatchColor(plain, QColor(0, 0, 0));
        QCOMPARE(colorOf(c, true), QColor(30, 30, 220));
        // Saved with the document and read back.
        Document copy = *session.document();
        QCOMPARE(swatches(copy), session.documentSwatches());
        QCOMPARE(VectorPaint::fromJson(liveVector(*copy.layer(a))->style.fills.last().toJson()).swatch, red);
        // No longer global, or deleted: paths keep their color and let go.
        session.setSwatchGlobal(red, false);
        QCOMPARE(swatchUses(*session.document(), red), 0);
        session.setSwatchColor(red, QColor(255, 255, 0));
        QCOMPARE(colorOf(a, true), QColor(20, 160, 60));
        session.removeSwatch(red);
        QCOMPARE(session.documentSwatches().size(), 1);
        // With no path selected, a swatch sets the foreground color.
        session.selectLayers({}, QUuid());
        session.useSwatch(plain, true);
        QCOMPARE(session.foregroundColor(), QColor(0, 0, 0));
    }

    void symbolInstancesStayAlike() {
        EditorSession session;
        session.newDocument(400, 200, 72, QColor(255, 255, 255));
        VectorStyle style;
        style.fills.append(VectorPaint::solid(QColor(200, 0, 0)));
        const QUuid dot = session.addVectorLayer(circle({40, 40}, 20), style, QStringLiteral("Dot"));
        session.selectLayers({dot}, dot);
        QVERIFY(session.canCreateSymbol());
        session.createSymbol();
        QCOMPARE(session.documentSymbols().size(), 1);
        const QString id = session.documentSymbols().first().id;
        const QUuid first = Symbols::instances(*session.document(), id).first();
        QCOMPARE(session.document()->layer(dot)->parentID, first);
        session.placeSymbol(id);
        session.placeSymbol(id);
        QList<QUuid> all = Symbols::instances(*session.document(), id);
        QCOMPARE(all.size(), 3);
        QCOMPARE(session.documentSymbols().first().count, 3);
        // Moving one whole instance moves only it.
        session.edit(QStringLiteral("Move"), [&](Document& doc) {
            QSet<QUuid> moving = doc.descendantIDs(all[2]);
            for (Layer& layer : doc.layers)
                if (moving.contains(layer.id)) translateLayer(layer, QPointF(200, 0));
        });
        const auto dotOf = [&](const QUuid& instance) {
            for (const Layer& layer : session.document()->layers)
                if (layer.parentID == instance) return layer;
            return Layer();
        };
        QCOMPARE(dotOf(all[0]).transform.origin, session.document()->layer(dot)->transform.origin);
        QVERIFY(std::abs(dotOf(all[1]).transform.origin.x() - dotOf(all[0]).transform.origin.x() - 20) < 0.01);
        QVERIFY(std::abs(dotOf(all[2]).transform.origin.x() - dotOf(all[0]).transform.origin.x() - 240) < 0.01);
        // Recoloring the dot in the second instance recolors all three, each where it sits.
        const QUuid second = dotOf(all[1]).id;
        session.selectLayers({second}, second);
        VectorStyle blue = session.displayedVectorStyle();
        blue.fills.last().color = QColor(0, 0, 200);
        session.setDisplayedVectorStyle(blue);
        all = Symbols::instances(*session.document(), id);
        for (const QUuid& instance : all) {
            const auto object = liveVector(dotOf(instance));
            QVERIFY(object);
            QCOMPARE(object->style.fills.last().color, QColor(0, 0, 200));
        }
        QVERIFY(std::abs(dotOf(all[2]).transform.origin.x() - dotOf(all[0]).transform.origin.x() - 240) < 0.01);
        const QImage flat = flattenDocument(*session.document()).convertToFormat(QImage::Format_ARGB32);
        QCOMPARE(QColor(flat.pixel(40, 40)), QColor(0, 0, 200));
        QVERIFY(qBlue(flat.pixel(280, 60)) > 180 && qRed(flat.pixel(280, 60)) < 30);
        // A layer added inside one instance appears in all.
        session.selectLayers({all[0]}, all[0]);
        session.edit(QStringLiteral("Add"), [&](Document& doc) {
            Layer extra;
            extra.id = QUuid::createUuid();
            extra.name = QStringLiteral("Square");
            extra.parentID = all[0];
            placeVector(extra, rectangle({10, 70, 20, 20}), style);
            doc.layers.insert(doc.indexOf(all[0]), extra);
        });
        for (const QUuid& instance : Symbols::instances(*session.document(), id))
            QCOMPARE(session.document()->childIndexes(instance).size(), 2);
        // One undo step takes it back from all of them.
        session.undo();
        for (const QUuid& instance : Symbols::instances(*session.document(), id))
            QCOMPARE(session.document()->childIndexes(instance).size(), 1);
        // Detached, an instance is a plain folder and stops following.
        session.selectLayers({all[2]}, all[2]);
        QVERIFY(session.canDetachSymbol());
        session.detachSymbol();
        QCOMPARE(Symbols::instances(*session.document(), id).size(), 2);
        session.renameSymbol(id, QStringLiteral("Badge"));
        QCOMPARE(session.documentSymbols().first().name, QStringLiteral("Badge"));
    }

    void artboardsClipMoveAndExport() {
        EditorSession session;
        session.newDocument(300, 200, 72, QColor(40, 40, 40));
        // A red square at (20,20) 60x60 that the artboard will hold, one poking out of where the artboard goes.
        session.edit("Shapes", [&](Document& doc) {
            Layer inside;
            inside.id = QUuid::createUuid();
            inside.name = "Inside";
            QVERIFY(placeVector(inside, rectangle({20, 20, 60, 60}), VectorStyle::filled(QColor(220, 20, 20))));
            doc.layers.append(inside);
            Layer across;
            across.id = QUuid::createUuid();
            across.name = "Across";
            QVERIFY(placeVector(across, rectangle({90, 30, 60, 30}), VectorStyle::filled(QColor(20, 20, 220))));
            doc.layers.append(across);
        });
        QVERIFY(session.addArtboard(QRectF(10, 10, 100, 80)));
        const Document* doc = &*session.document();
        const QList<const Layer*> boards = artboards(*doc);
        QCOMPARE(boards.size(), 1);
        const QUuid boardID = boards.first()->id;
        QCOMPARE(artboard(*boards.first())->rect, QRectF(10, 10, 100, 80));
        const auto named = [&](const QString& name) -> const Layer* {
            for (const Layer& layer : session.document()->layers)
                if (layer.name == name) return &layer;
            return nullptr;
        };
        QCOMPARE(named("Inside")->parentID, boardID);   // Wholly inside: moved in.
        QVERIFY(named("Across")->parentID.isNull());      // Only partly: stays out.
        QVERIFY(named("Background")->parentID.isNull());

        // Drawn: white background inside the frame, the dark canvas outside it, the square on top.
        QImage flat = flattenDocument(*session.document());
        QCOMPARE(QColor(flat.pixel(15, 85)), QColor(Qt::white));
        QCOMPARE(QColor(flat.pixel(5, 5)), QColor(40, 40, 40));
        QCOMPARE(QColor(flat.pixel(50, 50)), QColor(220, 20, 20));

        // Moving it carries the square along; resizing it doesn't.
        session.startArtboardDrag(boardID, QPointF(50, 50));
        session.dragArtboard(QPointF(150, 150));
        QCOMPARE(QColor(flattenDocument(session.displayDocument()).pixel(150, 150)), QColor(220, 20, 20));
        session.endArtboardDrag();
        QCOMPARE(artboard(*session.document()->layer(boardID))->rect, QRectF(110, 110, 100, 80));
        QCOMPARE(documentPath(*named("Inside")).bounds(), QRectF(120, 120, 60, 60));
        session.startArtboardDrag(boardID, QPointF(210, 150), Qt::RightEdge);
        session.dragArtboard(QPointF(170, 150));
        session.endArtboardDrag();
        QCOMPARE(artboard(*session.document()->layer(boardID))->rect, QRectF(110, 110, 60, 80));
        // Square now clipped at x = 170.
        flat = flattenDocument(*session.document());
        QCOMPARE(QColor(flat.pixel(165, 150)), QColor(220, 20, 20));
        QCOMPARE(QColor(flat.pixel(175, 150)), QColor(40, 40, 40));
        session.undo();
        session.undo();
        QCOMPARE(artboard(*session.document()->layer(boardID))->rect, QRectF(10, 10, 100, 80));

        // Its own document: the frame is the canvas, only what's in it.
        const auto alone = artboardDocument(*session.document(), boardID);
        QVERIFY(alone.has_value());
        QCOMPARE(alone->size(), QSize(100, 80));
        QCOMPARE(alone->layers.size(), 2);
        const QImage page = flattenDocument(*alone);
        QCOMPARE(QColor(page.pixel(2, 2)), QColor(Qt::white));
        QCOMPARE(QColor(page.pixel(40, 40)), QColor(220, 20, 20));
        // As SVG: the background and the square stay paths.
        const QByteArray svg = VectorExport::svg(*alone, alone->size());
        QVERIFY(!svg.contains("<image"));
        QCOMPARE(svg.count("<path"), 3); // Background, the square, and the frame's clip.
        QSvgRenderer renderer(svg);
        QImage drawn(100, 80, QImage::Format_ARGB32_Premultiplied);
        drawn.fill(Qt::transparent);
        QPainter p(&drawn);
        renderer.render(&p);
        p.end();
        QCOMPARE(QColor(drawn.pixel(2, 2)), QColor(Qt::white));
        QCOMPARE(QColor(drawn.pixel(40, 40)), QColor(220, 20, 20));

        // A second artboard goes beside the first; the canvas grows for it, and Fit Canvas trims to both.
        QVERIFY(session.addArtboard());
        QCOMPARE(artboards(*session.document()).size(), 2);
        const QRectF second = artboard(*artboards(*session.document()).last())->rect;
        QCOMPARE(second.size(), QSizeF(100, 80));
        QVERIFY(second.left() > 110);
        QVERIFY(session.fitCanvasToArtboards());
        QCOMPARE(session.document()->size(), QSize(int(second.right() - 10), 80));
        QCOMPARE(artboard(*session.document()->layer(boardID))->rect, QRectF(0, 0, 100, 80));
        QCOMPARE(documentPath(*named("Inside")).bounds(), QRectF(10, 10, 60, 60));
    }

    void pdfOpensAsPaths() {
        const PdfImport::Result read = PdfImport::read(testFile(QStringLiteral("vector-sample.pdf")), QStringLiteral("Sample"));
        QCOMPARE(read.error, QString());
        QCOMPARE(read.pages, 2);
        const Document& doc = read.document;
        QCOMPARE(doc.size(), QSize(640, 400));
        const auto named = [&](const QString& name) -> const Layer* {
            for (const Layer& layer : doc.layers)
                if (layer.name == name) return &layer;
            return nullptr;
        };
        // Each page an artboard; Illustrator-style layers as folders, the one turned off hidden.
        QCOMPARE(artboards(doc).size(), 2);
        QCOMPARE(artboard(*named("Page 2"))->rect, QRectF(440, 0, 200, 300));
        const Layer* shapes = named("Shapes");
        const Layer* hidden = named("Hidden things");
        QVERIFY(shapes && hidden && shapes->isGroup && hidden->isGroup);
        QVERIFY(shapes->visible && !hidden->visible);
        QCOMPARE(shapes->parentID, named("Page 1")->id);
        QVERIFY(read.paths >= 8);
        // The red rectangle and the dashed blue curve.
        QList<const Layer*> inShapes;
        for (const Layer& layer : doc.layers)
            if (layer.parentID == shapes->id) inShapes.append(&layer);
        QCOMPARE(inShapes.size(), 2);
        QCOMPARE(documentPath(*inShapes[0]).bounds(), QRectF(20, 330, 100, 50));
        QCOMPARE(liveVector(*inShapes[0])->style.fills.first().color, QColor(255, 0, 0));
        const auto curve = liveVector(*inShapes[1]);
        QVERIFY(curve->style.fills.isEmpty());
        QCOMPARE(curve->style.strokes.size(), 1);
        QCOMPARE(curve->style.strokes.first().width, 4.0);
        QCOMPARE(curve->style.strokes.first().cap, Qt::RoundCap);
        QCOMPARE(curve->style.strokes.first().dashes, QList<double>({1.5, 0.75}));
        // Fill and stroke at once (CMYK), a clip as a vector mask, a half-transparent fill.
        QList<const Layer*> inHidden;
        for (const Layer& layer : doc.layers)
            if (layer.parentID == hidden->id) inHidden.append(&layer);
        QCOMPARE(inHidden.size(), 3);
        const auto triangle = liveVector(*inHidden[0]);
        QCOMPARE(triangle->style.fills.first().color, QColor(0, 0, 0));
        QCOMPARE(triangle->style.strokes.first().paint.color, QColor(255, 0, 255));
        QVERIFY(vectorMask(*inHidden[1]).has_value());
        QCOMPARE(vectorMask(*inHidden[1])->bounds(), QRectF(40, 120, 80, 80));
        QCOMPARE(liveVector(*inHidden[2])->style.fills.first().opacity, 0.5);
        // A shading painted through a clip, and a shading pattern on page 2: gradients.
        bool linear = false, stitched = false;
        for (const Layer& layer : doc.layers)
            if (const auto object = liveVector(layer); object && !object->style.fills.isEmpty() && object->style.fills.first().kind == PaintKind::Linear) {
                const VectorPaint& paint = object->style.fills.first();
                if (paint.stops.first().second == QColor(Qt::white) && paint.stops.last().second == QColor(Qt::black)) {
                    linear = true;
                    QCOMPARE(documentPath(layer).bounds(), QRectF(300, 240, 60, 60));
                }
                if (paint.stops.size() >= 3 && paint.stops.first().second == QColor(255, 0, 0) && paint.stops.last().second == QColor(0, 0, 255)) {
                    stitched = true;
                    QCOMPARE(documentPath(layer).bounds(), QRectF(460, 40, 160, 60));
                }
            }
        QVERIFY(linear && stitched);
        // The inline image as pixels, placed by its matrix.
        const Layer* image = named("Image 1");
        QVERIFY(image);
        QCOMPARE(image->image.size(), QSize(2, 1));
        QVERIFY(std::abs(image->transform.origin.x() - 320) < 0.01 && std::abs(image->transform.origin.y() - 360) < 0.01);
        QCOMPARE(image->transform.size, QSizeF(40, 20));
        const QImage flat = flattenDocument(doc);
        QCOMPARE(QColor(flat.pixel(325, 370)), QColor(255, 0, 0));
        QCOMPARE(QColor(flat.pixel(70, 355)), QColor(255, 0, 0));
        // Text: noted, not read.
        QVERIFY(read.skipped.join(' ').contains("Text"));
    }

    void pdfExportsComeBackAsPaths() {
        const Document original = exportDocument();
        const QByteArray pdf = VectorExport::pdf(original, original.size(), std::nullopt);
        const PdfImport::Result read = PdfImport::read(pdf, QStringLiteral("Round trip"));
        QCOMPARE(read.error, QString());
        QVERIFY2(read.paths >= 1, qPrintable(read.skipped.join("; ")));
        QCOMPARE(read.document.size(), original.size());
        // The gradient rectangle and its stroke look as they did.
        const QImage before = flattenDocument(original), after = flattenDocument(read.document);
        for (QPoint p : {QPoint(30, 50), QPoint(100, 50), QPoint(170, 50), QPoint(20, 20), QPoint(100, 80)}) {
            const QColor a = before.pixelColor(p), b = after.pixelColor(p);
            QVERIFY2(std::abs(a.red() - b.red()) <= 24 && std::abs(a.green() - b.green()) <= 24 && std::abs(a.blue() - b.blue()) <= 24,
                     qPrintable(QStringLiteral("%1,%2: %3 vs %4").arg(p.x()).arg(p.y()).arg(a.name(), b.name())));
        }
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
