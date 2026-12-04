#include "document/EditorSession.h"
#include "document/Navigation.h"
#include "document/Viewport.h"
#include "document/ProjectStore.h"
#include "document/Autosave.h"
#include "document/Hdr.h"
#include "document/Flatten.h"
#include "document/ImageExport.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

using namespace pe;

namespace {

QImage solid(int w, int h, QColor color) {
    QImage image(w, h, QImage::Format_RGBA8888_Premultiplied);
    image.fill(color);
    return image;
}

Layer pixelLayer(const QString& name, const QImage& image) {
    Layer layer;
    layer.id = QUuid::createUuid();
    layer.name = name;
    layer.image = image;
    layer.transform.size = QSizeF(image.width(), image.height());
    return layer;
}

// Writes a package by hand, as another program (or the macOS app) would.
void writePackage(const QString& path, const QJsonObject& manifest, const QMap<QString, QByteArray>& images = {}) {
    QDir().mkpath(path + QStringLiteral("/images"));
    QFile file(path + QStringLiteral("/manifest.json"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QJsonDocument(manifest).toJson());
    for (auto it = images.begin(); it != images.end(); ++it) {
        QFile image(path + QStringLiteral("/images/") + it.key());
        QVERIFY(image.open(QIODevice::WriteOnly));
        image.write(it.value());
    }
}

QByteArray png(const QImage& image) {
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return data;
}

QJsonObject minimalManifest(const QString& layerID, int version = 23) {
    return QJsonObject{
        {"format", "com.compositor.project"}, {"version", version}, {"colorSpace", "sRGB"},
        {"documentID", "0C5E7A91-3B2D-4F6A-8E1C-9D0B7A6F5E4D"}, {"width", 4}, {"height", 2}, {"resolution", 72},
        {"activeLayerID", layerID},
        {"layers", QJsonArray{QJsonObject{
            {"id", layerID}, {"name", "Background"}, {"imageFile", layerID + ".png"}, {"isVisible", true},
            {"isGroup", false}, {"opacity", 1}, {"blendMode", "Normal"},
            {"transform", QJsonObject{{"origin", QJsonArray{0, 0}}, {"size", QJsonArray{4, 2}}, {"rotation", 0},
                                      {"flipX", false}, {"flipY", false}, {"sampling", "High quality"}}}}}},
    };
}

const QString kLayerID = QStringLiteral("6F1D3C2A-0B7E-4E8A-9C4D-2A1B3C4D5E6F");

} // namespace

class DocumentTests : public QObject {
    Q_OBJECT

private slots:
    void navigationPresets() {
        using namespace Navigation;
        const auto S = NavigationPreset::Standard, B = NavigationPreset::Blender;
        QCOMPARE(wheel(S, {}, false), Wheel::Scroll);
        QCOMPARE(wheel(S, Qt::ControlModifier, false), Wheel::Zoom);
        QCOMPARE(wheel(S, Qt::ShiftModifier, false), Wheel::ScrollAcross);
        QCOMPARE(wheel(B, {}, false), Wheel::Zoom);
        QCOMPARE(wheel(B, Qt::ControlModifier, false), Wheel::ScrollAcross);
        QCOMPARE(wheel(B, Qt::ShiftModifier, false), Wheel::Scroll);
        QCOMPARE(wheel(B, {}, true), Wheel::Scroll); // A touchpad swipe pans, as in Blender.
        QCOMPARE(wheel(B, Qt::ControlModifier, true), Wheel::Zoom);
        QCOMPARE(middleDrag(S, Qt::ControlModifier), MiddleDrag::Pan);
        QCOMPARE(middleDrag(B, {}), MiddleDrag::Pan);
        QCOMPARE(middleDrag(B, Qt::ShiftModifier), MiddleDrag::Pan);
        QCOMPARE(middleDrag(B, Qt::ControlModifier), MiddleDrag::Zoom);
        QCOMPARE(dragZoom(1, 0, -100), 2.0);
        QCOMPARE(dragZoom(1, -100, 0), 0.5);
        QCOMPARE(key(S, Qt::Key_Home, {}).action, Key::Action::None);
        QCOMPARE(key(B, Qt::Key_Home, {}).action, Key::Action::FrameAll);
        QCOMPARE(key(B, Qt::Key_Plus, Qt::KeypadModifier).action, Key::Action::ZoomIn);
        QCOMPARE(key(B, Qt::Key_Minus, {}).action, Key::Action::ZoomOut);
        QCOMPARE(key(B, Qt::Key_Minus, Qt::ControlModifier).action, Key::Action::None); // The menu's Zoom Out.
        QCOMPARE(key(B, Qt::Key_Period, Qt::KeypadModifier).action, Key::Action::FrameSelected);
        QCOMPARE(key(B, Qt::Key_Period, {}).action, Key::Action::None);
        QCOMPARE(key(B, Qt::Key_8, Qt::KeypadModifier).zoom, 8.0);
        QCOMPARE(key(B, Qt::Key_8, Qt::KeypadModifier | Qt::ControlModifier).zoom, 0.125);
        QCOMPARE(key(B, Qt::Key_3, Qt::KeypadModifier).action, Key::Action::None);
        QCOMPARE(key(B, Qt::Key_2, {}).action, Key::Action::None); // The top row sets opacity.
    }

    void viewportFramesAnArea() {
        Viewport viewport;
        viewport.resize(QSizeF(800, 600), 1, nullptr);
        const QSizeF document(1000, 1000);
        viewport.frame(QRectF(100, 200, 100, 50), document, 0);
        QCOMPARE(viewport.zoom(), 8.0); // 800 / 100 and 600 / 50: the smaller.
        const QRectF shown = viewport.visibleDocumentRect(document);
        QVERIFY(std::abs(shown.center().x() - 150) < 1e-9 && std::abs(shown.center().y() - 225) < 1e-9);
        QVERIFY(!viewport.followsFit());
    }

    // documentToView, viewPoint and documentPoint agree at every zoom, pan and Windows display scale: outlines drawn
    // through the transform land under the pointer that made them.
    void viewportMapsTheSameWayAtEveryScale() {
        const QSizeF document(1200, 800);
        for (const double scale : {1.0, 1.25, 1.5, 1.75, 2.0, 3.0})
            for (const double zoom : {0.1, 0.5, 1.0, 2.0, 8.0})
                for (const QPointF pan : {QPointF(0, 0), QPointF(37.5, -120), QPointF(-400, 260)}) {
                    Viewport viewport;
                    viewport.resize(QSizeF(1000, 700), scale, nullptr);
                    viewport.setZoom(zoom, viewport.center(), document);
                    viewport.translate(pan);
                    const QTransform toView = viewport.documentToView(document);
                    for (const QPointF pixel : {QPointF(0, 0), QPointF(600, 400), QPointF(1200, 800), QPointF(-30, 913.25)}) {
                        const QPointF mapped = toView.map(pixel), expected = viewport.viewPoint(pixel, document);
                        QVERIFY2(QLineF(mapped, expected).length() < 1e-6,
                                 qPrintable(QString("scale %1 zoom %2: %3,%4 vs %5,%6").arg(scale).arg(zoom).arg(mapped.x())
                                                .arg(mapped.y()).arg(expected.x()).arg(expected.y())));
                        const QPointF back = viewport.documentPoint(mapped, document);
                        QVERIFY(QLineF(back, pixel).length() < 1e-6);
                    }
                    // One document pixel spans zoom screen pixels: zoom / scale view pixels.
                    QVERIFY(std::abs(toView.m11() - zoom / scale) < 1e-12 && std::abs(toView.m22() - zoom / scale) < 1e-12);
                    QVERIFY(std::abs(viewport.documentRect(document).width() - document.width() * zoom / scale) < 1e-6);
                }
    }

    void blendModeNamesRoundTrip() {
        for (const auto& group : blendModeGroups())
            for (BlendMode mode : group) QCOMPARE(blendModeFromName(blendModeName(mode)), std::optional<BlendMode>(mode));
        QCOMPARE(blendModeName(BlendMode::LinearDodge), QStringLiteral("Linear Dodge (Add)"));
        QVERIFY(!blendModeFromName(QStringLiteral("normal")));
    }

    void saveAndLoadRoundTrip() {
        QTemporaryDir dir;
        Document doc;
        doc.width = 64;
        doc.height = 32;
        doc.resolution = 300;

        Layer folder;
        folder.id = QUuid::createUuid();
        folder.name = QStringLiteral("Folder");
        folder.isGroup = true;
        folder.opacity = 0.5;
        folder.transform.size = QSizeF(64, 32);

        Layer base = pixelLayer(QStringLiteral("Red"), solid(16, 8, QColor(255, 0, 0, 128)));
        base.parentID = folder.id;
        base.blendMode = BlendMode::Multiply;
        base.opacity = 0.25;
        base.transform.origin = QPointF(10.5, -3);
        base.transform.size = QSizeF(32, 16);
        base.transform.rotation = 30;
        base.transform.flipX = true;
        base.transform.sampling = Sampling::Nearest;
        QImage mask(16, 8, QImage::Format_Grayscale8);
        mask.fill(200);
        base.mask = LayerMask{mask, false};

        Layer clipped = pixelLayer(QStringLiteral("Clipped"), solid(4, 4, Qt::blue));
        clipped.parentID = folder.id;
        clipped.maskSourceID = base.id;
        clipped.visible = false;

        doc.layers = {folder, base, clipped};
        doc.activeLayerID = base.id;
        doc.guides = {Guide{QUuid::createUuid(), Qt::Vertical, 12.5}};

        const QString path = dir.filePath(QStringLiteral("Test.comp"));
        QCOMPARE(ProjectStore::save(doc, path), QString());
        const auto loaded = ProjectStore::load(path);
        QVERIFY2(loaded.document, qPrintable(loaded.error));
        const Document& back = *loaded.document;

        QCOMPARE(back.id, doc.id);
        QCOMPARE(back.size(), doc.size());
        QCOMPARE(back.resolution, 300.0);
        QCOMPARE(back.activeLayerID, base.id);
        QCOMPARE(back.guides, doc.guides);
        QCOMPARE(back.layers.size(), 3);
        for (int i = 0; i < 3; ++i) {
            const Layer& a = doc.layers[i];
            const Layer& b = back.layers[i];
            QCOMPARE(b.id, a.id);
            QCOMPARE(b.name, a.name);
            QCOMPARE(b.visible, a.visible);
            QCOMPARE(b.isGroup, a.isGroup);
            QCOMPARE(b.parentID, a.parentID);
            QCOMPARE(b.opacity, a.opacity);
            QCOMPARE(b.blendMode, a.blendMode);
            QCOMPARE(b.maskSourceID, a.maskSourceID);
            QVERIFY(b.transform == a.transform);
            QCOMPARE(b.image.isNull(), a.image.isNull());
            if (!a.image.isNull()) QCOMPARE(b.image, a.image.convertToFormat(b.image.format()));
        }
        QVERIFY(back.layers[1].mask);
        QCOMPARE(back.layers[1].mask->enabled, false);
        QCOMPARE(back.layers[1].mask->pixels, mask);
        QVERIFY(back.isEffectivelyVisible(back.layers[1]));
        QVERIFY(!back.isEffectivelyVisible(back.layers[2]));

        // The format's spelling: uppercase IDs and file names, as the macOS app writes and expects.
        QFile manifest(path + QStringLiteral("/manifest.json"));
        QVERIFY(manifest.open(QIODevice::ReadOnly));
        const QJsonObject json = QJsonDocument::fromJson(manifest.readAll()).object();
        QCOMPARE(json.value("version").toInt(), ProjectStore::currentVersion);
        const QString id = ProjectStore::uuidString(base.id);
        QCOMPARE(json.value("layers").toArray()[1].toObject().value("imageFile").toString(), id + ".png");
        QVERIFY(QFile::exists(path + "/images/" + id + ".mask.png"));
    }

    void hdrLayersKeepTheirLight() {
        if (!Hdr::available()) QSKIP("This build has no OpenEXR.");
        // Light twice as bright as white on the left, a mid gray on the right.
        std::vector<float> pixels;
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 4; ++x) {
                const float value = x < 2 ? 2.0f : 0.5f; // Extended sRGB, as projects keep it.
                pixels.insert(pixels.end(), {value, value, value, 1.0f});
            }
        const QByteArray exr = Hdr::encodeExr(pixels.data(), 4, 2);
        QVERIFY(Hdr::isExr(exr));
        Hdr::Decoded decoded = Hdr::fromProjectExr(exr);
        QVERIFY2(decoded.error.isEmpty(), qPrintable(decoded.error));
        QCOMPARE(decoded.display.size(), QSize(4, 2));
        QCOMPARE(decoded.display.pixelColor(0, 0).rgba64().red(), quint16(65535)); // Clipped to white where it shows.
        QVERIFY(std::abs(decoded.display.pixelColor(3, 1).redF() - 0.5) < 0.01);
        std::vector<float> back;
        int width = 0, height = 0;
        QVERIFY(Hdr::decodeExr(*decoded.exr, back, width, height));
        QCOMPARE(back[0], 2.0f); // Kept, in half floats.
        QCOMPARE(*decoded.exr, exr); // As it came.
        // Never brighter than white: a 16-bit layer.
        std::vector<float> dim(pixels.size(), 0.5f);
        QVERIFY(!Hdr::fromProjectExr(Hdr::encodeExr(dim.data(), 4, 2)).exr);

        // Saved and opened again as OpenEXR, unchanged; once painted on, as plain pixels.
        Document document;
        document.width = 4, document.height = 2;
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.name = "Sky";
        layer.image = decoded.display;
        layer.hdr = decoded.exr;
        layer.hdrImageKey = layer.image.cacheKey();
        layer.transform.size = QSizeF(4, 2);
        document.layers.append(layer);
        QVERIFY(layer.isHdr());
        QTemporaryDir folder;
        const QString path = folder.filePath("Sky.comp");
        QCOMPARE(ProjectStore::save(document, path), QString());
        const QString exrFile = ProjectStore::uuidString(layer.id) + ".exr";
        QFile saved(path + "/images/" + exrFile);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), exr);
        const ProjectStore::LoadResult loaded = ProjectStore::load(path);
        QVERIFY2(loaded.error.isEmpty(), qPrintable(loaded.error));
        const Layer& opened = loaded.document->layers.first();
        QVERIFY(opened.isHdr());
        QCOMPARE(*opened.hdr, exr);
        QCOMPARE(opened.image.pixelColor(0, 0).rgba64().red(), quint16(65535));
        Layer painted = opened;
        painted.image.setPixelColor(0, 0, Qt::red);
        QVERIFY(!painted.isHdr());
        // Painting keeps the light where the paint didn't go (deep_take_painted_hdr): the painted pixel takes the
        // paint, the untouched bright one stays twice white.
        Document before;
        before.layers.append(opened);
        Document after;
        after.layers.append(painted);
        EditorSession::keepHdrLight(before, after);
        QVERIFY(after.layers.first().isHdr());
        std::vector<float> kept;
        QVERIFY(Hdr::decodeExr(*after.layers.first().hdr, kept, width, height));
        QCOMPARE(kept[0], 1.0f);
        QCOMPARE(kept[1], 0.0f);
        QCOMPARE(kept[4], 2.0f);
        // Painting over all the light leaves a plain 16-bit layer.
        Layer covered = opened;
        covered.image.setPixelColor(0, 0, Qt::red);
        covered.image.setPixelColor(1, 0, Qt::red);
        covered.image.setPixelColor(0, 1, Qt::red);
        covered.image.setPixelColor(1, 1, Qt::red);
        after.layers.first() = covered;
        EditorSession::keepHdrLight(before, after);
        QVERIFY(!after.layers.first().hdr);

        // Export As › OpenEXR: merged in floats with a half-black veil over the right half, the light past white kept,
        // and written in linear light.
        QVERIFY(canExportExr(document));
        Layer veil;
        veil.id = QUuid::createUuid();
        veil.image = QImage(2, 2, QImage::Format_ARGB32_Premultiplied);
        veil.image.fill(QColor(0, 0, 0, 128));
        veil.transform.origin = QPointF(2, 0);
        veil.transform.size = QSizeF(2, 2);
        document.layers.append(veil);
        ExportSettings settings;
        settings.format = ExportFormat::EXR;
        const ExportResult exported = ImageExport::encode(document, flattenDocument(document), settings);
        QVERIFY2(exported.error.isEmpty(), qPrintable(exported.error));
        std::vector<float> light;
        int lightWidth = 0, lightHeight = 0;
        QVERIFY(Hdr::decodeExr(exported.data, light, lightWidth, lightHeight));
        QCOMPARE(QSize(lightWidth, lightHeight), QSize(4, 2));
        const auto linear = [](double srgb) { return std::pow((srgb + 0.055) / 1.055, 2.4); };
        QVERIFY2(std::abs(light[0] - linear(2.0)) < 0.02 * linear(2.0), qPrintable(QString::number(light[0])));
        const double veiled = linear(0.5 * (1 - 128 / 255.0));
        QVERIFY2(std::abs(light[12] - veiled) < 0.01, qPrintable(QString::number(light[12])));
        QCOMPARE(light[3], 1.0f);
        QCOMPARE(exported.preview.size(), QSize(4, 2));
        document.layers.removeFirst();
        QVERIFY(!canExportExr(document));

        // Radiance HDR: a flat 2 × 1 RGBE file, linear 2.0 and 0.5, in extended sRGB.
        QByteArray radiance("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n");
        radiance.append(char(128)).append(char(128)).append(char(128)).append(char(130)); // 0.5 × 2² = 2
        radiance.append(char(128)).append(char(128)).append(char(128)).append(char(128)); // 0.5
        decoded = Hdr::importRadiance(radiance);
        QVERIFY2(decoded.error.isEmpty(), qPrintable(decoded.error));
        QVERIFY(Hdr::decodeExr(*decoded.exr, back, width, height));
        QCOMPARE(width, 2);
        QVERIFY2(std::abs(back[0] - 1.353f) < 0.01f, qPrintable(QString::number(back[0])));
        QVERIFY2(std::abs(back[4] - 0.7354f) < 0.01f, qPrintable(QString::number(back[4])));
    }

    // Autosave: every backup in one .comp1 beside the project, newest first, unchanged images stored once, nothing left
    // behind in the work folder.
    void autosaveKeepsBackupsInOneFile() {
        QTemporaryDir dir, work;
        const QString project = dir.filePath(QStringLiteral("Photo.comp"));
        const QString archive = Autosave::archivePathFor(project);
        QCOMPARE(archive, dir.filePath(QStringLiteral("Photo.comp1")));
        QCOMPARE(Autosave::projectPathFor(archive), project);
        Document doc;
        doc.width = doc.height = 8;
        doc.layers = {pixelLayer(QStringLiteral("Keep"), solid(8, 8, Qt::green)), pixelLayer(QStringLiteral("One"), solid(8, 8, Qt::red))};
        const QColor colors[] = {Qt::red, Qt::blue, Qt::yellow};
        QDateTime when = QDateTime::currentDateTimeUtc();
        for (int i = 0; i < 3; ++i) {
            doc.layers[1].name = QString::number(i + 1);
            doc.layers[1].image = solid(8, 8, colors[i]);
            ProjectStore::Package package;
            QCOMPARE(ProjectStore::encode(doc, package), QString());
            const Autosave::WriteResult written = Autosave::write(package, archive, 2, work.path(), {}, when.addSecs(i));
            QVERIFY2(written.error.isEmpty(), qPrintable(written.error));
        }
        const Autosave::ArchiveIndex index = Autosave::list(archive);
        QCOMPARE(index.error, QString());
        QCOMPARE(index.backups.size(), 2);
        QVERIFY(index.backups[0].savedAt > index.backups[1].savedAt);
        QCOMPARE(index.backups[0].project, QStringLiteral("Photo.comp"));
        // Only the .comp1 beside it (no project was saved), and the work folder is empty again.
        QCOMPARE(QDir(dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden), QStringList{"Photo.comp1"});
        QCOMPARE(QDir(work.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden), QStringList());

        // The older one kept is the second backup.
        const auto older = Autosave::restore(archive, index.backups[1].id, work.path());
        QVERIFY2(older.document, qPrintable(older.error));
        QCOMPARE(older.document->layers[1].name, QStringLiteral("2"));
        QCOMPARE(older.document->layers[1].image.pixelColor(0, 0), QColor(Qt::blue));
        QCOMPARE(older.document->layers[0].image.pixelColor(0, 0), QColor(Qt::green));
        const auto newest = Autosave::restore(archive, index.backups[0].id, work.path());
        QVERIFY2(newest.document, qPrintable(newest.error));
        QCOMPARE(newest.document->layers[1].image.pixelColor(0, 0), QColor(Qt::yellow));
        QCOMPARE(QDir(work.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden), QStringList());

        // A plain zip: three images in all (the unchanged one once), two manifests and the index.
        QFile file(archive);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QCOMPARE(bytes.left(4), QByteArray("PK\x03\x04", 4));
        QCOMPARE(bytes.count("PK\x01\x02"), 6);
    }

    void autosaveReusesImagesItAlreadyHolds() {
        QTemporaryDir dir, work;
        const QString archive = dir.filePath(QStringLiteral("Reuse.comp1"));
        Document doc;
        doc.width = doc.height = 8;
        doc.layers = {pixelLayer(QStringLiteral("A"), solid(8, 8, Qt::green))};
        ProjectStore::Package first;
        QCOMPARE(ProjectStore::encode(doc, first), QString());
        const auto written = Autosave::write(first, archive, 3, work.path());
        QVERIFY2(written.error.isEmpty(), qPrintable(written.error));
        QCOMPARE(written.blobs.size(), 1);
        doc.layers[0].name = QStringLiteral("Renamed");
        ProjectStore::Package second;
        QCOMPARE(ProjectStore::encode(doc, second, [&](qint64 key) { return written.blobs.contains(key); }), QString());
        QCOMPARE(second.skipped.size(), 1);
        QVERIFY(second.files.isEmpty());
        const auto again = Autosave::write(second, archive, 3, work.path(), written.blobs);
        QVERIFY2(again.error.isEmpty(), qPrintable(again.error));
        const auto index = Autosave::list(archive);
        QCOMPARE(index.backups.size(), 2);
        const auto restored = Autosave::restore(archive, index.backups[0].id, work.path());
        QVERIFY2(restored.document, qPrintable(restored.error));
        QCOMPARE(restored.document->layers[0].name, QStringLiteral("Renamed"));
        QCOMPARE(restored.document->layers[0].image.pixelColor(3, 3), QColor(Qt::green));
        // Counting on an image the file doesn't hold fails rather than writing a broken backup.
        const auto missing = Autosave::write(second, dir.filePath(QStringLiteral("Other.comp1")), 3, work.path(), written.blobs);
        QVERIFY(!missing.error.isEmpty());
        QVERIFY(!QFileInfo::exists(dir.filePath(QStringLiteral("Other.comp1"))));
    }

    void autosaveReplacesADamagedFile() {
        QTemporaryDir dir, work;
        const QString archive = dir.filePath(QStringLiteral("Broken.comp1"));
        QFile junk(archive);
        QVERIFY(junk.open(QIODevice::WriteOnly));
        junk.write("not a zip at all");
        junk.close();
        QVERIFY(!Autosave::list(archive).error.isEmpty());
        Document doc;
        doc.width = doc.height = 4;
        doc.layers = {pixelLayer(QStringLiteral("A"), solid(4, 4, Qt::red))};
        ProjectStore::Package package;
        QCOMPARE(ProjectStore::encode(doc, package), QString());
        QCOMPARE(Autosave::write(package, archive, 2, work.path()).error, QString());
        QCOMPARE(Autosave::list(archive).backups.size(), 1);
    }

    void cleaningTheWorkFolderLeavesNewFiles() {
        QTemporaryDir work;
        QFile fresh(work.filePath(QStringLiteral("write-fresh")));
        QVERIFY(fresh.open(QIODevice::WriteOnly));
        fresh.close();
        Autosave::cleanWorkFolder(work.path());
        QVERIFY(QFileInfo::exists(fresh.fileName()));
        Autosave::cleanWorkFolder(work.path(), -10);
        QVERIFY(!QFileInfo::exists(fresh.fileName()));
    }

    // The session backs up unsaved work into the .comp1 and never touches the .comp; a backup opens as that project.
    void sessionAutosavesBesideTheProject() {
        QTemporaryDir dir, work;
        const QString project = dir.filePath(QStringLiteral("Work.comp"));
        EditorSession session;
        session.newDocument(8, 8, 72, QColor(Qt::white));
        QCOMPARE(session.save(project), QString());
        QVERIFY(!session.autosaveIfDue(0, 3, work.path())); // Nothing unsaved.
        QVERIFY(session.edit(QStringLiteral("Rename"), [](Document& d) { d.layers[0].name = QStringLiteral("First"); }));
        QVERIFY(!session.autosaveIfDue(60 * 1000, 3, work.path())); // Not yet due.
        QVERIFY(session.autosaveIfDue(0, 3, work.path()));
        QTRY_VERIFY(!session.isAutosaving());
        QVERIFY(!session.autosaveIfDue(0, 3, work.path())); // Already backed up.
        QVERIFY(session.edit(QStringLiteral("Rename"), [](Document& d) { d.layers[0].name = QStringLiteral("Second"); }));
        QVERIFY(session.autosaveIfDue(0, 3, work.path()));
        QTRY_VERIFY(!session.isAutosaving());
        QVERIFY(session.isModified());

        QCOMPARE(QDir(dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden),
                 (QStringList{"Work.comp", "Work.comp1"}));
        QCOMPARE(ProjectStore::load(project).document->layers[0].name, QStringLiteral("Background"));
        const auto index = Autosave::list(Autosave::archivePathFor(project));
        QCOMPARE(index.backups.size(), 2);
        auto restored = Autosave::restore(Autosave::archivePathFor(project), index.backups[1].id, work.path());
        QVERIFY2(restored.document, qPrintable(restored.error));
        QCOMPARE(restored.document->layers[0].name, QStringLiteral("First"));

        EditorSession reopened;
        reopened.openRestored(std::move(*restored.document), project);
        QCOMPARE(reopened.filePath(), project);
        QVERIFY(reopened.isModified());
        QCOMPARE(reopened.save(), QString());
        QCOMPARE(ProjectStore::load(project).document->layers[0].name, QStringLiteral("First"));
    }

    void savingOverAProjectLeavesNoStagingFiles() {
        QTemporaryDir dir;
        Document doc;
        doc.width = doc.height = 8;
        doc.layers = {pixelLayer(QStringLiteral("A"), solid(8, 8, Qt::green))};
        const QString path = dir.filePath(QStringLiteral("Over.comp"));
        QCOMPARE(ProjectStore::save(doc, path), QString());
        doc.layers[0].name = QStringLiteral("B");
        QCOMPARE(ProjectStore::save(doc, path), QString());
        QCOMPARE(ProjectStore::load(path).document->layers[0].name, QStringLiteral("B"));
        QCOMPARE(QDir(dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden), QStringList{"Over.comp"});
    }

    void readsTheDocumentedExample() {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("Example.comp"));
        writePackage(path, minimalManifest(kLayerID), {{kLayerID + ".png", png(solid(4, 2, Qt::red))}});
        const auto result = ProjectStore::load(path);
        QVERIFY2(result.document, qPrintable(result.error));
        QCOMPARE(result.document->layers.size(), 1);
        QCOMPARE(result.document->layers[0].image.pixelColor(0, 0), QColor(Qt::red));
    }

    void keepsFieldsItDoesNotEdit() {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("Extra.comp"));
        QJsonObject manifest = minimalManifest(kLayerID);
        QJsonArray layers = manifest.value("layers").toArray();
        QJsonObject layer = layers[0].toObject();
        layer.insert("effects", QJsonObject{{"stroke", QJsonObject{{"size", 3}}}});
        layer.insert("gif", QJsonObject{{"sourceFile", kLayerID + ".gif"}, {"selectedFrameIndex", 0}});
        layers[0] = layer;
        const QString adjustmentID = QStringLiteral("A1B2C3D4-E5F6-4A7B-8C9D-0E1F2A3B4C5D");
        layers.append(QJsonObject{
            {"id", adjustmentID}, {"name", "Warm Grade"}, {"isVisible", true},
            {"transform", QJsonObject{{"origin", QJsonArray{0, 0}}, {"size", QJsonArray{4, 2}}}},
            {"adjustment", QJsonObject{{"kind", "Invert"}}}});
        manifest.insert("layers", layers);
        manifest.insert("futureField", "kept");
        writePackage(path, manifest, {{kLayerID + ".png", png(solid(4, 2, Qt::red))}, {kLayerID + ".gif", "GIF89a-bytes"}});

        auto loaded = ProjectStore::load(path);
        QVERIFY2(loaded.document, qPrintable(loaded.error));
        QVERIFY(loaded.document->layers[1].hasAdjustment());
        const QString copy = dir.filePath(QStringLiteral("Copy.comp"));
        QCOMPARE(ProjectStore::save(*loaded.document, copy), QString());

        QFile file(copy + "/manifest.json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(json.value("futureField").toString(), QStringLiteral("kept"));
        const QJsonArray saved = json.value("layers").toArray();
        QCOMPARE(saved[0].toObject().value("effects").toObject().value("stroke").toObject().value("size").toInt(), 3);
        QCOMPARE(saved[1].toObject().value("adjustment").toObject().value("kind").toString(), QStringLiteral("Invert"));
        QFile gif(copy + "/images/" + kLayerID + ".gif");
        QVERIFY(gif.open(QIODevice::ReadOnly));
        QCOMPARE(gif.readAll(), QByteArray("GIF89a-bytes"));
    }

    void rejectsDamagedProjects_data() {
        QTest::addColumn<QString>("field");
        QTest::addColumn<QJsonValue>("value");
        QTest::addColumn<QString>("message");
        const QString invalid = QStringLiteral("not a valid Compositor project");
        QTest::newRow("format") << "format" << QJsonValue("something.else") << invalid;
        QTest::newRow("version") << "version" << QJsonValue(99) << QStringLiteral("format version 99");
        QTest::newRow("colorSpace") << "colorSpace" << QJsonValue("Display P3") << invalid;
        QTest::newRow("width") << "width" << QJsonValue(40000) << QStringLiteral("exceeds");
        QTest::newRow("resolution") << "resolution" << QJsonValue(0) << invalid;
        QTest::newRow("activeLayer") << "activeLayerID" << QJsonValue("11111111-1111-1111-1111-111111111111") << invalid;
        QTest::newRow("layer.imageFile") << "layer.imageFile" << QJsonValue("other.png") << invalid;
        QTest::newRow("layer.opacity") << "layer.opacity" << QJsonValue(1.5) << invalid;
        QTest::newRow("layer.blendMode") << "layer.blendMode" << QJsonValue("Dissolve") << invalid;
        QTest::newRow("layer.parent") << "layer.parentID" << QJsonValue("22222222-2222-2222-2222-222222222222") << invalid;
        QTest::newRow("layer.groupImage") << "layer.isGroup" << QJsonValue(true) << invalid;
        QTest::newRow("layer.name") << "layer.name" << QJsonValue("   ") << invalid;
    }

    void rejectsDamagedProjects() {
        QFETCH(QString, field);
        QFETCH(QJsonValue, value);
        QFETCH(QString, message);
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("Bad.comp"));
        QJsonObject manifest = minimalManifest(kLayerID);
        if (field.startsWith("layer.")) {
            QJsonArray layers = manifest.value("layers").toArray();
            QJsonObject layer = layers[0].toObject();
            layer.insert(field.mid(6), value);
            layers[0] = layer;
            manifest.insert("layers", layers);
        } else {
            manifest.insert(field, value);
        }
        writePackage(path, manifest, {{kLayerID + ".png", png(solid(4, 2, Qt::red))}});
        const auto result = ProjectStore::load(path);
        QVERIFY(!result.document);
        QVERIFY2(result.error.contains(message), qPrintable(result.error));
    }

    void rejectsMissingImages() {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("Missing.comp"));
        writePackage(path, minimalManifest(kLayerID));
        const auto result = ProjectStore::load(path);
        QVERIFY(!result.document);
        QVERIFY(result.error.contains(QStringLiteral("missing or damaged")));
    }

    void rejectsFeaturesNewerThanTheFileVersion() {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("Old.comp"));
        QJsonObject manifest = minimalManifest(kLayerID, 2);
        QJsonArray layers = manifest.value("layers").toArray();
        QJsonObject layer = layers[0].toObject();
        layer.insert("blendMode", "Screen"); // Blend modes arrived in version 3.
        layers[0] = layer;
        manifest.insert("layers", layers);
        writePackage(path, manifest, {{kLayerID + ".png", png(solid(4, 2, Qt::red))}});
        QVERIFY(!ProjectStore::load(path).document);
    }

    void undoRedoAndSavedState() {
        QTemporaryDir dir;
        EditorSession session;
        session.newDocument(20, 10, 72, QColor(Qt::white));
        QVERIFY(!session.isModified());
        QCOMPARE(session.document()->layers.size(), 1);
        QCOMPARE(session.document()->layers[0].image.pixelColor(0, 0), QColor(Qt::white));

        session.edit(QStringLiteral("Rename Layer"), [](Document& d) { d.layers[0].name = QStringLiteral("Renamed"); });
        QVERIFY(session.isModified());
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Rename Layer"));

        const QString path = dir.filePath(QStringLiteral("Session.comp"));
        QCOMPARE(session.save(path), QString());
        QVERIFY(!session.isModified());

        session.undo();
        QCOMPARE(session.document()->layers[0].name, QStringLiteral("Background"));
        QVERIFY(session.isModified());
        session.redo();
        QCOMPARE(session.document()->layers[0].name, QStringLiteral("Renamed"));
        QVERIFY(!session.isModified());

        // A new edit after undo drops the redo steps.
        session.undo();
        session.edit(QStringLiteral("Hide Layer"), [](Document& d) { d.layers[0].visible = false; });
        QVERIFY(!session.history().canRedo());
        QVERIFY(session.isModified());

        QCOMPARE(session.open(path), QString());
        QCOMPARE(session.document()->layers[0].name, QStringLiteral("Renamed"));
        QVERIFY(!session.history().canUndo());
    }

    void undoKeepsEarlierPixels() {
        EditorSession session;
        session.newDocument(4, 4, 72, QColor(Qt::white));
        session.edit(QStringLiteral("Fill"), [](Document& d) { d.layers[0].image.fill(Qt::black); });
        QCOMPARE(session.document()->layers[0].image.pixelColor(1, 1), QColor(Qt::black));
        session.undo();
        QCOMPARE(session.document()->layers[0].image.pixelColor(1, 1), QColor(Qt::white));
    }
};

QTEST_GUILESS_MAIN(DocumentTests)
#include "DocumentTests.moc"
