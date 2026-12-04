#include "document/InkFiles.h"

#include <QtEndian>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace pe::InkFiles {

namespace {

// A zlib stream (what PDF's FlateDecode and TIFF's Deflate take): qCompress's, without its length prefix.
QByteArray deflated(const QByteArray& raw) { return qCompress(raw, 6).mid(4); }

// MARK: JPEG

constexpr std::array<int, 64> zigzag = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                                        41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                                        30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
constexpr std::array<int, 64> luminance = {16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,
                                           14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
                                           18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,
                                           49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
// The standard Huffman tables (ITU T.81, Annex K.3).
constexpr std::array<uchar, 16> dcBits = {0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
constexpr std::array<uchar, 12> dcValues = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
constexpr std::array<uchar, 16> acBits = {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d};
constexpr std::array<uchar, 162> acValues = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81,
    0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18,
    0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
    0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75,
    0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
    0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
    0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5,
    0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};

struct Code {
    quint16 bits = 0;
    int length = 0;
};

template <size_t N>
std::array<Code, 256> codes(const std::array<uchar, 16>& bits, const std::array<uchar, N>& values) {
    std::array<Code, 256> table{};
    quint16 code = 0;
    size_t k = 0;
    for (int length = 1; length <= 16; ++length) {
        for (int i = 0; i < bits[length - 1]; ++i) table[values[k++]] = {code++, length};
        code <<= 1;
    }
    return table;
}

class BitWriter {
public:
    explicit BitWriter(QByteArray& out) : out_(out) {}
    void write(quint32 bits, int length) {
        buffer_ = (buffer_ << length) | (bits & ((1u << length) - 1));
        count_ += length;
        while (count_ >= 8) {
            const uchar byte = uchar(buffer_ >> (count_ - 8));
            out_.append(char(byte));
            if (byte == 0xFF) out_.append(char(0)); // Stuffed, so it isn't read as a marker.
            count_ -= 8;
        }
        buffer_ &= (1u << count_) - 1;
    }
    void flush() {
        if (count_ > 0) write(0x7F, 8 - count_); // Padded with ones.
    }

private:
    QByteArray& out_;
    quint32 buffer_ = 0;
    int count_ = 0;
};

void segment(QByteArray& out, uchar marker, const QByteArray& body) {
    out.append(char(0xFF)).append(char(marker));
    out.append(char((body.size() + 2) >> 8)).append(char((body.size() + 2) & 0xFF));
    out.append(body);
}

int category(int value) {
    int magnitude = std::abs(value), bits = 0;
    while (magnitude) {
        ++bits;
        magnitude >>= 1;
    }
    return bits;
}

// The forward DCT of one block, samples centered on 0, in natural order.
void dct(const float in[64], float out[64]) {
    static const auto cosines = [] {
        std::array<float, 64> table{};
        for (int u = 0; u < 8; ++u)
            for (int x = 0; x < 8; ++x)
                table[u * 8 + x] = float((u == 0 ? std::sqrt(0.125) : 0.5) * std::cos((2 * x + 1) * u * 3.14159265358979323846 / 16));
        return table;
    }();
    float rows[64];
    for (int y = 0; y < 8; ++y)
        for (int u = 0; u < 8; ++u) {
            float sum = 0;
            for (int x = 0; x < 8; ++x) sum += cosines[u * 8 + x] * in[y * 8 + x];
            rows[y * 8 + u] = sum;
        }
    for (int u = 0; u < 8; ++u)
        for (int v = 0; v < 8; ++v) {
            float sum = 0;
            for (int y = 0; y < 8; ++y) sum += cosines[v * 8 + y] * rows[y * 8 + u];
            out[v * 8 + u] = sum;
        }
}

} // namespace

QByteArray jpeg(const Cmyk::InkImage& ink, double quality, const QByteArray& icc) {
    if (ink.isNull()) return {};
    const int width = ink.size.width(), height = ink.size.height();
    QByteArray out;
    out.append(char(0xFF)).append(char(0xD8));
    // Adobe's marker: four components with no color transform, stored inverted (255 is no ink), as Photoshop writes them.
    QByteArray adobe("Adobe", 5);
    adobe.append(char(0)).append(char(100)).append(4, char(0)).append(char(0));
    segment(out, 0xEE, adobe);
    // The profile, split in chunks APP2 can hold.
    const qsizetype chunk = 65519;
    const int chunks = int((icc.size() + chunk - 1) / chunk);
    for (int i = 0; i < chunks; ++i) {
        QByteArray body("ICC_PROFILE", 12);
        body.append(char(i + 1)).append(char(chunks));
        body.append(icc.mid(i * chunk, chunk));
        segment(out, 0xE2, body);
    }
    // One quantization table for every ink, scaled as libjpeg scales its quality.
    const int q = std::clamp(int(std::lround(quality * 100)), 1, 100);
    const int scale = q < 50 ? 5000 / q : 200 - q * 2;
    std::array<int, 64> table{};
    QByteArray dqt(1, char(0));
    for (int k = 0; k < 64; ++k) {
        table[zigzag[k]] = std::clamp((luminance[zigzag[k]] * scale + 50) / 100, 1, 255);
        dqt.append(char(table[zigzag[k]]));
    }
    segment(out, 0xDB, dqt);
    QByteArray sof;
    sof.append(char(8)).append(char(height >> 8)).append(char(height & 0xFF)).append(char(width >> 8)).append(char(width & 0xFF)).append(char(4));
    for (int c = 0; c < 4; ++c) sof.append(char(c + 1)).append(char(0x11)).append(char(0));
    segment(out, 0xC0, sof);
    QByteArray dht;
    dht.append(char(0x00)).append(reinterpret_cast<const char*>(dcBits.data()), 16).append(reinterpret_cast<const char*>(dcValues.data()), 12);
    dht.append(char(0x10)).append(reinterpret_cast<const char*>(acBits.data()), 16).append(reinterpret_cast<const char*>(acValues.data()), 162);
    segment(out, 0xC4, dht);
    QByteArray sos(1, char(4));
    for (int c = 0; c < 4; ++c) sos.append(char(c + 1)).append(char(0x00));
    sos.append(char(0)).append(char(63)).append(char(0));
    segment(out, 0xDA, sos);

    static const auto dc = codes(dcBits, dcValues);
    static const auto ac = codes(acBits, acValues);
    BitWriter bits(out);
    const auto* pixels = reinterpret_cast<const uchar*>(ink.pixels.constData());
    int previous[4] = {0, 0, 0, 0};
    float samples[64], coefficients[64];
    for (int by = 0; by < height; by += 8)
        for (int bx = 0; bx < width; bx += 8)
            for (int c = 0; c < 4; ++c) {
                // Past the edge, the last row and column repeat.
                for (int y = 0; y < 8; ++y)
                    for (int x = 0; x < 8; ++x) {
                        const int sx = std::min(bx + x, width - 1), sy = std::min(by + y, height - 1);
                        samples[y * 8 + x] = float(255 - pixels[(qsizetype(sy) * width + sx) * 4 + c]) - 128;
                    }
                dct(samples, coefficients);
                int quantized[64];
                for (int k = 0; k < 64; ++k) quantized[k] = int(std::lround(coefficients[zigzag[k]] / table[zigzag[k]]));
                const int diff = quantized[0] - previous[c];
                previous[c] = quantized[0];
                const int size = category(diff);
                bits.write(dc[size].bits, dc[size].length);
                if (size) bits.write(quint32(diff < 0 ? diff - 1 : diff), size);
                int run = 0;
                for (int k = 1; k < 64; ++k) {
                    if (quantized[k] == 0) {
                        ++run;
                        continue;
                    }
                    while (run > 15) {
                        bits.write(ac[0xF0].bits, ac[0xF0].length);
                        run -= 16;
                    }
                    const int s = category(quantized[k]);
                    const int symbol = (run << 4) | s;
                    bits.write(ac[symbol].bits, ac[symbol].length);
                    bits.write(quint32(quantized[k] < 0 ? quantized[k] - 1 : quantized[k]), s);
                    run = 0;
                }
                if (run) bits.write(ac[0x00].bits, ac[0x00].length);
            }
    bits.flush();
    out.append(char(0xFF)).append(char(0xD9));
    return out;
}

// MARK: TIFF

QByteArray tiff(const Cmyk::InkImage& ink, const QByteArray& icc, double resolution) {
    if (ink.isNull()) return {};
    const int width = ink.size.width(), height = ink.size.height();
    QByteArray raw;
    raw.reserve(ink.pixels.size());
    const auto* pixels = reinterpret_cast<const uchar*>(ink.pixels.constData());
    for (int y = 0; y < height; ++y) {
        const uchar* row = pixels + qsizetype(y) * width * 4;
        QByteArray line(reinterpret_cast<const char*>(row), qsizetype(width) * 4);
        for (int x = width - 1; x > 0; --x)
            for (int c = 0; c < 4; ++c) line[x * 4 + c] = char(quint8(row[x * 4 + c] - row[(x - 1) * 4 + c]));
        raw.append(line);
    }
    const QByteArray strip = deflated(raw);
    struct Entry {
        quint16 tag, type;
        quint32 count, value;
    };
    enum : quint16 { Undefined = 7, Short = 3, Long = 4, Rational = 5 };
    constexpr int entryCount = 16;
    const quint32 ifdOffset = 8;
    const quint32 ifdSize = 2 + entryCount * 12 + 4;
    const quint32 bitsOffset = ifdOffset + ifdSize;  // 4 shorts.
    const quint32 resolutionOffset = bitsOffset + 8; // 2 rationals.
    const quint32 iccOffset = resolutionOffset + 16;
    const quint32 stripOffset = iccOffset + quint32(icc.size() + (icc.size() & 1));
    const quint32 dpi = quint32(std::lround(std::max(1.0, resolution) * 100));
    const Entry entries[entryCount] = {
        {256, Long, 1, quint32(width)},
        {257, Long, 1, quint32(height)},
        {258, Short, 4, bitsOffset},
        {259, Short, 1, 8},                 // Deflate.
        {262, Short, 1, 5},                 // Separated.
        {273, Long, 1, stripOffset},
        {277, Short, 1, 4},
        {278, Long, 1, quint32(height)},
        {279, Long, 1, quint32(strip.size())},
        {282, Rational, 1, resolutionOffset},
        {283, Rational, 1, resolutionOffset + 8},
        {284, Short, 1, 1},                 // Chunky.
        {296, Short, 1, 2},                 // Inches.
        {317, Short, 1, 2},                 // Horizontal differencing.
        {332, Short, 1, 1},                 // CMYK inks.
        {34675, Undefined, quint32(icc.size()), iccOffset},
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
        if (entry.type == Short && entry.count == 1) {
            u16(quint16(entry.value));
            u16(0);
        } else {
            u32(entry.value);
        }
    }
    u32(0);
    for (int i = 0; i < 4; ++i) u16(8);
    u32(dpi);
    u32(100);
    u32(dpi);
    u32(100);
    file.append(icc);
    if (icc.size() & 1) file.append(char(0));
    file.append(strip);
    return file;
}

// MARK: PDF

QByteArray pdf(const Cmyk::InkImage& ink, const QByteArray& icc, double resolution) {
    if (ink.isNull()) return {};
    const double dpi = std::max(1.0, resolution);
    const double pageWidth = ink.size.width() * 72.0 / dpi, pageHeight = ink.size.height() * 72.0 / dpi;
    const QByteArray picture = deflated(ink.pixels), profile = deflated(icc);
    const QByteArray content = QStringLiteral("q %1 0 0 %2 0 0 cm /Im0 Do Q").arg(pageWidth, 0, 'f', 4).arg(pageHeight, 0, 'f', 4).toLatin1();
    QByteArray file("%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
    QList<qsizetype> offsets;
    const auto object = [&](const QByteArray& dictionary, const QByteArray& stream = {}, bool hasStream = false) {
        offsets.append(file.size());
        file.append(QByteArray::number(offsets.size()) + " 0 obj\n" + dictionary);
        if (hasStream) file.append("\nstream\n" + stream + "\nendstream");
        file.append("\nendobj\n");
    };
    object("<< /Type /Catalog /Pages 2 0 R >>");
    object("<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    object(QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %1 %2] /Resources << /XObject << /Im0 4 0 R >> >> /Contents 5 0 R >>")
               .arg(pageWidth, 0, 'f', 4).arg(pageHeight, 0, 'f', 4).toLatin1());
    object(QStringLiteral("<< /Type /XObject /Subtype /Image /Width %1 /Height %2 /ColorSpace [/ICCBased 6 0 R] /BitsPerComponent 8 "
                          "/Filter /FlateDecode /Length %3 >>")
               .arg(ink.size.width()).arg(ink.size.height()).arg(picture.size()).toLatin1(),
           picture, true);
    object("<< /Length " + QByteArray::number(content.size()) + " >>", content, true);
    object("<< /N 4 /Alternate /DeviceCMYK /Filter /FlateDecode /Length " + QByteArray::number(profile.size()) + " >>", profile, true);
    object("<< /Producer (PhotoEditor) >>");
    const qsizetype xref = file.size();
    file.append("xref\n0 " + QByteArray::number(offsets.size() + 1) + "\n0000000000 65535 f \n");
    for (qsizetype offset : offsets) file.append(QByteArray::number(offset).rightJustified(10, '0') + " 00000 n \n");
    file.append("trailer\n<< /Size " + QByteArray::number(offsets.size() + 1) + " /Root 1 0 R /Info 7 0 R >>\nstartxref\n" +
                QByteArray::number(xref) + "\n%%EOF\n");
    return file;
}

} // namespace pe::InkFiles
