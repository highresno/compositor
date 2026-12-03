#include "document/BlendMath.h"
#include "document/EditorSession.h"
#include "document/Flatten.h"

#include <QTemporaryDir>
#include <QtTest>

using namespace pe;

namespace {

QImage solid(int w, int h, QColor color) {
    QImage image(w, h, QImage::Format_RGBA8888_Premultiplied);
    image.fill(color);
    return image;
}

Layer layerOf(const QImage& image, QPointF origin = {}, QSizeF size = {}) {
    Layer layer;
    layer.id = QUuid::createUuid();
    layer.name = QStringLiteral("Layer");
    layer.image = image;
    layer.transform.origin = origin;
    layer.transform.size = size.isEmpty() ? QSizeF(image.size()) : size;
    return layer;
}

Document docOf(int w, int h, QList<Layer> layers) {
    Document doc;
    doc.width = w;
    doc.height = h;
    doc.layers = std::move(layers);
    return doc;
}

QColor at(const Document& doc, int x, int y) {
    return flattenDocument(doc).convertToFormat(QImage::Format_RGBA8888).pixelColor(x, y);
}

bool near(QColor a, QColor b, int tolerance = 1) {
    return std::abs(a.red() - b.red()) <= tolerance && std::abs(a.green() - b.green()) <= tolerance &&
           std::abs(a.blue() - b.blue()) <= tolerance && std::abs(a.alpha() - b.alpha()) <= tolerance;
}

#define COMPARE_COLOR(actual, expected)                                                                              \
    QVERIFY2(near(actual, expected), qPrintable(QStringLiteral("got %1,%2,%3,%4 expected %5,%6,%7,%8")             \
                                                     .arg(actual.red()).arg(actual.green()).arg(actual.blue())       \
                                                     .arg(actual.alpha()).arg(expected.red()).arg(expected.green())  \
                                                     .arg(expected.blue()).arg(expected.alpha())))

float blendOne(BlendMode mode, float b, float s) {
    return blendColors(mode, Rgb{b, b, b}, Rgb{s, s, s}).r;
}

} // namespace

class FlattenTests : public QObject {
    Q_OBJECT

private slots:
    void blendFormulas_data() {
        QTest::addColumn<int>("mode");
        QTest::addColumn<float>("backdrop");
        QTest::addColumn<float>("source");
        QTest::addColumn<float>("expected");
        using B = BlendMode;
        QTest::newRow("multiply") << int(B::Multiply) << 0.5f << 0.5f << 0.25f;
        QTest::newRow("screen") << int(B::Screen) << 0.5f << 0.5f << 0.75f;
        QTest::newRow("darken") << int(B::Darken) << 0.3f << 0.6f << 0.3f;
        QTest::newRow("lighten") << int(B::Lighten) << 0.3f << 0.6f << 0.6f;
        // The original's check: over 40% grey, an 80% grey layer dodges to 100% and burns to 25%.
        QTest::newRow("colorDodge") << int(B::ColorDodge) << 0.4f << 0.8f << 1.0f;
        QTest::newRow("colorBurn") << int(B::ColorBurn) << 0.4f << 0.8f << 0.25f;
        QTest::newRow("linearBurn") << int(B::LinearBurn) << 0.7f << 0.6f << 0.3f;
        QTest::newRow("linearDodge") << int(B::LinearDodge) << 0.7f << 0.6f << 1.0f;
        QTest::newRow("overlay.dark") << int(B::Overlay) << 0.25f << 0.5f << 0.25f;
        QTest::newRow("hardLight.light") << int(B::HardLight) << 0.5f << 0.75f << 0.75f;
        QTest::newRow("softLight.mid") << int(B::SoftLight) << 0.5f << 0.5f << 0.5f;
        QTest::newRow("vividLight") << int(B::VividLight) << 0.5f << 0.75f << 1.0f;
        QTest::newRow("linearLight") << int(B::LinearLight) << 0.5f << 0.75f << 1.0f;
        QTest::newRow("pinLight.dark") << int(B::PinLight) << 0.8f << 0.25f << 0.5f;
        QTest::newRow("hardMix") << int(B::HardMix) << 0.6f << 0.6f << 1.0f;
        QTest::newRow("difference") << int(B::Difference) << 0.2f << 0.7f << 0.5f;
        QTest::newRow("exclusion") << int(B::Exclusion) << 0.5f << 0.5f << 0.5f;
        QTest::newRow("subtract") << int(B::Subtract) << 0.7f << 0.2f << 0.5f;
        QTest::newRow("divide") << int(B::Divide) << 0.25f << 0.5f << 0.5f;
    }

    void blendFormulas() {
        QFETCH(int, mode);
        QFETCH(float, backdrop);
        QFETCH(float, source);
        QFETCH(float, expected);
        QVERIFY(std::abs(blendOne(BlendMode(mode), backdrop, source) - expected) < 1e-4f);
    }

    void componentModesKeepTheRightParts() {
        const Rgb red{1, 0, 0}, gray{0.5f, 0.5f, 0.5f};
        const Rgb luminosity = blendColors(BlendMode::Luminosity, red, gray);
        QVERIFY(std::abs(0.3f * luminosity.r + 0.59f * luminosity.g + 0.11f * luminosity.b - 0.5f) < 1e-3f);
        const Rgb color = blendColors(BlendMode::Color, gray, red);
        QVERIFY(color.r > color.g && std::abs(color.g - color.b) < 1e-4f);
        const Rgb saturation = blendColors(BlendMode::Saturation, red, gray);
        QVERIFY(std::abs(saturation.r - saturation.g) < 1e-4f); // A gray source takes all saturation away.
    }

    void normalOpacityAndOrder() {
        Layer white = layerOf(solid(4, 4, Qt::white));
        Layer red = layerOf(solid(4, 4, Qt::red));
        red.opacity = 0.5;
        const Document doc = docOf(4, 4, {white, red});
        COMPARE_COLOR(at(doc, 1, 1), QColor(255, 128, 128));
    }

    void blendsAgainstTransparencyShowTheLayer() {
        Layer red = layerOf(solid(4, 4, Qt::red));
        red.blendMode = BlendMode::Multiply;
        COMPARE_COLOR(at(docOf(4, 4, {red}), 0, 0), QColor(Qt::red));
    }

    void multiplyOnTheCanvas() {
        Layer gray = layerOf(solid(2, 2, QColor(128, 128, 128)));
        Layer top = layerOf(solid(2, 2, QColor(128, 128, 128)));
        top.blendMode = BlendMode::Multiply;
        COMPARE_COLOR(at(docOf(2, 2, {gray, top}), 0, 0), QColor(64, 64, 64));
    }

    void placementScalesAndFlips() {
        QImage twoPixels(2, 1, QImage::Format_RGBA8888_Premultiplied);
        twoPixels.setPixelColor(0, 0, Qt::red);
        twoPixels.setPixelColor(1, 0, Qt::blue);
        Layer layer = layerOf(twoPixels, QPointF(0, 0), QSizeF(8, 4));
        layer.transform.sampling = Sampling::Nearest;
        layer.transform.flipX = true;
        const Document doc = docOf(8, 4, {layer});
        COMPARE_COLOR(at(doc, 1, 2), QColor(Qt::blue));
        COMPARE_COLOR(at(doc, 6, 2), QColor(Qt::red));

        Layer small = layerOf(solid(1, 1, Qt::green), QPointF(2, 2), QSizeF(2, 2));
        small.transform.sampling = Sampling::Nearest;
        const Document placed = docOf(6, 6, {small});
        COMPARE_COLOR(at(placed, 3, 3), QColor(Qt::green));
        QCOMPARE(at(placed, 0, 0).alpha(), 0);
        QCOMPARE(at(placed, 5, 5).alpha(), 0);
    }

    void rotationTurnsClockwise() {
        // A 4x2 bar rotated 90 degrees about its center stands upright.
        Layer bar = layerOf(solid(4, 2, Qt::black), QPointF(2, 3), QSizeF(4, 2));
        bar.transform.rotation = 90;
        bar.transform.sampling = Sampling::Nearest;
        const Document doc = docOf(8, 8, {bar});
        QCOMPARE(at(doc, 4, 2).alpha(), 255);
        QCOMPARE(at(doc, 2, 4).alpha(), 0);
    }

    void masksHide() {
        Layer red = layerOf(solid(4, 4, Qt::red));
        QImage mask(4, 4, QImage::Format_Grayscale8);
        mask.fill(0);
        red.mask = LayerMask{mask, true};
        QCOMPARE(at(docOf(4, 4, {red}), 1, 1).alpha(), 0);
        red.mask->enabled = false;
        COMPARE_COLOR(at(docOf(4, 4, {red}), 1, 1), QColor(Qt::red));
    }

    void foldersPassThroughWithOpacityAndVisibility() {
        Layer folder;
        folder.id = QUuid::createUuid();
        folder.name = QStringLiteral("Folder");
        folder.isGroup = true;
        folder.opacity = 0.5;
        folder.transform.size = QSizeF(4, 4);
        Layer white = layerOf(solid(4, 4, Qt::white));
        Layer black = layerOf(solid(4, 4, Qt::black));
        black.parentID = folder.id;
        Document doc = docOf(4, 4, {white, folder, black});
        COMPARE_COLOR(at(doc, 0, 0), QColor(128, 128, 128));
        doc.layers[1].visible = false;
        COMPARE_COLOR(at(doc, 0, 0), QColor(Qt::white));
    }

    void clippingFollowsTheBase() {
        Layer base = layerOf(solid(2, 2, Qt::white), QPointF(0, 0));
        Layer clipped = layerOf(solid(4, 4, Qt::red));
        clipped.maskSourceID = base.id;
        Document doc = docOf(4, 4, {base, clipped});
        COMPARE_COLOR(at(doc, 1, 1), QColor(Qt::red));
        QCOMPARE(at(doc, 3, 3).alpha(), 0);
        doc.layers[0].visible = false;
        QCOMPARE(at(doc, 1, 1).alpha(), 0);
    }

    void importAndExport() {
        QTemporaryDir dir;
        const QString source = dir.filePath(QStringLiteral("photo.png"));
        QImage image = solid(6, 3, QColor(10, 20, 30));
        image.setDotsPerMeterX(int(300 / 0.0254));
        image.setDotsPerMeterY(int(300 / 0.0254));
        QVERIFY(image.save(source));

        EditorSession session;
        QCOMPARE(session.importImage(source), QString());
        QCOMPARE(session.document()->size(), QSize(6, 3));
        QCOMPARE(session.document()->layers[0].name, QStringLiteral("photo"));
        QVERIFY(qAbs(session.document()->resolution - 300) < 0.1);

        QCOMPARE(session.importImage(source), QString());
        QCOMPARE(session.document()->layers.size(), 2);
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Import"));

        const QString exported = dir.filePath(QStringLiteral("out.png"));
        QCOMPARE(session.exportPng(exported), QString());
        const QImage back(exported);
        QCOMPARE(back.size(), QSize(6, 3));
        COMPARE_COLOR(back.pixelColor(2, 1), QColor(10, 20, 30));
        QVERIFY(qAbs(back.dotsPerMeterX() * 0.0254 - 300) < 1);

        QVERIFY(!session.importImage(dir.filePath(QStringLiteral("missing.png"))).isEmpty());
    }
};

QTEST_GUILESS_MAIN(FlattenTests)
#include "FlattenTests.moc"
