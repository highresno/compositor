#include "TestCmykProfile.h"
#include "document/Cmyk.h"
#include "document/Document.h"
#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "document/Gif.h"
#include "document/ImageExport.h"
#include "document/ImageImport.h"
#include "document/InkFiles.h"
#include "document/PsdExport.h"
#include "document/PsdImport.h"
#include "document/Vector.h"

#include <QBuffer>
#include <QImageReader>
#include <QtEndian>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace pe;

namespace {
QUuid addLayer(EditorSession& session, const QString& name, const QRect& rect, QColor color) {
    session.addBlankLayer();
    const QUuid id = session.activeLayer()->id;
    session.edit("Paint", [&](Document& doc) {
        Layer* layer = doc.layer(id);
        layer->name = name;
        layer->image = QImage(rect.size(), QImage::Format_RGBA8888_Premultiplied);
        layer->image.fill(color);
        layer->transform.origin = rect.topLeft();
        layer->transform.size = rect.size();
    });
    return id;
}

quint16 u16(const QByteArray& data, int at) { return qFromLittleEndian<quint16>(data.constData() + at); }
quint32 u32(const QByteArray& data, int at) { return qFromLittleEndian<quint32>(data.constData() + at); }
} // namespace

class ExportTests : public QObject {
    Q_OBJECT
private slots:
    void cmykProfilesAreRecognized() {
        QStandardPaths::setTestModeEnabled(true);
        const QByteArray icc = testing::cmykProfile("Press Test");
        const auto profile = CmykProfile::make(QStringLiteral("press"), icc);
        QVERIFY(profile);
        // An RGB profile isn't one.
        cmsHPROFILE srgb = cmsCreate_sRGBProfile();
        cmsUInt32Number size = 0;
        cmsSaveProfileToMem(srgb, nullptr, &size);
        QByteArray rgb(int(size), Qt::Uninitialized);
        cmsSaveProfileToMem(srgb, rgb.data(), &size);
        cmsCloseProfile(srgb);
        QVERIFY(!CmykProfile::make(QStringLiteral("srgb"), rgb));
        QVERIFY(!Cmyk::embedded(rgb));
        // Embedded, it's named as it names itself; adopted, it's kept and chosen.
        const auto embedded = Cmyk::embedded(icc);
        QVERIFY(embedded);
        QCOMPARE(embedded->name, QString("Press Test"));
        Cmyk::adopt(*embedded);
        QVERIFY(QFile::exists(QDir(Cmyk::loadedFolder()).filePath(QStringLiteral("Press Test.icc"))));
        QCOMPARE(Cmyk::chosen()->name, QString("Press Test"));
        QDir(Cmyk::loadedFolder()).removeRecursively();
    }

    void proofingShowsWhatPrintingCanReach() {
        const auto profile = CmykProfile::make(QStringLiteral("press"), testing::cmykProfile());
        const auto lookups = Cmyk::proofLookups(*profile);
        QVERIFY(lookups);
        QImage image(3, 1, QImage::Format_ARGB32_Premultiplied);
        image.setPixel(0, 0, qRgba(255, 0, 0, 255));   // Too saturated to print.
        image.setPixel(1, 0, qRgba(128, 128, 128, 255)); // A gray prints as it is.
        image.setPixel(2, 0, qRgba(0, 0, 0, 0));       // Clear: the paper.
        const QImage proof = Cmyk::applyLookup(image, lookups->proof);
        const QColor red = proof.pixelColor(0, 0);
        QVERIFY2(red.red() < 245 && red.green() > 20, qPrintable(red.name())); // Duller.
        QVERIFY(std::abs(proof.pixelColor(1, 0).red() - 128) <= 6);
        QVERIFY(proof.pixelColor(2, 0).red() >= 250 && proof.pixelColor(2, 0).alpha() == 255);
        // The gamut warning marks the red gray and leaves the gray as it is.
        const QImage marked = Cmyk::applyLookup(image, lookups->marked);
        QCOMPARE(marked.pixelColor(0, 0), QColor(128, 128, 128));
        QVERIFY(std::abs(marked.pixelColor(1, 0).red() - 128) <= 2);
    }

    void cmykFilesComeInThroughTheirProfile() {
#if QT_VERSION < QT_VERSION_CHECK(6, 8, 0)
        QSKIP("Qt hands CMYK pictures over as ink from 6.8 on.");
#else
        const auto profile = CmykProfile::make(QStringLiteral("Test CMYK"), testing::cmykProfile());
        QVERIFY(profile);
        QImage source(40, 30, QImage::Format_ARGB32_Premultiplied);
        source.fill(QColor(128, 128, 128));
        for (int y = 0; y < 30; ++y)
            for (int x = 0; x < 20; ++x) source.setPixel(x, y, qRgb(200, 60, 60));
        const Cmyk::InkImage ink = Cmyk::convert(source, *profile, Qt::white);
        const QImage expected = Cmyk::toRgb(ink, *profile);
        QTemporaryDir folder;
        const QList<std::pair<QString, QByteArray>> files = {{folder.filePath("ink.jpg"), InkFiles::jpeg(ink, 1.0, profile->data)},
                                                             {folder.filePath("ink.tif"), InkFiles::tiff(ink, profile->data, 300)}};
        for (const auto& [path, data] : files) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(data);
            file.close();
            const ImageImport::Result result = ImageImport::decode(path, std::nullopt, 1'000'000'000);
            QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
            QVERIFY2(result.cmykProfile.has_value(), qPrintable(path));
            QCOMPARE(result.cmykProfile->name, QString("Test CMYK"));
            const QImage picture = result.pictures.first().image.convertToFormat(QImage::Format_ARGB32);
            for (const QPoint at : {QPoint(5, 5), QPoint(30, 20)}) {
                const QColor got = picture.pixelColor(at), want = expected.pixelColor(at);
                const int off = std::max({std::abs(got.red() - want.red()), std::abs(got.green() - want.green()), std::abs(got.blue() - want.blue())});
                QVERIFY2(off <= 8, qPrintable(QStringLiteral("%1 at %2,%3: %4 for %5").arg(path).arg(at.x()).arg(at.y()).arg(got.name(), want.name())));
            }
        }
#endif
    }

    void cmykExportsCarryTheirInks() {
        const auto profile = CmykProfile::make(QStringLiteral("press"), testing::cmykProfile());
        Document document;
        document.width = 40, document.height = 24;
        document.resolution = 300;
        QImage flattened(40, 24, QImage::Format_ARGB32_Premultiplied);
        flattened.fill(Qt::white);
        for (int y = 0; y < 24; ++y)
            for (int x = 0; x < 20; ++x) flattened.setPixel(x, y, qRgb(20, 20, 20));
        ExportSettings settings;
        settings.width = 40, settings.height = 24;
        settings.cmyk = profile;
        // JPEG: Adobe's marker, the profile, and pixels any reader decodes.
        settings.format = ExportFormat::JPEG;
        ExportResult result = ImageExport::encode(document, flattened, settings);
        QCOMPARE(result.error, QString());
        QVERIFY(result.data.startsWith("\xFF\xD8"));
        QVERIFY(result.data.contains("Adobe"));
        QVERIFY(result.data.contains("ICC_PROFILE"));
        const QImage decoded = QImage::fromData(result.data, "jpeg");
        QCOMPARE(decoded.size(), QSize(40, 24));
        QVERIFY2(qGray(decoded.pixel(30, 12)) > 235, qPrintable(decoded.pixelColor(30, 12).name()));
        QVERIFY2(qGray(decoded.pixel(5, 12)) < 70, qPrintable(decoded.pixelColor(5, 12).name()));
        QCOMPARE(result.preview.size(), QSize(40, 24));
        QVERIFY(qGray(result.preview.pixel(30, 12)) > 240);
        // TIFF: separated, four samples, the profile in its tag.
        settings.format = ExportFormat::TIFF;
        result = ImageExport::encode(document, flattened, settings);
        QCOMPARE(result.error, QString());
        QVERIFY(result.data.startsWith("II"));
        const quint32 ifd = u32(result.data, 4);
        const int entries = u16(result.data, int(ifd));
        QHash<int, quint32> tags;
        for (int i = 0; i < entries; ++i) {
            const int at = int(ifd) + 2 + i * 12;
            tags.insert(u16(result.data, at), u16(result.data, at + 2) == 3 ? u16(result.data, at + 8) : u32(result.data, at + 8));
        }
        QCOMPARE(tags.value(262), quint32(5));
        QCOMPARE(tags.value(277), quint32(4));
        QCOMPARE(result.data.mid(int(tags.value(34675)), profile->data.size()), profile->data);
        // PDF: one page at the print size, the picture in the profile's inks.
        settings.format = ExportFormat::PDF;
        result = ImageExport::encode(document, flattened, settings);
        QCOMPARE(result.error, QString());
        QVERIFY(result.data.startsWith("%PDF-1.4"));
        QVERIFY(result.data.contains("/ICCBased"));
        QVERIFY(result.data.contains("/MediaBox [0 0 9.6000 5.7600]"));
        QVERIFY(result.data.trimmed().endsWith("%%EOF"));
    }

    void photoshopFilesKeepTheLayers() {
        EditorSession session;
        session.newDocument(80, 60, 144, QColor(Qt::white));
        const QUuid base = addLayer(session, "Base", QRect(10, 10, 40, 30), QColor(200, 40, 40));
        const QUuid over = addLayer(session, "Över", QRect(20, 20, 40, 30), QColor(40, 40, 200));
        session.edit("Look", [&](Document& doc) {
            Layer* layer = doc.layer(over);
            layer->opacity = 0.5;
            layer->blendMode = BlendMode::Multiply;
            layer->maskSourceID = base;
            LayerMask mask;
            mask.pixels = QImage(layer->image.size(), QImage::Format_Grayscale8);
            mask.pixels.fill(255);
            for (int y = 0; y < mask.pixels.height(); ++y) memset(mask.pixels.scanLine(y), 0, 10);
            layer->mask = mask;
        });
        session.selectLayers({base, over}, over);
        session.groupSelectedLayers();
        QVERIFY(PsdExport::summary(*session.document()).isEmpty());
        const ExportResult written = ImageExport::encode(*session.document(), flattenDocument(*session.document()),
                                                         ExportSettings{.format = ExportFormat::PSD});
        QCOMPARE(written.error, QString());
        QVERIFY(written.data.startsWith("8BPS"));
        QCOMPARE(written.preview.size(), QSize(80, 60));
        // Read back as Photoshop would.
        const PsdImport::Result read = PsdImport::read(written.data, "Out.psd", 1'000'000);
        QCOMPARE(read.error, QString());
        const Document& doc = read.boards.first().document;
        QCOMPARE(doc.resolution, 144.0);
        const auto named = [&](const QString& name) -> const Layer* {
            for (const Layer& layer : doc.layers)
                if (layer.name == name) return &layer;
            return nullptr;
        };
        const Layer* folder = nullptr;
        for (const Layer& layer : doc.layers)
            if (layer.isGroup) folder = &layer;
        QVERIFY(folder);
        const Layer* readOver = named("Över");
        const Layer* readBase = named("Base");
        QVERIFY(readOver && readBase);
        QCOMPARE(readOver->parentID, folder->id);
        QCOMPARE(readOver->blendMode, BlendMode::Multiply);
        QVERIFY(std::abs(readOver->opacity - 0.5) < 0.01);
        QCOMPARE(readOver->maskSourceID, readBase->id);
        QVERIFY(readOver->mask.has_value());
        QCOMPARE(readOver->transform.origin, QPointF(20, 20));
        QCOMPARE(readOver->image.pixelColor(5, 5), QColor(40, 40, 200));
        QCOMPARE(readBase->transform.origin, QPointF(10, 10));
        // And the whole looks the same.
        const QImage before = flattenDocument(*session.document()), after = flattenDocument(doc);
        for (QPoint p : {QPoint(15, 15), QPoint(25, 25), QPoint(35, 25), QPoint(70, 50)})
            QVERIFY2(std::abs(qRed(before.pixel(p)) - qRed(after.pixel(p))) <= 2 && std::abs(qBlue(before.pixel(p)) - qBlue(after.pixel(p))) <= 2,
                     qPrintable(QString("%1,%2").arg(p.x()).arg(p.y())));
    }

    void photoshopFilesKeepShapesAndVectorMasks() {
        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        const QUuid shape = addLayer(session, "Triangle", QRect(0, 0, 100, 80), QColor(0, 0, 0, 0));
        const QUuid photo = addLayer(session, "Photo", QRect(0, 0, 100, 80), QColor(30, 160, 60));
        VectorPath triangle;
        VectorContour contour;
        for (QPointF p : {QPointF(20, 10), QPointF(80, 30), QPointF(30, 70)}) contour.nodes.append(VectorNode{p, p, p});
        contour.closed = true;
        triangle.contours.append(contour);
        VectorPath round;
        round = VectorPath::fromPainterPath([] { QPainterPath p; p.addEllipse(QRectF(10, 10, 60, 50)); return p; }());
        session.edit("Vectors", [&](Document& doc) {
            QVERIFY(placeVector(*doc.layer(shape), triangle, VectorStyle::filled(QColor(200, 30, 30))));
            setVectorMask(*doc.layer(photo), round, false);
        });
        const QByteArray data = PsdExport::write(*session.document()).data;
        const PsdImport::Result read = PsdImport::read(data, "Vector.psd", 1'000'000);
        QCOMPARE(read.error, QString());
        const Document& doc = read.boards.first().document;
        const Layer* readShape = nullptr;
        const Layer* readPhoto = nullptr;
        for (const Layer& layer : doc.layers) {
            if (layer.name == "Triangle") readShape = &layer;
            if (layer.name == "Photo") readPhoto = &layer;
        }
        QVERIFY(readShape && readPhoto);
        const std::optional<VectorObject> object = liveVector(*readShape);
        QVERIFY(object.has_value());
        QCOMPARE(object->style.fills.size(), 1);
        QCOMPARE(object->style.fills.first().color.red(), 200);
        const VectorPath back = documentPath(*readShape);
        QCOMPARE(back.contours.size(), 1);
        QCOMPARE(back.contours.first().nodes.size(), 3);
        QVERIFY(back.contours.first().closed);
        for (int i = 0; i < 3; ++i) {
            const QPointF delta = back.contours.first().nodes[i].point - contour.nodes[i].point;
            QVERIFY2(std::abs(delta.x()) < 0.01 && std::abs(delta.y()) < 0.01, qPrintable(QString::number(i)));
        }
        const std::optional<VectorPath> mask = vectorMask(*readPhoto);
        QVERIFY(mask.has_value());
        QVERIFY(!vectorMaskEnabled(*readPhoto));
        const QRectF box = mask->bounds();
        QVERIFY2(std::abs(box.left() - 10) < 0.05 && std::abs(box.width() - 60) < 0.05, qPrintable(QString::number(box.width())));
    }

    void photoshopFilesSayWhatChanges() {
        EditorSession session;
        session.newDocument(40, 40, 72, QColor(Qt::white));
        session.addAdjustmentLayer(AdjustmentKind::Invert);
        QVERIFY(PsdExport::summary(*session.document()).contains("Adjustment layers left out"));
    }
    void straightPngKeepsColorUnderClearPixels() {
        QImage image(2, 1, QImage::Format_RGBA8888);
        image.setPixelColor(0, 0, QColor(200, 100, 50, 0)); // Color with no coverage: a packed texture needs it.
        image.setPixelColor(1, 0, QColor(10, 20, 30, 128));
        const QByteArray png = ImageExport::straightPng(image, 144);
        QVERIFY(png.startsWith("\x89PNG"));
        QImage read = QImage::fromData(png, "png").convertToFormat(QImage::Format_RGBA8888);
        QCOMPARE(read.size(), QSize(2, 1));
        const uchar* row = read.constScanLine(0);
        QCOMPARE(int(row[0]), 200);
        QCOMPARE(int(row[1]), 100);
        QCOMPARE(int(row[3]), 0);
        QCOMPARE(int(row[6]), 30);
        QCOMPARE(int(row[7]), 128);
        QCOMPARE(qRound(read.dotsPerMeterX() * 0.0254), 144);
    }

    void tiffIsBaselineAndDeflated() {
        QImage image(3, 2, QImage::Format_RGBA8888);
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 3; ++x) image.setPixelColor(x, y, QColor(x * 80, y * 100, 7, 255 - x));
        const QByteArray tiff = ImageExport::tiff(image, 300);
        QVERIFY(tiff.startsWith("II*"));
        const quint32 ifd = u32(tiff, 4);
        const int count = u16(tiff, int(ifd));
        QHash<int, quint32> tags;
        for (int i = 0; i < count; ++i) {
            const int at = int(ifd) + 2 + i * 12;
            const quint16 type = u16(tiff, at + 2);
            tags.insert(u16(tiff, at), type == 3 && u32(tiff, at + 4) == 1 ? u16(tiff, at + 8) : u32(tiff, at + 8));
        }
        QCOMPARE(tags.value(256), 3u);
        QCOMPARE(tags.value(257), 2u);
        QCOMPARE(tags.value(259), 8u);   // Deflate.
        QCOMPARE(tags.value(317), 2u);   // Predictor.
        QCOMPARE(tags.value(338), 2u);   // Straight alpha.
        QCOMPARE(u32(tiff, int(tags.value(282))) / u32(tiff, int(tags.value(282)) + 4), 300u);
        // The strip inflates back to the pixels once the differences are added up.
        QByteArray stream = tiff.mid(int(tags.value(273)), int(tags.value(279)));
        QByteArray sized(4, 0);
        qToBigEndian<quint32>(3 * 2 * 4, sized.data());
        QByteArray raw = qUncompress(sized + stream);
        QCOMPARE(raw.size(), 24);
        for (int y = 0; y < 2; ++y)
            for (int x = 1; x < 3; ++x)
                for (int c = 0; c < 4; ++c) raw[y * 12 + x * 4 + c] = char(quint8(raw[y * 12 + x * 4 + c] + raw[y * 12 + (x - 1) * 4 + c]));
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(image.constBits()), 24), raw);
    }

    void formatsEncodeAtTheChosenSize() {
        EditorSession session;
        session.newDocument(100, 50, 72, std::nullopt);
        addLayer(session, "Red", QRect(0, 0, 50, 50), Qt::red);
        const Document& document = *session.document();
        const QImage flat = flattenDocument(document);
        ExportSettings settings;
        settings.width = 40;
        settings.height = 20;

        settings.format = ExportFormat::PNG;
        ExportResult png = ImageExport::encode(document, flat, settings);
        QVERIFY(png.error.isEmpty());
        QImage read = QImage::fromData(png.data, "png");
        QCOMPARE(read.size(), QSize(40, 20));
        QCOMPARE(read.pixelColor(35, 10).alpha(), 0); // Transparency kept.

        settings.format = ExportFormat::JPEG;
        settings.quality = 0.9;
        settings.background = QColor(0, 0, 255);
        ExportResult jpeg = ImageExport::encode(document, flat, settings);
        QVERIFY(jpeg.data.startsWith("\xFF\xD8"));
        QCOMPARE(jpeg.preview.size(), QSize(40, 20));
        QVERIFY(jpeg.preview.pixelColor(35, 10).blue() > 200); // The background fills the clear half.
        QVERIFY(jpeg.preview.pixelColor(5, 10).red() > 200);
        settings.quality = 0.1;
        QVERIFY(ImageExport::encode(document, flat, settings).data.size() < jpeg.data.size());

        settings.format = ExportFormat::PDF;
        ExportResult pdf = ImageExport::encode(document, flat, settings);
        QVERIFY(pdf.error.isEmpty());
        QVERIFY(pdf.data.startsWith("%PDF"));
        QCOMPARE(pdf.preview.pixelColor(35, 10), QColor(0, 0, 255));

        settings.format = ExportFormat::TIFF;
        QVERIFY(ImageExport::encode(document, flat, settings).data.startsWith("II*"));

        // Too large is refused, with the limits.
        settings.width = DocumentLimits::maxSide + 1;
        QVERIFY(!ImageExport::encode(document, flat, settings).error.isEmpty());
        QCOMPARE(ImageExport::scaledSize(QSize(100, 50), 0.5), QSize(50, 25));
        QVERIFY(qint64(ImageExport::scaledSize(QSize(20000, 10000), 4).width()) * ImageExport::scaledSize(QSize(20000, 10000), 4).height() <= DocumentLimits::maxSurfacePixels);
    }

    void channelPackReadsLayersAsGray() {
        EditorSession session;
        session.newDocument(4, 2, 72, std::nullopt);
        const QUuid white = addLayer(session, "R", QRect(0, 0, 2, 2), Qt::white);
        const QUuid red = addLayer(session, "Other", QRect(0, 0, 4, 2), Qt::red);
        session.edit("Hide", [&](Document& doc) { doc.layer(white)->visible = false; });
        const Document& document = *session.document();
        // A layer named for a channel is picked for it; alpha starts white, the rest black.
        QCOMPARE(ImageExport::defaultChannelSource(0, document), (ChannelSource{ChannelSource::Layer, white}));
        QCOMPARE(ImageExport::defaultChannelSource(1, document).kind, ChannelSource::Black);
        QCOMPARE(ImageExport::defaultChannelSource(3, document).kind, ChannelSource::White);
        ExportSettings settings;
        settings.format = ExportFormat::ChannelPack;
        settings.channels = {{ChannelSource::Layer, white}, {ChannelSource::Layer, red}, {ChannelSource::Black, {}}, {ChannelSource::Black, {}}};
        const ExportResult packed = ImageExport::encode(document, flattenDocument(document), settings);
        QVERIFY(packed.error.isEmpty());
        QImage read = QImage::fromData(packed.data, "png").convertToFormat(QImage::Format_RGBA8888);
        const uchar* row = read.constScanLine(0);
        // Red: the hidden white layer still read, on its own; black where it has no pixels.
        QCOMPARE(int(row[0]), 255);
        QCOMPARE(int(row[8]), 0);
        // Green: pure red's brightness; alpha 0 everywhere and the color kept anyway.
        QCOMPARE(int(row[1]), 54);
        QCOMPARE(int(row[3]), 0);
    }

    void splitChannelsMakesFourGrayLayers() {
        EditorSession session;
        session.newDocument(40, 30, 72, std::nullopt);
        const QUuid id = addLayer(session, "Texture", QRect(0, 0, 40, 30), QColor(200, 100, 50, 128));
        session.selectLayers({id}, id);
        QVERIFY(session.canSplitChannels());
        session.splitChannels();
        QCOMPARE(session.history().undoLabel(), QString("Split Channels"));
        const Document& doc = *session.document();
        const Layer* group = nullptr;
        for (const Layer& layer : doc.layers) if (layer.isGroup && layer.name == "Texture") group = &layer;
        QVERIFY(group);
        QVERIFY(!doc.layer(id));
        QStringList names;
        QList<int> values;
        for (const Layer& layer : doc.layers)
            if (layer.parentID == group->id) {
                names << layer.name;
                values << qRed(layer.image.pixel(5, 5));
                QCOMPARE(qAlpha(layer.image.pixel(5, 5)), 255);
            }
        // Bottom to top in the list: Alpha, Blue, Green, Red.
        QCOMPARE(names, QStringList({"Alpha", "Blue", "Green", "Red"}));
        QCOMPARE(values.at(0), 128);
        QVERIFY(std::abs(values.at(1) - 50) <= 2 && std::abs(values.at(2) - 100) <= 2 && std::abs(values.at(3) - 200) <= 2);
        QCOMPARE(doc.layer(doc.activeLayerID)->name, QString("Red"));
        // Channel Pack finds them by name.
        QCOMPARE(ImageExport::defaultChannelSource(0, doc).layer, doc.activeLayerID);
        session.selectLayers({group->id}, group->id);
        QVERIFY(!session.canSplitChannels());
    }

    void layerPngIsTrimmedToItsPixels() {
        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        const QUuid id = addLayer(session, "Box", QRect(10, 20, 30, 15), Qt::red);
        const QByteArray png = ImageExport::layerPng(*session.document(), id);
        QImage image;
        QVERIFY(image.loadFromData(png, "PNG"));
        QCOMPARE(image.size(), QSize(30, 15));
        QCOMPARE(image.pixelColor(3, 3), QColor(Qt::red));
        session.addBlankLayer();
        QVERIFY(ImageExport::layerPng(*session.document(), session.activeLayer()->id).isEmpty());
    }
    void gifEncodesAndDecodes() {
        QList<QImage> frames;
        for (QColor color : {QColor(Qt::red), QColor(Qt::green), QColor(Qt::blue)}) {
            QImage frame(40, 30, QImage::Format_RGBA8888);
            frame.fill(color);
            for (int x = 0; x < 10; ++x) frame.setPixelColor(x, 0, Qt::transparent);
            // A gradient, so the palette has to reduce.
            for (int x = 0; x < 40; ++x)
                for (int y = 20; y < 30; ++y) frame.setPixelColor(x, y, QColor(x * 6, y * 8, 255 - x * 6));
            frames.append(frame);
        }
        const QByteArray gif = Gif::encode(frames, {0.05, 0.1, 0.2});
        QBuffer buffer;
        buffer.setData(gif);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer, "gif");
        QCOMPARE(reader.imageCount(), 3);
        const QImage first = reader.read();
        QCOMPARE(first.size(), QSize(40, 30));
        QCOMPARE(reader.nextImageDelay(), 50);
        QCOMPARE(first.pixelColor(20, 10), QColor(Qt::red));
        QCOMPARE(first.pixelColor(2, 0).alpha(), 0);
        const QColor shaded = first.pixelColor(30, 25), wanted(180, 200, 75);
        QVERIFY2(std::abs(shaded.red() - wanted.red()) < 24 && std::abs(shaded.green() - wanted.green()) < 24, qPrintable(shaded.name()));
        QCOMPARE(reader.read().pixelColor(20, 10), QColor(Qt::green));
    }

    void gifLayersKeepTheirFrames() {
        QList<QImage> frames;
        for (QColor color : {QColor(Qt::red), QColor(Qt::green), QColor(Qt::blue)}) {
            QImage frame(20, 10, QImage::Format_RGBA8888);
            frame.fill(color);
            frames.append(frame);
        }
        QTemporaryDir folder;
        const QString path = folder.filePath("Anim.gif");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(Gif::encode(frames, {0.1, 0.1, 0.3}));
        file.close();
        EditorSession session;
        QCOMPARE(session.importImage(path), QString());
        const Layer* layer = session.gifLayer();
        QVERIFY(layer);
        QCOMPARE(Gif::frames(*layer).size(), qsizetype(3));
        QCOMPARE(Gif::uniformDelay(*layer), 0.1);
        QCOMPARE(layer->image.pixelColor(5, 5), QColor(Qt::red));
        // Painting the first frame, then showing another: each keeps its own pixels.
        session.edit("Paint", [&](Document& doc) { doc.layer(layer->id)->image.fill(Qt::white); });
        QVERIFY(session.selectGifFrame(2));
        QCOMPARE(session.activeLayer()->image.pixelColor(5, 5), QColor(Qt::blue));
        QVERIFY(session.selectGifFrame(0));
        QCOMPARE(session.activeLayer()->image.pixelColor(5, 5), QColor(Qt::white));
        // Duplicate, delete, retime.
        session.duplicateGifFrame(0);
        QCOMPARE(session.history().undoLabel(), QString("Duplicate GIF Frame"));
        QList<Gif::Frame> order = Gif::frames(*session.activeLayer());
        QCOMPARE(order.size(), qsizetype(4));
        QCOMPARE(order[1].index, 3);
        QCOMPARE(Gif::selectedFrame(*session.activeLayer()), 3);
        QCOMPARE(session.activeLayer()->image.pixelColor(5, 5), QColor(Qt::white));
        session.deleteGifFrame(1);
        QCOMPARE(session.history().undoLabel(), QString("Delete GIF Frame"));
        order = Gif::frames(*session.activeLayer());
        QCOMPARE(order.size(), qsizetype(3));
        QCOMPARE(order[1].index, 3);
        session.setGifTiming(true, 0.25);
        QCOMPARE(Gif::frames(*session.activeLayer()).first().delay, 0.25);
        session.undo();
        QCOMPARE(Gif::frames(*session.activeLayer()).last().delay, 0.3);
        // Saved and opened: the frames, their paint and their order come back.
        session.selectGifFrame(3);
        QCOMPARE(Gif::selectedFrame(*session.activeLayer()), 3);
        session.edit("Paint", [&](Document& doc) { doc.layer(doc.activeLayerID)->image.fill(Qt::black); });
        const QString project = folder.filePath("Anim.comp");
        QCOMPARE(session.save(project), QString());
        EditorSession reopened;
        QCOMPARE(reopened.open(project), QString());
        const Layer* back = reopened.document()->layer(session.activeLayer()->id);
        QVERIFY(back && Gif::isAnimated(*back));
        QCOMPARE(Gif::frames(*back).size(), qsizetype(3));
        QCOMPARE(Gif::frameImage(*back, 0).pixelColor(5, 5), QColor(Qt::white));
        QCOMPARE(Gif::frameImage(*back, 3).pixelColor(5, 5), QColor(Qt::black));
        // Exported as an animated GIF, a frame each.
        QVERIFY(canExportGif(*reopened.document()));
        ExportSettings settings;
        settings.format = ExportFormat::GIF;
        settings.width = 20, settings.height = 10;
        const ExportResult result = ImageExport::encode(*reopened.document(), flattenDocument(*reopened.document()), settings);
        QCOMPARE(result.error, QString());
        QBuffer buffer;
        buffer.setData(result.data);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer, "gif");
        QCOMPARE(reader.imageCount(), 3);
        QCOMPARE(reader.read().pixelColor(5, 5), QColor(Qt::white));
        QVERIFY(result.data.contains("NETSCAPE2.0")); // Loops forever.
        QCOMPARE(gifSummary(*reopened.document()), QString("3 frames · 0.5 s"));
        settings.gifLoopsForever = false;
        QVERIFY(!ImageExport::encode(*reopened.document(), flattenDocument(*reopened.document()), settings).data.contains("NETSCAPE2.0"));
    }

    void gifOfAStillCanvasAndSixteenBitPng() {
        // Without a GIF layer, a single frame of the canvas: clear pixels stay clear, or take the background.
        Document document;
        document.width = 8, document.height = 4;
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.image = QImage(4, 4, QImage::Format_RGBA64_Premultiplied);
        layer.image.fill(QColor::fromRgba64(30000, 0, 0, 65535));
        layer.transform.size = QSizeF(4, 4);
        document.layers.append(layer);
        QVERIFY(canExportGif(document));
        QCOMPARE(gifSummary(document), QString("1 frame · Still canvas"));
        ExportSettings settings;
        settings.format = ExportFormat::GIF;
        const QImage flat = flattenDocument(document);
        ExportResult result = ImageExport::encode(document, flat, settings);
        QCOMPARE(result.error, QString());
        QImage read = QImage::fromData(result.data, "gif");
        QCOMPARE(read.size(), QSize(8, 4));
        QCOMPARE(qAlpha(read.pixel(6, 2)), 0);
        settings.gifKeepsTransparency = false;
        settings.background = Qt::blue;
        read = QImage::fromData(ImageExport::encode(document, flat, settings).data, "gif");
        QCOMPARE(read.pixelColor(6, 2), QColor(Qt::blue));
        // A 16-bit PNG keeps the 16-bit layer's precision; off, 8 bits.
        settings = ExportSettings();
        settings.format = ExportFormat::PNG;
        QCOMPARE(QImage::fromData(ImageExport::encode(document, flat, settings).data, "png").depth(), 32);
        settings.sixteenBit = true;
        const QImage deep = QImage::fromData(ImageExport::encode(document, flat, settings).data, "png");
        QCOMPARE(deep.depth(), 64);
        QCOMPARE(deep.pixelColor(1, 1).rgba64().red(), quint16(30000));
    }
};

QTEST_GUILESS_MAIN(ExportTests)
#include "ExportTests.moc"
