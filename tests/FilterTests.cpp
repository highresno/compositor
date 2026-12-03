#include "document/AdjustmentJson.h"
#include "document/Adjustments.h"
#include "document/Document.h"
#include "document/EditorSession.h"
#include "document/Filters.h"
#include "document/Flatten.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QPainter>
#include <QtTest>
#include <cmath>

using namespace pe;

namespace {

QImage solid(QColor color, QSize size, QImage::Format format = QImage::Format_ARGB32_Premultiplied) {
    QImage image(size, format);
    image.fill(color);
    return image;
}

QColor at(const QImage& image, int x = 0, int y = 0) { return image.pixelColor(x, y).toRgb(); }

double alphaSum(const QImage& image) {
    double total = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x) total += image.pixelColor(x, y).alphaF();
    return total;
}

QUuid addLayer(EditorSession& session, const QRect& rect, const QImage& image) {
    session.addBlankLayer();
    const QUuid id = session.activeLayer()->id;
    session.edit("Paint", [&](Document& doc) {
        Layer* layer = doc.layer(id);
        layer->image = image;
        layer->transform.origin = rect.topLeft();
        layer->transform.size = rect.size();
    });
    return id;
}

// A white dot in the middle of a clear `size` × `size` image.
QImage dot(int size) {
    QImage image = solid(Qt::transparent, QSize(size, size), QImage::Format_RGBA64_Premultiplied);
    image.setPixelColor(size / 2, size / 2, Qt::white);
    return image;
}

} // namespace

class FilterTests : public QObject {
    Q_OBJECT
private slots:
    void gaussianBlurSpreadsEvenlyAndKeepsItsWeight() {
        FilterSettings settings;
        for (double radius : {1.0, 6.0}) {
            settings.radius = radius;
            const QImage blurred = Filters::run(Filters::Kind::GaussianBlur, dot(81), settings);
            QCOMPARE(blurred.format(), QImage::Format_RGBA64_Premultiplied);
            QVERIFY(std::abs(alphaSum(blurred) - 1.0) < 0.06);
            // Symmetric, and falling off from the middle.
            QCOMPARE(blurred.pixelColor(40 - 3, 40).alphaF(), blurred.pixelColor(40 + 3, 40).alphaF());
            QCOMPARE(blurred.pixelColor(40, 40 - 3).alphaF(), blurred.pixelColor(40 + 3, 40).alphaF());
            QVERIFY(blurred.pixelColor(40, 40).alphaF() > blurred.pixelColor(42, 40).alphaF());
        }
        // The standard deviation is the radius: about 61 % of the peak one radius out.
        settings.radius = 6;
        const Filters::Buffer line = Filters::gaussianBlur(Filters::toBuffer(dot(81)), 6, 0);
        const double ratio = line.at(46, 40)[3] / line.at(40, 40)[3];
        QVERIFY2(std::abs(ratio - std::exp(-0.5)) < 0.06, qPrintable(QString::number(ratio)));
    }

    void blursCarryOnPastTheCanvasEdge() {
        FilterSettings settings;
        settings.radius = 4;
        const QImage filled = solid(QColor(200, 40, 40), QSize(20, 20));
        // At the canvas's edge the picture stays solid; elsewhere it fades into clear.
        FilterJob job;
        job.canvasSides = FilterJob::AllSides;
        QCOMPARE(at(Filters::run(Filters::Kind::GaussianBlur, filled, settings, job), 0, 0), QColor(200, 40, 40));
        const QColor faded = at(Filters::run(Filters::Kind::GaussianBlur, filled, settings), 0, 0);
        QVERIFY(faded.alpha() < 160);
        QVERIFY(std::abs(faded.red() - 200) <= 2); // The color itself doesn't darken.
        // Preserve Transparency keeps every pixel's alpha, colors from the layer's own pixels.
        QImage half = solid(Qt::transparent, QSize(20, 20));
        for (int y = 0; y < 20; ++y)
            for (int x = 0; x < 10; ++x) half.setPixelColor(x, y, x < 5 ? QColor(255, 0, 0) : QColor(0, 0, 255));
        settings.preserveTransparency = true;
        settings.radius = 1.5;
        const QImage kept = Filters::run(Filters::Kind::GaussianBlur, half, settings);
        QCOMPARE(at(kept, 9, 5).alpha(), 255);
        QCOMPARE(at(kept, 10, 5).alpha(), 0);
        QVERIFY(at(kept, 9, 5).blue() > 200);
        QVERIFY(at(kept, 4, 5).red() > 100 && at(kept, 4, 5).blue() > 60);
    }

    void motionBlurStreaksAlongItsAngle() {
        FilterSettings settings;
        settings.distance = 20;
        const QImage across = Filters::run(Filters::Kind::MotionBlur, dot(41), settings);
        QVERIFY(at(across, 28, 20).alpha() > 0);
        QCOMPARE(at(across, 20, 26).alpha(), 0);
        QVERIFY(std::abs(alphaSum(across) - 1.0) < 0.06);
        settings.angle = 90;
        const QImage up = Filters::run(Filters::Kind::MotionBlur, dot(41), settings);
        QVERIFY(at(up, 20, 12).alpha() > 0);
        QCOMPARE(at(up, 28, 20).alpha(), 0);
    }

    void sharpenRaisesEdgeContrast() {
        QImage edge = solid(QColor(100, 100, 100), QSize(20, 4));
        for (int y = 0; y < 4; ++y)
            for (int x = 10; x < 20; ++x) edge.setPixelColor(x, y, QColor(150, 150, 150));
        FilterSettings settings;
        settings.sharpenRadius = 2;
        FilterJob job;
        job.canvasSides = FilterJob::AllSides;
        const QImage sharp = Filters::run(Filters::Kind::Sharpen, edge, settings, job);
        QVERIFY(at(sharp, 9, 1).red() < 100);
        QVERIFY(at(sharp, 10, 1).red() > 150);
        QCOMPARE(at(sharp, 0, 1), QColor(100, 100, 100));
        settings.sharpenAmount = 0;
        QVERIFY(Filters::isIdentity(Filters::Kind::Sharpen, settings));
    }

    void noiseIsFixedBySeedAndPlace() {
        QImage gray = solid(QColor(128, 128, 128), QSize(16, 16));
        gray.setPixelColor(0, 0, Qt::transparent);
        FilterSettings settings;
        settings.amount = 50;
        settings.noiseSeed = 7;
        const QImage a = Filters::run(Filters::Kind::AddNoise, gray, settings);
        QCOMPARE(Filters::run(Filters::Kind::AddNoise, gray, settings), a);
        QCOMPARE(at(a, 0, 0).alpha(), 0);
        QCOMPARE(at(a, 5, 5).alpha(), 255);
        settings.noiseSeed = 8;
        QVERIFY(Filters::run(Filters::Kind::AddNoise, gray, settings) != a);
        // Its pattern is the canvas's: a piece placed one pixel over sees the next pixel's noise.
        settings.noiseSeed = 7;
        FilterJob job;
        job.noiseOrigin = QPointF(1, 0);
        QCOMPARE(at(Filters::run(Filters::Kind::AddNoise, gray, settings, job), 4, 5), at(a, 5, 5));
        settings.monochromatic = true;
        settings.gaussian = true;
        const QColor mono = at(Filters::run(Filters::Kind::AddNoise, gray, settings), 5, 5);
        QCOMPARE(mono.red(), mono.green());
        QCOMPARE(mono.green(), mono.blue());
    }

    void vignetteDarkensTheEdgesAndFillsAnEmptyFrame() {
        const QImage gray = solid(QColor(128, 128, 128), QSize(40, 30));
        FilterSettings settings;
        settings.vignetteAmount = 100;
        const QImage framed = Filters::run(Filters::Kind::Vignette, gray, settings);
        QCOMPARE(at(framed, 20, 15), QColor(128, 128, 128));
        QVERIFY(at(framed, 0, 0).red() < 40);
        settings.vignetteColor = QColor(255, 0, 0);
        QVERIFY(at(Filters::run(Filters::Kind::Vignette, gray, settings), 0, 0).red() > 200);
        // Over clear pixels only when it fills them, on an empty layer.
        const QImage clear = solid(Qt::transparent, QSize(40, 30));
        QCOMPARE(at(Filters::run(Filters::Kind::Vignette, clear, settings), 0, 0).alpha(), 0);
        FilterJob job;
        job.fillsClear = true;
        const QImage filled = Filters::run(Filters::Kind::Vignette, clear, settings, job);
        QVERIFY(at(filled, 0, 0).alpha() > 200);
        QCOMPARE(at(filled, 20, 15).alpha(), 0);
    }

    void bloomAndTonalContrast() {
        QImage spot = solid(QColor(20, 20, 20), QSize(30, 30));
        for (int y = 12; y < 18; ++y)
            for (int x = 12; x < 18; ++x) spot.setPixelColor(x, y, Qt::white);
        FilterSettings settings;
        settings.bloomRadius = 3;
        const QImage glow = Filters::run(Filters::Kind::BloomGlow, spot, settings);
        QVERIFY(at(glow, 10, 15).red() > 40);
        QCOMPARE(at(glow, 15, 15), QColor(Qt::white));
        const QImage tonal = Filters::run(Filters::Kind::TonalContrast, solid(QColor(128, 128, 128), QSize(8, 8)), settings);
        QCOMPARE(at(tonal, 4, 4), QColor(128, 128, 128)); // No detail, nothing to push.
        QImage detail = solid(QColor(120, 120, 120), QSize(30, 30));
        detail.setPixelColor(15, 15, QColor(150, 150, 150));
        settings.tonalRadius = 4;
        QVERIFY(at(Filters::run(Filters::Kind::TonalContrast, detail, settings), 15, 15).red() > 150);
    }

    void ditherMakesTwoTonesInChunkyPixels() {
        // A gray ramp.
        QImage ramp(64, 16, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 64; ++x) ramp.setPixelColor(x, y, QColor::fromHsv(0, 0, x * 4));
        FilterSettings settings;
        settings.dither.pixelSize = 1;
        for (DitherStyle style : {DitherStyle::Atkinson, DitherStyle::FloydSteinberg, DitherStyle::Bayer4, DitherStyle::Dots, DitherStyle::Patterns,
                                  DitherStyle::Ascii}) {
            settings.dither.style = style;
            const QImage result = Filters::run(Filters::Kind::Dither, ramp, settings);
            QCOMPARE(result.size(), ramp.size());
            QSet<QRgb> tones;
            int light = 0;
            for (int y = 0; y < 16; ++y)
                for (int x = 0; x < 64; ++x) {
                    tones.insert(result.pixel(x, y));
                    light += x >= 48 && qRed(result.pixel(x, y)) > 128;
                }
            QVERIFY2(tones.size() <= 2 || style == DitherStyle::Ascii, qPrintable(ditherStyleName(style)));
            // The light end comes out mostly light (or, marking light on dark, mostly marked).
            QVERIFY2(light > 16 * 16 / 4, qPrintable(ditherStyleName(style) + QString::number(light)));
        }
        // Chunky pixels: each 4 × 4 block one tone; two colors of one's choosing.
        settings.dither.style = DitherStyle::Bayer8;
        settings.dither.pixelSize = 4;
        settings.dither.colors = DitherColors::TwoColors;
        settings.dither.dark = QColor(20, 0, 60);
        settings.dither.light = QColor(250, 240, 200);
        const QImage chunky = Filters::run(Filters::Kind::Dither, ramp, settings);
        for (int y = 0; y < 16; y += 4)
            for (int x = 0; x < 64; x += 4) QCOMPARE(chunky.pixel(x + 3, y + 3), chunky.pixel(x, y));
        QVERIFY(chunky.pixelColor(0, 0) == QColor(20, 0, 60) || chunky.pixelColor(0, 0) == QColor(250, 240, 200));
    }

    void scanlinesLensAndReduceNoise() {
        const QImage gray = solid(QColor(200, 200, 200), QSize(40, 40));
        FilterSettings settings;
        settings.scanlines.lineSpacing = 8;
        settings.scanlines.thickness = 50;
        const QImage lines = Filters::run(Filters::Kind::Scanlines, gray, settings);
        int dark = 0, bright = 0;
        for (int y = 0; y < 40; ++y) (lines.pixelColor(20, y).red() < 60 ? dark : bright) += 1;
        QVERIFY(dark > 5 && bright > 5);
        settings.scanlines.glow = 60;
        QVERIFY(Filters::run(Filters::Kind::Scanlines, gray, settings) != lines);

        // Remove Distortion: none copies; pincushion correction leaves the corners clear.
        QVERIFY(Filters::isIdentity(Filters::Kind::LensCorrection, settings));
        settings.distortion = -100;
        const QImage corrected = Filters::run(Filters::Kind::LensCorrection, gray, settings);
        QCOMPARE(corrected.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(corrected.pixelColor(20, 20), QColor(200, 200, 200));

        // Reduce Noise smooths a noisy gray.
        settings.amount = 30;
        settings.noiseSeed = 3;
        settings.monochromatic = true;
        const QImage noisy = Filters::run(Filters::Kind::AddNoise, solid(QColor(128, 128, 128), QSize(48, 48)), settings);
        settings.reduceNoiseLuminance = 100;
        const QImage smooth = Filters::run(Filters::Kind::ReduceNoise, noisy, settings);
        const auto spread = [](const QImage& image) {
            double sum = 0, squares = 0;
            for (int y = 8; y < 40; ++y)
                for (int x = 8; x < 40; ++x) {
                    const double v = image.pixelColor(x, y).red();
                    sum += v;
                    squares += v * v;
                }
            const double n = 32 * 32, mean = sum / n;
            return squares / n - mean * mean;
        };
        QVERIFY2(spread(smooth) < spread(noisy) * 0.6, qPrintable(QString("%1 %2").arg(spread(smooth)).arg(spread(noisy))));
        // Reduce Noise is also a layer; Dither isn't.
        AdjustmentSettings layer;
        layer.kind = AdjustmentKind::ReduceNoise;
        layer.filter.reduceNoiseDetail = 80;
        const auto back = AdjustmentJson::decode(AdjustmentJson::encode(layer));
        QVERIFY(back && back->kind == AdjustmentKind::ReduceNoise);
        QCOMPARE(back->filter.reduceNoiseDetail, 80.0);
        QVERIFY(!AdjustmentJson::decode(QJsonObject{{"kind", "Dither"}}));
        QVERIFY(!isLayerable(AdjustmentKind::Dither));
    }

    void progressiveBlurGrowsAlongItsLine() {
        // Vertical stripes, sharp at the line's start (the top) and blurred at its end (the foot).
        QImage stripes(40, 60, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < 60; ++y)
            for (int x = 0; x < 40; ++x) stripes.setPixelColor(x, y, (x / 4) % 2 ? Qt::white : Qt::black);
        FilterSettings settings;
        settings.progressiveFrom = 0;
        settings.progressiveTo = 6;
        settings.progressiveStart = QPointF(20, 0);
        settings.progressiveEnd = QPointF(20, 60);
        FilterJob job;
        job.canvasSides = FilterJob::AllSides;
        const QImage blurred = Filters::run(Filters::Kind::ProgressiveBlur, stripes, settings, job);
        const auto contrast = [&](const QImage& image, int y) {
            int low = 255, high = 0;
            for (int x = 8; x < 32; ++x) {
                low = std::min(low, image.pixelColor(x, y).red());
                high = std::max(high, image.pixelColor(x, y).red());
            }
            return high - low;
        };
        QVERIFY(contrast(blurred, 1) > 200);
        QVERIFY(contrast(blurred, 58) < 60);
        QVERIFY(contrast(blurred, 12) < contrast(blurred, 1) && contrast(blurred, 12) > contrast(blurred, 58) + 40);
        settings.progressiveInverted = true;
        const QImage inverted = Filters::run(Filters::Kind::ProgressiveBlur, stripes, settings, job);
        QVERIFY(contrast(inverted, 1) < 60 && contrast(inverted, 58) > 200);
        // Radial: sharp in the middle, blurred at the rim.
        settings.progressiveInverted = false;
        settings.progressiveRadial = true;
        settings.progressiveStart = QPointF(20, 30);
        settings.progressiveEnd = QPointF(20, 5);
        const QImage radial = Filters::run(Filters::Kind::ProgressiveBlur, stripes, settings, job);
        QVERIFY(contrast(radial, 30) > 150);
        QVERIFY(contrast(radial, 2) < 60);
    }

    void rgbSplitFringesRedAndBlue() {
        // A white square on black: red lands ahead along the split, blue behind.
        QImage square = solid(Qt::black, QSize(60, 40));
        for (int y = 10; y < 30; ++y)
            for (int x = 20; x < 40; ++x) square.setPixelColor(x, y, Qt::white);
        FilterSettings settings;
        settings.rgbSplitDistance = 6;
        FilterJob job;
        job.canvasSides = FilterJob::AllSides;
        const QImage split = Filters::run(Filters::Kind::RGBSplit, square, settings, job);
        const QColor right = split.pixelColor(42, 20), left = split.pixelColor(17, 20);
        QVERIFY2(right.red() > right.blue() + 40, qPrintable(right.name()));
        QVERIFY2(left.blue() > left.red() + 40, qPrintable(left.name()));
        QCOMPARE(split.pixelColor(30, 20), QColor(Qt::white));
        QCOMPARE(split.pixelColor(2, 2), QColor(Qt::black));
        // Radial: none at its center, more the farther out; Blur smears it.
        settings.rgbSplitRadial = true;
        settings.rgbSplitCenter = QPointF(30, 20);
        settings.rgbSplitReach = 20;
        const QImage radial = Filters::run(Filters::Kind::RGBSplit, square, settings, job);
        QCOMPARE(radial.pixelColor(30, 20), QColor(Qt::white));
        QVERIFY(radial.pixelColor(42, 20).red() > radial.pixelColor(42, 20).blue());
        settings.rgbSplitBlur = 10;
        QVERIFY(Filters::run(Filters::Kind::RGBSplit, square, settings, job) != radial);
        // The positions are the document's: a layer placed elsewhere maps them into its pixels.
        AdjustmentSettings layer;
        layer.kind = AdjustmentKind::ProgressiveBlur;
        layer.filter.progressiveStart = QPointF(5, 6);
        layer.filter.progressiveEnd = QPointF(7, 80);
        const QJsonObject record = AdjustmentJson::encode(layer);
        QCOMPARE(record.value("filterLayerSettings").toObject().value("progressiveStart").toArray(), (QJsonArray{5, 6}));
        const auto back = AdjustmentJson::decode(record);
        QVERIFY(back);
        QCOMPARE(*back->filter.progressiveEnd, QPointF(7, 80));
    }

    void sixteenBitStaysSixteenBit() {
        const QImage deep = solid(QColor(100, 150, 200), QSize(10, 10), QImage::Format_RGBA64_Premultiplied);
        FilterSettings settings;
        FilterJob job;
        job.canvasSides = FilterJob::AllSides;
        const QImage blurred = Filters::run(Filters::Kind::GaussianBlur, deep, settings, job);
        QCOMPARE(blurred.format(), QImage::Format_RGBA64_Premultiplied);
        QCOMPARE(at(blurred, 3, 3), QColor(100, 150, 200));
    }

    void filtersPadTheLayerForTheBlurAndRepeat() {
        EditorSession session;
        session.newDocument(40, 40, 72, QColor(Qt::white));
        const QUuid id = addLayer(session, QRect(10, 10, 10, 10), solid(QColor(0, 0, 200), QSize(10, 10)));
        QVERIFY(session.canFilter(AdjustmentKind::GaussianBlur));
        QVERIFY(!session.canRepeatLastFilter());
        QVERIFY(session.beginAdjustment(AdjustmentKind::GaussianBlur));
        AdjustmentSettings settings = session.adjustmentEdit()->settings;
        settings.filter.radius = 2;
        session.updateAdjustment(settings, true);
        // The preview spreads past the layer's old outline, padded for the widest blur yet (5 px opening it, 17 px
        // of room); the document hasn't changed.
        const Document display = session.displayDocument();
        const Layer* shown = display.layer(id);
        QCOMPARE(shown->image.size(), QSize(44, 44));
        QCOMPARE(shown->transform.origin, QPointF(-7, -7));
        QCOMPARE(session.document()->layer(id)->image.size(), QSize(10, 10));
        session.commitAdjustment();
        const Layer* layer = session.document()->layer(id);
        QCOMPARE(layer->image.size(), QSize(44, 44));
        QCOMPARE(layer->transform.size, QSizeF(44, 44));
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Gaussian Blur"));
        QVERIFY(at(flattenDocument(*session.document()), 9, 15).blue() > at(flattenDocument(*session.document()), 9, 15).red());
        // Last Filter: again, with the same settings, no panel.
        QVERIFY(session.canRepeatLastFilter());
        QCOMPARE(*session.lastFilter(), AdjustmentKind::GaussianBlur);
        session.repeatLastFilter();
        QVERIFY(!session.adjustmentEdit());
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Gaussian Blur"));
        // Now past the canvas's top and left edges, it's padded only on the right and at the foot.
        QCOMPARE(session.document()->layer(id)->image.size(), QSize(44 + 8, 44 + 8));
        session.undo();
        session.undo();
        QCOMPARE(session.document()->layer(id)->image.size(), QSize(10, 10));
        QCOMPARE(session.document()->layer(id)->transform.origin, QPointF(10, 10));
        // The next one opens with the settings last applied.
        QVERIFY(session.beginAdjustment(AdjustmentKind::GaussianBlur));
        QCOMPARE(session.adjustmentEdit()->settings.filter.radius, 2.0);
        session.cancelAdjustment();
    }

    void lensEffectsDrawFromThePicturesOwnLight() {
        // A dark picture with one small, bright light in the middle.
        QImage night = solid(QColor(20, 20, 30), QSize(200, 200), QImage::Format_RGBA8888_Premultiplied);
        {
            QPainter painter(&night);
            painter.fillRect(QRect(98, 98, 4, 4), Qt::white);
        }
        const auto lum = [](const QImage& image, int x, int y) { return qGray(image.pixel(x, y)); };
        FilterSettings settings;
        settings.lens.effect = LensEffect::AnamorphicFlare;
        QElapsedTimer timer;
        timer.start();
        const QImage flare = Filters::run(Filters::Kind::LensEffects, night, settings);
        qInfo() << "flare" << timer.restart() << "ms";
        QCOMPARE(flare.format(), night.format());
        // A horizontal streak: lit far to the side, not above or below.
        QVERIFY(lum(flare, 150, 100) > lum(night, 150, 100) + 15);
        QVERIFY(lum(flare, 100, 150) < lum(night, 100, 150) + 8);
        QVERIFY(qBlue(flare.pixel(170, 100)) > qRed(flare.pixel(170, 100))); // Turning blue along it.
        // Starburst: spikes along its angle (0°, then every 60°), not between.
        settings.lens.effect = LensEffect::Starburst;
        settings.lens.starAngle = 0;
        settings.lens.starAmount = 100;
        settings.lens.starLength = 20;
        const QImage star = Filters::run(Filters::Kind::LensEffects, night, settings);
        qInfo() << "starburst" << timer.restart() << "ms";
        QVERIFY(lum(star, 112, 100) > lum(night, 112, 100) + 10);
        QVERIFY(lum(star, 112, 100) > lum(star, 108, 108) + 5);
        // Mist: the light spills into the dark around it; a flat area stays as it was.
        settings.lens.effect = LensEffect::Mist;
        settings.lens.mistStrength = 100;
        const QImage misty = Filters::run(Filters::Kind::LensEffects, night, settings);
        QVERIFY(lum(misty, 106, 100) > lum(night, 106, 100) + 5);
        QVERIFY(std::abs(lum(misty, 5, 5) - lum(night, 5, 5)) <= 3);
        // Prism: a copy of the light a step to the left (180°).
        settings.lens.effect = LensEffect::Prism;
        settings.lens.prismFringe = 0;
        settings.lens.prismOffset = 10;
        const QImage echoed = Filters::run(Filters::Kind::LensEffects, night, settings);
        QVERIFY(lum(echoed, 80, 100) > 150);
        QCOMPARE(lum(echoed, 120, 100), lum(night, 120, 100));
        // Bokeh: the light opens into a disc as wide as Size asks, brightest at its rim.
        settings.lens.effect = LensEffect::Bokeh;
        settings.lens.bokehRadius = 6; // 12 px.
        const QImage discs = Filters::run(Filters::Kind::LensEffects, night, settings);
        qInfo() << "bokeh" << timer.restart() << "ms";
        QVERIFY(lum(discs, 109, 100) > lum(night, 109, 100) + 20);
        QVERIFY(lum(discs, 118, 100) < lum(night, 118, 100) + 6);
        // A clear layer stays clear; 16-bit stays 16-bit.
        QCOMPARE(qAlpha(Filters::run(Filters::Kind::LensEffects, solid(Qt::transparent, QSize(20, 20)), settings).pixel(5, 5)), 0);
        QCOMPARE(Filters::run(Filters::Kind::LensEffects, night.convertToFormat(QImage::Format_RGBA64_Premultiplied), settings).format(),
                 QImage::Format_RGBA64_Premultiplied);
        // Its settings, as the original saves them on an adjustment layer.
        AdjustmentSettings layer;
        layer.kind = AdjustmentKind::LensEffects;
        layer.filter.lens.effect = LensEffect::Bokeh;
        layer.filter.lens.bokehShape = BokehShape::CatsEye;
        layer.filter.lens.starPoints = 8;
        const QJsonObject record = AdjustmentJson::encode(layer, {});
        QCOMPARE(record.value("kind").toString(), QStringLiteral("Lens Effects"));
        QCOMPARE(record.value("filterLayerSettings").toObject().value("lens").toObject().value("bokehShape").toString(), QStringLiteral("Cat's Eye"));
        const auto decoded = AdjustmentJson::decode(record);
        QVERIFY(decoded);
        QCOMPARE(decoded->filter.lens, layer.filter.lens);
        QVERIFY(isLayerable(AdjustmentKind::LensEffects));
    }

    void slowFiltersPreviewSmallerAndApplyFull() {
        EditorSession session;
        session.newDocument(1500, 1000, 72, QColor(Qt::black));
        const QUuid id = addLayer(session, QRect(0, 0, 1500, 1000), solid(QColor(30, 30, 30), QSize(1500, 1000), QImage::Format_RGBA8888_Premultiplied));
        session.edit("Light", [&](Document& doc) {
            QPainter painter(&doc.layer(id)->image);
            painter.fillRect(QRect(700, 450, 100, 100), Qt::white);
        });
        QVERIFY(session.beginAdjustment(AdjustmentKind::LensEffects));
        AdjustmentSettings settings = session.adjustmentEdit()->settings;
        settings.filter.lens.effect = LensEffect::Mist;
        session.updateAdjustment(settings, true);
        QVERIFY(session.adjustmentEdit()->previewScaled);
        QCOMPARE(session.displayDocument().layer(id)->image.width(), 1024);
        session.commitAdjustment();
        QCOMPARE(session.document()->layer(id)->image.size(), QSize(1500, 1000));
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Lens Effects"));
    }

    void rimLightCatchesTheEdgeFacingIt() {
        // A cut-out subject: a gray disc on transparency.
        QImage cutout = solid(Qt::transparent, QSize(200, 200), QImage::Format_RGBA8888_Premultiplied);
        {
            QPainter painter(&cutout);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(90, 90, 90));
            painter.drawEllipse(QPointF(100, 100), 60, 60);
        }
        const QImage subject = SubjectFinder::subject(cutout);
        QVERIFY(!subject.isNull());
        QCOMPARE(qGray(subject.pixel(100, 100)), 255);
        QCOMPARE(qGray(subject.pixel(5, 5)), 0);
        FilterSettings settings;
        settings.rimLight.lights[0].angle = 0; // From the right.
        settings.rimLight.lights[0].strength = 100;
        FilterJob job;
        job.subject = subject;
        const QImage lit = Filters::run(Filters::Kind::RimLight, cutout, settings, job);
        QVERIFY(!lit.isNull());
        const auto lum = [](const QImage& image, int x, int y) { return qGray(image.pixel(x, y)); };
        QVERIFY(lum(lit, 157, 100) > lum(cutout, 157, 100) + 40); // The right edge catches it.
        QVERIFY(lum(lit, 43, 100) < lum(cutout, 43, 100) + 10);   // The left one doesn't.
        QVERIFY(lum(lit, 100, 100) < lum(cutout, 100, 100) + 10); // Nor the middle, facing the camera.
        QCOMPARE(qAlpha(lit.pixel(5, 5)), 0);
        // An opaque photo has no subject to tell without the model: nothing, and why.
        const QImage photo = solid(QColor(90, 90, 90), QSize(50, 50));
        QVERIFY(SubjectFinder::subject(photo).isNull());
        QVERIFY(Filters::run(Filters::Kind::RimLight, photo, settings, {}).isNull());
        QVERIFY(!Filters::failureMessage(Filters::Kind::RimLight).isEmpty());
        // Add Light starts across from the last.
        QCOMPARE(settings.rimLight.nextLight().angle, 180.0);
    }

    void removeBackgroundRefinesTheSubjectsMask() {
        // A gray disc on a white ground, and a soft mask of it as a model might give.
        QImage photo = solid(Qt::white, QSize(160, 120), QImage::Format_RGBA8888_Premultiplied);
        QImage subject(160, 120, QImage::Format_Grayscale8);
        subject.fill(Qt::black);
        {
            QPainter painter(&photo);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(60, 60, 60));
            painter.drawEllipse(QPointF(80, 60), 40, 40);
            QPainter mask(&subject);
            mask.setRenderHint(QPainter::Antialiasing);
            mask.setPen(Qt::NoPen);
            mask.setBrush(QColor(200, 200, 200)); // Hazy: the model isn't sure.
            mask.drawEllipse(QPointF(80, 60), 44, 44);
        }
        BackgroundSettings basic;
        const QImage plain = SubjectRemoval::mask(photo, subject, basic);
        QCOMPARE(plain.size(), photo.size());
        QCOMPARE(qGray(plain.pixel(80, 60)), 200); // Basic is the mask as it comes.
        BackgroundSettings advanced;
        advanced.quality = BackgroundQuality::Advanced;
        advanced.refine = 0;
        advanced.contrast = 100;
        const QImage hard = SubjectRemoval::mask(photo, subject, advanced);
        QCOMPARE(qGray(hard.pixel(80, 60)), 255); // Contrast clears the haze.
        QCOMPARE(qGray(hard.pixel(5, 5)), 0);
        // Refine pulls the too-wide mask in onto the disc's own edge.
        advanced.refine = 8;
        advanced.contrast = 25;
        const QImage refined = SubjectRemoval::mask(photo, subject, advanced);
        QVERIFY(qGray(refined.pixel(80 + 42, 60)) < qGray(plain.pixel(80 + 42, 60)) - 60);
        QVERIFY(qGray(refined.pixel(80, 60)) > 200);
        // Shift Edge shrinks it.
        advanced.refine = 0;
        advanced.contrast = 0;
        advanced.shiftEdge = -6;
        const QImage shrunk = SubjectRemoval::mask(photo, subject, advanced);
        QCOMPARE(qGray(shrunk.pixel(80 + 41, 60)), 0);
        QVERIFY(qGray(shrunk.pixel(80 + 30, 60)) > 0);
        // The preview: the background clear, the subject as it was.
        FilterSettings settings;
        settings.background.quality = BackgroundQuality::Advanced;
        settings.background.contrast = 100;
        settings.background.refine = 0;
        FilterJob job;
        job.subject = subject;
        const QImage cut = Filters::run(Filters::Kind::RemoveBackground, photo, settings, job);
        QCOMPARE(qAlpha(cut.pixel(5, 5)), 0);
        QCOMPARE(cut.pixel(80, 60), photo.pixel(80, 60));
        // Without a subject, nothing, and why.
        QVERIFY(Filters::run(Filters::Kind::RemoveBackground, photo, settings, {}).isNull());
        QVERIFY(!Filters::failureMessage(Filters::Kind::RemoveBackground).isEmpty());
        // Two masks hide what either hides.
        QImage half(160, 120, QImage::Format_Grayscale8);
        half.fill(Qt::white);
        QPainter(&half).fillRect(QRect(0, 0, 80, 120), Qt::black);
        const QImage both = SubjectRemoval::combined(hard, half);
        QCOMPARE(qGray(both.pixel(70, 60)), 0);
        QCOMPARE(qGray(both.pixel(90, 60)), 255);
    }

    void removeBackgroundAddsALayerMask() {
        EditorSession session;
        session.newDocument(200, 150, 72, QColor(Qt::white));
        session.addBlankLayer();
        const QUuid id = session.activeLayer()->id;
        // A cut-out subject: its transparency is the subject without a model.
        QImage cutout(200, 150, QImage::Format_RGBA8888_Premultiplied);
        cutout.fill(Qt::transparent);
        QPainter(&cutout).fillRect(QRect(50, 40, 100, 70), QColor(200, 80, 40));
        cutout.setPixelColor(5, 5, QColor(10, 10, 10, 120)); // Some stray haze in the background.
        session.edit("Photo", [&](Document& doc) {
            Layer* layer = doc.layer(id);
            layer->image = cutout;
            layer->transform.size = QSizeF(200, 150);
        });
        const qint64 pixels = session.activeLayer()->image.cacheKey();
        QVERIFY(session.canFilter(AdjustmentKind::RemoveBackground));
        QVERIFY(session.beginAdjustment(AdjustmentKind::RemoveBackground));
        QVERIFY(!session.adjustmentEdit()->failed);
        QVERIFY(!session.adjustmentEdit()->shown.isNull());
        session.commitAdjustment();
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Remove Background"));
        const Layer* layer = session.document()->layer(id);
        QVERIFY(layer->mask);
        QCOMPARE(layer->image.cacheKey(), pixels); // The pixels stay.
        QCOMPARE(qGray(layer->mask->pixels.pixel(100, 75)), 255);
        QVERIFY(qGray(layer->mask->pixels.pixel(150 + 20, 75)) == 0);
        QVERIFY(session.isMaskSelected());
        QCOMPARE(session.lastFilter(), std::optional(AdjustmentKind::RemoveBackground));
        // Again with a selection over the left half and the mask already there: only the selected part changes, and
        // what the old mask hid stays hidden.
        session.edit("Unmask", [&](Document& doc) { doc.layer(id)->mask->pixels.fill(Qt::white); });
        session.selectLayerTarget(id, false);
        Selection selection;
        selection.path.addRect(QRectF(0, 0, 100, 150));
        session.setSelection(selection, QStringLiteral("Select"));
        QVERIFY(session.beginAdjustment(AdjustmentKind::RemoveBackground));
        session.commitAdjustment();
        const QImage& mask = session.document()->layer(id)->mask->pixels;
        QCOMPARE(qGray(mask.pixel(20, 20)), 0);    // Selected background: hidden.
        QCOMPARE(qGray(mask.pixel(180, 20)), 255); // Unselected: as it was.
        QCOMPARE(qGray(mask.pixel(60, 75)), 255);  // The subject: shown.
        session.undo();
        QCOMPARE(qGray(session.document()->layer(id)->mask->pixels.pixel(20, 20)), 255);
    }

    void volumetricLightHazesAndBeams() {
        QImage night = solid(QColor(15, 15, 25), QSize(240, 160), QImage::Format_RGBA8888_Premultiplied);
        {
            QPainter painter(&night);
            painter.fillRect(QRect(170, 30, 20, 20), Qt::white);
        }
        // It starts on the brightest area.
        const QPointF start = LightEffects::brightestPoint(night);
        QVERIFY(std::abs(start.x() - 180) < 6 && std::abs(start.y() - 40) < 6);
        FilterSettings settings;
        settings.volumetric.center = start;
        settings.volumetric.intensity = 80;
        const QImage lit = Filters::run(Filters::Kind::VolumetricLight, night, settings, {});
        QCOMPARE(lit.size(), night.size());
        const auto lum = [](const QImage& image, int x, int y) { return qGray(image.pixel(x, y)); };
        // Near the light the air glows; far from it, less so, but the haze lifts the dark everywhere.
        QVERIFY(lum(lit, 160, 40) > lum(night, 160, 40) + 20);
        QVERIFY(lum(lit, 160, 40) > lum(lit, 20, 140));
        QVERIFY(lum(lit, 20, 20) > lum(night, 20, 20));
        // Length draws the beams out from the light.
        settings.volumetric.haze = 0;
        settings.volumetric.length = 100;
        const QImage beams = Filters::run(Filters::Kind::VolumetricLight, night, settings, {});
        settings.volumetric.length = 0;
        const QImage still = Filters::run(Filters::Kind::VolumetricLight, night, settings, {});
        QVERIFY(lum(beams, 120, 80) > lum(still, 120, 80));
    }

    void contentAwareFillMakesTheHoleFromItsSurroundings() {
        // Stripes, with a red block in them: the fill takes the block out, in the stripes' colors.
        QImage stripes(96, 96, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < 96; ++y)
            for (int x = 0; x < 96; ++x) stripes.setPixelColor(x, y, (x / 6) % 2 ? QColor(20, 120, 20) : QColor(230, 230, 200));
        QImage holed = stripes;
        for (int y = 40; y < 56; ++y)
            for (int x = 40; x < 56; ++x) holed.setPixelColor(x, y, Qt::red);
        Selection selection;
        selection.path.addRect(QRectF(38, 38, 20, 20));
        const SelectionClip clip = selectionClip(selection, QSize(96, 96));
        FilterJob job;
        job.hole = &clip;
        job.seed = 7;
        const QImage filled = Filters::run(Filters::Kind::ContentAwareFill, holed, {}, job);
        QVERIFY(!filled.isNull());
        QCOMPARE(filled.format(), holed.format());
        int red = 0;
        for (int y = 40; y < 56; ++y)
            for (int x = 40; x < 56; ++x) {
                const QColor c = at(filled, x, y);
                if (c.red() > 200 && c.green() < 100) ++red;
            }
        QCOMPARE(red, 0);
        // Outside the hole, nothing changes; the same seed, the same fill.
        QCOMPARE(at(filled, 10, 10), at(holed, 10, 10));
        QCOMPARE(Filters::run(Filters::Kind::ContentAwareFill, holed, {}, job), filled);
        // Nothing to draw from: all of it selected.
        Selection all;
        all.path.addRect(QRectF(0, 0, 96, 96));
        const SelectionClip whole = selectionClip(all, QSize(96, 96));
        job.hole = &whole;
        QVERIFY(Filters::run(Filters::Kind::ContentAwareFill, holed, {}, job).isNull());
    }

    void contentAwareFillGrowsOverTheSelection() {
        EditorSession session;
        session.newDocument(80, 80, 72, QColor(Qt::white));
        QImage gray = solid(QColor(90, 90, 90), QSize(60, 60), QImage::Format_RGBA8888_Premultiplied);
        const QUuid id = addLayer(session, QRect(0, 0, 60, 60), gray);
        QVERIFY(!session.canContentAwareFill());
        QVERIFY(!session.canFilter(AdjustmentKind::ContentAwareFill));
        Selection selection;
        selection.path.addRect(QRectF(50, 50, 20, 20));
        session.setSelection(selection, QStringLiteral("Select"));
        QVERIFY(session.canContentAwareFill());
        QVERIFY(session.beginAdjustment(AdjustmentKind::ContentAwareFill));
        QVERIFY(!session.adjustmentEdit()->failed);
        session.commitAdjustment();
        const Layer* layer = session.document()->layer(id);
        // Grown to cover the selection, and the part past the old edge filled in gray.
        QCOMPARE(layer->image.size(), QSize(70, 70));
        QCOMPARE(layer->transform.origin, QPointF(0, 0));
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Content-Aware Fill"));
        const QColor grown = at(layer->image, 65, 65);
        QCOMPARE(grown.alpha(), 255);
        QVERIFY(std::abs(grown.red() - 90) < 4);
        // Not a Last Filter.
        QVERIFY(!session.canRepeatLastFilter());
        // A layer that's all selected has nothing to fill from: OK refuses, and nothing changes.
        session.selectAll();
        QSignalSpy refused(&session, &EditorSession::paintRefused);
        QVERIFY(session.beginAdjustment(AdjustmentKind::ContentAwareFill));
        QVERIFY(session.adjustmentEdit()->failed);
        session.commitAdjustment();
        QCOMPARE(refused.count(), 1);
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Select All"));
        QCOMPARE(session.document()->layer(id)->image.size(), QSize(70, 70));
    }

    void vignetteStartsAnEmptyLayer() {
        EditorSession session;
        session.newDocument(30, 20, 72, QColor(Qt::white));
        session.addBlankLayer();
        const QUuid id = session.activeLayer()->id;
        QVERIFY(!session.canAdjustColors());
        QVERIFY(!session.canFilter(AdjustmentKind::GaussianBlur));
        QVERIFY(session.canFilter(AdjustmentKind::Vignette));
        QVERIFY(session.beginAdjustment(AdjustmentKind::Vignette));
        AdjustmentSettings settings = session.adjustmentEdit()->settings;
        settings.filter.vignetteAmount = 100;
        session.updateAdjustment(settings, true);
        session.commitAdjustment();
        const Layer* layer = session.document()->layer(id);
        QCOMPARE(layer->image.size(), QSize(30, 20));
        const QImage flat = flattenDocument(*session.document());
        QVERIFY(at(flat, 0, 0).red() < 60);
        QCOMPARE(at(flat, 15, 10), QColor(Qt::white));
    }

    void filterLayersRoundTripAndDraw() {
        AdjustmentSettings settings;
        settings.kind = AdjustmentKind::Vignette;
        settings.filter.vignetteAmount = 80;
        settings.filter.vignetteColor = QColor(0, 0, 255);
        QJsonObject record = AdjustmentJson::encode(settings);
        QCOMPARE(record.value("kind").toString(), QStringLiteral("Vignette"));
        const QJsonObject layerSettings = record.value("filterLayerSettings").toObject();
        QCOMPARE(layerSettings.value("vignette").toObject().value("amount").toDouble(), 80.0);
        QVERIFY(layerSettings.contains("progressiveFrom") && layerSettings.contains("rgbSplitReach"));
        const auto decoded = AdjustmentJson::decode(record);
        QVERIFY(decoded);
        QCOMPARE(decoded->filter.vignetteAmount, 80.0);
        QCOMPARE(decoded->filter.vignetteColor, QColor(0, 0, 255));
        // The plain fields, and out-of-range values refused.
        settings.kind = AdjustmentKind::AddNoise;
        settings.filter.amount = 25;
        settings.filter.noiseSeed = 4000000000u;
        record = AdjustmentJson::encode(settings);
        QCOMPARE(AdjustmentJson::decode(record)->filter.noiseSeed, 4000000000u);
        record.insert("blurRadius", 900);
        QVERIFY(!AdjustmentJson::decode(record));
        // A layer's blur reads 10 px when the record has none.
        QCOMPARE(AdjustmentJson::decode(QJsonObject{{"kind", "Gaussian Blur"}})->filter.radius, 10.0);

        EditorSession session;
        session.newDocument(20, 10, 72, QColor(Qt::white));
        QImage split = solid(Qt::black, QSize(20, 10));
        for (int y = 0; y < 10; ++y)
            for (int x = 10; x < 20; ++x) split.setPixelColor(x, y, Qt::white);
        addLayer(session, QRect(0, 0, 20, 10), split);
        const QUuid blur = session.addAdjustmentLayer(AdjustmentKind::GaussianBlur);
        QCOMPARE(session.layerAdjustment(blur)->filter.radius, 10.0);
        const QImage flat = flattenDocument(*session.document());
        QVERIFY(at(flat, 9, 5).red() > 60);
        QVERIFY(at(flat, 10, 5).red() < 200);
        // The canvas's edges stay solid.
        QCOMPARE(at(flat, 0, 0).alpha(), 255);
    }
};

QTEST_MAIN(FilterTests)
#include "FilterTests.moc"
