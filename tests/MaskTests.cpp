// Layer masks, painting them, inverting, and clipping masks from the menus.

#include "document/EditorSession.h"
#include "document/Flatten.h"

#include <QPainter>
#include <QSignalSpy>
#include <QTemporaryDir>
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

    void unlinkedMasksStayAndMoveOnTheirOwn() {
        EditorSession session;
        session.newDocument(200, 100, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(0, 0, 100, 100), Qt::red);
        // A mask hiding the layer's left half.
        session.edit("Mask", [&](Document& doc) {
            LayerMask mask;
            mask.pixels = QImage(100, 100, QImage::Format_Grayscale8);
            mask.pixels.fill(255);
            QPainter painter(&mask.pixels);
            painter.fillRect(QRect(0, 0, 50, 100), Qt::black);
            painter.end();
            doc.layer(id)->mask = mask;
        });
        QCOMPARE(shown(session, 25, 50), qRgb(255, 255, 255));
        QCOMPARE(shown(session, 75, 50), qRgb(255, 0, 0));
        // Linked, the mask moves with the layer.
        session.nudgeLayer(100, 0);
        QVERIFY(!session.document()->layer(id)->mask->placement);
        QCOMPARE(shown(session, 125, 50), qRgb(255, 255, 255));
        QCOMPARE(shown(session, 175, 50), qRgb(255, 0, 0));
        session.undo();
        // Unlinked, the layer moves and the mask stays where it was on the document.
        session.toggleMaskLink(id);
        QCOMPARE(session.history().undoLabel(), QString("Unlink Layer Mask"));
        QVERIFY(!session.document()->layer(id)->mask->linked);
        session.selectLayerTarget(id, false);
        session.nudgeLayer(50, 0);
        const Layer* layer = session.document()->layer(id);
        QVERIFY(layer->mask->placement.has_value());
        QCOMPARE(layer->mask->placement->origin, QPointF(0, 0));
        // The layer covers 50–150; the mask's black half is still at 0–50 and its edge tone (white) beyond.
        QCOMPARE(shown(session, 60, 50), qRgb(255, 0, 0));
        QCOMPARE(shown(session, 140, 50), qRgb(255, 0, 0));
        // With the unlinked mask selected, the Move tool places the mask alone.
        session.selectLayerTarget(id, true);
        QVERIFY(session.transformTargetsMask());
        QCOMPARE(*session.editedTransform(), *layer->mask->placement);
        session.nudgeLayer(20, 0);
        QCOMPARE(session.history().undoLabel(), QString("Transform Mask"));
        QCOMPARE(session.document()->layer(id)->mask->placement->origin, QPointF(20, 0));
        QCOMPARE(session.document()->layer(id)->transform.origin, QPointF(50, 0));
        QCOMPARE(shown(session, 60, 50), qRgb(255, 255, 255));
        QCOMPARE(shown(session, 75, 50), qRgb(255, 0, 0));
        // Painting the placed mask paints where it sits: white at 60 reveals there.
        BrushSettings settings = session.brushSettings();
        settings.diameter = 6;
        session.setBrushSettings(settings);
        session.setPaletteColor(Qt::white, false);
        QVERIFY(session.beginBrushStroke(QPointF(60, 50)));
        session.endBrushStroke();
        QCOMPARE(shown(session, 60, 50), qRgb(255, 0, 0));
        QCOMPARE(shown(session, 60, 20), qRgb(255, 255, 255));
        // Linked again, the placed mask moves along with the layer.
        session.toggleMaskLink(id);
        session.selectLayerTarget(id, false);
        session.nudgeLayer(10, 0);
        QCOMPARE(session.document()->layer(id)->mask->placement->origin, QPointF(30, 0));
        // Saved and opened, it's all still there.
        QTemporaryDir folder;
        const QString path = folder.filePath("Placed.comp");
        QCOMPARE(session.save(path), QString());
        EditorSession reopened;
        QCOMPARE(reopened.open(path), QString());
        const Layer* back = reopened.document()->layer(id);
        QVERIFY(back && back->mask && back->mask->placement && back->mask->linked);
        QCOMPARE(back->mask->placement->origin, QPointF(30, 0));
        QCOMPARE(flattenDocument(*reopened.document()).pixel(65, 50), flattenDocument(*session.document()).pixel(65, 50));
    }

    void viewingAloneAndCopyingMasks() {
        EditorSession session;
        session.newDocument(200, 100, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(0, 0, 100, 100), Qt::red);
        const QUuid other = addPixels(session, QRectF(100, 0, 100, 100), Qt::blue);
        session.edit("Mask", [&](Document& doc) {
            LayerMask mask;
            mask.pixels = QImage(100, 100, QImage::Format_Grayscale8);
            mask.pixels.fill(255);
            QPainter painter(&mask.pixels);
            painter.fillRect(QRect(0, 0, 50, 100), Qt::black);
            painter.end();
            doc.layer(id)->mask = mask;
        });
        // Alone, the canvas shows the mask in gray: black where it hides, white where it shows.
        session.toggleMaskAlone(id);
        QCOMPARE(session.maskAloneLayerID(), id);
        QCOMPARE(qGray(shown(session, 25, 50)), 0);
        QCOMPARE(qGray(shown(session, 75, 50)), 255);
        session.toggleMaskAlone(id);
        QVERIFY(session.maskAloneLayerID().isNull());
        QCOMPARE(shown(session, 75, 50), qRgb(255, 0, 0));
        session.toggleMaskAlone(id);
        session.stopViewingMaskAlone();
        QVERIFY(session.maskAloneLayerID().isNull());
        // Copied onto another layer, it lands where it sits on the document.
        QVERIFY(session.canCopyMask(id, other));
        QVERIFY(!session.canCopyMask(other, id));
        session.copyMask(id, other);
        QCOMPARE(session.history().undoLabel(), QString("Copy Layer Mask"));
        const Layer* copied = session.document()->layer(other);
        QVERIFY(copied->mask.has_value());
        QVERIFY(copied->mask->placement.has_value());
        QCOMPARE(copied->mask->placement->origin, QPointF(0, 0));
        QCOMPARE(shown(session, 125, 50), qRgb(0, 0, 255)); // Past the mask, its edge tone shows.
        QVERIFY(session.document()->layer(id)->mask.has_value());
        session.edit("Clear", [&](Document& doc) { doc.layer(other)->mask->pixels.fill(0); });
        session.copyMask(id, other);
        QCOMPARE(session.history().undoLabel(), QString("Replace Layer Mask"));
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
