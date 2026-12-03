// The Shape tool: drawing, the manifest's shape record, live editing, and redrawing when scaled.

#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "document/ProjectStore.h"
#include "document/Shape.h"

#include <QPainter>
#include <QTemporaryDir>
#include <QtTest>

using namespace pe;

class ShapeTests : public QObject {
    Q_OBJECT
private slots:
    void shapesDrawInTheirBox() {
        ShapeStyle style;
        style.color = QColor(255, 0, 0);
        const QImage rect = shapeImage(style, QSize(20, 10));
        QCOMPARE(rect.pixel(0, 0), qRgba(255, 0, 0, 255));
        style.kind = ShapeKind::Ellipse;
        const QImage ellipse = shapeImage(style, QSize(20, 20));
        QCOMPARE(qAlpha(ellipse.pixel(0, 0)), 0);
        QCOMPARE(qAlpha(ellipse.pixel(10, 10)), 255);
        // A rounded corner leaves the corner empty; a stroke sits inside the edge.
        style.kind = ShapeKind::Rectangle;
        style.cornerRadius = 8;
        style.setStroke(3, QColor(0, 0, 255));
        const QImage rounded = shapeImage(style, QSize(40, 40));
        QCOMPARE(qAlpha(rounded.pixel(0, 0)), 0);
        QCOMPARE(rounded.pixel(20, 1), qRgba(0, 0, 255, 255));
        QCOMPARE(rounded.pixel(20, 20), qRgba(255, 0, 0, 255));
        style.smoothing = true;
        QVERIFY(qAlpha(shapeImage(style, QSize(40, 40)).pixel(1, 1)) < qAlpha(rounded.pixel(1, 1)) + 1);
    }

    void linesDashAndCap() {
        ShapeStyle style;
        style.kind = ShapeKind::Line;
        style.lineWidth = 4;
        style.start = QPointF(0.1, 0.5);
        style.end = QPointF(0.9, 0.5);
        style.lineCap = ShapeLineCap::Square;
        const QImage solid = shapeImage(style, QSize(100, 10));
        QCOMPARE(qAlpha(solid.pixel(50, 5)), 255);
        QCOMPARE(qAlpha(solid.pixel(50, 0)), 0);
        style.lineStyle = ShapeLineStyle::Dashed;
        const QImage dashed = shapeImage(style, QSize(100, 10));
        int gaps = 0;
        for (int x = 10; x < 90; ++x)
            if (qAlpha(dashed.pixel(x, 5)) == 0) ++gaps;
        QVERIFY(gaps > 10);
        QCOMPARE(lineGridShift(1), 0.5);
        QCOMPARE(lineGridShift(4), 0.0);
        QCOMPARE(lineCapReach(ShapeLineCap::Round, QPointF(0, 0), QPointF(10, 10), 4), 2.0);
        QVERIFY(lineCapReach(ShapeLineCap::Square, QPointF(0, 0), QPointF(10, 10), 4) > 2);
    }

    void styleRoundTripsThroughTheManifestRecord() {
        ShapeStyle style;
        style.kind = ShapeKind::Line;
        style.color = QColor(10, 20, 30);
        style.lineWidth = 6;
        style.start = QPointF(0, 0.25);
        style.end = QPointF(1, 0.75);
        style.lineStyle = ShapeLineStyle::LongDash;
        style.lineCap = ShapeLineCap::Square;
        const QJsonObject json = style.toJson();
        QCOMPARE(json.value("kind").toString(), QStringLiteral("Line"));
        QCOMPARE(json.value("lineStyle").toString(), QStringLiteral("Long Dash"));
        QCOMPARE(json.value("start").toArray().size(), 2);
        const auto back = ShapeStyle::fromJson(json);
        QVERIFY(back.has_value());
        QCOMPARE(*back, style);
        ShapeStyle rect;
        rect.setStroke(5, QColor(255, 255, 0));
        const QJsonObject r = rect.toJson();
        QCOMPARE(r.value("strokeWidth").toDouble(), 5.0);
        QVERIFY(!r.contains("lineCap"));
        QCOMPARE(*ShapeStyle::fromJson(r), rect);
        QVERIFY(!ShapeStyle::fromJson(QJsonObject{{"kind", "Star"}}));
    }

    void dragDrawsANewShapeLayer() {
        EditorSession session;
        session.newDocument(200, 100, 72, QColor(Qt::white));
        session.setPaletteColor(QColor(0, 128, 0), false);
        session.beginShape(QPointF(20, 10));
        session.dragShape(QPointF(80, 30), false, false);
        QCOMPARE(session.shapeDraft()->rect, QRectF(20, 10, 60, 20));
        session.dragShape(QPointF(80, 30), true, false); // Shift squares it.
        QCOMPARE(session.shapeDraft()->rect, QRectF(20, 10, 60, 60));
        session.dragShape(QPointF(30, 20), false, true); // Alt from the center.
        QCOMPARE(session.shapeDraft()->rect, QRectF(10, 0, 20, 20));
        session.dragShape(QPointF(80, 30), false, false);
        session.finishShape();
        QVERIFY(!session.shapeDraft());
        const Layer* layer = session.activeLayer();
        QCOMPARE(layer->name, QStringLiteral("Rectangle 1"));
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Rectangle"));
        QVERIFY(liveShape(*layer).has_value());
        QCOMPARE(layer->transform.origin, QPointF(20, 10));
        QCOMPARE(flattenDocument(*session.document()).pixel(50, 20), qRgb(0, 128, 0));
        // One undo takes it away.
        session.undo();
        QCOMPARE(session.document()->layers.size(), qsizetype(1));
        session.redo();
        // A click without a drag makes nothing.
        session.beginShape(QPointF(5, 5));
        session.finishShape();
        QCOMPARE(session.document()->layers.size(), qsizetype(2));
        // A second one is numbered on.
        session.beginShape(QPointF(100, 10));
        session.dragShape(QPointF(120, 30), false, false);
        session.finishShape();
        QCOMPARE(session.activeLayer()->name, QStringLiteral("Rectangle 2"));
    }

    void linesKeepTheirEnds() {
        EditorSession session;
        session.newDocument(200, 100, 72, std::nullopt);
        session.setShapeKind(ShapeKind::Line);
        session.beginShape(QPointF(10, 50));
        session.dragShape(QPointF(110, 53), true, false); // Shift snaps flat.
        QCOMPARE(*session.shapeDraft()->end, QPointF(110, 50));
        session.finishShape();
        const Layer* layer = session.activeLayer();
        QCOMPARE(layer->name, QStringLiteral("Line 1"));
        const auto style = liveShape(*layer);
        QVERIFY(style && style->kind == ShapeKind::Line);
        // Square caps (the next line's default) reach half the width past each end.
        QCOMPARE(layer->transform.origin, QPointF(8, 48));
        QCOMPARE(layer->transform.size, QSizeF(104, 4));
        const QImage flat = flattenDocument(*session.document());
        QCOMPARE(qAlpha(flat.pixel(60, 49)), 255);
        QCOMPARE(qAlpha(flat.pixel(60, 46)), 0);
        // The bar redraws it thicker around the same ends.
        session.setDisplayedLineWidth(10);
        QCOMPARE(session.activeLayer()->transform.size, QSizeF(110, 10));
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Shape Style"));
        QCOMPARE(liveShape(*session.activeLayer())->lineWidth.value_or(0), 10.0);
    }

    void theBarEditsTheSelectedShape() {
        EditorSession session;
        session.newDocument(200, 100, 72, std::nullopt);
        session.beginShape(QPointF(0, 0));
        session.dragShape(QPointF(100, 60), false, false);
        session.finishShape();
        QVERIFY(session.editingShapeLayer());
        session.setDisplayedCornerRadius(20);
        QCOMPARE(liveShape(*session.activeLayer())->cornerRadius, 20.0);
        QCOMPARE(qAlpha(session.activeLayer()->image.pixel(1, 1)), 0);
        // A drag on a slider is one step.
        session.beginShapeStyleEdit();
        for (int width = 1; width <= 6; ++width) session.setDisplayedStrokeWidth(width);
        session.finishShapeStyleEdit();
        QCOMPARE(liveShape(*session.activeLayer())->strokeWidth, 6.0);
        session.undo();
        QCOMPARE(liveShape(*session.activeLayer())->strokeWidth, 0.0);
        // Painting over it makes it plain pixels.
        session.edit("Paint", [&](Document& doc) {
            QImage& image = doc.layer(doc.activeLayerID)->image;
            QPainter(&image).fillRect(0, 0, 5, 5, Qt::red);
        });
        QVERIFY(!liveShape(*session.activeLayer()));
        QVERIFY(!session.editingShapeLayer());
        // With nothing selected to edit, the bar sets the next shape.
        session.setDisplayedCornerRadius(7);
        QCOMPARE(session.shapeSettings().cornerRadius, 7.0);
    }

    void scalingRedrawsAndSavingKeepsTheShape() {
        EditorSession session;
        session.newDocument(300, 200, 72, std::nullopt);
        session.beginShape(QPointF(0, 0));
        session.dragShape(QPointF(100, 50), false, false);
        session.finishShape();
        session.setDisplayedCornerRadius(10);
        session.beginTransform();
        LayerTransform scaled = session.activeLayer()->transform;
        scaled.size = QSizeF(200, 100);
        session.previewTransform(scaled);
        session.commitTransform();
        const Layer* layer = session.activeLayer();
        QCOMPARE(layer->image.size(), QSize(200, 100));
        QVERIFY(liveShape(*layer).has_value());
        QCOMPARE(liveShape(*layer)->cornerRadius, 10.0); // Not stretched to 20.

        QTemporaryDir dir;
        const QString path = dir.filePath("Shapes.comp");
        QCOMPARE(ProjectStore::save(*session.document(), path), QString());
        const auto loaded = ProjectStore::load(path);
        QVERIFY(loaded.document.has_value());
        const Layer* back = loaded.document->layer(layer->id);
        QVERIFY(back && liveShape(*back).has_value());
        QCOMPARE(liveShape(*back)->cornerRadius, 10.0);
    }

    void shiftUStepsThroughTheKinds() {
        EditorSession session;
        QCOMPARE(session.shapeKind(), ShapeKind::Rectangle);
        session.toggleShapeKind();
        QCOMPARE(session.shapeKind(), ShapeKind::Ellipse);
        session.toggleShapeKind();
        QCOMPARE(session.shapeKind(), ShapeKind::Line);
        session.toggleShapeKind();
        QCOMPARE(session.shapeKind(), ShapeKind::Rectangle);
    }
};

QTEST_MAIN(ShapeTests)
#include "ShapeTests.moc"
