#pragma once

#include <QColor>
#include <QImage>
#include <QPainterPath>
#include <QJsonObject>
#include <QList>
#include <QSizeF>
#include <QString>
#include <optional>

class QFont;
class QTextDocument;

namespace pe {

struct Layer;

// The Type tool's text (TypeTool.swift, from Compositor, MIT). Offsets are UTF-16 units, as QString's are.
enum class TextAlignment { Left, Center, Right };

// Font faces by name, as text stores them: a family ("Inter") for its regular face, or the family and a face joined
// PostScript-style ("Inter-SemiBoldItalic"). The Type bar's font list (FontMenuFaces in TypeControls.swift).
namespace FontFaces {
// Every face installed, sorted.
QStringList names();
// The face for `name`, at Qt's default size.
QFont font(const QString& name);
// Every word of `query` is somewhere in `name`, ignoring case and accents.
bool matches(const QString& name, const QString& query);
} // namespace FontFaces

struct TextColorRun {
    int location = 0, length = 0;
    QColor color;
    friend bool operator==(const TextColorRun&, const TextColorRun&) = default;
};

struct TextFontRun {
    int location = 0, length = 0;
    QString fontName;
    friend bool operator==(const TextFontRun&, const TextFontRun&) = default;
};

struct TextStyle {
    QString content = QStringLiteral("Text");
    QString fontName = QStringLiteral("Helvetica");
    double fontSize = 72;
    QColor color = Qt::black;
    TextAlignment alignment = TextAlignment::Left;
    double tracking = 0;
    // Baseline to baseline, in layer pixels, as Photoshop's Leading is. 0 is Auto: 120% of the size.
    double leading = 0;
    // A paragraph's fixed bounds in layer pixels; none for point text, which grows as it is typed.
    std::optional<QSizeF> boxSize;
    // Letters in another color or face than the text's own, sorted and not overlapping.
    QList<TextColorRun> colorRuns;
    QList<TextFontRun> fontRuns;

    // The gap between the text and its box, the same for point text and a box, so turning one into the other doesn't
    // move the text.
    static constexpr double padding = 12;
    double lineHeight() const { return leading > 0 ? leading : fontSize * 1.2; }
    bool isValid() const;

    QColor colorAt(int index) const;
    QString fontNameAt(int index) const;
    // The one face over [start, start + length), or none when it's empty or uses more than one.
    std::optional<QString> uniformFontName(int start, int length) const;
    // Paints or sets the face of a range; an empty range, or the whole text, changes all of it.
    void setColor(const QColor& color, int start, int length);
    void setFont(const QString& name, int start, int length);
    // Each letter's color and face, one per UTF-16 unit; setting them back rebuilds the runs.
    QList<QColor> unitColors() const;
    QList<QString> unitFonts() const;
    void setUnitColors(const QList<QColor>& colors);
    void setUnitFonts(const QList<QString>& fonts);

    QJsonObject toJson() const;
    static std::optional<TextStyle> fromJson(const QJsonObject& json);
    friend bool operator==(const TextStyle&, const TextStyle&) = default;
};

// Lays the text out in `document` at `scale` (view pixels per layer pixel): its letters with their own faces and
// colors, aligned and wrapped to the box, every line `lineHeight` apart. Shared by the renderer and the editor on the
// canvas, so the two agree.
void layoutText(QTextDocument& document, const TextStyle& style, double scale = 1);
// Where the laid-out text goes inside the box's padding, down from its top, so the first baseline sits a line height
// down less the font's descent, as the original's fixed line height puts it.
double textTopOffset(const QTextDocument& document, const TextStyle& style, double scale = 1);
// The box: a paragraph's own size, or point text's measured size with its padding.
QSizeF textBoxSize(const TextStyle& style);
// The text drawn into its box, premultiplied RGBA; null when it's too large.
// The text's own pixel size (its box, rounded up): the layer's size at 100%.
QSize textImageSize(const TextStyle& style);
// The text drawn at `scale` (image pixels per text pixel); 1 is textImageSize.
QImage textImage(const TextStyle& style, QSizeF scale = QSizeF(1, 1));
// How much a text layer is scaled: its placed size over its text's own (1 for other layers).
QSizeF textScale(const Layer& layer);
// A scaled text layer drawn again at the size it's placed, so it stays sharp, as vector layers do.
void redrawText(Layer& layer);
// Each letter as drawn: its outline around its own baseline origin, where that origin sits in the pixels of
// textImage(style), how far it advances, its color and which line of its paragraph it's on.
struct TextGlyph {
    QPainterPath outline;
    QPointF baseline;
    double advance = 0;
    QColor color;
    int line = 0;
};
QList<TextGlyph> textGlyphs(const TextStyle& style);
// The letters' outlines in the pixels of textImage(style), one filled path for each color, in the order first used.
QList<std::pair<QColor, QPainterPath>> textOutlines(const TextStyle& style);
// The text set on one line along `along` (document pixels), each letter standing on the path at its middle, `scale`
// document pixels a text pixel; started by the alignment (left at the path's start, centered, or ending at its end).
// Letters past the path's ends are left out. `colored`, when given, gets the outlines by color as well.
QPainterPath textAlongPath(const TextStyle& style, const QPainterPath& along, double scale,
                           QList<std::pair<QColor, QPainterPath>>* colored = nullptr);
// A text layer's name: its first words on one line.
QString textLayerName(const QString& content);

// The text a layer still is: none once its pixels were changed some other way.
std::optional<TextStyle> liveText(const Layer& layer);
void setLayerText(Layer& layer, const std::optional<TextStyle>& style);

} // namespace pe
