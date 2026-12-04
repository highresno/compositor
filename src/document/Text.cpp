// Text drawn with the Type tool (TypeTool.swift, from Compositor, MIT).

#include "document/Text.h"
#include <QRawFont>
#include <QGlyphRun>

#include "document/Document.h"

#include <QAbstractTextDocumentLayout>
#include <QFont>
#include <QFontDatabase>
#include <QJsonArray>
#include <QPainter>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextLayout>
#include <cmath>

namespace pe {

namespace {

QString alignmentName(TextAlignment alignment) {
    return alignment == TextAlignment::Center ? QStringLiteral("Center") : alignment == TextAlignment::Right ? QStringLiteral("Right") : QStringLiteral("Left");
}

bool validColor(double r, double g, double b) {
    return std::isfinite(r) && std::isfinite(g) && std::isfinite(b) && r >= 0 && r <= 1 && g >= 0 && g <= 1 && b >= 0 && b <= 1;
}

QJsonValue colorValue(const QJsonObject& json, const char* key, bool* ok) {
    const QJsonValue value = json.value(QLatin1String(key));
    if (!value.isDouble()) *ok = false;
    return value;
}

constexpr double maxSide = DocumentLimits::maxSide;

} // namespace

bool TextStyle::isValid() const {
    if (content.size() > 100000 || !std::isfinite(fontSize) || fontSize < 1 || fontSize > 2000) return false;
    if (!std::isfinite(tracking) || tracking < -100 || tracking > 1000 || !std::isfinite(leading) || leading < 0 || leading > 5000) return false;
    if (boxSize) {
        const QSizeF b = *boxSize;
        if (!std::isfinite(b.width()) || !std::isfinite(b.height()) || b.width() < 16 || b.height() < 16 || b.width() > maxSide || b.height() > maxSide)
            return false;
    }
    int end = 0;
    for (const TextColorRun& run : colorRuns) {
        if (run.location < end || run.length <= 0 || !run.color.isValid()) return false;
        end = run.location + run.length;
    }
    if (end > content.size()) return false;
    end = 0;
    for (const TextFontRun& run : fontRuns) {
        if (run.location < end || run.length <= 0 || run.fontName.isEmpty() || run.fontName.size() > 200 || run.fontName.contains(QLatin1Char('\n')))
            return false;
        end = run.location + run.length;
    }
    return end <= content.size();
}

QColor TextStyle::colorAt(int index) const {
    for (const TextColorRun& run : colorRuns)
        if (run.location <= index && index < run.location + run.length) return run.color;
    return color;
}

QString TextStyle::fontNameAt(int index) const {
    for (const TextFontRun& run : fontRuns)
        if (run.location <= index && index < run.location + run.length) return run.fontName;
    return fontName;
}

std::optional<QString> TextStyle::uniformFontName(int start, int length) const {
    const int count = int(content.size());
    start = std::clamp(start, 0, count);
    const int end = std::clamp(start + length, start, count);
    if (end <= start) return std::nullopt;
    const QString face = fontNameAt(start);
    for (int index = start; index < end; ++index)
        if (fontNameAt(index) != face) return std::nullopt;
    return face;
}

QList<QColor> TextStyle::unitColors() const {
    QList<QColor> colors(content.size(), color);
    for (const TextColorRun& run : colorRuns)
        for (int index = std::max(0, run.location); index < std::min(int(colors.size()), run.location + run.length); ++index) colors[index] = run.color;
    return colors;
}

QList<QString> TextStyle::unitFonts() const {
    QList<QString> fonts(content.size(), fontName);
    for (const TextFontRun& run : fontRuns)
        for (int index = std::max(0, run.location); index < std::min(int(fonts.size()), run.location + run.length); ++index) fonts[index] = run.fontName;
    return fonts;
}

void TextStyle::setUnitColors(const QList<QColor>& colors) {
    colorRuns.clear();
    for (int index = 0; index < colors.size(); ++index) {
        if (colors[index].rgb() == color.rgb()) continue;
        if (!colorRuns.isEmpty() && colorRuns.last().location + colorRuns.last().length == index && colorRuns.last().color.rgb() == colors[index].rgb())
            ++colorRuns.last().length;
        else
            colorRuns.append({index, 1, colors[index]});
    }
}

void TextStyle::setUnitFonts(const QList<QString>& fonts) {
    if (!fonts.isEmpty() && std::all_of(fonts.begin(), fonts.end(), [&](const QString& name) { return name == fonts.first(); })) {
        fontName = fonts.first();
        fontRuns.clear();
        return;
    }
    fontRuns.clear();
    for (int index = 0; index < fonts.size(); ++index) {
        if (fonts[index] == fontName) continue;
        if (!fontRuns.isEmpty() && fontRuns.last().location + fontRuns.last().length == index && fontRuns.last().fontName == fonts[index])
            ++fontRuns.last().length;
        else
            fontRuns.append({index, 1, fonts[index]});
    }
}

void TextStyle::setColor(const QColor& value, int start, int length) {
    const int count = int(content.size());
    start = std::clamp(start, 0, count);
    const int end = std::clamp(start + length, start, count);
    if (start == end || (start == 0 && end == count)) {
        color = value.toRgb();
        colorRuns.clear();
        return;
    }
    QList<QColor> colors = unitColors();
    for (int index = start; index < end; ++index) colors[index] = value.toRgb();
    setUnitColors(colors);
}

void TextStyle::setFont(const QString& name, int start, int length) {
    if (name.isEmpty() || name.size() > 200 || name.contains(QLatin1Char('\n'))) return;
    const int count = int(content.size());
    start = std::clamp(start, 0, count);
    const int end = std::clamp(start + length, start, count);
    if (start == end || (start == 0 && end == count)) {
        fontName = name;
        fontRuns.clear();
        return;
    }
    QList<QString> fonts = unitFonts();
    for (int index = start; index < end; ++index) fonts[index] = name;
    setUnitFonts(fonts);
}

QJsonObject TextStyle::toJson() const {
    QJsonObject json;
    json.insert(QStringLiteral("content"), content);
    json.insert(QStringLiteral("fontName"), fontName);
    json.insert(QStringLiteral("fontSize"), fontSize);
    const QColor c = color.toRgb();
    json.insert(QStringLiteral("red"), c.redF());
    json.insert(QStringLiteral("green"), c.greenF());
    json.insert(QStringLiteral("blue"), c.blueF());
    json.insert(QStringLiteral("alignment"), alignmentName(alignment));
    json.insert(QStringLiteral("tracking"), tracking);
    json.insert(QStringLiteral("leading"), leading);
    if (boxSize) json.insert(QStringLiteral("boxSize"), QJsonArray{boxSize->width(), boxSize->height()});
    if (!colorRuns.isEmpty()) {
        QJsonArray runs;
        for (const TextColorRun& run : colorRuns) {
            const QColor r = run.color.toRgb();
            runs.append(QJsonObject{{QStringLiteral("location"), run.location}, {QStringLiteral("length"), run.length},
                                    {QStringLiteral("red"), r.redF()}, {QStringLiteral("green"), r.greenF()}, {QStringLiteral("blue"), r.blueF()}});
        }
        json.insert(QStringLiteral("colorRuns"), runs);
    }
    if (!fontRuns.isEmpty()) {
        QJsonArray runs;
        for (const TextFontRun& run : fontRuns)
            runs.append(QJsonObject{{QStringLiteral("location"), run.location}, {QStringLiteral("length"), run.length},
                                    {QStringLiteral("fontName"), run.fontName}});
        json.insert(QStringLiteral("fontRuns"), runs);
    }
    return json;
}

std::optional<TextStyle> TextStyle::fromJson(const QJsonObject& json) {
    TextStyle style;
    bool ok = true;
    style.content = json.value(QStringLiteral("content")).toString(style.content);
    style.fontName = json.value(QStringLiteral("fontName")).toString(style.fontName);
    style.fontSize = json.value(QStringLiteral("fontSize")).toDouble(style.fontSize);
    const double r = json.value(QStringLiteral("red")).toDouble(0), g = json.value(QStringLiteral("green")).toDouble(0),
                 b = json.value(QStringLiteral("blue")).toDouble(0);
    if (!validColor(r, g, b)) return std::nullopt;
    style.color = QColor::fromRgbF(float(r), float(g), float(b));
    const QString alignment = json.value(QStringLiteral("alignment")).toString(QStringLiteral("Left"));
    style.alignment = alignment == QLatin1String("Center") ? TextAlignment::Center : alignment == QLatin1String("Right") ? TextAlignment::Right : TextAlignment::Left;
    style.tracking = json.value(QStringLiteral("tracking")).toDouble(0);
    style.leading = json.value(QStringLiteral("leading")).toDouble(0);
    if (json.contains(QStringLiteral("boxSize"))) {
        const QJsonArray box = json.value(QStringLiteral("boxSize")).toArray();
        if (box.size() != 2) return std::nullopt;
        style.boxSize = QSizeF(box[0].toDouble(), box[1].toDouble());
    }
    for (const QJsonValue& value : json.value(QStringLiteral("colorRuns")).toArray()) {
        const QJsonObject run = value.toObject();
        const double rr = colorValue(run, "red", &ok).toDouble(), rg = colorValue(run, "green", &ok).toDouble(), rb = colorValue(run, "blue", &ok).toDouble();
        if (!validColor(rr, rg, rb)) return std::nullopt;
        style.colorRuns.append({run.value(QStringLiteral("location")).toInt(-1), run.value(QStringLiteral("length")).toInt(0),
                                QColor::fromRgbF(float(rr), float(rg), float(rb))});
    }
    for (const QJsonValue& value : json.value(QStringLiteral("fontRuns")).toArray()) {
        const QJsonObject run = value.toObject();
        style.fontRuns.append({run.value(QStringLiteral("location")).toInt(-1), run.value(QStringLiteral("length")).toInt(0),
                               run.value(QStringLiteral("fontName")).toString()});
    }
    if (!ok || !style.isValid()) return std::nullopt;
    return style;
}

namespace {

const QStringList regularStyles{QStringLiteral("Regular"), QStringLiteral("Normal"), QStringLiteral("Roman"), QStringLiteral("Book")};

QString compact(QString style) { return style.remove(QLatin1Char(' ')); }

QString withoutAccents(const QString& text) {
    QString plain;
    for (QChar c : text.normalized(QString::NormalizationForm_D))
        if (c.category() != QChar::Mark_NonSpacing) plain.append(c);
    return plain;
}

} // namespace

QStringList FontFaces::names() {
    QStringList names;
    for (const QString& family : QFontDatabase::families()) {
        if (QFontDatabase::isPrivateFamily(family)) continue;
        const QStringList styles = QFontDatabase::styles(family);
        bool regular = styles.isEmpty();
        for (const QString& style : styles) {
            if (regularStyles.contains(style, Qt::CaseInsensitive)) regular = true;
            else names.append(family + QLatin1Char('-') + compact(style));
        }
        if (regular) names.append(family);
    }
    names.removeDuplicates();
    std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) < 0; });
    return names;
}

QFont FontFaces::font(const QString& name) {
    if (QFontDatabase::hasFamily(name)) return QFont(name);
    // A face joined to its family ("Helvetica-Bold"): the family's face of that name, or the weight and slant it names.
    const qsizetype dash = name.lastIndexOf(QLatin1Char('-'));
    if (dash <= 0) return QFont(name);
    const QString family = name.left(dash), face = name.mid(dash + 1);
    if (QFontDatabase::hasFamily(family))
        for (const QString& style : QFontDatabase::styles(family))
            if (compact(style).compare(face, Qt::CaseInsensitive) == 0) {
                QFont font = QFontDatabase::font(family, style, 12);
                font.setStyleName(style);
                return font;
            }
    QFont font(family);
    const QString lower = face.toLower();
    if (lower.contains(QLatin1String("bold")) || lower.contains(QLatin1String("black")) || lower.contains(QLatin1String("heavy"))) font.setBold(true);
    if (lower.contains(QLatin1String("italic")) || lower.contains(QLatin1String("oblique"))) font.setItalic(true);
    return font;
}

bool FontFaces::matches(const QString& name, const QString& query) {
    const QString plain = withoutAccents(name);
    const QStringList words = withoutAccents(query).split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    return std::all_of(words.begin(), words.end(), [&](const QString& word) { return plain.contains(word, Qt::CaseInsensitive); });
}

namespace {

QFont faceFont(const QString& name, double pixelSize, double tracking) {
    QFont font = FontFaces::font(name);
    font.setPixelSize(std::max(1, int(std::lround(pixelSize))));
    font.setLetterSpacing(QFont::AbsoluteSpacing, tracking);
    font.setKerning(true);
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

} // namespace

void layoutText(QTextDocument& document, const TextStyle& style, double scale) {
    document.clear();
    document.setDocumentMargin(0);
    document.setUndoRedoEnabled(false);
    QTextOption option;
    option.setAlignment(style.alignment == TextAlignment::Center ? Qt::AlignHCenter : style.alignment == TextAlignment::Right ? Qt::AlignRight : Qt::AlignLeft);
    option.setWrapMode(style.boxSize ? QTextOption::WrapAtWordBoundaryOrAnywhere : QTextOption::NoWrap);
    document.setDefaultTextOption(option);
    document.setDefaultFont(faceFont(style.fontName, style.fontSize * scale, style.tracking * scale));
    if (style.boxSize) document.setTextWidth(std::max(1.0, (style.boxSize->width() - 2 * TextStyle::padding) * scale));
    else document.setTextWidth(-1);
    QTextCursor cursor(&document);
    QTextBlockFormat block;
    block.setLineHeight(style.lineHeight() * scale, QTextBlockFormat::FixedHeight);
    block.setAlignment(option.alignment());
    cursor.setBlockFormat(block);
    // Runs of one face and color at a time.
    const QList<QColor> colors = style.unitColors();
    const QList<QString> fonts = style.unitFonts();
    int index = 0;
    while (index < style.content.size()) {
        int end = index + 1;
        while (end < style.content.size() && colors[end] == colors[index] && fonts[end] == fonts[index] && style.content[end] != QLatin1Char('\n')) ++end;
        if (style.content[index] == QLatin1Char('\n')) {
            cursor.insertBlock(block);
            index = end;
            continue;
        }
        QTextCharFormat format;
        format.setFont(faceFont(fonts[index], style.fontSize * scale, style.tracking * scale));
        format.setForeground(colors[index]);
        cursor.insertText(style.content.mid(index, end - index), format);
        index = end;
    }
    // An empty text still has a line to put a caret on, in the text's own face.
    if (style.content.isEmpty()) {
        QTextCharFormat format;
        format.setFont(faceFont(style.fontName, style.fontSize * scale, style.tracking * scale));
        format.setForeground(style.color);
        cursor.setCharFormat(format);
        cursor.setBlockCharFormat(format);
    }
}

double textTopOffset(const QTextDocument& document, const TextStyle& style, double scale) {
    QFontMetricsF metrics(faceFont(style.fontName, style.fontSize * scale, 0));
    const QTextBlock first = document.firstBlock();
    double lineTop = 0, ascent = metrics.ascent();
    if (first.isValid() && first.layout() && first.layout()->lineCount() > 0) {
        const QTextLine line = first.layout()->lineAt(0);
        lineTop = line.y();
        ascent = line.ascent();
    }
    const double baseline = style.lineHeight() * scale - metrics.descent();
    return baseline - (lineTop + ascent);
}

QSizeF textBoxSize(const TextStyle& style) {
    if (style.boxSize) return *style.boxSize;
    QTextDocument document;
    layoutText(document, style);
    const double padding = TextStyle::padding;
    const double width = document.idealWidth();
    const double height = document.documentLayout()->documentSize().height();
    return QSizeF(std::max(16.0, std::ceil(width + padding * 2 + style.fontSize * 0.1)),
                  std::max(16.0, std::ceil(std::max(height, std::ceil(style.lineHeight())) + padding * 2)));
}

QSize textImageSize(const TextStyle& style) {
    const QSizeF size = textBoxSize(style);
    return QSize(int(std::ceil(size.width())), int(std::ceil(size.height())));
}

QImage textImage(const TextStyle& style, QSizeF scale) {
    if (!style.isValid() || !(scale.width() > 0) || !(scale.height() > 0)) return {};
    const QSize base = textImageSize(style);
    const int width = int(std::ceil(base.width() * scale.width() - 1e-6)), height = int(std::ceil(base.height() * scale.height() - 1e-6));
    if (width < 1 || height < 1 || width > DocumentLimits::maxSide || height > DocumentLimits::maxSide) return {};
    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) return {};
    image.fill(Qt::transparent);
    QTextDocument document;
    layoutText(document, style);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.scale(scale.width(), scale.height());
    painter.translate(TextStyle::padding, TextStyle::padding + textTopOffset(document, style));
    // A box clips what doesn't fit.
    const QRectF clip(0, -TextStyle::padding - textTopOffset(document, style), base.width() - TextStyle::padding, base.height());
    document.drawContents(&painter, style.boxSize ? clip : QRectF());
    painter.end();
    return image;
}

QSizeF textScale(const Layer& layer) {
    const auto style = liveText(layer);
    if (!style) return {1, 1};
    const QSize base = textImageSize(*style);
    return QSizeF(layer.transform.size.width() / std::max(1, base.width()), layer.transform.size.height() / std::max(1, base.height()));
}

void redrawText(Layer& layer) {
    const auto style = liveText(layer);
    if (!style) return;
    const QSizeF scale = textScale(layer);
    const QSize want(int(std::ceil(textImageSize(*style).width() * scale.width() - 1e-6)),
                     int(std::ceil(textImageSize(*style).height() * scale.height() - 1e-6)));
    if (want == layer.image.size()) return;
    // Drawn again at the size it's shown: as sharp scaled up as at its own size (within the canvas's limits).
    const QImage image = textImage(*style, scale);
    if (image.isNull()) return;
    layer.image = image;
    setLayerText(layer, style);
}

QList<TextGlyph> textGlyphs(const TextStyle& style) {
    QList<TextGlyph> result;
    if (!style.isValid()) return result;
    QTextDocument document;
    layoutText(document, style);
    document.size(); // Lays it out.
    const QPointF offset(TextStyle::padding, TextStyle::padding + textTopOffset(document, style));
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const QPointF origin = block.layout()->position() + offset;
        const QTextLayout* layout = block.layout();
        const QTextBlockFormat format = block.blockFormat();
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid()) continue;
            const QColor color = fragment.charFormat().foreground().color();
            const int start = fragment.position() - block.position(), end = start + fragment.length();
            for (int l = 0; l < layout->lineCount(); ++l) {
                const QTextLine line = layout->lineAt(l);
                const int from = std::max(start, line.textStart()), to = std::min(end, line.textStart() + line.textLength());
                if (to <= from) continue;
                // A fixed line height draws each line lower, by the space it adds above the face, than its glyph runs
                // say (measured against QTextDocument::drawContents).
                const QPointF shift(0, format.lineHeightType() == QTextBlockFormat::FixedHeight ? line.y() - l * format.lineHeight() : 0);
                for (const QGlyphRun& run : line.glyphRuns(from, to - from)) {
                    const QRawFont font = run.rawFont();
                    const QList<quint32> glyphs = run.glyphIndexes();
                    const QList<QPointF> positions = run.positions();
                    const QList<QPointF> advances = font.advancesForGlyphIndexes(glyphs);
                    for (qsizetype i = 0; i < glyphs.size() && i < positions.size(); ++i)
                        result.append({font.pathForGlyph(glyphs[i]), origin + positions[i] + shift, i < advances.size() ? advances[i].x() : 0.0, color, l});
                }
            }
        }
    }
    return result;
}

QList<std::pair<QColor, QPainterPath>> textOutlines(const TextStyle& style) {
    QList<std::pair<QColor, QPainterPath>> result;
    for (const TextGlyph& glyph : textGlyphs(style)) {
        auto it = std::find_if(result.begin(), result.end(), [&](const auto& entry) { return entry.first == glyph.color; });
        if (it == result.end()) {
            QPainterPath path;
            path.setFillRule(Qt::WindingFill);
            result.append({glyph.color, path});
            it = result.end() - 1;
        }
        it->second.addPath(glyph.outline.translated(glyph.baseline));
    }
    // A box clips what doesn't fit, as textImage does.
    if (style.boxSize) {
        QPainterPath box;
        box.addRect(QRectF(QPointF(0, 0), textBoxSize(style)));
        for (auto& [color, path] : result)
            if (!box.boundingRect().contains(path.boundingRect())) path = path.intersected(box);
    }
    result.removeIf([](const auto& entry) { return entry.second.isEmpty(); });
    return result;
}

QPainterPath textAlongPath(const TextStyle& style, const QPainterPath& along, double scale, QList<std::pair<QColor, QPainterPath>>* colored) {
    TextStyle line = style;
    line.content.replace(QLatin1Char('\n'), QLatin1Char(' '));
    line.boxSize.reset();
    line.alignment = TextAlignment::Left;
    const QList<TextGlyph> glyphs = textGlyphs(line);
    QPainterPath all;
    all.setFillRule(Qt::WindingFill);
    const double length = along.length();
    if (glyphs.isEmpty() || length <= 0 || scale <= 0) return all;
    const double first = glyphs.first().baseline.x();
    const double width = (glyphs.last().baseline.x() + glyphs.last().advance - first) * scale;
    // Where the text starts along the path: its alignment over the path's length.
    const double start = style.alignment == TextAlignment::Center ? (length - width) / 2 : style.alignment == TextAlignment::Right ? length - width : 0;
    for (const TextGlyph& glyph : glyphs) {
        const double middle = start + (glyph.baseline.x() - first + glyph.advance / 2) * scale;
        if (middle < 0 || middle > length) continue; // Past the path's ends.
        const double t = along.percentAtLength(middle);
        const QPointF at = along.pointAtPercent(t);
        const double angle = along.angleAtPercent(t);
        QTransform place;
        place.translate(at.x(), at.y());
        place.rotate(-angle);
        place.scale(scale, scale);
        place.translate(-glyph.advance / 2, 0);
        const QPainterPath outline = place.map(glyph.outline);
        all.addPath(outline);
        if (colored) {
            auto it = std::find_if(colored->begin(), colored->end(), [&](const auto& entry) { return entry.first == glyph.color; });
            if (it == colored->end()) {
                QPainterPath path;
                path.setFillRule(Qt::WindingFill);
                colored->append({glyph.color, path});
                it = colored->end() - 1;
            }
            it->second.addPath(outline);
        }
    }
    return all;
}

QString textLayerName(const QString& content) {
    const QString flattened = content.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts).join(QLatin1Char(' '));
    return flattened.isEmpty() ? QStringLiteral("Text") : flattened.left(40);
}

std::optional<TextStyle> liveText(const Layer& layer) {
    if (!layer.hasText() || layer.image.isNull() || layer.image.cacheKey() != layer.liveImageKey) return std::nullopt;
    return TextStyle::fromJson(layer.extra.value(QStringLiteral("text")).toObject());
}

void setLayerText(Layer& layer, const std::optional<TextStyle>& style) {
    if (!style) {
        layer.extra.remove(QStringLiteral("text"));
        layer.liveImageKey = 0;
        return;
    }
    layer.extra.insert(QStringLiteral("text"), style->toJson());
    layer.liveImageKey = layer.image.cacheKey();
}

} // namespace pe
