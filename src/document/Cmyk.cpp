#include "document/Cmyk.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QPainter>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentMap>

#include <lcms2.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <vector>

namespace pe {

namespace {

struct ProfileHandle {
    cmsHPROFILE handle = nullptr;
    explicit ProfileHandle(const QByteArray& data) : handle(cmsOpenProfileFromMem(data.constData(), cmsUInt32Number(data.size()))) {}
    explicit ProfileHandle(cmsHPROFILE h) : handle(h) {}
    ~ProfileHandle() { if (handle) cmsCloseProfile(handle); }
    ProfileHandle(const ProfileHandle&) = delete;
    ProfileHandle& operator=(const ProfileHandle&) = delete;
};

struct TransformHandle {
    cmsHTRANSFORM handle = nullptr;
    explicit TransformHandle(cmsHTRANSFORM h) : handle(h) {}
    ~TransformHandle() { if (handle) cmsDeleteTransform(handle); }
    TransformHandle(const TransformHandle&) = delete;
    TransformHandle& operator=(const TransformHandle&) = delete;
};

bool isCmyk(const QByteArray& data) {
    if (data.isEmpty()) return false;
    const ProfileHandle profile(data);
    return profile.handle && cmsGetColorSpace(profile.handle) == cmsSigCmykData;
}

QString description(const QByteArray& data) {
    const ProfileHandle profile(data);
    if (!profile.handle) return {};
    const cmsUInt32Number length = cmsGetProfileInfo(profile.handle, cmsInfoDescription, "en", "US", nullptr, 0);
    if (length < sizeof(wchar_t)) return {};
    std::vector<wchar_t> text(length / sizeof(wchar_t) + 1, 0);
    cmsGetProfileInfo(profile.handle, cmsInfoDescription, "en", "US", text.data(), length);
    return QString::fromWCharArray(text.data()).trimmed();
}

const QString chosenKey = QStringLiteral("cmykProfile");
const QString genericName = QStringLiteral("Generic CMYK Profile");

// Flattened over `matte`, as 8-bit RGB with rows packed.
QByteArray flattenedRgb(const QImage& image, QColor matte) {
    QImage flat(image.size(), QImage::Format_RGB888);
    flat.fill(matte.rgb());
    {
        QPainter painter(&flat);
        painter.drawImage(0, 0, image);
    }
    QByteArray rgb(qsizetype(image.width()) * image.height() * 3, Qt::Uninitialized);
    for (int y = 0; y < image.height(); ++y)
        memcpy(rgb.data() + qsizetype(y) * image.width() * 3, flat.constScanLine(y), size_t(image.width()) * 3);
    return rgb;
}

QMutex lookupLock;
QHash<QByteArray, std::shared_ptr<const Cmyk::ProofLookups>> lookups;

} // namespace

std::optional<CmykProfile> CmykProfile::make(const QString& name, const QByteArray& data) {
    if (!isCmyk(data)) return std::nullopt;
    return CmykProfile{name, data};
}

namespace Cmyk {

QString loadedFolder() {
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty()) base = QDir::tempPath();
    return QDir(base).filePath(QStringLiteral("CMYK Profiles"));
}

QStringList folders() {
    QStringList list;
#if defined(Q_OS_WIN)
    list << QDir(qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows"))).filePath(QStringLiteral("System32/spool/drivers/color"));
#elif defined(Q_OS_MACOS)
    list << QStringLiteral("/System/Library/ColorSync/Profiles") << QStringLiteral("/Library/ColorSync/Profiles")
         << QDir::home().filePath(QStringLiteral("Library/ColorSync/Profiles"));
#else
    list << QStringLiteral("/usr/share/color/icc") << QStringLiteral("/usr/local/share/color/icc")
         << QDir::home().filePath(QStringLiteral(".local/share/icc")) << QDir::home().filePath(QStringLiteral(".color/icc"));
#endif
    list << loadedFolder();
    return list;
}

QList<CmykProfile> installed() {
    QMap<QString, CmykProfile> found;
    QStringList seen;
    for (const QString& folder : folders()) {
        QDirIterator it(folder, {QStringLiteral("*.icc"), QStringLiteral("*.icm"), QStringLiteral("*.ICC"), QStringLiteral("*.ICM")},
                        QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            QFile file(path);
            // Printer profiles run to a few megabytes; anything far larger isn't one.
            if (file.size() > 64 * 1024 * 1024 || !file.open(QIODevice::ReadOnly)) continue;
            if (auto profile = CmykProfile::make(QFileInfo(path).completeBaseName(), file.readAll())) found.insert(profile->name.toLower(), *profile);
        }
    }
    QList<CmykProfile> list = found.values();
    std::sort(list.begin(), list.end(), [](const CmykProfile& a, const CmykProfile& b) {
        return QString::localeAwareCompare(a.name, b.name) < 0;
    });
    return list;
}

QString notCmykMessage() {
    return QCoreApplication::translate("Cmyk", "That profile isn\u2019t a CMYK output profile.");
}

std::optional<CmykProfile> load(const QString& path, QString* error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = file.errorString();
        return std::nullopt;
    }
    const auto profile = CmykProfile::make(QFileInfo(path).completeBaseName(), file.readAll());
    if (!profile) {
        if (error) *error = notCmykMessage();
        return std::nullopt;
    }
    QDir().mkpath(loadedFolder());
    QSaveFile copy(QDir(loadedFolder()).filePath(QFileInfo(path).fileName()));
    if (copy.open(QIODevice::WriteOnly)) {
        copy.write(profile->data);
        copy.commit();
    }
    setChosen(profile);
    if (error) error->clear();
    return profile;
}

std::optional<CmykProfile> embedded(const QByteArray& data) {
    if (!isCmyk(data)) return std::nullopt;
    const QString name = description(data);
    return CmykProfile{name.isEmpty() ? QStringLiteral("Embedded CMYK Profile") : name, data};
}

CmykProfile adopt(const CmykProfile& profile) {
    for (const CmykProfile& known : installed())
        if (known.data == profile.data) {
            setChosen(known);
            return known;
        }
    QDir().mkpath(loadedFolder());
    QString file = profile.name;
    file.replace(QLatin1Char('/'), QLatin1Char('-')).replace(QLatin1Char('\\'), QLatin1Char('-')).replace(QLatin1Char(':'), QLatin1Char('-'));
    QSaveFile copy(QDir(loadedFolder()).filePath(file + QStringLiteral(".icc")));
    if (copy.open(QIODevice::WriteOnly)) {
        copy.write(profile.data);
        copy.commit();
    }
    setChosen(profile);
    return profile;
}

std::optional<CmykProfile> chosen() {
    const QList<CmykProfile> all = installed();
    const QString name = QSettings().value(chosenKey).toString();
    for (const CmykProfile& profile : all)
        if (profile.name == name) return profile;
    for (const CmykProfile& profile : all)
        if (profile.name == genericName) return profile;
    if (!all.isEmpty()) return all.first();
    return std::nullopt;
}

void setChosen(const std::optional<CmykProfile>& profile) {
    if (profile) QSettings().setValue(chosenKey, profile->name);
    else QSettings().remove(chosenKey);
}

InkImage convert(const QImage& image, const CmykProfile& profile, QColor matte) {
    if (image.isNull()) return {};
    const ProfileHandle srgb(cmsCreate_sRGBProfile());
    const ProfileHandle ink(profile.data);
    if (!srgb.handle || !ink.handle) return {};
    const TransformHandle transform(cmsCreateTransform(srgb.handle, TYPE_RGB_8, ink.handle, TYPE_CMYK_8, INTENT_RELATIVE_COLORIMETRIC, 0));
    if (!transform.handle) return {};
    const QImage source = image.depth() > 32 ? image.convertToFormat(QImage::Format_ARGB32_Premultiplied) : image;
    const QByteArray rgb = flattenedRgb(source, matte);
    InkImage result{image.size(), QByteArray(qsizetype(image.width()) * image.height() * 4, Qt::Uninitialized)};
    cmsDoTransform(transform.handle, rgb.constData(), result.pixels.data(), cmsUInt32Number(qsizetype(image.width()) * image.height()));
    return result;
}

QImage cmykToRgb(const uchar* cmyk, int width, int height, qsizetype bytesPerLine, const CmykProfile& profile, bool inverted) {
    const ProfileHandle srgb(cmsCreate_sRGBProfile());
    const ProfileHandle ink(profile.data);
    if (!srgb.handle || !ink.handle || width <= 0 || height <= 0) return {};
    const TransformHandle transform(cmsCreateTransform(ink.handle, inverted ? TYPE_CMYK_8_REV : TYPE_CMYK_8, srgb.handle, TYPE_RGB_8,
                                                       INTENT_RELATIVE_COLORIMETRIC, 0));
    if (!transform.handle) return {};
    QImage result(width, height, QImage::Format_RGB888);
    for (int y = 0; y < height; ++y)
        cmsDoTransform(transform.handle, cmyk + qsizetype(y) * bytesPerLine, result.scanLine(y), cmsUInt32Number(width));
    return result.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

QImage toRgb(const InkImage& ink, const CmykProfile& profile) {
    if (ink.isNull()) return {};
    return cmykToRgb(reinterpret_cast<const uchar*>(ink.pixels.constData()), ink.size.width(), ink.size.height(),
                     qsizetype(ink.size.width()) * 4, profile, false);
}

std::shared_ptr<const ProofLookups> proofLookups(const CmykProfile& profile) {
    const QByteArray key = QCryptographicHash::hash(profile.data, QCryptographicHash::Sha1);
    {
        QMutexLocker locker(&lookupLock);
        if (const auto it = lookups.constFind(key); it != lookups.constEnd()) return *it;
    }
    constexpr int n = dimension, count = n * n * n;
    // Every lattice color, a pixel each, red fastest as the lookup reads them.
    QByteArray lattice(count * 3, Qt::Uninitialized);
    auto level = [](int i) { return uchar(std::lround(double(i) * 255 / (n - 1))); };
    for (int b = 0; b < n; ++b)
        for (int g = 0; g < n; ++g)
            for (int r = 0; r < n; ++r) {
                const int i = ((b * n + g) * n + r) * 3;
                lattice[i] = char(level(r));
                lattice[i + 1] = char(level(g));
                lattice[i + 2] = char(level(b));
            }
    const ProfileHandle srgb(cmsCreate_sRGBProfile());
    const ProfileHandle ink(profile.data);
    if (!srgb.handle || !ink.handle) return nullptr;
    const TransformHandle out(cmsCreateTransform(srgb.handle, TYPE_RGB_8, ink.handle, TYPE_CMYK_8, INTENT_RELATIVE_COLORIMETRIC, 0));
    const TransformHandle back(cmsCreateTransform(ink.handle, TYPE_CMYK_8, srgb.handle, TYPE_RGB_8, INTENT_RELATIVE_COLORIMETRIC, 0));
    if (!out.handle || !back.handle) return nullptr;
    QByteArray printed(count * 4, Qt::Uninitialized), shown(count * 3, Qt::Uninitialized);
    cmsDoTransform(out.handle, lattice.constData(), printed.data(), count);
    cmsDoTransform(back.handle, printed.constData(), shown.data(), count);
    auto made = std::make_shared<ProofLookups>();
    made->proof = shown;
    made->warning = shown;
    made->marked = lattice;
    for (int i = 0; i < count; ++i) {
        int off = 0;
        for (int c = 0; c < 3; ++c) off = std::max(off, std::abs(int(uchar(shown[i * 3 + c])) - int(uchar(lattice[i * 3 + c]))));
        // Out of gamut: printing moves it further than its own rounding there and back would.
        if (off > 10)
            for (int c = 0; c < 3; ++c) {
                made->warning[i * 3 + c] = char(128);
                made->marked[i * 3 + c] = char(128);
            }
    }
    QMutexLocker locker(&lookupLock);
    lookups.insert(key, made);
    return made;
}

QImage applyLookup(const QImage& image, const QByteArray& lookup) {
    constexpr int n = dimension;
    if (image.isNull() || lookup.size() != n * n * n * 3) return image;
    QImage source = image;
    int red = 0, green = 1, blue = 2, alpha = 3;
    if (source.format() == QImage::Format_ARGB32_Premultiplied || source.format() == QImage::Format_RGB32) {
        if constexpr (Q_BYTE_ORDER == Q_LITTLE_ENDIAN) red = 2, green = 1, blue = 0, alpha = 3;
        else red = 1, green = 2, blue = 3, alpha = 0;
    } else if (source.format() != QImage::Format_RGBA8888_Premultiplied && source.format() != QImage::Format_RGBX8888) {
        source = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if constexpr (Q_BYTE_ORDER == Q_LITTLE_ENDIAN) red = 2, green = 1, blue = 0, alpha = 3;
        else red = 1, green = 2, blue = 3, alpha = 0;
    }
    const bool hasAlpha = source.hasAlphaChannel();
    // Each 8-bit value's cell along a side and how far into it, in 256ths.
    std::array<int, 256> cell{}, weight{};
    for (int v = 0; v < 256; ++v) {
        const int scaled = v * (n - 1) * 256 / 255;
        cell[v] = std::min(scaled >> 8, n - 2);
        weight[v] = scaled - cell[v] * 256;
    }
    const auto* table = reinterpret_cast<const uchar*>(lookup.constData());
    QImage result(source.size(), source.format());
    result.setDevicePixelRatio(source.devicePixelRatio());
    std::vector<int> rows(source.height());
    std::iota(rows.begin(), rows.end(), 0);
    QtConcurrent::blockingMap(rows, [&](int y) {
        const uchar* in = source.constScanLine(y);
        uchar* out = result.scanLine(y);
        for (int x = 0; x < source.width(); ++x, in += 4, out += 4) {
            // On white paper first: a premultiplied color plus the paper showing through.
            const int a = hasAlpha ? in[alpha] : 255;
            const int r = std::min(255, in[red] + 255 - a), g = std::min(255, in[green] + 255 - a), b = std::min(255, in[blue] + 255 - a);
            const int r0 = cell[r], g0 = cell[g], b0 = cell[b];
            const int fr = weight[r], fg = weight[g], fb = weight[b];
            const uchar* c000 = table + ((b0 * n + g0) * n + r0) * 3;
            const int dr = 3, dg = n * 3, db = n * n * 3;
            for (int c = 0; c < 3; ++c) {
                const int x00 = c000[c] * (256 - fr) + c000[c + dr] * fr;
                const int x10 = c000[c + dg] * (256 - fr) + c000[c + dg + dr] * fr;
                const int x01 = c000[c + db] * (256 - fr) + c000[c + db + dr] * fr;
                const int x11 = c000[c + db + dg] * (256 - fr) + c000[c + db + dg + dr] * fr;
                const qint64 y0 = qint64(x00) * (256 - fg) + qint64(x10) * fg;
                const qint64 y1 = qint64(x01) * (256 - fg) + qint64(x11) * fg;
                const qint64 v = y0 * (256 - fb) + y1 * fb;
                out[c == 0 ? red : c == 1 ? green : blue] = uchar((v + (qint64(1) << 23)) >> 24);
            }
            out[alpha] = 255;
        }
    });
    return result;
}

} // namespace Cmyk
} // namespace pe
