#include "document/PsdImport.h"
#include "document/Cmyk.h"
#include "document/PsdLive.h"
#include "document/Vector.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QPainter>
#include <QtEndian>

#include <cmath>
#include <cstring>

namespace pe::PsdImport {

namespace {

const QString truncatedError = QStringLiteral("The Photoshop file could not be read. It may be damaged or incomplete.");
const QString modeError = QStringLiteral("Only 8-bit RGB and CMYK Photoshop files can be imported.");
const QString compressionError = QStringLiteral("This Photoshop file uses a layer compression method that isn't supported.");
const QString tooLargeError = QStringLiteral("This import exceeds the document's pixel budget or its %1-pixel side limit.")
                                  .arg(DocumentLimits::maxSide);

struct Failure {
    QString message;
};

// Big-endian reads that throw a Failure past the end.
struct Cursor {
    const QByteArray& data;
    qint64 at = 0;

    void need(qint64 count) const {
        if (count < 0 || at < 0 || at + count > data.size()) throw Failure{truncatedError};
    }
    void skip(qint64 count) { need(count), at += count; }
    quint8 u8() { need(1); return quint8(data[at++]); }
    quint16 u16() { need(2); const auto v = qFromBigEndian<quint16>(data.constData() + at); at += 2; return v; }
    qint16 i16() { return qint16(u16()); }
    quint32 u32() { need(4); const auto v = qFromBigEndian<quint32>(data.constData() + at); at += 4; return v; }
    qint32 i32() { return qint32(u32()); }
    quint64 u64() { need(8); const auto v = qFromBigEndian<quint64>(data.constData() + at); at += 8; return v; }
    QByteArray bytes(qint64 count) { need(count); const QByteArray v = data.mid(at, count); at += count; return v; }
    QByteArray key() { return bytes(4); }
    qint64 length(bool wide) {
        const quint64 value = wide ? u64() : u32();
        if (value > quint64(data.size())) throw Failure{truncatedError};
        return qint64(value);
    }
};

struct RawLayer {
    int top = 0, left = 0, bottom = 0, right = 0;
    QList<std::pair<int, qint64>> channels; // ID and length.
    QByteArray blendKey = "norm";
    quint8 opacity = 255, fill = 255;
    bool clipping = false, hidden = false;
    bool hasMask = false;
    int maskTop = 0, maskLeft = 0, maskBottom = 0, maskRight = 0;
    quint8 maskDefault = 255;
    bool maskDisabled = false, maskLinked = true, maskFromRender = false;
    QString name = QStringLiteral("Layer");
    QHash<QByteArray, QByteArray> extra;
    int section = 0;
    bool cropped = false; // Cut to the canvas to fit the document's pixel budget.
    QImage image; // Straight RGBA.
    QImage mask;  // Grayscale8, at the mask's rectangle.
    int width() const { return std::max(0, right - left); }
    int height() const { return std::max(0, bottom - top); }
    int maskWidth() const { return std::max(0, maskRight - maskLeft); }
    int maskHeight() const { return std::max(0, maskBottom - maskTop); }
};

// The keys whose lengths are 8 bytes in a PSB.
bool wideKey(const QByteArray& key) {
    static const QList<QByteArray> keys{"LMsk", "Lr16", "Lr32", "Layr", "Mt16", "Mt32", "Mtrn", "Alph", "FMsk", "lnk2",
                                        "FEid", "FXid", "PxSD"};
    return keys.contains(key);
}

QString unicodeName(const QByteArray& data) {
    if (data.size() < 4) return {};
    const quint32 count = qFromBigEndian<quint32>(data.constData());
    if (count == 0 || qint64(data.size()) < 4 + qint64(count) * 2) return {};
    QString name(int(count), Qt::Uninitialized);
    for (quint32 i = 0; i < count; ++i) name[int(i)] = QChar(qFromBigEndian<quint16>(data.constData() + 4 + i * 2));
    while (name.endsWith(QChar(0))) name.chop(1);
    return name;
}

RawLayer readRecord(Cursor& cursor, bool psb) {
    RawLayer layer;
    layer.top = cursor.i32(), layer.left = cursor.i32(), layer.bottom = cursor.i32(), layer.right = cursor.i32();
    const int channels = cursor.u16();
    if (channels > 56) throw Failure{truncatedError};
    for (int i = 0; i < channels; ++i) {
        const int id = cursor.i16();
        layer.channels.append({id, cursor.length(psb)});
    }
    if (cursor.key() != "8BIM") throw Failure{truncatedError};
    layer.blendKey = cursor.key();
    layer.opacity = cursor.u8();
    layer.clipping = cursor.u8() != 0;
    layer.hidden = (cursor.u8() & 2) != 0;
    cursor.skip(1);
    const qint64 extraLength = cursor.u32();
    const qint64 extraEnd = cursor.at + extraLength;
    const qint64 maskLength = cursor.u32();
    const qint64 maskEnd = cursor.at + maskLength;
    if (maskLength >= 20) {
        layer.hasMask = true;
        layer.maskTop = cursor.i32(), layer.maskLeft = cursor.i32(), layer.maskBottom = cursor.i32(), layer.maskRight = cursor.i32();
        layer.maskDefault = cursor.u8();
        const quint8 flags = cursor.u8();
        layer.maskDisabled = (flags & 2) != 0;
        layer.maskLinked = (flags & 1) == 0;
        layer.maskFromRender = (flags & 8) != 0;
    }
    cursor.at = maskEnd;
    cursor.skip(cursor.u32()); // Blending ranges.
    const int nameLength = cursor.u8();
    const QByteArray name = cursor.bytes(nameLength);
    if (!name.isEmpty()) layer.name = QString::fromLatin1(name);
    cursor.skip((4 - ((nameLength + 1) % 4)) % 4);
    while (cursor.at + 12 <= extraEnd) {
        const QByteArray signature = cursor.key();
        if (signature != "8BIM" && signature != "8B64") break;
        const QByteArray key = cursor.key();
        const qint64 length = cursor.length(signature == "8B64" || (psb && wideKey(key)));
        const QByteArray payload = cursor.bytes(length);
        if (length % 2 == 1 && cursor.at < extraEnd) cursor.skip(1);
        layer.extra.insert(key, payload);
        if (key == "luni") {
            if (const QString unicode = unicodeName(payload); !unicode.isEmpty()) layer.name = unicode;
        } else if (key == "iOpa" && !payload.isEmpty()) {
            layer.fill = quint8(payload[0]);
        } else if ((key == "lsct" || key == "lsdk") && payload.size() >= 4) {
            layer.section = int(qFromBigEndian<quint32>(payload.constData()));
        }
    }
    cursor.at = extraEnd;
    return layer;
}

QByteArray inflate(const QByteArray& data, qint64 expected) {
    QByteArray framed(4, 0);
    qToBigEndian<quint32>(quint32(expected), framed.data());
    framed += data;
    return qUncompress(framed);
}

// One channel's plane, width × height bytes.
QByteArray decodePlane(int compression, int width, int height, const QByteArray& data, bool psb) {
    const qint64 size = qint64(width) * height;
    if (compression == 0) {
        if (data.size() < size) throw Failure{truncatedError};
        return data.left(size);
    }
    if (compression == 1) {
        Cursor cursor{data};
        QList<qint64> counts;
        for (int y = 0; y < height; ++y) counts.append(psb ? cursor.u32() : cursor.u16());
        QByteArray plane(size, 0);
        for (int y = 0; y < height; ++y) {
            const qint64 rowEnd = cursor.at + counts[y];
            uchar* out = reinterpret_cast<uchar*>(plane.data()) + qint64(y) * width;
            int x = 0;
            while (cursor.at < rowEnd && x < width) {
                const int header = qint8(cursor.u8());
                if (header >= 0) {
                    const int run = std::min(header + 1, width - x);
                    cursor.need(header + 1);
                    std::memcpy(out + x, data.constData() + cursor.at, size_t(run));
                    cursor.at += header + 1;
                    x += run;
                } else if (header != -128) {
                    const quint8 value = cursor.u8();
                    const int run = std::min(1 - header, width - x);
                    std::memset(out + x, value, size_t(run));
                    x += run;
                }
            }
            cursor.at = rowEnd;
        }
        return plane;
    }
    if (compression == 2 || compression == 3) {
        QByteArray plane = inflate(data, size);
        if (plane.size() < size) throw Failure{truncatedError};
        if (compression == 3)
            for (int y = 0; y < height; ++y) {
                uchar* row = reinterpret_cast<uchar*>(plane.data()) + qint64(y) * width;
                for (int x = 1; x < width; ++x) row[x] = uchar(row[x] + row[x - 1]);
            }
        return plane;
    }
    throw Failure{compressionError};
}

// CMYK as Photoshop stores it (each channel inverted: 255 is no ink) to RGB, without a color profile.
inline uchar cmykToRgb(uchar inverted, uchar keyInverted) { return uchar((int(inverted) * int(keyInverted) + 127) / 255); }

void readChannels(Cursor& cursor, RawLayer& layer, bool psb, bool cmyk, const CmykProfile* profile) {
    QHash<int, QByteArray> planes;
    for (const auto& [id, length] : layer.channels) {
        const qint64 start = cursor.at;
        if (length >= 2 && (id >= -2 && id <= (cmyk ? 3 : 2))) {
            const int compression = cursor.u16();
            const QByteArray payload = cursor.bytes(length - 2);
            const bool isMask = id == -2;
            const int width = isMask ? layer.maskWidth() : layer.width(), height = isMask ? layer.maskHeight() : layer.height();
            if (width > 0 && height > 0) planes.insert(id, decodePlane(compression, width, height, payload, psb));
        }
        cursor.at = start + length;
        cursor.need(0);
    }
    if (layer.hasMask && layer.maskWidth() > 0 && layer.maskHeight() > 0 && planes.contains(-2)) {
        layer.mask = QImage(layer.maskWidth(), layer.maskHeight(), QImage::Format_Grayscale8);
        const QByteArray& gray = planes[-2];
        for (int y = 0; y < layer.maskHeight(); ++y)
            std::memcpy(layer.mask.scanLine(y), gray.constData() + qint64(y) * layer.maskWidth(), size_t(layer.maskWidth()));
    }
    if (layer.width() == 0 || layer.height() == 0) return;
    layer.image = QImage(layer.width(), layer.height(), QImage::Format_RGBA8888);
    const QByteArray none;
    const QByteArray& red = planes.contains(0) ? planes[0] : none;
    const QByteArray& green = planes.contains(1) ? planes[1] : none;
    const QByteArray& blue = planes.contains(2) ? planes[2] : none;
    const QByteArray& alpha = planes.contains(-1) ? planes[-1] : none;
    const QByteArray& key = planes.contains(3) ? planes[3] : none;
    if (cmyk && profile) {
        // Through the file's profile: the inks interleaved as Photoshop stores them (inverted, 255 no ink).
        QByteArray inks(qint64(layer.width()) * layer.height() * 4, Qt::Uninitialized);
        for (qint64 i = 0; i < qint64(layer.width()) * layer.height(); ++i) {
            inks[i * 4] = red.isEmpty() ? char(255) : red[i];
            inks[i * 4 + 1] = green.isEmpty() ? char(255) : green[i];
            inks[i * 4 + 2] = blue.isEmpty() ? char(255) : blue[i];
            inks[i * 4 + 3] = key.isEmpty() ? char(255) : key[i];
        }
        const QImage rgb = Cmyk::cmykToRgb(reinterpret_cast<const uchar*>(inks.constData()), layer.width(), layer.height(),
                                           qsizetype(layer.width()) * 4, *profile, true)
                               .convertToFormat(QImage::Format_RGBA8888);
        for (int y = 0; y < layer.height(); ++y) {
            uchar* out = layer.image.scanLine(y);
            const uchar* in = rgb.constScanLine(y);
            for (int x = 0; x < layer.width(); ++x) {
                out[x * 4] = in[x * 4], out[x * 4 + 1] = in[x * 4 + 1], out[x * 4 + 2] = in[x * 4 + 2];
                out[x * 4 + 3] = alpha.isEmpty() ? 255 : uchar(alpha[qint64(y) * layer.width() + x]);
            }
        }
        return;
    }
    for (int y = 0; y < layer.height(); ++y) {
        uchar* out = layer.image.scanLine(y);
        for (int x = 0; x < layer.width(); ++x) {
            const qint64 i = qint64(y) * layer.width() + x;
            if (cmyk) {
                const uchar k = key.isEmpty() ? 255 : uchar(key[i]);
                out[x * 4] = cmykToRgb(red.isEmpty() ? 255 : uchar(red[i]), k);
                out[x * 4 + 1] = cmykToRgb(green.isEmpty() ? 255 : uchar(green[i]), k);
                out[x * 4 + 2] = cmykToRgb(blue.isEmpty() ? 255 : uchar(blue[i]), k);
            } else {
                out[x * 4] = red.isEmpty() ? 0 : uchar(red[i]);
                out[x * 4 + 1] = green.isEmpty() ? 0 : uchar(green[i]);
                out[x * 4 + 2] = blue.isEmpty() ? 0 : uchar(blue[i]);
            }
            out[x * 4 + 3] = alpha.isEmpty() ? 255 : uchar(alpha[i]);
        }
    }
}

// The merged image a file without layer records holds: RGB or CMYK, planar.
QImage readMerged(Cursor& cursor, int width, int height, int channels, bool psb, bool cmyk, const CmykProfile* profile) {
    const int colors = cmyk ? 4 : 3;
    const int compression = cursor.u16();
    const qint64 size = qint64(width) * height;
    QList<QByteArray> planes;
    if (compression == 1) {
        QList<qint64> counts;
        for (int i = 0; i < channels * height; ++i) counts.append(psb ? cursor.u32() : cursor.u16());
        for (int c = 0; c < std::min(channels, colors); ++c) {
            QByteArray rows;
            QByteArray prefix;
            qint64 total = 0;
            for (int y = 0; y < height; ++y) {
                const qint64 count = counts[c * height + y];
                QByteArray count16(psb ? 4 : 2, 0);
                if (psb) qToBigEndian<quint32>(quint32(count), count16.data());
                else qToBigEndian<quint16>(quint16(count), count16.data());
                prefix += count16;
                total += count;
            }
            rows = prefix + cursor.bytes(total);
            planes.append(decodePlane(1, width, height, rows, psb));
        }
    } else if (compression == 0) {
        for (int c = 0; c < std::min(channels, colors); ++c) planes.append(cursor.bytes(size));
    } else {
        throw Failure{compressionError};
    }
    if (cmyk && profile) {
        while (planes.size() < 4) planes.append(QByteArray(size, char(255)));
        QByteArray inks(size * 4, Qt::Uninitialized);
        for (qint64 i = 0; i < size; ++i)
            for (int c = 0; c < 4; ++c) inks[i * 4 + c] = planes[c][i];
        return Cmyk::cmykToRgb(reinterpret_cast<const uchar*>(inks.constData()), width, height, qsizetype(width) * 4, *profile, true)
            .convertToFormat(QImage::Format_RGBA8888);
    }
    if (cmyk) {
        while (planes.size() < 4) planes.append(QByteArray(size, char(255)));
        for (int c = 0; c < 3; ++c)
            for (qint64 i = 0; i < size; ++i) planes[c][i] = char(cmykToRgb(uchar(planes[c][i]), uchar(planes[3][i])));
    }
    while (planes.size() < 3) planes.append(planes.isEmpty() ? QByteArray(size, 0) : planes.first());
    QImage image(width, height, QImage::Format_RGBA8888);
    for (int y = 0; y < height; ++y) {
        uchar* out = image.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const qint64 i = qint64(y) * width + x;
            out[x * 4] = uchar(planes[0][i]), out[x * 4 + 1] = uchar(planes[1][i]), out[x * 4 + 2] = uchar(planes[2][i]);
            out[x * 4 + 3] = 255;
        }
    }
    return image;
}

std::optional<BlendMode> blendMode(const QByteArray& key) {
    static const QHash<QByteArray, BlendMode> modes{
        {"norm", BlendMode::Normal},      {"pass", BlendMode::Normal},     {"mul ", BlendMode::Multiply},
        {"scrn", BlendMode::Screen},      {"over", BlendMode::Overlay},    {"sLit", BlendMode::SoftLight},
        {"dark", BlendMode::Darken},      {"lite", BlendMode::Lighten},    {"diff", BlendMode::Difference},
        {"div ", BlendMode::ColorDodge},  {"idiv", BlendMode::ColorBurn},  {"hue ", BlendMode::Hue},
        {"sat ", BlendMode::Saturation},  {"colr", BlendMode::Color},      {"lum ", BlendMode::Luminosity},
        {"lbrn", BlendMode::LinearBurn},  {"lddg", BlendMode::LinearDodge}, {"hLit", BlendMode::HardLight},
        {"vLit", BlendMode::VividLight},  {"lLit", BlendMode::LinearLight}, {"pLit", BlendMode::PinLight},
        {"hMix", BlendMode::HardMix},     {"smud", BlendMode::Exclusion},  {"fsub", BlendMode::Subtract},
        {"fdiv", BlendMode::Divide}};
    const auto found = modes.constFind(key);
    return found == modes.constEnd() ? std::nullopt : std::optional(*found);
}

QString blendKeyName(const QByteArray& key) {
    if (key == "diss") return QStringLiteral("Dissolve");
    if (key == "dkCl") return QStringLiteral("Darker Color");
    if (key == "lgCl") return QStringLiteral("Lighter Color");
    return QString::fromLatin1(key).trimmed();
}

bool hasAny(const RawLayer& layer, std::initializer_list<const char*> keys) {
    for (const char* key : keys)
        if (layer.extra.contains(QByteArray(key))) return true;
    return false;
}

// A value after `key` in a descriptor: a unit float or a double.
std::optional<double> descriptorNumber(const QByteArray& data, qint64 from, const QByteArray& key) {
    const qint64 at = data.indexOf(key, from);
    if (at < 0) return std::nullopt;
    Cursor cursor{data, at + key.size()};
    try {
        const QByteArray type = cursor.key();
        if (type == "UntF") cursor.skip(4);
        else if (type != "doub") return std::nullopt;
        const quint64 bits = cursor.u64();
        double value;
        std::memcpy(&value, &bits, sizeof value);
        return std::isfinite(value) ? std::optional(value) : std::nullopt;
    } catch (const Failure&) {
        return std::nullopt;
    }
}

std::optional<QRect> artboardRect(const RawLayer& layer) {
    for (const char* key : {"artb", "artd", "abdd"}) {
        const QByteArray data = layer.extra.value(QByteArray(key));
        if (data.isEmpty()) continue;
        const qint64 at = data.indexOf("artboardRect");
        if (at < 0) continue;
        const auto top = descriptorNumber(data, at, "Top "), left = descriptorNumber(data, at, "Left"),
                   bottom = descriptorNumber(data, at, "Btom"), right = descriptorNumber(data, at, "Rght");
        if (!top || !left || !bottom || !right) continue;
        const QRect rect(QPoint(int(std::lround(*left)), int(std::lround(*top))),
                         QPoint(int(std::lround(*right)) - 1, int(std::lround(*bottom)) - 1));
        if (rect.width() >= 1 && rect.height() >= 1) return rect;
    }
    return std::nullopt;
}

// The mask over `layerRect` (the layer's pixels, or the canvas for a folder): kept on the layer's grid when it covers
// just that, otherwise placed apart with the default tone around it.
LayerMask makeMask(const RawLayer& raw, const QRect& layerRect) {
    LayerMask mask;
    mask.enabled = !raw.maskDisabled;
    mask.linked = raw.maskLinked;
    const QRect maskRect(raw.maskLeft, raw.maskTop, raw.maskWidth(), raw.maskHeight());
    const QRect area = maskRect.isEmpty() ? layerRect : (maskRect | layerRect);
    QImage pixels(area.size(), QImage::Format_Grayscale8);
    pixels.fill(QColor(raw.maskDefault, raw.maskDefault, raw.maskDefault));
    if (!raw.mask.isNull()) {
        QPainter painter(&pixels);
        painter.drawImage(maskRect.topLeft() - area.topLeft(), raw.mask);
    }
    mask.pixels = pixels;
    if (area != layerRect) {
        LayerTransform placement;
        placement.origin = area.topLeft();
        placement.size = area.size();
        mask.placement = placement;
    }
    return mask;
}

// A layer's pixels and mask cut to the canvas, as soon as they're read, so only one whole layer is ever held.
void cropToCanvas(RawLayer& raw, const QRect& canvas) {
    const QRect rect(raw.left, raw.top, raw.width(), raw.height());
    if (!rect.isEmpty() && !canvas.contains(rect)) {
        const QRect kept = rect.intersected(canvas);
        if (!raw.image.isNull()) raw.image = kept.isEmpty() ? QImage() : raw.image.copy(kept.translated(-rect.topLeft()));
        raw.left = kept.isEmpty() ? 0 : kept.left(), raw.top = kept.isEmpty() ? 0 : kept.top();
        raw.right = raw.left + kept.width(), raw.bottom = raw.top + kept.height();
        raw.cropped = true;
    }
    const QRect maskRect(raw.maskLeft, raw.maskTop, raw.maskWidth(), raw.maskHeight());
    if (raw.hasMask && !maskRect.isEmpty() && !canvas.contains(maskRect)) {
        const QRect kept = maskRect.intersected(canvas);
        if (!raw.mask.isNull()) raw.mask = kept.isEmpty() ? QImage() : raw.mask.copy(kept.translated(-maskRect.topLeft()));
        raw.maskLeft = kept.isEmpty() ? 0 : kept.left(), raw.maskTop = kept.isEmpty() ? 0 : kept.top();
        raw.maskRight = raw.maskLeft + kept.width(), raw.maskBottom = raw.maskTop + kept.height();
        raw.cropped = true;
    }
}

Result build(const QByteArray& bytes, const QString& fileName, qint64 remaining) {
    Cursor cursor{bytes};
    if (cursor.key() != "8BPS") throw Failure{truncatedError};
    const int version = cursor.u16();
    if (version != 1 && version != 2) throw Failure{QStringLiteral("This Photoshop file uses a format version this app can't read.")};
    const bool psb = version == 2;
    cursor.skip(6);
    const int channels = cursor.u16();
    const int height = int(cursor.u32()), width = int(cursor.u32());
    const int depth = cursor.u16(), mode = cursor.u16();
    if ((mode != 3 && mode != 4) || depth != 8) throw Failure{modeError};
    const bool cmyk = mode == 4;
    if (width < 1 || height < 1 || width > DocumentLimits::maxSide || height > DocumentLimits::maxSide ||
        qint64(width) * height > remaining)
        throw Failure{tooLargeError};
    cursor.skip(cursor.u32()); // Color mode data.
    // Image resources: the resolution.
    double resolution = 72;
    QByteArray icc;
    {
        const qint64 resourcesLength = cursor.u32();
        const qint64 end = cursor.at + resourcesLength;
        while (cursor.at + 12 <= end) {
            if (cursor.key() != "8BIM") break;
            const int id = cursor.u16();
            const int nameLength = cursor.u8();
            cursor.skip(nameLength + ((nameLength + 1) % 2));
            const qint64 size = cursor.u32();
            const qint64 next = cursor.at + size + (size % 2);
            if (id == 0x03ED && size >= 16) {
                const double pixelsPer = cursor.u32() / 65536.0;
                const int unit = cursor.u16();
                const double dpi = unit == 2 ? pixelsPer * 2.54 : pixelsPer;
                if (dpi >= 1 && dpi <= 9600) resolution = std::round(dpi * 100) / 100;
            }
            if (id == 0x040F && size > 128) icc = cursor.bytes(size); // The ICC profile.
            cursor.at = next;
        }
        cursor.at = end;
    }
    // A CMYK file comes in through its own profile, or a generic one when it names none (PSDReader.swift).
    std::optional<CmykProfile> profile;
    if (cmyk) {
        profile = Cmyk::embedded(icc);
        if (!profile)
            for (const CmykProfile& known : Cmyk::installed())
                if (known.name == QLatin1String("Generic CMYK Profile")) profile = known;
    }
    const CmykProfile* through = profile ? &*profile : nullptr;
    // Layer and mask information.
    const qint64 layerAndMaskLength = cursor.length(psb);
    const qint64 layerAndMaskEnd = cursor.at + layerAndMaskLength;
    QList<RawLayer> raws;
    if (layerAndMaskLength > 0) {
        const qint64 infoLength = cursor.length(psb);
        const qint64 infoEnd = cursor.at + infoLength;
        if (infoLength > 0) {
            const int count = std::abs(int(cursor.i16()));
            if (count > DocumentLimits::maxLayers) throw Failure{tooLargeError};
            for (int i = 0; i < count; ++i) raws.append(readRecord(cursor, psb));
            // Too big for the budget as it is: every layer cut to the canvas instead (PSDReader.swift cropToCanvas).
            const QRect canvas(0, 0, width, height);
            const auto fits = [&](bool cropping) {
                qint64 used = 0;
                for (const RawLayer& raw : raws) {
                    for (QRect rect : {QRect(raw.left, raw.top, raw.width(), raw.height()),
                                       raw.hasMask ? QRect(raw.maskLeft, raw.maskTop, raw.maskWidth(), raw.maskHeight()) : QRect()}) {
                        if (cropping) rect = rect.intersected(canvas);
                        if (rect.isEmpty()) continue;
                        if (rect.width() > DocumentLimits::maxSide || rect.height() > DocumentLimits::maxSide) return false;
                        used += qint64(rect.width()) * rect.height();
                    }
                }
                return used <= remaining;
            };
            const bool cropping = !fits(false);
            if (cropping && !fits(true)) throw Failure{tooLargeError};
            for (RawLayer& raw : raws) {
                readChannels(cursor, raw, psb, cmyk, through);
                if (cropping) cropToCanvas(raw, canvas);
            }
        }
        cursor.at = infoEnd;
    }
    const QString baseName = QFileInfo(fileName).completeBaseName();
    Result result;
    result.cmykProfile = profile;
    if (cmyk && !profile)
        result.conversions.append({baseName.isEmpty() ? QStringLiteral("Document") : baseName,
                                   QStringLiteral("CMYK colors are converted to RGB without the file's color profile, so they can shift.")});
    if (raws.isEmpty()) {
        // Only a background: Photoshop writes no layer records, just the merged image.
        cursor.at = layerAndMaskEnd;
        Document doc;
        doc.width = width, doc.height = height, doc.resolution = resolution;
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.name = baseName.isEmpty() ? QStringLiteral("Background") : baseName;
        layer.image = readMerged(cursor, width, height, channels, psb, cmyk, through).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        layer.transform.size = QSizeF(width, height);
        doc.layers.append(layer);
        doc.activeLayerID = layer.id;
        result.boards.append({baseName, doc});
        return result;
    }

    Document doc;
    doc.width = width, doc.height = height, doc.resolution = resolution;
    const QRect canvas(0, 0, width, height);
    QList<QUuid> open;                  // Folders being filled, innermost last.
    QHash<QUuid, QUuid> base;           // Per parent: the clipping base, the last unclipped layer.
    QHash<QUuid, bool> baseIsFolder;
    QHash<QUuid, QRect> artboards;
    const auto note = [&](const QString& name, const QString& message) { result.conversions.append({name, message}); };
    for (const RawLayer& raw : raws) {
        const QUuid parent = open.isEmpty() ? QUuid() : open.last();
        if (raw.section == 3) {
            // The bottom of a folder: its contents follow, and its own record closes it.
            Layer group;
            group.id = QUuid::createUuid();
            group.isGroup = true;
            group.parentID = parent;
            group.name = QStringLiteral("Folder");
            group.transform.size = QSizeF(width, height);
            doc.layers.append(group);
            open.append(group.id);
            continue;
        }
        const bool closesFolder = raw.section == 1 || raw.section == 2;
        Layer* layer = nullptr;
        if (closesFolder && !open.isEmpty()) {
            layer = doc.layer(open.takeLast());
        } else {
            Layer made;
            made.id = QUuid::createUuid();
            made.parentID = parent;
            doc.layers.append(made);
            layer = &doc.layers.last();
        }
        const QUuid id = layer->id;
        const QUuid sibling = layer->parentID;
        layer->name = raw.name;
        layer->visible = !raw.hidden;
        const auto mode = blendMode(raw.blendKey);
        layer->blendMode = mode.value_or(BlendMode::Normal);
        if (!mode) note(raw.name, QStringLiteral("%1 isn't available, so the layer blends as Normal.").arg(blendKeyName(raw.blendKey)));
        const QRect layerRect = layer->isGroup ? canvas : QRect(raw.left, raw.top, raw.width(), raw.height());
        if (layer->isGroup) {
            layer->opacity = raw.opacity / 255.0;
            if (const auto rect = artboardRect(raw)) artboards.insert(id, *rect);
        } else {
            layer->opacity = raw.opacity / 255.0 * raw.fill / 255.0;
            // Type and plain filled rectangles and ellipses stay editable, unless a raster mask is tied to their pixels.
            const bool rasterMask = raw.hasMask && !raw.maskFromRender && (!raw.mask.isNull() || raw.maskDefault != 255);
            std::optional<PsdLive::Text> liveType;
            std::optional<PsdLive::Shape> liveShape;
            if (!rasterMask && hasAny(raw, {"TySh", "tySh"})) liveType = PsdLive::text(raw.extra);
            else if (!rasterMask && hasAny(raw, {"vmsk", "vsms", "vogk"})) liveShape = PsdLive::shape(raw.extra, canvas.size());
            // Any other filled path (a Photoshop shape layer) comes in as a path layer; a path on pixels, as a vector mask.
            const QByteArray pathData = raw.extra.value("vmsk", raw.extra.value("vsms"));
            const VectorPath psdPath = pathData.isEmpty() ? VectorPath() : VectorPath::fromPainterPath(PsdLive::vectorPath(pathData, canvas.size()));
            const bool pathDisabled = pathData.size() >= 8 && (qFromBigEndian<quint32>(pathData.constData() + 4) & 4);
            bool vectorShape = false;
            if (!liveType && !liveShape && !rasterMask && raw.extra.contains("SoCo") && !psdPath.isEmpty())
                if (const auto fill = PsdLive::solidColor(raw.extra.value("SoCo"))) {
                    VectorStyle style;
                    style.fills.append(VectorPaint::solid(*fill));
                    vectorShape = placeVector(*layer, psdPath, style);
                    if (vectorShape && raw.extra.contains("vstk")) note(raw.name, QStringLiteral("The shape's stroke is left out."));
                }
            if (vectorShape) {
            } else if (liveType) {
                layer->image = liveType->image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
                layer->transform = liveType->transform;
                setLayerText(*layer, liveType->style);
                for (const QString& message : liveType->notes) note(raw.name, message);
            } else if (liveShape) {
                layer->image = liveShape->image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
                layer->transform.origin = liveShape->bounds.topLeft();
                layer->transform.size = liveShape->bounds.size();
                setLayerShape(*layer, liveShape->style);
                for (const QString& message : liveShape->notes) note(raw.name, message);
            } else if (!raw.image.isNull()) {
                layer->image = raw.image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
                layer->transform.origin = layerRect.topLeft();
                layer->transform.size = layerRect.size();
            } else {
                layer->transform.size = QSizeF(width, height);
            }
            const bool vectorMasked = !vectorShape && !liveShape && !liveType && !raw.extra.contains("SoCo") && !psdPath.isEmpty() && !layer->image.isNull();
            if (vectorMasked) setVectorMask(*layer, psdPath, !pathDisabled);
            if (liveType || liveShape || vectorShape || vectorMasked) {
            } else if (hasAny(raw, {"TySh", "tySh", "txt2"})) note(raw.name, QStringLiteral("Type comes in as pixels."));
            else if (hasAny(raw, {"vmsk", "vsms", "vogk"})) note(raw.name, QStringLiteral("The shape comes in as pixels."));
            else if (hasAny(raw, {"SoLd", "SoLE", "PlLd"})) note(raw.name, QStringLiteral("The smart object comes in as pixels."));
            if (hasAny(raw, {"levl", "curv", "hue2", "hue ", "expA", "grdm", "brit", "blnc", "nvrt", "thrs", "post", "mixr", "selc",
                             "blwh", "phfl", "vibA", "GdFl", "PtFl"}) || (raw.extra.contains("SoCo") && !vectorShape && !liveShape))
                note(raw.name, QStringLiteral("The adjustment or fill layer is left out."));
        }
        if (hasAny(raw, {"lfx2", "lrFX", "lmfx"})) note(raw.name, QStringLiteral("Layer effects are left out."));
        if (raw.cropped) note(raw.name, QStringLiteral("Cropped to the canvas, as the whole file is too large to open."));
        if (raw.hasMask && !raw.maskFromRender && (!raw.mask.isNull() || raw.maskDefault != 255))
            layer->mask = makeMask(raw, layerRect.isEmpty() ? canvas : layerRect);
        // Clipping: onto the last unclipped layer below in the same folder.
        if (raw.clipping && !closesFolder) {
            if (base.contains(sibling) && !baseIsFolder.value(sibling)) layer->maskSourceID = base.value(sibling);
            else note(raw.name, QStringLiteral("Clipping onto a folder isn't available, so the layer isn't clipped."));
        } else {
            base.insert(sibling, id);
            baseIsFolder.insert(sibling, layer->isGroup);
        }
    }
    if (!open.isEmpty()) throw Failure{truncatedError};
    // Adjustment layers left out: they'd have no pixels to show.
    doc.layers.removeIf([&](const Layer& layer) {
        return !layer.isGroup && layer.image.isNull() && std::any_of(result.conversions.cbegin(), result.conversions.cend(), [&](const Conversion& c) {
                   return c.layerName == layer.name && c.message.startsWith(QLatin1String("The adjustment"));
               });
    });
    for (Layer& layer : doc.layers)
        if (!layer.maskSourceID.isNull() && !doc.layer(layer.maskSourceID)) layer.maskSourceID = QUuid();
    if (!doc.layers.isEmpty()) doc.activeLayerID = doc.layers.last().id;

    if (artboards.isEmpty()) {
        result.boards.append({baseName, doc});
        return result;
    }
    // Each artboard its own document, its corner the canvas's.
    result.artboards = true;
    const auto boardOf = [&](const Layer& layer) {
        QUuid next = layer.parentID;
        while (!next.isNull()) {
            if (artboards.contains(next)) return next;
            const Layer* parent = doc.layer(next);
            next = parent ? parent->parentID : QUuid();
        }
        return QUuid();
    };
    for (const Layer& folder : doc.layers) {
        if (!artboards.contains(folder.id)) continue;
        const QRect rect = artboards.value(folder.id);
        if (rect.width() > DocumentLimits::maxSide || rect.height() > DocumentLimits::maxSide) continue;
        Document board;
        board.width = rect.width(), board.height = rect.height(), board.resolution = resolution;
        for (const Layer& layer : doc.layers) {
            if (boardOf(layer) != folder.id) continue;
            Layer moved = layer;
            if (moved.parentID == folder.id) moved.parentID = QUuid();
            if (moved.isGroup || moved.image.isNull()) {
                moved.transform.origin = QPointF();
                moved.transform.size = QSizeF(rect.size());
            } else {
                moved.transform.origin -= rect.topLeft();
            }
            if (moved.mask && moved.mask->placement) moved.mask->placement->origin -= rect.topLeft();
            board.layers.append(moved);
        }
        if (!board.layers.isEmpty()) board.activeLayerID = board.layers.last().id;
        result.boards.append({folder.name, board});
    }
    if (result.boards.isEmpty()) throw Failure{truncatedError};
    return result;
}

} // namespace

bool matches(const QString& path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QLatin1String("psd") || suffix == QLatin1String("psb");
}

Result read(const QByteArray& data, const QString& name, qint64 remainingPixels) {
    try {
        return build(data, name, remainingPixels);
    } catch (const Failure& failure) {
        Result result;
        result.error = failure.message;
        return result;
    }
}

Result read(const QString& path, qint64 remainingPixels) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        Result result;
        result.error = QStringLiteral("The image could not be read. It may be damaged or unavailable.");
        return result;
    }
    return read(file.readAll(), QFileInfo(path).fileName(), remainingPixels);
}

} // namespace pe::PsdImport
