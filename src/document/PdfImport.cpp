#include "document/PdfImport.h"

#include "document/Artboard.h"
#include "document/TransformMath.h"
#include "document/Vector.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QSet>
#include <QtEndian>
#include <cmath>
#include <memory>

#if __has_include(<QPdfDocument>)
#include <QPdfDocument>
#define PE_PDF_RENDER 1
#endif

namespace pe {

namespace {

// MARK: Objects

struct Obj;
using Dict = QMap<QByteArray, Obj>;
using Array = QList<Obj>;

struct Obj {
    enum Kind { Null, Bool, Number, String, Name, List, Dictionary, Ref, Stream, Keyword } kind = Null;
    double number = 0;
    bool boolean = false;
    QByteArray bytes; // String, name, keyword; a stream's raw data.
    std::shared_ptr<Array> array;
    std::shared_ptr<Dict> dict; // Dictionaries and streams.
    int ref = 0;

    bool is(Kind k) const { return kind == k; }
    bool isKeyword(const char* word) const { return kind == Keyword && bytes == word; }
    bool isName(const char* name) const { return kind == Name && bytes == name; }
    const Obj& operator[](const char* key) const {
        static const Obj none;
        if (!dict) return none;
        const auto it = dict->constFind(QByteArray(key));
        return it == dict->constEnd() ? none : *it;
    }
    Array list() const { return array ? *array : Array(); }
    double num(double fallback = 0) const { return kind == Number && std::isfinite(number) ? number : fallback; }
    int integer(int fallback = 0) const { return kind == Number && std::isfinite(number) ? int(std::clamp(number, -1e9, 1e9)) : fallback; }
};

bool isSpace(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == '\0'; }
bool isDelimiter(char c) { return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == '%'; }
bool isRegular(char c) { return !isSpace(c) && !isDelimiter(c); }

class Lexer {
public:
    Lexer(const QByteArray& data, qsizetype pos = 0) : data_(data), pos_(pos) {}
    qsizetype pos() const { return pos_; }
    void setPos(qsizetype pos) { pos_ = pos; }
    bool atEnd() {
        skipSpace();
        return pos_ >= data_.size();
    }

    void skipSpace() {
        while (pos_ < data_.size()) {
            const char c = data_[pos_];
            if (isSpace(c)) ++pos_;
            else if (c == '%') {
                while (pos_ < data_.size() && data_[pos_] != '\n' && data_[pos_] != '\r') ++pos_;
            } else break;
        }
    }

    // One object or keyword; an empty keyword at the end.
    Obj next(int depth = 0) {
        skipSpace();
        Obj obj;
        if (pos_ >= data_.size() || depth > 64) {
            obj.kind = Obj::Keyword;
            return obj;
        }
        const char c = data_[pos_];
        if (c == '/') {
            ++pos_;
            obj.kind = Obj::Name;
            while (pos_ < data_.size() && isRegular(data_[pos_])) {
                if (data_[pos_] == '#' && pos_ + 2 < data_.size()) {
                    bool ok = false;
                    const int value = data_.mid(pos_ + 1, 2).toInt(&ok, 16);
                    if (ok) {
                        obj.bytes += char(value);
                        pos_ += 3;
                        continue;
                    }
                }
                obj.bytes += data_[pos_++];
            }
            return obj;
        }
        if (c == '(') return literalString();
        if (c == '<') {
            if (pos_ + 1 < data_.size() && data_[pos_ + 1] == '<') {
                pos_ += 2;
                obj.kind = Obj::Dictionary;
                obj.dict = std::make_shared<Dict>();
                while (true) {
                    skipSpace();
                    if (pos_ >= data_.size()) break;
                    if (data_[pos_] == '>' && pos_ + 1 < data_.size() && data_[pos_ + 1] == '>') {
                        pos_ += 2;
                        break;
                    }
                    const Obj key = next(depth + 1);
                    if (key.kind == Obj::Keyword && key.bytes.isEmpty()) break;
                    if (key.kind != Obj::Name) continue;
                    const Obj value = next(depth + 1);
                    if (value.kind == Obj::Keyword && value.bytes.isEmpty()) break;
                    obj.dict->insert(key.bytes, value);
                }
                return obj;
            }
            return hexString();
        }
        if (c == '[') {
            ++pos_;
            obj.kind = Obj::List;
            obj.array = std::make_shared<Array>();
            while (true) {
                skipSpace();
                if (pos_ >= data_.size()) break;
                if (data_[pos_] == ']') {
                    ++pos_;
                    break;
                }
                const Obj item = next(depth + 1);
                if (item.kind == Obj::Keyword && item.bytes.isEmpty()) break;
                obj.array->append(item);
            }
            return obj;
        }
        if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') {
            const qsizetype start = pos_;
            ++pos_;
            while (pos_ < data_.size() && ((data_[pos_] >= '0' && data_[pos_] <= '9') || data_[pos_] == '.')) ++pos_;
            const QByteArray text = data_.mid(start, pos_ - start);
            obj.kind = Obj::Number;
            obj.number = text.toDouble();
            // "n g R": a reference.
            if (!text.contains('.') && !text.startsWith('-') && !text.startsWith('+')) {
                const qsizetype after = pos_;
                skipSpace();
                const qsizetype genStart = pos_;
                while (pos_ < data_.size() && data_[pos_] >= '0' && data_[pos_] <= '9') ++pos_;
                if (pos_ > genStart) {
                    skipSpace();
                    if (pos_ < data_.size() && data_[pos_] == 'R' && (pos_ + 1 >= data_.size() || !isRegular(data_[pos_ + 1]))) {
                        ++pos_;
                        obj.kind = Obj::Ref;
                        obj.ref = text.toInt();
                        return obj;
                    }
                }
                pos_ = after;
            }
            return obj;
        }
        if (isDelimiter(c)) {
            // A stray ")", ">" or brace: skipped as a keyword of its own.
            ++pos_;
            obj.kind = Obj::Keyword;
            obj.bytes = QByteArray(1, c);
            return obj;
        }
        const qsizetype start = pos_;
        while (pos_ < data_.size() && isRegular(data_[pos_])) ++pos_;
        obj.bytes = data_.mid(start, pos_ - start);
        if (obj.bytes == "true" || obj.bytes == "false") {
            obj.kind = Obj::Bool;
            obj.boolean = obj.bytes == "true";
            obj.bytes.clear();
        } else if (obj.bytes == "null") {
            obj.kind = Obj::Null;
            obj.bytes.clear();
        } else obj.kind = Obj::Keyword;
        return obj;
    }

    // An inline image's data after "ID": up to the "EI" that ends it.
    QByteArray inlineImageData() {
        if (pos_ < data_.size() && isSpace(data_[pos_])) ++pos_;
        const qsizetype start = pos_;
        qsizetype at = start;
        while ((at = data_.indexOf("EI", at)) >= 0) {
            const bool before = at > start && isSpace(data_[at - 1]);
            const bool after = at + 2 >= data_.size() || !isRegular(data_[at + 2]);
            if (before && after) break;
            at += 2;
        }
        if (at < 0) at = data_.size();
        pos_ = std::min(data_.size(), at + 2);
        return data_.mid(start, std::max<qsizetype>(0, at - 1 - start));
    }

private:
    Obj literalString() {
        Obj obj;
        obj.kind = Obj::String;
        ++pos_;
        int depth = 1;
        while (pos_ < data_.size()) {
            const char c = data_[pos_++];
            if (c == '\\' && pos_ < data_.size()) {
                const char e = data_[pos_++];
                switch (e) {
                case 'n': obj.bytes += '\n'; break;
                case 'r': obj.bytes += '\r'; break;
                case 't': obj.bytes += '\t'; break;
                case 'b': obj.bytes += '\b'; break;
                case 'f': obj.bytes += '\f'; break;
                case '\r':
                    if (pos_ < data_.size() && data_[pos_] == '\n') ++pos_;
                    break;
                case '\n': break;
                default:
                    if (e >= '0' && e <= '7') {
                        int value = e - '0';
                        for (int i = 0; i < 2 && pos_ < data_.size() && data_[pos_] >= '0' && data_[pos_] <= '7'; ++i) value = value * 8 + (data_[pos_++] - '0');
                        obj.bytes += char(value & 0xff);
                    } else obj.bytes += e;
                }
            } else if (c == '(') {
                ++depth;
                obj.bytes += c;
            } else if (c == ')') {
                if (--depth == 0) break;
                obj.bytes += c;
            } else obj.bytes += c;
        }
        return obj;
    }

    Obj hexString() {
        Obj obj;
        obj.kind = Obj::String;
        ++pos_;
        QByteArray digits;
        while (pos_ < data_.size() && data_[pos_] != '>') {
            if (!isSpace(data_[pos_])) digits += data_[pos_];
            ++pos_;
        }
        ++pos_;
        if (digits.size() % 2) digits += '0';
        obj.bytes = QByteArray::fromHex(digits);
        return obj;
    }

    const QByteArray& data_;
    qsizetype pos_;
};

// MARK: Filters

QByteArray inflate(const QByteArray& data) {
    if (data.isEmpty()) return {};
    QByteArray framed(4, '\0');
    qToBigEndian<quint32>(quint32(std::min<qint64>(qint64(data.size()) * 4, 1 << 30)), framed.data());
    framed += data;
    return qUncompress(framed);
}

QByteArray asciiHex(const QByteArray& data) {
    QByteArray digits;
    for (char c : data) {
        if (c == '>') break;
        if (!isSpace(c)) digits += c;
    }
    if (digits.size() % 2) digits += '0';
    return QByteArray::fromHex(digits);
}

QByteArray ascii85(const QByteArray& data) {
    QByteArray out;
    quint32 tuple = 0;
    int count = 0;
    for (qsizetype i = 0; i < data.size(); ++i) {
        const char c = data[i];
        if (c == '~') break;
        if (isSpace(c)) continue;
        if (c == 'z' && count == 0) {
            out.append(4, '\0');
            continue;
        }
        if (c < '!' || c > 'u') continue;
        tuple = tuple * 85 + quint32(c - '!');
        if (++count == 5) {
            for (int k = 3; k >= 0; --k) out += char((tuple >> (k * 8)) & 0xff);
            tuple = 0;
            count = 0;
        }
    }
    if (count > 1) {
        for (int k = count; k < 5; ++k) tuple = tuple * 85 + 84;
        for (int k = 0; k < count - 1; ++k) out += char((tuple >> ((3 - k) * 8)) & 0xff);
    }
    return out;
}

QByteArray lzw(const QByteArray& data, bool early) {
    QByteArray out;
    QList<QByteArray> table;
    const auto reset = [&] {
        table.clear();
        for (int i = 0; i < 256; ++i) table.append(QByteArray(1, char(i)));
        table.append(QByteArray());
        table.append(QByteArray());
    };
    reset();
    int bits = 9;
    quint32 buffer = 0;
    int held = 0;
    QByteArray previous;
    for (qsizetype i = 0; i < data.size(); ++i) {
        buffer = (buffer << 8) | uchar(data[i]);
        held += 8;
        while (held >= bits) {
            const int code = int((buffer >> (held - bits)) & ((1u << bits) - 1));
            held -= bits;
            if (code == 256) {
                reset();
                bits = 9;
                previous.clear();
                continue;
            }
            if (code == 257) return out;
            QByteArray entry;
            if (code < table.size() && (code < 256 || !table[code].isEmpty())) entry = table[code];
            else if (code == table.size() && !previous.isEmpty()) entry = previous + previous[0];
            else return out;
            out += entry;
            if (!previous.isEmpty() && table.size() < 4096) table.append(previous + entry[0]);
            previous = entry;
            const int size = int(table.size()) + (early ? 1 : 0);
            if (size >= (1 << bits) && bits < 12) ++bits;
        }
    }
    return out;
}

QByteArray runLength(const QByteArray& data) {
    QByteArray out;
    for (qsizetype i = 0; i < data.size();) {
        const int length = uchar(data[i++]);
        if (length == 128) break;
        if (length < 128) {
            out += data.mid(i, length + 1);
            i += length + 1;
        } else if (i < data.size()) {
            out.append(257 - length, data[i++]);
        }
    }
    return out;
}

// PNG predictors (10–15) on a decoded stream.
QByteArray unpredict(const QByteArray& data, const Obj& parms) {
    const int predictor = parms["Predictor"].integer(1);
    if (predictor < 10) return data;
    const int colors = std::max(1, parms["Colors"].integer(1));
    const int bpc = std::max(1, parms["BitsPerComponent"].integer(8));
    const int columns = std::max(1, parms["Columns"].integer(1));
    const int bpp = std::max(1, (colors * bpc + 7) / 8);
    const qsizetype rowLength = (qsizetype(colors) * bpc * columns + 7) / 8;
    QByteArray out;
    QByteArray prior(rowLength, '\0');
    for (qsizetype i = 0; i + rowLength < data.size() + 1 && i < data.size(); i += rowLength + 1) {
        const int type = uchar(data[i]);
        QByteArray row = data.mid(i + 1, rowLength);
        row.resize(rowLength, '\0');
        for (qsizetype x = 0; x < rowLength; ++x) {
            const int a = x >= bpp ? uchar(row[x - bpp]) : 0;
            const int b = uchar(prior[x]);
            const int c = x >= bpp ? uchar(prior[x - bpp]) : 0;
            int value = uchar(row[x]);
            switch (type) {
            case 1: value += a; break;
            case 2: value += b; break;
            case 3: value += (a + b) / 2; break;
            case 4: {
                const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                value += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                break;
            }
            default: break;
            }
            row[x] = char(value & 0xff);
        }
        out += row;
        prior = row;
    }
    return out;
}

// MARK: File

class File {
public:
    explicit File(QByteArray data) : data_(std::move(data)) {
        scan();
        // The last /Root, in a trailer or a cross-reference stream.
        for (qsizetype at = data_.lastIndexOf("/Root"); at >= 0; at = at > 0 ? data_.lastIndexOf("/Root", at - 1) : -1) {
            Lexer lexer(data_, at + 5);
            const Obj ref = lexer.next();
            if (ref.is(Obj::Ref)) {
                const Obj catalog = object(ref.ref);
                if (catalog["Pages"].kind != Obj::Null) {
                    root_ = catalog;
                    break;
                }
            }
        }
        if (!root_.dict)
            for (auto it = offsets_.constBegin(); it != offsets_.constEnd(); ++it) {
                const Obj candidate = object(it.key());
                if (candidate["Type"].isName("Catalog")) {
                    root_ = candidate;
                    break;
                }
            }
    }

    const Obj& root() const { return root_; }

    Obj resolve(const Obj& obj, int depth = 0) {
        if (obj.kind != Obj::Ref || depth > 32) return obj;
        return resolve(object(obj.ref), depth + 1);
    }
    Obj get(const Obj& dict, const char* key) { return resolve(dict[key]); }

    Obj object(int number) {
        if (const auto it = cache_.constFind(number); it != cache_.constEnd()) return *it;
        if (loading_.contains(number)) return {};
        loading_.insert(number);
        Obj result;
        if (const auto it = offsets_.constFind(number); it != offsets_.constEnd()) result = parseAt(*it);
        else if (const auto packed = packed_.constFind(number); packed != packed_.constEnd()) result = fromObjectStream(packed->first, packed->second);
        loading_.remove(number);
        cache_.insert(number, result);
        return result;
    }

    // A stream's data through its filters, up to an image codec's (named in `codec`).
    QByteArray decoded(const Obj& stream, QByteArray* codec = nullptr) {
        if (!stream.is(Obj::Stream)) return {};
        QByteArray data = stream.bytes;
        Obj filters = get(stream, "Filter");
        Obj parms = get(stream, "DecodeParms");
        if (parms.kind == Obj::Null) parms = get(stream, "DP");
        Array filterList = filters.is(Obj::List) ? filters.list() : filters.is(Obj::Name) ? Array{filters} : Array{};
        Array parmList = parms.is(Obj::List) ? parms.list() : Array{parms};
        for (int i = 0; i < filterList.size(); ++i) {
            const QByteArray name = resolve(filterList[i]).bytes;
            const Obj parm = resolve(i < parmList.size() ? parmList[i] : Obj());
            if (name == "FlateDecode" || name == "Fl") data = unpredict(inflate(data), parm);
            else if (name == "LZWDecode" || name == "LZW") data = unpredict(lzw(data, parm["EarlyChange"].integer(1) != 0), parm);
            else if (name == "ASCIIHexDecode" || name == "AHx") data = asciiHex(data);
            else if (name == "ASCII85Decode" || name == "A85") data = ascii85(data);
            else if (name == "RunLengthDecode" || name == "RL") data = runLength(data);
            else {
                if (codec) *codec = name;
                return data;
            }
        }
        return data;
    }

private:
    void scan() {
        for (qsizetype at = data_.indexOf("obj"); at >= 0; at = data_.indexOf("obj", at + 3)) {
            if (at + 3 < data_.size() && isRegular(data_[at + 3])) continue;
            qsizetype p = at - 1;
            if (p < 0 || !isSpace(data_[p])) continue;
            while (p >= 0 && isSpace(data_[p])) --p;
            const qsizetype genEnd = p;
            while (p >= 0 && data_[p] >= '0' && data_[p] <= '9') --p;
            if (p == genEnd || p < 0 || !isSpace(data_[p])) continue;
            while (p >= 0 && isSpace(data_[p])) --p;
            const qsizetype numEnd = p;
            while (p >= 0 && data_[p] >= '0' && data_[p] <= '9') --p;
            if (p == numEnd || (p >= 0 && isRegular(data_[p]))) continue;
            const int number = data_.mid(p + 1, numEnd - p).toInt();
            offsets_.insert(number, p + 1);
        }
        // Objects packed in object streams.
        QList<int> streams;
        for (auto it = offsets_.constBegin(); it != offsets_.constEnd(); ++it)
            if (data_.mid(*it, 400).contains("/ObjStm")) streams.append(it.key());
        for (int number : streams) {
            const Obj stream = object(number);
            if (!stream["Type"].isName("ObjStm")) continue;
            const QByteArray body = decoded(stream);
            const int count = stream["N"].integer();
            Lexer lexer(body);
            for (int i = 0; i < count && i < 100000; ++i) {
                const Obj num = lexer.next(), offset = lexer.next();
                if (!num.is(Obj::Number) || !offset.is(Obj::Number)) break;
                if (!offsets_.contains(num.integer())) packed_.insert(num.integer(), {number, i});
            }
        }
    }

    Obj parseAt(qsizetype offset) {
        Lexer lexer(data_, offset);
        lexer.next();
        lexer.next();
        if (!lexer.next().isKeyword("obj")) return {};
        Obj obj = lexer.next();
        if (!obj.is(Obj::Dictionary)) return obj;
        const qsizetype after = lexer.pos();
        lexer.skipSpace();
        if (data_.mid(lexer.pos(), 6) != "stream") {
            lexer.setPos(after);
            return obj;
        }
        qsizetype start = lexer.pos() + 6;
        if (start < data_.size() && data_[start] == '\r') ++start;
        if (start < data_.size() && data_[start] == '\n') ++start;
        const Obj lengthObj = obj["Length"];
        qsizetype length = -1;
        if (lengthObj.is(Obj::Number)) length = lengthObj.integer(-1);
        else if (lengthObj.is(Obj::Ref)) length = resolve(lengthObj).integer(-1);
        // The length is trusted when "endstream" follows it; otherwise found.
        if (length < 0 || start + length > data_.size() || !data_.mid(start + length, 20).contains("endstream")) {
            const qsizetype end = data_.indexOf("endstream", start);
            length = end < 0 ? data_.size() - start : end - start;
            while (length > 0 && (data_[start + length - 1] == '\n' || data_[start + length - 1] == '\r')) --length;
        }
        obj.kind = Obj::Stream;
        obj.bytes = data_.mid(start, length);
        return obj;
    }

    Obj fromObjectStream(int streamNumber, int index) {
        auto it = streamBodies_.find(streamNumber);
        if (it == streamBodies_.end()) {
            const Obj stream = object(streamNumber);
            it = streamBodies_.insert(streamNumber, {decoded(stream), stream["First"].integer()});
        }
        const QByteArray& body = it->first;
        Lexer header(body);
        qsizetype offset = -1;
        for (int i = 0; i <= index; ++i) {
            header.next();
            offset = header.next().integer(-1);
        }
        if (offset < 0) return {};
        Lexer lexer(body, it->second + offset);
        return lexer.next();
    }

    QByteArray data_;
    QHash<int, qsizetype> offsets_;
    QHash<int, std::pair<int, int>> packed_;
    QHash<int, std::pair<QByteArray, int>> streamBodies_;
    QHash<int, Obj> cache_;
    QSet<int> loading_;
    Obj root_;
};

// MARK: Colors and functions

QColor fromCmyk(double c, double m, double y, double k) {
    const auto channel = [&](double ink) { return std::clamp((1 - ink) * (1 - k), 0.0, 1.0); };
    return QColor::fromRgbF(float(channel(c)), float(channel(m)), float(channel(y)));
}

QColor fromLab(double l, double a, double b) {
    // CIE L*a*b* (D50) to sRGB, near enough for artwork.
    const auto f = [](double t) { return t > 6.0 / 29 ? t * t * t : 3 * (6.0 / 29) * (6.0 / 29) * (t - 4.0 / 29); };
    const double fy = (l + 16) / 116, fx = fy + a / 500, fz = fy - b / 200;
    const double x = 0.9642 * f(fx), y = f(fy), z = 0.8249 * f(fz);
    const double r = 3.1339 * x - 1.6169 * y - 0.4906 * z, g = -0.9788 * x + 1.9161 * y + 0.0335 * z, bl = 0.0719 * x - 0.2290 * y + 1.4052 * z;
    const auto gamma = [](double v) { v = std::clamp(v, 0.0, 1.0); return v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055; };
    return QColor::fromRgbF(float(gamma(r)), float(gamma(g)), float(gamma(bl)));
}

class Colors {
public:
    explicit Colors(File& file) : file_(file) {}

    // A color space by name or array, named ones looked up in the resources.
    Obj space(const Obj& value, const Obj& resources) {
        Obj resolved = file_.resolve(value);
        if (resolved.is(Obj::Name) && !isDevice(resolved.bytes)) {
            const Obj named = file_.resolve(file_.get(resources, "ColorSpace")[resolved.bytes.constData()]);
            if (named.kind != Obj::Null) return named;
        }
        return resolved;
    }

    int components(const Obj& space, int depth = 0) {
        const QByteArray family = familyOf(space);
        if (family == "DeviceGray" || family == "G" || family == "CalGray" || family == "Separation" || family == "Indexed" || family == "I") return 1;
        if (family == "DeviceCMYK" || family == "CMYK") return 4;
        if (family == "ICCBased") return std::clamp(file_.resolve(space.list().value(1))["N"].integer(3), 1, 4);
        if (family == "DeviceN") return int(file_.resolve(space.list().value(1)).list().size());
        if (family == "Pattern" && depth < 4 && space.list().size() > 1) return components(file_.resolve(space.list()[1]), depth + 1);
        return 3;
    }

    QColor color(const Obj& space, const QList<double>& values, int depth = 0) {
        const QByteArray family = familyOf(space);
        const auto v = [&](int i) { return i < values.size() ? values[i] : 0.0; };
        if (depth > 6) return Qt::black;
        if (family == "DeviceGray" || family == "G" || family == "CalGray") return QColor::fromRgbF(float(v(0)), float(v(0)), float(v(0)));
        if (family == "DeviceCMYK" || family == "CMYK") return fromCmyk(v(0), v(1), v(2), v(3));
        if (family == "Lab") return fromLab(v(0), v(1), v(2));
        if (family == "ICCBased") {
            const int n = components(space);
            return n == 1 ? QColor::fromRgbF(float(v(0)), float(v(0)), float(v(0))) : n == 4 ? fromCmyk(v(0), v(1), v(2), v(3))
                                                                               : QColor::fromRgbF(float(v(0)), float(v(1)), float(v(2)));
        }
        if (family == "Separation" || family == "DeviceN") {
            const Array& parts = space.list();
            const Obj alternate = file_.resolve(parts.value(2));
            const QList<double> out = evaluate(file_.resolve(parts.value(3)), values);
            if (!out.isEmpty()) return color(alternate, out, depth + 1);
            // A tint with no readable transform: as gray ink.
            const double tint = v(0);
            return QColor::fromRgbF(float(1 - tint), float(1 - tint), float(1 - tint));
        }
        if (family == "Indexed" || family == "I") {
            const Array& parts = space.list();
            const Obj base = file_.resolve(parts.value(1));
            const int high = file_.resolve(parts.value(2)).integer();
            const Obj lookupObj = file_.resolve(parts.value(3));
            const QByteArray lookup = lookupObj.is(Obj::Stream) ? file_.decoded(lookupObj) : lookupObj.bytes;
            const int n = components(base);
            const int index = std::clamp(int(v(0)), 0, std::max(0, high));
            QList<double> comps;
            for (int i = 0; i < n; ++i) comps.append(index * n + i < lookup.size() ? uchar(lookup[index * n + i]) / 255.0 : 0);
            return color(base, comps, depth + 1);
        }
        if (values.size() == 1) return QColor::fromRgbF(float(v(0)), float(v(0)), float(v(0)));
        if (values.size() == 4) return fromCmyk(v(0), v(1), v(2), v(3));
        return QColor::fromRgbF(float(std::clamp(v(0), 0.0, 1.0)), float(std::clamp(v(1), 0.0, 1.0)), float(std::clamp(v(2), 0.0, 1.0)));
    }

    // A PDF function's outputs at `in`; empty for one it can't run (PostScript calculators).
    QList<double> evaluate(const Obj& function, const QList<double>& in, int depth = 0) {
        if (depth > 8) return {};
        if (function.is(Obj::List)) {
            QList<double> out;
            for (const Obj& part : function.list()) {
                const QList<double> one = evaluate(file_.resolve(part), in, depth + 1);
                if (one.isEmpty()) return {};
                out += one;
            }
            return out;
        }
        const int type = function["FunctionType"].integer(-1);
        const Array domain = file_.get(function, "Domain").list();
        double x = in.value(0);
        if (domain.size() >= 2) x = std::clamp(x, file_.resolve(domain[0]).num(0), file_.resolve(domain[1]).num(1));
        QList<double> out;
        if (type == 2) {
            const Array c0 = file_.get(function, "C0").list(), c1 = file_.get(function, "C1").list();
            const double n = file_.get(function, "N").num(1);
            const int count = std::max<int>(1, int(std::max(c0.size(), c1.size())));
            for (int i = 0; i < count; ++i) {
                const double a = i < c0.size() ? file_.resolve(c0[i]).num(0) : 0, b = i < c1.size() ? file_.resolve(c1[i]).num(1) : 1;
                out.append(a + std::pow(std::max(0.0, x), n) * (b - a));
            }
        } else if (type == 3) {
            const Array functions = file_.get(function, "Functions").list();
            const Array bounds = file_.get(function, "Bounds").list();
            const Array encode = file_.get(function, "Encode").list();
            if (functions.isEmpty()) return {};
            const double d0 = domain.size() >= 2 ? file_.resolve(domain[0]).num(0) : 0, d1 = domain.size() >= 2 ? file_.resolve(domain[1]).num(1) : 1;
            int k = 0;
            while (k < bounds.size() && x >= file_.resolve(bounds[k]).num()) ++k;
            k = std::min<int>(k, int(functions.size()) - 1);
            const double lo = k == 0 ? d0 : file_.resolve(bounds[k - 1]).num(), hi = k < bounds.size() ? file_.resolve(bounds[k]).num() : d1;
            const double e0 = 2 * k < encode.size() ? file_.resolve(encode[2 * k]).num(0) : 0;
            const double e1 = 2 * k + 1 < encode.size() ? file_.resolve(encode[2 * k + 1]).num(1) : 1;
            const double t = hi > lo ? e0 + (x - lo) / (hi - lo) * (e1 - e0) : e0;
            return evaluate(file_.resolve(functions[k]), {t}, depth + 1);
        } else if (type == 0 && function.is(Obj::Stream)) {
            const Array size = file_.get(function, "Size").list();
            const int samples = size.isEmpty() ? 0 : file_.resolve(size[0]).integer();
            const int bits = file_.get(function, "BitsPerSample").integer(8);
            const Array range = file_.get(function, "Range").list();
            const int outputs = int(range.size() / 2);
            if (samples < 1 || outputs < 1 || (bits != 8 && bits != 16)) return {};
            const QByteArray data = file_.decoded(function);
            const double d0 = domain.size() >= 2 ? file_.resolve(domain[0]).num(0) : 0, d1 = domain.size() >= 2 ? file_.resolve(domain[1]).num(1) : 1;
            const double position = d1 > d0 ? (x - d0) / (d1 - d0) * (samples - 1) : 0;
            const int i0 = std::clamp(int(std::floor(position)), 0, samples - 1), i1 = std::min(samples - 1, i0 + 1);
            const double f = position - i0;
            const auto sample = [&](int index, int output) {
                const qsizetype at = (qsizetype(index) * outputs + output) * (bits / 8);
                if (at + bits / 8 > data.size()) return 0.0;
                const double raw = bits == 8 ? uchar(data[at]) / 255.0 : ((uchar(data[at]) << 8) | uchar(data[at + 1])) / 65535.0;
                const double r0 = file_.resolve(range[2 * output]).num(0), r1 = file_.resolve(range[2 * output + 1]).num(1);
                return r0 + raw * (r1 - r0);
            };
            for (int o = 0; o < outputs; ++o) out.append(sample(i0, o) * (1 - f) + sample(i1, o) * f);
        }
        return out;
    }

private:
    static bool isDevice(const QByteArray& name) {
        return name == "DeviceRGB" || name == "DeviceGray" || name == "DeviceCMYK" || name == "Pattern" || name == "RGB" || name == "G" ||
               name == "CMYK" || name == "I";
    }
    QByteArray familyOf(const Obj& space) {
        if (space.is(Obj::Name)) return space.bytes;
        if (space.is(Obj::List) && !space.list().isEmpty()) return file_.resolve(space.list().first()).bytes;
        return "DeviceRGB";
    }
    File& file_;
};

// MARK: Pages

struct GraphicsState {
    QTransform ctm;
    Obj fillSpace, strokeSpace;
    QColor fill = Qt::black, stroke = Qt::black;
    Obj fillPattern, strokePattern; // Pattern dictionaries while painting with one.
    double lineWidth = 1;
    Qt::PenCapStyle cap = Qt::FlatCap;
    Qt::PenJoinStyle join = Qt::MiterJoin;
    double miter = 10;
    QList<double> dash;
    double fillAlpha = 1, strokeAlpha = 1;
    std::optional<QPainterPath> clip; // Document pixels.
};

struct Pending {
    QPainterPath path; // Document pixels.
    Qt::FillRule rule = Qt::WindingFill;
    VectorStyle style;
    std::optional<QPainterPath> clip;
    QUuid parent;
    QRectF reach; // Where it paints, strokes included.
};

class Importer {
public:
    Importer(File& file, PdfImport::Result& result) : file_(file), colors_(file), result_(result) {}

    void run(const QString& name, const PdfImport::PageRenderer& pageImage) {
        QList<Obj> pages;
        collectPages(file_.get(file_.root(), "Pages"), Obj(), Obj(), Obj(), pages, 0);
        if (pages.isEmpty()) {
            result_.error = QStringLiteral("The file has no pages.");
            return;
        }
        hiddenGroups_ = hiddenOptionalContent();
        // Pages side by side, each an artboard.
        Document& doc = result_.document;
        doc.resolution = 72;
        const double gap = pages.size() > 1 ? 40 : 0;
        QList<QRectF> boxes;
        double x = 0, height = 0;
        for (const Obj& page : pages) {
            const QSizeF shown = shownSize(page);
            boxes.append(QRectF(x, 0, shown.width(), shown.height()));
            x += shown.width() + gap;
            height = std::max(height, shown.height());
        }
        doc.width = std::clamp(int(std::ceil(x - gap)), 1, DocumentLimits::maxSide);
        doc.height = std::clamp(int(std::ceil(height)), 1, DocumentLimits::maxSide);
        for (int i = 0; i < pages.size(); ++i) {
            if (boxes[i].right() > DocumentLimits::maxSide) {
                result_.skipped << QStringLiteral("Pages past %1 left out (the canvas is at its widest)").arg(i);
                break;
            }
            runPage(pages[i], i, boxes[i], pages.size() == 1 ? name : QStringLiteral("Page %1").arg(i + 1), pageImage);
            ++result_.pages;
        }
        if (!doc.layers.isEmpty()) doc.activeLayerID = doc.layers.last().id;
    }

private:
    void collectPages(const Obj& node, Obj resources, Obj mediaBox, Obj cropBox, QList<Obj>& pages, int depth) {
        if (depth > 32 || pages.size() > 2000 || !node.dict) return;
        if (node["Resources"].kind != Obj::Null) resources = file_.get(node, "Resources");
        if (node["MediaBox"].kind != Obj::Null) mediaBox = file_.get(node, "MediaBox");
        if (node["CropBox"].kind != Obj::Null) cropBox = file_.get(node, "CropBox");
        if (node["Type"].isName("Page") || (node["Kids"].kind == Obj::Null && node["Contents"].kind != Obj::Null)) {
            Obj page = node;
            page.dict = std::make_shared<Dict>(*node.dict);
            page.dict->insert("Resources", resources);
            page.dict->insert("MediaBox", mediaBox);
            page.dict->insert("CropBox", cropBox);
            pages.append(page);
            return;
        }
        for (const Obj& kid : file_.get(node, "Kids").list()) collectPages(file_.resolve(kid), resources, mediaBox, cropBox, pages, depth + 1);
    }

    QRectF pageBox(const Obj& page) {
        const auto box = [&](const Obj& value) -> QRectF {
            const Array numbers = file_.resolve(value).list();
            if (numbers.size() < 4) return {};
            const double x0 = file_.resolve(numbers[0]).num(), y0 = file_.resolve(numbers[1]).num();
            const double x1 = file_.resolve(numbers[2]).num(), y1 = file_.resolve(numbers[3]).num();
            return QRectF(QPointF(std::min(x0, x1), std::min(y0, y1)), QPointF(std::max(x0, x1), std::max(y0, y1)));
        };
        QRectF result = box(page["CropBox"]);
        const QRectF media = box(page["MediaBox"]);
        if (result.isEmpty()) result = media;
        else if (!media.isEmpty()) result = result.intersected(media);
        if (result.width() < 1 || result.height() < 1) result = QRectF(0, 0, 612, 792);
        return result;
    }
    int rotation(const Obj& page) { return ((file_.get(page, "Rotate").integer() % 360) + 360) % 360 / 90 * 90; }
    QSizeF shownSize(const Obj& page) {
        const QRectF box = pageBox(page);
        return rotation(page) % 180 ? QSizeF(box.height(), box.width()) : box.size();
    }

    QSet<QByteArray> hiddenOptionalContent() {
        QSet<QByteArray> hidden;
        const Obj off = file_.get(file_.get(file_.get(file_.root(), "OCProperties"), "D"), "OFF");
        for (const Obj& item : off.list())
            if (item.is(Obj::Ref)) hidden.insert(QByteArray::number(item.ref));
        return hidden;
    }

    void runPage(const Obj& page, int index, const QRectF& frame, const QString& name, const PdfImport::PageRenderer& pageImage) {
        const QRectF box = pageBox(page);
        // PDF space (y up) to the document: the box's top left at the frame's, turned as the page says.
        QTransform base = QTransform::fromTranslate(-box.left(), -box.bottom()) * QTransform::fromScale(1, -1);
        const double w = box.width(), h = box.height();
        switch (rotation(page)) {
        case 90: base = base * QTransform(0, 1, -1, 0, h, 0); break;
        case 180: base = base * QTransform(-1, 0, 0, -1, w, h); break;
        case 270: base = base * QTransform(0, -1, 1, 0, 0, w); break;
        default: break;
        }
        base = base * QTransform::fromTranslate(frame.left(), frame.top());
        toDocument_ = base;
        pageRect_ = frame;
        Layer board;
        board.id = QUuid::createUuid();
        board.name = name;
        board.isGroup = true;
        board.transform.size = QSizeF(result_.document.width, result_.document.height);
        setArtboard(board, Artboard{frame});
        result_.document.layers.append(board);
        const int boardIndex = int(result_.document.layers.size()) - 1;
        folders_ = {board.id};
        hasText_ = false;
        GraphicsState state;
        state.fillSpace.kind = state.strokeSpace.kind = Obj::Name;
        state.fillSpace.bytes = state.strokeSpace.bytes = "DeviceGray";
        state.clip = QPainterPath();
        state.clip->addRect(frame);
        QByteArray content;
        const Obj contents = file_.get(page, "Contents");
        if (contents.is(Obj::List))
            for (const Obj& part : contents.list()) content += file_.decoded(file_.resolve(part)) + '\n';
        else content = file_.decoded(contents);
        execute(content, file_.resolve(page["Resources"]), state, 0);
        flush();
        if (hasText_) {
            QImage pixels;
            if (pageImage) pixels = pageImage(index, (frame.size() * 2).toSize());
            if (!pixels.isNull()) {
                Layer layer;
                layer.id = QUuid::createUuid();
                layer.name = QStringLiteral("%1 as pixels").arg(name);
                layer.visible = false;
                layer.parentID = board.id;
                layer.image = pixels.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                layer.transform.origin = frame.topLeft();
                layer.transform.size = frame.size();
                result_.document.layers.insert(boardIndex + 1, layer);
                noteOnce(QStringLiteral("Text isn’t read as paths yet: each page with text has a hidden pixel copy under its paths"));
            } else noteOnce(QStringLiteral("Text was left out (it isn’t read as paths yet)"));
        }
    }

    void noteOnce(const QString& note) {
        if (!result_.skipped.contains(note)) result_.skipped << note;
    }

    // MARK: Content

    void execute(const QByteArray& content, const Obj& resources, GraphicsState& state, int depth) {
        if (depth > 12) return;
        Lexer lexer(content);
        QList<Obj> operands;
        QList<GraphicsState> stack;
        QPainterPath path;
        QPointF current;
        bool clipNext = false;
        Qt::FillRule clipRule = Qt::WindingFill;
        int markedDepth = 0;
        QList<int> markedFolders; // For each open marked-content section: 1 when it opened a folder.
        int count = 0;
        const auto num = [&](int i) { return i < operands.size() ? operands[i].num() : 0.0; };
        const auto numbers = [&]() {
            QList<double> values;
            for (const Obj& o : operands)
                if (o.is(Obj::Number)) values.append(o.number);
            return values;
        };
        while (!lexer.atEnd() && ++count < 5'000'000) {
            const Obj token = lexer.next();
            if (token.kind != Obj::Keyword) {
                operands.append(token);
                if (operands.size() > 64) operands.removeFirst();
                continue;
            }
            const QByteArray& op = token.bytes;
            if (op.isEmpty()) break;
            if (op == "q") {
                if (stack.size() < 64) stack.append(state);
            } else if (op == "Q") {
                if (!stack.isEmpty()) state = stack.takeLast();
            } else if (op == "cm" && operands.size() >= 6) {
                state.ctm = QTransform(num(0), num(1), num(2), num(3), num(4), num(5)) * state.ctm;
            } else if (op == "w") {
                state.lineWidth = std::max(0.0, num(0));
            } else if (op == "J") {
                const int cap = int(num(0));
                state.cap = cap == 1 ? Qt::RoundCap : cap == 2 ? Qt::SquareCap : Qt::FlatCap;
            } else if (op == "j") {
                const int join = int(num(0));
                state.join = join == 1 ? Qt::RoundJoin : join == 2 ? Qt::BevelJoin : Qt::MiterJoin;
            } else if (op == "M") {
                state.miter = std::max(1.0, num(0));
            } else if (op == "d" && !operands.isEmpty()) {
                state.dash.clear();
                for (const Obj& o : file_.resolve(operands.first()).list()) state.dash.append(std::max(0.0, file_.resolve(o).num()));
            } else if (op == "gs" && !operands.isEmpty()) {
                applyExtGState(file_.resolve(file_.get(resources, "ExtGState")[operands.last().bytes.constData()]), state);
            } else if (op == "m" && operands.size() >= 2) {
                current = QPointF(num(0), num(1));
                path.moveTo(current);
            } else if (op == "l" && operands.size() >= 2) {
                current = QPointF(num(0), num(1));
                if (path.elementCount() == 0) path.moveTo(current);
                else path.lineTo(current);
            } else if (op == "c" && operands.size() >= 6) {
                if (path.elementCount() == 0) path.moveTo(current);
                path.cubicTo(QPointF(num(0), num(1)), QPointF(num(2), num(3)), QPointF(num(4), num(5)));
                current = QPointF(num(4), num(5));
            } else if (op == "v" && operands.size() >= 4) {
                if (path.elementCount() == 0) path.moveTo(current);
                path.cubicTo(current, QPointF(num(0), num(1)), QPointF(num(2), num(3)));
                current = QPointF(num(2), num(3));
            } else if (op == "y" && operands.size() >= 4) {
                if (path.elementCount() == 0) path.moveTo(current);
                path.cubicTo(QPointF(num(0), num(1)), QPointF(num(2), num(3)), QPointF(num(2), num(3)));
                current = QPointF(num(2), num(3));
            } else if (op == "h") {
                path.closeSubpath();
            } else if (op == "re" && operands.size() >= 4) {
                path.addRect(QRectF(num(0), num(1), num(2), num(3)));
                current = QPointF(num(0), num(1));
            } else if (op == "W" || op == "W*") {
                clipNext = true;
                clipRule = op == "W*" ? Qt::OddEvenFill : Qt::WindingFill;
            } else if (op == "n" || op == "f" || op == "F" || op == "f*" || op == "S" || op == "s" || op == "B" || op == "B*" || op == "b" || op == "b*") {
                if (op == "s" || op == "b" || op == "b*") path.closeSubpath();
                const bool fill = op != "n" && op != "S" && op != "s";
                const bool strokeIt = op == "S" || op == "s" || op == "B" || op == "B*" || op == "b" || op == "b*";
                const Qt::FillRule rule = op.endsWith('*') ? Qt::OddEvenFill : Qt::WindingFill;
                if ((fill || strokeIt) && !path.isEmpty()) paintPath(path, rule, fill, strokeIt, state, resources);
                if (clipNext) {
                    QPainterPath clip = (state.ctm * toDocument_).map(path);
                    clip.setFillRule(clipRule);
                    state.clip = state.clip ? state.clip->intersected(clip) : clip;
                    clipNext = false;
                }
                path = QPainterPath();
            } else if (op == "CS" && !operands.isEmpty()) {
                state.strokeSpace = colors_.space(operands.last(), resources);
                state.strokePattern = Obj();
                state.stroke = colors_.color(state.strokeSpace, QList<double>(colors_.components(state.strokeSpace), 0.0));
            } else if (op == "cs" && !operands.isEmpty()) {
                state.fillSpace = colors_.space(operands.last(), resources);
                state.fillPattern = Obj();
                state.fill = colors_.color(state.fillSpace, QList<double>(colors_.components(state.fillSpace), 0.0));
            } else if (op == "SC" || op == "SCN" || op == "sc" || op == "scn") {
                const bool fillSide = op == "sc" || op == "scn";
                Obj& space = fillSide ? state.fillSpace : state.strokeSpace;
                Obj& pattern = fillSide ? state.fillPattern : state.strokePattern;
                QColor& color = fillSide ? state.fill : state.stroke;
                if (!operands.isEmpty() && operands.last().is(Obj::Name)) {
                    pattern = file_.resolve(file_.get(resources, "Pattern")[operands.last().bytes.constData()]);
                    if (operands.size() > 1) color = colors_.color(file_.resolve(space.list().value(1)), numbers());
                } else {
                    pattern = Obj();
                    color = colors_.color(space, numbers());
                }
            } else if (op == "g" || op == "G" || op == "rg" || op == "RG" || op == "k" || op == "K") {
                const bool fillSide = op == "g" || op == "rg" || op == "k";
                Obj space;
                space.kind = Obj::Name;
                space.bytes = op.toLower() == "g" ? "DeviceGray" : op.toLower() == "rg" ? "DeviceRGB" : "DeviceCMYK";
                (fillSide ? state.fillSpace : state.strokeSpace) = space;
                (fillSide ? state.fillPattern : state.strokePattern) = Obj();
                (fillSide ? state.fill : state.stroke) = colors_.color(space, numbers());
            } else if (op == "sh" && !operands.isEmpty()) {
                const Obj shading = file_.resolve(file_.get(resources, "Shading")[operands.last().bytes.constData()]);
                QPainterPath area;
                if (state.clip) area = *state.clip;
                else area.addRect(pageRect_);
                paintShading(area, shading, state.ctm, state);
            } else if (op == "Do" && !operands.isEmpty()) {
                const Obj xobject = file_.resolve(file_.get(resources, "XObject")[operands.last().bytes.constData()]);
                const QByteArray subtype = xobject["Subtype"].bytes;
                if (subtype == "Form") {
                    GraphicsState inner = state;
                    const Array m = file_.get(xobject, "Matrix").list();
                    if (m.size() >= 6)
                        inner.ctm = QTransform(file_.resolve(m[0]).num(1), file_.resolve(m[1]).num(), file_.resolve(m[2]).num(),
                                               file_.resolve(m[3]).num(1), file_.resolve(m[4]).num(), file_.resolve(m[5]).num()) * inner.ctm;
                    const Obj formResources = xobject["Resources"].kind != Obj::Null ? file_.get(xobject, "Resources") : resources;
                    const int before = int(folders_.size());
                    if (xobject["OC"].kind != Obj::Null) openOptionalContent(file_.get(xobject, "OC"));
                    execute(file_.decoded(xobject), formResources, inner, depth + 1);
                    while (folders_.size() > before) closeFolder();
                } else if (subtype == "Image") {
                    placeImage(xobject, resources, state, {});
                }
            } else if (op == "BI") {
                // An inline image: its abbreviated dictionary, then its data.
                Obj image;
                image.kind = Obj::Stream;
                image.dict = std::make_shared<Dict>();
                while (!lexer.atEnd()) {
                    const Obj key = lexer.next();
                    if (key.isKeyword("ID") || (key.kind == Obj::Keyword && key.bytes.isEmpty())) break;
                    const Obj value = lexer.next();
                    static const QHash<QByteArray, QByteArray> longNames{
                        {"W", "Width"}, {"H", "Height"}, {"BPC", "BitsPerComponent"}, {"CS", "ColorSpace"}, {"F", "Filter"},
                        {"DP", "DecodeParms"}, {"IM", "ImageMask"}, {"D", "Decode"}, {"I", "Interpolate"}};
                    image.dict->insert(longNames.value(key.bytes, key.bytes), value);
                }
                image.bytes = lexer.inlineImageData();
                placeImage(image, resources, state, {});
            } else if (op == "BDC" || op == "BMC") {
                bool opened = false;
                if (op == "BDC" && operands.size() >= 2 && operands[operands.size() - 2].isName("OC")) {
                    Obj properties = operands.last();
                    if (properties.is(Obj::Name)) properties = file_.resolve(file_.get(resources, "Properties")[properties.bytes.constData()]);
                    else properties = file_.resolve(properties);
                    opened = openOptionalContent(properties, operands.last().is(Obj::Name) ? file_.get(resources, "Properties")[operands.last().bytes.constData()] : Obj());
                }
                markedFolders.append(opened ? 1 : 0);
                ++markedDepth;
            } else if (op == "EMC") {
                if (!markedFolders.isEmpty() && markedFolders.takeLast()) closeFolder();
                markedDepth = std::max(0, markedDepth - 1);
            } else if (op == "Tj" || op == "TJ" || op == "'" || op == "\"") {
                hasText_ = true;
            }
            operands.clear();
        }
        while (!markedFolders.isEmpty())
            if (markedFolders.takeLast()) closeFolder();
    }

    void applyExtGState(const Obj& gs, GraphicsState& state) {
        if (!gs.dict) return;
        if (gs["LW"].is(Obj::Number)) state.lineWidth = std::max(0.0, gs["LW"].number);
        if (gs["LC"].is(Obj::Number)) {
            const int cap = gs["LC"].integer();
            state.cap = cap == 1 ? Qt::RoundCap : cap == 2 ? Qt::SquareCap : Qt::FlatCap;
        }
        if (gs["LJ"].is(Obj::Number)) {
            const int join = gs["LJ"].integer();
            state.join = join == 1 ? Qt::RoundJoin : join == 2 ? Qt::BevelJoin : Qt::MiterJoin;
        }
        if (gs["ML"].is(Obj::Number)) state.miter = std::max(1.0, gs["ML"].number);
        if (gs["CA"].is(Obj::Number)) state.strokeAlpha = std::clamp(gs["CA"].number, 0.0, 1.0);
        if (gs["ca"].is(Obj::Number)) state.fillAlpha = std::clamp(gs["ca"].number, 0.0, 1.0);
        const Obj blend = file_.resolve(gs["BM"]);
        const QByteArray mode = blend.is(Obj::List) && !blend.list().isEmpty() ? file_.resolve(blend.list().first()).bytes : blend.bytes;
        if (!mode.isEmpty() && mode != "Normal" && mode != "Compatible") noteOnce(QStringLiteral("Blend modes on paths came in as Normal"));
        const Obj mask = file_.resolve(gs["SMask"]);
        if (mask.dict && !mask.isName("None")) noteOnce(QStringLiteral("Soft masks (transparency masks) were left out"));
    }

    // An optional content group (an Illustrator layer) as a folder; false when it isn't one.
    bool openOptionalContent(const Obj& group, const Obj& reference = {}) {
        const Obj resolved = file_.resolve(group);
        if (!resolved.dict) return false;
        QByteArray name = file_.get(resolved, "Name").bytes;
        if (resolved["Type"].isName("OCMD")) {
            const Obj ocgs = file_.get(resolved, "OCGs");
            const Obj first = ocgs.is(Obj::List) && !ocgs.list().isEmpty() ? file_.resolve(ocgs.list().first()) : ocgs;
            name = file_.get(first, "Name").bytes;
        }
        flush();
        Layer folder;
        folder.id = QUuid::createUuid();
        folder.name = name.isEmpty() ? QStringLiteral("Layer") : decodeText(name);
        folder.isGroup = true;
        folder.parentID = folders_.last();
        folder.transform.size = QSizeF(result_.document.width, result_.document.height);
        const Obj ref = reference.is(Obj::Ref) ? reference : group;
        if (ref.is(Obj::Ref) && hiddenGroups_.contains(QByteArray::number(ref.ref))) folder.visible = false;
        if (result_.document.layers.size() >= DocumentLimits::maxLayers - 16 || folders_.size() >= DocumentLimits::maxGroupDepth - 1) return false;
        result_.document.layers.append(folder);
        folders_.append(folder.id);
        return true;
    }

    void closeFolder() {
        flush();
        if (folders_.size() > 1) folders_.removeLast();
    }

    static QString decodeText(const QByteArray& bytes) {
        if (bytes.startsWith("\xfe\xff")) {
            QString text;
            for (qsizetype i = 2; i + 1 < bytes.size(); i += 2) text += QChar(ushort((uchar(bytes[i]) << 8) | uchar(bytes[i + 1])));
            return text;
        }
        QString text = QString::fromUtf8(bytes);
        return text.contains(QChar::ReplacementCharacter) ? QString::fromLatin1(bytes) : text;
    }

    // MARK: Painting

    double scaleOf(const QTransform& map) const { return std::sqrt(std::abs(map.determinant())); }

    void paintPath(const QPainterPath& userPath, Qt::FillRule rule, bool fill, bool strokeIt, const GraphicsState& state, const Obj& resources) {
        Q_UNUSED(resources);
        const QTransform map = state.ctm * toDocument_;
        QPainterPath path = map.map(userPath);
        path.setFillRule(rule);
        VectorStyle style;
        if (fill) {
            if (state.fillPattern.dict) {
                if (state.fillPattern["PatternType"].integer() == 2) {
                    // A shading pattern: in the page's default space, through its own matrix.
                    const Array m = file_.get(state.fillPattern, "Matrix").list();
                    QTransform patternMatrix;
                    if (m.size() >= 6)
                        patternMatrix = QTransform(file_.resolve(m[0]).num(1), file_.resolve(m[1]).num(), file_.resolve(m[2]).num(),
                                                   file_.resolve(m[3]).num(1), file_.resolve(m[4]).num(), file_.resolve(m[5]).num());
                    if (auto paint = shadingPaint(file_.get(state.fillPattern, "Shading"), patternMatrix * toDocument_, path.boundingRect())) {
                        paint->opacity = state.fillAlpha;
                        style.fills.append(*paint);
                    }
                } else {
                    noteOnce(QStringLiteral("Tiling patterns came in as their base color"));
                    style.fills.append(VectorPaint::solid(state.fill));
                }
            } else {
                VectorPaint paint = VectorPaint::solid(state.fill);
                paint.opacity = state.fillAlpha;
                style.fills.append(paint);
            }
        }
        if (strokeIt) {
            VectorStroke stroke;
            stroke.paint = VectorPaint::solid(state.stroke);
            stroke.paint.opacity = state.strokeAlpha;
            const double scale = scaleOf(map);
            stroke.width = state.lineWidth > 0 ? state.lineWidth * scale : 0.5;
            stroke.cap = state.cap;
            stroke.join = state.join;
            stroke.miterLimit = state.miter;
            if (state.lineWidth > 0 && !state.dash.isEmpty() && std::any_of(state.dash.begin(), state.dash.end(), [](double d) { return d > 0; }))
                for (double d : state.dash) stroke.dashes.append(d / state.lineWidth);
            if (state.strokePattern.dict) noteOnce(QStringLiteral("Pattern strokes came in as their base color"));
            style.strokes.append(stroke);
        }
        if (style.fills.isEmpty() && style.strokes.isEmpty()) return;
        add(path, rule, style, state.clip);
    }

    void paintShading(const QPainterPath& area, const Obj& shading, const QTransform& ctm, const GraphicsState& state) {
        auto paint = shadingPaint(shading, ctm * toDocument_, area.boundingRect());
        if (!paint) return;
        paint->opacity = state.fillAlpha;
        VectorStyle style;
        style.fills.append(*paint);
        add(area, area.fillRule(), style, std::nullopt);
    }

    // An axial or radial shading as a gradient over `box` (document pixels); `map` takes the shading's space there.
    std::optional<VectorPaint> shadingPaint(const Obj& shadingValue, const QTransform& map, const QRectF& box) {
        const Obj shading = file_.resolve(shadingValue);
        const int type = shading["ShadingType"].integer();
        if ((type != 2 && type != 3) || box.width() <= 0 || box.height() <= 0) {
            if (shading.dict) noteOnce(QStringLiteral("Mesh and function shadings came in as a flat color"));
            if (!shading.dict) return std::nullopt;
            const Obj space = colors_.space(shading["ColorSpace"], Obj());
            const QList<double> mid = colors_.evaluate(file_.get(shading, "Function"), {0.5});
            return VectorPaint::solid(mid.isEmpty() ? QColor(Qt::gray) : colors_.color(space, mid));
        }
        const Obj space = colors_.space(shading["ColorSpace"], Obj());
        const Obj function = file_.get(shading, "Function");
        const Array coords = file_.get(shading, "Coords").list();
        const Array domainList = file_.get(shading, "Domain").list();
        const double t0 = domainList.size() >= 2 ? file_.resolve(domainList[0]).num(0) : 0, t1 = domainList.size() >= 2 ? file_.resolve(domainList[1]).num(1) : 1;
        const auto c = [&](int i) { return i < coords.size() ? file_.resolve(coords[i]).num() : 0.0; };
        VectorPaint paint;
        paint.kind = type == 2 ? PaintKind::Linear : PaintKind::Radial;
        const auto fraction = [&](QPointF p) { return QPointF((p.x() - box.left()) / box.width(), (p.y() - box.top()) / box.height()); };
        double inner = 0;
        if (type == 2) {
            paint.from = fraction(map.map(QPointF(c(0), c(1))));
            paint.to = fraction(map.map(QPointF(c(2), c(3))));
        } else {
            const QPointF center = map.map(QPointF(c(3), c(4)));
            const double radius = c(5) * scaleOf(map);
            inner = c(5) > 0 ? std::clamp(c(2) / c(5), 0.0, 0.99) : 0;
            paint.from = fraction(center);
            paint.to = fraction(center + QPointF(radius, 0));
        }
        // Stops: the function sampled across its domain (exactly at a stitching function's bounds).
        QList<double> at{0, 1};
        if (function["FunctionType"].integer() == 3) {
            for (const Obj& bound : file_.get(function, "Bounds").list()) {
                const double b = file_.resolve(bound).num();
                if (t1 > t0) at.append((b - t0) / (t1 - t0));
            }
        }
        if (!(function["FunctionType"].integer() == 2 && file_.get(function, "N").num(1) == 1) || function.is(Obj::List))
            for (int i = 1; i < 16; ++i) at.append(i / 16.0);
        std::sort(at.begin(), at.end());
        at.erase(std::unique(at.begin(), at.end(), [](double a, double b) { return std::abs(a - b) < 1e-4; }), at.end());
        for (double f : at) {
            const QList<double> values = colors_.evaluate(function, {t0 + f * (t1 - t0)});
            if (values.isEmpty()) return VectorPaint::solid(Qt::gray);
            paint.stops.append({inner + f * (1 - inner), colors_.color(space, values)});
        }
        paint.color = paint.stops.first().second;
        return paint;
    }

    void add(const QPainterPath& path, Qt::FillRule rule, const VectorStyle& style, const std::optional<QPainterPath>& clip) {
        double reachOut = 0;
        for (const VectorStroke& s : style.strokes) reachOut = std::max(reachOut, s.width);
        const QRectF reach = path.boundingRect().adjusted(-reachOut, -reachOut, reachOut, reachOut);
        // Clipped by the page (or a clip that covers it all): no mask needed.
        std::optional<QPainterPath> mask = clip;
        if (mask && mask->contains(reach)) mask.reset();
        if (mask && !mask->intersects(reach)) return;
        // Consecutive paths painted alike and apart from each other go into one layer.
        if (pending_ && pending_->style == style && pending_->rule == rule && pending_->parent == folders_.last() &&
            pending_->clip == mask && !pending_->reach.intersects(reach) && allOpaque(style) && pending_->path.elementCount() < 20000) {
            pending_->path.addPath(path);
            pending_->reach |= reach;
            return;
        }
        flush();
        pending_ = Pending{path, rule, style, mask, folders_.last(), reach};
    }

    static bool allOpaque(const VectorStyle& style) {
        for (const VectorPaint& p : style.fills)
            if (p.opacity < 1) return false;
        for (const VectorStroke& s : style.strokes)
            if (s.paint.opacity < 1) return false;
        return true;
    }

    void flush() {
        if (!pending_) return;
        const Pending pending = *std::exchange(pending_, std::nullopt);
        if (result_.document.layers.size() >= DocumentLimits::maxLayers - 16) {
            noteOnce(QStringLiteral("Paths past %1 layers were left out").arg(DocumentLimits::maxLayers - 16));
            return;
        }
        VectorPath path = VectorPath::fromPainterPath(pending.path);
        path.fillRule = pending.rule;
        if (path.isEmpty()) return;
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.name = QStringLiteral("Path %1").arg(++pathNumber_);
        layer.parentID = pending.parent;
        if (!placeVector(layer, path, pending.style)) return;
        if (pending.clip) setVectorMask(layer, VectorPath::fromPainterPath(*pending.clip));
        result_.document.layers.append(layer);
        ++result_.paths;
    }

    // An image XObject (or inline image) as a pixel layer placed by the CTM.
    void placeImage(const Obj& image, const Obj& resources, const GraphicsState& state, const Obj&) {
        flush();
        const QImage pixels = decodeImage(image, resources, state.fill);
        if (pixels.isNull()) {
            noteOnce(QStringLiteral("Some images couldn’t be read and were left out"));
            return;
        }
        if (result_.document.layers.size() >= DocumentLimits::maxLayers - 16) return;
        // The image fills the unit square of user space, its first row at the top.
        const QTransform map = QTransform(1, 0, 0, -1, 0, 1) * state.ctm * toDocument_;
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.name = QStringLiteral("Image %1").arg(++imageNumber_);
        layer.parentID = folders_.last();
        layer.image = pixels;
        layer.transform = TransformMath::placing(map, LayerTransform());
        if (!layer.transform.isValid()) return;
        // Enlarged without /Interpolate: pixels stay square, as viewers show them.
        if (!file_.get(image, "Interpolate").boolean && layer.transform.size.width() > pixels.width() * 2) layer.transform.sampling = Sampling::Nearest;
        if (state.clip && !state.clip->contains(map.mapRect(QRectF(0, 0, 1, 1)))) setVectorMask(layer, VectorPath::fromPainterPath(*state.clip));
        result_.document.layers.append(layer);
    }

    QImage decodeImage(const Obj& image, const Obj& resources, const QColor& stencil) {
        const int width = file_.get(image, "Width").integer(), height = file_.get(image, "Height").integer();
        if (width < 1 || height < 1 || qint64(width) * height > 120'000'000) return {};
        QByteArray codec;
        const QByteArray data = file_.decoded(image, &codec);
        QImage out;
        const bool mask = file_.get(image, "ImageMask").boolean;
        Obj space = colors_.space(file_.get(image, "ColorSpace"), resources);
        if (codec == "DCTDecode" || codec == "DCT" || codec == "JPXDecode") {
            out = QImage::fromData(data);
            if (out.isNull()) return {};
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
            if (out.format() == QImage::Format_CMYK8888) out = out.convertToFormat(QImage::Format_RGB32);
#endif
            out = out.convertToFormat(QImage::Format_ARGB32);
        } else if (!codec.isEmpty()) {
            return {};
        } else {
            const int bpc = mask ? 1 : std::clamp(file_.get(image, "BitsPerComponent").integer(8), 1, 16);
            const int n = mask ? 1 : colors_.components(space);
            const qsizetype rowBytes = (qsizetype(width) * n * bpc + 7) / 8;
            if (rowBytes * height > data.size() + rowBytes) return {};
            const Array decode = file_.get(image, "Decode").list();
            const bool inverted = decode.size() >= 2 && file_.resolve(decode[0]).num() > file_.resolve(decode[1]).num();
            out = QImage(width, height, QImage::Format_ARGB32);
            if (out.isNull()) return {};
            const bool indexed = space.is(Obj::List) && (colors_.space(space, resources).list().value(0).isName("Indexed") ||
                                                        file_.resolve(space.list().value(0)).isName("I"));
            QHash<int, QRgb> lookup;
            const int maxValue = (1 << bpc) - 1;
            for (int y = 0; y < height; ++y) {
                const uchar* row = reinterpret_cast<const uchar*>(data.constData()) + y * rowBytes;
                const qsizetype available = std::max<qsizetype>(0, std::min(rowBytes, data.size() - y * rowBytes));
                auto* line = reinterpret_cast<QRgb*>(out.scanLine(y));
                const auto sample = [&](qsizetype index) -> int {
                    const qsizetype bit = index * bpc;
                    if ((bit + bpc + 7) / 8 > available) return 0;
                    if (bpc == 8) return row[bit / 8];
                    if (bpc == 16) return row[bit / 8];
                    return (row[bit / 8] >> (8 - bpc - bit % 8)) & maxValue;
                };
                const int scale = bpc == 16 ? 255 : maxValue;
                for (int x = 0; x < width; ++x) {
                    if (mask) {
                        const bool painted = (sample(x) == 0) != inverted;
                        line[x] = painted ? qRgba(stencil.red(), stencil.green(), stencil.blue(), 255) : 0;
                        continue;
                    }
                    if (indexed) {
                        const int index = sample(x);
                        auto it = lookup.find(index);
                        if (it == lookup.end()) it = lookup.insert(index, colors_.color(space, {double(index)}).rgb());
                        line[x] = *it | 0xff000000;
                        continue;
                    }
                    if (n == 3 && bpc == 8 && space.isName("DeviceRGB")) {
                        line[x] = qRgb(sample(qsizetype(x) * 3), sample(qsizetype(x) * 3 + 1), sample(qsizetype(x) * 3 + 2));
                        continue;
                    }
                    QList<double> values;
                    for (int c = 0; c < n; ++c) {
                        double v = sample(qsizetype(x) * n + c) / double(scale);
                        if (inverted) v = 1 - v;
                        values.append(v);
                    }
                    if (n == 1) {
                        const int g = int(std::lround(values[0] * 255));
                        line[x] = space.isName("DeviceGray") || space.kind == Obj::Null ? qRgb(g, g, g) : colors_.color(space, values).rgb();
                    } else line[x] = colors_.color(space, values).rgb();
                }
            }
        }
        // A soft mask: its gray as the image's alpha.
        const Obj smask = file_.get(image, "SMask");
        if (smask.is(Obj::Stream)) {
            QImage alpha = decodeImage(smask, resources, Qt::black);
            if (!alpha.isNull()) {
                alpha = alpha.scaled(out.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                for (int y = 0; y < out.height(); ++y) {
                    auto* line = reinterpret_cast<QRgb*>(out.scanLine(y));
                    const auto* a = reinterpret_cast<const QRgb*>(alpha.constScanLine(y));
                    for (int x = 0; x < out.width(); ++x) line[x] = (line[x] & 0x00ffffff) | (uint(qGray(a[x]) * qAlpha(line[x]) / 255) << 24);
                }
            }
        }
        return out.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }

    File& file_;
    Colors colors_;
    PdfImport::Result& result_;
    QTransform toDocument_;
    QRectF pageRect_;
    QList<QUuid> folders_;
    std::optional<Pending> pending_;
    QSet<QByteArray> hiddenGroups_;
    bool hasText_ = false;
    int pathNumber_ = 0, imageNumber_ = 0;
};

} // namespace

PdfImport::Result PdfImport::read(const QByteArray& data, const QString& name, const PageRenderer& pageImage) {
    Result result;
    const qsizetype header = data.indexOf("%PDF-");
    if (header < 0 || header > 1024) {
        result.error = QStringLiteral("This isn’t a PDF file (older Illustrator files without a PDF part can’t be read).");
        return result;
    }
    File file(data);
    if (!file.root().dict) {
        result.error = QStringLiteral("The PDF’s structure couldn’t be read.");
        return result;
    }
    if (data.contains("/Encrypt")) {
        result.error = QStringLiteral("The PDF is encrypted.");
        return result;
    }
    Importer importer(file, result);
    importer.run(name, pageImage);
    return result;
}

PdfImport::Result PdfImport::readFile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        Result failed;
        failed.error = file.errorString();
        return failed;
    }
    PageRenderer renderer;
#ifdef PE_PDF_RENDER
    auto pdf = std::make_shared<QPdfDocument>();
    if (pdf->load(path) == QPdfDocument::Error::None)
        renderer = [pdf](int page, QSize size) { return page < pdf->pageCount() ? pdf->render(page, size) : QImage(); };
#endif
    return read(file.readAll(), QFileInfo(path).completeBaseName(), renderer);
}

bool PdfImport::matches(const QString& path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QLatin1String("pdf") || suffix == QLatin1String("ai");
}

} // namespace pe
