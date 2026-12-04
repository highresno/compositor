// Smart objects: converting layers into one, transforming without losing detail, editing the contents (every instance
// following), rasterizing, and saving the contents as a project inside the project.

#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "document/ProjectStore.h"
#include "document/SmartObject.h"

#include <QPainter>
#include <QTemporaryDir>
#include <QtTest>

using namespace pe;

namespace {

Layer pixelLayer(const QString& name, const QRect& rect, const QColor& color) {
    Layer layer;
    layer.id = QUuid::createUuid();
    layer.name = name;
    layer.image = QImage(rect.size(), QImage::Format_RGBA8888_Premultiplied);
    layer.image.fill(color);
    // A diagonal of another color, so scaling shows.
    QPainter painter(&layer.image);
    painter.setPen(QColor(Qt::black));
    painter.drawLine(0, 0, rect.width() - 1, rect.height() - 1);
    painter.end();
    layer.transform.origin = rect.topLeft();
    layer.transform.size = rect.size();
    return layer;
}

// A 200 × 100 canvas: a white Background, a red square and a blue one.
Document sample() {
    Document doc;
    doc.width = 200;
    doc.height = 100;
    Layer background = pixelLayer(QStringLiteral("Background"), QRect(0, 0, 200, 100), Qt::white);
    background.image.fill(Qt::white);
    doc.layers = {background, pixelLayer(QStringLiteral("Red"), QRect(20, 10, 40, 30), Qt::red),
                  pixelLayer(QStringLiteral("Blue"), QRect(50, 30, 60, 50), Qt::blue)};
    doc.activeLayerID = doc.layers.last().id;
    return doc;
}

QUuid idOf(const EditorSession& session, const QString& name) {
    for (const Layer& layer : session.document()->layers)
        if (layer.name == name) return layer.id;
    return {};
}

int differingPixels(const QImage& a, const QImage& b, int tolerance = 2) {
    if (a.size() != b.size()) return -1;
    const QImage x = a.convertToFormat(QImage::Format_RGBA8888), y = b.convertToFormat(QImage::Format_RGBA8888);
    int count = 0;
    for (int row = 0; row < x.height(); ++row) {
        const uchar* p = x.constScanLine(row);
        const uchar* q = y.constScanLine(row);
        for (int i = 0; i < x.width() * 4; i += 4) {
            bool same = true;
            for (int c = 0; c < 4; ++c) same = same && std::abs(p[i + c] - q[i + c]) <= tolerance;
            if (!same) ++count;
        }
    }
    return count;
}

// Red and Blue into one smart object.
void convertBoth(EditorSession& session) {
    session.selectLayers({idOf(session, "Red"), idOf(session, "Blue")}, idOf(session, "Blue"));
    session.convertToSmartObject();
}

} // namespace

class SmartObjectTests : public QObject {
    Q_OBJECT
private slots:
    void convertingKeepsTheLookAndHoldsTheLayers() {
        EditorSession session;
        session.openContents(sample());
        const QImage before = flattenDocument(*session.document());
        convertBoth(session);
        const Document& doc = *session.document();
        QCOMPARE(doc.layers.size(), 2);
        const Layer* smart = session.activeLayer();
        QVERIFY(smart && smart->isSmartObject());
        QCOMPARE(smart->name, QString("Blue")); // The topmost layer's name.
        QCOMPARE(session.history().undoLabel(), QString("Convert to Smart Object"));
        // The contents just hold the two squares, from (20, 10) to (110, 80).
        QCOMPARE(QSize(smart->smart->width, smart->smart->height), QSize(90, 70));
        QCOMPARE(smart->transform.origin, QPointF(20, 10));
        QCOMPARE(smart->transform.size, QSizeF(90, 70));
        QCOMPARE(smart->smart->layers.size(), 2);
        QCOMPARE(smart->smart->layers[0].transform.origin, QPointF(0, 0));
        QCOMPARE(smart->smart->layers[1].transform.origin, QPointF(30, 20));
        QCOMPARE(differingPixels(flattenDocument(doc), before), 0);
        session.undo();
        QCOMPARE(session.document()->layers.size(), 3);
    }

    void foldersGoInsideWithTheirContents() {
        EditorSession session;
        session.openContents(sample());
        session.selectLayers({idOf(session, "Red"), idOf(session, "Blue")}, idOf(session, "Blue"));
        session.groupSelectedLayers();
        const QUuid folder = session.activeLayer()->id;
        session.selectLayers({folder}, folder);
        session.convertToSmartObject();
        const Layer* smart = session.activeLayer();
        QVERIFY(smart->isSmartObject());
        QCOMPARE(session.document()->layers.size(), 2);
        QCOMPARE(smart->smart->layers.size(), 3);
        QVERIFY(smart->smart->layers[0].isGroup || smart->smart->layers[2].isGroup);
    }

    void transformingNeverLosesDetail() {
        EditorSession session;
        session.openContents(sample());
        convertBoth(session);
        const QImage before = flattenDocument(*session.document());
        const qint64 key = session.activeLayer()->image.cacheKey();
        // Down to a tenth and back, turned and turned back: the picture is never redrawn smaller.
        for (const auto& step : {std::pair{0.1, 30.0}, std::pair{1.0, 0.0}}) {
            session.beginTransform();
            LayerTransform draft = session.activeLayer()->transform;
            const QPointF center = draft.center();
            draft.size = QSizeF(90 * step.first, 70 * step.first);
            draft.origin = center - QPointF(draft.size.width() / 2, draft.size.height() / 2);
            draft.rotation = step.second;
            session.previewTransform(draft);
            session.commitTransform();
            QVERIFY(session.activeLayer()->isSmartObject());
            QCOMPARE(session.activeLayer()->image.cacheKey(), key);
        }
        QCOMPARE(differingPixels(flattenDocument(*session.document()), before), 0);
    }

    void paintingIsRefusedUntilRasterized() {
        EditorSession session;
        session.openContents(sample());
        convertBoth(session);
        QVERIFY(!session.canPaint());
        QVERIFY(session.paintRefusal().contains("smart object"));
        QSignalSpy refused(&session, &EditorSession::paintRefused);
        QVERIFY(!session.beginBrushStroke(QPointF(30, 30)));
        QCOMPARE(refused.size(), 1);
        session.rasterizeSmartObject();
        QVERIFY(!session.activeLayer()->smart);
        QVERIFY(session.canPaint());
        session.undo();
        QVERIFY(session.activeLayer()->isSmartObject());
    }

    void distortingIsRefused() {
        EditorSession session;
        session.openContents(sample());
        convertBoth(session);
        QSignalSpy refused(&session, &EditorSession::actionRefused);
        session.beginTransform();
        session.beginDistort();
        QCOMPARE(refused.size(), 1);
        QVERIFY(!session.transformEdit()->corners);
        session.cancelTransform();
    }

    void editingContentsUpdatesEveryInstance() {
        EditorSession session;
        session.openContents(sample());
        convertBoth(session);
        const QUuid first = session.activeLayer()->id;
        session.duplicateLayers({first});
        const QUuid instance = session.activeLayer()->id;
        session.selectLayers({first}, first);
        session.newSmartObjectViaCopy();
        const QUuid independent = session.activeLayer()->id;
        const Document* doc = &*session.document();
        QCOMPARE(doc->layer(instance)->smart->id, doc->layer(first)->smart->id);
        QVERIFY(doc->layer(independent)->smart->id != doc->layer(first)->smart->id);

        // The contents edited in their tab: the red square gone.
        Document contents = *doc->layer(first)->smart;
        contents.layers.removeAt(0);
        QVERIFY(session.updateSmartObject(contents.id, contents));
        QCOMPARE(session.history().undoLabel(), QString("Edit Smart Object"));
        doc = &*session.document();
        QCOMPARE(doc->layer(first)->smart->layers.size(), 1);
        QCOMPARE(doc->layer(instance)->smart->layers.size(), 1);
        QCOMPARE(doc->layer(independent)->smart->layers.size(), 2);
        QVERIFY(doc->layer(first)->isSmartObject());
        // The red square's corner is clear now in the picture.
        QCOMPARE(qAlpha(doc->layer(first)->image.pixel(2, 2)), 0);
        // Gone from the document: nothing to update.
        session.selectLayers({first, instance}, first);
        session.rasterizeSmartObject();
        QVERIFY(!session.updateSmartObject(contents.id, contents));
    }

    void newContentsKeepTheScaleAndCenter() {
        EditorSession session;
        session.openContents(sample());
        convertBoth(session);
        session.beginTransform();
        LayerTransform draft = session.activeLayer()->transform;
        draft.size = QSizeF(45, 35); // Half size.
        draft.rotation = 15;
        session.previewTransform(draft);
        session.commitTransform();
        const QPointF center = session.activeLayer()->transform.center();
        Document contents = *session.activeLayer()->smart;
        contents.width = 180; // Twice as wide inside.
        QVERIFY(session.updateSmartObject(contents.id, contents));
        const LayerTransform now = session.activeLayer()->transform;
        QCOMPARE(now.size, QSizeF(90, 35));
        QCOMPARE(now.rotation, 15.0);
        QVERIFY(std::abs(now.center().x() - center.x()) < 1e-9 && std::abs(now.center().y() - center.y()) < 1e-9);
    }

    void imageSizeScalesWithoutRedrawing() {
        EditorSession session;
        session.openContents(sample());
        convertBoth(session);
        const qint64 key = session.activeLayer()->image.cacheKey();
        QVERIFY(session.resizeImage(100, 50, 72, Sampling::High));
        const Layer* smart = session.activeLayer();
        QVERIFY(smart->isSmartObject());
        QCOMPARE(smart->image.cacheKey(), key);
        QCOMPARE(smart->transform.origin, QPointF(10, 5));
        QCOMPARE(smart->transform.size, QSizeF(45, 35));
    }

    void savedAsAProjectInsideTheProject() {
        QTemporaryDir dir;
        const QString path = dir.filePath("smart.comp");
        EditorSession session;
        session.openContents(sample());
        convertBoth(session);
        const QUuid first = session.activeLayer()->id;
        session.duplicateLayers({first});
        // A smart object inside the smart object.
        Document contents = *session.document()->layer(first)->smart;
        {
            EditorSession inner;
            inner.openContents(contents);
            inner.selectLayers({inner.document()->layers[0].id}, inner.document()->layers[0].id);
            inner.convertToSmartObject();
            contents = *inner.document();
        }
        QVERIFY(session.updateSmartObject(contents.id, contents));
        const QImage before = flattenDocument(*session.document());
        QCOMPARE(session.save(path), QString());
        // One copy of the shared contents, a project of its own, with the inner one inside it.
        const QString folder = dir.filePath("smart.comp/images/" + ProjectStore::uuidString(contents.id) + ".comp");
        QVERIFY(QFileInfo(folder + "/manifest.json").isFile());
        QCOMPARE(QDir(dir.filePath("smart.comp/images")).entryList({"*.comp"}, QDir::Dirs).size(), 1);
        QCOMPARE(QDir(folder + "/images").entryList({"*.comp"}, QDir::Dirs).size(), 1);
        // The contents open on their own too.
        QVERIFY(ProjectStore::load(folder).document);

        EditorSession reopened;
        QCOMPARE(reopened.open(path), QString());
        const Document& doc = *reopened.document();
        QCOMPARE(doc.layers.size(), 3);
        QVERIFY(doc.layers[1].isSmartObject() && doc.layers[2].isSmartObject());
        // Instances still share their contents.
        QCOMPARE(doc.layers[1].smart.get(), doc.layers[2].smart.get());
        QCOMPARE(doc.layers[1].smart->id, contents.id);
        QCOMPARE(SmartObject::nestingDepth(doc), 2);
        QCOMPARE(differingPixels(flattenDocument(doc), before), 0);
    }

    void rasterizedOnesAreSavedAsPixels() {
        QTemporaryDir dir;
        const QString path = dir.filePath("flat.comp");
        EditorSession session;
        session.openContents(sample());
        convertBoth(session);
        session.rasterizeSmartObject();
        QCOMPARE(session.save(path), QString());
        QCOMPARE(QDir(dir.filePath("flat.comp/images")).entryList({"*.comp"}, QDir::Dirs).size(), 0);
        EditorSession reopened;
        QCOMPARE(reopened.open(path), QString());
        QVERIFY(!reopened.document()->layers[1].smart);
    }

    void placingAnImageMakesASmartObject() {
        EditorSession session;
        session.openContents(sample());
        QImage big(400, 100, QImage::Format_RGBA8888_Premultiplied);
        big.fill(Qt::green);
        session.placeEmbedded(SmartObject::fromImage(big, "Green", 72), "Green");
        const Layer* placed = session.activeLayer();
        QVERIFY(placed->isSmartObject());
        QCOMPARE(placed->name, QString("Green"));
        // Fitted inside the 200 × 100 canvas, the picture kept at full size.
        QCOMPARE(placed->transform.size, QSizeF(200, 50));
        QCOMPARE(placed->image.size(), QSize(400, 100));
        QCOMPARE(session.history().undoLabel(), QString("Place Embedded"));
        // Replaced with something else, it keeps its scale.
        QImage small(100, 100, QImage::Format_RGBA8888_Premultiplied);
        small.fill(Qt::yellow);
        QVERIFY(session.replaceSmartObjectContents(SmartObject::fromImage(small, "Yellow", 72)));
        QCOMPARE(session.activeLayer()->transform.size, QSizeF(50, 50));
    }

    void contentsOpenUnmodifiedAndSaveIntoTheLayer() {
        EditorSession parent;
        parent.openContents(sample());
        convertBoth(parent);
        EditorSession tab;
        tab.openContents(*parent.activeLayer()->smart);
        QVERIFY(!tab.isModified());
        QVERIFY(tab.filePath().isEmpty());
        tab.addBlankLayer();
        QVERIFY(tab.isModified());
        QVERIFY(parent.updateSmartObject(tab.document()->id, *tab.document()));
        tab.markSaved();
        QVERIFY(!tab.isModified());
        QCOMPARE(parent.activeLayer()->smart->layers.size(), 3);
    }
};

QTEST_MAIN(SmartObjectTests)
#include "SmartObjectTests.moc"
