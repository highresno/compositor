#include "document/ImageExport.h"
#include "document/VectorExport.h"
#include "document/InkFiles.h"
#include "document/PsdExport.h"

#include "document/Flatten.h"
#include "document/Gif.h"
#include "document/Hdr.h"

#include <QBuffer>
#include <QImageWriter>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QSet>
#include <QtEndian>
#include <array>
#include <cmath>

namespace pe {

QString exportFormatName(ExportFormat format) {
    switch (format) {
    case ExportFormat::PNG: return QStringLiteral("PNG");
    case ExportFormat::JPEG: return QStringLiteral("JPEG");
    case ExportFormat::TIFF: return QStringLiteral("TIFF");
    case ExportFormat::PDF: return QStringLiteral("PDF");
    case ExportFormat::ChannelPack: return QStringLiteral("Channel Pack");
    case ExportFormat::GIF: return QStringLiteral("GIF");
    case ExportFormat::EXR: return QStringLiteral("EXR");
    case ExportFormat::PSD: return QStringLiteral("PSD");
    case ExportFormat::SVG: return QStringLiteral("SVG");
    case ExportFormat::AI: return QStringLiteral("Illustrator");
    case ExportFormat::EPS: return QStringLiteral("EPS");
    }
    return {};
}

QString exportFormatExtension(ExportFormat format) {
    switch (format) {
    case ExportFormat::PNG:
    case ExportFormat::ChannelPack: return QStringLiteral("png");
    case ExportFormat::JPEG: return QStringLiteral("jpg");
    case ExportFormat::TIFF: return QStringLiteral("tiff");
    case ExportFormat::PDF: return QStringLiteral("pdf");
    case ExportFormat::GIF: return QStringLiteral("gif");
    case ExportFormat::EXR: return QStringLiteral("exr");
    case ExportFormat::PSD: return QStringLiteral("psd");
    case ExportFormat::SVG: return QStringLiteral("svg");
    case ExportFormat::AI: return QStringLiteral("ai");
    case ExportFormat::EPS: return QStringLiteral("eps");
    }
    return {};
}

QList<ExportFormat> exportFormats() {
    return {ExportFormat::JPEG, ExportFormat::PNG, ExportFormat::TIFF, ExportFormat::PDF, ExportFormat::GIF, ExportFormat::EXR, ExportFormat::ChannelPack,
            ExportFormat::PSD, ExportFormat::SVG, ExportFormat::AI, ExportFormat::EPS};
}

bool keepsPaths(ExportFormat format) {
    return format == ExportFormat::SVG || format == ExportFormat::AI || format == ExportFormat::EPS || format == ExportFormat::PDF;
}

bool takesCmyk(ExportFormat format) {
    return format == ExportFormat::JPEG || format == ExportFormat::TIFF || format == ExportFormat::PDF;
}

bool canExportExr(const Document& document) { return Hdr::available() && hasHdrLayers(document); }

bool canExportGif(const Document&) { return true; }

QString gifSummary(const Document& document) {
    const auto top = std::find_if(document.layers.crbegin(), document.layers.crend(), [](const Layer& l) { return Gif::isAnimated(l); });
    if (top == document.layers.crend()) return QObject::tr("1 frame · Still canvas");
    const QList<Gif::Frame> frames = Gif::frames(*top);
    double seconds = 0;
    for (const Gif::Frame& frame : frames) seconds += frame.delay;
    const QString count = frames.size() == 1 ? QObject::tr("1 frame") : QObject::tr("%1 frames").arg(frames.size());
    return QObject::tr("%1 · %2 s").arg(count, QLocale().toString(std::round(seconds * 100) / 100, 'g', 6));
}

std::optional<ExportFormat> exportFormatNamed(const QString& name) {
    for (ExportFormat format : exportFormats())
        if (exportFormatName(format) == name) return format;
    return std::nullopt;
}

namespace {

void appendBig(QByteArray& bytes, quint32 value) {
    char buffer[4];
    qToBigEndian(value, buffer);
    bytes.append(buffer, 4);
}

quint32 crc32(const QByteArray& bytes) {
    static const std::array<quint32, 256> table = [] {
        std::array<quint32, 256> result{};
        for (quint32 index = 0; index < 256; ++index) {
            quint32 crc = index;
            for (int bit = 0; bit < 8; ++bit) crc = crc & 1 ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
            result[index] = crc;
        }
        return result;
    }();
    quint32 crc = 0xFFFFFFFFu;
    for (const char byte : bytes) crc = table[(crc ^ quint8(byte)) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

// zlib's stream (header, deflate, Adler-32): qCompress puts the uncompressed length in front of it.
QByteArray zlibStream(const QByteArray& raw) { return qCompress(raw, 6).mid(4); }

QImage straight(const QImage& image) {
    return image.format() == QImage::Format_RGBA8888 ? image : image.convertToFormat(QImage::Format_RGBA8888);
}

QImage resized(const QImage& image, int width, int height) {
    if (image.width() == width && image.height() == height) return image;
    return image.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

// Over a solid color, for the formats without transparency.
QImage over(const QImage& image, const QColor& background) {
    QImage result(image.size(), QImage::Format_RGB32);
    QColor fill = background;
    fill.setAlpha(255);
    result.fill(fill);
    QPainter painter(&result);
    painter.drawImage(0, 0, image);
    painter.end();
    return result;
}

void setResolution(QImage& image, double resolution) {
    const int perMeter = int(std::lround(std::max(1.0, resolution) / 0.0254));
    image.setDotsPerMeterX(perMeter);
    image.setDotsPerMeterY(perMeter);
}

// How bright each pixel looks, drawn over black so transparency counts as black (ChannelPack.gray).
QByteArray gray(const QImage& image) {
    const QImage opaque = over(image, Qt::black).convertToFormat(QImage::Format_RGBA8888);
    QByteArray plane(qsizetype(opaque.width()) * opaque.height(), Qt::Uninitialized);
    for (int y = 0; y < opaque.height(); ++y) {
        const uchar* row = opaque.constScanLine(y);
        for (int x = 0; x < opaque.width(); ++x) {
            const double value = 0.2126 * row[x * 4] + 0.7152 * row[x * 4 + 1] + 0.0722 * row[x * 4 + 2];
            plane[qsizetype(y) * opaque.width() + x] = char(quint8(std::min(255, int(std::lround(value)))));
        }
    }
    return plane;
}

} // namespace

QByteArray ImageExport::straightPng(const QImage& source, double resolution) {
    const QImage image = straight(source);
    const int width = image.width(), height = image.height();
    QByteArray raw;
    raw.reserve((qsizetype(width) * 4 + 1) * height);
    for (int y = 0; y < height; ++y) {
        raw.append(char(0)); // No filter.
        raw.append(reinterpret_cast<const char*>(image.constScanLine(y)), qsizetype(width) * 4);
    }
    QByteArray file("\x89PNG\r\n\x1a\n", 8);
    const auto chunk = [&](const char* type, const QByteArray& payload) {
        appendBig(file, quint32(payload.size()));
        const QByteArray body = QByteArray(type, 4) + payload;
        file.append(body);
        appendBig(file, crc32(body));
    };
    QByteArray header;
    appendBig(header, quint32(width));
    appendBig(header, quint32(height));
    header.append("\x08\x06\x00\x00\x00", 5); // 8 bits a channel, RGBA, no interlacing.
    chunk("IHDR", header);
    chunk("sRGB", QByteArray(1, '\0'));
    QByteArray physical;
    const quint32 perMeter = quint32(std::max(1.0, std::round(resolution / 0.0254)));
    appendBig(physical, perMeter);
    appendBig(physical, perMeter);
    physical.append(char(1));
    chunk("pHYs", physical);
    chunk("IDAT", zlibStream(raw));
    chunk("IEND", {});
    return file;
}

// Baseline TIFF, little-endian: one strip of straight RGBA, deflated with horizontal differencing, at `resolution`.
QByteArray ImageExport::tiff(const QImage& source, double resolution) {
    const QImage image = straight(source);
    const int width = image.width(), height = image.height();
    QByteArray raw;
    raw.reserve(qsizetype(width) * height * 4);
    for (int y = 0; y < height; ++y) {
        const uchar* row = image.constScanLine(y);
        QByteArray line(reinterpret_cast<const char*>(row), qsizetype(width) * 4);
        for (int x = width - 1; x > 0; --x)
            for (int c = 0; c < 4; ++c) line[x * 4 + c] = char(quint8(row[x * 4 + c] - row[(x - 1) * 4 + c]));
        raw.append(line);
    }
    const QByteArray strip = zlibStream(raw);

    struct Entry {
        quint16 tag, type;
        quint32 count, value;
    };
    enum : quint16 { Short = 3, Long = 4, Rational = 5 };
    constexpr int entryCount = 15;
    const quint32 ifdOffset = 8;
    const quint32 ifdSize = 2 + entryCount * 12 + 4;
    const quint32 bitsOffset = ifdOffset + ifdSize;           // 4 shorts.
    const quint32 resolutionOffset = bitsOffset + 8;          // 2 rationals.
    const quint32 stripOffset = resolutionOffset + 16;
    const quint32 dpi = quint32(std::lround(std::max(1.0, resolution) * 100));
    const Entry entries[entryCount] = {
        {256, Long, 1, quint32(width)},
        {257, Long, 1, quint32(height)},
        {258, Short, 4, bitsOffset},
        {259, Short, 1, 8},                 // Deflate.
        {262, Short, 1, 2},                 // RGB.
        {273, Long, 1, stripOffset},
        {277, Short, 1, 4},
        {278, Long, 1, quint32(height)},
        {279, Long, 1, quint32(strip.size())},
        {282, Rational, 1, resolutionOffset},
        {283, Rational, 1, resolutionOffset + 8},
        {284, Short, 1, 1},                 // Chunky.
        {296, Short, 1, 2},                 // Inches.
        {317, Short, 1, 2},                 // Horizontal differencing.
        {338, Short, 1, 2},                 // Unassociated alpha.
    };
    QByteArray file;
    const auto u16 = [&](quint16 value) {
        char buffer[2];
        qToLittleEndian(value, buffer);
        file.append(buffer, 2);
    };
    const auto u32 = [&](quint32 value) {
        char buffer[4];
        qToLittleEndian(value, buffer);
        file.append(buffer, 4);
    };
    file.append("II", 2);
    u16(42);
    u32(ifdOffset);
    u16(entryCount);
    for (const Entry& entry : entries) {
        u16(entry.tag);
        u16(entry.type);
        u32(entry.count);
        // A single short sits in the first two bytes of the value.
        if (entry.type == Short && entry.count == 1) {
            u16(quint16(entry.value));
            u16(0);
        } else {
            u32(entry.value);
        }
    }
    u32(0); // No more directories.
    for (int i = 0; i < 4; ++i) u16(8);
    u32(dpi);
    u32(100);
    u32(dpi);
    u32(100);
    file.append(strip);
    return file;
}

QSize ImageExport::scaledSize(QSize canvas, double scale) {
    const double clamped = std::min(largestScale(canvas), std::max(0.01, std::isfinite(scale) ? scale : 1.0));
    return QSize(std::max(1, int(std::lround(canvas.width() * clamped))), std::max(1, int(std::lround(canvas.height() * clamped))));
}

double ImageExport::largestScale(QSize canvas) {
    if (canvas.isEmpty()) return 1;
    return std::min(double(DocumentLimits::maxSide) / std::max(canvas.width(), canvas.height()),
                    std::sqrt(double(DocumentLimits::maxSurfacePixels) / (double(canvas.width()) * canvas.height())));
}

ChannelSource ImageExport::defaultChannelSource(int channel, const Document& document) {
    static const QList<QStringList> names = {{QStringLiteral("r"), QStringLiteral("red")},
                                             {QStringLiteral("g"), QStringLiteral("green")},
                                             {QStringLiteral("b"), QStringLiteral("blue")},
                                             {QStringLiteral("a"), QStringLiteral("alpha")}};
    for (qsizetype index = document.layers.size() - 1; index >= 0; --index) {
        const Layer& layer = document.layers[index];
        if (names.value(channel).contains(layer.name.trimmed().toLower())) return {ChannelSource::Layer, layer.id};
    }
    return {channel == 3 ? ChannelSource::White : ChannelSource::Black, {}};
}

Document ImageExport::isolating(const QUuid& id, const Document& document) {
    QHash<QUuid, QUuid> parents;
    for (const Layer& layer : document.layers) parents.insert(layer.id, layer.parentID);
    QSet<QUuid> ancestors{id};
    for (QUuid parent = parents.value(id); !parent.isNull(); parent = parents.value(parent)) ancestors.insert(parent);
    const auto inside = [&](const QUuid& layer) {
        for (QUuid parent = parents.value(layer); !parent.isNull(); parent = parents.value(parent))
            if (parent == id) return true;
        return false;
    };
    Document result = document;
    for (Layer& layer : result.layers) {
        if (ancestors.contains(layer.id)) layer.visible = true;
        else if (!inside(layer.id)) layer.visible = false;
    }
    return result;
}

ExportResult ImageExport::encode(const Document& document, const QImage& flattened, const ExportSettings& settings) {
    ExportResult result;
    const int width = settings.width > 0 ? settings.width : flattened.width();
    const int height = settings.height > 0 ? settings.height : flattened.height();
    if (width < 1 || height < 1 || width > DocumentLimits::maxSide || height > DocumentLimits::maxSide ||
        qint64(width) * height > DocumentLimits::maxSurfacePixels) {
        result.error = QObject::tr("Image export supports canvases up to %1 megapixels and %2 pixels per side.")
                           .arg(DocumentLimits::maxSurfacePixels / 1000000)
                           .arg(QLocale().toString(DocumentLimits::maxSide));
        return result;
    }
    const double resolution = document.resolution > 0 ? document.resolution : 72;
    QImage sized = settings.format == ExportFormat::ChannelPack || settings.format == ExportFormat::PSD || settings.format == ExportFormat::EXR
                       ? QImage()
                       : resized(flattened, width, height);
    if (settings.cmyk && takesCmyk(settings.format)) {
        // Through the profile into its inks, over the background (ink has no transparency; paper shows).
        const Cmyk::InkImage ink = Cmyk::convert(sized, *settings.cmyk, settings.background);
        if (ink.isNull()) {
            result.error = QObject::tr("The image could not be converted to CMYK.");
            return result;
        }
        result.data = settings.format == ExportFormat::JPEG ? InkFiles::jpeg(ink, settings.quality, settings.cmyk->data)
                    : settings.format == ExportFormat::TIFF ? InkFiles::tiff(ink, settings.cmyk->data, resolution)
                                                            : InkFiles::pdf(ink, settings.cmyk->data, resolution);
        // As the inks print, through the profile back to the screen.
        result.preview = Cmyk::toRgb(ink, *settings.cmyk);
        return result;
    }
    switch (settings.format) {
    case ExportFormat::PSD: {
        const PsdExport::Result written = PsdExport::write(document);
        result.data = written.data;
        result.preview = written.preview;
        result.error = written.error;
        break;
    }
    case ExportFormat::EXR: {
        // Merged in floats, light past white kept; the preview as the screen shows it.
        const QImage light = flattenDocumentHdr(document);
        const QImage scaled = light.size() == QSize(width, height) ? light
                                                                 : light.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        result.data = Hdr::exportExr(scaled, &result.error);
        result.preview = scaled.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        if (result.data.isEmpty() && result.error.isEmpty()) result.error = QObject::tr("The image could not be encoded.");
        break;
    }
    case ExportFormat::GIF: {
        // Every frame of the top GIF layer, the rest of the document as it is around it; without one, the canvas.
        const auto top = std::find_if(document.layers.crbegin(), document.layers.crend(), [](const Layer& l) { return Gif::isAnimated(l); });
        QList<QImage> frames;
        QList<double> delays;
        const auto add = [&](const QImage& flat, double delay) {
            const QImage frame = resized(flat, width, height);
            frames.append((settings.gifKeepsTransparency ? frame : over(frame, settings.background)).convertToFormat(QImage::Format_RGBA8888));
            delays.append(delay);
        };
        if (top == document.layers.crend()) {
            add(flattened, Gif::defaultDelay);
        } else {
            for (const Gif::Frame& frame : Gif::frames(*top)) {
                Document copy = document;
                Layer* layer = copy.layer(top->id);
                Gif::select(*layer, frame.index);
                add(flattenDocument(copy), frame.delay);
            }
        }
        result.data = Gif::encode(frames, delays, settings.gifLoopsForever);
        result.preview = frames.value(0);
        if (result.data.isEmpty()) result.error = QObject::tr("The image could not be encoded.");
        break;
    }
    case ExportFormat::PNG: {
        // 16 bits a channel: the merge made again at 16 bits.
        if (settings.sixteenBit && hasDeepLayers(document)) sized = resized(flattenDocumentDeep(document), width, height);
        QImage image = sized.convertToFormat(sized.depth() > 32 ? QImage::Format_RGBA64 : QImage::Format_RGBA8888);
        setResolution(image, resolution);
        QBuffer buffer(&result.data);
        buffer.open(QIODevice::WriteOnly);
        QImageWriter writer(&buffer, "png");
        if (!writer.write(image)) result.error = QObject::tr("The image could not be encoded.");
        result.preview = sized;
        break;
    }
    case ExportFormat::JPEG: {
        QImage image = over(sized, settings.background);
        setResolution(image, resolution);
        QBuffer buffer(&result.data);
        buffer.open(QIODevice::WriteOnly);
        QImageWriter writer(&buffer, "jpeg");
        writer.setQuality(int(std::lround(std::clamp(settings.quality, 0.0, 1.0) * 100)));
        writer.setOptimizedWrite(true);
        if (!writer.write(image)) {
            result.error = QObject::tr("The image could not be encoded.");
            break;
        }
        // Decoded again, so the preview shows the compression as it is.
        result.preview = QImage::fromData(result.data, "jpeg");
        break;
    }
    case ExportFormat::TIFF:
        result.data = tiff(sized, resolution);
        result.preview = sized;
        break;
    case ExportFormat::SVG:
        result.data = VectorExport::svg(document, QSize(width, height));
        result.preview = sized;
        break;
    case ExportFormat::EPS:
        result.data = VectorExport::eps(document);
        result.preview = sized;
        break;
    case ExportFormat::AI:
        // Illustrator opens a PDF saved as .ai as its own file (its PDF-compatible form): paths stay paths.
        result.data = VectorExport::pdf(document, QSize(width, height), std::nullopt);
        result.preview = sized;
        break;
    case ExportFormat::PDF: {
        if (VectorExport::hasPaths(document)) {
            result.data = VectorExport::pdf(document, QSize(width, height), settings.background);
            result.preview = over(sized, settings.background);
            break;
        }
        // The page is the picture at the document's resolution, filled with the background under it.
        QBuffer buffer(&result.data);
        buffer.open(QIODevice::WriteOnly);
        QPdfWriter writer(&buffer);
        writer.setCreator(QStringLiteral("PhotoEditor"));
        writer.setResolution(int(std::lround(resolution)));
        const QSizeF points(width * 72.0 / resolution, height * 72.0 / resolution);
        writer.setPageSize(QPageSize(points, QPageSize::Point, {}, QPageSize::ExactMatch));
        writer.setPageMargins(QMarginsF(0, 0, 0, 0));
        QPainter painter(&writer);
        const QRect page(0, 0, width, height);
        QColor fill = settings.background;
        fill.setAlpha(255);
        painter.fillRect(page, fill);
        painter.drawImage(page, sized);
        painter.end();
        result.preview = over(sized, settings.background);
        break;
    }
    case ExportFormat::ChannelPack: {
        if (settings.channels.size() != 4) {
            result.error = QObject::tr("Choose what fills each channel.");
            break;
        }
        QList<QByteArray> planes;
        QHash<QUuid, QByteArray> rendered;
        for (const ChannelSource& source : settings.channels) {
            if (source.kind != ChannelSource::Layer) {
                planes.append(QByteArray(qsizetype(width) * height, source.kind == ChannelSource::White ? char(255) : char(0)));
                continue;
            }
            if (!rendered.contains(source.layer))
                rendered.insert(source.layer, gray(resized(flattenDocument(isolating(source.layer, document)), width, height)));
            planes.append(rendered.value(source.layer));
        }
        QImage packed(width, height, QImage::Format_RGBA8888);
        for (int y = 0; y < height; ++y) {
            uchar* row = packed.scanLine(y);
            for (int x = 0; x < width; ++x)
                for (int c = 0; c < 4; ++c) row[x * 4 + c] = uchar(planes[c][qsizetype(y) * width + x]);
        }
        result.data = straightPng(packed, resolution);
        // Its color channels, which the alpha would hide.
        result.preview = packed.convertToFormat(QImage::Format_RGBX8888);
        break;
    }
    }
    return result;
}

QByteArray ImageExport::layerPng(const Document& document, const QUuid& id) {
    const QImage flat = flattenDocument(isolating(id, document)).convertToFormat(QImage::Format_RGBA8888);
    int left = flat.width(), top = flat.height(), right = -1, bottom = -1;
    for (int y = 0; y < flat.height(); ++y) {
        const uchar* row = flat.constScanLine(y);
        for (int x = 0; x < flat.width(); ++x)
            if (row[x * 4 + 3]) {
                left = std::min(left, x), right = std::max(right, x);
                top = std::min(top, y), bottom = std::max(bottom, y);
            }
    }
    if (right < 0) return {};
    return straightPng(flat.copy(QRect(QPoint(left, top), QPoint(right, bottom))), document.resolution);
}

QList<QImage> ImageExport::splitChannels(const QImage& image) {
    const QImage straight = image.convertToFormat(QImage::Format_RGBA8888);
    QList<QImage> planes;
    for (int channel = 0; channel < 4; ++channel) {
        QImage plane(straight.size(), QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < straight.height(); ++y) {
            const uchar* in = straight.constScanLine(y);
            uchar* out = plane.scanLine(y);
            for (int x = 0; x < straight.width(); ++x) {
                const uchar value = in[x * 4 + channel];
                out[x * 4] = out[x * 4 + 1] = out[x * 4 + 2] = value;
                out[x * 4 + 3] = 255;
            }
        }
        planes.append(plane);
    }
    return planes;
}

} // namespace pe
