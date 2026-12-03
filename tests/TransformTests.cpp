// The Move tool's math and session actions: dragging, resizing, rotating, snapping, group transforms, duplicates.

#include "document/EditorSession.h"
#include "document/TransformMath.h"

#include <QtTest>

using namespace pe;
using namespace pe::TransformMath;

namespace {

LayerTransform box(double x, double y, double w, double h) {
    LayerTransform t;
    t.origin = QPointF(x, y);
    t.size = QSizeF(w, h);
    return t;
}

bool near(double a, double b) { return std::abs(a - b) < 1e-6; }

QUuid addPixels(EditorSession& session, const QString& name, const QRectF& rect) {
    session.addBlankLayer();
    const QUuid id = session.activeLayer()->id;
    session.edit("Paint", [&](Document& doc) {
        Layer* layer = doc.layer(id);
        layer->name = name;
        layer->image = QImage(int(rect.width()), int(rect.height()), QImage::Format_RGBA8888_Premultiplied);
        layer->image.fill(Qt::red);
        layer->transform = box(rect.x(), rect.y(), rect.width(), rect.height());
    });
    return id;
}

} // namespace

class TransformTests : public QObject {
    Q_OBJECT
private slots:
    void pointsAndContainment() {
        LayerTransform t = box(10, 20, 100, 50);
        QCOMPARE(point(t, QPointF(0, 0)), QPointF(10, 20));
        QCOMPARE(point(t, QPointF(1, 1)), QPointF(110, 70));
        QVERIFY(contains(t, QPointF(60, 45)));
        QVERIFY(!contains(t, QPointF(5, 45)));
        t.rotation = 90;
        const QPointF topLeft = point(t, QPointF(0, 0));
        QVERIFY(near(topLeft.x(), 85) && near(topLeft.y(), -5));
        QCOMPARE(bounds(t).toRect(), QRect(35, -5, 50, 100));
    }

    void dragMoves() {
        Drag drag{box(0, 0, 100, 100), QPointF(50, 50), Drag::Mode::Move, 0};
        QCOMPARE(drag.updated(QPointF(70, 55), true, false).origin, QPointF(20, 5));
        // Shift keeps it on one axis.
        QCOMPARE(drag.updated(QPointF(70, 55), true, true).origin, QPointF(20, 0));
    }

    void dragResizesFromTheOppositeHandle() {
        // Bottom-right handle (4) out by 50, 50: proportional by default.
        Drag drag{box(0, 0, 100, 50), QPointF(100, 50), Drag::Mode::Resize, 4};
        LayerTransform t = drag.updated(QPointF(150, 100), true, false);
        QCOMPARE(t.origin, QPointF(0, 0));
        QVERIFY(near(t.size.width(), 160) && near(t.size.height(), 80));
        // Shift frees the ratio.
        t = drag.updated(QPointF(150, 100), true, true);
        QCOMPARE(t.size, QSizeF(150, 100));
        // Alt resizes about the middle.
        t = drag.updated(QPointF(110, 50), false, false, true);
        QCOMPARE(t.size, QSizeF(120, 50));
        QCOMPARE(t.center(), QPointF(50, 25));
        // The right edge's handle (3) changes only the width.
        Drag edge{box(0, 0, 100, 50), QPointF(100, 25), Drag::Mode::Resize, 3};
        t = edge.updated(QPointF(130, 40), false, false);
        QCOMPARE(t.size, QSizeF(130, 50));
    }

    void draggingPastTheOtherSideFlips() {
        Drag drag{box(0, 0, 100, 50), QPointF(100, 25), Drag::Mode::Resize, 3};
        const LayerTransform t = drag.updated(QPointF(-40, 25), false, false);
        QVERIFY(t.flipX);
        QCOMPARE(t.size, QSizeF(40, 50));
        QCOMPARE(t.origin, QPointF(-40, 0));
    }

    void rotationSnapsWithShift() {
        Drag drag{box(0, 0, 100, 100), QPointF(100, 50), Drag::Mode::Rotate, 0};
        LayerTransform t = drag.updated(QPointF(50, 100), true, false);
        QVERIFY(near(t.rotation, 90));
        t = drag.updated(QPointF(100, 62), true, true);
        QVERIFY(near(t.rotation, 15));
        QCOMPARE(rounded(drag.updated(QPointF(100, 61), true, false)).rotation, 12.0); // atan(11/50)
    }

    void followingAGroupBox() {
        const LayerTransform member = box(10, 10, 20, 20);
        const LayerTransform from = box(0, 0, 100, 100);
        // A plain move carries exactly.
        LayerTransform moved = following(member, from, box(5, 7, 100, 100));
        QCOMPARE(moved.origin, QPointF(15, 17));
        // Doubled about the top-left corner.
        moved = following(member, from, box(0, 0, 200, 200));
        QVERIFY(near(moved.origin.x(), 20) && near(moved.origin.y(), 20));
        QVERIFY(near(moved.size.width(), 40) && near(moved.size.height(), 40));
        // Turned a quarter about the box's middle.
        LayerTransform turned = from;
        turned.rotation = 90;
        moved = following(member, from, turned);
        QVERIFY(near(moved.rotation, 90));
        QVERIFY(near(moved.center().x(), 80) && near(moved.center().y(), 20));
    }

    void snapsToTheNearestTarget() {
        const Snap snap = snapOffset(QRectF(3, 50, 40, 40), {0, 100}, {0, 100}, 5);
        QCOMPARE(snap.offset, QPointF(-3, 0));
        QCOMPARE(snap.x, std::optional<double>(0));
        QVERIFY(!snap.y);
        // The center snaps too.
        QCOMPARE(snapOffset(QRectF(28, 0, 40, 40), {50}, {}, 5).offset, QPointF(2, 0));
    }

    void transformIsOneStepAndPreviewsFirst() {
        EditorSession session;
        session.newDocument(200, 100, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, "Box", QRectF(10, 10, 40, 20));
        session.beginTransform();
        LayerTransform draft = session.transformEdit()->draft;
        draft.origin = QPointF(60, 30);
        session.previewTransform(draft);
        QCOMPARE(session.document()->layer(id)->transform.origin, QPointF(10, 10));
        QCOMPARE(session.displayDocument().layer(id)->transform.origin, QPointF(60, 30));
        session.commitTransform();
        QCOMPARE(session.document()->layer(id)->transform.origin, QPointF(60, 30));
        QCOMPARE(session.history().undoLabel(), QString("Transform Layer"));
        session.undo();
        QCOMPARE(session.document()->layer(id)->transform.origin, QPointF(10, 10));
        // Cancelled, nothing changes.
        session.beginTransform();
        session.previewTransform(draft);
        session.cancelTransform();
        QCOMPARE(session.document()->layer(id)->transform.origin, QPointF(10, 10));
    }

    void blankLayersAndHiddenOnesDontTransform() {
        EditorSession session;
        session.newDocument(100, 100, 72, std::nullopt);
        QVERIFY(!session.canTransform());
        const QUuid id = addPixels(session, "Box", QRectF(0, 0, 10, 10));
        QVERIFY(session.canTransform());
        session.toggleLayerVisibility(id);
        QVERIFY(!session.canTransform());
    }

    void nudging() {
        EditorSession session;
        session.newDocument(200, 100, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, "Box", QRectF(10, 10, 40, 20));
        session.nudgeLayer(-1, 10);
        QCOMPARE(session.document()->layer(id)->transform.origin, QPointF(9, 20));
        QCOMPARE(session.history().undoLabel(), QString("Transform Layer"));
    }

    void severalLayersMoveTogether() {
        EditorSession session;
        session.newDocument(200, 100, 72, QColor(Qt::white));
        const QUuid a = addPixels(session, "A", QRectF(10, 10, 20, 20));
        const QUuid b = addPixels(session, "B", QRectF(50, 40, 20, 20));
        session.selectLayers({a, b}, b);
        QVERIFY(session.transformsAsGroup());
        QCOMPARE(QRectF(session.editedTransform()->origin, session.editedTransform()->size), QRectF(10, 10, 60, 50));
        session.nudgeLayer(5, 0);
        QCOMPARE(session.document()->layer(a)->transform.origin, QPointF(15, 10));
        QCOMPARE(session.document()->layer(b)->transform.origin, QPointF(55, 40));
        QCOMPARE(session.history().undoLabel(), QString("Transform Layers"));
        // A folder moves its contents.
        session.groupSelectedLayers();
        QVERIFY(session.activeLayer()->isGroup);
        QCOMPARE(session.groupTransformMembers().size(), 2);
    }

    void altDragDuplicatesInOneStep() {
        EditorSession session;
        session.newDocument(200, 100, 72, QColor(Qt::white));
        addPixels(session, "Box", QRectF(10, 10, 20, 20));
        const int layers = int(session.document()->layers.size());
        session.beginDuplicateTransform();
        LayerTransform draft = session.transformEdit()->draft;
        draft.origin += QPointF(30, 0);
        session.previewTransform(draft);
        session.commitTransform();
        QCOMPARE(session.document()->layers.size(), layers + 1);
        QCOMPARE(session.activeLayer()->name, QString("Box copy"));
        QCOMPARE(session.activeLayer()->transform.origin, QPointF(40, 10));
        QCOMPARE(session.history().undoLabel(), QString("Duplicate Layer"));
        session.undo();
        QCOMPARE(session.document()->layers.size(), layers);
        // Escape takes the copy away again.
        session.beginDuplicateTransform();
        session.cancelTransform();
        QCOMPARE(session.document()->layers.size(), layers);
    }

    void snappingToTheCanvasAndOtherLayers() {
        EditorSession session;
        session.newDocument(200, 100, 72, QColor(Qt::white));
        const QUuid other = addPixels(session, "Other", QRectF(120, 0, 30, 30));
        addPixels(session, "Box", QRectF(10, 10, 20, 20));
        session.beginTransform();
        // Near the canvas's left edge.
        LayerTransform snapped = session.snappedMove(box(3, 40, 20, 20), 5);
        QCOMPARE(snapped.origin, QPointF(0, 40));
        QCOMPARE(session.snapGuidesX(), QList<double>{0});
        // Near the other layer's left edge (the right edge meets it).
        snapped = session.snappedMove(box(97, 60, 20, 20), 5);
        QCOMPARE(snapped.origin.x(), 100.0);
        session.snappingEnabled = false;
        QCOMPARE(session.snappedMove(box(3, 40, 20, 20), 5).origin, QPointF(3, 40));
        Q_UNUSED(other);
        session.cancelTransform();
        QVERIFY(session.snapGuidesX().isEmpty());
    }

    void opacityDigits() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        session.typeOpacityDigit(5, 1000);
        QCOMPARE(session.activeLayer()->opacity, 0.5);
        session.typeOpacityDigit(4, 1200);
        QCOMPARE(session.activeLayer()->opacity, 0.54);
        session.typeOpacityDigit(0, 5000);
        QCOMPARE(session.activeLayer()->opacity, 1.0);
    }
};

QTEST_GUILESS_MAIN(TransformTests)
#include "TransformTests.moc"
