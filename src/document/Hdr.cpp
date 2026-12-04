#include "document/Hdr.h"

#include "document/Document.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#ifdef PE_HAS_EXR
#include <tinyexr.h>
#endif

namespace pe::Hdr {

namespace {

// Linear light to sRGB, extended past white along the same curve (as extended sRGB is).
double toSrgb(double linear) {
    if (linear <= 0) return 0;
    if (linear <= 0.0031308) return 12.92 * linear;
    return 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
}

double toLinear(double srgb) {
    if (srgb <= 0) return 0;
    if (srgb <= 0.04045) return srgb / 12.92;
    return std::pow((srgb + 0.055) / 1.055, 2.4);
}

// Premultiplied extended sRGB to what the layer shows: clipped to white.
QImage display(const std::vector<float>& rgba, int width, int height) {
    QImage image(width, height, QImage::Format_RGBA64_Premultiplied);
    if (image.isNull()) return {};
    for (int y = 0; y < height; ++y) {
        auto* out = reinterpret_cast<quint16*>(image.scanLine(y));
        const float* in = rgba.data() + size_t(y) * width * 4;
        for (int x = 0; x < width; ++x, in += 4, out += 4) {
            const double alpha = std::clamp(double(in[3]), 0.0, 1.0);
            for (int c = 0; c < 3; ++c) out[c] = quint16(std::lround(std::clamp(double(in[c]), 0.0, alpha) * 65535));
            out[3] = quint16(std::lround(alpha * 65535));
        }
    }
    return image;
}

bool brighterThanWhite(const std::vector<float>& rgba) {
    for (size_t i = 0; i < rgba.size(); i += 4)
        if (rgba[i] > 1 || rgba[i + 1] > 1 || rgba[i + 2] > 1) return true;
    return false;
}

// Premultiplied linear light to premultiplied extended sRGB, in place.
void linearToSrgb(std::vector<float>& rgba) {
    for (size_t i = 0; i < rgba.size(); i += 4) {
        const double alpha = std::clamp(double(rgba[i + 3]), 0.0, 1.0);
        rgba[i + 3] = float(alpha);
        for (int c = 0; c < 3; ++c) rgba[i + c] = alpha > 0 ? float(toSrgb(rgba[i + c] / alpha) * alpha) : 0.0f;
    }
}

// The layer's pixels from extended sRGB, with OpenEXR beside them only when they go brighter than white: `original`
// as it was when given, otherwise written anew.
Decoded finish(const std::vector<float>& rgba, int width, int height, const QByteArray* original) {
    Decoded result;
    result.display = display(rgba, width, height);
    if (result.display.isNull()) {
        result.error = QStringLiteral("The HDR picture is too large.");
        return result;
    }
    if (!brighterThanWhite(rgba)) return result;
    QByteArray exr = original ? *original : encodeExr(rgba.data(), width, height, &result.error);
    if (exr.isEmpty()) {
        result.display = {};
        return result;
    }
    result.exr = std::make_shared<const QByteArray>(std::move(exr));
    return result;
}

} // namespace

bool available() {
#ifdef PE_HAS_EXR
    return true;
#else
    return false;
#endif
}

bool isExr(const QByteArray& data) { return data.startsWith(QByteArray("\x76\x2f\x31\x01", 4)); }

bool isRadiance(const QByteArray& data) { return data.startsWith("#?RADIANCE") || data.startsWith("#?RGBE"); }

QByteArray encodeExr(const float* rgba, int width, int height, QString* error) {
#ifdef PE_HAS_EXR
    unsigned char* buffer = nullptr;
    const char* message = nullptr;
    const int size = SaveEXRToMemory(rgba, width, height, 4, 1, &buffer, &message);
    if (size <= 0 || !buffer) {
        if (error) *error = message ? QString::fromUtf8(message) : QStringLiteral("The HDR picture couldn't be written.");
        if (message) FreeEXRErrorMessage(message);
        return {};
    }
    QByteArray data(reinterpret_cast<const char*>(buffer), size);
    std::free(buffer);
    return data;
#else
    Q_UNUSED(rgba);
    Q_UNUSED(width);
    Q_UNUSED(height);
    if (error) *error = QStringLiteral("This build can't write OpenEXR files.");
    return {};
#endif
}

bool decodeExr(const QByteArray& data, std::vector<float>& rgba, int& width, int& height, QString* error) {
#ifdef PE_HAS_EXR
    float* pixels = nullptr;
    const char* message = nullptr;
    width = height = 0;
    const int status = LoadEXRFromMemory(&pixels, &width, &height, reinterpret_cast<const unsigned char*>(data.constData()), size_t(data.size()), &message);
    if (status != TINYEXR_SUCCESS || !pixels || width <= 0 || height <= 0 || width > DocumentLimits::maxSide || height > DocumentLimits::maxSide) {
        if (error) *error = message ? QString::fromUtf8(message) : QStringLiteral("The OpenEXR file couldn't be read.");
        if (message) FreeEXRErrorMessage(message);
        std::free(pixels);
        return false;
    }
    rgba.assign(pixels, pixels + size_t(width) * height * 4);
    std::free(pixels);
    for (float& value : rgba)
        if (!std::isfinite(value)) value = 0;
    return true;
#else
    Q_UNUSED(data);
    Q_UNUSED(rgba);
    width = height = 0;
    if (error) *error = QStringLiteral("This build can't read OpenEXR files.");
    return false;
#endif
}

QImage floatImage(const QByteArray& exr) {
    std::vector<float> rgba;
    int width = 0, height = 0;
    if (!decodeExr(exr, rgba, width, height)) return {};
    QImage image(width, height, QImage::Format_RGBA32FPx4_Premultiplied);
    if (image.isNull()) return {};
    for (int y = 0; y < height; ++y) {
        auto* out = reinterpret_cast<float*>(image.scanLine(y));
        const float* in = rgba.data() + size_t(y) * width * 4;
        for (int x = 0; x < width * 4; x += 4) {
            const float alpha = std::clamp(in[x + 3], 0.0f, 1.0f);
            for (int c = 0; c < 3; ++c) out[x + c] = std::max(0.0f, in[x + c]);
            out[x + 3] = alpha;
        }
    }
    return image;
}

std::shared_ptr<const QByteArray> repainted(const QByteArray& exr, const QImage& before, const QImage& after) {
    if (before.size() != after.size() || after.isNull()) return {};
    QImage light = floatImage(exr);
    if (light.size() != after.size()) return {};
    const QImage was = before.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const QImage now = after.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const QImage deep = after.convertToFormat(QImage::Format_RGBA64_Premultiplied);
    const int width = after.width(), height = after.height();
    std::vector<float> rgba(size_t(width) * height * 4);
    bool bright = false;
    for (int y = 0; y < height; ++y) {
        const auto* a = reinterpret_cast<const quint32*>(was.constScanLine(y));
        const auto* b = reinterpret_cast<const quint32*>(now.constScanLine(y));
        const auto* d = reinterpret_cast<const quint16*>(deep.constScanLine(y));
        const auto* l = reinterpret_cast<const float*>(light.constScanLine(y));
        float* out = rgba.data() + size_t(y) * width * 4;
        for (int x = 0; x < width; ++x) {
            if (a[x] == b[x]) {
                for (int c = 0; c < 4; ++c) out[x * 4 + c] = l[x * 4 + c];
                // A thousandth over: white through rounding isn't HDR.
                bright = bright || l[x * 4] > 1.001f || l[x * 4 + 1] > 1.001f || l[x * 4 + 2] > 1.001f;
            } else {
                for (int c = 0; c < 4; ++c) out[x * 4 + c] = d[x * 4 + c] / 65535.0f;
            }
        }
    }
    if (!bright) return {};
    QByteArray data = encodeExr(rgba.data(), width, height);
    if (data.isEmpty()) return {};
    return std::make_shared<const QByteArray>(std::move(data));
}

QByteArray exportExr(const QImage& image, QString* error) {
    if (image.isNull()) {
        if (error) *error = QStringLiteral("There's no image to write.");
        return {};
    }
    const QImage source = image.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
    std::vector<float> rgba(size_t(source.width()) * source.height() * 4);
    for (int y = 0; y < source.height(); ++y) {
        const auto* in = reinterpret_cast<const float*>(source.constScanLine(y));
        float* out = rgba.data() + size_t(y) * source.width() * 4;
        for (int x = 0; x < source.width() * 4; x += 4) {
            const double alpha = std::clamp(double(in[x + 3]), 0.0, 1.0);
            for (int c = 0; c < 3; ++c) out[x + c] = alpha > 0 ? float(toLinear(in[x + c] / alpha) * alpha) : 0.0f;
            out[x + 3] = float(alpha);
        }
    }
    return encodeExr(rgba.data(), source.width(), source.height(), error);
}

Decoded fromProjectExr(const QByteArray& data) {
    std::vector<float> rgba;
    int width = 0, height = 0;
    Decoded failed;
    if (!decodeExr(data, rgba, width, height, &failed.error)) return failed;
    return finish(rgba, width, height, &data);
}

Decoded importExr(const QByteArray& data) {
    std::vector<float> rgba;
    int width = 0, height = 0;
    Decoded failed;
    if (!decodeExr(data, rgba, width, height, &failed.error)) return failed;
    linearToSrgb(rgba);
    return finish(rgba, width, height, nullptr);
}

// Radiance RGBE: a text header, a resolution line, then scanlines, flat or run-length encoded per component.
Decoded importRadiance(const QByteArray& data) {
    Decoded result;
    const auto fail = [&] {
        result.error = QStringLiteral("The Radiance HDR file couldn't be read.");
        return result;
    };
    qsizetype at = 0;
    const auto line = [&] {
        const qsizetype end = data.indexOf('\n', at);
        if (end < 0) return QByteArray();
        QByteArray text = data.mid(at, end - at);
        at = end + 1;
        return text;
    };
    if (!isRadiance(data)) return fail();
    bool rgbe = true;
    while (true) {
        if (at >= data.size()) return fail();
        const QByteArray text = line().trimmed();
        if (text.isEmpty()) break; // The blank line before the resolution.
        if (text.startsWith("FORMAT=") && text != "FORMAT=32-bit_rle_rgbe") rgbe = false;
    }
    const QList<QByteArray> size = line().simplified().split(' ');
    if (!rgbe || size.size() != 4 || size[0] != "-Y" || size[2] != "+X") return fail();
    const int height = size[1].toInt(), width = size[3].toInt();
    if (width <= 0 || height <= 0 || width > DocumentLimits::maxSide || height > DocumentLimits::maxSide) return fail();
    std::vector<float> rgba(size_t(width) * height * 4);
    std::vector<uchar> scan(size_t(width) * 4);
    const auto* bytes = reinterpret_cast<const uchar*>(data.constData());
    const qsizetype total = data.size();
    for (int y = 0; y < height; ++y) {
        if (at + 4 > total) return fail();
        const bool encoded = width >= 8 && width < 32768 && bytes[at] == 2 && bytes[at + 1] == 2 && !(bytes[at + 2] & 0x80);
        if (encoded) {
            if (((bytes[at + 2] << 8) | bytes[at + 3]) != width) return fail();
            at += 4;
            for (int c = 0; c < 4; ++c)
                for (int x = 0; x < width;) {
                    if (at >= total) return fail();
                    int count = bytes[at++];
                    if (count > 128) {
                        count -= 128;
                        if (at >= total || x + count > width) return fail();
                        const uchar value = bytes[at++];
                        for (int i = 0; i < count; ++i) scan[size_t(x++) * 4 + c] = value;
                    } else {
                        if (count == 0 || at + count > total || x + count > width) return fail();
                        for (int i = 0; i < count; ++i) scan[size_t(x++) * 4 + c] = bytes[at++];
                    }
                }
        } else {
            if (at + qsizetype(width) * 4 > total) return fail();
            std::memcpy(scan.data(), bytes + at, size_t(width) * 4);
            at += qsizetype(width) * 4;
        }
        float* out = rgba.data() + size_t(y) * width * 4;
        for (int x = 0; x < width; ++x) {
            const uchar* p = &scan[size_t(x) * 4];
            const float scale = p[3] ? std::ldexp(1.0f, int(p[3]) - 136) : 0.0f;
            out[x * 4 + 0] = (p[0] + 0.5f) * scale * (p[3] ? 1 : 0);
            out[x * 4 + 1] = (p[1] + 0.5f) * scale * (p[3] ? 1 : 0);
            out[x * 4 + 2] = (p[2] + 0.5f) * scale * (p[3] ? 1 : 0);
            out[x * 4 + 3] = 1;
        }
    }
    linearToSrgb(rgba);
    return finish(rgba, width, height, nullptr);
}

} // namespace pe::Hdr
