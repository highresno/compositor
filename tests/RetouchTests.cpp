// Spot Healing, Clone Stamp and the Blur tool (Liquify, Blur, Smudge).

#include "document/BrushStroke.h"
#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "document/Retouch.h"

#include <QPainter>
#include <QSignalSpy>
#include <QtTest>

using namespace pe;

namespace {

QRgb pixelAt(const Document& doc, int x, int y) { return flattenDocument(doc).pixel(x, y); }

// A 100 × 100 white background with `draw` painted onto it.
void setUp(EditorSession& session, const std::function<void(QPainter&)>& draw) {
    session.newDocument(100, 100, 72, QColor(Qt::white));
    session.edit("Draw", [&](Document& doc) {
        QPainter painter(&doc.layers[0].image);
        draw(painter);
    });
}

void useTip(EditorSession& session, double diameter, double hardness = 1, double opacity = 1) {
    BrushSettings settings = session.brushSettings();
    settings.diameter = diameter;
    settings.hardness = hardness;
    settings.opacity = opacity;
    session.setBrushSettings(settings);
}

} // namespace

class RetouchTests : public QObject {
    Q_OBJECT
private slots:
    void cloneStampCopiesFromTheSource() {
        EditorSession session;
        setUp(session, [](QPainter& p) { p.fillRect(QRect(15, 15, 10, 10), Qt::red); });
        useTip(session, 8);
        QSignalSpy refused(&session, &EditorSession::paintRefused);
        // Without a source it says so.
        QVERIFY(!session.beginBrushStroke(QPointF(70, 70), 1, 1, PaintTool::CloneStamp));
        QCOMPARE(refused.count(), 1);
        session.setCloneSource(QPointF(20, 20));
        QCOMPARE(session.cloneSamplePoint(QPointF(70, 70)), QPointF(20, 20));
        QVERIFY(session.beginBrushStroke(QPointF(70, 70), 1, 1, PaintTool::CloneStamp));
        session.endBrushStroke();
        QCOMPARE(session.history().undoLabel(), QString("Clone Stamp"));
        QCOMPARE(pixelAt(*session.document(), 70, 70), qRgb(255, 0, 0));
        QCOMPARE(pixelAt(*session.document(), 60, 70), qRgb(255, 255, 255));
        // Aligned: the next stroke keeps the offset, so the source follows the brush.
        QCOMPARE(session.cloneSamplePoint(QPointF(80, 80)), QPointF(30, 30));
        QCOMPARE(session.cloneStrokeOffset(QPointF(5, 5)), QPointF(-50, -50));
        // Not aligned: every stroke starts again at the source.
        CloneSettings settings = session.cloneSettings();
        settings.aligned = false;
        session.setCloneSettings(settings);
        QCOMPARE(session.cloneStrokeOffset(QPointF(40, 80)), QPointF(-20, -60));
        QVERIFY(session.beginBrushStroke(QPointF(40, 80), 1, 1, PaintTool::CloneStamp));
        session.endBrushStroke();
        QCOMPARE(pixelAt(*session.document(), 40, 80), qRgb(255, 0, 0));
    }

    void cloneStampSamplesAllLayers() {
        EditorSession session;
        setUp(session, [](QPainter&) {});
        // Blue on a layer above; the clone goes onto the background.
        session.addBlankLayer();
        session.edit("Draw", [&](Document& doc) {
            Layer& top = doc.layers[1];
            top.image = QImage(10, 10, QImage::Format_RGBA8888_Premultiplied);
            top.image.fill(Qt::blue);
            top.transform.origin = QPointF(10, 10);
            top.transform.size = QSizeF(10, 10);
            doc.activeLayerID = doc.layers[0].id;
        });
        useTip(session, 6);
        session.setCloneSource(QPointF(15, 15));
        QVERIFY(session.beginBrushStroke(QPointF(60, 60), 1, 1, PaintTool::CloneStamp));
        session.endBrushStroke();
        QCOMPARE(pixelAt(*session.document(), 60, 60), qRgb(255, 255, 255)); // This layer: white.
        CloneSettings settings = session.cloneSettings();
        settings.sample = SampleLayers::All;
        settings.aligned = false;
        session.setCloneSettings(settings);
        QVERIFY(session.beginBrushStroke(QPointF(60, 60), 1, 1, PaintTool::CloneStamp));
        session.endBrushStroke();
        QCOMPARE(session.document()->layers[0].image.pixel(60, 60), qRgb(0, 0, 255));
        // Current & Below leaves the blue layer above out.
        session.undo();
        settings.sample = SampleLayers::CurrentAndBelow;
        session.setCloneSettings(settings);
        QVERIFY(session.beginBrushStroke(QPointF(60, 60), 1, 1, PaintTool::CloneStamp));
        session.endBrushStroke();
        QCOMPARE(session.document()->layers[0].image.pixel(60, 60), qRgb(255, 255, 255));
    }

    void sampledPixelsReadTheChosenLayers() {
        EditorSession session;
        setUp(session, [](QPainter&) {});
        // White background, a red layer, and a blue layer on top; the red one is active.
        session.addBlankLayer();
        session.addBlankLayer();
        session.edit("Draw", [&](Document& doc) {
            for (int index : {1, 2}) {
                Layer& layer = doc.layers[index];
                layer.image = QImage(20, 20, QImage::Format_RGBA8888_Premultiplied);
                layer.image.fill(index == 1 ? Qt::red : Qt::blue);
                layer.transform.origin = index == 1 ? QPointF(10, 10) : QPointF(20, 20);
                layer.transform.size = QSizeF(20, 20);
            }
            doc.activeLayerID = doc.layers[1].id;
        });
        const auto at = [&](SampleLayers sample, int x, int y) { return session.sampledPixels(sample).pixel(x, y); };
        QCOMPARE(at(SampleLayers::Current, 15, 15), qRgb(255, 0, 0));
        QCOMPARE(qAlpha(at(SampleLayers::Current, 50, 50)), 0);
        QCOMPARE(at(SampleLayers::CurrentAndBelow, 25, 25), qRgb(255, 0, 0));
        QCOMPARE(at(SampleLayers::CurrentAndBelow, 50, 50), qRgb(255, 255, 255));
        QCOMPARE(at(SampleLayers::All, 25, 25), qRgb(0, 0, 255));
        // One pixel, as the Eyedropper reads it.
        QCOMPARE(session.sampledColor(QPoint(25, 25), SampleLayers::CurrentAndBelow), std::optional<QColor>(QColor(Qt::red)));
        QCOMPARE(session.sampledColor(QPoint(25, 25), SampleLayers::All), std::optional<QColor>(QColor(Qt::blue)));
        QVERIFY(!session.sampledColor(QPoint(50, 50), SampleLayers::Current));
        QVERIFY(!session.sampledColor(QPoint(150, 50), SampleLayers::All));
        QCOMPARE(sampleLayersName(SampleLayers::CurrentAndBelow), QString("Current & Below"));
    }

    void spotHealingOntoAnEmptyLayer() {
        EditorSession session;
        setUp(session, [](QPainter& p) {
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::black);
            p.drawEllipse(QPointF(50, 50), 3, 3);
        });
        session.addBlankLayer();
        QCOMPARE(session.document()->activeLayerID, session.document()->layers[1].id);
        useTip(session, 16);
        session.setSpotHealingSample(SampleLayers::CurrentAndBelow);
        QCOMPARE(session.spotHealingSample(), SampleLayers::CurrentAndBelow);
        QVERIFY(session.beginBrushStroke(QPointF(50, 50), 1, 1, PaintTool::SpotHealing));
        session.endBrushStroke();
        const Document& doc = *session.document();
        // The repair is on the new layer; the background keeps its spot.
        QCOMPARE(qGray(doc.layers[0].image.pixel(50, 50)), 0);
        QVERIFY2(qGray(pixelAt(doc, 50, 50)) > 230, qPrintable(QString::number(qGray(pixelAt(doc, 50, 50)))));
        const QImage repair = session.sampledPixels(SampleLayers::Current);
        QVERIFY(qAlpha(repair.pixel(50, 50)) > 230);
        QCOMPARE(qAlpha(repair.pixel(10, 10)), 0); // Nothing copied away from the spot.
    }

    void blurAndSmudgeOntoAnEmptyLayer() {
        for (BlurToolMode mode : {BlurToolMode::Blur, BlurToolMode::Smudge}) {
            EditorSession session;
            setUp(session, [](QPainter& p) { p.fillRect(QRect(0, 0, 50, 100), Qt::black); });
            session.addBlankLayer();
            useTip(session, 20, 0.5, 0.8);
            session.setBlurMode(mode);
            session.setBlurSample(SampleLayers::All);
            session.setBlurRadius(4);
            QVERIFY(session.beginBrushStroke(QPointF(45, 50), 1, 1, PaintTool::Blur));
            for (int x = 46; x <= 58; ++x) session.continueBrushStroke(QPointF(x, 50));
            session.endBrushStroke();
            const Document& doc = *session.document();
            QCOMPARE(doc.layers[0].image.pixel(52, 50), qRgb(255, 255, 255)); // The background is untouched.
            const int shown = qGray(pixelAt(doc, 52, 50));
            QVERIFY2(shown < 235, qPrintable(blurToolModeName(mode) + QString::number(shown)));
            QVERIFY(qAlpha(session.sampledPixels(SampleLayers::Current).pixel(52, 50)) > 0);
            QCOMPARE(pixelAt(doc, 52, 10), qRgb(255, 255, 255));
        }
    }

    void blurSoftensAnEdge() {
        EditorSession session;
        setUp(session, [](QPainter& p) { p.fillRect(QRect(0, 0, 50, 100), Qt::black); });
        useTip(session, 30);
        session.setBlurMode(BlurToolMode::Blur);
        session.setBlurRadius(4);
        QCOMPARE(session.brushSettings().blurRadius, 4.0);
        QVERIFY(session.beginBrushStroke(QPointF(50, 50), 1, 1, PaintTool::Blur));
        session.continueBrushStroke(QPointF(50, 55));
        session.endBrushStroke();
        QCOMPARE(session.history().undoLabel(), QString("Blur"));
        const int before = qGray(pixelAt(*session.document(), 48, 50)), after = qGray(pixelAt(*session.document(), 51, 50));
        QVERIFY2(before > 20 && before < 128, qPrintable(QString::number(before)));
        QVERIFY2(after > 128 && after < 235, qPrintable(QString::number(after)));
        // Away from the brush, untouched.
        QCOMPARE(pixelAt(*session.document(), 48, 10), qRgb(0, 0, 0));
    }

    void spotHealingRemovesASpot() {
        EditorSession session;
        setUp(session, [](QPainter& p) {
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::black);
            p.drawEllipse(QPointF(50, 50), 3, 3);
        });
        useTip(session, 16);
        QVERIFY(session.beginBrushStroke(QPointF(50, 50), 1, 1, PaintTool::SpotHealing));
        // While painting, a dark wash over the spot's surroundings.
        QVERIFY(qGray(pixelAt(session.displayDocument(), 55, 50)) < 200);
        session.endBrushStroke();
        QCOMPARE(session.history().undoLabel(), QString("Spot Healing"));
        QVERIFY2(qGray(pixelAt(*session.document(), 50, 50)) > 230, qPrintable(QString::number(qGray(pixelAt(*session.document(), 50, 50)))));
        QVERIFY(qGray(pixelAt(*session.document(), 55, 50)) > 230);
        // Every type heals.
        for (SpotHealingMode mode : {SpotHealingMode::CreateTexture, SpotHealingMode::ProximityMatch}) {
            session.undo();
            session.setSpotHealingMode(mode);
            QVERIFY(session.beginBrushStroke(QPointF(50, 50), 1, 1, PaintTool::SpotHealing));
            session.endBrushStroke();
            QVERIFY2(qGray(pixelAt(*session.document(), 50, 50)) > 200, qPrintable(spotHealingModeName(mode)));
        }
    }

    void liquifyPushesPixels() {
        EditorSession session;
        setUp(session, [](QPainter& p) { p.fillRect(QRect(0, 0, 50, 100), Qt::black); });
        useTip(session, 30, 0.5);
        QCOMPARE(session.blurMode(), BlurToolMode::Liquify);
        QVERIFY(session.beginBrushStroke(QPointF(40, 50), 1, 1, PaintTool::Blur));
        QVERIFY(session.warpStroke());
        for (int x = 42; x <= 60; x += 2) session.continueBrushStroke(QPointF(x, 50));
        // The working copy shows before it's committed.
        QVERIFY(qGray(pixelAt(session.displayDocument(), 55, 50)) < 128);
        QCOMPARE(qGray(pixelAt(*session.document(), 55, 50)), 255);
        session.endBrushStroke();
        QVERIFY(!session.warpStroke());
        QCOMPARE(session.history().undoLabel(), QString("Liquify"));
        QVERIFY(qGray(pixelAt(*session.document(), 55, 50)) < 128);
        QCOMPARE(pixelAt(*session.document(), 55, 10), qRgb(255, 255, 255));
        session.undo();
        QCOMPARE(qGray(pixelAt(*session.document(), 55, 50)), 255);
    }

    void smudgeDragsColor() {
        EditorSession session;
        setUp(session, [](QPainter& p) { p.fillRect(QRect(0, 0, 50, 100), Qt::black); });
        useTip(session, 20, 0.5, 0.8);
        session.setBlurMode(BlurToolMode::Smudge);
        QVERIFY(session.beginBrushStroke(QPointF(45, 50), 1, 1, PaintTool::Blur));
        for (int x = 46; x <= 62; ++x) session.continueBrushStroke(QPointF(x, 50));
        session.endBrushStroke();
        QCOMPARE(session.history().undoLabel(), QString("Smudge"));
        QVERIFY(qGray(pixelAt(*session.document(), 54, 50)) < 200);
        // Escape drops a smudge under way.
        QVERIFY(session.beginBrushStroke(QPointF(45, 20), 1, 1, PaintTool::Blur));
        session.continueBrushStroke(QPointF(60, 20));
        session.cancelBrushStroke();
        QCOMPARE(session.history().undoLabel(), QString("Smudge"));
        QCOMPARE(pixelAt(*session.document(), 55, 20), qRgb(255, 255, 255));
    }

    void tabCyclesModes() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        session.cycleRetouchMode(PaintTool::Blur);
        QCOMPARE(session.blurMode(), BlurToolMode::Blur);
        session.cycleRetouchMode(PaintTool::SpotHealing);
        QCOMPARE(session.spotHealingMode(), SpotHealingMode::CreateTexture);
        session.cycleRetouchMode(PaintTool::CloneStamp);
        QCOMPARE(session.cloneSettings().sample, SampleLayers::CurrentAndBelow);
        session.cycleRetouchMode(PaintTool::CloneStamp);
        QCOMPARE(session.cloneSettings().sample, SampleLayers::All);
    }

    void notOnAMask() {
        EditorSession session;
        session.newDocument(50, 50, 72, QColor(Qt::white));
        session.addLayerMask();
        QVERIFY(session.isMaskSelected());
        QSignalSpy refused(&session, &EditorSession::paintRefused);
        QVERIFY(!session.beginBrushStroke(QPointF(10, 10), 1, 1, PaintTool::SpotHealing));
        session.setCloneSource(QPointF(5, 5));
        QVERIFY(!session.beginBrushStroke(QPointF(10, 10), 1, 1, PaintTool::CloneStamp));
        QVERIFY(!session.beginBrushStroke(QPointF(10, 10), 1, 1, PaintTool::Blur)); // Liquify.
        QCOMPARE(refused.count(), 3);
        // Blur softens a mask.
        session.setBlurMode(BlurToolMode::Blur);
        QVERIFY(session.beginBrushStroke(QPointF(10, 10), 1, 1, PaintTool::Blur));
        session.endBrushStroke();
    }
};

QTEST_GUILESS_MAIN(RetouchTests)
#include "RetouchTests.moc"
