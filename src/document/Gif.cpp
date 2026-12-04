#include "document/Gif.h"

#include <QBuffer>
#include <QHash>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QSet>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

namespace pe::Gif {

namespace {

const QString uniformMode = QStringLiteral("Same for all");
const QString perFrameMode = QStringLiteral("Frame delay");

struct Source {
    QList<QImage> frames; // Premultiplied RGBA, each the whole canvas as it shows.
    QList<double> delays;
};

// Decoded sources, by their bytes (shared, never changed), so every frame read after the first is quick.
std::shared_ptr<const Source> decode(const QByteArray& bytes) {
    static QMutex guard;
    static QList<std::pair<std::pair<const char*, qsizetype>, std::shared_ptr<const Source>>> cache;
    const std::pair key(bytes.constData(), bytes.size());
    {
        QMutexLocker lock(&guard);
        for (const auto& [k, source] : cache)
            if (k == key) return source;
    }
    auto source = std::make_shared<Source>();
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer, "gif");
    while (source->frames.size() < maxFrames) {
        QImage frame = reader.read();
        if (frame.isNull()) break;
        const int milliseconds = reader.nextImageDelay();
        source->frames.append(frame.convertToFormat(QImage::Format_RGBA8888_Premultiplied));
        // As browsers do: a delay of 10 ms or less plays at 100 ms.
        source->delays.append(milliseconds > 10 ? milliseconds / 1000.0 : defaultDelay);
    }
    QMutexLocker lock(&guard);
    cache.prepend({key, source});
    if (cache.size() > 8) cache.removeLast();
    return source;
}

QJsonObject record(const Layer& layer) { return layer.extra.value(QStringLiteral("gif")).toObject(); }
void setRecord(Layer& layer, const QJsonObject& gif) { layer.extra.insert(QStringLiteral("gif"), gif); }

std::shared_ptr<const Source> sourceOf(const Layer& layer) {
    const QString file = record(layer).value(QStringLiteral("sourceFile")).toString();
    const auto found = layer.extraFiles.constFind(file);
    if (found == layer.extraFiles.constEnd()) return std::make_shared<Source>();
    return decode(*found);
}

QString idString(const QUuid& id) { return id.toString(QUuid::WithoutBraces).toUpper(); }

QString frameFile(const Layer& layer, int index) { return QStringLiteral("%1.frame-%2.png").arg(idString(layer.id)).arg(index); }

// The painted frame's file, if it has one.
QString paintedFile(const QJsonObject& gif, int index) {
    for (const QJsonValue& value : gif.value(QStringLiteral("framePixels")).toArray())
        if (value.toObject().value(QStringLiteral("index")).toInt(-1) == index) return value.toObject().value(QStringLiteral("imageFile")).toString();
    return {};
}

QHash<int, double> frameDelays(const QJsonObject& gif) {
    QHash<int, double> delays;
    for (const QJsonValue& value : gif.value(QStringLiteral("timing")).toObject().value(QStringLiteral("frameDelays")).toArray())
        delays.insert(value.toObject().value(QStringLiteral("index")).toInt(), value.toObject().value(QStringLiteral("duration")).toDouble());
    return delays;
}

void setFrameDelays(QJsonObject& gif, const QHash<int, double>& delays) {
    QJsonObject timing = gif.value(QStringLiteral("timing")).toObject();
    if (!timing.contains(QStringLiteral("mode"))) timing.insert(QStringLiteral("mode"), perFrameMode);
    if (!timing.contains(QStringLiteral("uniformDelay"))) timing.insert(QStringLiteral("uniformDelay"), defaultDelay);
    QList<int> keys = delays.keys();
    std::sort(keys.begin(), keys.end());
    QJsonArray array;
    for (int key : keys) array.append(QJsonObject{{QStringLiteral("index"), key}, {QStringLiteral("duration"), delays.value(key)}});
    timing.insert(QStringLiteral("frameDelays"), array);
    gif.insert(QStringLiteral("timing"), timing);
}

void writeOrder(QJsonObject& gif, const QList<Frame>& order) {
    QJsonArray array;
    for (const Frame& frame : order)
        array.append(QJsonObject{{QStringLiteral("index"), frame.index}, {QStringLiteral("sourceIndex"), frame.sourceIndex}});
    gif.insert(QStringLiteral("frameOrder"), array);
}

QSize grid(const Layer& layer, const Source& source) {
    if (!layer.image.isNull()) return layer.image.size();
    return source.frames.isEmpty() ? QSize() : source.frames.first().size();
}

} // namespace

bool isAnimated(const Layer& layer) {
    return !layer.isGroup && !record(layer).value(QStringLiteral("sourceFile")).toString().isEmpty();
}

QList<Frame> frames(const Layer& layer) {
    QList<Frame> result;
    if (!isAnimated(layer)) return result;
    const QJsonObject gif = record(layer);
    const auto source = sourceOf(layer);
    const QJsonObject timing = gif.value(QStringLiteral("timing")).toObject();
    const bool uniform = timing.value(QStringLiteral("mode")).toString() == uniformMode;
    const double every = std::clamp(timing.value(QStringLiteral("uniformDelay")).toDouble(defaultDelay), minimumDelay, maximumDelay);
    const QHash<int, double> own = frameDelays(gif);
    const auto add = [&](int index, int sourceIndex) {
        if (sourceIndex < 0 || sourceIndex >= source->frames.size()) return;
        Frame frame;
        frame.index = index, frame.sourceIndex = sourceIndex;
        frame.ownDelay = own.value(index, source->delays.value(sourceIndex, defaultDelay));
        frame.delay = uniform ? every : frame.ownDelay;
        result.append(frame);
    };
    if (gif.contains(QStringLiteral("frameOrder"))) {
        for (const QJsonValue& value : gif.value(QStringLiteral("frameOrder")).toArray())
            add(value.toObject().value(QStringLiteral("index")).toInt(), value.toObject().value(QStringLiteral("sourceIndex")).toInt());
    } else {
        QSet<int> deleted;
        for (const QJsonValue& value : gif.value(QStringLiteral("deletedFrameIndices")).toArray()) deleted.insert(value.toInt());
        for (int i = 0; i < source->frames.size(); ++i)
            if (!deleted.contains(i)) add(i, i);
    }
    return result;
}

int selectedFrame(const Layer& layer) {
    const int index = record(layer).value(QStringLiteral("selectedFrameIndex")).toInt();
    const QList<Frame> all = frames(layer);
    for (const Frame& frame : all)
        if (frame.index == index) return index;
    return all.isEmpty() ? 0 : all.first().index;
}

bool uniformTiming(const Layer& layer) {
    return record(layer).value(QStringLiteral("timing")).toObject().value(QStringLiteral("mode")).toString() == uniformMode;
}

double uniformDelay(const Layer& layer) {
    const QJsonObject timing = record(layer).value(QStringLiteral("timing")).toObject();
    if (timing.value(QStringLiteral("mode")).toString() == uniformMode) return timing.value(QStringLiteral("uniformDelay")).toDouble(defaultDelay);
    // The GIF's usual delay: the one most of its frames use.
    QHash<qint64, int> counts;
    for (const Frame& frame : frames(layer)) ++counts[qint64(std::lround(frame.ownDelay * 1000))];
    qint64 best = qint64(defaultDelay * 1000);
    int most = 0;
    for (auto it = counts.cbegin(); it != counts.cend(); ++it)
        if (it.value() > most || (it.value() == most && it.key() < best)) most = it.value(), best = it.key();
    return best / 1000.0;
}

QImage frameImage(const Layer& layer, int index) {
    const auto source = sourceOf(layer);
    const QSize size = grid(layer, *source);
    QImage image;
    if (const QString file = paintedFile(record(layer), index); !file.isEmpty())
        image = QImage::fromData(layer.extraFiles.value(file), "PNG").convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (image.isNull())
        for (const Frame& frame : frames(layer))
            if (frame.index == index) image = source->frames.value(frame.sourceIndex);
    if (!image.isNull() && size.isValid() && image.size() != size)
        image = image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return image;
}

QImage thumbnail(const Layer& layer, int index, int side) {
    const QImage image = frameImage(layer, index);
    return image.isNull() ? image : image.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

void storeSelected(Layer& layer) {
    if (!isAnimated(layer) || layer.image.isNull()) return;
    const int index = selectedFrame(layer);
    const QImage shown = frameImage(layer, index);
    if (shown.cacheKey() == layer.image.cacheKey() || shown == layer.image) return;
    QJsonObject gif = record(layer);
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    layer.image.convertToFormat(QImage::Format_RGBA8888).save(&buffer, "PNG");
    const QString file = frameFile(layer, index);
    layer.extraFiles.insert(file, png);
    QJsonArray painted;
    for (const QJsonValue& value : gif.value(QStringLiteral("framePixels")).toArray())
        if (value.toObject().value(QStringLiteral("index")).toInt(-1) != index) painted.append(value);
    painted.append(QJsonObject{{QStringLiteral("index"), index}, {QStringLiteral("imageFile"), file}});
    gif.insert(QStringLiteral("framePixels"), painted);
    setRecord(layer, gif);
}

bool select(Layer& layer, int index) {
    if (!isAnimated(layer)) return false;
    const QList<Frame> all = frames(layer);
    if (std::none_of(all.cbegin(), all.cend(), [&](const Frame& f) { return f.index == index; })) return false;
    storeSelected(layer);
    QJsonObject gif = record(layer);
    gif.insert(QStringLiteral("selectedFrameIndex"), index);
    setRecord(layer, gif);
    const QImage image = frameImage(layer, index);
    if (!image.isNull()) layer.image = image;
    return true;
}

std::optional<int> duplicate(Layer& layer, int index) {
    QList<Frame> order = frames(layer);
    const auto at = std::find_if(order.begin(), order.end(), [&](const Frame& f) { return f.index == index; });
    if (at == order.end() || order.size() >= maxFrames) return std::nullopt;
    storeSelected(layer);
    const auto source = sourceOf(layer);
    QSet<int> used;
    for (const Frame& frame : order) used.insert(frame.index);
    int fresh = int(source->frames.size());
    while (used.contains(fresh)) ++fresh;
    if (fresh >= maxFrames * 2) return std::nullopt;
    Frame copy = *at;
    copy.index = fresh;
    order.insert(std::distance(order.begin(), at) + 1, copy);
    QJsonObject gif = record(layer);
    writeOrder(gif, order);
    if (const QString file = paintedFile(gif, index); !file.isEmpty()) {
        const QString copied = frameFile(layer, fresh);
        layer.extraFiles.insert(copied, layer.extraFiles.value(file));
        QJsonArray painted = gif.value(QStringLiteral("framePixels")).toArray();
        painted.append(QJsonObject{{QStringLiteral("index"), fresh}, {QStringLiteral("imageFile"), copied}});
        gif.insert(QStringLiteral("framePixels"), painted);
    }
    QHash<int, double> delays = frameDelays(gif);
    if (delays.contains(index)) {
        delays.insert(fresh, delays.value(index));
        setFrameDelays(gif, delays);
    }
    setRecord(layer, gif);
    select(layer, fresh);
    return fresh;
}

bool remove(Layer& layer, int index) {
    QList<Frame> order = frames(layer);
    const auto at = std::find_if(order.begin(), order.end(), [&](const Frame& f) { return f.index == index; });
    if (at == order.end() || order.size() < 2) return false;
    storeSelected(layer);
    const qsizetype position = std::distance(order.begin(), at);
    const int selected = selectedFrame(layer);
    order.removeAt(position);
    QJsonObject gif = record(layer);
    const auto source = sourceOf(layer);
    if (index < source->frames.size()) {
        QJsonArray deleted = gif.value(QStringLiteral("deletedFrameIndices")).toArray();
        deleted.append(index);
        gif.insert(QStringLiteral("deletedFrameIndices"), deleted);
    }
    if (gif.contains(QStringLiteral("frameOrder"))) writeOrder(gif, order);
    if (const QString file = paintedFile(gif, index); !file.isEmpty()) {
        layer.extraFiles.remove(file);
        QJsonArray painted;
        for (const QJsonValue& value : gif.value(QStringLiteral("framePixels")).toArray())
            if (value.toObject().value(QStringLiteral("index")).toInt(-1) != index) painted.append(value);
        gif.insert(QStringLiteral("framePixels"), painted);
    }
    QHash<int, double> delays = frameDelays(gif);
    if (delays.remove(index)) setFrameDelays(gif, delays);
    // The frame after it shows next, or the new last one.
    const int next = selected != index ? selected : order.value(std::min(position, order.size() - 1)).index;
    gif.insert(QStringLiteral("selectedFrameIndex"), next);
    setRecord(layer, gif);
    const QImage image = frameImage(layer, next);
    if (!image.isNull()) layer.image = image;
    return true;
}

void setTiming(Layer& layer, bool uniform, double seconds) {
    if (!isAnimated(layer)) return;
    QJsonObject gif = record(layer);
    QJsonObject timing = gif.value(QStringLiteral("timing")).toObject();
    timing.insert(QStringLiteral("mode"), uniform ? uniformMode : perFrameMode);
    if (uniform) timing.insert(QStringLiteral("uniformDelay"), std::clamp(seconds, minimumDelay, maximumDelay));
    else if (!timing.contains(QStringLiteral("uniformDelay"))) timing.insert(QStringLiteral("uniformDelay"), defaultDelay);
    if (!timing.contains(QStringLiteral("frameDelays"))) timing.insert(QStringLiteral("frameDelays"), QJsonArray());
    gif.insert(QStringLiteral("timing"), timing);
    setRecord(layer, gif);
}

std::optional<Layer> makeLayer(const QByteArray& bytes, const QString& name, QString* error) {
    const auto source = decode(bytes);
    if (source->frames.size() < 2) {
        if (error) *error = source->frames.isEmpty() ? QStringLiteral("The image could not be read. It may be damaged or unavailable.")
                                                     : QString();
        return std::nullopt;
    }
    Layer layer;
    layer.id = QUuid::createUuid();
    layer.name = name.trimmed().isEmpty() ? QStringLiteral("Layer") : name;
    layer.image = source->frames.first();
    layer.transform.size = QSizeF(layer.image.size());
    const QString file = idString(layer.id) + QStringLiteral(".gif");
    layer.extraFiles.insert(file, bytes);
    QJsonObject gif{{QStringLiteral("sourceFile"), file}, {QStringLiteral("selectedFrameIndex"), 0}};
    setRecord(layer, gif);
    setTiming(layer, false, defaultDelay);
    // One delay for all, the GIF's usual one, as the original starts.
    QJsonObject withUniform = record(layer);
    QJsonObject timing = withUniform.value(QStringLiteral("timing")).toObject();
    timing.insert(QStringLiteral("uniformDelay"), uniformDelay(layer));
    withUniform.insert(QStringLiteral("timing"), timing);
    setRecord(layer, withUniform);
    return layer;
}

// MARK: Encoding

namespace {

struct Box {
    QList<int> buckets; // 5-bit-per-channel color buckets.
};

// Median cut over the frame's colors, to at most `count` colors.
QList<QRgb> palette(const QHash<int, int>& histogram, int count) {
    QList<QList<int>> boxes{histogram.keys()};
    const auto channel = [](int bucket, int c) { return (bucket >> (10 - c * 5)) & 31; };
    while (boxes.size() < count) {
        int best = -1, bestRange = 0, bestChannel = 0;
        for (int b = 0; b < boxes.size(); ++b) {
            if (boxes[b].size() < 2) continue;
            for (int c = 0; c < 3; ++c) {
                int low = 31, high = 0;
                for (int bucket : boxes[b]) low = std::min(low, channel(bucket, c)), high = std::max(high, channel(bucket, c));
                if (high - low > bestRange) bestRange = high - low, best = b, bestChannel = c;
            }
        }
        if (best < 0) break;
        QList<int> box = boxes.takeAt(best);
        std::sort(box.begin(), box.end(), [&](int a, int b) { return channel(a, bestChannel) < channel(b, bestChannel); });
        qint64 total = 0;
        for (int bucket : box) total += histogram.value(bucket);
        qint64 running = 0;
        qsizetype split = 1;
        for (qsizetype i = 0; i < box.size() - 1; ++i) {
            running += histogram.value(box[i]);
            split = i + 1;
            if (running * 2 >= total) break;
        }
        boxes.append(box.mid(0, split));
        boxes.append(box.mid(split));
    }
    QList<QRgb> colors;
    for (const QList<int>& box : boxes) {
        qint64 r = 0, g = 0, b = 0, n = 0;
        for (int bucket : box) {
            const qint64 weight = histogram.value(bucket);
            r += (channel(bucket, 0) * 255 / 31) * weight, g += (channel(bucket, 1) * 255 / 31) * weight,
                b += (channel(bucket, 2) * 255 / 31) * weight, n += weight;
        }
        if (n) colors.append(qRgb(int(r / n), int(g / n), int(b / n)));
    }
    return colors;
}

struct BitWriter {
    QByteArray bytes;
    quint32 buffer = 0;
    int bits = 0;
    void write(int code, int size) {
        buffer |= quint32(code) << bits;
        bits += size;
        while (bits >= 8) {
            bytes.append(char(buffer & 0xff));
            buffer >>= 8;
            bits -= 8;
        }
    }
    void flush() {
        if (bits > 0) bytes.append(char(buffer & 0xff));
        buffer = 0, bits = 0;
    }
};

QByteArray lzw(const QByteArray& indices) {
    constexpr int minimum = 8, clear = 1 << minimum, end = clear + 1;
    BitWriter out;
    QHash<int, int> table;
    int size = minimum + 1, next = end + 1;
    out.write(clear, size);
    if (indices.isEmpty()) {
        out.write(end, size);
        out.flush();
        return out.bytes;
    }
    int prefix = quint8(indices[0]);
    for (qsizetype i = 1; i < indices.size(); ++i) {
        const int symbol = quint8(indices[i]);
        const int key = (prefix << 8) | symbol;
        const auto found = table.constFind(key);
        if (found != table.constEnd()) {
            prefix = *found;
            continue;
        }
        out.write(prefix, size);
        if (next < 4096) {
            table.insert(key, next);
            if (next == (1 << size) && size < 12) ++size;
            ++next;
        } else {
            out.write(clear, size);
            table.clear();
            size = minimum + 1;
            next = end + 1;
        }
        prefix = symbol;
    }
    out.write(prefix, size);
    // The decoder grows its code size one code later than the encoder's table: match it before the end code.
    if (next == (1 << size) && size < 12) ++size;
    out.write(end, size);
    out.flush();
    return out.bytes;
}

void le16(QByteArray& out, int value) {
    out.append(char(value & 0xff));
    out.append(char((value >> 8) & 0xff));
}

} // namespace

QByteArray encode(const QList<QImage>& frames, const QList<double>& delays, bool loopsForever) {
    if (frames.isEmpty()) return {};
    const QSize size = frames.first().size();
    QByteArray out("GIF89a");
    le16(out, size.width());
    le16(out, size.height());
    out.append(char(0)), out.append(char(0)), out.append(char(0));
    // Loop forever; without the extension a GIF plays once.
    if (loopsForever) out.append("\x21\xFF\x0B" "NETSCAPE2.0" "\x03\x01\x00\x00\x00", 19);
    for (qsizetype f = 0; f < frames.size(); ++f) {
        const QImage image = frames[f].convertToFormat(QImage::Format_RGBA8888).scaled(size);
        QHash<int, int> histogram;
        bool transparent = false;
        for (int y = 0; y < image.height(); ++y) {
            const uchar* row = image.constScanLine(y);
            for (int x = 0; x < image.width(); ++x) {
                const uchar* p = row + x * 4;
                if (p[3] < 128) {
                    transparent = true;
                    continue;
                }
                ++histogram[((p[0] >> 3) << 10) | ((p[1] >> 3) << 5) | (p[2] >> 3)];
            }
        }
        QList<QRgb> colors = palette(histogram, transparent ? 255 : 256);
        if (colors.isEmpty()) colors.append(qRgb(0, 0, 0));
        const int clearIndex = transparent ? int(colors.size()) : -1;
        // Each used bucket's nearest color.
        QHash<int, int> nearest;
        for (auto it = histogram.cbegin(); it != histogram.cend(); ++it) {
            const int bucket = it.key();
            const int r = ((bucket >> 10) & 31) * 255 / 31, g = ((bucket >> 5) & 31) * 255 / 31, b = (bucket & 31) * 255 / 31;
            int best = 0, bestDistance = INT_MAX;
            for (int i = 0; i < colors.size(); ++i) {
                const int dr = qRed(colors[i]) - r, dg = qGreen(colors[i]) - g, db = qBlue(colors[i]) - b;
                const int distance = dr * dr + dg * dg + db * db;
                if (distance < bestDistance) bestDistance = distance, best = i;
            }
            nearest.insert(bucket, best);
        }
        QByteArray indices;
        indices.reserve(qsizetype(image.width()) * image.height());
        for (int y = 0; y < image.height(); ++y) {
            const uchar* row = image.constScanLine(y);
            for (int x = 0; x < image.width(); ++x) {
                const uchar* p = row + x * 4;
                indices.append(char(p[3] < 128 ? clearIndex : nearest.value(((p[0] >> 3) << 10) | ((p[1] >> 3) << 5) | (p[2] >> 3))));
            }
        }
        // Graphic control: restore to background between frames, so clear pixels stay clear; delay in hundredths.
        out.append("\x21\xF9\x04", 3);
        out.append(char((2 << 2) | (transparent ? 1 : 0)));
        le16(out, int(std::clamp(std::lround(delays.value(f, defaultDelay) * 100), 2L, 65535L)));
        out.append(char(transparent ? clearIndex : 0));
        out.append(char(0));
        out.append(char(0x2C));
        le16(out, 0), le16(out, 0), le16(out, size.width()), le16(out, size.height());
        out.append(char(0x80 | 7)); // A local table of 256.
        for (int i = 0; i < 256; ++i) {
            const QRgb color = colors.value(i, qRgb(0, 0, 0));
            out.append(char(qRed(color))), out.append(char(qGreen(color))), out.append(char(qBlue(color)));
        }
        out.append(char(8));
        const QByteArray data = lzw(indices);
        for (qsizetype i = 0; i < data.size(); i += 255) {
            const QByteArray block = data.mid(i, 255);
            out.append(char(block.size()));
            out.append(block);
        }
        out.append(char(0));
    }
    out.append(char(0x3B));
    return out;
}

} // namespace pe::Gif
