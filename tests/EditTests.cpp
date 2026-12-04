// Edit, Image and Layer menu commands: Fill, Copy and Paste, Layer via Copy, selections from pixels and masks,
// rotating and flipping, merging.

#include "document/CropMath.h"
#include "document/Distort.h"
#include "document/EditorSession.h"
#include "document/Flatten.h"

#include "document/ImageImport.h"
#include "document/ProjectStore.h"
#include <QImageReader>
#include <QPainter>
#include <QPdfWriter>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace pe;

namespace {

QUuid addPixels(EditorSession& session, const QRectF& rect, QColor color, const QString& name = {}) {
    session.addBlankLayer();
    const QUuid id = session.activeLayer()->id;
    session.edit("Paint", [&](Document& doc) {
        Layer* layer = doc.layer(id);
        if (!name.isEmpty()) layer->name = name;
        layer->image = QImage(int(rect.width()), int(rect.height()), QImage::Format_ARGB32_Premultiplied);
        layer->image.fill(color);
        layer->transform.origin = rect.topLeft();
        layer->transform.size = rect.size();
    });
    return id;
}

QRgb shown(const EditorSession& session, int x, int y) { return flattenDocument(session.displayDocument()).pixel(x, y); }

void selectRect(EditorSession& session, QRectF rect) {
    QPainterPath path;
    path.addRect(rect);
    session.applySelection(path, SelectionMode::Replace, "Rectangular Marquee");
}

} // namespace

class EditTests : public QObject {
    Q_OBJECT
private slots:
    void layersConvertBetweenEightAndSixteenBits() {
        EditorSession session;
        session.newDocument(64, 32, 72, QColor(Qt::white));
        const QUuid red = addPixels(session, QRectF(0, 0, 20, 20), QColor(200, 40, 10));
        QVERIFY(session.canConvertToSixteenBit());
        QVERIFY(!session.canConvertToEightBit());
        session.convertLayers(true);
        QCOMPARE(session.document()->layer(red)->image.format(), QImage::Format_RGBA64_Premultiplied);
        QCOMPARE(session.document()->layer(red)->image.pixelColor(5, 5).toRgb(), QColor(200, 40, 10));
        QVERIFY(!session.canConvertToSixteenBit());
        QVERIFY(session.canConvertToEightBit());
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Convert to 16-Bit"));

        // A smooth 16-bit ramp goes down to 8 bits within a step.
        session.edit("Ramp", [&](Document& doc) {
            QImage& image = doc.layer(red)->image;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    reinterpret_cast<QRgba64*>(image.scanLine(y))[x] = QRgba64::fromRgba64(quint16(x * 3000), 0x8080, 0x1234, 0xffff);
        });
        session.convertLayers(false);
        const QImage eight = session.document()->layer(red)->image;
        QVERIFY(eight.depth() <= 32);
        QVERIFY(std::abs(qRed(eight.pixel(10, 3)) - 30000 / 257) <= 1);
        QVERIFY(std::abs(qGreen(eight.pixel(10, 3)) - 0x80) <= 1);
        session.undo();
        QVERIFY(session.document()->layer(red)->image.depth() > 32);

        // A blank layer becomes clear 16-bit pixels over the canvas.
        session.addBlankLayer();
        const QUuid blank = session.activeLayer()->id;
        session.convertLayers(true);
        QCOMPARE(session.document()->layer(blank)->image.size(), QSize(64, 32));
        QCOMPARE(session.document()->layer(blank)->image.format(), QImage::Format_RGBA64_Premultiplied);
    }

    void mergingKeepsSixteenBits() {
        EditorSession session;
        session.newDocument(40, 40, 72, QColor(Qt::white));
        addPixels(session, QRectF(0, 0, 40, 40), Qt::black, "Under");
        const QUuid top = addPixels(session, QRectF(0, 0, 40, 40), Qt::black, "Over");
        session.convertLayers(true);
        // A value between two 8-bit steps.
        session.edit("Fine", [&](Document& doc) { doc.layer(top)->image.fill(QColor::fromRgba64(0x1234, 0x5678, 0x9abc, 0xffff)); });
        session.mergeLayers();
        const Layer* merged = session.activeLayer();
        QVERIFY(merged && merged->id != top);
        QCOMPARE(merged->image.format(), QImage::Format_RGBA64_Premultiplied);
        const QRgba64 pixel = reinterpret_cast<const QRgba64*>(merged->image.constScanLine(20))[20];
        QVERIFY(std::abs(int(pixel.red()) - 0x1234) <= 2);
        QVERIFY(std::abs(int(pixel.blue()) - 0x9abc) <= 2);
    }
    void tracingFollowsPixelEdges() {
        QImage image(6, 6, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        for (int y = 1; y < 5; ++y)
            for (int x = 1; x < 5; ++x) image.setPixel(x, y, qRgba(255, 0, 0, 255));
        image.setPixel(2, 2, qRgba(0, 0, 0, 0)); // A hole.
        const QPainterPath path = tracePixels(image, true, [](int a) { return a >= 128; });
        QCOMPARE(path.boundingRect(), QRectF(1, 1, 4, 4));
        QVERIFY(path.contains(QPointF(1.5, 1.5)));
        QVERIFY(!path.contains(QPointF(2.5, 2.5)));
        QCOMPARE(opaqueBounds(image), QRect(1, 1, 4, 4));
    }

    void fillAndFillMask() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        addPixels(session, QRectF(0, 0, 50, 50), Qt::blue);
        selectRect(session, QRectF(40, 40, 40, 40));
        session.setPaletteColor(Qt::red, false);
        session.fillSelection(false);
        QCOMPARE(session.history().undoLabel(), QString("Fill"));
        // Past the layer's own pixels: the layer grows.
        QCOMPARE(shown(session, 70, 70), qRgb(255, 0, 0));
        QCOMPARE(shown(session, 45, 45), qRgb(255, 0, 0));
        QCOMPARE(shown(session, 10, 10), qRgb(0, 0, 255));
        QCOMPARE(shown(session, 90, 90), qRgb(255, 255, 255));
        session.deselect();
        session.addLayerMask(true);
        selectRect(session, QRectF(0, 0, 20, 20));
        session.fillSelection(false); // The foreground on a mask is black: it hides.
        QCOMPARE(session.history().undoLabel(), QString("Fill Mask"));
        QCOMPARE(shown(session, 10, 10), qRgb(255, 255, 255));
        QCOMPARE(shown(session, 30, 30), qRgb(0, 0, 255));
    }

    void loadSelectionsFromPixelsAndMasks() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(10, 20, 30, 40), Qt::red);
        session.loadLayerSelection(id);
        QCOMPARE(session.history().undoLabel(), QString("Load Layer Selection"));
        QCOMPARE(session.selection()->path.boundingRect(), QRectF(10, 20, 30, 40));
        session.deselect();
        session.addLayerMask(false); // Hide all: the whole mask is black.
        session.loadMaskSelection(id);
        QCOMPARE(session.history().undoLabel(), QString("Load Mask Selection"));
        QCOMPARE(session.selection()->path.boundingRect(), QRectF(10, 20, 30, 40));
    }

    void rotateAndFlipTheCanvas() {
        EditorSession session;
        session.newDocument(100, 60, 72, QColor(Qt::white));
        addPixels(session, QRectF(0, 0, 10, 10), Qt::red);
        selectRect(session, QRectF(0, 0, 10, 10));
        session.rotateCanvas(true);
        QCOMPARE(session.document()->width, 60);
        QCOMPARE(session.document()->height, 100);
        // The top-left corner goes to the top right.
        QCOMPARE(shown(session, 55, 5), qRgb(255, 0, 0));
        QCOMPARE(shown(session, 5, 5), qRgb(255, 255, 255));
        QCOMPARE(session.selection()->path.boundingRect(), QRectF(50, 0, 10, 10));
        session.flipCanvas(false);
        QCOMPARE(shown(session, 55, 95), qRgb(255, 0, 0));
        QCOMPARE(session.selection()->path.boundingRect(), QRectF(50, 90, 10, 10));
        session.undo();
        session.undo();
        QCOMPARE(session.document()->width, 100);
    }

    void flipLayer() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(10, 10, 20, 10), Qt::red);
        session.edit("Half", [&](Document& doc) {
            QImage& image = doc.layer(id)->image;
            for (int y = 0; y < 10; ++y)
                for (int x = 10; x < 20; ++x) image.setPixel(x, y, qRgba(0, 0, 255, 255));
        });
        session.flipLayers(true);
        QCOMPARE(session.history().undoLabel(), QString("Flip Horizontal"));
        QCOMPARE(shown(session, 12, 15), qRgb(0, 0, 255));
        QCOMPARE(shown(session, 28, 15), qRgb(255, 0, 0));
    }

    void mergeDownLayersAndGroup() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        const QUuid bottom = addPixels(session, QRectF(0, 0, 50, 50), Qt::red, "Bottom");
        addPixels(session, QRectF(25, 25, 50, 50), Qt::blue, "Top");
        QCOMPARE(session.mergeTitle(), QString("Merge Down"));
        const QRgb before = shown(session, 30, 30);
        session.mergeLayers();
        QCOMPARE(session.history().undoLabel(), QString("Merge Down"));
        QCOMPARE(session.document()->layers.size(), 2);
        QCOMPARE(session.activeLayer()->name, QString("Bottom"));
        QVERIFY(session.activeLayer()->id != bottom);
        QCOMPARE(session.activeLayer()->transform.size, QSizeF(75, 75));
        QCOMPARE(shown(session, 30, 30), before);
        // Merge Down on the bottom layer has nothing below it.
        session.setActiveLayer(session.document()->layers.first().id);
        QVERIFY(!session.canMergeLayers());
        session.undo();
        // Several selected layers.
        session.selectLayers({session.document()->layers[0].id, session.document()->layers[2].id}, session.document()->layers[2].id);
        QCOMPARE(session.mergeTitle(), QString("Merge Layers"));
        session.mergeLayers();
        QCOMPARE(session.history().undoLabel(), QString("Merge Layers"));
        QCOMPARE(session.document()->layers.size(), 2);
        QCOMPARE(shown(session, 30, 30), before);
    }

    void copyPasteAndLayerViaCopy() {
        EditorSession session;
        session.newDocument(100, 100, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(0, 0, 100, 100), Qt::red);
        selectRect(session, QRectF(10, 20, 30, 40));
        const auto copied = session.copySelection();
        QVERIFY(copied && !copied->isNull());
        QCOMPARE(copied->size(), QSize(30, 40));
        session.paste();
        QCOMPARE(session.history().undoLabel(), QString("Paste"));
        QCOMPARE(session.activeLayer()->transform.origin, QPointF(10, 20));
        QVERIFY(session.activeLayer()->id != id);
        session.setActiveLayer(id);
        session.layerViaCopy();
        QCOMPARE(session.history().undoLabel(), QString("Layer via Copy"));
        QCOMPARE(session.activeLayer()->transform.size, QSizeF(30, 40));
        // Cut leaves a hole.
        session.setActiveLayer(id);
        session.cutSelection();
        QCOMPARE(session.history().undoLabel(), QString("Clear"));
        // Without a selection Copy takes the layer whole, and Paste duplicates it.
        session.deselect();
        const int count = session.document()->layers.size();
        session.copySelection();
        session.paste();
        QCOMPARE(session.document()->layers.size(), count + 1);
        // An image from elsewhere is centered.
        QImage outside(20, 10, QImage::Format_ARGB32_Premultiplied);
        outside.fill(Qt::green);
        session.pasteImage(outside);
        QCOMPARE(session.activeLayer()->transform.origin, QPointF(40, 45));
        // Copy Merged takes what the canvas shows.
        selectRect(session, QRectF(0, 0, 10, 10));
        const auto merged = session.copyMergedSelection();
        QVERIFY(merged);
        QCOMPARE(merged->pixel(5, 5), qRgb(255, 0, 0));
    }
    void importsSvgPdfTiffAndWebp() {
        QTemporaryDir folder;
        // SVG: at its declared size for a new canvas, fitted into an existing one.
        const QString svg = folder.filePath("Shape.svg");
        QFile file(svg);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("<svg xmlns='http://www.w3.org/2000/svg' width='200' height='100'><rect width='200' height='100' fill='red'/></svg>");
        file.close();
        EditorSession session;
        QCOMPARE(session.importImage(svg), QString());
        QCOMPARE(QSize(session.document()->width, session.document()->height), QSize(200, 100));
        QCOMPARE(session.activeLayer()->image.pixelColor(100, 50), QColor(Qt::red));
        EditorSession small;
        small.newDocument(50, 50, 72, std::nullopt);
        QCOMPARE(small.importImage(svg), QString());
        QCOMPARE(small.activeLayer()->image.size(), QSize(50, 25));
        // TIFF and WebP through Qt's readers, where installed.
        QImage pixels(30, 20, QImage::Format_RGBA8888);
        pixels.fill(QColor(0, 0, 255));
        for (const char* kind : {"tiff", "webp"}) {
            if (!QImageReader::supportedImageFormats().contains(kind)) continue;
            const QString path = folder.filePath(QStringLiteral("Blue.") + QLatin1String(kind));
            QVERIFY(pixels.save(path, kind, 90));
            QCOMPARE(small.importImage(path), QString());
            QCOMPARE(small.activeLayer()->name, QString("Blue"));
        }
        if (!ImageImport::canReadPdf()) QSKIP("No Qt PDF in this build");
        // PDF: every page a layer, page 1 on top; a new canvas is page 1 at 300 DPI.
        const QString pdf = folder.filePath("Pages.pdf");
        {
            QPdfWriter writer(pdf);
            writer.setPageSize(QPageSize(QSizeF(72, 36), QPageSize::Point));
            writer.setPageMargins(QMarginsF());
            QPainter painter(&writer);
            painter.fillRect(QRect(0, 0, writer.width() / 2, writer.height()), Qt::black);
            writer.newPage();
            painter.fillRect(QRect(0, 0, writer.width(), writer.height()), Qt::green);
        }
        EditorSession paged;
        QCOMPARE(paged.importImage(pdf), QString());
        QCOMPARE(QSize(paged.document()->width, paged.document()->height), QSize(300, 150));
        QCOMPARE(paged.document()->resolution, 300.0);
        QCOMPARE(paged.document()->layers.size(), qsizetype(2));
        QCOMPARE(paged.document()->layers.last().name, QString("Page 1"));
        QCOMPARE(qAlpha(paged.document()->layers.last().image.pixel(250, 75)), 0); // The paper stays see-through.
        QVERIFY(qAlpha(paged.document()->layers.last().image.pixel(50, 75)) > 200);
        // A locked or broken one says so.
        QFile broken(folder.filePath("Broken.pdf"));
        QVERIFY(broken.open(QIODevice::WriteOnly));
        broken.write("%PDF-1.4 nothing");
        broken.close();
        QVERIFY(!paged.importImage(broken.fileName()).isEmpty());
    }

    void projectsFollowChangesOnDisk() {
        QTemporaryDir folder;
        const QString path = folder.filePath("Live.comp");
        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        session.addBlankLayer();
        const QUuid kept = session.activeLayer()->id;
        QCOMPARE(session.save(path), QString());
        QSignalSpy asked(&session, &EditorSession::externalChange);
        // Something else adds a layer and writes the project: it comes in, the same layer still active.
        {
            ProjectStore::LoadResult loaded = ProjectStore::load(path);
            QVERIFY(loaded.document);
            Layer added;
            added.id = QUuid::createUuid();
            added.name = "From an agent";
            added.transform.size = QSizeF(100, 80);
            loaded.document->layers.append(added);
            QCOMPARE(ProjectStore::save(*loaded.document, path), QString());
        }
        QTRY_COMPARE_WITH_TIMEOUT(session.document()->layers.size(), qsizetype(3), 5000);
        QCOMPARE(session.activeLayer()->id, kept);
        QVERIFY(!session.isModified());
        // Our own saves don't count as changes from elsewhere.
        session.edit("Rename", [](Document& doc) { doc.layers.first().name = "Renamed"; });
        QCOMPARE(session.save(), QString());
        QTest::qWait(600);
        QCOMPARE(asked.count(), 0);
        // With unsaved work here, it asks instead of replacing it.
        session.edit("Rename", [](Document& doc) { doc.layers.first().name = "Mine"; });
        {
            ProjectStore::LoadResult loaded = ProjectStore::load(path);
            loaded.document->layers.removeLast();
            QCOMPARE(ProjectStore::save(*loaded.document, path), QString());
        }
        QTRY_COMPARE_WITH_TIMEOUT(asked.count(), 1, 5000);
        QCOMPARE(session.document()->layers.first().name, QString("Mine"));
        QCOMPARE(session.reloadFromDisk(), QString());
        QCOMPARE(session.document()->layers.size(), qsizetype(2));
    }

    void savingInTheBackgroundKeepsEditing() {
        EditorSession session;
        session.newDocument(300, 200, 72, QColor(Qt::white));
        session.addBlankLayer();
        QTemporaryDir folder;
        const QString path = folder.filePath("Background.comp");
        QSignalSpy finished(&session, &EditorSession::saveFinished);
        QCOMPARE(session.saveInBackground(path), QString());
        QVERIFY(session.isSaving());
        // Editing carries on while it writes; the change made meanwhile isn't counted as saved.
        session.addBlankLayer();
        const qsizetype layers = session.document()->layers.size();
        QVERIFY(finished.wait(10000) || finished.count() == 1);
        QCOMPARE(finished.first().first().toString(), QString());
        QVERIFY(!session.isSaving());
        QCOMPARE(session.filePath(), path);
        QVERIFY(session.isModified());
        EditorSession reopened;
        QCOMPARE(reopened.open(path), QString());
        QCOMPARE(reopened.document()->layers.size(), layers - 1);
        // Saving again waits for nothing and counts all of it.
        QCOMPARE(session.saveInBackground(), QString());
        session.waitForSave();
        QVERIFY(!session.isModified());
        QCOMPARE(finished.count(), 2);
        // A place that can't be written is reported when the save ends.
        QFile blocker(folder.filePath("blocker"));
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.close();
        QCOMPARE(session.saveInBackground(folder.filePath("blocker/x.comp")), QString());
        session.waitForSave();
        QVERIFY(!finished.last().first().toString().isEmpty());
        QCOMPARE(session.filePath(), path);
    }

    void copiedLayersPasteIntoAnotherProject() {
        EditorSession source, target;
        source.newDocument(100, 100, 72, QColor(Qt::white));
        target.newDocument(80, 80, 72, QColor(Qt::white));
        const QUuid inside = addPixels(source, QRectF(5, 5, 20, 20), Qt::red, QStringLiteral("Inside"));
        source.addGroup();
        const QUuid folder = source.activeLayer()->id;
        QVERIFY(source.placeLayer(inside, folder));
        source.selectLayers({folder}, folder);
        source.copySelection();
        QVERIFY(target.hasCopy());
        target.paste();
        QCOMPARE(target.history().undoLabel(), QString("Paste"));
        QCOMPARE(target.document()->layers.size(), 3);
        const Layer* pastedFolder = target.activeLayer();
        QVERIFY(pastedFolder->isGroup);
        QVERIFY(pastedFolder->id != folder);
        const Layer* found = nullptr;
        for (const Layer& layer : target.document()->layers)
            if (layer.name == QLatin1String("Inside")) found = &layer;
        QVERIFY(found);
        const Layer& pastedInside = *found;
        QCOMPARE(pastedInside.parentID, pastedFolder->id);
        QCOMPARE(flattenDocument(*target.document()).pixel(10, 10), qRgb(255, 0, 0));
        // In its own project, Paste still duplicates in place.
        source.paste();
        QCOMPARE(source.document()->layers.size(), 5);
        // Copying pixels from a selection elsewhere takes over.
        target.forgetCopy();
        QVERIFY(!source.hasCopy());
    }

    void canvasSizeAroundAnAnchor() {
        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        addPixels(session, QRectF(0, 0, 10, 10), Qt::red);
        QVERIFY(session.resizeCanvas(120, 100, 4, QColor(Qt::blue)));
        QCOMPARE(session.history().undoLabel(), QString("Canvas Size"));
        QCOMPARE(session.document()->width, 120);
        // Centered: everything moved by (10, 10); the added canvas is blue, the old one as it was.
        QCOMPARE(shown(session, 15, 15), qRgb(255, 0, 0));
        QCOMPARE(shown(session, 5, 5), qRgb(0, 0, 255));
        QCOMPARE(shown(session, 60, 50), qRgb(255, 255, 255));
        QCOMPARE(session.document()->layers.first().name, QString("Canvas Extension"));
        session.undo();
        // Shrinking from the bottom right keeps that corner.
        QVERIFY(session.resizeCanvas(50, 40, 8));
        QCOMPARE(session.document()->layers.last().transform.origin, QPointF(-50, -40));
    }

    void imageSizeResamplesLayersAndMasks() {
        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(10, 10, 20, 20), Qt::red);
        session.addLayerMask(false);
        QVERIFY(session.resizeImage(200, 160, 144));
        QCOMPARE(session.history().undoLabel(), QString("Image Size"));
        const Layer* layer = session.document()->layer(id);
        QCOMPARE(layer->transform.origin, QPointF(20, 20));
        QCOMPARE(layer->image.size(), QSize(40, 40));
        QCOMPARE(session.document()->resolution, 144.0);
        QCOMPARE(shown(session, 40, 40), qRgb(255, 255, 255)); // Still hidden by its black mask.
        session.deleteLayerMask();
        QCOMPARE(shown(session, 40, 40), qRgb(255, 0, 0));
        // Same pixels, new resolution only.
        QVERIFY(session.resizeImage(200, 160, 300));
        QCOMPARE(session.document()->layer(id)->image.size(), QSize(40, 40));
    }

    void trimAwayTransparentOrSameColor() {
        EditorSession session;
        session.newDocument(100, 80, 72, std::nullopt);
        addPixels(session, QRectF(20, 10, 30, 40), Qt::red);
        EditorSession::TrimOptions options;
        QCOMPARE(session.trimRect(options), QRect(20, 10, 30, 40));
        options.left = false;
        QCOMPARE(session.trimRect(options), QRect(0, 10, 50, 40));
        options.left = true;
        QVERIFY(session.trim(options));
        QCOMPARE(session.history().undoLabel(), QString("Trim"));
        QCOMPARE(session.document()->width, 30);
        QCOMPARE(shown(session, 0, 0), qRgb(255, 0, 0));
        // Nothing left to trim.
        QVERIFY(!session.trim(options));
    }

    void cropGeometry() {
        QCOMPARE(*CropMath::ratio(" 16 : 9 "), 16.0 / 9);
        QCOMPARE(*CropMath::ratio("2,39:1"), 2.39);
        QVERIFY(!CropMath::ratio("4"));
        QVERIFY(!CropMath::ratio("0:1"));
        QVERIFY(!CropMath::ratio("a:b"));
        // Dragged up and left, with a ratio the longer side wins; Alt grows from the start as the center.
        QCOMPARE(CropMath::create(QPointF(50, 50), QPointF(10.4, 30.6), std::nullopt), QRectF(10, 31, 40, 19));
        QCOMPARE(CropMath::create(QPointF(0, 0), QPointF(40, 10), 1.0), QRectF(0, 0, 40, 40));
        QCOMPARE(CropMath::create(QPointF(50, 50), QPointF(60, 70), std::nullopt, true), QRectF(40, 30, 20, 40));
        // A move keeps the size; the right edge alone follows its handle.
        const CropMath::Drag move{QPointF(10, 10), QRectF(0, 0, 50, 40), CropMath::Drag::Mode::Move, 0};
        QCOMPARE(move.updated(QPointF(15.2, 7), std::nullopt), QRectF(5, -3, 50, 40));
        const CropMath::Drag right{QPointF(50, 20), QRectF(0, 0, 50, 40), CropMath::Drag::Mode::Resize, 3};
        QCOMPARE(right.updated(QPointF(70, 25), std::nullopt), QRectF(0, 0, 70, 40));
        // Snapping: the dragged edge lands on a target within the tolerance; moves snap the nearest edge.
        CropMath::Snap snap{{0, 100}, {0, 80}, 5};
        QCOMPARE(snap.apply(QRectF(0, 0, 97, 40), right, QPointF(97, 25), std::nullopt), QRectF(0, 0, 100, 40));
        QCOMPARE(snap.apply(QRectF(3, 10, 50, 40), move, QPointF(13, 20), std::nullopt), QRectF(0, 10, 50, 40));
        QCOMPARE(snap.apply(QRectF(0, 0, 97, 40), right, QPointF(97, 25), 1.0), QRectF(0, 0, 97, 40)); // A ratio stays.
    }

    void cropToTheFrame() {
        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        addPixels(session, QRectF(20, 10, 30, 40), Qt::red);
        // The frame starts at the whole canvas, or at the selection's bounds.
        session.startCrop();
        QCOMPARE(*session.cropRect(), QRectF(0, 0, 100, 80));
        session.cancelCrop();
        QVERIFY(!session.cropRect());
        QCOMPARE(session.visibleCropRect(), QRectF(0, 0, 100, 80));
        selectRect(session, QRectF(20.3, 10, 30, 40));
        session.startCrop();
        QCOMPARE(*session.cropRect(), QRectF(20, 10, 31, 40));
        // A ratio reshapes the frame about its middle.
        session.setCropRatioChoice("1:1");
        QCOMPARE(*session.cropRect(), QRectF(20, 15, 31, 31));
        session.setCropRatioChoice("Free");
        session.setCropRect(QRectF(20, 10, 30, 40));
        QVERIFY(session.commitCrop());
        QCOMPARE(session.history().undoLabel(), QString("Crop"));
        QVERIFY(!session.cropRect());
        QCOMPARE(session.document()->size(), QSize(30, 40));
        QCOMPARE(shown(session, 0, 0), qRgb(255, 0, 0));
        QCOMPARE(shown(session, 29, 39), qRgb(255, 0, 0));
        // A frame past the canvas grows it, with transparent canvas around.
        session.setCropRect(QRectF(-10, 0, 40, 40));
        QVERIFY(session.commitCrop());
        QCOMPARE(session.document()->width, 40);
        QCOMPARE(shown(session, 10, 5), qRgb(255, 0, 0));
        session.undo();
        session.undo();
        QCOMPARE(session.document()->width, 100);
    }

    void layoutGridLines() {
        const LayoutGrid grid(64, 8);
        QCOMPARE(grid.step(), 8.0);
        QCOMPARE(grid.lines(20), (QList<double>{0, 8, 16}));
        QVERIFY(grid.isMajor(128) && !grid.isMajor(136));
        // An uneven step counts from the origin instead of adding up.
        const LayoutGrid uneven(10, 3);
        QCOMPARE(uneven.lines(10), (QList<double>{0, 3, 7, 10}));
        // Subdivisions never finer than a pixel; spacing within its range.
        QCOMPARE(LayoutGrid(4, 64).subdivisions(), 4);
        QCOMPARE(LayoutGrid(1, 1).spacing(), 2);
        GridAppearance appearance;
        QCOMPARE(appearance.subdivisionAlpha(), 0.28);
        appearance.preset = GridAppearance::Preset::Custom;
        appearance.customColor = Qt::green;
        QCOMPARE(appearance.color(), QColor(Qt::green));
    }

    void guidesAndSnapTo() {
        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        addPixels(session, QRectF(20, 10, 30, 40), Qt::red);
        session.beginGuideCreation(Qt::Vertical, 48, 3); // Snaps to the layer's right edge.
        QCOMPARE(session.displayedGuides().size(), 1);
        session.moveGuideDrag(61, 3);
        QCOMPARE(session.guideDrag()->position, 61.0);
        session.finishGuideDrag(false);
        QCOMPARE(session.history().undoLabel(), QString("New Guide"));
        // Letting go of a new one over a ruler makes nothing.
        session.beginGuideCreation(Qt::Horizontal, 30, 3);
        session.finishGuideDrag(true);
        QCOMPARE(session.document()->guides.size(), 1);
        QCOMPARE(session.history().undoLabel(), QString("New Guide"));
        // What moves snap to follows View › Snap To.
        QList<double> xs, ys;
        session.alignmentSnapTargets({}, false, xs, ys);
        QVERIFY(xs.contains(61) && xs.contains(0) && xs.contains(20));
        session.setViewOption(EditorSession::ViewOption::SnapToGuides, false);
        session.setViewOption(EditorSession::ViewOption::SnapToDocumentBounds, false);
        session.alignmentSnapTargets({}, false, xs, ys);
        QCOMPARE(xs, (QList<double>{0, 100, 20, 50})); // The background layer's edges and the red one's.
        session.setViewOption(EditorSession::ViewOption::SnapToGrid, true); // The grid is hidden: no snapping to it.
        session.alignmentSnapTargets({}, false, xs, ys);
        QCOMPARE(xs.size(), 4);
        session.setViewOption(EditorSession::ViewOption::Grid, true);
        session.alignmentSnapTargets({}, false, xs, ys);
        QVERIFY(xs.contains(64));
        session.setViewOption(EditorSession::ViewOption::Snap, false);
        session.alignmentSnapTargets({}, false, xs, ys);
        QVERIFY(xs.isEmpty());
        // Moving, then deleting by letting go on a ruler; both undo.
        const Guide guide = session.document()->guides.first();
        session.beginGuideMove(guide);
        session.moveGuideDrag(70, 3);
        session.finishGuideDrag(false);
        QCOMPARE(session.history().undoLabel(), QString("Move Guide"));
        session.beginGuideMove(session.document()->guides.first());
        session.finishGuideDrag(true);
        QCOMPARE(session.history().undoLabel(), QString("Delete Guide"));
        QVERIFY(session.document()->guides.isEmpty());
        session.undo();
        QCOMPARE(session.document()->guides.first().position, 70.0);
        // Locked guides can't be picked up.
        session.setViewOption(EditorSession::ViewOption::LockGuides, true);
        QVERIFY(!session.canEditGuides());
    }


    void alignAndDistribute() {
        QCOMPARE(alignmentOffset(LayerAlignment::Right, QRectF(0, 0, 10, 10), QRectF(0, 0, 100, 50)), QPointF(90, 0));
        QCOMPARE(alignmentOffset(LayerAlignment::VerticalCenter, QRectF(0, 0, 10, 10), QRectF(0, 0, 100, 50)), QPointF(0, 20));
        // Spacing: the outer two stay, the middle one moves so the gaps match.
        const QList<QPointF> spacing = distributionOffsets(LayerDistribution::HorizontalSpacing,
                                                           {QRectF(0, 0, 10, 10), QRectF(80, 0, 20, 10), QRectF(15, 0, 10, 10)});
        QCOMPARE(spacing, (QList<QPointF>{{0, 0}, {0, 0}, {25, 0}})); // Gaps of 30 each side.
        const QList<QPointF> centers = distributionOffsets(LayerDistribution::VerticalCenters,
                                                           {QRectF(0, 0, 10, 10), QRectF(0, 10, 10, 10), QRectF(0, 90, 10, 10)});
        QCOMPARE(centers[1], QPointF(0, 35));

        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        const QUuid a = addPixels(session, QRectF(10, 10, 10, 10), Qt::red);
        // One layer lines up with the canvas.
        QVERIFY(session.canAlignLayers());
        QVERIFY(!session.canDistributeLayers());
        session.alignLayers(LayerAlignment::Right);
        QCOMPARE(session.history().undoLabel(), QString("Align Right Edges"));
        QCOMPARE(session.document()->layer(a)->transform.origin, QPointF(90, 10));
        // Several line up with the box around them; three can be distributed.
        const QUuid b = addPixels(session, QRectF(0, 40, 20, 10), Qt::blue);
        const QUuid c = addPixels(session, QRectF(30, 60, 10, 10), Qt::green);
        session.selectLayers({a, b, c}, c);
        session.alignLayers(LayerAlignment::Left);
        QCOMPARE(session.document()->layer(a)->transform.origin.x(), 0.0);
        QCOMPARE(session.document()->layer(c)->transform.origin.x(), 0.0);
        QVERIFY(session.canDistributeLayers());
        session.distributeLayers(LayerDistribution::VerticalCenters);
        QCOMPARE(session.history().undoLabel(), QString("Distribute Vertical Centers"));
        QCOMPARE(session.document()->layer(b)->transform.origin.y(), 35.0); // Centered between 15 and 65.
        // With a selection, they line up with it.
        selectRect(session, QRectF(50, 0, 30, 80));
        session.alignLayers(LayerAlignment::HorizontalCenter);
        QCOMPARE(session.document()->layer(b)->transform.origin.x(), 55.0);
    }

    void typedTransformValues() {
        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(10, 10, 20, 10), Qt::red);
        QCOMPARE(*session.transformPixelSize(), QSizeF(20, 10));
        // Typing shows at once and applies as one step when the field lets go.
        session.changeTransformFromFields([](LayerTransform& t) { t.origin.setX(4); });
        session.changeTransformFromFields([](LayerTransform& t) { t.origin.setX(40); });
        QVERIFY(session.transformEdit());
        QCOMPARE(session.document()->layer(id)->transform.origin.x(), 10.0);
        session.finishTransformFields();
        QVERIFY(!session.transformEdit());
        QCOMPARE(session.history().undoLabel(), QString("Transform Layer"));
        QCOMPARE(session.document()->layer(id)->transform.origin.x(), 40.0);
        session.undo();
        QCOMPARE(session.document()->layer(id)->transform.origin.x(), 10.0);
    }


    void distortGeometry() {
        const DistortWarp::Corners square{QPointF(0, 0), QPointF(10, 0), QPointF(10, 10), QPointF(0, 10)};
        QVERIFY(DistortWarp::isConvex(square));
        const auto map = DistortWarp::homography({QPointF(0, 0), QPointF(20, 0), QPointF(15, 10), QPointF(5, 10)});
        QCOMPARE(map(QPointF(1, 1)), QPointF(15, 10));
        QCOMPARE(map(QPointF(0, 1)), QPointF(5, 10));
        // A corner pulled past its neighbours folds the shape: usable, not convex.
        const DistortWarp::Corners folded{QPointF(0, 0), QPointF(10, 0), QPointF(0, 10), QPointF(10, 10)};
        QVERIFY(!DistortWarp::isConvex(folded));
        QVERIFY(!DistortWarp::isUsable({QPointF(0, 0), QPointF(1, 0), QPointF(2, 0), QPointF(3, 0)}));
        // Warped pixels fill the shape and nothing outside it.
        QImage red(10, 10, QImage::Format_ARGB32_Premultiplied);
        red.fill(Qt::red);
        LayerTransform box;
        box.size = QSizeF(10, 10);
        const auto warped = DistortWarp::warp(red, box, {QPointF(0, 0), QPointF(40, 0), QPointF(30, 20), QPointF(10, 20)}, false);
        QVERIFY(warped);
        QCOMPARE(warped->transform.size, QSizeF(40, 20));
        QCOMPARE(QColor(warped->image.pixel(20, 10)), QColor(Qt::red));
        QCOMPARE(qAlpha(warped->image.pixel(1, 18)), 0);
        QVERIFY(DistortWarp::warp(red, box, folded, false));
    }

    void distortLayerAndGroup() {
        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(10, 10, 20, 20), Qt::red);
        session.addLayerMask(true);
        session.beginTransform();
        session.beginDistort();
        QVERIFY(session.transformEdit()->persistent);
        session.previewCorners({QPointF(10, 10), QPointF(50, 10), QPointF(40, 30), QPointF(20, 30)});
        // Previewed, not yet a step.
        QCOMPARE(session.document()->layer(id)->transform.size, QSizeF(20, 20));
        QCOMPARE(session.displayDocument().layer(id)->transform.size, QSizeF(40, 20));
        session.commitTransform();
        QCOMPARE(session.history().undoLabel(), QString("Distort"));
        const Layer* layer = session.document()->layer(id);
        QCOMPARE(layer->transform.origin, QPointF(10, 10));
        QCOMPARE(layer->transform.size, QSizeF(40, 20));
        QCOMPARE(layer->transform.rotation, 0.0);
        QCOMPARE(layer->mask->pixels.size(), QSize(1, 1)); // A uniform mask covers any shape as it is.
        QCOMPARE(shown(session, 30, 20), qRgb(255, 0, 0));
        QCOMPARE(shown(session, 12, 28), qRgb(255, 255, 255)); // Outside the shape.
        session.undo();
        QCOMPARE(session.document()->layer(id)->transform.size, QSizeF(20, 20));
        // Cancel leaves the layer as it was; two layers distort together as one shape.
        const QUuid other = addPixels(session, QRectF(40, 10, 20, 20), Qt::blue);
        session.selectLayers({id, other}, other);
        session.beginTransform();
        session.beginDistort();
        const DistortWarp::Corners box = *session.transformEdit()->corners;
        QCOMPARE(box[0], QPointF(10, 10));
        QCOMPARE(box[2], QPointF(60, 30));
        session.previewCorners({box[0], box[1] + QPointF(0, -10), box[2] + QPointF(0, 10), box[3]});
        session.cancelTransform();
        QCOMPARE(session.document()->layer(other)->transform.size, QSizeF(20, 20));
        session.beginTransform();
        session.beginDistort();
        session.previewCorners({box[0], box[1] + QPointF(0, -10), box[2] + QPointF(0, 10), box[3]});
        session.commitTransform();
        QCOMPARE(session.history().undoLabel(), QString("Distort Layers"));
        QVERIFY(session.document()->layer(other)->transform.size.height() > 20);
        QCOMPARE(session.document()->layer(id)->transform.origin.x(), 10.0);
    }

    void distances() {
        // Moving: from each side to the nearest edge facing it, of a layer level with it or the canvas.
        const QList<DistanceLine> moving = LayerDistances::moving(QRectF(40, 10, 20, 20), {QRectF(10, 15, 10, 10), QRectF(70, 60, 10, 10)}, QSizeF(100, 80));
        QCOMPARE(moving.size(), 4);
        QCOMPARE(moving[0], (DistanceLine{true, 20, 40, 20})); // To the layer on the left, across the rows both cover.
        QCOMPARE(moving[1], (DistanceLine{true, 60, 100, 20})); // The other layer isn't level: the canvas edge.
        QCOMPARE(moving[2], (DistanceLine{false, 0, 10, 50}));
        QCOMPARE(moving[3], (DistanceLine{false, 30, 80, 50}));
        // Between two apart: only the gaps; one inside the other: the insets on each side.
        QCOMPARE(LayerDistances::between(QRectF(0, 0, 10, 10), QRectF(30, 0, 10, 10)), (QList<DistanceLine>{{true, 10, 30, 5}}));
        const QList<DistanceLine> inside = LayerDistances::between(QRectF(20, 20, 10, 10), QRectF(0, 0, 100, 80));
        QCOMPARE(inside.size(), 4);
        QCOMPARE(inside[0], (DistanceLine{true, 0, 20, 25}));
        QCOMPARE(inside[3], (DistanceLine{false, 30, 80, 25}));
        // The session shows them only with View › Show › Distances on.
        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        addPixels(session, QRectF(10, 10, 20, 20), Qt::red);
        session.beginTransform();
        LayerTransform draft = session.transformEdit()->draft;
        session.showMovingDistances(draft);
        QVERIFY(session.distanceLines().isEmpty());
        session.setViewOption(EditorSession::ViewOption::Distances, true);
        session.showMovingDistances(draft);
        QCOMPARE(session.distanceLines().size(), 4);
        QCOMPARE(session.distanceLines()[0], (DistanceLine{true, 0, 10, 20}));
        session.cancelTransform();
        session.showHoverDistances(QPointF(90, 70));
        QCOMPARE(session.distanceLines().size(), 4); // To the canvas, with nothing else under the pointer.
        session.setViewOption(EditorSession::ViewOption::Distances, false);
        QVERIFY(session.distanceLines().isEmpty());
    }

};

QTEST_GUILESS_MAIN(EditTests)
#include "EditTests.moc"
