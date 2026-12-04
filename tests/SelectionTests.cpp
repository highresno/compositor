// Selections: the Marquee and Lasso, Select menu commands, moving and resizing the outline, and edits limited to it.

#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "document/MagicWand.h"

#include <QPainter>
#include <QtTest>

using namespace pe;

namespace {

QUuid addPixels(EditorSession& session, const QRectF& rect, QColor color) {
    session.addBlankLayer();
    const QUuid id = session.activeLayer()->id;
    session.edit("Paint", [&](Document& doc) {
        Layer* layer = doc.layer(id);
        layer->image = QImage(int(rect.width()), int(rect.height()), QImage::Format_ARGB32_Premultiplied);
        layer->image.fill(color);
        layer->transform.origin = rect.topLeft();
        layer->transform.size = rect.size();
    });
    return id;
}

QRgb shown(const EditorSession& session, int x, int y) { return flattenDocument(session.displayDocument()).pixel(x, y); }

void marquee(EditorSession& session, QPointF from, QPointF to, SelectionMode mode = SelectionMode::Replace,
             OutlineKind kind = OutlineKind::Rectangle) {
    session.beginLasso(from, mode, kind);
    session.dragMarquee(to, false, false);
    session.finishLasso();
}

QRectF selectedBox(const EditorSession& session) { return session.selection()->path.boundingRect(); }

} // namespace

class SelectionTests : public QObject {
    Q_OBJECT
private slots:
    void dragBoxSnapsSquaresAndCenters() {
        QCOMPARE(dragBox(QPointF(10, 10), QPointF(20.4, 4.6), false, false), QRectF(10, 5, 10, 5));
        QCOMPARE(dragBox(QPointF(10, 10), QPointF(20, 14), true, false), QRectF(10, 10, 10, 10));
        QCOMPARE(dragBox(QPointF(10, 10), QPointF(14, 13), false, true), QRectF(6, 7, 8, 6));
    }

    void rectangularMarqueeSelectsAndClipsToCanvas() {
        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        marquee(session, QPointF(20.3, 10.2), QPointF(150, 30.6));
        QCOMPARE(session.history().undoLabel(), QString("Rectangular Marquee"));
        QCOMPARE(selectedBox(session), QRectF(20, 10, 80, 21));
        session.undo();
        QVERIFY(!session.selection());
        session.redo();
        QVERIFY(session.selection());
    }

    void clickWithoutDragDeselects() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        session.selectAll();
        QCOMPARE(session.history().undoLabel(), QString("Select All"));
        marquee(session, QPointF(5, 5), QPointF(5, 5));
        QVERIFY(!session.selection());
        QCOMPARE(session.history().undoLabel(), QString("Deselect"));
        // Subtracting with nothing selected changes nothing.
        marquee(session, QPointF(5, 5), QPointF(50, 50), SelectionMode::Subtract);
        QVERIFY(!session.selection());
    }

    void addSubtractAndInverse() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        marquee(session, QPointF(0, 0), QPointF(50, 50));
        marquee(session, QPointF(50, 0), QPointF(100, 50), SelectionMode::Add);
        QCOMPARE(selectedBox(session), QRectF(0, 0, 100, 50));
        marquee(session, QPointF(25, 0), QPointF(75, 50), SelectionMode::Subtract);
        QVERIFY(!session.canMoveSelection(QPointF(50, 25)));
        QVERIFY(session.canMoveSelection(QPointF(10, 25)));
        session.invertSelection();
        QCOMPARE(session.history().undoLabel(), QString("Inverse"));
        QVERIFY(session.canMoveSelection(QPointF(50, 25)));
        QVERIFY(session.canMoveSelection(QPointF(50, 75)));
        QVERIFY(!session.canMoveSelection(QPointF(10, 25)));
        // The inverse of everything is no selection.
        session.selectAll();
        session.invertSelection();
        QVERIFY(!session.selection());
    }

    void ellipseAndLassoOutlines() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        marquee(session, QPointF(0, 0), QPointF(100, 100), SelectionMode::Replace, OutlineKind::Ellipse);
        QCOMPARE(session.history().undoLabel(), QString("Elliptical Marquee"));
        QVERIFY(session.canMoveSelection(QPointF(50, 50)));
        QVERIFY(!session.canMoveSelection(QPointF(3, 3)));
        session.beginLasso(QPointF(10, 10), SelectionMode::Replace, OutlineKind::Freehand);
        session.extendLasso(QPointF(10.1, 10.1)); // Too close: skipped.
        QCOMPARE(session.lassoDraft()->points.size(), 1);
        session.extendLasso(QPointF(90, 10));
        session.extendLasso(QPointF(50, 90));
        session.finishLasso();
        QCOMPARE(session.history().undoLabel(), QString("Lasso"));
        QVERIFY(session.canMoveSelection(QPointF(50, 30)));
        QVERIFY(!session.canMoveSelection(QPointF(15, 80)));
        session.beginLasso(QPointF(10, 10), SelectionMode::Replace, OutlineKind::Polygonal);
        session.extendLasso(QPointF(50, 10));
        session.removeLastLassoPoint();
        QCOMPARE(session.lassoDraft()->points.size(), 1);
        session.cancelLasso();
        QVERIFY(!session.lassoDraft());
    }

    void moveAndNudgeTheOutline() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        marquee(session, QPointF(10, 10), QPointF(30, 30));
        QVERIFY(session.beginSelectionMove());
        session.moveSelection(QPointF(5.4, 80.2));
        session.moveSelection(QPointF(5.6, 90.4));
        session.endSelectionMove();
        QCOMPARE(session.history().undoLabel(), QString("Move Selection"));
        // Not re-clipped: it can leave the canvas and come back intact.
        QCOMPARE(selectedBox(session), QRectF(16, 100, 20, 20));
        session.undo();
        QCOMPARE(selectedBox(session), QRectF(10, 10, 20, 20));
        session.nudgeSelection(10, 0);
        QCOMPARE(selectedBox(session), QRectF(20, 10, 20, 20));
    }

    void expandContractAndFeather() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        marquee(session, QPointF(20, 20), QPointF(40, 40));
        session.expandSelection(5);
        QCOMPARE(session.history().undoLabel(), QString("Expand Selection"));
        QCOMPARE(selectedBox(session), QRectF(15, 15, 30, 30));
        // Corners stay sharp.
        QVERIFY(session.canMoveSelection(QPointF(15.5, 15.5)));
        session.contractSelection(10);
        QCOMPARE(selectedBox(session), QRectF(25, 25, 10, 10));
        session.contractSelection(20);
        QVERIFY(session.selection());
        QVERIFY(session.selection()->isEmpty());
        QVERIFY(!session.canModifySelection());
        session.undo();
        session.featherSelection(4);
        session.featherSelection(300);
        QCOMPARE(session.selection()->feather, 250.0);
        // Expanding is cut to the canvas.
        session.selectAll();
        session.expandSelection(10);
        QCOMPARE(selectedBox(session), QRectF(0, 0, 100, 100));
    }

    void featheredCoverageFadesAcrossTheEdge() {
        Selection selection;
        selection.path.addRect(QRectF(20, 0, 40, 40));
        selection.feather = 8;
        const QImage coverage = selectionCoverage(selection, QRect(0, 0, 80, 40));
        const auto at = [&](int x) { return int(coverage.constScanLine(20)[x]); };
        QVERIFY(at(40) > 250);
        QVERIFY(at(20) > 100 && at(20) < 155);
        QVERIFY(at(10) < 15);
        QVERIFY(at(15) > at(10));
    }

    void brushPaintsOnlyInside() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        addPixels(session, QRectF(0, 0, 100, 100), Qt::transparent);
        marquee(session, QPointF(0, 0), QPointF(50, 100));
        BrushSettings settings = session.brushSettings();
        settings.diameter = 20;
        session.setBrushSettings(settings);
        QVERIFY(session.beginBrushStroke(QPointF(10, 50)));
        session.continueBrushStroke(QPointF(90, 50));
        session.endBrushStroke();
        QCOMPARE(shown(session, 25, 50), qRgb(0, 0, 0));
        QCOMPARE(shown(session, 75, 50), qRgb(255, 255, 255));
    }

    void emptySelectionRefusesPaint() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        addPixels(session, QRectF(0, 0, 100, 100), Qt::red);
        marquee(session, QPointF(20, 20), QPointF(30, 30));
        session.contractSelection(10);
        QVERIFY(!session.canPaint());
        QVERIFY(session.paintRefusal().startsWith("Nothing is selected"));
        QVERIFY(!session.beginBrushStroke(QPointF(25, 25)));
    }

    void clearAndInvertInsideTheSelection() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        addPixels(session, QRectF(0, 0, 100, 100), Qt::red);
        marquee(session, QPointF(0, 0), QPointF(50, 100));
        session.clearSelectedPixels();
        QCOMPARE(session.history().undoLabel(), QString("Clear"));
        QCOMPARE(shown(session, 25, 50), qRgb(255, 255, 255));
        QCOMPARE(shown(session, 75, 50), qRgb(255, 0, 0));
        session.undo();
        session.invertPixels();
        QCOMPARE(shown(session, 25, 50), qRgb(0, 255, 255));
        QCOMPARE(shown(session, 75, 50), qRgb(255, 0, 0));
    }

    void movingAndDuplicatingSelectedPixels() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(10, 10, 20, 20), Qt::red);
        marquee(session, QPointF(10, 10), QPointF(30, 30));
        QVERIFY(session.canMovePixels());
        QVERIFY(session.beginPixelMove());
        session.movePixels(QPointF(40.4, 0));
        // Shown floating where they're dragged, with the outline, before anything is committed.
        QCOMPARE(shown(session, 55, 20), qRgb(255, 0, 0));
        QCOMPARE(shown(session, 20, 20), qRgb(255, 255, 255));
        QCOMPARE(session.displayedSelection()->path.boundingRect(), QRectF(50, 10, 20, 20));
        QCOMPARE(selectedBox(session), QRectF(10, 10, 20, 20));
        session.finishPixelMove();
        QCOMPARE(session.history().undoLabel(), QString("Move Pixels"));
        QCOMPARE(flattenDocument(*session.document()).pixel(55, 20), qRgb(255, 0, 0));
        QCOMPARE(flattenDocument(*session.document()).pixel(20, 20), qRgb(255, 255, 255));
        QCOMPARE(selectedBox(session), QRectF(50, 10, 20, 20));
        QCOMPARE(session.document()->layer(id)->transform.origin, QPointF(50, 10));
        // Duplicating leaves the original where it was.
        QVERIFY(session.beginPixelMove(true));
        session.movePixels(QPointF(0, 40));
        session.finishPixelMove();
        QCOMPARE(session.history().undoLabel(), QString("Duplicate Pixels"));
        QCOMPARE(flattenDocument(*session.document()).pixel(55, 20), qRgb(255, 0, 0));
        QCOMPARE(flattenDocument(*session.document()).pixel(55, 60), qRgb(255, 0, 0));
        // Escape drops a move; a nudge is one step.
        QVERIFY(session.beginPixelMove());
        session.movePixels(QPointF(-30, 0));
        session.cancelPixelMove();
        QCOMPARE(shown(session, 55, 60), qRgb(255, 0, 0));
        session.nudgePixels(-10, 0);
        QCOMPARE(session.history().undoLabel(), QString("Move Pixels"));
        QCOMPARE(flattenDocument(*session.document()).pixel(45, 60), qRgb(255, 0, 0));
        QCOMPARE(flattenDocument(*session.document()).pixel(65, 60), qRgb(255, 255, 255));
        session.undo();
        QCOMPARE(flattenDocument(*session.document()).pixel(65, 60), qRgb(255, 0, 0));
        // Nothing to move without a selection.
        session.deselect();
        QVERIFY(!session.canMovePixels());
    }

    void transformingTheSelectedPixels() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(10, 10, 40, 20), Qt::red);
        marquee(session, QPointF(10, 10), QPointF(30, 30));
        QVERIFY(session.canTransformSelection());
        const int steps = session.history().position();
        session.transformCommand();
        // Floating on a layer of its own above the source, the source cleared under it, nothing recorded yet.
        QVERIFY(session.transformEdit() && session.transformEdit()->floating);
        QCOMPARE(session.document()->layers.size(), 3);
        QCOMPARE(session.activeLayer()->name, QString("Floating Selection"));
        QCOMPARE(session.history().position(), steps);
        // Moved past the right edge of the canvas and made twice as tall: Apply merges it into the layer, which grows.
        LayerTransform draft = session.transformEdit()->draft;
        draft.origin = QPointF(85, 10);
        draft.size = QSizeF(20, 40);
        session.previewTransform(draft);
        session.commitTransform();
        QCOMPARE(session.history().undoLabel(), QString("Transform Selection"));
        QCOMPARE(session.history().position(), steps + 1);
        QCOMPARE(session.document()->layers.size(), 2);
        QCOMPARE(session.document()->activeLayerID, id);
        const QImage flat = flattenDocument(*session.document());
        QCOMPARE(flat.pixel(20, 20), qRgb(255, 255, 255));
        QCOMPARE(flat.pixel(40, 20), qRgb(255, 0, 0));
        QCOMPARE(flat.pixel(90, 45), qRgb(255, 0, 0));
        const Layer* layer = session.document()->layer(id);
        QCOMPARE(layer->transform.origin, QPointF(30, 10));
        QCOMPARE(layer->transform.size, QSizeF(75, 40));
        QCOMPARE(selectedBox(session), QRectF(85, 10, 20, 40));
        session.undo();
        QCOMPARE(flattenDocument(*session.document()).pixel(20, 20), qRgb(255, 0, 0));
        QCOMPARE(selectedBox(session), QRectF(10, 10, 20, 20));
        // Escape puts everything back as it was, with no step.
        session.transformCommand();
        draft = session.transformEdit()->draft;
        draft.origin += QPointF(30, 30);
        session.previewTransform(draft);
        session.cancelTransform();
        QCOMPARE(session.history().position(), steps);
        QCOMPARE(session.document()->layers.size(), 2);
        QCOMPARE(session.document()->activeLayerID, id);
        QCOMPARE(flattenDocument(*session.document()).pixel(20, 20), qRgb(255, 0, 0));
        // Without a selection, Ctrl+T transforms the layer.
        session.deselect();
        QVERIFY(!session.canTransformSelection());
        session.transformCommand();
        QVERIFY(session.transformEdit() && !session.transformEdit()->floating);
        session.cancelTransform();
    }

    void magicWandMatchesTheClickedColor() {
        // Two red squares on a blue field, and a dark red one: contiguous takes the clicked square only, Tolerance
        // reaches the dark one, and Contiguous off takes both reds.
        QImage image(60, 40, QImage::Format_ARGB32_Premultiplied);
        image.fill(QColor(20, 40, 200));
        QPainter painter(&image);
        painter.fillRect(QRect(5, 5, 10, 10), QColor(220, 30, 30));
        painter.fillRect(QRect(30, 5, 10, 10), QColor(220, 30, 30));
        painter.fillRect(QRect(45, 25, 10, 10), QColor(180, 30, 30));
        painter.end();
        WandSettings settings;
        TracedOutline traced = MagicWand::select(image, QPoint(8, 8), settings);
        QVERIFY(traced.error.isEmpty());
        QCOMPARE(traced.path.boundingRect(), QRectF(5, 5, 10, 10));
        settings.contiguous = false;
        traced = MagicWand::select(image, QPoint(8, 8), settings);
        QCOMPARE(traced.path.boundingRect(), QRectF(5, 5, 35, 10));
        settings.tolerance = 60;
        traced = MagicWand::select(image, QPoint(8, 8), settings);
        QCOMPARE(traced.path.boundingRect(), QRectF(5, 5, 50, 30));
        QVERIFY(!traced.path.contains(QPointF(20, 20)));
        // A ring: its hole stays out of the selection.
        QImage ring(30, 30, QImage::Format_ARGB32_Premultiplied);
        ring.fill(Qt::white);
        QPainter rp(&ring);
        rp.fillRect(QRect(5, 5, 20, 20), Qt::black);
        rp.fillRect(QRect(10, 10, 10, 10), Qt::white);
        rp.end();
        traced = MagicWand::select(ring, QPoint(6, 6), WandSettings{});
        QVERIFY(traced.path.contains(QPointF(7, 7)));
        QVERIFY(!traced.path.contains(QPointF(15, 15)));
        // Sample Size averages the pixels around the click.
        QImage noisy(9, 9, QImage::Format_ARGB32_Premultiplied);
        noisy.fill(QColor(100, 100, 100));
        noisy.setPixelColor(4, 4, QColor(200, 200, 200));
        WandSettings averaged;
        averaged.tolerance = 10;
        QCOMPARE(MagicWand::select(noisy, QPoint(3, 3), averaged).path.boundingRect(), QRectF(0, 0, 9, 9));
        // Averaged with the bright pixel beside it, the color to match is too light for the click's own pixel.
        averaged.sampleSize = WandSampleSize::ThreeByThree;
        QVERIFY(MagicWand::select(noisy, QPoint(3, 3), averaged).path.isEmpty());
    }

    void magicWandOnTheSession() {
        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        addPixels(session, QRectF(20, 20, 30, 20), Qt::red);
        // This Layer reads the red layer alone: clicking its clear surroundings takes everything but the box.
        session.magicWand(QPointF(25, 25), SelectionMode::Replace);
        QCOMPARE(session.history().undoLabel(), QString("Magic Wand"));
        QCOMPARE(selectedBox(session), QRectF(20, 20, 30, 20));
        session.magicWand(QPointF(5, 5), SelectionMode::Add);
        QCOMPARE(selectedBox(session), QRectF(0, 0, 100, 80));
        // All Layers reads the white background too.
        session.wandSettings.sample = SampleLayers::All;
        session.magicWand(QPointF(5, 5), SelectionMode::Replace);
        QVERIFY(session.selection()->path.contains(QPointF(5, 5)));
        QVERIFY(!session.selection()->path.contains(QPointF(30, 30)));
        session.magicWand(QPointF(30, 30), SelectionMode::Subtract);
        QVERIFY(!session.selection()->path.contains(QPointF(30, 30)));
        // Off the canvas, nothing happens.
        const auto before = session.selection();
        session.magicWand(QPointF(-5, 5), SelectionMode::Replace);
        QCOMPARE(session.selection(), before);
    }

    void objectSelectionTakesTheClickedObject() {
        EditorSession session;
        session.newDocument(120, 80, 72, QColor(Qt::white));
        // Two cut-out figures on one clear layer: without a model, the layer's transparency is what's found, and the
        // click picks the one under it.
        const QUuid id = addPixels(session, QRectF(0, 0, 120, 80), Qt::transparent);
        session.edit("Figures", [&](Document& doc) {
            QPainter painter(&doc.layer(id)->image);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(200, 120, 60));
            painter.drawEllipse(QPointF(30, 40), 18, 24);
            painter.setBrush(QColor(60, 120, 200));
            painter.drawRect(QRectF(75, 20, 30, 40));
        });
        session.setWandMode(WandMode::Object);
        session.objectSelectionSettings.sample = SampleLayers::Current;
        QSignalSpy done(&session, &EditorSession::objectSelected);
        session.selectObject(QPointF(30, 40), SelectionMode::Replace);
        QVERIFY(session.isSelectingObject());
        QVERIFY(done.wait(10000));
        QCOMPARE(session.history().undoLabel(), QString("Object Selection"));
        const QRectF box = selectedBox(session);
        QVERIFY2(std::abs(box.left() - 12) <= 2 && std::abs(box.right() - 48) <= 2 && std::abs(box.top() - 16) <= 2,
                 qPrintable(QString("%1 %2 %3 %4").arg(box.left()).arg(box.top()).arg(box.right()).arg(box.bottom())));
        QVERIFY(!session.selection()->path.contains(QPointF(90, 40)));
        // Edge grows it outward; Add takes the other figure too.
        session.objectSelectionSettings.edgeOffset = -4;
        session.selectObject(QPointF(90, 40), SelectionMode::Add);
        QVERIFY(done.wait(10000));
        QVERIFY(session.selection()->path.contains(QPointF(90, 40)));
        QVERIFY(session.selection()->path.contains(QPointF(73, 40)));
        // On the background: nothing there, so New deselects.
        session.selectObject(QPointF(60, 5), SelectionMode::Replace);
        QVERIFY(done.wait(10000));
        QVERIFY(!session.selection().has_value());
    }

    void objectOutlinesAreSmoothed() {
        QImage mask(40, 40, QImage::Format_Grayscale8);
        mask.fill(0);
        QPainter painter(&mask);
        painter.setBrush(Qt::white);
        painter.setPen(Qt::NoPen);
        painter.drawEllipse(QPointF(20, 20), 12, 12);
        painter.end();
        const QPainterPath traced = MagicWand::outline(mask).path;
        const QPainterPath smooth = ObjectSelection::smoothed(traced);
        QVERIFY(!smooth.isEmpty());
        QVERIFY(smooth.contains(QPointF(20, 20)));
        QVERIFY(std::abs(smooth.boundingRect().width() - traced.boundingRect().width()) < 3);
        // No stair steps left: many more corners, none of them on whole pixels only.
        QVERIFY(smooth.elementCount() > traced.elementCount());
    }

    void maskFromSelectionAndClearOnMask() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(0, 0, 100, 100), Qt::red);
        marquee(session, QPointF(0, 0), QPointF(50, 100));
        session.addLayerMask(true);
        QCOMPARE(session.history().undoLabel(), QString("Reveal Selection"));
        QVERIFY(!session.selection());
        QVERIFY(session.isMaskSelected());
        QCOMPARE(session.document()->layer(id)->mask->pixels.size(), QSize(100, 100));
        QCOMPARE(shown(session, 25, 50), qRgb(255, 0, 0));
        QCOMPARE(shown(session, 75, 50), qRgb(255, 255, 255));
        // Delete on a mask fills the selection with the background color: white reveals.
        marquee(session, QPointF(50, 0), QPointF(100, 50));
        session.clearSelectedPixels();
        QCOMPARE(session.history().undoLabel(), QString("Fill Mask"));
        QCOMPARE(shown(session, 75, 25), qRgb(255, 0, 0));
        QCOMPARE(shown(session, 75, 75), qRgb(255, 255, 255));
        // Back to before Reveal Selection: the selection returns with the undo.
        session.undo();
        session.undo();
        session.undo();
        QVERIFY(session.selection());
        QVERIFY(!session.document()->layer(id)->mask);
        session.addLayerMask(false);
        QCOMPARE(session.history().undoLabel(), QString("Hide Selection"));
        QCOMPARE(shown(session, 25, 50), qRgb(255, 255, 255));
        QCOMPARE(shown(session, 75, 50), qRgb(255, 0, 0));
    }
};

QTEST_GUILESS_MAIN(SelectionTests)
#include "SelectionTests.moc"
