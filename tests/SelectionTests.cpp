// Selections: the Marquee and Lasso, Select menu commands, moving and resizing the outline, and edits limited to it.

#include "document/EditorSession.h"
#include "document/Flatten.h"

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
