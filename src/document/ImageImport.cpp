#include "document/ImageImport.h"

#include "document/Hdr.h"

#include "document/Document.h"

#include <QFile>
#include <QFileInfo>
#include <QColorSpace>
#include <QImageReader>
#include <QMap>
#include <QPainter>
#include <QSet>
#include <QSvgRenderer>

#include <cmath>

#ifdef PE_HAS_PDF
#include <QPdfDocument>
#endif
#ifdef PE_HAS_HEIF
#include <libheif/heif.h>
#endif
#ifdef PE_HAS_LIBRAW
#include <libraw/libraw.h>
#endif
#ifdef PE_HAS_WIC
#define NOMINMAX
#include <wincodec.h>
#include <windows.h>
#endif

namespace pe::ImageImport {

namespace {

const QSet<QString>& rawExtensions() {
    static const QSet<QString> extensions{
        QStringLiteral("3fr"), QStringLiteral("arw"), QStringLiteral("cr2"), QStringLiteral("cr3"), QStringLiteral("crw"),
        QStringLiteral("dcr"), QStringLiteral("dng"), QStringLiteral("erf"), QStringLiteral("iiq"), QStringLiteral("k25"),
        QStringLiteral("kdc"), QStringLiteral("mef"), QStringLiteral("mos"), QStringLiteral("mrw"), QStringLiteral("nef"),
        QStringLiteral("nrw"), QStringLiteral("orf"), QStringLiteral("pef"), QStringLiteral("raf"), QStringLiteral("raw"),
        QStringLiteral("rw2"), QStringLiteral("rwl"), QStringLiteral("sr2"), QStringLiteral("srf"), QStringLiteral("srw"),
        QStringLiteral("x3f")};
    return extensions;
}

QString suffix(const QString& path) { return QFileInfo(path).suffix().toLower(); }

// The ICC profile a JPEG carries in its APP2 "ICC_PROFILE" chunks, joined in order; empty when there's none.
QByteArray jpegProfile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const QByteArray data = file.read(16 * 1024 * 1024);
    if (!data.startsWith("\xFF\xD8")) return {};
    QMap<int, QByteArray> chunks;
    qsizetype at = 2;
    while (at + 4 <= data.size() && uchar(data[at]) == 0xFF) {
        const uchar marker = uchar(data[at + 1]);
        if (marker == 0xDA || marker == 0xD9) break; // The image data: no more markers worth reading.
        const int length = (uchar(data[at + 2]) << 8) | uchar(data[at + 3]);
        if (length < 2 || at + 2 + length > data.size()) break;
        const QByteArray body = data.mid(at + 4, length - 2);
        if (marker == 0xE2 && body.startsWith(QByteArray("ICC_PROFILE\0", 12)) && body.size() > 14) chunks.insert(uchar(body[12]), body.mid(14));
        at += 2 + length;
    }
    QByteArray profile;
    for (const QByteArray& chunk : chunks) profile += chunk;
    return profile;
}

// A CMYK picture to screen color through its own profile, or a generic one (as Photoshop's Working CMYK stands in):
// none when it isn't CMYK. Qt hands CMYK JPEGs and TIFFs over as ink from 6.8 on; older versions convert them itself.
std::optional<std::pair<QImage, CmykProfile>> fromCmyk(const QImage& image, const QString& path) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (image.format() != QImage::Format_CMYK8888) return std::nullopt;
    std::optional<CmykProfile> profile = Cmyk::embedded(image.colorSpace().iccProfile());
    if (!profile && (suffix(path) == QLatin1String("jpg") || suffix(path) == QLatin1String("jpeg"))) profile = Cmyk::embedded(jpegProfile(path));
    if (!profile) profile = Cmyk::chosen();
    if (!profile) return std::nullopt;
    QImage rgb = Cmyk::cmykToRgb(image.constBits(), image.width(), image.height(), image.bytesPerLine(), *profile, false);
    if (rgb.isNull()) return std::nullopt;
    rgb.setDotsPerMeterX(image.dotsPerMeterX());
    rgb.setDotsPerMeterY(image.dotsPerMeterY());
    return std::pair(rgb, *profile);
#else
    Q_UNUSED(image);
    Q_UNUSED(path);
    return std::nullopt;
#endif
}

QString baseName(const QString& path) {
    const QString name = QFileInfo(path).completeBaseName();
    return name.trimmed().isEmpty() ? QStringLiteral("Layer") : name;
}

QImage premultiplied(const QImage& image) {
    return image.convertToFormat(image.depth() > 32 ? QImage::Format_RGBA64_Premultiplied : QImage::Format_RGBA8888_Premultiplied);
}

bool fits(QSize size, qint64 remaining) {
    return size.width() >= 1 && size.height() >= 1 && size.width() <= DocumentLimits::maxSide &&
           size.height() <= DocumentLimits::maxSide && qint64(size.width()) * size.height() <= remaining;
}

const QString tooLarge = QStringLiteral("This import exceeds the document's pixel budget or its %1-pixel side limit.")
                             .arg(DocumentLimits::maxSide);
const QString unreadable = QStringLiteral("The image could not be read. It may be damaged or unavailable.");

QSize fittedSize(QSizeF size, std::optional<QSizeF> fitting, double scaleWithout) {
    const double scale = fitting ? std::min(fitting->width() / size.width(), fitting->height() / size.height()) : scaleWithout;
    return QSize(std::max(1, int(std::lround(size.width() * scale))), std::max(1, int(std::lround(size.height() * scale))));
}

// An SVG drawn once into pixels: fitted to the canvas when there is one, otherwise at the size the file declares. It
// comes in as an ordinary image layer, so it doesn't stay vector.
Result decodeSvg(const QString& path, std::optional<QSizeF> fitting, qint64 remaining) {
    Result result;
    QSvgRenderer renderer(path);
    QSizeF declared = renderer.defaultSize();
    if (!renderer.isValid() || declared.isEmpty()) declared = renderer.viewBoxF().size();
    if (!renderer.isValid() || declared.isEmpty()) return {.error = unreadable};
    const QSize size = fittedSize(declared, fitting, 1);
    if (!fits(size, remaining)) return {.error = tooLarge};
    QImage image(size, QImage::Format_RGBA8888_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    renderer.render(&painter, QRectF(QPointF(), QSizeF(size)));
    painter.end();
    result.pictures.append({image, baseName(path)});
    return result;
}

#ifdef PE_HAS_PDF
// Every page its own layer, page 1 on top: each fitted to the canvas when there is one, otherwise at 300 DPI. Text and
// vectors become pixels, and the paper stays see-through, as in Photoshop.
Result decodePdf(const QString& path, std::optional<QSizeF> fitting, qint64 remaining) {
    QPdfDocument pdf;
    const QPdfDocument::Error error = pdf.load(path);
    if (error == QPdfDocument::Error::IncorrectPassword)
        return {.error = QStringLiteral("This PDF is password-protected. Save an unlocked copy, then import that.")};
    if (error != QPdfDocument::Error::None || pdf.pageCount() < 1) return {.error = unreadable};
    Result result;
    if (!fitting) result.resolution = pdfResolution;
    const QString name = baseName(path);
    for (int page = pdf.pageCount() - 1; page >= 0; --page) {
        const QSizeF points = pdf.pagePointSize(page);
        if (points.isEmpty()) return {.error = unreadable};
        const QSize size = fittedSize(points, fitting, pdfResolution / 72);
        if (!fits(size, remaining)) return {.error = tooLarge};
        remaining -= qint64(size.width()) * size.height();
        QPdfDocumentRenderOptions options;
        options.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
        QImage image = pdf.render(page, size, options);
        if (image.isNull()) return {.error = unreadable};
        result.pictures.append({premultiplied(image), pdf.pageCount() == 1 ? name : QStringLiteral("Page %1").arg(page + 1)});
    }
    return result;
}
#endif

#ifdef PE_HAS_HEIF
// HEIC and HEIF's primary image, at 16 bits when it has more than 8.
QImage decodeHeifImage(const QString& path) {
    heif_context* context = heif_context_alloc();
    QImage result;
    heif_image_handle* handle = nullptr;
    heif_image* image = nullptr;
    if (heif_context_read_from_file(context, QFile::encodeName(path).constData(), nullptr).code == heif_error_Ok &&
        heif_context_get_primary_image_handle(context, &handle).code == heif_error_Ok) {
        const bool deep = heif_image_handle_get_luma_bits_per_pixel(handle) > 8;
        const heif_chroma chroma = deep ? (QSysInfo::ByteOrder == QSysInfo::LittleEndian ? heif_chroma_interleaved_RRGGBBAA_LE
                                                                                       : heif_chroma_interleaved_RRGGBBAA_BE)
                                        : heif_chroma_interleaved_RGBA;
        // Orientation (irot, imir) is applied by the decode.
        if (heif_decode_image(handle, &image, heif_colorspace_RGB, chroma, nullptr).code == heif_error_Ok) {
            const int width = heif_image_get_width(image, heif_channel_interleaved);
            const int height = heif_image_get_height(image, heif_channel_interleaved);
            int stride = 0;
            const uint8_t* data = heif_image_get_plane_readonly(image, heif_channel_interleaved, &stride);
            if (data && width > 0 && height > 0) {
                if (deep) {
                    const int bits = heif_image_get_bits_per_pixel_range(image, heif_channel_interleaved);
                    QImage wide(width, height, QImage::Format_RGBA64);
                    const int shift = 16 - std::clamp(bits, 1, 16);
                    for (int y = 0; y < height; ++y) {
                        const auto* in = reinterpret_cast<const quint16*>(data + qsizetype(y) * stride);
                        auto* out = reinterpret_cast<quint16*>(wide.scanLine(y));
                        for (int x = 0; x < width * 4; ++x) {
                            const quint16 value = in[x];
                            out[x] = quint16((value << shift) | (shift ? value >> (bits - shift) : 0));
                        }
                    }
                    result = wide;
                } else {
                    result = QImage(data, width, height, stride, QImage::Format_RGBA8888).copy();
                }
            }
        }
    }
    if (image) heif_image_release(image);
    if (handle) heif_image_handle_release(handle);
    heif_context_free(context);
    return result;
}
#endif

#ifdef PE_HAS_LIBRAW
// A camera RAW developed as shot: the camera's white balance, sRGB, 16 bits, turned upright.
QImage decodeRawImage(const QString& path) {
    libraw_data_t* raw = libraw_init(0);
    if (!raw) return {};
    QImage result;
    raw->params.output_bps = 16;
    raw->params.use_camera_wb = 1;
    raw->params.output_color = 1; // sRGB.
    raw->params.no_auto_bright = 0;
    if (libraw_open_file(raw, QFile::encodeName(path).constData()) == LIBRAW_SUCCESS && libraw_unpack(raw) == LIBRAW_SUCCESS &&
        libraw_dcraw_process(raw) == LIBRAW_SUCCESS) {
        int error = 0;
        if (libraw_processed_image_t* processed = libraw_dcraw_make_mem_image(raw, &error)) {
            if (processed->type == LIBRAW_IMAGE_BITMAP && processed->colors == 3 && processed->bits == 16) {
                QImage wide(processed->width, processed->height, QImage::Format_RGBA64);
                const auto* in = reinterpret_cast<const quint16*>(processed->data);
                for (int y = 0; y < processed->height; ++y) {
                    auto* out = reinterpret_cast<quint16*>(wide.scanLine(y));
                    for (int x = 0; x < processed->width; ++x) {
                        const quint16* pixel = in + (qsizetype(y) * processed->width + x) * 3;
                        out[x * 4] = pixel[0], out[x * 4 + 1] = pixel[1], out[x * 4 + 2] = pixel[2], out[x * 4 + 3] = 0xffff;
                    }
                }
                result = wide;
            }
            libraw_dcraw_clear_mem(processed);
        }
    }
    libraw_close(raw);
    return result;
}
#endif

#ifdef PE_HAS_WIC
// HEIC and camera RAW on Windows: the system's codecs (the HEIF and Raw Image extensions), as 64-bit RGBA.
QImage decodeWithWic(const QString& path) {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    QImage result;
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
        SUCCEEDED(factory->CreateDecoderFromFilename(reinterpret_cast<LPCWSTR>(path.utf16()), nullptr, GENERIC_READ,
                                                     WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
        SUCCEEDED(converter->Initialize(frame, GUID_WICPixelFormat64bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                        WICBitmapPaletteTypeCustom))) {
        UINT width = 0, height = 0;
        if (SUCCEEDED(converter->GetSize(&width, &height)) && width > 0 && height > 0 && width <= UINT(DocumentLimits::maxSide) &&
            height <= UINT(DocumentLimits::maxSide)) {
            QImage wide(int(width), int(height), QImage::Format_RGBA64);
            if (!wide.isNull() &&
                SUCCEEDED(converter->CopyPixels(nullptr, UINT(wide.bytesPerLine()), UINT(wide.sizeInBytes()), wide.bits())))
                result = wide;
        }
    }
    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    if (SUCCEEDED(initialized)) CoUninitialize();
    return result;
}
#endif

// What a system or library decoder returned, checked against the budget.
Result single(const QString& path, const QImage& image, qint64 remaining, bool raw) {
    if (image.isNull()) return {.error = unreadable};
    if (!fits(image.size(), remaining)) return {.error = tooLarge};
    Result result;
    result.pictures.append({premultiplied(image), baseName(path)});
    result.isRaw = raw;
    return result;
}

} // namespace

bool isRaw(const QString& path) { return rawExtensions().contains(suffix(path)); }
bool isPdf(const QString& path) { return suffix(path) == QLatin1String("pdf"); }
bool isSvg(const QString& path) { return suffix(path) == QLatin1String("svg") || suffix(path) == QLatin1String("svgz"); }
bool isHeif(const QString& path) {
    const QString kind = suffix(path);
    return kind == QLatin1String("heic") || kind == QLatin1String("heif") || kind == QLatin1String("hif") || kind == QLatin1String("avif");
}

bool canReadPdf() {
#ifdef PE_HAS_PDF
    return true;
#else
    return false;
#endif
}

bool canReadHeif() {
#if defined(PE_HAS_HEIF) || defined(PE_HAS_WIC)
    return true;
#else
    return QImageReader::supportedImageFormats().contains("heic");
#endif
}

bool canReadRaw() {
#if defined(PE_HAS_LIBRAW) || defined(PE_HAS_WIC)
    return true;
#else
    return false;
#endif
}

QStringList filePatterns() {
    QSet<QString> patterns;
    for (const QByteArray& format : QImageReader::supportedImageFormats()) patterns.insert(QStringLiteral("*.") + QString::fromLatin1(format));
    patterns.insert(QStringLiteral("*.svg"));
    patterns.insert(QStringLiteral("*.psd"));
    patterns.insert(QStringLiteral("*.psb"));
    if (canReadPdf()) patterns.insert(QStringLiteral("*.pdf"));
    if (canReadHeif())
        for (const char* kind : {"heic", "heif", "hif", "avif"}) patterns.insert(QStringLiteral("*.") + QLatin1String(kind));
    if (canReadRaw())
        for (const QString& kind : rawExtensions()) patterns.insert(QStringLiteral("*.") + kind);
    if (Hdr::available()) {
        patterns.insert(QStringLiteral("*.exr"));
        patterns.insert(QStringLiteral("*.hdr"));
    }
    QStringList sorted(patterns.begin(), patterns.end());
    sorted.sort();
    return sorted;
}

Result decode(const QString& path, std::optional<QSizeF> fitting, qint64 remainingPixels) {
    if (!QFileInfo(path).isFile()) return {.error = unreadable};
    if (isSvg(path)) return decodeSvg(path, fitting, remainingPixels);
    if (isPdf(path)) {
#ifdef PE_HAS_PDF
        return decodePdf(path, fitting, remainingPixels);
#else
        return {.error = QStringLiteral("This build can't read PDF files.")};
#endif
    }
    if (isRaw(path)) {
#if defined(PE_HAS_LIBRAW)
        return single(path, decodeRawImage(path), remainingPixels, true);
#elif defined(PE_HAS_WIC)
        const QImage image = decodeWithWic(path);
        if (image.isNull())
            return {.error = QStringLiteral("Windows couldn't read this RAW file. Installing the Raw Image Extension from the "
                                            "Microsoft Store adds most cameras.")};
        return single(path, image, remainingPixels, true);
#else
        return {.error = QStringLiteral("This build can't read camera RAW files.")};
#endif
    }
    if (isHeif(path) && !QImageReader::supportedImageFormats().contains(suffix(path).toLatin1())) {
#if defined(PE_HAS_HEIF)
        return single(path, decodeHeifImage(path), remainingPixels, false);
#elif defined(PE_HAS_WIC)
        const QImage image = decodeWithWic(path);
        if (image.isNull())
            return {.error = QStringLiteral("Windows couldn't read this HEIC file. Installing the HEIF Image Extensions from the "
                                            "Microsoft Store adds it.")};
        return single(path, image, remainingPixels, false);
#else
        return {.error = QStringLiteral("This build can't read HEIC or HEIF files.")};
#endif
    }
    if (suffix(path) == QLatin1String("exr") || suffix(path) == QLatin1String("hdr")) {
        // HDR: light brighter than white kept as OpenEXR beside the copy that shows.
        if (!Hdr::available()) return {.error = QStringLiteral("This build can't read OpenEXR or Radiance HDR files.")};
        QFile file(path);
        if (file.size() > DocumentLimits::maxAssetBytes || !file.open(QIODevice::ReadOnly)) return {.error = unreadable};
        const QByteArray data = file.readAll();
        const Hdr::Decoded decoded = Hdr::isExr(data) ? Hdr::importExr(data) : Hdr::isRadiance(data) ? Hdr::importRadiance(data) : Hdr::Decoded{};
        if (decoded.display.isNull()) return {.error = decoded.error.isEmpty() ? unreadable : decoded.error};
        if (!fits(decoded.display.size(), remainingPixels)) return {.error = tooLarge};
        Result result;
        result.pictures.append({decoded.display, baseName(path), decoded.exr});
        return result;
    }
    QImageReader reader(path);
    reader.setAutoTransform(true); // Camera orientation, as the original applies it.
    const QSize size = reader.size();
    if (size.isValid() && !fits(size, remainingPixels)) return {.error = tooLarge};
    QImage image = reader.read();
    // Some plugins read a file only once named by its own format.
    if (image.isNull()) image = QImage(path, suffix(path).toLatin1().constData());
    if (image.isNull())
        return {.error = reader.error() == QImageReader::UnsupportedFormatError
                             ? QStringLiteral("Choose a JPEG, PNG, GIF, HEIC, HEIF, TIFF, WebP, SVG, PDF, or camera RAW file.")
                             : unreadable};
    if (!fits(image.size(), remainingPixels)) return {.error = tooLarge};
    Result result;
    if (auto converted = fromCmyk(image, path)) {
        image = converted->first;
        result.cmykProfile = converted->second;
    }
    if (image.dotsPerMeterX() > 0) {
        const double dpi = image.dotsPerMeterX() * 0.0254;
        if (dpi >= 1 && dpi <= 9600) result.resolution = std::round(dpi * 100) / 100;
    }
    result.pictures.append({premultiplied(image), baseName(path)});
    return result;
}

} // namespace pe::ImageImport
