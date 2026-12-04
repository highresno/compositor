#include "document/PsdExport.h"

#include "document/Flatten.h"
#include "document/LayerEffects.h"
#include "document/Vector.h"

#include <QColorSpace>
#include <QPainter>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

namespace pe::PsdExport {

namespace {

// Big-endian bytes, as every number in a Photoshop file is.
struct Bytes {
    QByteArray data;
    void u8(int v) { data.append(char(v)); }
    void u16(int v) {
        char b[2];
        qToBigEndian<quint16>(quint16(v), b);
        data.append(b, 2);
    }
    void i16(int v) { u16(int(quint16(qint16(v)))); }
    void u32(qint64 v) {
        char b[4];
        qToBigEndian<quint32>(quint32(v), b);
        data.append(b, 4);
    }
    void i32(int v) { u32(qint64(quint32(v))); }
    void zeros(int n) { data.append(QByteArray(n, 0)); }
    void raw(const QByteArray& v) { data.append(v); }
    // An additional layer information block, padded to an even length.
    void block(const char* key, const QByteArray& body) {
        raw("8BIM");
        raw(key);
        const qint64 padded = body.size() + body.size() % 2;
        u32(padded);
        raw(body);
        zeros(int(padded - body.size()));
    }
};

QByteArray blendKey(BlendMode mode) {
    switch (mode) {
    case BlendMode::Normal: return "norm";
    case BlendMode::Multiply: return "mul ";
    case BlendMode::Screen: return "scrn";
    case BlendMode::Overlay: return "over";
    case BlendMode::SoftLight: return "sLit";
    case BlendMode::Darken: return "dark";
    case BlendMode::Lighten: return "lite";
    case BlendMode::Difference: return "diff";
    case BlendMode::ColorDodge: return "div ";
    case BlendMode::ColorBurn: return "idiv";
    case BlendMode::Hue: return "hue ";
    case BlendMode::Saturation: return "sat ";
    case BlendMode::Color: return "colr";
    case BlendMode::Luminosity: return "lum ";
    case BlendMode::LinearBurn: return "lbrn";
    case BlendMode::LinearDodge: return "lddg";
    case BlendMode::HardLight: return "hLit";
    case BlendMode::VividLight: return "vLit";
    case BlendMode::LinearLight: return "lLit";
    case BlendMode::PinLight: return "pLit";
    case BlendMode::HardMix: return "hMix";
    case BlendMode::Exclusion: return "smud";
    case BlendMode::Subtract: return "fsub";
    case BlendMode::Divide: return "fdiv";
    }
    return "norm";
}

// Photoshop's run-length compression of one row: runs of three or more pack, the rest goes as it is.
QByteArray packBits(const uchar* row, int count) {
    QByteArray out;
    out.reserve(count + count / 128 + 1);
    int index = 0;
    while (index < count) {
        int run = 1;
        while (index + run < count && run < 128 && row[index + run] == row[index]) ++run;
        if (run >= 3) {
            out.append(char(qint8(1 - run)));
            out.append(char(row[index]));
            index += run;
            continue;
        }
        int end = index;
        while (end < count && end - index < 128) {
            if (end + 2 < count && row[end] == row[end + 1] && row[end] == row[end + 2]) break;
            ++end;
        }
        out.append(char(end - index - 1));
        out.append(reinterpret_cast<const char*>(row + index), end - index);
        index = end;
    }
    return out;
}

// A plane's channel data: PackBits at 8 bits, raw at 16 (big-endian), as the original writes them.
QByteArray channelData(const QByteArray& plane, int width, int height, bool deep) {
    Bytes out;
    if (deep || width == 0 || height == 0) {
        out.u16(0);
        out.raw(plane);
        return out.data;
    }
    QList<QByteArray> rows;
    for (int y = 0; y < height; ++y) rows.append(packBits(reinterpret_cast<const uchar*>(plane.constData()) + qint64(y) * width, width));
    out.u16(1);
    for (const QByteArray& row : rows) out.u16(int(row.size()));
    for (const QByteArray& row : rows) out.raw(row);
    return out.data;
}

// The red, green, blue or alpha plane (`channel` 0 to 3) of `rect` in premultiplied `image`, straight, big-endian at
// 16 bits.
QByteArray straightPlane(const QImage& image, const QRect& rect, int channel, bool deep) {
    QByteArray plane(qint64(rect.width()) * rect.height() * (deep ? 2 : 1), 0);
    for (int y = 0; y < rect.height(); ++y) {
        if (deep) {
            const QRgba64* row = reinterpret_cast<const QRgba64*>(image.constScanLine(rect.top() + y)) + rect.left();
            for (int x = 0; x < rect.width(); ++x) {
                const QRgba64 p = row[x];
                const quint32 alpha = p.alpha();
                quint32 value = channel == 0 ? p.red() : channel == 1 ? p.green() : channel == 2 ? p.blue() : alpha;
                if (channel < 3) value = alpha == 0 ? 0 : std::min<quint32>(65535, (value * 65535 + alpha / 2) / alpha);
                qToBigEndian<quint16>(quint16(value), plane.data() + (qint64(y) * rect.width() + x) * 2);
            }
        } else {
            const uchar* row = image.constScanLine(rect.top() + y) + rect.left() * 4;
            for (int x = 0; x < rect.width(); ++x) {
                const quint32 alpha = row[x * 4 + 3];
                quint32 value = row[x * 4 + channel];
                if (channel < 3) value = alpha == 0 ? 0 : std::min<quint32>(255, (value * 255 + alpha / 2) / alpha);
                plane[qint64(y) * rect.width() + x] = char(value);
            }
        }
    }
    return plane;
}

// A gray image's `rect`, one byte a pixel, or two (big-endian) at 16 bits.
QByteArray grayPlane(const QImage& gray, const QRect& rect, bool deep) {
    QByteArray plane(qint64(rect.width()) * rect.height() * (deep ? 2 : 1), 0);
    for (int y = 0; y < rect.height(); ++y) {
        const uchar* row = gray.constScanLine(rect.top() + y) + rect.left();
        for (int x = 0; x < rect.width(); ++x) {
            if (deep) qToBigEndian<quint16>(quint16(row[x] * 257), plane.data() + (qint64(y) * rect.width() + x) * 2);
            else plane[qint64(y) * rect.width() + x] = char(row[x]);
        }
    }
    return plane;
}

QImage::Format surfaceFormat(bool deep) { return deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_RGBA8888_Premultiplied; }

struct Record {
    QString name;
    QRect rect;
    QList<std::pair<int, QByteArray>> channels;
    QByteArray blendKey = "norm";
    double opacity = 1;
    bool clipping = false, hidden = false;
    struct Mask {
        QRect rect;
        quint8 defaultValue = 255;
        bool disabled = false, unlinked = false;
    };
    std::optional<Mask> mask;
    int section = 0; // 1 a group, 3 the divider closing it.
    QByteArray vectorMask; // vmsk: a vector mask, or a shape layer's path.
    QByteArray solidColor; // SoCo: a shape layer's fill.
};

// A path as Photoshop's path records (vmsk): points as fractions of the canvas, y before x, in 8.24 fixed point.
QByteArray pathRecords(const VectorPath& path, QSize canvas, bool disabled) {
    Bytes out;
    out.u32(3);
    out.u32(disabled ? 4 : 0);
    const auto record = [&](int type) {
        out.i16(type);
    };
    record(6);
    out.zeros(24);
    record(8);
    out.zeros(24);
    const auto point = [&](QPointF p) {
        out.i32(int(std::lround(p.y() / canvas.height() * 0x1000000)));
        out.i32(int(std::lround(p.x() / canvas.width() * 0x1000000)));
    };
    for (const VectorContour& contour : path.contours) {
        if (contour.nodes.isEmpty()) continue;
        record(contour.closed ? 0 : 3);
        out.i16(int(contour.nodes.size()));
        out.zeros(22);
        for (const VectorNode& node : contour.nodes) {
            const bool linked = node.kind != NodeKind::Sharp;
            record(contour.closed ? (linked ? 1 : 2) : (linked ? 4 : 5));
            point(node.in);
            point(node.point);
            point(node.out);
        }
    }
    return out.data;
}

// SoCo: a descriptor holding one RGB color.
QByteArray solidColorDescriptor(const QColor& color) {
    Bytes out;
    out.u32(16);
    const auto unicodeName = [&] {
        out.u32(1);
        out.u16(0);
    };
    const auto id = [&](const char* key) {
        out.u32(0);
        out.raw(key);
    };
    const auto f64 = [&](double value) {
        quint64 bits;
        std::memcpy(&bits, &value, 8);
        out.u32(quint32(bits >> 32));
        out.u32(quint32(bits & 0xffffffffu));
    };
    unicodeName();
    id("null");
    out.u32(1);
    id("Clr ");
    out.raw("Objc");
    unicodeName();
    id("RGBC");
    out.u32(3);
    for (const auto& [key, value] : {std::pair{"Rd  ", color.red()}, std::pair{"Grn ", color.green()}, std::pair{"Bl  ", color.blue()}}) {
        id(key);
        out.raw("doub");
        f64(value);
    }
    return out.data;
}

QList<std::pair<int, QByteArray>> emptyChannels() {
    QList<std::pair<int, QByteArray>> channels;
    for (int id : {0, 1, 2, -1}) channels.append({id, QByteArray(2, 0)});
    return channels;
}

bool drawsEffects(const Layer& layer) { return !layerEffects(layer).visible().isEmpty(); }

// The smallest rectangle holding every pixel with any alpha; empty when there's none.
QRect opaqueRect(const QImage& image, bool deep) {
    int minX = image.width(), minY = image.height(), maxX = -1, maxY = -1;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x) {
            const bool any = deep ? reinterpret_cast<const QRgba64*>(image.constScanLine(y))[x].alpha() != 0 : image.constScanLine(y)[x * 4 + 3] != 0;
            if (!any) continue;
            minX = std::min(minX, x), maxX = std::max(maxX, x), minY = std::min(minY, y), maxY = std::max(maxY, y);
        }
    return maxX < minX ? QRect() : QRect(QPoint(minX, minY), QPoint(maxX, maxY));
}

// A layer as it draws on its own: placed, with its effects, at full opacity in Normal, trimmed to its pixels. Its
// mask goes alongside, unless effects drew it into the pixels.
Record pixelRecord(const Document& document, const Layer& layer, bool deep) {
    Record record;
    record.name = layer.name;
    record.blendKey = blendKey(layer.blendMode);
    record.opacity = layer.opacity;
    record.hidden = !layer.visible;
    record.clipping = !layer.maskSourceID.isNull();
    record.channels = emptyChannels();
    if (layer.image.isNull()) return record;
    const bool effects = drawsEffects(layer);
    Document solo = document;
    solo.selection.reset();
    Layer copy = layer;
    copy.parentID = QUuid();
    copy.maskSourceID = QUuid();
    copy.visible = true;
    copy.opacity = 1;
    copy.blendMode = BlendMode::Normal;
    if (!effects) copy.mask.reset();
    // A vector mask goes along as one (vmsk), over the whole picture, unless effects need it drawn in.
    if (!effects && vectorMask(layer)) {
        record.vectorMask = pathRecords(*vectorMask(layer), document.size(), !vectorMaskEnabled(layer));
        copy.extra.remove(QStringLiteral("vectorMask"));
    } else if (!effects && layer.blendMode == BlendMode::Normal) {
        // A path filled with one color and nothing else is a Photoshop shape layer.
        if (const auto object = liveVector(layer)) {
            QList<VectorPaint> fills;
            for (const VectorPaint& fill : object->style.fills)
                if (fill.isVisible()) fills.append(fill);
            bool stroked = false;
            for (const VectorStroke& stroke : object->style.strokes) stroked = stroked || (stroke.paint.isVisible() && stroke.width > 0);
            if (fills.size() == 1 && fills.first().kind == PaintKind::Solid && fills.first().opacity >= 1 && fills.first().color.alpha() == 255 && !stroked) {
                record.vectorMask = pathRecords(documentPath(layer), document.size(), false);
                record.solidColor = solidColorDescriptor(fills.first().color);
            }
        }
    }
    solo.layers = {copy};
    const QImage drawn = (deep ? flattenDocumentDeep(solo) : flattenDocument(solo)).convertToFormat(surfaceFormat(deep));
    const QRect rect = opaqueRect(drawn, deep);
    if (rect.isEmpty()) return record;
    record.rect = rect;
    record.channels.clear();
    const int ids[] = {0, 1, 2, -1};
    for (int c = 0; c < 4; ++c) record.channels.append({ids[c], channelData(straightPlane(drawn, rect, c, deep), rect.width(), rect.height(), deep)});
    if (!effects && layer.mask && !layer.mask->pixels.isNull()) {
        // On the layer's pixels, as the layer draws; everywhere else Photoshop's default, showing.
        QImage gray(document.size(), QImage::Format_Grayscale8);
        gray.fill(255);
        {
            QPainter p(&gray);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            const QImage grid = maskOnLayerGrid(layer, layer.image.size());
            p.setTransform(layerToDocument(layer.transform, grid.size()));
            p.drawImage(QPointF(0, 0), grid);
        }
        record.mask = Record::Mask{rect, 255, !layer.mask->enabled, !layer.mask->linked};
        record.channels.append({-2, channelData(grayPlane(gray, rect, deep), rect.width(), rect.height(), deep)});
    }
    return record;
}

// A folder's mask, over the whole canvas.
void addFolderMask(const Document& document, const Layer& folder, Record& record, bool deep) {
    if (!folder.mask || folder.mask->pixels.isNull()) return;
    QImage gray(document.size(), QImage::Format_Grayscale8);
    gray.fill(folder.mask->placement ? maskBackground(folder.mask->pixels) : 0);
    {
        QPainter p(&gray);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const LayerTransform& at = folder.mask->placement ? *folder.mask->placement : folder.transform;
        p.setTransform(layerToDocument(at, folder.mask->pixels.size()));
        p.drawImage(QPointF(0, 0), folder.mask->pixels);
    }
    const QRect rect(QPoint(0, 0), document.size());
    record.mask = Record::Mask{rect, 0, !folder.mask->enabled, false};
    record.channels.append({-2, channelData(grayPlane(gray, rect, deep), rect.width(), rect.height(), deep)});
}

// Bottom first, as Photoshop orders them: a folder is its divider, its contents, then the folder itself.
void visit(const Document& document, const QUuid& parent, int depth, bool deep, QList<Record>& records) {
    if (depth > DocumentLimits::maxGroupDepth) return;
    for (const int index : document.childIndexes(parent)) {
        const Layer& layer = document.layers[index];
        if (layer.isGroup) {
            Record divider;
            divider.name = QStringLiteral("</Layer group>");
            divider.section = 3;
            divider.channels = emptyChannels();
            records.append(divider);
            visit(document, layer.id, depth + 1, deep, records);
            Record group;
            group.name = layer.name;
            group.section = 1;
            group.blendKey = "pass";
            group.opacity = layer.opacity;
            group.hidden = !layer.visible;
            group.channels = emptyChannels();
            addFolderMask(document, layer, group, deep);
            records.append(group);
        } else if (!layer.hasAdjustment()) {
            records.append(pixelRecord(document, layer, deep));
        }
    }
}

QByteArray layerSection(const QList<Record>& records) {
    Bytes info;
    // Negative: the composite's alpha channel is its transparency.
    info.i16(-int(records.size()));
    for (const Record& record : records) {
        info.i32(record.rect.isEmpty() ? 0 : record.rect.top());
        info.i32(record.rect.isEmpty() ? 0 : record.rect.left());
        info.i32(record.rect.isEmpty() ? 0 : record.rect.top() + record.rect.height());
        info.i32(record.rect.isEmpty() ? 0 : record.rect.left() + record.rect.width());
        info.u16(int(record.channels.size()));
        for (const auto& [id, data] : record.channels) {
            info.i16(id);
            info.u32(data.size());
        }
        info.raw("8BIM");
        info.raw(record.blendKey);
        info.u8(int(std::lround(std::clamp(record.opacity, 0.0, 1.0) * 255)));
        info.u8(record.clipping ? 1 : 0);
        // Bit 1 hides; bit 3 says bit 4 means something, and bit 4 that a group's pixels don't.
        info.u8((record.hidden ? 2 : 0) | (record.section ? 8 | 16 : 0));
        info.u8(0);
        Bytes extra;
        if (record.mask) {
            extra.u32(20);
            extra.i32(record.mask->rect.top());
            extra.i32(record.mask->rect.left());
            extra.i32(record.mask->rect.top() + record.mask->rect.height());
            extra.i32(record.mask->rect.left() + record.mask->rect.width());
            extra.u8(record.mask->defaultValue);
            extra.u8((record.mask->unlinked ? 1 : 0) | (record.mask->disabled ? 2 : 0));
            extra.zeros(2);
        } else {
            extra.u32(0);
        }
        extra.u32(0); // No blending ranges.
        QByteArray name = record.name.toLatin1().left(255);
        extra.u8(int(name.size()));
        extra.raw(name);
        extra.zeros(int((4 - (name.size() + 1) % 4) % 4));
        Bytes unicode;
        unicode.u32(record.name.size());
        for (const QChar c : record.name) unicode.u16(c.unicode());
        extra.block("luni", unicode.data);
        if (!record.solidColor.isEmpty()) extra.block("SoCo", record.solidColor);
        if (!record.vectorMask.isEmpty()) extra.block("vmsk", record.vectorMask);
        if (record.section) {
            Bytes divider;
            divider.u32(record.section);
            if (record.section != 3) {
                divider.raw("8BIM");
                divider.raw(record.blendKey);
            }
            extra.block("lsct", divider.data);
        }
        info.u32(extra.data.size());
        info.raw(extra.data);
    }
    for (const Record& record : records)
        for (const auto& channel : record.channels) info.raw(channel.second);
    if (info.data.size() % 2 == 1) info.zeros(1);
    Bytes section;
    section.u32(info.data.size() + 4 + 4);
    section.u32(info.data.size());
    section.raw(info.data);
    section.u32(0); // No global layer mask.
    return section.data;
}

QByteArray resources(double resolution) {
    Bytes out;
    const auto resource = [&](int id, const QByteArray& body) {
        out.raw("8BIM");
        out.u16(id);
        out.u16(0); // An empty, padded name.
        out.u32(body.size());
        out.raw(body);
        if (body.size() % 2 == 1) out.zeros(1);
    };
    Bytes info;
    const quint32 fixed = quint32(std::clamp(resolution, 1.0, 9600.0) * 65536);
    info.u32(fixed), info.u16(1), info.u16(1);
    info.u32(fixed), info.u16(1), info.u16(1);
    resource(1005, info.data);
    const QByteArray profile = QColorSpace(QColorSpace::SRgb).iccProfile();
    if (!profile.isEmpty()) resource(1039, profile);
    return out.data;
}

} // namespace

QString summary(const Document& document) {
    QStringList text, effects, adjustments;
    for (auto it = document.layers.crbegin(); it != document.layers.crend(); ++it) {
        if (it->hasAdjustment()) adjustments << it->name;
        else if (it->isGroup) continue;
        else if (drawsEffects(*it)) effects << it->name;
        else if (it->hasText()) text << it->name;
    }
    const auto names = [](const QStringList& list) {
        QStringList shown;
        for (const QString& name : list.mid(0, 3)) shown << QStringLiteral("“%1”").arg(name);
        return list.size() > 3 ? QObject::tr("%1 and %2 more").arg(shown.join(QStringLiteral(", "))).arg(list.size() - 3)
                               : shown.join(QStringLiteral(", "));
    };
    QStringList lines;
    if (!text.isEmpty()) lines << QObject::tr("Text drawn as pixels: %1").arg(names(text));
    if (!effects.isEmpty()) lines << QObject::tr("Effects drawn into the pixels: %1").arg(names(effects));
    if (!adjustments.isEmpty()) lines << QObject::tr("Adjustment layers left out: %1").arg(names(adjustments));
    return lines.join(QLatin1Char('\n'));
}

Result write(const Document& document) {
    Result result;
    const int width = document.width, height = document.height;
    if (width < 1 || height < 1 || width > DocumentLimits::maxSide || height > DocumentLimits::maxSide) {
        result.error = QObject::tr("Photoshop export supports canvases up to %1 pixels per side.").arg(DocumentLimits::maxSide);
        return result;
    }
    const bool deep = hasDeepLayers(document);
    Document shown = document;
    shown.selection.reset();
    const QImage composite = (deep ? flattenDocumentDeep(shown) : flattenDocument(shown)).convertToFormat(surfaceFormat(deep));
    if (composite.isNull()) {
        result.error = QObject::tr("The canvas could not be rendered. Try a smaller canvas.");
        return result;
    }
    result.preview = composite.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    QList<Record> records;
    visit(document, QUuid(), 0, deep, records);

    Bytes file;
    // RGB with an alpha channel, 8 or 16 bits.
    file.raw("8BPS");
    file.u16(1);
    file.zeros(6);
    file.u16(4);
    file.u32(height);
    file.u32(width);
    file.u16(deep ? 16 : 8);
    file.u16(3);
    file.u32(0); // No color mode data.
    const QByteArray resourceData = resources(document.resolution > 0 ? document.resolution : 72);
    file.u32(resourceData.size());
    file.raw(resourceData);
    file.raw(layerSection(records));
    // The flattened image: R, G, B and A planes.
    const QRect all(0, 0, width, height);
    if (deep) {
        file.u16(0);
        for (int c = 0; c < 4; ++c) file.raw(straightPlane(composite, all, c, true));
    } else {
        file.u16(1);
        QList<QList<QByteArray>> packed;
        for (int c = 0; c < 4; ++c) {
            const QByteArray plane = straightPlane(composite, all, c, false);
            QList<QByteArray> rows;
            for (int y = 0; y < height; ++y) rows.append(packBits(reinterpret_cast<const uchar*>(plane.constData()) + qint64(y) * width, width));
            packed.append(rows);
        }
        for (const auto& plane : packed)
            for (const QByteArray& row : plane) file.u16(int(row.size()));
        for (const auto& plane : packed)
            for (const QByteArray& row : plane) file.raw(row);
    }
    result.data = file.data;
    return result;
}

} // namespace pe::PsdExport
