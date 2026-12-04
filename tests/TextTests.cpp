// The Type tool: the manifest's text record, runs of color and face, drawing, and the session's drafts.

#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "document/ProjectStore.h"
#include "document/Text.h"
#include "document/Vector.h"
#include "document/VectorExport.h"

#include <QPainter>
#include <QTemporaryDir>
#include <QtTest>

using namespace pe;

namespace {
// The bounds of what's drawn.
QRect inkBounds(const QImage& image) {
    QRect bounds;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (qAlpha(image.pixel(x, y)) > 64) bounds |= QRect(x, y, 1, 1);
    return bounds;
}
} // namespace

class TextTests : public QObject {
    Q_OBJECT
private slots:
    void runsFollowColorAndFace() {
        TextStyle style;
        style.content = QStringLiteral("Hello world");
        style.setColor(Qt::red, 6, 5);
        QCOMPARE(style.colorRuns.size(), qsizetype(1));
        QCOMPARE(style.colorRuns.first().location, 6);
        QCOMPARE(style.colorAt(7), QColor(Qt::red));
        QCOMPARE(style.colorAt(1), QColor(Qt::black));
        // The whole text recolors it all.
        style.setColor(Qt::blue, 0, 0);
        QVERIFY(style.colorRuns.isEmpty());
        QCOMPARE(style.color, QColor(Qt::blue));
        style.setFont(QStringLiteral("Courier"), 0, 5);
        QCOMPARE(style.fontNameAt(0), QStringLiteral("Courier"));
        QCOMPARE(*style.uniformFontName(0, 5), QStringLiteral("Courier"));
        QVERIFY(!style.uniformFontName(3, 5));
        style.setFont(QStringLiteral("Courier"), 5, 6);
        QVERIFY(style.fontRuns.isEmpty()); // All one face again.
        QCOMPARE(style.fontName, QStringLiteral("Courier"));
    }

    void recordRoundTrips() {
        TextStyle style;
        style.content = QStringLiteral("Two\nlines");
        style.fontSize = 40;
        style.alignment = TextAlignment::Center;
        style.tracking = 5;
        style.leading = 60;
        style.boxSize = QSizeF(300, 200);
        style.setColor(QColor(255, 0, 0), 0, 3);
        style.setFont(QStringLiteral("Courier"), 4, 5);
        const QJsonObject json = style.toJson();
        QCOMPARE(json.value("alignment").toString(), QStringLiteral("Center"));
        QCOMPARE(json.value("boxSize").toArray().size(), 2);
        const auto back = TextStyle::fromJson(json);
        QVERIFY(back.has_value());
        QCOMPARE(back->content, style.content);
        QCOMPARE(back->colorRuns.size(), qsizetype(1));
        QCOMPARE(back->fontRuns.first().fontName, QStringLiteral("Courier"));
        QCOMPARE(*back->boxSize, QSizeF(300, 200));
        QVERIFY(!TextStyle::fromJson(QJsonObject{{"fontSize", 0}}));
    }

    void drawsWithPaddingAndBaseline() {
        TextStyle style;
        style.content = QStringLiteral("HHHH");
        style.fontSize = 50;
        const QImage image = textImage(style);
        QVERIFY(!image.isNull());
        const QRect ink = inkBounds(image);
        QVERIFY(ink.isValid());
        QVERIFY(ink.left() >= TextStyle::padding - 2 && ink.left() <= TextStyle::padding + 8);
        // The baseline (bottom of the H's) a line height down less the descent.
        const double baseline = TextStyle::padding + style.lineHeight() - QFontMetricsF([&] {
            QFont f(style.fontName);
            f.setPixelSize(50);
            return f;
        }()).descent();
        // Within a few pixels: where Helvetica is missing, the stand-in face's metrics round differently.
        QVERIFY2(std::abs(ink.bottom() + 1 - baseline) <= 3.5, qPrintable(QString::number(ink.bottom()) + " vs " + QString::number(baseline)));
        // Two lines are a line height apart, and wider text grows the box.
        style.content = QStringLiteral("HHHH\nHHHH");
        const QImage two = textImage(style);
        QVERIFY(std::abs(two.height() - image.height() - style.lineHeight()) <= 1.5);
        // A box wraps to its width.
        style.content = QStringLiteral("word word word word word word");
        style.boxSize = QSizeF(200, 300);
        const QImage boxed = textImage(style);
        QCOMPARE(boxed.size(), QSize(200, 300));
        QVERIFY(inkBounds(boxed).height() > style.lineHeight() * 2);
    }

    void textConvertsToCurves() {
        EditorSession session;
        session.newDocument(600, 300, 72, QColor(Qt::white));
        TextStyle style;
        style.content = QStringLiteral("Hollow");
        style.fontSize = 96;
        style.color = QColor(20, 40, 200);
        style.setColor(QColor(220, 30, 30), 0, 1); // A red H.
        QVERIFY(session.addTextLayerAt(QPointF(40, 60), style));
        const QUuid id = session.activeLayer()->id;
        const QImage before = flattenDocument(*session.document()).convertToFormat(QImage::Format_ARGB32);
        QVERIFY(session.canConvertTextToCurves());
        QVERIFY(session.convertTextToCurves());
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Convert Text to Curves"));
        // Two colors: a folder in the text's place holding a path for each.
        const Layer* folder = session.document()->layer(id);
        QVERIFY(folder && folder->isGroup);
        QList<const Layer*> parts;
        for (const Layer& layer : session.document()->layers)
            if (layer.parentID == id) parts.append(&layer);
        QCOMPARE(parts.size(), 2);
        QVERIFY(liveVector(*parts[0]) && liveVector(*parts[1]));
        QCOMPARE(liveVector(*parts[0])->style.fills.first().color, QColor(220, 30, 30));
        QVERIFY(documentPath(*parts[1]).contours.size() >= 6); // o, l, l, o, w with the o's holes.
        // It looks the same: nearly every pixel within a little of the text's.
        const QImage after = flattenDocument(*session.document()).convertToFormat(QImage::Format_ARGB32);
        int differing = 0, inked = 0;
        for (int y = 0; y < before.height(); ++y)
            for (int x = 0; x < before.width(); ++x) {
                const QRgb a = before.pixel(x, y), b = after.pixel(x, y);
                if (a != qRgb(255, 255, 255)) ++inked;
                if (std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b)) + std::abs(qBlue(a) - qBlue(b)) > 120) ++differing;
            }
        QVERIFY(inked > 1000);
        QVERIFY2(differing < inked / 50, qPrintable(QStringLiteral("%1 of %2").arg(differing).arg(inked)));
        session.undo();
        QVERIFY(liveText(*session.document()->layer(id)));
        // One color, two lines far apart: the layer itself becomes the path, the lines where they were.
        session.deleteSelectedLayers();
        TextStyle plain;
        plain.content = QStringLiteral("Go\nOn");
        plain.fontSize = 40;
        plain.leading = 90;
        QVERIFY(session.addTextLayerAt(QPointF(300, 0), plain));
        const QUuid single = session.activeLayer()->id;
        const QImage text = flattenDocument(*session.document()).convertToFormat(QImage::Format_ARGB32);
        QVERIFY(session.convertTextToCurves());
        QVERIFY(liveVector(*session.document()->layer(single)));
        QVERIFY(!session.document()->layer(single)->hasText());
        const QImage curves = flattenDocument(*session.document()).convertToFormat(QImage::Format_ARGB32);
        differing = inked = 0;
        for (int y = 0; y < text.height(); ++y)
            for (int x = 0; x < text.width(); ++x) {
                const QRgb a = text.pixel(x, y), b = curves.pixel(x, y);
                if (a != qRgb(255, 255, 255)) ++inked;
                if (std::abs(qRed(a) - qRed(b)) > 128) ++differing; // Edges antialias a little differently.
            }
        QVERIFY2(differing < inked / 50, qPrintable(QStringLiteral("%1 of %2").arg(differing).arg(inked)));
        // A paragraph box wrapping its words onto lines of their own.
        session.deleteSelectedLayers();
        TextStyle box;
        box.content = QStringLiteral("Way down low");
        box.fontSize = 36;
        box.leading = 70;
        box.boxSize = QSizeF(150, 280);
        QVERIFY(session.addTextLayerAt(QPointF(20, 0), box));
        const QImage wrapped = flattenDocument(*session.document()).convertToFormat(QImage::Format_ARGB32);
        QVERIFY(session.convertTextToCurves());
        const QImage wrappedCurves = flattenDocument(*session.document()).convertToFormat(QImage::Format_ARGB32);
        differing = inked = 0;
        for (int y = 0; y < wrapped.height(); ++y)
            for (int x = 0; x < wrapped.width(); ++x) {
                const QRgb a = wrapped.pixel(x, y), b = wrappedCurves.pixel(x, y);
                if (a != qRgb(255, 255, 255)) ++inked;
                if (std::abs(qRed(a) - qRed(b)) > 128) ++differing; // Edges antialias a little differently.
            }
        QVERIFY(inked > 1000);
        QVERIFY2(differing < inked / 50, qPrintable(QStringLiteral("%1 of %2").arg(differing).arg(inked)));
    }

    void textFollowsAPath() {
        EditorSession session;
        session.newDocument(600, 400, 72, QColor(Qt::white));
        TextStyle style;
        style.content = QStringLiteral("Around the bend");
        style.fontSize = 30;
        style.alignment = TextAlignment::Center;
        QVERIFY(session.addTextLayerAt(QPointF(20, 20), style));
        const QUuid text = session.activeLayer()->id;
        QPainterPath arc;
        arc.moveTo(100, 300);
        arc.cubicTo(150, 100, 450, 100, 500, 300);
        const QUuid path = session.addVectorLayer(VectorPath::fromPainterPath(arc), VectorStyle(), "Arc");
        QVERIFY(!session.canPutTextOnPath());
        session.selectLayers({text, path}, path);
        QVERIFY(session.canPutTextOnPath());
        QVERIFY(session.putTextOnPath());
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Text on Path"));
        QVERIFY(!session.document()->layer(text)->visible);
        const Layer* along = session.activeLayer();
        QVERIFY(along && liveVector(*along));
        QCOMPARE(along->name, QStringLiteral("Around the bend on path"));
        // Centered on the arc: as far in from each end, rising toward the middle, around its top.
        const QRectF box = documentPath(*along).bounds();
        QVERIFY2(std::abs(box.center().x() - 300) < 6, qPrintable(QString::number(box.center().x())));
        QVERIFY(box.top() < 160 && box.top() > 100);
        QVERIFY(box.bottom() < 300);
        QVERIFY(box.width() > 180);
        QVERIFY(documentPath(*along).contours.size() >= 13);
    }

    void scaledTextStaysSharpAndExportsAsPaths() {
        EditorSession session;
        session.newDocument(800, 400, 72, QColor(Qt::white));
        TextStyle style;
        style.content = QStringLiteral("Sharp");
        style.fontSize = 24;
        QVERIFY(session.addTextLayerAt(QPointF(10, 10), style));
        const QUuid id = session.activeLayer()->id;
        const QSize base = textImageSize(style);
        QCOMPARE(session.activeLayer()->image.size(), base);
        // Scaled up four times: drawn again at that size, still live text.
        session.beginTransform();
        LayerTransform big = session.activeLayer()->transform;
        big.size = QSizeF(base) * 4;
        session.previewTransform(big);
        session.commitTransform();
        const Layer* layer = session.document()->layer(id);
        QVERIFY(liveText(*layer).has_value());
        QCOMPARE(layer->image.size(), base * 4);
        QCOMPARE(textScale(*layer), QSizeF(4, 4));
        // Hard edges: mostly fully inked or clear, not a blur.
        int partial = 0, inked = 0;
        const QImage flat = flattenDocument(*session.document()).convertToFormat(QImage::Format_ARGB32);
        for (int y = 0; y < flat.height(); ++y)
            for (int x = 0; x < flat.width(); ++x) {
                const int gray = qGray(flat.pixel(x, y));
                if (gray < 250) ++inked;
                if (gray > 20 && gray < 235) ++partial;
            }
        QVERIFY(inked > 1000);
        // The 100% pixels enlarged would be soft at every edge: at least twice as many in-between pixels.
        const QImage soft = textImage(style).scaled(base * 4, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        int softPartial = 0;
        for (int y = 0; y < soft.height(); ++y)
            for (int x = 0; x < soft.width(); ++x) {
                const int alpha = qAlpha(soft.pixel(x, y));
                if (alpha > 20 && alpha < 235) ++softPartial;
            }
        QVERIFY2(partial * 2 < softPartial, qPrintable(QStringLiteral("%1 vs %2").arg(partial).arg(softPartial)));
        // Editing it keeps the scale and the sharpness.
        session.editActiveText();
        QCOMPARE(session.textDraftScale(), 4.0);
        TextStyle edited = session.textDraft()->style;
        edited.content = QStringLiteral("Sharper");
        session.editTextDraft(edited, 7, 0);
        QVERIFY(session.finishText());
        layer = session.document()->layer(id);
        QCOMPARE(textScale(*layer).width(), 4.0);
        QCOMPARE(layer->image.size(), textImageSize(edited) * 4);
        // In vector files it's its letters' outlines, not pixels.
        const QByteArray svg = VectorExport::svg(*session.document(), session.document()->size());
        QVERIFY(svg.contains("<path"));
        QVERIFY(svg.contains("<image")); // Only the white background is pixels.
        QCOMPARE(svg.count("<image"), 1);
        const QByteArray pdf = VectorExport::pdf(*session.document(), session.document()->size(), std::nullopt);
        QVERIFY(!pdf.isEmpty());
        QVERIFY(VectorExport::hasPaths(*session.document()));
    }

    void sessionMakesAndEditsTextLayers() {
        EditorSession session;
        session.newDocument(600, 300, 72, QColor(Qt::white));
        session.setPaletteColor(QColor(200, 0, 0), false);
        session.beginText(QPointF(50, 100));
        QVERIFY(session.textDraft().has_value());
        TextStyle typed = session.textDraft()->style;
        QCOMPARE(typed.color, QColor(200, 0, 0));
        typed.content = QStringLiteral("Hello");
        session.editTextDraft(typed, 5, 0);
        QVERIFY(session.finishText());
        const Layer* layer = session.activeLayer();
        QCOMPARE(layer->name, QStringLiteral("Hello"));
        QCOMPARE(session.history().undoLabel(), QStringLiteral("New Text Layer"));
        QVERIFY(liveText(*layer).has_value());
        const QRect ink = inkBounds(flattenDocument(*session.document()).convertToFormat(QImage::Format_ARGB32).copy()) ;
        Q_UNUSED(ink);
        // Clicking it again edits it; a longer text grows the layer and keeps its corner.
        const QPointF origin = layer->transform.origin;
        const double width = layer->transform.size.width();
        session.beginText(layer->transform.center());
        QCOMPARE(session.textDraft()->layerID, layer->id);
        typed = session.textDraft()->style;
        typed.content = QStringLiteral("Hello there");
        session.editTextDraft(typed, 11, 0);
        QVERIFY(session.finishText());
        layer = session.activeLayer();
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Edit Text"));
        QVERIFY(layer->transform.size.width() > width);
        QCOMPARE(layer->transform.origin, origin);
        // The bar changes the selected text without a draft open.
        session.changeTextStyle([](TextStyle& s, int, int) { s.fontSize = 30; });
        QVERIFY(session.textDraft().has_value());
        QVERIFY(session.finishText());
        QCOMPARE(liveText(*session.activeLayer())->fontSize, 30.0);
        // Empty new text makes nothing; Cancel leaves the text as it was.
        const qsizetype count = session.document()->layers.size();
        session.beginText(QPointF(500, 250), true);
        QVERIFY(session.finishText());
        QCOMPARE(session.document()->layers.size(), count);
        session.editActiveText();
        session.changeTextStyle([](TextStyle& s, int, int) { s.fontSize = 90; });
        session.cancelText();
        QCOMPARE(liveText(*session.activeLayer())->fontSize, 30.0);
    }

    void scaledTextKeepsItsScaleAndSaves() {
        EditorSession session;
        session.newDocument(600, 300, 72, std::nullopt);
        session.beginTextInRect(QRectF(10, 10, 300, 120));
        TextStyle style = session.textDraft()->style;
        QCOMPARE(*style.boxSize, QSizeF(300, 120));
        style.content = QStringLiteral("Boxed");
        session.editTextDraft(style, 0, 0);
        QVERIFY(session.finishText());
        // Scale it to half: the text stays editable, and an edit keeps the half scale.
        session.beginTransform();
        LayerTransform half = session.activeLayer()->transform;
        half.size = QSizeF(150, 60);
        session.previewTransform(half);
        session.commitTransform();
        QVERIFY(liveText(*session.activeLayer()).has_value());
        session.editActiveText();
        QCOMPARE(session.textDraftScale(), 0.5);
        style = session.textDraft()->style;
        style.content = QStringLiteral("Boxed text");
        session.editTextDraft(style, 0, 0);
        QVERIFY(session.finishText());
        QCOMPARE(session.activeLayer()->transform.size, QSizeF(150, 60));

        QTemporaryDir dir;
        const QString path = dir.filePath("Text.comp");
        QCOMPARE(ProjectStore::save(*session.document(), path), QString());
        const auto loaded = ProjectStore::load(path);
        QVERIFY(loaded.document.has_value());
        const auto back = liveText(*loaded.document->layer(session.activeLayer()->id));
        QVERIFY(back.has_value());
        QCOMPARE(back->content, QStringLiteral("Boxed text"));
    }
};

QTEST_MAIN(TextTests)
#include "TextTests.moc"
