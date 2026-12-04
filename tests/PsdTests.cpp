// Photoshop import: layers, folders, masks, clipping, blend modes, artboards and the conversion report, from small
// files written here the way Photoshop lays them out.

#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "TestCmykProfile.h"
#include "document/PsdImport.h"

#include <QtEndian>
#include <QtTest>
#include <cstring>
#include "document/Shape.h"
#include "document/Text.h"

using namespace pe;

namespace {

struct PsdLayer {
    QString name;
    QRect rect;
    QColor color = Qt::transparent; // Filled over `rect`.
    QByteArray blend = "norm";
    quint8 opacity = 255;
    bool clipping = false, hidden = false, rle = false;
    int section = 0; // lsct: 1 open folder, 3 its bottom divider.
    QRect maskRect;
    quint8 maskDefault = 255, maskFill = 0;
    bool hasMask = false;
    QList<std::pair<QByteArray, QByteArray>> extra;
};

struct Writer {
    QByteArray data;
    void u8(int v) { data.append(char(v)); }
    void u16(int v) { char b[2]; qToBigEndian<quint16>(quint16(v), b); data.append(b, 2); }
    void u32(qint64 v) { char b[4]; qToBigEndian<quint32>(quint32(v), b); data.append(b, 4); }
    void i32(int v) { u32(quint32(v)); }
    void raw(const QByteArray& v) { data.append(v); }
};

// Descriptor pieces, as Photoshop writes them.
void f64(Writer& w, double v) { char b[8]; quint64 bits; std::memcpy(&bits, &v, 8); qToBigEndian<quint64>(bits, b); w.raw(QByteArray(b, 8)); }
void key(Writer& w, const QByteArray& k) { w.u32(k.size() == 4 ? 0 : k.size()); w.raw(k); }
void unicode(Writer& w, const QString& text) { w.u32(text.size()); for (QChar c : text) w.u16(c.unicode()); }

QByteArray typeLayer(const QString& text, const QByteArray& engine, double tx, double ty) {
    Writer w;
    w.u16(1);
    for (double v : {1.0, 0.0, 0.0, 1.0, tx, ty}) f64(w, v);
    w.u16(50);
    w.u32(16);
    unicode(w, "");
    key(w, "TxLr");
    w.u32(2);
    key(w, "Txt ");
    w.raw("TEXT");
    unicode(w, text);
    key(w, "EngineData");
    w.raw("tdta");
    w.u32(engine.size());
    w.raw(engine);
    // A warp of none.
    w.u16(1);
    w.u32(16);
    unicode(w, "");
    key(w, "warp");
    w.u32(1);
    key(w, "warpStyle");
    w.raw("enum");
    key(w, "warpStyle");
    key(w, "warpNone");
    return w.data;
}

QByteArray unitValue(const QByteArray& name, double v) {
    Writer w;
    w.raw(name);
    w.raw("UntF#Pxl");
    f64(w, v);
    return w.data;
}

// PackBits, literal runs only.
QByteArray packRow(const QByteArray& row) {
    QByteArray out;
    for (int i = 0; i < row.size(); i += 128) {
        const QByteArray run = row.mid(i, 128);
        out.append(char(run.size() - 1));
        out.append(run);
    }
    return out;
}

QByteArray channel(const QByteArray& plane, int width, int height, bool rle) {
    Writer w;
    if (!rle || width == 0) {
        w.u16(0);
        w.raw(plane);
        return w.data;
    }
    w.u16(1);
    QList<QByteArray> rows;
    for (int y = 0; y < height; ++y) rows.append(packRow(plane.mid(y * width, width)));
    for (const QByteArray& row : rows) w.u16(int(row.size()));
    for (const QByteArray& row : rows) w.raw(row);
    return w.data;
}

QByteArray psd(int width, int height, const QList<PsdLayer>& layers, const QByteArray& icc = {}) {
    Writer w;
    w.raw("8BPS");
    w.u16(1);
    w.raw(QByteArray(6, 0));
    w.u16(3);
    w.u32(height);
    w.u32(width);
    w.u16(8);
    w.u16(3);
    w.u32(0);
    // Resolution: 144 DPI.
    Writer res;
    res.raw("8BIM");
    res.u16(0x03ED);
    res.u16(0);
    res.u32(16);
    res.u32(144 << 16);
    res.u16(1);
    res.u16(1);
    res.u32(144 << 16);
    res.u16(1);
    res.u16(1);
    if (!icc.isEmpty()) {
        res.raw("8BIM");
        res.u16(0x040F);
        res.u16(0);
        res.u32(quint32(icc.size()));
        res.raw(icc);
        if (icc.size() % 2) res.raw(QByteArray(1, 0));
    }
    w.u32(res.data.size());
    w.raw(res.data);

    Writer info;
    info.u16(layers.size());
    QList<QList<QByteArray>> channelData;
    for (const PsdLayer& layer : layers) {
        const int lw = layer.rect.width(), lh = layer.rect.height();
        QList<std::pair<int, QByteArray>> planes;
        const QColor c = layer.color;
        if (lw > 0 && lh > 0) {
            planes.append({-1, channel(QByteArray(lw * lh, char(c.alpha())), lw, lh, layer.rle)});
            planes.append({0, channel(QByteArray(lw * lh, char(c.red())), lw, lh, layer.rle)});
            planes.append({1, channel(QByteArray(lw * lh, char(c.green())), lw, lh, layer.rle)});
            planes.append({2, channel(QByteArray(lw * lh, char(c.blue())), lw, lh, layer.rle)});
        } else {
            for (int id : {-1, 0, 1, 2}) planes.append({id, channel({}, 0, 0, false)});
        }
        if (layer.hasMask)
            planes.append({-2, channel(QByteArray(layer.maskRect.width() * layer.maskRect.height(), char(layer.maskFill)),
                                       layer.maskRect.width(), layer.maskRect.height(), false)});
        info.i32(layer.rect.top());
        info.i32(layer.rect.left());
        info.i32(layer.rect.top() + lh);
        info.i32(layer.rect.left() + lw);
        info.u16(planes.size());
        QList<QByteArray> bytes;
        for (const auto& [id, plane] : planes) {
            info.u16(quint16(qint16(id)));
            info.u32(plane.size());
            bytes.append(plane);
        }
        channelData.append(bytes);
        info.raw("8BIM");
        info.raw(layer.blend);
        info.u8(layer.opacity);
        info.u8(layer.clipping ? 1 : 0);
        info.u8(layer.hidden ? 2 : 0);
        info.u8(0);
        Writer extra;
        if (layer.hasMask) {
            extra.u32(20);
            extra.i32(layer.maskRect.top());
            extra.i32(layer.maskRect.left());
            extra.i32(layer.maskRect.top() + layer.maskRect.height());
            extra.i32(layer.maskRect.left() + layer.maskRect.width());
            extra.u8(layer.maskDefault);
            extra.u8(0);
            extra.u16(0);
        } else {
            extra.u32(0);
        }
        extra.u32(0);
        const QByteArray latin = layer.name.toLatin1();
        extra.u8(latin.size());
        extra.raw(latin);
        for (int pad = (4 - ((latin.size() + 1) % 4)) % 4; pad > 0; --pad) extra.u8(0);
        QList<std::pair<QByteArray, QByteArray>> blocks = layer.extra;
        Writer unicode;
        unicode.u32(layer.name.size());
        for (QChar ch : layer.name) unicode.u16(ch.unicode());
        blocks.append({"luni", unicode.data});
        if (layer.section) {
            Writer section;
            section.u32(layer.section);
            blocks.append({"lsct", section.data});
        }
        for (const auto& [key, payload] : blocks) {
            extra.raw("8BIM");
            extra.raw(key);
            QByteArray padded = payload;
            if (padded.size() % 2) padded.append(char(0));
            extra.u32(padded.size());
            extra.raw(padded);
        }
        info.u32(extra.data.size());
        info.raw(extra.data);
    }
    for (const QList<QByteArray>& bytes : channelData)
        for (const QByteArray& plane : bytes) info.raw(plane);
    if (info.data.size() % 2) info.u8(0);
    Writer section;
    section.u32(info.data.size());
    section.raw(info.data);
    section.u32(0); // Global mask info.
    w.u32(section.data.size());
    w.raw(section.data);
    // Merged image: raw, white.
    w.u16(0);
    w.raw(QByteArray(width * height * 3, char(255)));
    return w.data;
}

// A descriptor holding an artboard's rectangle, as `artb` carries it (just the parts the reader looks at).
QByteArray artboard(QRect rect) {
    Writer w;
    w.u32(16);
    w.raw("artboardRect");
    w.raw("Objc");
    const auto number = [&](const char* key, double value) {
        w.u32(0);
        w.raw(key);
        w.raw("UntF");
        w.raw("#Pxl");
        quint64 bits;
        std::memcpy(&bits, &value, sizeof bits);
        char b[8];
        qToBigEndian<quint64>(bits, b);
        w.data.append(b, 8);
    };
    number("Top ", rect.top());
    number("Left", rect.left());
    number("Btom", rect.top() + rect.height());
    number("Rght", rect.left() + rect.width());
    return w.data;
}

const Layer* named(const Document& doc, const QString& name) {
    for (const Layer& layer : doc.layers)
        if (layer.name == name) return &layer;
    return nullptr;
}

} // namespace

class PsdTests : public QObject {
    Q_OBJECT
private slots:
    void layersFoldersMasksAndClipping() {
        QList<PsdLayer> layers;
        layers.append({.name = "Base", .rect = QRect(0, 0, 100, 80), .color = QColor(255, 255, 255)});
        layers.append({.name = "</Layer group>", .rect = QRect(), .section = 3});
        layers.append({.name = "Red", .rect = QRect(10, 10, 30, 20), .color = QColor(255, 0, 0), .rle = true,
                       .maskRect = QRect(10, 10, 15, 20), .maskDefault = 0, .maskFill = 255, .hasMask = true});
        layers.append({.name = "Clipped", .rect = QRect(0, 0, 100, 80), .color = QColor(0, 0, 255), .blend = "mul ", .opacity = 128,
                       .clipping = true});
        layers.append({.name = "Odd", .rect = QRect(50, 50, 5, 5), .color = QColor(0, 255, 0), .blend = "diss", .hidden = true,
                       .extra = {{"TySh", QByteArray(8, 0)}}});
        layers.append({.name = "Folder Æ", .rect = QRect(), .section = 1});
        const PsdImport::Result read = PsdImport::read(psd(100, 80, layers), "Test.psd", 1'000'000);
        QCOMPARE(read.error, QString());
        QCOMPARE(read.boards.size(), qsizetype(1));
        const Document& doc = read.boards.first().document;
        QCOMPARE(QSize(doc.width, doc.height), QSize(100, 80));
        QCOMPARE(doc.resolution, 144.0);
        QCOMPARE(doc.layers.size(), qsizetype(5));
        const Layer* folder = named(doc, "Folder Æ");
        QVERIFY(folder && folder->isGroup);
        const Layer* red = named(doc, "Red");
        QVERIFY(red);
        QCOMPARE(red->parentID, folder->id);
        QCOMPARE(red->transform.origin, QPointF(10, 10));
        QCOMPARE(red->image.size(), QSize(30, 20));
        QCOMPARE(red->image.pixelColor(5, 5), QColor(255, 0, 0));
        // The mask covers its left half only; the rest takes its default, black.
        QVERIFY(red->mask.has_value());
        QVERIFY(!red->mask->placement);
        QCOMPARE(qGray(red->mask->pixels.pixel(5, 5)), 255);
        QCOMPARE(qGray(red->mask->pixels.pixel(25, 5)), 0);
        const Layer* clipped = named(doc, "Clipped");
        QCOMPARE(clipped->maskSourceID, red->id);
        QCOMPARE(clipped->blendMode, BlendMode::Multiply);
        QVERIFY(std::abs(clipped->opacity - 128 / 255.0) < 1e-6);
        const Layer* odd = named(doc, "Odd");
        QVERIFY(!odd->visible);
        QCOMPARE(odd->blendMode, BlendMode::Normal);
        QStringList report;
        for (const auto& conversion : read.conversions) report << conversion.layerName + ": " + conversion.message;
        QVERIFY2(report.size() == 2, qPrintable(report.join('\n')));
        QVERIFY(report.join('\n').contains("Dissolve"));
        QVERIFY(report.join('\n').contains("Type comes in as pixels"));
        // As the canvas shows it: red where the mask shows it, multiplied with half-strength blue.
        const QImage flat = flattenDocument(doc);
        const QColor shown = flat.pixelColor(15, 15);
        QVERIFY2(shown.red() > 100 && shown.green() < 20 && shown.blue() < 20, qPrintable(shown.name()));
        QCOMPARE(flat.pixelColor(30, 15), QColor(255, 255, 255)); // Masked out, and nothing to clip to there.

        // Into an open document: a folder named after the file, centered.
        EditorSession session;
        session.newDocument(300, 200, 72, QColor(Qt::white));
        session.importDocument(doc, "Test");
        QCOMPARE(session.history().undoLabel(), QString("Import Photoshop File"));
        const Layer* top = session.activeLayer();
        QVERIFY(top->isGroup);
        QCOMPARE(top->name, QString("Test"));
        QCOMPARE(named(*session.document(), "Red")->transform.origin, QPointF(110, 70));
    }

    void artboardsOpenAsTheirOwnDocuments() {
        QList<PsdLayer> layers;
        layers.append({.name = "</Layer group>", .section = 3});
        layers.append({.name = "Inside", .rect = QRect(210, 20, 10, 10), .color = Qt::red});
        layers.append({.name = "Board B", .section = 1, .extra = {{"artb", artboard(QRect(200, 0, 100, 50))}}});
        layers.append({.name = "</Layer group>", .section = 3});
        layers.append({.name = "Also", .rect = QRect(5, 5, 10, 10), .color = Qt::blue});
        layers.append({.name = "Board A", .section = 1, .extra = {{"artb", artboard(QRect(0, 0, 150, 60))}}});
        const PsdImport::Result read = PsdImport::read(psd(400, 100, layers), "Boards.psd", 1'000'000);
        QCOMPARE(read.error, QString());
        QVERIFY(read.artboards);
        QCOMPARE(read.boards.size(), qsizetype(2));
        QCOMPARE(read.boards[0].name, QString("Board B"));
        const Document& b = read.boards[0].document;
        QCOMPARE(QSize(b.width, b.height), QSize(100, 50));
        QCOMPARE(b.layers.size(), qsizetype(1));
        QCOMPARE(b.layers.first().transform.origin, QPointF(10, 20));
        QVERIFY(b.layers.first().parentID.isNull());
        QCOMPARE(read.boards[1].document.width, 150);
    }

    void typeAndShapesStayEditable() {
        const QByteArray engine =
            "<< /EngineDict << /StyleRun << /RunArray [ << /StyleSheet << /StyleSheetData << /Font 0 /FontSize 24 "
            "/FillColor << /Type 1 /Values [ 1.0 1.0 0.0 0.0 ] >> >> >> >> ] >> "
            "/ParagraphRun << /RunArray [ << /ParagraphSheet << /Properties << /Justification 0 >> >> >> ] >> >> "
            "/ResourceDict << /FontSet [ << /Name (DejaVuSans) >> ] >> >>";
        Writer soco;
        soco.raw("Rd  doub");
        f64(soco, 0);
        soco.raw("Grn doub");
        f64(soco, 128);
        soco.raw("Bl  doub");
        f64(soco, 255);
        Writer vogk;
        vogk.raw("keyOriginTypelong");
        vogk.i32(5);
        vogk.raw("keyOriginShapeBBox");
        vogk.raw(unitValue("Top ", 20) + unitValue("Left", 30) + unitValue("Btom", 60) + unitValue("Rght", 90));
        QList<PsdLayer> layers;
        layers.append({.name = "Title", .rect = QRect(10, 30, 60, 25), .color = Qt::red,
                       .extra = {{"TySh", typeLayer("Hello", engine, 10, 50)}}});
        layers.append({.name = "Dot", .rect = QRect(30, 20, 60, 40), .color = Qt::blue, .extra = {{"SoCo", soco.data}, {"vogk", vogk.data}}});
        const PsdImport::Result read = PsdImport::read(psd(200, 100, layers), "Live.psd", 1'000'000);
        QCOMPARE(read.error, QString());
        const Document& doc = read.boards.first().document;
        const Layer* title = named(doc, "Title");
        QVERIFY(title);
        const auto text = liveText(*title);
        QVERIFY(text);
        QCOMPARE(text->content, QString("Hello"));
        QCOMPARE(text->fontSize, 24.0);
        QCOMPARE(text->color, QColor(255, 0, 0));
        QCOMPARE(text->fontName, QString("DejaVuSans"));
        // Its baseline's left end lands where Photoshop's was: (10, 50).
        QVERIFY(std::abs(title->transform.origin.x() + TextStyle::padding - 10) < 0.5);
        QVERIFY(title->transform.origin.y() < 50 && title->transform.origin.y() + title->transform.size.height() > 50);
        const Layer* dot = named(doc, "Dot");
        QVERIFY(dot);
        const auto shape = liveShape(*dot);
        QVERIFY(shape);
        QCOMPARE(shape->kind, ShapeKind::Ellipse);
        QCOMPARE(shape->color, QColor(0, 128, 255));
        QCOMPARE(dot->transform.origin, QPointF(30, 20));
        QCOMPARE(dot->transform.size, QSizeF(60, 40));
        for (const PsdImport::Conversion& c : read.conversions) QVERIFY2(!c.message.contains("pixels"), qPrintable(c.message));
    }

    void tooLargeFilesAreCroppedToTheCanvas() {
        // 40×30 canvas; the layer reaches far past it on every side (100×100 pixels).
        const QByteArray file = psd(40, 30, {{.name = "Wide", .rect = QRect(-30, -40, 100, 100), .color = Qt::red,
                                             .maskRect = QRect(-30, -40, 100, 100), .maskDefault = 0, .maskFill = 255, .hasMask = true}});
        const PsdImport::Result whole = PsdImport::read(file, "Wide.psd", 1'000'000);
        QCOMPARE(whole.error, QString());
        QCOMPARE(whole.boards.first().document.layers.first().image.size(), QSize(100, 100));
        // A budget the whole layer misses but the canvas fits: cut to the canvas, and said so.
        const PsdImport::Result cropped = PsdImport::read(file, "Wide.psd", 3'000);
        QCOMPARE(cropped.error, QString());
        const Layer& layer = cropped.boards.first().document.layers.first();
        QCOMPARE(layer.image.size(), QSize(40, 30));
        QCOMPARE(layer.transform.origin, QPointF(0, 0));
        QCOMPARE(layer.image.pixelColor(20, 15), QColor(Qt::red));
        QVERIFY(std::any_of(cropped.conversions.cbegin(), cropped.conversions.cend(),
                            [](const PsdImport::Conversion& c) { return c.layerName == "Wide" && c.message.contains("Cropped"); }));
        QVERIFY(!PsdImport::read(file, "Wide.psd", 1'000).error.isEmpty());
        QVERIFY(DocumentLimits::documentPixelBudget() >= DocumentLimits::maxSurfacePixels);
        QVERIFY(DocumentLimits::documentPixelBudget() <= 800'000'000);
    }

    void refusesWhatItCantRead() {
        QByteArray file = psd(10, 10, {{.name = "A", .rect = QRect(0, 0, 10, 10), .color = Qt::red}});
        QVERIFY(!PsdImport::read(file.left(60), "Cut.psd", 1'000'000).error.isEmpty());
        QByteArray cmyk = file;
        qToBigEndian<quint16>(4, cmyk.data() + 24);
        // CMYK comes in converted, and the report says so.
        const PsdImport::Result fromCmyk = PsdImport::read(cmyk, "Cmyk.psd", 1'000'000);
        QCOMPARE(fromCmyk.error, QString());
        QVERIFY(fromCmyk.conversions.first().message.contains("CMYK"));
        QCOMPARE(fromCmyk.boards.first().document.layers.first().image.pixelColor(1, 1), QColor(255, 0, 0));
        // With its own profile embedded: through it, no note, and the profile handed on.
        QByteArray profiled = psd(10, 10, {{.name = "A", .rect = QRect(0, 0, 10, 10), .color = Qt::red}}, testing::cmykProfile());
        qToBigEndian<quint16>(4, profiled.data() + 24);
        const PsdImport::Result fromProfile = PsdImport::read(profiled, "Profiled.psd", 1'000'000);
        QCOMPARE(fromProfile.error, QString());
        QVERIFY(fromProfile.conversions.isEmpty());
        QVERIFY(fromProfile.cmykProfile);
        QCOMPARE(fromProfile.cmykProfile->name, QString("Test CMYK"));
        const QColor inked = fromProfile.boards.first().document.layers.first().image.pixelColor(1, 1);
        QVERIFY2(inked.red() > inked.green() + 60 && inked.red() > inked.blue() + 60, qPrintable(inked.name()));
        QByteArray gray = file;
        qToBigEndian<quint16>(1, gray.data() + 24);
        QVERIFY(PsdImport::read(gray, "Gray.psd", 1'000'000).error.contains("RGB"));
        QVERIFY(PsdImport::read(file, "Big.psd", 50).error.contains("budget"));
        // Only a background: the merged image, one layer.
        const QByteArray flat = psd(4, 3, {});
        const PsdImport::Result background = PsdImport::read(flat, "Flat.psd", 1'000'000);
        QCOMPARE(background.error, QString());
        QCOMPARE(background.boards.first().document.layers.size(), qsizetype(1));
        QCOMPARE(background.boards.first().document.layers.first().image.pixelColor(1, 1), QColor(Qt::white));
    }
};

QTEST_MAIN(PsdTests) // Type needs fonts, so a GUI application.
#include "PsdTests.moc"
