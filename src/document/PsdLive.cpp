#include "document/PsdLive.h"

#include <QFontDatabase>
#include <QStringDecoder>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <vector>

namespace pe::PsdLive {

namespace {

const QString warpNote = QStringLiteral("The Photoshop text warp was omitted.");
const QString firstStyleNote = QStringLiteral("Only the first text style was kept.");
const QString fauxNote = QStringLiteral("Faux bold or faux italic was omitted.");
const QString justifyNote = QStringLiteral("Full justification was imported as left alignment.");
const QString strokeNote = QStringLiteral("The Photoshop stroke isn’t supported on shape layers and was omitted.");

// MARK: Descriptors

struct Value {
    enum Kind { None, Text, Number, Enumeration, Data, Descriptor, List } kind = None;
    QString text;
    double number = 0;
    QByteArray data;
    std::shared_ptr<std::map<QString, Value>> items;
    std::shared_ptr<std::vector<Value>> list;
};
using Descriptor = std::map<QString, Value>;

const Value* find(const Descriptor& d, const QString& key) {
    const auto it = d.find(key);
    return it == d.end() ? nullptr : &it->second;
}
std::optional<QString> stringOf(const Descriptor& d, const QString& key) {
    const Value* v = find(d, key);
    return v && v->kind == Value::Text ? std::optional(v->text) : std::nullopt;
}
std::optional<QString> enumerationOf(const Descriptor& d, const QString& key) {
    const Value* v = find(d, key);
    return v && v->kind == Value::Enumeration ? std::optional(v->text) : std::nullopt;
}
std::optional<QByteArray> dataOf(const Descriptor& d, const QString& key) {
    const Value* v = find(d, key);
    return v && v->kind == Value::Data ? std::optional(v->data) : std::nullopt;
}
std::optional<QRectF> rectOf(const Descriptor& d, const QString& key) {
    const Value* v = find(d, key);
    if (!v || v->kind != Value::Descriptor || !v->items) return std::nullopt;
    const auto side = [&](const QString& name) -> std::optional<double> {
        const Value* s = find(*v->items, name);
        if (!s) s = find(*v->items, name.trimmed());
        return s && s->kind == Value::Number && std::isfinite(s->number) ? std::optional(s->number) : std::nullopt;
    };
    const auto left = side(QStringLiteral("Left")), top = side(QStringLiteral("Top ")), right = side(QStringLiteral("Rght")),
               bottom = side(QStringLiteral("Btom"));
    if (!left || !top || !right || !bottom) return std::nullopt;
    return QRectF(*left, *top, *right - *left, *bottom - *top);
}

// The descriptor walker: class and keys are length-prefixed, or 4 bytes when the length is 0.
struct Reader {
    const QByteArray& data;
    qint64 at = 0;
    bool ok = true;

    qint64 remaining() const { return data.size() - at; }
    std::optional<QByteArray> bytes(qint64 count) {
        if (count < 0 || at + count > data.size()) return std::nullopt;
        QByteArray slice = data.mid(at, count);
        at += count;
        return slice;
    }
    std::optional<quint32> u32() {
        if (at + 4 > data.size()) return std::nullopt;
        const quint32 v = qFromBigEndian<quint32>(data.constData() + at);
        at += 4;
        return v;
    }
    std::optional<quint16> u16() {
        if (at + 2 > data.size()) return std::nullopt;
        const quint16 v = qFromBigEndian<quint16>(data.constData() + at);
        at += 2;
        return v;
    }
    std::optional<double> f64() {
        if (at + 8 > data.size()) return std::nullopt;
        const quint64 bits = qFromBigEndian<quint64>(data.constData() + at);
        at += 8;
        double value;
        std::memcpy(&value, &bits, 8);
        return value;
    }
    std::optional<QString> unicode() {
        const auto count = u32();
        if (!count || *count > 1000000) return std::nullopt;
        const auto raw = bytes(qint64(*count) * 2);
        if (!raw) return std::nullopt;
        QString text(int(*count), Qt::Uninitialized);
        for (quint32 i = 0; i < *count; ++i) text[int(i)] = QChar(qFromBigEndian<quint16>(raw->constData() + i * 2));
        return text;
    }
    std::optional<QString> fourCC() {
        const auto raw = bytes(4);
        return raw ? std::optional(QString::fromLatin1(*raw)) : std::nullopt;
    }
    std::optional<QString> identifier() {
        const auto length = u32();
        if (!length) return std::nullopt;
        if (*length == 0) return fourCC();
        if (*length > 10000) return std::nullopt;
        const auto raw = bytes(*length);
        return raw ? std::optional(QString::fromLatin1(*raw)) : std::nullopt;
    }

    std::optional<Descriptor> descriptor(bool versioned) {
        if (versioned && u32() != 16u) return std::nullopt;
        if (!unicode() || !identifier()) return std::nullopt;
        const auto count = u32();
        if (!count || *count > 10000) return std::nullopt;
        Descriptor items;
        for (quint32 i = 0; i < *count; ++i) {
            const auto key = identifier();
            const auto type = fourCC();
            if (!key || !type) return std::nullopt;
            auto item = value(*type);
            if (!item) return std::nullopt;
            items[*key] = std::move(*item);
        }
        return items;
    }

    std::optional<Value> value(const QString& type) {
        Value v;
        if (type == QLatin1String("doub")) {
            const auto n = f64();
            if (!n) return std::nullopt;
            v.kind = Value::Number, v.number = *n;
        } else if (type == QLatin1String("UntF")) {
            if (!fourCC()) return std::nullopt;
            const auto n = f64();
            if (!n) return std::nullopt;
            v.kind = Value::Number, v.number = *n;
        } else if (type == QLatin1String("long")) {
            const auto n = u32();
            if (!n) return std::nullopt;
            v.kind = Value::Number, v.number = double(qint32(*n));
        } else if (type == QLatin1String("comp")) {
            const auto raw = bytes(8);
            if (!raw) return std::nullopt;
            v.kind = Value::Number, v.number = double(qFromBigEndian<qint64>(raw->constData()));
        } else if (type == QLatin1String("bool")) {
            const auto raw = bytes(1);
            if (!raw) return std::nullopt;
            v.kind = Value::Number, v.number = raw->at(0) ? 1 : 0;
        } else if (type == QLatin1String("TEXT")) {
            const auto text = unicode();
            if (!text) return std::nullopt;
            v.kind = Value::Text, v.text = *text;
        } else if (type == QLatin1String("enum")) {
            if (!identifier()) return std::nullopt;
            const auto name = identifier();
            if (!name) return std::nullopt;
            v.kind = Value::Enumeration, v.text = *name;
        } else if (type == QLatin1String("tdta")) {
            const auto length = u32();
            if (!length || *length > 8000000) return std::nullopt;
            const auto raw = bytes(*length);
            if (!raw) return std::nullopt;
            v.kind = Value::Data, v.data = *raw;
        } else if (type == QLatin1String("Objc") || type == QLatin1String("GlbO")) {
            auto nested = descriptor(false);
            if (!nested) return std::nullopt;
            v.kind = Value::Descriptor, v.items = std::make_shared<Descriptor>(std::move(*nested));
        } else if (type == QLatin1String("VlLs")) {
            const auto count = u32();
            if (!count || *count > 10000) return std::nullopt;
            v.kind = Value::List, v.list = std::make_shared<std::vector<Value>>();
            for (quint32 i = 0; i < *count; ++i) {
                const auto itemType = fourCC();
                if (!itemType) return std::nullopt;
                auto item = value(*itemType);
                if (!item) return std::nullopt;
                v.list->push_back(std::move(*item));
            }
        } else if (type == QLatin1String("alis")) {
            const auto length = u32();
            if (!length || *length > 8000000 || !bytes(*length)) return std::nullopt;
        } else if (type == QLatin1String("obj ")) {
            if (!reference()) return std::nullopt;
        } else if (type == QLatin1String("type") || type == QLatin1String("GlbC")) {
            if (!unicode() || !identifier()) return std::nullopt;
        } else {
            return std::nullopt;
        }
        return v;
    }

    // Skips a reference so a later EngineData item can still be read.
    bool reference() {
        const auto count = u32();
        if (!count || *count > 10000) return false;
        for (quint32 i = 0; i < *count; ++i) {
            const auto form = fourCC();
            if (!form) return false;
            if (*form == QLatin1String("prop")) {
                if (!unicode() || !identifier() || !identifier()) return false;
            } else if (*form == QLatin1String("Clss")) {
                if (!unicode() || !identifier()) return false;
            } else if (*form == QLatin1String("Enmr")) {
                if (!unicode() || !identifier() || !identifier() || !identifier()) return false;
            } else if (*form == QLatin1String("rele")) {
                if (!unicode() || !identifier() || !u32()) return false;
            } else if (*form == QLatin1String("Idnt") || *form == QLatin1String("indx")) {
                if (!u32()) return false;
            } else if (*form == QLatin1String("name")) {
                if (!unicode()) return false;
            } else {
                return false;
            }
        }
        return true;
    }
};

// MARK: The text engine's dictionary

struct Engine {
    enum Kind { Number, Bool, String, Dict, Array } kind = Number;
    double number = 0;
    bool flag = false;
    QString text;
    std::shared_ptr<std::map<QString, Engine>> dict;
    std::shared_ptr<std::vector<Engine>> array;
};

const Engine* walk(const Engine* value, std::initializer_list<const char*> keys) {
    for (const char* key : keys) {
        if (!value || value->kind != Engine::Dict || !value->dict) return nullptr;
        const auto it = value->dict->find(QString::fromLatin1(key));
        if (it == value->dict->end()) return nullptr;
        value = &it->second;
    }
    return value;
}
std::optional<double> numberOf(const Engine* v) { return v && v->kind == Engine::Number ? std::optional(v->number) : std::nullopt; }
std::optional<bool> boolOf(const Engine* v) { return v && v->kind == Engine::Bool ? std::optional(v->flag) : std::nullopt; }
std::optional<QString> textOf(const Engine* v) { return v && v->kind == Engine::String ? std::optional(v->text) : std::nullopt; }
std::vector<Engine> arrayOf(const Engine* v) { return v && v->kind == Engine::Array && v->array ? *v->array : std::vector<Engine>(); }

// A small PostScript-like subset: << >>, arrays, names, numbers, strings.
struct EngineCursor {
    const QByteArray& bytes;
    qint64 index = 0;
    int depth = 0;

    int peek(qint64 ahead = 0) const { return index + ahead < bytes.size() ? uchar(bytes[index + ahead]) : -1; }
    static bool delimiter(int b) { return b <= 0x20 || b == '/' || b == '<' || b == '>' || b == '[' || b == ']' || b == '(' || b == ')'; }
    void skipWhitespace() {
        while (peek() >= 0 && (peek() <= 0x20 || peek() == '%')) {
            if (peek() == '%')
                while (peek() >= 0 && peek() != '\n' && peek() != '\r') ++index;
            else
                ++index;
        }
    }
    bool take(const char* token) {
        const qint64 length = qint64(strlen(token));
        if (index + length > bytes.size() || bytes.mid(index, length) != token) return false;
        index += length;
        return true;
    }
    bool takeWord(const char* word) {
        const qint64 length = qint64(strlen(word));
        if (index + length > bytes.size() || bytes.mid(index, length) != word) return false;
        if (index + length < bytes.size() && !delimiter(uchar(bytes[index + length]))) return false;
        index += length;
        return true;
    }
    QString token() {
        const qint64 start = index;
        while (peek() >= 0 && !delimiter(peek())) ++index;
        return QString::fromLatin1(bytes.mid(start, index - start));
    }
    static QString decode(const QByteArray& raw) {
        if (raw.size() >= 2 && uchar(raw[0]) == 0xFE && uchar(raw[1]) == 0xFF) {
            QString text;
            for (qint64 i = 2; i + 1 < raw.size(); i += 2) text.append(QChar(qFromBigEndian<quint16>(raw.constData() + i)));
            return text;
        }
        return QString::fromLatin1(raw);
    }

    std::optional<Engine> value() {
        if (++depth > 200) return std::nullopt;
        struct Leave {
            int& d;
            ~Leave() { --d; }
        } leave{depth};
        skipWhitespace();
        const int b = peek();
        if (b < 0) return std::nullopt;
        if (b == '<') return peek(1) == '<' ? dictionary() : hex();
        if (b == '[') return list();
        if (b == '(') return string();
        if (b == '/') {
            ++index;
            Engine e;
            e.kind = Engine::String, e.text = token();
            return e;
        }
        if (b == '-' || b == '+' || b == '.' || (b >= '0' && b <= '9')) return number();
        Engine e;
        if (takeWord("true")) return e.kind = Engine::Bool, e.flag = true, e;
        if (takeWord("false")) return e.kind = Engine::Bool, e.flag = false, e;
        if (takeWord("null")) return e.kind = Engine::String, e;
        return std::nullopt;
    }
    std::optional<Engine> dictionary() {
        if (!take("<<")) return std::nullopt;
        Engine e;
        e.kind = Engine::Dict, e.dict = std::make_shared<std::map<QString, Engine>>();
        while (true) {
            skipWhitespace();
            if (peek() < 0 || peek() == '>') break;
            if (peek() != '/') return std::nullopt;
            ++index;
            const QString key = token();
            auto item = value();
            if (!item) return std::nullopt;
            (*e.dict)[key] = std::move(*item);
        }
        if (!take(">>")) return std::nullopt;
        return e;
    }
    std::optional<Engine> list() {
        if (!take("[")) return std::nullopt;
        Engine e;
        e.kind = Engine::Array, e.array = std::make_shared<std::vector<Engine>>();
        while (true) {
            skipWhitespace();
            if (peek() < 0 || peek() == ']') break;
            auto item = value();
            if (!item) return std::nullopt;
            e.array->push_back(std::move(*item));
        }
        if (!take("]")) return std::nullopt;
        return e;
    }
    std::optional<Engine> number() {
        const qint64 start = index;
        const auto digits = [&] {
            while (peek() >= '0' && peek() <= '9') ++index;
        };
        if (peek() == '+' || peek() == '-') ++index;
        digits();
        if (peek() == '.') ++index, digits();
        if (peek() == 'e' || peek() == 'E') {
            ++index;
            if (peek() == '+' || peek() == '-') ++index;
            digits();
        }
        bool ok = false;
        const double n = bytes.mid(start, index - start).toDouble(&ok);
        if (!ok) return std::nullopt;
        Engine e;
        e.kind = Engine::Number, e.number = n;
        return e;
    }
    std::optional<Engine> string() {
        if (!take("(")) return std::nullopt;
        QByteArray raw;
        while (peek() >= 0) {
            const int b = peek();
            ++index;
            if (b == ')') break;
            if (b == '\\') {
                const int escaped = peek();
                if (escaped < 0) return std::nullopt;
                ++index;
                if (escaped == 'n') raw.append('\n');
                else if (escaped == 'r') raw.append('\r');
                else if (escaped == 't') raw.append('\t');
                else if (escaped >= '0' && escaped <= '7') {
                    int v = escaped - '0';
                    for (int i = 0; i < 2 && peek() >= '0' && peek() <= '7'; ++i) v = v * 8 + (peek() - '0'), ++index;
                    raw.append(char(v & 0xFF));
                } else if (escaped != '\n' && escaped != '\r') {
                    raw.append(char(escaped));
                }
            } else {
                raw.append(char(b));
            }
        }
        Engine e;
        e.kind = Engine::String, e.text = decode(raw);
        return e;
    }
    std::optional<Engine> hex() {
        if (!take("<")) return std::nullopt;
        QByteArray digits;
        while (peek() >= 0 && peek() != '>') {
            if (std::isxdigit(peek())) digits.append(char(peek()));
            ++index;
        }
        if (!take(">")) return std::nullopt;
        Engine e;
        e.kind = Engine::String, e.text = decode(QByteArray::fromHex(digits.left(digits.size() / 2 * 2)));
        return e;
    }
};

std::optional<Engine> engineValue(const QByteArray& data) {
    for (qint64 start : {qint64(0), qint64(data.indexOf("<<"))}) {
        if (start < 0) continue;
        EngineCursor cursor{data, start};
        auto value = cursor.value();
        if (value && value->kind == Engine::Dict) return value;
    }
    return std::nullopt;
}

QColor engineColor(const std::vector<Engine>& values) {
    std::vector<double> channels;
    for (const Engine& v : values)
        if (v.kind == Engine::Number) channels.push_back(v.number);
    const auto unit = [](double v) { return v > 1 ? std::clamp(v, 0.0, 255.0) / 255 : std::clamp(v, 0.0, 1.0); };
    if (channels.size() >= 4) return QColor::fromRgbF(float(unit(channels[1])), float(unit(channels[2])), float(unit(channels[3])));
    if (channels.size() == 3) return QColor::fromRgbF(float(unit(channels[0])), float(unit(channels[1])), float(unit(channels[2])));
    if (!channels.empty()) {
        const float g = float(unit(channels[0]));
        return QColor::fromRgbF(g, g, g);
    }
    return Qt::black;
}

// Everything that would make two style runs look different.
QString signature(const Engine& run) {
    const Engine* data = walk(&run, {"StyleSheet", "StyleSheetData"});
    if (!data) data = &run;
    QStringList parts;
    for (const char* key : {"Font", "FontSize", "Tracking", "Leading", "HorizontalScale", "VerticalScale"})
        parts << QString::number(numberOf(walk(data, {key})).value_or(-1));
    for (const char* key : {"AutoLeading", "FauxBold", "FauxItalic"}) parts << QString::number(int(boolOf(walk(data, {key})).value_or(false)));
    parts << engineColor(arrayOf(walk(data, {"FillColor", "Values"}))).name();
    return parts.join(QLatin1Char('|'));
}

void applyStyle(TextStyle& style, const Engine& engine, double pixelScale, QStringList& notes) {
    const std::vector<Engine> runs = arrayOf(walk(&engine, {"EngineDict", "StyleRun", "RunArray"}));
    const Engine* first = runs.empty() ? &engine : &runs.front();
    const Engine* data = walk(first, {"StyleSheet", "StyleSheetData"});
    if (!data) data = first;
    const double points = numberOf(walk(data, {"FontSize"})).value_or(12);
    if (!std::isfinite(points) || points <= 0) return;
    style.fontSize = std::clamp(points * pixelScale, 1.0, 2000.0);
    const std::vector<Engine> fonts = arrayOf(walk(&engine, {"ResourceDict", "FontSet"}));
    const int index = int(std::lround(numberOf(walk(data, {"Font"})).value_or(0)));
    if (index >= 0 && index < int(fonts.size()))
        if (const auto name = textOf(walk(&fonts[size_t(index)], {"Name"})); name && !name->isEmpty()) style.fontName = *name;
    const std::vector<Engine> values = arrayOf(walk(data, {"FillColor", "Values"}));
    if (!values.empty()) style.color = engineColor(values);
    const double tracking = numberOf(walk(data, {"Tracking"})).value_or(0);
    if (std::isfinite(tracking)) style.tracking = std::clamp(tracking * style.fontSize / 1000, -100.0, 1000.0);
    const bool automatic = boolOf(walk(data, {"AutoLeading"})).value_or(true);
    if (const auto leading = numberOf(walk(data, {"Leading"})); !automatic && leading && std::isfinite(*leading) && *leading > 0)
        style.leading = std::clamp(*leading * pixelScale, 0.0, 5000.0);
    if (boolOf(walk(data, {"FauxBold"})).value_or(false) || boolOf(walk(data, {"FauxItalic"})).value_or(false)) notes << fauxNote;
    if (runs.size() > 1) {
        const QString firstSignature = signature(runs.front());
        if (std::any_of(runs.begin() + 1, runs.end(), [&](const Engine& run) { return signature(run) != firstSignature; })) notes << firstStyleNote;
    }
    const std::vector<Engine> paragraphs = arrayOf(walk(&engine, {"EngineDict", "ParagraphRun", "RunArray"}));
    const Engine* paragraph = paragraphs.empty() ? &engine : &paragraphs.front();
    switch (int(std::lround(numberOf(walk(paragraph, {"ParagraphSheet", "Properties", "Justification"})).value_or(0)))) {
    case 0: style.alignment = TextAlignment::Left; break;
    case 1: style.alignment = TextAlignment::Right; break;
    case 2: style.alignment = TextAlignment::Center; break;
    default:
        style.alignment = TextAlignment::Left;
        notes << justifyNote;
    }
}

QString cleaned(QString text) {
    while (!text.isEmpty() && (text.front() == QChar(0xFEFF) || text.front() == QChar(0))) text.remove(0, 1);
    while (!text.isEmpty() && text.back() == QChar(0)) text.chop(1);
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return text;
}

// The text's matrix as a uniform scale, a rotation and maybe a vertical flip; none for shear or uneven scale.
struct Placement {
    double pixelScale = 1, rotation = 0;
    bool flipY = false;
    double tx = 0, ty = 0;
    double exx = 1, exy = 0, eyx = 0, eyy = 1;
    QPointF map(QPointF p) const { return QPointF(exx * p.x() + exy * p.y() + tx, eyx * p.x() + eyy * p.y() + ty); }
};

std::optional<Placement> placement(double xx, double xy, double yx, double yy, double tx, double ty) {
    const double scaleX = std::hypot(xx, yx);
    if (scaleX <= 1e-6) return std::nullopt;
    const double c = xx / scaleX, s = yx / scaleX;
    const double localX = c * xy + s * yy, localY = -s * xy + c * yy;
    const double scaleY = std::abs(localY);
    if (scaleY <= 1e-6) return std::nullopt;
    const double largest = std::max(scaleX, scaleY);
    if (std::abs(localX) > 0.02 * largest || std::abs(scaleX - scaleY) > 0.02 * largest) return std::nullopt;
    Placement p;
    p.pixelScale = scaleX;
    p.flipY = localY < 0;
    const double ySign = p.flipY ? -1 : 1;
    p.rotation = std::atan2(s, c) * 180 / M_PI;
    p.tx = tx, p.ty = ty;
    p.exx = c * scaleX, p.eyx = s * scaleX, p.exy = -s * scaleX * ySign, p.eyy = c * scaleX * ySign;
    return p;
}

// The first line's baseline in the drawn image, from its top.
double baseline(const TextStyle& style) {
    QTextDocument document;
    TextStyle sample = style;
    if (sample.content.isEmpty()) sample.content = QStringLiteral(" ");
    layoutText(document, sample);
    const double top = TextStyle::padding + textTopOffset(document, sample);
    const QTextBlock block = document.firstBlock();
    if (block.layout() && block.layout()->lineCount() > 0) {
        const QTextLine line = block.layout()->lineAt(0);
        return top + block.layout()->position().y() + line.y() + line.ascent();
    }
    return TextStyle::padding + style.fontSize * 0.8;
}

// Places an image of `size` so `imageAnchor` lands on `documentAnchor`: flipped, then turned about its center.
LayerTransform placed(QSizeF size, QPointF imageAnchor, QPointF documentAnchor, double rotation, bool flipY) {
    QPointF local(imageAnchor.x() - size.width() / 2, imageAnchor.y() - size.height() / 2);
    if (flipY) local.setY(-local.y());
    const double r = rotation * M_PI / 180;
    const QPointF turned(local.x() * std::cos(r) - local.y() * std::sin(r), local.x() * std::sin(r) + local.y() * std::cos(r));
    const QPointF center = documentAnchor - turned;
    LayerTransform t;
    t.origin = center - QPointF(size.width() / 2, size.height() / 2);
    t.size = size;
    t.rotation = rotation;
    t.flipY = flipY;
    return t;
}

// MARK: Vector shapes

QPointF pathPoint(const char* p, QSize canvas) {
    const double y = qFromBigEndian<qint32>(p) / double(0x1000000), x = qFromBigEndian<qint32>(p + 4) / double(0x1000000);
    return QPointF(x * canvas.width(), y * canvas.height());
}

std::optional<double> descriptorDouble(const QByteArray& data, const QByteArray& key) {
    const qint64 at = data.indexOf(key);
    if (at < 0 || at + key.size() + 12 > data.size() || data.mid(at + key.size(), 4) != "doub") return std::nullopt;
    const quint64 bits = qFromBigEndian<quint64>(data.constData() + at + key.size() + 4);
    double value;
    std::memcpy(&value, &bits, 8);
    return value;
}
std::optional<bool> descriptorBool(const QByteArray& data, const QByteArray& key) {
    const qint64 at = data.indexOf(key);
    if (at < 0 || at + key.size() + 5 > data.size() || data.mid(at + key.size(), 4) != "bool") return std::nullopt;
    return data[at + key.size() + 4] != 0;
}
std::optional<double> descriptorUnit(const QByteArray& data, const QByteArray& key, qint64 from = 0) {
    const qint64 keyAt = data.indexOf(key, from);
    if (keyAt < 0) return std::nullopt;
    const qint64 unit = data.indexOf("UntF", keyAt);
    if (unit < 0 || unit + 16 > data.size()) return std::nullopt;
    const quint64 bits = qFromBigEndian<quint64>(data.constData() + unit + 8);
    double value;
    std::memcpy(&value, &bits, 8);
    return value;
}
std::optional<qint32> descriptorLong(const QByteArray& data, const QByteArray& key) {
    const qint64 at = data.indexOf(key);
    if (at < 0 || at + key.size() + 8 > data.size() || data.mid(at + key.size(), 4) != "long") return std::nullopt;
    return qFromBigEndian<qint32>(data.constData() + at + key.size() + 4);
}
std::optional<QColor> descriptorColor(const QByteArray& data) {
    const auto r = descriptorDouble(data, "Rd  "), g = descriptorDouble(data, "Grn "), b = descriptorDouble(data, "Bl  ");
    if (!r || !g || !b) return std::nullopt;
    const auto unit = [](double v) { return float(v > 1 ? std::clamp(v, 0.0, 255.0) / 255 : std::clamp(v, 0.0, 1.0)); };
    return QColor::fromRgbF(unit(*r), unit(*g), unit(*b));
}

struct Origination {
    ShapeKind kind = ShapeKind::Rectangle;
    QRectF bounds;
    double cornerRadius = 0;
};

// vogk: 1 and 2 are rectangles (2 rounded), 5 an ellipse.
std::optional<Origination> origination(const QByteArray& data) {
    const auto type = descriptorLong(data, "keyOriginType");
    if (!type) return std::nullopt;
    Origination origin;
    if (*type == 1 || *type == 2) origin.kind = ShapeKind::Rectangle;
    else if (*type == 5) origin.kind = ShapeKind::Ellipse;
    else return std::nullopt;
    const qint64 from = std::max<qint64>(0, data.indexOf("keyOriginShapeBBox"));
    const auto left = descriptorUnit(data, "Left", from), top = descriptorUnit(data, "Top ", from), right = descriptorUnit(data, "Rght", from),
               bottom = descriptorUnit(data, "Btom", from);
    if (!left || !top || !right || !bottom) return std::nullopt;
    origin.bounds = QRectF(*left, *top, *right - *left, *bottom - *top);
    if (!std::isfinite(origin.bounds.x()) || !std::isfinite(origin.bounds.y()) || !(origin.bounds.width() >= 1) || !(origin.bounds.height() >= 1))
        return std::nullopt;
    if (origin.kind == ShapeKind::Rectangle) {
        if (const qint64 radii = data.indexOf("keyOriginRRectRadii"); radii >= 0) {
            QList<double> values;
            for (const char* key : {"topLeft", "topRight", "bottomRight", "bottomLeft"})
                if (const auto v = descriptorUnit(data, key, radii)) values << *v;
            if (values.size() == 4) {
                const auto [lo, hi] = std::minmax_element(values.begin(), values.end());
                if (*hi - *lo > 0.5) return std::nullopt;
                origin.cornerRadius = *hi;
            }
        }
    }
    return origin;
}

// A path of four sharp corners, which is a plain rectangle.
std::optional<Origination> sharpRect(const QByteArray& data, QSize canvas) {
    const QPainterPath path = vectorPath(data, canvas);
    if (path.isEmpty()) return std::nullopt;
    int remaining = 0, anchors = 0;
    bool sharp = true;
    for (qint64 at = 8; at + 26 <= data.size(); at += 26) {
        const int type = qFromBigEndian<qint16>(data.constData() + at);
        const char* body = data.constData() + at + 2;
        if (type == 0 || type == 3) {
            if (anchors > 0) return std::nullopt;
            remaining = qFromBigEndian<qint16>(body);
        } else if (type == 1 || type == 2 || type == 4 || type == 5) {
            if (remaining <= 0) continue;
            --remaining;
            const QPointF in = pathPoint(body, canvas), anchor = pathPoint(body + 8, canvas), out = pathPoint(body + 16, canvas);
            if (QLineF(in, anchor).length() > 0.5 || QLineF(out, anchor).length() > 0.5) sharp = false;
            ++anchors;
        }
    }
    if (!sharp || anchors != 4) return std::nullopt;
    const QRectF box = path.boundingRect();
    // Four sharp corners on an axis-aligned box: anything else (a diamond) isn't a rectangle.
    if (box.width() < 1 || box.height() < 1) return std::nullopt;
    const QPointF corners[] = {box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft()};
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPointF p = path.elementAt(i);
        if (std::none_of(std::begin(corners), std::end(corners), [&](QPointF c) { return QLineF(p, c).length() <= 0.5; })) return std::nullopt;
    }
    return Origination{ShapeKind::Rectangle, box, 0};
}

} // namespace

std::optional<QColor> solidColor(const QByteArray& data) { return descriptorColor(data); }

QPainterPath vectorPath(const QByteArray& data, QSize canvas) {
    QPainterPath path;
    if (data.size() < 8 || canvas.isEmpty()) return path;
    int remaining = 0;
    bool closed = true, first = true;
    QPointF previousOut, firstAnchor, firstIn;
    const auto close = [&] {
        if (!first && closed) {
            path.cubicTo(previousOut, firstIn, firstAnchor);
            path.closeSubpath();
        }
    };
    for (qint64 at = 8; at + 26 <= data.size(); at += 26) {
        const int type = qFromBigEndian<qint16>(data.constData() + at);
        const char* body = data.constData() + at + 2;
        if (type == 0 || type == 3) {
            close();
            remaining = qFromBigEndian<qint16>(body);
            closed = type == 0;
            first = true;
        } else if (type == 1 || type == 2 || type == 4 || type == 5) {
            if (remaining <= 0) continue;
            --remaining;
            const QPointF in = pathPoint(body, canvas), anchor = pathPoint(body + 8, canvas), out = pathPoint(body + 16, canvas);
            if (first) {
                path.moveTo(anchor);
                firstAnchor = anchor, firstIn = in;
                first = false;
            } else {
                path.cubicTo(previousOut, in, anchor);
            }
            previousOut = out;
        }
    }
    close();
    return path;
}

std::optional<Text> text(const QHash<QByteArray, QByteArray>& extra) {
    const QByteArray data = extra.value("TySh", extra.value("tySh"));
    if (data.isEmpty() || data.size() > 8000000) return std::nullopt;
    Reader reader{data};
    if (reader.u16() != quint16(1)) return std::nullopt;
    double m[6];
    for (double& v : m) {
        const auto read = reader.f64();
        if (!read || !std::isfinite(*read)) return std::nullopt;
        v = *read;
    }
    if (reader.u16() != quint16(50)) return std::nullopt;
    const auto descriptor = reader.descriptor(true);
    if (!descriptor) return std::nullopt;
    if (enumerationOf(*descriptor, QStringLiteral("Ornt")) == QStringLiteral("Vrtc")) return std::nullopt;
    const auto place = placement(m[0], m[1], m[2], m[3], m[4], m[5]);
    if (!place) return std::nullopt;

    Text result;
    if (reader.remaining() >= 2 && reader.u16() == quint16(1))
        if (const auto warp = reader.descriptor(true))
            if (const auto style = enumerationOf(*warp, QStringLiteral("warpStyle")); style && *style != QLatin1String("warpNone") && *style != QLatin1String("none"))
                result.notes << warpNote;

    const auto engineData = dataOf(*descriptor, QStringLiteral("EngineData"));
    const std::optional<Engine> engine = engineData ? engineValue(*engineData) : std::nullopt;
    std::optional<QString> content = stringOf(*descriptor, QStringLiteral("Txt "));
    if (!content) content = stringOf(*descriptor, QStringLiteral("Txt"));
    if (!content && engine) content = textOf(walk(&*engine, {"EngineDict", "Editor", "Text"}));
    if (!content) return std::nullopt;
    TextStyle style;
    style.content = cleaned(*content);
    if (style.content.isEmpty() || style.content.size() > 100000) return std::nullopt;
    if (engine) applyStyle(style, *engine, place->pixelScale, result.notes);
    else style.fontSize = std::clamp(12 * place->pixelScale, 1.0, 2000.0);
    if (!std::isfinite(style.fontSize) || style.fontSize <= 0) return std::nullopt;

    QPointF anchor(place->tx, place->ty);
    bool anchorIsFrame = false;
    const auto bounds = rectOf(*descriptor, QStringLiteral("bounds")), glyphs = rectOf(*descriptor, QStringLiteral("boundingBox"));
    if (bounds && glyphs && bounds->width() > glyphs->width() + 4 && bounds->height() > glyphs->height() + 4 && bounds->width() > 1 && bounds->height() > 1) {
        // A paragraph: its frame comes along, or the wrap would be lost without a word.
        TextStyle boxed = style;
        boxed.boxSize = QSizeF(bounds->width() * place->pixelScale + TextStyle::padding * 2, bounds->height() * place->pixelScale + TextStyle::padding * 2);
        if (!boxed.isValid()) return std::nullopt;
        style = boxed;
        anchor = place->map(bounds->topLeft());
        anchorIsFrame = true;
    }
    if (!style.isValid()) return std::nullopt;

    // A face this computer doesn't have is drawn with a stand-in, and said so.
    const QString family = style.fontName.contains(QLatin1Char('-')) ? style.fontName.left(style.fontName.indexOf(QLatin1Char('-'))) : style.fontName;
    if (!QFontDatabase::families().contains(family, Qt::CaseInsensitive) && !QFontDatabase::families().contains(style.fontName, Qt::CaseInsensitive))
        result.notes << QStringLiteral("The font “%1” isn’t installed, so the text was drawn with a stand-in.").arg(style.fontName);

    result.style = style;
    result.image = textImage(style);
    if (result.image.isNull()) return std::nullopt;
    const QSizeF size = result.image.size();
    QPointF imageAnchor(TextStyle::padding, TextStyle::padding);
    if (!anchorIsFrame) {
        const double x = style.alignment == TextAlignment::Left ? TextStyle::padding
                         : style.alignment == TextAlignment::Center ? size.width() / 2
                                                                    : size.width() - TextStyle::padding;
        imageAnchor = QPointF(x, baseline(style));
    }
    result.transform = placed(size, imageAnchor, anchor, place->rotation, place->flipY);
    if (!result.transform.isValid()) return std::nullopt;
    return result;
}

std::optional<Shape> shape(const QHash<QByteArray, QByteArray>& extra, QSize canvas) {
    const QByteArray stroke = extra.value("vstk");
    const bool fillEnabled = stroke.isEmpty() ? extra.contains("SoCo") : descriptorBool(stroke, "fillEnabled").value_or(extra.contains("SoCo"));
    const bool strokeEnabled = !stroke.isEmpty() && descriptorBool(stroke, "strokeEnabled").value_or(false);
    if (!fillEnabled) return std::nullopt;
    const auto fill = descriptorColor(extra.value("SoCo"));
    if (!fill) return std::nullopt;
    std::optional<Origination> origin;
    if (extra.contains("vogk")) origin = origination(extra.value("vogk"));
    if (!origin) origin = sharpRect(extra.value("vmsk", extra.value("vsms")), canvas);
    if (!origin) return std::nullopt;
    const QRect box = origin->bounds.toAlignedRect();
    if (box.width() < 1 || box.height() < 1 || box.width() > DocumentLimits::maxSide || box.height() > DocumentLimits::maxSide) return std::nullopt;
    Shape result;
    result.style.kind = origin->kind;
    result.style.color = *fill;
    result.style.cornerRadius = origin->cornerRadius;
    result.bounds = box;
    result.image = shapeImage(result.style, box.size());
    if (result.image.isNull()) return std::nullopt;
    if (strokeEnabled) result.notes << strokeNote;
    return result;
}

} // namespace pe::PsdLive
