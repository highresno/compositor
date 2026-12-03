// The Type tool: the manifest's text record, runs of color and face, drawing, and the session's drafts.

#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "document/ProjectStore.h"
#include "document/Text.h"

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
