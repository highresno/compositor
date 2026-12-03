// Layer masks, painting them, inverting, and clipping masks from the menus.

#include "document/EditorSession.h"
#include "document/Flatten.h"

#include <QSignalSpy>
#include <QtTest>

using namespace pe;

namespace {

QUuid addPixels(EditorSession& session, const QRectF& rect, QColor color) {
    session.addBlankLayer();
    const QUuid id = session.activeLayer()->id;
    session.edit("Paint", [&](Document& doc) {
        Layer* layer = doc.layer(id);
        layer->image = QImage(int(rect.width()), int(rect.height()), QImage::Format_RGBA8888_Premultiplied);
        layer->image.fill(color);
        layer->transform.origin = rect.topLeft();
        layer->transform.size = rect.size();
    });
    return id;
}

QRgb shown(const EditorSession& session, int x, int y) { return flattenDocument(session.displayDocument()).pixel(x, y); }

} // namespace

class MaskTests : public QObject {
    Q_OBJECT
private slots:
    void revealAndHideAll() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(0, 0, 100, 100), Qt::red);
        session.addLayerMask(false);
        QCOMPARE(session.history().undoLabel(), QString("Add Hide-All Mask"));
        QVERIFY(session.isMaskSelected());
        QCOMPARE(shown(session, 50, 50), qRgb(255, 255, 255));
        session.toggleLayerMask();
        QCOMPARE(session.history().undoLabel(), QString("Disable Layer Mask"));
        QCOMPARE(shown(session, 50, 50), qRgb(255, 0, 0));
        session.toggleLayerMask();
        session.invertPixels();
        QCOMPARE(session.history().undoLabel(), QString("Invert Mask"));
        QCOMPARE(shown(session, 50, 50), qRgb(255, 0, 0));
        session.deleteLayerMask();
        QVERIFY(!session.document()->layer(id)->mask);
        QVERIFY(!session.isMaskSelected());
        session.undo();
        QVERIFY(session.document()->layer(id)->mask);
    }

    void paintingTheMaskHides() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(0, 0, 100, 100), Qt::red);
        session.addLayerMask(true);
        // With the mask the target, the palette is black and white.
        QCOMPARE(session.paletteColor(false), QColor(Qt::black));
        QCOMPARE(session.paletteColor(true), QColor(Qt::white));
        BrushSettings settings = session.brushSettings();
        settings.diameter = 20;
        settings.color = Qt::blue; // The layer's color doesn't matter on a mask.
        session.setBrushSettings(settings);
        QVERIFY(session.beginBrushStroke(QPointF(50, 50)));
        QCOMPARE(shown(session, 50, 50), qRgb(255, 255, 255)); // Hidden already, before the commit.
        session.endBrushStroke();
        QCOMPARE(session.history().undoLabel(), QString("Paint Mask"));
        const Layer* layer = session.document()->layer(id);
        QCOMPARE(layer->mask->pixels.size(), QSize(100, 100)); // The uniform mask got the layer's grid.
        QVERIFY(layer->image.pixel(50, 50) == QColor(Qt::red).rgba()); // The pixels are untouched.
        QCOMPARE(shown(session, 50, 50), qRgb(255, 255, 255));
        QCOMPARE(shown(session, 10, 10), qRgb(255, 0, 0));
        // X makes white the foreground: painting reveals again.
        session.swapPaletteColors();
        QCOMPARE(session.paletteColor(false), QColor(Qt::white));
        QVERIFY(session.beginBrushStroke(QPointF(50, 50)));
        session.endBrushStroke();
        QCOMPARE(shown(session, 50, 50), qRgb(255, 0, 0));
    }

    void aDisabledMaskRefusesPaint() {
        EditorSession session;
        session.newDocument(50, 50, 72, std::nullopt);
        addPixels(session, QRectF(0, 0, 50, 50), Qt::red);
        session.addLayerMask(true);
        session.toggleLayerMask();
        QSignalSpy refused(&session, &EditorSession::paintRefused);
        QVERIFY(!session.beginBrushStroke(QPointF(10, 10)));
        QVERIFY(refused.last().first().toString().contains("turned off"));
    }

    void aFolderMaskCanBePainted() {
        EditorSession session;
        session.newDocument(60, 60, 72, std::nullopt);
        addPixels(session, QRectF(0, 0, 60, 60), Qt::green);
        session.groupSelectedLayers();
        QVERIFY(session.activeLayer()->isGroup);
        QVERIFY(!session.canPaint());
        session.addLayerMask(true);
        QVERIFY(session.canPaint());
        QVERIFY(session.beginBrushStroke(QPointF(30, 30)));
        session.endBrushStroke();
        QCOMPARE(qAlpha(shown(session, 30, 30)), 0);
        QCOMPARE(qAlpha(shown(session, 2, 2)), 255);
    }

    void targetFollowsTheChosenThumbnail() {
        EditorSession session;
        session.newDocument(50, 50, 72, std::nullopt);
        const QUuid a = addPixels(session, QRectF(0, 0, 10, 10), Qt::red);
        session.addLayerMask(true);
        const QUuid b = addPixels(session, QRectF(0, 0, 10, 10), Qt::blue);
        QVERIFY(!session.isMaskSelected());
        session.selectLayerTarget(a, true);
        QVERIFY(session.isMaskSelected());
        session.selectLayerTarget(a, false);
        QVERIFY(!session.isMaskSelected());
        session.selectLayerTarget(b, true); // No mask: the layer.
        QVERIFY(!session.isMaskSelected());
    }

    void invertKeepsTransparency() {
        EditorSession session;
        session.newDocument(20, 20, 72, std::nullopt);
        const QUuid id = addPixels(session, QRectF(0, 0, 20, 20), QColor(255, 0, 0, 128));
        session.invertPixels();
        QCOMPARE(session.history().undoLabel(), QString("Invert"));
        const QColor c = QColor::fromRgba(qUnpremultiply(session.document()->layer(id)->image.pixel(5, 5)));
        QCOMPARE(c.alpha(), 128);
        QVERIFY(c.red() <= 2 && c.green() >= 253 && c.blue() >= 253);
    }

    void clippingFromTheMenu() {
        EditorSession session;
        session.newDocument(50, 50, 72, std::nullopt);
        const QUuid base = addPixels(session, QRectF(0, 0, 20, 20), Qt::red);
        const QUuid first = addPixels(session, QRectF(0, 0, 50, 50), Qt::blue);
        const QUuid second = addPixels(session, QRectF(0, 0, 50, 50), Qt::green);
        session.selectLayers({first, second}, second);
        QVERIFY(session.canToggleSelectedClipping());
        QVERIFY(!session.releasesSelectedClipping());
        session.toggleSelectedClipping();
        QCOMPARE(session.history().undoLabel(), QString("Create Clipping Mask"));
        QCOMPARE(session.document()->layer(first)->maskSourceID, base);
        QCOMPARE(session.document()->layer(second)->maskSourceID, base);
        // Clipped to the base's 20 × 20.
        QCOMPARE(qAlpha(shown(session, 40, 40)), 0);
        // Releasing the lower releases the one above it too.
        session.selectLayers({first}, first);
        QVERIFY(session.releasesSelectedClipping());
        session.toggleSelectedClipping();
        QVERIFY(session.document()->layer(first)->maskSourceID.isNull());
        QVERIFY(session.document()->layer(second)->maskSourceID.isNull());
        // The bottom layer has nothing to clip to.
        const QUuid bottom = session.document()->layers.first().id;
        session.selectLayers({bottom}, bottom);
        QVERIFY(!session.canToggleSelectedClipping());
    }
};

QTEST_GUILESS_MAIN(MaskTests)
#include "MaskTests.moc"
