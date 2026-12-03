// The Brush and Eraser: tip shape, spacing, coverage, growing the layer, and the session's strokes.

#include "document/BrushStroke.h"
#include "document/ColorPicker.h"
#include "document/EditorSession.h"
#include "document/Flatten.h"

#include <QSignalSpy>
#include <QtTest>

using namespace pe;

namespace {

QRgb pixelAt(const Document& doc, int x, int y) { return flattenDocument(doc).pixel(x, y); }

QUuid blankLayer(EditorSession& session) {
    session.addBlankLayer();
    return session.activeLayer()->id;
}

} // namespace

class BrushTests : public QObject {
    Q_OBJECT
private slots:
    void settingsMatchTheOriginal() {
        BrushSettings s;
        QCOMPARE(s.diameter, 40.0);
        QCOMPARE(s.dabSpacing(), 40 * 0.015);
        s.hardness = 0;
        s.airbrushFalloff = true;
        QCOMPARE(s.feather(), 1.0);
        QVERIFY(qFuzzyCompare(s.tipDiameter(), 54.0));
        QVERIFY(qFuzzyCompare(s.dabSpacing(), 54 * 0.16));
        s.pressureSize = true;
        QCOMPARE(s.dynamics(0.5).first, 0.5);
        QCOMPARE(s.dynamics(0).first, 1 / 40.0);
        QCOMPARE(s.dynamics(0.5).second, 1.0);
        QCOMPARE(brushFalloff(0), 1.0);
        QCOMPARE(brushFalloff(1), 0.0);
        QVERIFY(brushFalloff(0.5) > 0.2 && brushFalloff(0.5) < 0.6);
    }

    void aHardDabIsARoundSpot() {
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.transform.size = QSizeF(100, 100);
        BrushSettings s;
        s.diameter = 20;
        s.color = Qt::red;
        BrushStroke stroke(layer, QSize(100, 100), s);
        QVERIFY(stroke.isValid());
        stroke.append(QPointF(50, 50));
        stroke.flush();
        const QImage& image = stroke.image();
        QCOMPARE(qAlpha(image.pixel(50, 50)), 255);
        QCOMPARE(qRed(image.pixel(50, 50)), 255);
        QCOMPARE(qAlpha(image.pixel(50, 41)), 255);
        QCOMPARE(qAlpha(image.pixel(50, 39)), 0);
        QCOMPARE(qAlpha(image.pixel(56, 56)), 255); // inside the circle
        QCOMPARE(qAlpha(image.pixel(58, 58)), 0);   // past the rim on the diagonal
        const QRectF dirty = stroke.takeDirtyDocumentRect();
        QVERIFY(dirty.contains(QRectF(40, 40, 20, 20)));
        QVERIFY(stroke.takeDirtyDocumentRect().isEmpty());
    }

    void opacityCapsTheWholeStroke() {
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.transform.size = QSizeF(100, 100);
        BrushSettings s;
        s.diameter = 10;
        s.opacity = 0.5;
        BrushStroke stroke(layer, QSize(100, 100), s);
        // Crossing itself, it never gets darker than its opacity.
        for (int x = 10; x <= 90; x += 3) stroke.append(QPointF(x, 50));
        for (int y = 10; y <= 90; y += 3) stroke.append(QPointF(50, y));
        stroke.flush();
        QVERIFY(std::abs(qAlpha(stroke.image().pixel(50, 50)) - 128) <= 1);
        QVERIFY(std::abs(qAlpha(stroke.image().pixel(20, 50)) - 128) <= 1);
    }

    void aSoftTipFadesToTheRim() {
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.transform.size = QSizeF(100, 100);
        BrushSettings s;
        s.diameter = 40;
        s.hardness = 0;
        s.airbrushFalloff = true;
        BrushStroke stroke(layer, QSize(100, 100), s);
        stroke.append(QPointF(50, 50));
        stroke.flush();
        const int middle = qAlpha(stroke.image().pixel(50, 50));
        const int halfway = qAlpha(stroke.image().pixel(62, 50));
        const int rim = qAlpha(stroke.image().pixel(50 + 27, 50));
        QVERIFY(middle > 250);
        QVERIFY(halfway > 0 && halfway < middle);
        QCOMPARE(rim, 0);
    }

    void aLineHasNoGaps() {
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.transform.size = QSizeF(200, 100);
        BrushSettings s;
        s.diameter = 4;
        BrushStroke stroke(layer, QSize(200, 100), s);
        stroke.append(QPointF(10, 50));
        stroke.append(QPointF(190, 50));
        stroke.flush();
        for (int x = 10; x <= 190; ++x) QCOMPARE(qAlpha(stroke.image().pixel(x, 50)), 255);
    }

    void erasingTakesPixelsAway() {
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.image = QImage(50, 50, QImage::Format_RGBA8888_Premultiplied);
        layer.image.fill(Qt::blue);
        layer.transform.origin = QPointF(10, 10);
        layer.transform.size = QSizeF(50, 50);
        BrushSettings s;
        s.diameter = 10;
        s.erasing = true;
        BrushStroke stroke(layer, QSize(100, 100), s);
        stroke.append(QPointF(35, 35));
        stroke.flush();
        const BrushStroke::Result result = stroke.result(std::nullopt);
        QCOMPARE(result.transform.origin, QPointF(10, 10));
        QCOMPARE(result.image.size(), QSize(50, 50));
        QCOMPARE(qAlpha(result.image.pixel(25, 25)), 0);
        QCOMPARE(qAlpha(result.image.pixel(5, 5)), 255);
    }

    void paintPastTheEdgeGrowsTheLayer() {
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.image = QImage(20, 20, QImage::Format_RGBA8888_Premultiplied);
        layer.image.fill(Qt::blue);
        layer.transform.origin = QPointF(10, 10);
        layer.transform.size = QSizeF(20, 20);
        LayerMask mask;
        mask.pixels = QImage(20, 20, QImage::Format_Grayscale8);
        mask.pixels.fill(255);
        BrushSettings s;
        s.diameter = 10;
        BrushStroke stroke(layer, QSize(100, 100), s);
        stroke.append(QPointF(70, 70));
        stroke.flush();
        const BrushStroke::Result result = stroke.result(mask);
        QCOMPARE(result.transform.origin, QPointF(10, 10));
        QCOMPARE(result.transform.size, QSizeF(65, 65));
        QCOMPARE(result.image.size(), QSize(65, 65));
        QCOMPARE(qAlpha(result.image.pixel(5, 5)), 255);
        QCOMPARE(qAlpha(result.image.pixel(40, 40)), 0);
        QVERIFY(result.grownMask);
        QCOMPARE(result.grownMask->size(), QSize(65, 65));
        QCOMPARE(qGray(result.grownMask->pixel(60, 60)), 255);
    }

    void aScaledLayerIsPaintedAtItsOwnResolution() {
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.image = QImage(100, 100, QImage::Format_RGBA8888_Premultiplied);
        layer.image.fill(Qt::transparent);
        layer.transform.size = QSizeF(50, 50); // shown at half size
        BrushSettings s;
        s.diameter = 10;
        BrushStroke stroke(layer, QSize(50, 50), s);
        stroke.append(QPointF(25, 25));
        stroke.flush();
        const BrushStroke::Result result = stroke.result(std::nullopt);
        // 10 document pixels across is 20 of the layer's.
        QVERIFY(result.image.width() >= 19 && result.image.width() <= 21);
        QVERIFY(std::abs(result.transform.size.width() - result.image.width() / 2.0) < 1e-6);
        QVERIFY(std::abs(result.transform.center().x() - 25) < 0.6);
    }

    void regionFlattenMatchesTheWhole() {
        Document doc;
        doc.width = 64;
        doc.height = 48;
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.image = QImage(30, 20, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < 20; ++y)
            for (int x = 0; x < 30; ++x) layer.image.setPixel(x, y, qRgba(x * 8, y * 12, 100, 255));
        layer.transform.origin = QPointF(7, 5);
        layer.transform.size = QSizeF(45, 30);
        layer.transform.rotation = 20;
        doc.layers.append(layer);
        const QImage whole = flattenDocument(doc);
        const QRect region(10, 8, 30, 25);
        const QImage part = flattenDocument(doc, region), expected = whole.copy(region);
        QCOMPARE(part.size(), expected.size());
        int worst = 0;
        for (int y = 0; y < part.height(); ++y)
            for (int x = 0; x < part.width(); ++x) {
                const QRgb a = part.pixel(x, y), b = expected.pixel(x, y);
                worst = std::max({worst, std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)), std::abs(qBlue(a) - qBlue(b)),
                                  std::abs(qAlpha(a) - qAlpha(b))});
            }
        QVERIFY(worst <= 2);
    }

    void aStrokeIsOneStep() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        const QUuid id = blankLayer(session);
        BrushSettings settings = session.brushSettings();
        settings.diameter = 10;
        settings.color = Qt::red;
        session.setBrushSettings(settings);
        QSignalSpy painted(&session, &EditorSession::brushPainted);
        QVERIFY(session.beginBrushStroke(QPointF(20, 20)));
        session.continueBrushStroke(QPointF(80, 20));
        QVERIFY(painted.count() >= 2);
        // Shown before it's committed.
        QCOMPARE(pixelAt(session.displayDocument(), 50, 20), qRgb(255, 0, 0));
        QVERIFY(session.document()->layer(id)->image.isNull());
        session.endBrushStroke();
        QCOMPARE(session.history().undoLabel(), QString("Brush Stroke"));
        const Layer* layer = session.document()->layer(id);
        QVERIFY(!layer->image.isNull());
        QCOMPARE(pixelAt(*session.document(), 50, 20), qRgb(255, 0, 0));
        QCOMPARE(pixelAt(*session.document(), 50, 60), qRgb(255, 255, 255));
        // Cut to what it covers.
        QVERIFY(layer->transform.size.height() <= 12);
        session.undo();
        QVERIFY(session.document()->layer(id)->image.isNull());
        // The Erase mode is "Erase".
        session.redo();
        session.setBrushErasing(true);
        QVERIFY(session.beginBrushStroke(QPointF(50, 20)));
        session.endBrushStroke();
        QCOMPARE(session.history().undoLabel(), QString("Erase"));
        QCOMPARE(qAlpha(session.displayDocument().layer(id)->image.pixel(QPointF(50 - session.document()->layer(id)->transform.origin.x(), 5).toPoint())), 0);
    }

    void sizeAndHardnessKeys() {
        EditorSession session;
        QSignalSpy changed(&session, &EditorSession::brushSettingsChanged);
        session.changeBrushSize(true);
        QCOMPARE(session.brushSettings().diameter, 48.0);
        session.changeBrushSize(false);
        QCOMPARE(session.brushSettings().diameter, 40.0);
        BrushSettings settings = session.brushSettings();
        settings.diameter = 2;
        settings.hardness = 0.8;
        session.setBrushSettings(settings);
        session.changeBrushSize(false);
        QCOMPARE(session.brushSettings().diameter, 1.0);
        session.changeBrushSize(false);
        QCOMPARE(session.brushSettings().diameter, 1.0);
        session.changeBrushHardness(true);
        QCOMPARE(session.brushSettings().hardness, 1.0);
        session.changeBrushHardness(false);
        session.changeBrushHardness(false);
        QCOMPARE(session.brushSettings().hardness, 0.5);
        QVERIFY(changed.count() >= 5);
        settings.diameter = 1e9;
        session.setBrushSettings(settings);
        QCOMPARE(session.brushSettings().diameter, 2000.0);
    }

    void hexAndHSB() {
        QCOMPARE(colorHex(QColor(255, 128, 0)), QString("FF8000"));
        QCOMPARE(*colorFromHex("#f80"), QColor(255, 136, 0));
        QVERIFY(!colorFromHex("12345"));
        QCOMPARE(*colorFromTypedHex("FF8"), QColor(255, 128, 0));
        QVERIFY(!colorFromTypedHex("xyz"));
        const PickerHSB orange = PickerHSB::of(QColor(255, 128, 0));
        QVERIFY(std::abs(orange.hue - 30.1) < 0.1);
        QCOMPARE(orange.rgb(), QColor(255, 128, 0));
        // Gray keeps the hue it had, black the saturation.
        PickerHSB kept = orange;
        kept.setRGB(QColor(128, 128, 128));
        QCOMPARE(kept.hue, orange.hue);
        kept = orange;
        kept.setRGB(Qt::black);
        QCOMPARE(kept.saturation, orange.saturation);
    }

    void pickerFieldsFollowEachOther() {
        ColorPickerState picker(false, QColor(10, 20, 30));
        QCOMPARE(picker.hexDraft(), QString("0A141E"));
        picker.editChannel(ColorPickerState::Channel::Red, "2");
        QCOMPARE(picker.channelDraft(ColorPickerState::Channel::Red), QString("2")); // The field being typed in keeps its text.
        QCOMPARE(picker.color(), QColor(2, 20, 30));
        QCOMPARE(picker.hexDraft(), QString("02141E"));
        picker.editHex("FF");
        QCOMPARE(picker.color(), QColor(255, 0, 0));
        QCOMPARE(picker.hexDraft(), QString("FF"));
        QCOMPARE(picker.channelDraft(ColorPickerState::Channel::Red), QString("255"));
        picker.finishEditingHex();
        QCOMPARE(picker.hexDraft(), QString("FF0000")); // "FF" isn't a whole color: the field shows the color.
        picker.setChannel(ColorPickerState::Channel::Green, 300);
        QCOMPARE(picker.color(), QColor(255, 255, 0));
        QCOMPARE(picker.original(), QColor(10, 20, 30));
    }

    void palette() {
        EditorSession session;
        QSignalSpy changed(&session, &EditorSession::paletteChanged);
        session.setPaletteColor(Qt::red, false);
        QCOMPARE(session.brushSettings().color, QColor(Qt::red));
        session.swapPaletteColors();
        QCOMPARE(session.foregroundColor(), QColor(Qt::white));
        QCOMPARE(session.backgroundColor(), QColor(Qt::red));
        session.resetPaletteColors();
        QCOMPARE(session.foregroundColor(), QColor(Qt::black));
        QCOMPARE(session.backgroundColor(), QColor(Qt::white));
        QVERIFY(changed.count() >= 4);
        session.openColorPicker(true);
        QVERIFY(session.colorPicker() && session.colorPicker()->background());
        session.sampleIntoColorPicker(QColor(1, 2, 3));
        session.closeColorPicker(false);
        QCOMPARE(session.backgroundColor(), QColor(Qt::white));
        session.openColorPicker(true);
        session.sampleIntoColorPicker(QColor(1, 2, 3));
        session.closeColorPicker(true);
        QVERIFY(!session.colorPicker());
        QCOMPARE(session.backgroundColor(), QColor(1, 2, 3));
    }

    void refusals() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        const QUuid id = blankLayer(session);
        QSignalSpy refused(&session, &EditorSession::paintRefused);
        session.toggleLayerVisibility(id);
        QVERIFY(!session.beginBrushStroke(QPointF(10, 10)));
        QCOMPARE(refused.count(), 1);
        QVERIFY(refused.last().first().toString().contains("hidden"));
        session.toggleLayerVisibility(id);
        session.addGroup();
        QVERIFY(!session.beginBrushStroke(QPointF(10, 10)));
        QVERIFY(refused.last().first().toString().contains("folder"));
    }

    void smoothingTrailsThePointer() {
        EditorSession session;
        session.newDocument(200, 100, 72, std::nullopt);
        blankLayer(session);
        BrushSettings settings = session.brushSettings();
        settings.diameter = 4;
        settings.smoothing = 20;
        session.setBrushSettings(settings);
        QVERIFY(session.beginBrushStroke(QPointF(10, 50)));
        session.continueBrushStroke(QPointF(25, 50), 1, 1); // within the string: nothing yet
        QCOMPARE(qAlpha(session.brushStroke()->image().pixel(20, 50)), 0);
        session.continueBrushStroke(QPointF(60, 50), 1, 1);  // pulls the brush to 40
        QVERIFY(qAlpha(session.brushStroke()->image().pixel(35, 50)) > 0);
        QCOMPARE(qAlpha(session.brushStroke()->image().pixel(50, 50)), 0);
        session.endBrushStroke(); // ends where the hand did
        QCOMPARE(qAlpha(pixelAt(*session.document(), 58, 50)), 255);
        QCOMPARE(session.shiftLineStart(), std::optional<QPointF>(QPointF(60, 50)));
    }

    // MARK: Gradient

    void gradientFillsLinearlyAndStaysPendingUntilApplied() {
        EditorSession session;
        session.newDocument(200, 100, 72, std::nullopt);
        blankLayer(session);
        session.setPaletteColor(QColor(255, 0, 0), false);
        session.setPaletteColor(QColor(0, 0, 255), true);
        GradientSettings settings;
        settings.style = GradientStyle::ForegroundToBackground;
        session.setGradientSettings(settings);
        QVERIFY(session.beginGradient(QPointF(0, 50)));
        session.moveGradient(std::nullopt, QPointF(200, 50));
        session.endGradientDrag();
        QVERIFY(session.gradientEdit().has_value());
        // Pending: shown, not yet in the document.
        QCOMPARE(qAlpha(pixelAt(*session.document(), 5, 50)), 0);
        const QImage shown = flattenDocument(session.displayDocument());
        QVERIFY(qRed(shown.pixel(2, 50)) > 240 && qBlue(shown.pixel(2, 50)) < 15);
        QVERIFY(qBlue(shown.pixel(197, 50)) > 240 && qRed(shown.pixel(197, 50)) < 15);
        QVERIFY(std::abs(qRed(shown.pixel(100, 50)) - 128) < 6);
        // The palette and settings change it while pending.
        session.setPaletteColor(QColor(0, 255, 0), false);
        QVERIFY(qGreen(flattenDocument(session.displayDocument()).pixel(2, 50)) > 240);
        session.commitGradient();
        QVERIFY(!session.gradientEdit());
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Gradient"));
        const QRgb done = pixelAt(*session.document(), 2, 50);
        QVERIFY(qGreen(done) > 240 && qAlpha(done) == 255);
    }

    void gradientRadialTransparentAndReversed() {
        EditorSession session;
        session.newDocument(100, 100, 72, std::nullopt);
        blankLayer(session);
        session.setPaletteColor(QColor(0, 0, 0), false);
        GradientSettings settings;
        settings.shape = GradientShape::Radial;
        session.setGradientSettings(settings);
        QVERIFY(session.beginGradient(QPointF(50, 50)));
        session.moveGradient(std::nullopt, QPointF(90, 50));
        const auto alphaAt = [&](int x, int y) { return qAlpha(flattenDocument(session.displayDocument()).pixel(x, y)); };
        QVERIFY(alphaAt(50, 50) > 245);
        QCOMPARE(alphaAt(2, 2), 0);  // Past the rim.
        QVERIFY(std::abs(alphaAt(70, 50) - 128) < 8);
        settings.reversed = true;
        session.setGradientSettings(settings);
        QVERIFY(alphaAt(50, 50) < 10);
        QCOMPARE(alphaAt(2, 2), 255);
        // Escape drops it; nothing was recorded.
        const QString before = session.history().undoLabel();
        session.cancelGradient();
        QCOMPARE(session.history().undoLabel(), before);
        QCOMPARE(qAlpha(pixelAt(*session.document(), 2, 2)), 0);
    }

    void gradientOnAMaskAndAppliedBySwitchingLayers() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        const QUuid first = blankLayer(session);
        session.addLayerMask(true);
        session.selectLayerTarget(first, true);
        QVERIFY(session.isMaskSelected());
        QVERIFY(session.beginGradient(QPointF(0, 0)));
        session.moveGradient(std::nullopt, QPointF(100, 0));
        // Selecting another layer applies it.
        const QUuid background = session.document()->layers.first().id;
        session.selectLayerTarget(background, false);
        QVERIFY(!session.gradientEdit());
        const Layer* layer = session.document()->layer(first);
        QVERIFY(layer->mask.has_value());
        const QImage mask = layer->mask->pixels;
        QVERIFY(qGray(mask.pixel(1, 50)) < 10);  // Foreground black on a mask hides.
        QVERIFY(qGray(mask.pixel(mask.width() - 2, 50)) > 245); // Transparent end keeps the mask white.
    }

    void gradientClickWithoutALineLeavesNothing() {
        EditorSession session;
        session.newDocument(50, 50, 72, std::nullopt);
        blankLayer(session);
        QVERIFY(session.beginGradient(QPointF(10, 10)));
        session.endGradientDrag();
        QVERIFY(!session.gradientEdit());
        QVERIFY(session.canEditPalette());
    }
};

QTEST_GUILESS_MAIN(BrushTests)
#include "BrushTests.moc"
