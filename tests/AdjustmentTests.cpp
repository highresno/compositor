#include "document/AdjustmentJson.h"
#include "document/Adjustments.h"
#include "document/Flatten.h"
#include "document/ProjectStore.h"
#include "document/Document.h"
#include "document/EditorSession.h"
#include "document/Selection.h"

#include <QtTest>
#include <cmath>

using namespace pe;

namespace {

QImage solid(QColor color, QSize size = QSize(4, 4), QImage::Format format = QImage::Format_ARGB32_Premultiplied) {
    QImage image(size, format);
    image.fill(color);
    return image;
}

QColor at(const QImage& image, int x = 0, int y = 0) {
    return image.pixelColor(x, y).toRgb();
}

AdjustmentSettings of(AdjustmentKind kind) {
    AdjustmentSettings settings;
    settings.kind = kind;
    return settings;
}

QUuid addLayer(EditorSession& session, const QRect& rect, QColor color) {
    session.addBlankLayer();
    const QUuid id = session.activeLayer()->id;
    session.edit("Paint", [&](Document& doc) {
        Layer* layer = doc.layer(id);
        layer->image = solid(color, rect.size());
        layer->transform.origin = rect.topLeft();
        layer->transform.size = rect.size();
    });
    return id;
}

} // namespace

class AdjustmentTests : public QObject {
    Q_OBJECT
private slots:
    void levelsStretchesAndKeepsAlpha() {
        AdjustmentSettings settings = of(AdjustmentKind::Levels);
        LevelRange range;
        range.black = 50;
        range.white = 200;
        settings.levels.setCurrent(range);
        QVERIFY(!settings.isIdentity());
        QCOMPARE(qRound(settings.levels.apply(125 / 255.0, LevelsChannel::Red) * 255), 128);
        const QImage result = Adjustments::apply(solid(QColor(125, 50, 200)), settings);
        QCOMPARE(at(result), QColor(128, 0, 255));
        // Half-transparent: the color is changed, not the premultiplied value twice over.
        const QImage half = Adjustments::apply(solid(QColor(125, 125, 125, 128)), settings);
        QCOMPARE(at(half).alpha(), 128);
        QVERIFY(std::abs(at(half).red() - 128) <= 2);
        QCOMPARE(result.format(), QImage::Format_ARGB32_Premultiplied);
    }

    void levelsGammaAndOutput() {
        LevelRange range;
        range.gamma = 2;
        QVERIFY(std::abs(range.apply(0.25) - std::pow(0.25, 0.5)) < 1e-9);
        range = LevelRange();
        range.outputBlack = 20;
        range.outputWhite = 220;
        QCOMPARE(qRound(range.apply(0) * 255), 20);
        QCOMPARE(qRound(range.apply(1) * 255), 220);
        // Black can't pass white.
        range.black = 254;
        range.white = 100;
        QCOMPARE(range.normalized().white, 255.0);
    }

    void autoLevelsAndSampling() {
        LevelsHistogram histogram{};
        for (int c = 1; c <= 3; ++c) {
            histogram[size_t(c)][size_t(40 + c)] = 100;
            histogram[size_t(c)][size_t(180 + c)] = 100;
        }
        const LevelsSettings contrast = autoLevels(LevelsAuto::Contrast, histogram);
        QCOMPARE(contrast.ranges[0].black, 41.0);
        QCOMPARE(contrast.ranges[0].white, 183.0);
        const LevelsSettings color = autoLevels(LevelsAuto::Color, histogram);
        QCOMPARE(color.ranges[2].black, 42.0);
        QCOMPARE(color.ranges[3].white, 183.0);
        const LevelsSettings sampled = sampleLevels(LevelsSettings(), {0.2, 0.4, 0.6}, LevelsSample::Black);
        QCOMPARE(qRound(sampled.ranges[1].black), 51);
        QCOMPARE(qRound(sampled.ranges[3].black), 153);
    }

    void histogramWeighsAlphaAndSelection() {
        QImage image = solid(QColor(255, 0, 0), QSize(2, 1));
        image.setPixelColor(1, 0, QColor(0, 0, 255, 0));
        const LevelsHistogram bins = Adjustments::histogram(image);
        QCOMPARE(bins[1][255], 1.0);
        QCOMPARE(bins[3][0], 1.0);
        SelectionClip clip;
        clip.rect = QRect(1, 0, 1, 1);
        clip.coverage = QImage(1, 1, QImage::Format_Alpha8);
        clip.coverage.fill(255);
        const LevelsHistogram none = Adjustments::histogram(image, {}, &clip);
        QCOMPARE(none[1][255], 0.0);
    }

    void curvesAreMonotoneThroughPoints() {
        AdjustmentSettings settings = of(AdjustmentKind::Curves);
        QVERIFY(settings.isIdentity());
        settings.curves.channels[0] = {{0, 0}, {64, 128}, {255, 255}};
        QVERIFY(settings.curves.isValid());
        QCOMPARE(settings.curves.value(64, 0), 128.0);
        double last = -1;
        for (int x = 0; x <= 255; ++x) {
            const double y = settings.curves.value(x, 0);
            QVERIFY(y >= last);
            last = y;
        }
        const QImage result = Adjustments::apply(solid(QColor(64, 64, 64)), settings);
        QCOMPARE(at(result).red(), 128);
        settings.curves.channels[0] = {{0, 0}, {255, 255}, {100, 3}};
        QVERIFY(!settings.curves.isValid());
    }

    void hueSaturationShiftsAndColorizes() {
        AdjustmentSettings settings = of(AdjustmentKind::HueSaturation);
        QVERIFY(settings.isIdentity());
        RangeAdjustment shift;
        shift.hue = 120;
        settings.hueSaturation.setCurrent(shift);
        const auto green = HueSaturation::adjust(1, 0, 0, settings.hueSaturation);
        QVERIFY(green[0] < 0.01 && green[1] > 0.99 && green[2] < 0.01);
        const QColor shifted = at(Adjustments::apply(solid(Qt::red), settings));
        QVERIFY(shifted.green() > 245 && shifted.red() < 10);
        // Only the reds range: blue is untouched.
        settings.hueSaturation = HueSaturationSettings();
        settings.hueSaturation.range = ColorRange::Reds;
        RangeAdjustment gray;
        gray.saturation = -100;
        settings.hueSaturation.setCurrent(gray);
        QCOMPARE(at(Adjustments::apply(solid(Qt::blue), settings)), QColor(Qt::blue));
        const QColor red = at(Adjustments::apply(solid(Qt::red), settings));
        QVERIFY(std::abs(red.red() - red.green()) <= 2);
        settings.hueSaturation.invertRange = true;
        const QColor blue = at(Adjustments::apply(solid(Qt::blue), settings));
        QVERIFY(std::abs(blue.blue() - blue.red()) <= 2);
        settings.hueSaturation = HueSaturationSettings::colorizeStart();
        QVERIFY(!settings.isIdentity());
        const QColor tinted = at(Adjustments::apply(solid(QColor(128, 128, 128)), settings));
        QVERIFY(tinted.red() > tinted.blue());
    }

    void hueBandsMoveAndWrap() {
        HueBand reds = HueBand::defaultBand(ColorRange::Reds);
        QCOMPARE(reds.weight(0), 1.0);
        QCOMPARE(reds.weight(30), 0.5);
        QCOMPARE(reds.weight(90), 0.0);
        const HueBand centered = reds.centered(120);
        QCOMPARE(centered.rangeStart, 105.0);
        QCOMPARE(centered.weight(120), 1.0);
        reds.include(40);
        QCOMPARE(reds.weight(40), 1.0);
        reds.exclude(350);
        QCOMPARE(reds.weight(350), 0.0);
        QCOMPARE(HueSaturation::adjustedSaturation(0.5, 50), 1.0);
        QCOMPARE(HueSaturation::adjustedSaturation(0.5, -50), 0.25);
    }

    void blackWhiteUsesColorFamilies() {
        AdjustmentSettings settings = of(AdjustmentKind::BlackWhite);
        // Pure red is the red family at 40%; yellow at 60%.
        QCOMPARE(at(Adjustments::apply(solid(Qt::red), settings)), QColor(102, 102, 102));
        QCOMPARE(at(Adjustments::apply(solid(Qt::yellow), settings)), QColor(153, 153, 153));
        settings.blackWhite.tint = true;
        const QColor sepia = at(Adjustments::apply(solid(QColor(128, 128, 128)), settings));
        QVERIFY(sepia.red() > sepia.blue());
    }

    void colorBalanceAndExposure() {
        AdjustmentSettings balance = of(AdjustmentKind::ColorBalance);
        QVERIFY(balance.isIdentity());
        balance.colorBalance.midtones = {50, 0, 0};
        balance.colorBalance.preserveLuminosity = false;
        const QColor warmer = at(Adjustments::apply(solid(QColor(128, 128, 128)), balance));
        QVERIFY(warmer.red() > 150 && warmer.green() == 128);
        AdjustmentSettings exposure = of(AdjustmentKind::Exposure);
        QVERIFY(exposure.isIdentity());
        exposure.exposure.exposure = 1;
        // A stop doubles linear light: sRGB 0.5 (linear 0.214) to linear 0.428, about sRGB 0.686.
        QVERIFY(std::abs(at(Adjustments::apply(solid(QColor(128, 128, 128)), exposure)).red() - 175) <= 1);
        exposure.exposure.exposure = 30;
        QVERIFY(!exposure.isValid());
    }

    void gradientMapAndInvert() {
        AdjustmentSettings settings = of(AdjustmentKind::GradientMap);
        settings.gradientMap.shadows = QColor(0, 0, 255);
        settings.gradientMap.highlights = QColor(255, 0, 0);
        QCOMPARE(at(Adjustments::apply(solid(Qt::white), settings)), QColor(255, 0, 0));
        QCOMPARE(at(Adjustments::apply(solid(Qt::black), settings)), QColor(0, 0, 255));
        settings.gradientMap.reversed = true;
        QCOMPARE(at(Adjustments::apply(solid(Qt::white), settings)), QColor(0, 0, 255));
        QCOMPARE(at(Adjustments::apply(solid(QColor(10, 20, 30)), of(AdjustmentKind::Invert))), QColor(245, 235, 225));
    }

    void grainIsFixedBySeedAndPlace() {
        AdjustmentSettings settings = of(AdjustmentKind::Grain);
        settings.grain.seed = 7;
        const QImage gray = solid(QColor(128, 128, 128), QSize(32, 32));
        const QImage a = Adjustments::apply(gray, settings), b = Adjustments::apply(gray, settings);
        QCOMPARE(a, b);
        QVERIFY(a != gray);
        settings.grain.seed = 8;
        QVERIFY(Adjustments::apply(gray, settings) != a);
        // The pattern follows document space: the same spot offset by the origin matches.
        settings.grain.seed = 7;
        const QImage shifted = Adjustments::apply(gray, settings, QPointF(-4, 0));
        QCOMPARE(at(shifted, 8, 3), at(a, 4, 3));
        settings.grain.amount = 0;
        QVERIFY(settings.isIdentity());
    }

    void sixteenBitKeepsPrecision() {
        QImage deep(2, 1, QImage::Format_RGBA64_Premultiplied);
        deep.setPixelColor(0, 0, QColor::fromRgba64(1000, 1000, 1000, 65535));
        deep.setPixelColor(1, 0, QColor::fromRgba64(1100, 1100, 1100, 65535));
        AdjustmentSettings settings = of(AdjustmentKind::Invert);
        const QImage result = Adjustments::apply(deep, settings);
        QCOMPARE(result.format(), QImage::Format_RGBA64_Premultiplied);
        QCOMPARE(result.pixelColor(0, 0).rgba64().red(), quint16(64535));
        QCOMPARE(result.pixelColor(1, 0).rgba64().red(), quint16(64435));
    }

    void selectionBlend() {
        const QImage original = solid(Qt::black, QSize(4, 1));
        const QImage result = solid(Qt::white, QSize(4, 1));
        SelectionClip clip;
        clip.rect = QRect(0, 0, 2, 1);
        clip.coverage = QImage(2, 1, QImage::Format_Alpha8);
        clip.coverage.scanLine(0)[0] = 255;
        clip.coverage.scanLine(0)[1] = 128;
        const QImage blended = Adjustments::blendThroughSelection(result, original, QTransform(), clip);
        QCOMPARE(at(blended, 0).red(), 255);
        QCOMPARE(at(blended, 1).red(), 128);
        QCOMPARE(at(blended, 2).red(), 0);
    }

    void sessionPreviewsCommitsAndUndoes() {
        EditorSession session;
        session.newDocument(8, 8, 72, QColor(Qt::white));
        const QUuid id = addLayer(session, QRect(0, 0, 8, 8), QColor(100, 100, 100));
        QVERIFY(session.canAdjustColors());
        QSignalSpy changed(&session, &EditorSession::adjustmentChanged);
        QVERIFY(session.beginAdjustment(AdjustmentKind::Levels));
        QVERIFY(!session.canAdjustColors());
        QVERIFY(changed.count() >= 1);
        QCOMPARE(session.adjustmentEdit()->histogram[1][100], 64.0);
        AdjustmentSettings settings = session.adjustmentEdit()->settings;
        LevelRange range;
        range.white = 100;
        settings.levels.setCurrent(range);
        session.updateAdjustment(settings, true);
        // The canvas shows it; the document doesn't have it yet.
        QCOMPARE(at(session.displayDocument().layer(id)->image), QColor(255, 255, 255));
        QCOMPARE(at(session.document()->layer(id)->image), QColor(100, 100, 100));
        session.updateAdjustment(settings, false);
        QCOMPARE(at(session.displayDocument().layer(id)->image), QColor(100, 100, 100));
        session.updateAdjustment(settings, true);
        session.commitAdjustment();
        QVERIFY(!session.adjustmentEdit());
        QCOMPARE(at(session.document()->layer(id)->image), QColor(255, 255, 255));
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Levels"));
        session.undo();
        QCOMPARE(at(session.document()->layer(id)->image), QColor(100, 100, 100));
        // Cancel leaves it; settings that change nothing record nothing.
        const int position = session.history().position();
        QVERIFY(session.beginAdjustment(AdjustmentKind::Curves));
        session.commitAdjustment();
        QCOMPARE(session.history().position(), position);
        QVERIFY(session.beginAdjustment(AdjustmentKind::BlackWhite));
        session.cancelAdjustment();
        QCOMPARE(session.history().position(), position);
    }

    void sessionLimitsToSelectionAndSamples() {
        EditorSession session;
        session.newDocument(8, 8, 72, QColor(Qt::white));
        const QUuid id = addLayer(session, QRect(0, 0, 8, 8), QColor(100, 100, 100));
        session.edit("Select", [](Document& doc) {
            Selection selection;
            selection.path.addRect(QRectF(0, 0, 4, 8));
            selection.antialiased = false;
            doc.selection = selection;
        });
        QVERIFY(session.beginAdjustment(AdjustmentKind::Invert) == false); // Invert applies at once.
        QCOMPARE(at(session.document()->layer(id)->image, 0, 0), QColor(155, 155, 155));
        QCOMPARE(at(session.document()->layer(id)->image, 6, 0), QColor(100, 100, 100));
        session.undo();
        QVERIFY(session.beginAdjustment(AdjustmentKind::Levels));
        QVERIFY(session.adjustmentEdit()->clip.has_value());
        QCOMPARE(session.adjustmentEdit()->histogram[1][100], 32.0);
        session.setAdjustmentSampler(LevelsSample::White, std::nullopt, false);
        QVERIFY(session.adjustmentSamplerArmed());
        QVERIFY(session.sampleLevelsAdjustment(QPointF(1.5, 1.5), LevelsSample::White));
        QCOMPARE(qRound(session.adjustmentEdit()->settings.levels.ranges[1].white), 100);
        session.commitAdjustment();
        QCOMPARE(at(session.document()->layer(id)->image, 0, 0), QColor(255, 255, 255));
        QCOMPARE(at(session.document()->layer(id)->image, 6, 0), QColor(100, 100, 100));
    }

    void recordsRoundTripAsTheOriginalWritesThem() {
        AdjustmentSettings settings = of(AdjustmentKind::HueSaturation);
        settings.hueSaturation.range = ColorRange::Blues;
        settings.hueSaturation.setCurrent(RangeAdjustment{30, -20, 10});
        settings.hueSaturation.bands[size_t(ColorRange::Blues)].setHandle(1, 230);
        const QJsonObject record = AdjustmentJson::encode(settings);
        QCOMPARE(record.value("kind").toString(), QString("Hue/Saturation"));
        // Fields every record carries for the original's reader.
        for (const char* key : {"hue", "saturation", "lightness", "colorize", "levels", "curves"}) QVERIFY2(record.contains(key), key);
        QVERIFY(record.value("hsvSettings").toObject().value("adjustments").isArray());
        const auto decoded = AdjustmentJson::decode(record);
        QVERIFY(decoded);
        QCOMPARE(decoded->hueSaturation, settings.hueSaturation);
        // A record from before range-aware Hue/Saturation: the plain master values.
        const auto old = AdjustmentJson::decode(QJsonObject{{"kind", "Hue/Saturation"}, {"hue", 45}, {"saturation", 10}, {"lightness", 0},
                                                            {"colorize", true}});
        QVERIFY(old && old->hueSaturation.colorize);
        QCOMPARE(old->hueSaturation.current().hue, 45.0);
        for (AdjustmentKind kind : {AdjustmentKind::Levels, AdjustmentKind::Curves, AdjustmentKind::BlackWhite, AdjustmentKind::ColorBalance,
                                    AdjustmentKind::Exposure, AdjustmentKind::GradientMap, AdjustmentKind::Grain, AdjustmentKind::Invert}) {
            AdjustmentSettings value = of(kind);
            value.levels.ranges[2].white = 180;
            value.curves.channels[1] = {{0, 0}, {100, 140}, {255, 255}};
            value.blackWhite.reds = 120;
            value.colorBalance.highlights = {0, 10, -20};
            value.exposure.gamma = 1.5;
            value.gradientMap.shadows = QColor(10, 20, 200);
            value.grain.seed = 4000000000u;
            const auto back = AdjustmentJson::decode(AdjustmentJson::encode(value));
            QVERIFY(back);
            QCOMPARE(back->kind, kind);
            QCOMPARE(Adjustments::apply(solid(QColor(90, 150, 210), QSize(8, 8)), *back),
                     Adjustments::apply(solid(QColor(90, 150, 210), QSize(8, 8)), value));
        }
        QVERIFY(!AdjustmentJson::decode(QJsonObject{{"kind", "Gaussian Blur"}}));
        QVERIFY(!AdjustmentJson::decode(QJsonObject{{"kind", "Exposure"}, {"exposureSettings", QJsonObject{{"exposure", 99}}}}));
    }

    void adjustmentLayersChangeWhatsUnder() {
        EditorSession session;
        session.newDocument(4, 2, 72, QColor(Qt::white));
        const QUuid photo = addLayer(session, QRect(0, 0, 4, 2), QColor(10, 20, 30));
        const QUuid id = session.addAdjustmentLayer(AdjustmentKind::Invert);
        QVERIFY(!id.isNull());
        QCOMPARE(session.document()->activeLayerID, id);
        QCOMPARE(session.history().undoLabel(), QString("New Invert Adjustment"));
        QCOMPARE(at(flattenDocument(*session.document())), QColor(245, 235, 225));
        // Half opacity, and a mask hiding the right half.
        session.edit("Look", [&](Document& doc) {
            Layer* layer = doc.layer(id);
            layer->opacity = 0.5;
            LayerMask mask;
            mask.pixels = QImage(4, 2, QImage::Format_Grayscale8);
            mask.pixels.fill(255);
            for (int y = 0; y < 2; ++y) mask.pixels.scanLine(y)[3] = 0;
            layer->mask = mask;
        });
        const QImage flat = flattenDocument(*session.document());
        QVERIFY(std::abs(at(flat, 0).red() - 128) <= 1);
        QCOMPARE(at(flat, 3), QColor(10, 20, 30));
        // Below the photo, it changes nothing that shows.
        session.edit("Move", [&](Document& doc) { std::swap(doc.layers[doc.indexOf(photo)], doc.layers[doc.indexOf(id)]); });
        QCOMPARE(at(flattenDocument(*session.document()), 0), QColor(10, 20, 30));
        QVERIFY(!session.canAdjustColors());
        QVERIFY(!session.canPaint());
    }

    void editingAnAdjustmentLayerIsOneStep() {
        EditorSession session;
        session.newDocument(4, 4, 72, QColor(Qt::white));
        addLayer(session, QRect(0, 0, 4, 4), QColor(100, 100, 100));
        session.setActiveLayer(session.document()->layers.last().id);
        const QUuid id = session.addAdjustmentLayer(AdjustmentKind::Levels);
        const int position = session.history().position();
        QVERIFY(session.canEditLayerAdjustment());
        QVERIFY(session.beginLayerAdjustmentEdit(id));
        QVERIFY(session.adjustmentEdit()->layerEdit);
        // The histogram is of what's under it.
        QCOMPARE(session.adjustmentEdit()->histogram[1][100], 16.0);
        AdjustmentSettings settings = session.adjustmentEdit()->settings;
        LevelRange range;
        range.white = 100;
        settings.levels.setCurrent(range);
        session.updateAdjustment(settings, true);
        QCOMPARE(at(flattenDocument(*session.document())), QColor(255, 255, 255));
        session.cancelAdjustment();
        QCOMPARE(at(flattenDocument(*session.document())), QColor(100, 100, 100));
        QCOMPARE(session.history().position(), position);
        QVERIFY(session.beginLayerAdjustmentEdit(id));
        session.updateAdjustment(settings, true);
        session.commitAdjustment();
        QCOMPARE(session.history().undoLabel(), QString("Edit Levels Adjustment"));
        QCOMPARE(session.history().position(), position + 1);
        QCOMPARE(session.layerAdjustment(id)->levels.ranges[0].white, 100.0);
        session.undo();
        QCOMPARE(session.layerAdjustment(id)->levels.ranges[0].white, 255.0);

        // Saved and opened again, it's still there.
        session.redo();
        QTemporaryDir dir;
        const QString path = dir.filePath("Adjusted.comp");
        QCOMPARE(session.save(path), QString());
        EditorSession reopened;
        QCOMPARE(reopened.open(path), QString());
        QCOMPARE(reopened.layerAdjustment(id)->levels.ranges[0].white, 100.0);
        QCOMPARE(at(flattenDocument(*reopened.document())), QColor(255, 255, 255));
    }

    void hueSamplingAndTargeting() {
        EditorSession session;
        session.newDocument(4, 4, 72, QColor(Qt::white));
        addLayer(session, QRect(0, 0, 4, 4), QColor(Qt::red));
        QVERIFY(session.beginAdjustment(AdjustmentKind::HueSaturation));
        QVERIFY(!session.sampleHueRange(QColor(Qt::green), EditorSession::HueSample::Replace)); // Master has no band.
        const auto range = session.beginHueTargeting(QColor(Qt::green));
        QCOMPARE(range, std::optional(ColorRange::Greens));
        session.dragHueTargeting(40, false);
        QCOMPARE(session.adjustmentEdit()->settings.hueSaturation.adjustments.value(int(ColorRange::Greens)).saturation, 20.0);
        session.endHueTargeting();
        QVERIFY(session.sampleHueRange(QColor(0, 255, 128), EditorSession::HueSample::Replace));
        QCOMPARE(session.adjustmentEdit()->settings.hueSaturation.band().weight(150), 1.0);
        session.cancelAdjustment();
    }
};

QTEST_GUILESS_MAIN(AdjustmentTests)
#include "AdjustmentTests.moc"
