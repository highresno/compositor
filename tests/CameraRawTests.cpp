// Camera Raw Filter (CameraRawTests.swift, from Compositor, MIT): the sliders as Photoshop's own Camera Raw Filter draws
// them, by the original's measured numbers.
#include "document/CameraRaw.h"
#include "document/EditorSession.h"
#include "document/ImageImport.h"
#include "document/RawDevelop.h"

#include <QPainter>
#include <QTest>
#include <array>
#include <cmath>

using namespace pe;

namespace {

QImage solid(int r, int g, int b, int a = 255, QSize size = QSize(4, 4)) {
    QImage image(size, QImage::Format_RGBA8888_Premultiplied);
    image.fill(QColor(r, g, b, a));
    return image;
}

QImage pair(int left, int right) {
    QImage image(2, 1, QImage::Format_RGBA8888_Premultiplied);
    image.setPixelColor(0, 0, QColor(left, left, left));
    image.setPixelColor(1, 0, QColor(right, right, right));
    return image;
}

// Straight RGBA of one pixel.
std::array<int, 4> at(const QImage& image, int x = 0, int y = 0) {
    const QColor c = image.pixelColor(x, y);
    return {c.red(), c.green(), c.blue(), c.alpha()};
}

int chroma(const std::array<int, 4>& p) { return std::max({p[0], p[1], p[2]}) - std::min({p[0], p[1], p[2]}); }

bool near(const std::array<int, 4>& got, std::array<int, 3> expected, int tolerance = 4) {
    for (int i = 0; i < 3; ++i)
        if (std::abs(got[size_t(i)] - expected[size_t(i)]) > tolerance) return false;
    return true;
}

QByteArray text(const std::array<int, 4>& p) { return QStringLiteral("%1 %2 %3").arg(p[0]).arg(p[1]).arg(p[2]).toUtf8(); }

} // namespace

class CameraRawTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QVERIFY(CameraRaw::hasTables()); }

    void defaultsLeavePixelsAndAlphaAlone() {
        const QImage input = solid(128, 128, 128, 128);
        QCOMPARE(CameraRaw::apply(input, {}), input);
        CameraRawSettings broken;
        broken.exposure = std::nan("");
        broken.temperature = 400;
        QCOMPARE(broken.normalized().exposure, 0.0);
        QCOMPARE(broken.normalized().temperature, 100.0);
    }

    void exposureAndContrastMatchPhotoshop() {
        CameraRawSettings settings;
        settings.exposure = 1;
        const auto brighter = at(CameraRaw::apply(solid(128, 128, 128), settings));
        QVERIFY2(std::abs(brighter[0] - 181) <= 2, text(brighter));
        QVERIFY(brighter[0] == brighter[1] && brighter[1] == brighter[2]);
        QCOMPARE(at(CameraRaw::apply(solid(128, 128, 128, 128), settings))[3], 128);
        settings = {};
        settings.contrast = 100;
        const QImage pushed = CameraRaw::apply(pair(64, 192), settings);
        QVERIFY2(std::abs(at(pushed, 0)[0] - 36) <= 3 && std::abs(at(pushed, 1)[0] - 213) <= 3, text(at(pushed, 0)) + " / " + text(at(pushed, 1)));
        settings.contrast = -100;
        const QImage flat = CameraRaw::apply(pair(64, 192), settings);
        QVERIFY(std::abs(at(flat, 0)[0] - 88) <= 3 && std::abs(at(flat, 1)[0] - 174) <= 3);
    }

    void tonalSlidersMoveTheEndTheyName() {
        CameraRawSettings settings;
        settings.highlights = -100;
        QImage out = CameraRaw::apply(pair(230, 128), settings);
        QVERIFY(at(out, 0)[0] < 222);
        QVERIFY(std::abs(at(out, 1)[0] - 128) <= 4);
        settings = {};
        settings.whites = 100;
        out = CameraRaw::apply(pair(230, 128), settings);
        QCOMPARE(at(out, 0)[0], 255);
        QVERIFY(at(out, 1)[0] > 128);
        CameraRawRun clipping;
        clipping.clipping = CameraRawClipping::Highlights;
        out = CameraRaw::apply(pair(230, 128), settings, clipping);
        QVERIFY(at(out, 0) == (std::array<int, 4>{255, 255, 255, 255}) && at(out, 1) == (std::array<int, 4>{0, 0, 0, 255}));
        settings = {};
        settings.shadows = 100;
        out = CameraRaw::apply(pair(20, 128), settings);
        QVERIFY2(at(out, 0)[0] > 22, text(at(out, 0)));
        QVERIFY(std::abs(at(out, 1)[0] - 128) <= 6);
        settings = {};
        settings.blacks = -100;
        out = CameraRaw::apply(pair(20, 128), settings);
        QCOMPARE(at(out, 0)[0], 0);
        QVERIFY2(std::abs(at(out, 1)[0] - 91) <= 3, text(at(out, 1)));
    }

    void colorSlidersMatchPhotoshop() {
        struct Case {
            const char* name;
            std::array<int, 3> input;
            void (*adjust)(CameraRawSettings&);
            std::array<int, 3> expected;
        };
        const Case cases[] = {
            {"temperature +100", {128, 128, 128}, [](CameraRawSettings& s) { s.temperature = 100; }, {235, 189, 117}},
            {"temperature -50", {128, 128, 128}, [](CameraRawSettings& s) { s.temperature = -50; }, {102, 146, 210}},
            {"tint +100", {128, 128, 128}, [](CameraRawSettings& s) { s.tint = 100; }, {159, 125, 215}},
            {"tint -100", {128, 128, 128}, [](CameraRawSettings& s) { s.tint = -100; }, {98, 198, 120}},
            {"vibrance +100 spares skin", {153, 107, 107}, [](CameraRawSettings& s) { s.vibrance = 100; }, {167, 98, 98}},
            {"vibrance +100 fills a dull cyan", {107, 153, 153}, [](CameraRawSettings& s) { s.vibrance = 100; }, {0, 160, 160}},
            {"vibrance -100", {92, 92, 230}, [](CameraRawSettings& s) { s.vibrance = -100; }, {164, 164, 210}},
            {"orange saturation -60", {230, 115, 0}, [](CameraRawSettings& s) { s.mixer.saturation[1] = -60; }, {189, 130, 107}},
            {"red hue +60", {230, 92, 92}, [](CameraRawSettings& s) { s.mixer.hue[0] = 60; }, {227, 125, 83}},
            {"blue luminance +60", {92, 92, 230}, [](CameraRawSettings& s) { s.mixer.luminance[5] = 60; }, {142, 142, 248}},
            {"blue primary saturation -60", {92, 92, 230}, [](CameraRawSettings& s) { s.calibration.blueSaturation = -60; }, {149, 149, 226}},
            {"red primary hue +60", {230, 92, 92}, [](CameraRawSettings& s) { s.calibration.redHue = 60; }, {228, 118, 37}},
            {"darks -60", {130, 130, 130}, [](CameraRawSettings& s) { s.curve.darks = -60; }, {101, 101, 101}},
        };
        for (const Case& c : cases) {
            CameraRawSettings settings;
            c.adjust(settings);
            const auto got = at(CameraRaw::apply(solid(c.input[0], c.input[1], c.input[2]), settings));
            QVERIFY2(near(got, c.expected), QByteArray(c.name) + ": " + text(got));
        }
        // Vignettes on mid gray, 3:2, at a corner: the lens correction brightens it to 223, the post-crop one at -60
        // darkens it to 30.
        const QImage wide = solid(128, 128, 128, 255, QSize(300, 200));
        CameraRawSettings lens;
        lens.optics.vignetteAmount = 100;
        QVERIFY(std::abs(at(CameraRaw::apply(wide, lens))[0] - 223) <= 6);
        CameraRawSettings postCrop;
        postCrop.vignetteAmount = -60;
        QVERIFY(std::abs(at(CameraRaw::apply(wide, postCrop))[0] - 30) <= 6);
    }

    void whiteBalanceNeutralizesAWarmPixel() {
        const QImage warm = solid(160, 140, 120, 255, QSize(8, 8));
        const auto before = at(warm);
        const auto solved = CameraRaw::neutralize(160 / 255.0, 140 / 255.0, 120 / 255.0);
        QVERIFY(solved);
        CameraRawSettings settings;
        settings.temperature = solved->first;
        settings.tint = solved->second;
        QVERIFY(chroma(at(CameraRaw::apply(warm, settings))) < chroma(before) / 2);
        const auto automatic = CameraRaw::autoBalance(warm);
        QVERIFY(automatic);
        settings.temperature = automatic->first;
        settings.tint = automatic->second;
        QVERIFY(chroma(at(CameraRaw::apply(warm, settings))) < chroma(before) / 2);
        QVERIFY(!CameraRaw::autoBalance(solid(255, 0, 0, 0)));
    }

    void parametricCurveMatchesPhotoshop() {
        CameraRawCurveSettings curve;
        QCOMPARE(curve.parametric(0.3), 0.3);
        curve.darks = -51;
        curve.lights = 59;
        const std::pair<double, double> photoshop[] = {{0.093, 0.011}, {0.192, 0.089}, {0.267, 0.174}, {0.367, 0.310}, {0.491, 0.498},
                                                       {0.616, 0.698}, {0.690, 0.804}, {0.765, 0.886}, {0.840, 0.947}, {0.915, 0.982}};
        for (const auto& [tone, expected] : photoshop) QVERIFY(std::abs(curve.parametric(tone) - expected) < 0.035);
        // Refine Saturation at -100 keeps the curve to brightness, leaving an orange orange.
        CameraRawSettings settings;
        settings.curve.darks = -51;
        settings.curve.lights = 59;
        const QImage orange = solid(217, 89, 26);
        const auto curved = at(CameraRaw::apply(orange, settings));
        QVERIFY2(curved[0] > 230 && curved[1] < 80, text(curved));
        settings.curve.refineSaturation = -100;
        const auto brightness = at(CameraRaw::apply(orange, settings));
        QVERIFY2(double(brightness[1]) / brightness[0] > 0.35, text(brightness));
    }

    void shadowsAndHighlightsKeepTonesInOrder() {
        QImage ramp(256, 1, QImage::Format_RGBA8888_Premultiplied);
        for (int x = 0; x < 256; ++x) ramp.setPixelColor(x, 0, QColor(x, x, x));
        const auto levels = [&](double shadows, double highlights) {
            CameraRawSettings settings;
            settings.shadows = shadows;
            settings.highlights = highlights;
            const QImage out = CameraRaw::apply(ramp, settings);
            std::vector<int> values;
            for (int x = 0; x < 256; ++x) values.push_back(at(out, x)[1]);
            return values;
        };
        for (const auto& [shadows, highlights] : {std::pair{100.0, 0.0}, std::pair{-100.0, 0.0}, std::pair{0.0, 100.0}, std::pair{0.0, -100.0}}) {
            const std::vector<int> out = levels(shadows, highlights);
            QVERIFY(std::is_sorted(out.begin(), out.end()));
            QVERIFY(out[0] <= 2 && out[255] >= (highlights < 0 ? 235 : 253));
        }
        QVERIFY(levels(100, 0)[45] >= 45 + 12);
    }

    void effectsDetailOpticsAndGeometry() {
        QImage edge(64, 64, QImage::Format_RGBA8888_Premultiplied);
        edge.fill(QColor(90, 90, 90));
        QPainter(&edge).fillRect(QRect(32, 0, 32, 64), QColor(160, 160, 160));
        CameraRawSettings settings;
        settings.clarity = 100;
        QImage out = CameraRaw::apply(edge, settings);
        QVERIFY(at(out, 30, 32)[0] < 90 && at(out, 33, 32)[0] > 160); // Clarity pushes the edge apart.
        settings = {};
        settings.detail.sharpenAmount = 150;
        out = CameraRaw::apply(edge, settings);
        QVERIFY(at(out, 31, 32)[0] < 90 || at(out, 32, 32)[0] > 160);
        settings = {};
        settings.grainAmount = 60;
        CameraRawRun seeded;
        seeded.seed = 7;
        QCOMPARE(CameraRaw::apply(edge, settings, seeded), CameraRaw::apply(edge, settings, seeded)); // The pattern stays put.
        settings = {};
        settings.geometry.rotate = 20;
        out = CameraRaw::apply(edge, settings);
        QCOMPARE(out.size(), edge.size());
        QVERIFY(at(out, 0, 0)[3] < 255); // The turned picture leaves its corners clear.
        // Zoomed out, Constrain Crop trims the empty edges and fits what's left back to the frame.
        settings.geometry = {};
        settings.geometry.scale = -50;
        QCOMPARE(at(CameraRaw::apply(edge, settings), 1, 1)[3], 0);
        settings.geometry.constrainCrop = true;
        QCOMPARE(at(CameraRaw::apply(edge, settings), 1, 1)[3], 255);
        // Each section resets on its own, and hiding one leaves it out.
        settings = {};
        settings.exposure = 1;
        settings.clarity = 30;
        QVERIFY(settings.resetting(CameraRawGroup::Light).exposure == 0 && settings.resetting(CameraRawGroup::Light).clarity == 30);
        std::array<bool, cameraRawGroupCount> shown{};
        shown.fill(true);
        shown[size_t(CameraRawGroup::Effects)] = false;
        QCOMPARE(settings.showing(shown).clarity, 0.0);
        QCOMPARE(settings.showing(shown).exposure, 1.0);
    }

    void scopeFollowsTheGrade() {
        const QImage gray = solid(128, 128, 128, 255, QSize(40, 40));
        CameraRawScope scope = CameraRawScope::make(gray);
        QVERIFY(scope.red[128] > 0 && scope.peak() > 0);
        CameraRawSettings settings;
        settings.exposure = 1;
        scope = CameraRawScope::make(CameraRaw::apply(gray, settings));
        QCOMPARE(scope.red[128], 0.0);
        // The clipping paint: blue over black, red over white.
        const QImage overlay = CameraRaw::clippingOverlay(pair(0, 255), true, true);
        QVERIFY(at(overlay, 0)[2] > at(overlay, 0)[0]);
        QVERIFY(at(overlay, 1)[0] > at(overlay, 1)[2]);
    }

    void sessionHidesAGroupAndCommitsOneUndo() {
        EditorSession session;
        session.newDocument(8, 8, 72, QColor(128, 128, 128));
        QVERIFY(session.beginAdjustment(AdjustmentKind::CameraRaw));
        QVERIFY(session.adjustmentEdit()->cameraRaw.scope.green[128] > 0);
        AdjustmentSettings settings = session.adjustmentEdit()->settings;
        settings.filter.cameraRaw.exposure = 1;
        settings.filter.cameraRaw.temperature = 50;
        session.updateAdjustment(settings, true);
        QVERIFY(!session.adjustmentEdit()->shown.isNull());
        session.setCameraRawGroupShown(CameraRawGroup::Color, false);
        const auto shown = at(session.adjustmentEdit()->shown);
        QVERIFY2(chroma(shown) <= 1, text(shown));
        session.commitAdjustment();
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Camera Raw Filter"));
        const auto result = at(session.document()->layers.front().image);
        QVERIFY(std::abs(result[0] - 181) <= 2 && chroma(result) <= 1);
    }

    void rawFilesDevelopBeforeTheyComeIn() {
        // Color temperature and its white: there and back.
        double white[3], kelvin = 0, tint = 0;
        RawDevelop::whiteOf(3200, 0, white);
        QVERIFY(white[0] > 1 && white[2] < 1); // Warm light.
        RawDevelop::temperatureOf(white, kelvin, tint);
        QVERIFY(std::abs(kelvin - 3200) < 5 && std::abs(tint) < 0.5);
        RawDevelop::whiteOf(5000, 40, white);
        RawDevelop::temperatureOf(white, kelvin, tint);
        QVERIFY(std::abs(kelvin - 5000) < 5 && std::abs(tint - 40) < 0.5);

        if (!ImageImport::canReadRaw()) QSKIP("This build can't read camera RAW files.");
        // A gray card and white under warm light (tests/data/make_test_raw.py).
        const QString path = QStringLiteral(PE_TEST_DATA "/raw.dng");
        const auto asShot = RawDevelop::asShot(path);
        QVERIFY(asShot);
        QVERIFY(asShot->isAsShot());
        const QImage shot = RawDevelop::develop(path, *asShot);
        if (shot.isNull()) QSKIP("This system's RAW codec can't read DNG.");
        QCOMPARE(shot.size(), QSize(64, 48));
        const QColor gray = shot.pixelColor(10, 20);
        if (asShot->supportsHighlightRecovery) {
            // LibRaw: the camera's white balance found as a temperature, and the card comes out gray.
            QVERIFY2(std::abs(asShot->asShotTemperature - 3200) < 100, qPrintable(QString::number(asShot->asShotTemperature)));
            QVERIFY(std::abs(gray.red() - gray.blue()) <= 3);
        }
        // Warmer and cooler, brighter and darker.
        RawDevelop::Settings settings = *asShot;
        settings.temperature = asShot->temperature + 2500;
        const QColor warm = RawDevelop::develop(path, settings).pixelColor(10, 20);
        QVERIFY2(warm.red() > warm.blue() + 20, qPrintable(warm.name()));
        settings.temperature = asShot->temperature - 1000;
        const QColor cool = RawDevelop::develop(path, settings).pixelColor(10, 20);
        QVERIFY2(cool.blue() > cool.red() + 20, qPrintable(cool.name()));
        settings = *asShot;
        settings.exposure = 1;
        QVERIFY(RawDevelop::develop(path, settings).pixelColor(10, 20).green() > gray.green() + 25);
        settings.exposure = -3;
        QVERIFY(RawDevelop::develop(path, settings).pixelColor(10, 20).green() < gray.green() / 2);
        QVERIFY(!settings.isAsShot());
        settings.reset();
        QVERIFY(settings.isAsShot());
        // A preview at most the size asked.
        const QImage small = RawDevelop::develop(path, *asShot, 16);
        QVERIFY(std::max(small.width(), small.height()) <= 16);
        // Imported developed: the choices come in with it.
        settings.exposure = 1;
        EditorSession session;
        QCOMPARE(session.importImage(path, std::nullopt, &settings), QString());
        QVERIFY(session.lastImportWasRaw());
        QVERIFY(session.activeLayer()->image.pixelColor(10, 20).green() > gray.green() + 25);
    }
};

QTEST_MAIN(CameraRawTests)
#include "CameraRawTests.moc"
