#include "document/Autosave.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>
#include <array>
#include <limits>
#include <optional>

namespace pe::Autosave {

namespace {

const QString kFormat = QStringLiteral("com.compositor.autosave");
const QString kIndexName = QStringLiteral("autosave.json");
constexpr int kVersion = 1;
constexpr qint64 kChunk = 4 * 1024 * 1024;
constexpr qint64 kMaxIndexBytes = 64 * 1024 * 1024;

// ---- A small zip writer and reader: stored entries only, ZIP64 where sizes or offsets need it. ----

quint32 crc32(quint32 crc, const char* data, qint64 size) {
    static const std::array<quint32, 256> table = [] {
        std::array<quint32, 256> t{};
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    crc = ~crc;
    for (qint64 i = 0; i < size; ++i) crc = table[(crc ^ quint8(data[i])) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

struct Entry {
    QString name;
    quint32 crc = 0;
    quint64 size = 0;
    quint64 offset = 0; // Of its local header.
    quint16 method = 0;
};

class Little {
public:
    Little() : stream_(&bytes_, QIODevice::WriteOnly) { stream_.setByteOrder(QDataStream::LittleEndian); }
    Little& u16(quint16 v) { stream_ << v; return *this; }
    Little& u32(quint32 v) { stream_ << v; return *this; }
    Little& u64(quint64 v) { stream_ << v; return *this; }
    Little& raw(const QByteArray& b) { stream_.writeRawData(b.constData(), int(b.size())); return *this; }
    const QByteArray& bytes() const { return bytes_; }

private:
    QByteArray bytes_;
    QDataStream stream_;
};

constexpr quint32 k32 = 0xFFFFFFFFu;

class ZipWriter {
public:
    explicit ZipWriter(QFile& out) : out_(out) {
        const QDateTime now = QDateTime::currentDateTime();
        const QDate d = now.date();
        const QTime t = now.time();
        date_ = quint16(((std::max(d.year(), 1980) - 1980) << 9) | (d.month() << 5) | d.day());
        time_ = quint16((t.hour() << 11) | (t.minute() << 5) | (t.second() / 2));
    }

    bool add(const QString& name, const QByteArray& data) {
        if (!begin(name, crc32(0, data.constData(), data.size()), quint64(data.size()))) return false;
        return out_.write(data) == data.size();
    }

    // An entry of another archive, streamed across without holding it in memory.
    bool copy(const QString& name, QFile& in, const Entry& entry, quint64 dataOffset) {
        if (!begin(name, entry.crc, entry.size) || !in.seek(qint64(dataOffset))) return false;
        quint64 left = entry.size;
        while (left > 0) {
            const QByteArray chunk = in.read(qint64(std::min<quint64>(left, kChunk)));
            if (chunk.isEmpty() || out_.write(chunk) != chunk.size()) return false;
            left -= quint64(chunk.size());
        }
        return true;
    }

    bool finish() {
        const quint64 centralStart = quint64(out_.pos());
        for (const Entry& e : entries_) {
            const QByteArray name = e.name.toUtf8();
            const bool bigSize = e.size >= k32, bigOffset = e.offset >= k32;
            Little extra;
            if (bigSize || bigOffset) {
                Little fields;
                if (bigSize) fields.u64(e.size).u64(e.size);
                if (bigOffset) fields.u64(e.offset);
                extra.u16(0x0001).u16(quint16(fields.bytes().size())).raw(fields.bytes());
            }
            Little record;
            record.u32(0x02014b50).u16(45).u16(needed(e)).u16(0x0800).u16(0).u16(time_).u16(date_).u32(e.crc)
                .u32(bigSize ? k32 : quint32(e.size)).u32(bigSize ? k32 : quint32(e.size))
                .u16(quint16(name.size())).u16(quint16(extra.bytes().size())).u16(0).u16(0).u16(0).u32(0)
                .u32(bigOffset ? k32 : quint32(e.offset)).raw(name).raw(extra.bytes());
            if (out_.write(record.bytes()) != record.bytes().size()) return false;
        }
        const quint64 centralEnd = quint64(out_.pos());
        const quint64 centralSize = centralEnd - centralStart;
        const quint64 count = quint64(entries_.size());
        const bool zip64 = count >= 0xFFFF || centralSize >= k32 || centralStart >= k32;
        Little end;
        if (zip64) {
            end.u32(0x06064b50).u64(44).u16(45).u16(45).u32(0).u32(0).u64(count).u64(count).u64(centralSize).u64(centralStart);
            end.u32(0x07064b50).u32(0).u64(centralEnd).u32(1);
        }
        end.u32(0x06054b50).u16(0).u16(0)
            .u16(zip64 ? 0xFFFF : quint16(count)).u16(zip64 ? 0xFFFF : quint16(count))
            .u32(zip64 ? k32 : quint32(centralSize)).u32(zip64 ? k32 : quint32(centralStart)).u16(0);
        return out_.write(end.bytes()) == end.bytes().size();
    }

private:
    static quint16 needed(const Entry& e) { return (e.size >= k32 || e.offset >= k32) ? 45 : 20; }

    bool begin(const QString& name, quint32 crc, quint64 size) {
        Entry e{name, crc, size, quint64(out_.pos()), 0};
        const QByteArray utf8 = name.toUtf8();
        const bool big = size >= k32;
        Little extra;
        if (big) extra.u16(0x0001).u16(16).u64(size).u64(size);
        Little header;
        header.u32(0x04034b50).u16(big ? 45 : 20).u16(0x0800).u16(0).u16(time_).u16(date_).u32(crc)
            .u32(big ? k32 : quint32(size)).u32(big ? k32 : quint32(size)).u16(quint16(utf8.size()))
            .u16(quint16(extra.bytes().size())).raw(utf8).raw(extra.bytes());
        if (out_.write(header.bytes()) != header.bytes().size()) return false;
        entries_.append(e);
        return true;
    }

    QFile& out_;
    QList<Entry> entries_;
    quint16 date_ = 0, time_ = 0;
};

quint16 le16(const QByteArray& b, qint64 at) { return quint16(quint8(b[at]) | (quint8(b[at + 1]) << 8)); }
quint32 le32(const QByteArray& b, qint64 at) { return quint32(le16(b, at)) | (quint32(le16(b, at + 2)) << 16); }
quint64 le64(const QByteArray& b, qint64 at) { return quint64(le32(b, at)) | (quint64(le32(b, at + 4)) << 32); }

class ZipReader {
public:
    explicit ZipReader(const QString& path) : file_(path) {}

    bool open() {
        if (!file_.open(QIODevice::ReadOnly)) return false;
        const qint64 size = file_.size();
        const qint64 tail = std::min<qint64>(size, 22 + 0xFFFF);
        if (tail < 22 || !file_.seek(size - tail)) return false;
        const QByteArray end = file_.read(tail);
        qint64 at = -1;
        for (qint64 i = end.size() - 22; i >= 0; --i)
            if (le32(end, i) == 0x06054b50) { at = i; break; }
        if (at < 0) return false;
        quint64 count = le16(end, at + 10);
        quint64 centralSize = le32(end, at + 12);
        quint64 centralStart = le32(end, at + 16);
        if (count == 0xFFFF || centralSize == k32 || centralStart == k32) {
            const qint64 locator = size - tail + at - 20;
            if (locator < 0 || !file_.seek(locator)) return false;
            const QByteArray loc = file_.read(20);
            if (loc.size() != 20 || le32(loc, 0) != 0x07064b50) return false;
            if (!file_.seek(qint64(le64(loc, 8)))) return false;
            const QByteArray rec = file_.read(56);
            if (rec.size() != 56 || le32(rec, 0) != 0x06064b50) return false;
            count = le64(rec, 32);
            centralSize = le64(rec, 40);
            centralStart = le64(rec, 48);
        }
        if (centralStart + centralSize > quint64(size) || centralSize > quint64(kMaxIndexBytes)) return false;
        if (!file_.seek(qint64(centralStart))) return false;
        const QByteArray central = file_.read(qint64(centralSize));
        if (quint64(central.size()) != centralSize) return false;
        qint64 p = 0;
        for (quint64 i = 0; i < count; ++i) {
            if (p + 46 > central.size() || le32(central, p) != 0x02014b50) return false;
            Entry e;
            e.method = le16(central, p + 10);
            e.crc = le32(central, p + 16);
            quint64 compressed = le32(central, p + 20);
            e.size = le32(central, p + 24);
            const quint16 nameLength = le16(central, p + 28), extraLength = le16(central, p + 30), commentLength = le16(central, p + 32);
            e.offset = le32(central, p + 42);
            if (p + 46 + nameLength + extraLength + commentLength > central.size()) return false;
            e.name = QString::fromUtf8(central.mid(p + 46, nameLength));
            qint64 x = p + 46 + nameLength;
            const qint64 extraEnd = x + extraLength;
            while (x + 4 <= extraEnd) {
                const quint16 id = le16(central, x), length = le16(central, x + 2);
                qint64 f = x + 4;
                if (id == 0x0001) {
                    if (e.size == k32 && f + 8 <= x + 4 + length) { e.size = le64(central, f); f += 8; }
                    if (compressed == k32 && f + 8 <= x + 4 + length) { compressed = le64(central, f); f += 8; }
                    if (e.offset == k32 && f + 8 <= x + 4 + length) { e.offset = le64(central, f); f += 8; }
                }
                x += 4 + length;
            }
            if (e.method != 0 || compressed != e.size) return false; // Only what write() makes.
            entries_.insert(e.name, e);
            p += 46 + nameLength + extraLength + commentLength;
        }
        return true;
    }

    bool has(const QString& name) const { return entries_.contains(name); }
    const Entry& entry(const QString& name) const { return entries_.find(name).value(); }
    QFile& file() { return file_; }

    // Where an entry's bytes begin, past its local header.
    std::optional<quint64> dataOffset(const Entry& e) {
        if (!file_.seek(qint64(e.offset))) return std::nullopt;
        const QByteArray header = file_.read(30);
        if (header.size() != 30 || le32(header, 0) != 0x04034b50) return std::nullopt;
        const quint64 at = e.offset + 30 + le16(header, 26) + le16(header, 28);
        if (at + e.size > quint64(file_.size())) return std::nullopt;
        return at;
    }

    std::optional<QByteArray> read(const QString& name, qint64 limit) {
        if (!has(name)) return std::nullopt;
        const Entry& e = entry(name);
        if (e.size > quint64(limit)) return std::nullopt;
        const auto at = dataOffset(e);
        if (!at || !file_.seek(qint64(*at))) return std::nullopt;
        QByteArray data = file_.read(qint64(e.size));
        if (quint64(data.size()) != e.size || crc32(0, data.constData(), data.size()) != e.crc) return std::nullopt;
        return data;
    }

    bool copyTo(ZipWriter& writer, const QString& name) {
        if (!has(name)) return false;
        const Entry& e = entry(name);
        const auto at = dataOffset(e);
        return at && writer.copy(name, file_, e, *at);
    }

private:
    QFile file_;
    QHash<QString, Entry> entries_;
};

// ---- The index ----

struct Record {
    Backup backup;
    QString manifest;                // Entry name.
    QMap<QString, QString> files;    // Project file name → blob entry name.
};

QString manifestEntry(const QString& id) { return QStringLiteral("backups/%1/manifest.json").arg(id); }

bool safeName(const QString& name) {
    return !name.isEmpty() && !name.contains(QLatin1Char('/')) && !name.contains(QLatin1Char('\\')) && name != QLatin1String(".") &&
           name != QLatin1String("..");
}

std::optional<QList<Record>> readIndex(ZipReader& zip) {
    const auto bytes = zip.read(kIndexName, kMaxIndexBytes);
    if (!bytes) return std::nullopt;
    const QJsonObject root = QJsonDocument::fromJson(*bytes).object();
    if (root.value(QStringLiteral("format")).toString() != kFormat) return std::nullopt;
    if (root.value(QStringLiteral("version")).toInt() > kVersion) return std::nullopt;
    QList<Record> records;
    for (const QJsonValue& value : root.value(QStringLiteral("backups")).toArray()) {
        const QJsonObject json = value.toObject();
        Record r;
        r.backup.id = json.value(QStringLiteral("id")).toString();
        r.backup.savedAt = QDateTime::fromString(json.value(QStringLiteral("savedAt")).toString(), Qt::ISODateWithMs).toUTC();
        r.backup.project = json.value(QStringLiteral("project")).toString();
        r.manifest = json.value(QStringLiteral("manifest")).toString();
        if (!safeName(r.backup.id) || r.manifest.isEmpty()) continue;
        const QJsonObject files = json.value(QStringLiteral("files")).toObject();
        for (auto it = files.begin(); it != files.end(); ++it)
            if (safeName(it.key())) r.files.insert(it.key(), it.value().toString());
        records.append(r);
    }
    return records;
}

QByteArray indexJson(const QList<Record>& records) {
    QJsonArray backups;
    for (const Record& r : records) {
        QJsonObject files;
        for (auto it = r.files.begin(); it != r.files.end(); ++it) files.insert(it.key(), it.value());
        backups.append(QJsonObject{{QStringLiteral("id"), r.backup.id},
                                   {QStringLiteral("savedAt"), r.backup.savedAt.toUTC().toString(Qt::ISODateWithMs)},
                                   {QStringLiteral("project"), r.backup.project},
                                   {QStringLiteral("manifest"), r.manifest},
                                   {QStringLiteral("files"), files}});
    }
    return QJsonDocument(QJsonObject{{QStringLiteral("format"), kFormat},
                                     {QStringLiteral("version"), kVersion},
                                     {QStringLiteral("backups"), backups}})
        .toJson(QJsonDocument::Indented);
}

QString blobName(const QByteArray& data, const QString& fileName) {
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
    const QString suffix = QFileInfo(fileName).completeSuffix();
    return QStringLiteral("blobs/") + hash + (suffix.isEmpty() ? QString() : QStringLiteral(".") + suffix);
}

QString workFile(const QString& folder, const QString& prefix) {
    return QDir(folder).filePath(prefix + QUuid::createUuid().toString(QUuid::Id128));
}

// Removes a path when it goes out of scope, whatever happened.
struct Cleanup {
    QString path;
    bool folder = false;
    ~Cleanup() {
        if (path.isEmpty()) return;
        if (folder) QDir(path).removeRecursively();
        else QFile::remove(path);
    }
};

} // namespace

bool enabled() { return QSettings().value(QStringLiteral("autosave/enabled"), true).toBool(); }
void setEnabled(bool on) { QSettings().setValue(QStringLiteral("autosave/enabled"), on); }
int intervalMinutes() {
    return std::clamp(QSettings().value(QStringLiteral("autosave/minutes"), defaultMinutes).toInt(), 1, 24 * 60);
}
void setIntervalMinutes(int minutes) { QSettings().setValue(QStringLiteral("autosave/minutes"), std::clamp(minutes, 1, 24 * 60)); }
int keepCount() { return std::clamp(QSettings().value(QStringLiteral("autosave/keep"), defaultKeep).toInt(), 1, maxKeep); }
void setKeepCount(int count) { QSettings().setValue(QStringLiteral("autosave/keep"), std::clamp(count, 1, maxKeep)); }

QString archivePathFor(const QString& projectPath) {
    if (projectPath.isEmpty()) return {};
    QString path = QDir::cleanPath(projectPath);
    if (!path.endsWith(QLatin1String(".comp"), Qt::CaseInsensitive)) return {};
    return path + QStringLiteral("1");
}

QString projectPathFor(const QString& archivePath) {
    if (!isArchive(archivePath)) return {};
    const QString path = QDir::cleanPath(archivePath);
    return path.left(path.size() - 1);
}

bool isArchive(const QString& path) { return QDir::cleanPath(path).endsWith(QLatin1String(".comp1"), Qt::CaseInsensitive); }

QString defaultWorkFolder() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("autosave"));
}

void cleanWorkFolder(const QString& folder, qint64 ageSeconds) {
    const QDateTime before = QDateTime::currentDateTimeUtc().addSecs(-ageSeconds);
    const QDir dir(folder);
    for (const QFileInfo& info : dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
        if (info.lastModified().toUTC() > before) continue;
        if (info.isDir()) QDir(info.absoluteFilePath()).removeRecursively();
        else QFile::remove(info.absoluteFilePath());
    }
}

ArchiveIndex list(const QString& archivePath) {
    ArchiveIndex result;
    if (!QFileInfo::exists(archivePath)) return result;
    ZipReader zip(archivePath);
    const auto records = zip.open() ? readIndex(zip) : std::nullopt;
    if (!records) {
        result.error = QStringLiteral("The autosave file is damaged or from a newer version.");
        return result;
    }
    for (const Record& r : *records) result.backups.append(r.backup);
    return result;
}

WriteResult write(const ProjectStore::Package& package, const QString& archivePath, int keep, const QString& workFolder,
                  const QHash<qint64, QString>& known, const QDateTime& now) {
    WriteResult result;
    keep = std::clamp(keep, 1, maxKeep);

    // What's there already. A damaged file is replaced rather than blocking every autosave after it.
    ZipReader old(archivePath);
    QList<Record> previous;
    const bool haveOld = QFileInfo::exists(archivePath) && old.open();
    if (haveOld)
        if (const auto records = readIndex(old)) previous = *records;

    Record fresh;
    fresh.backup.id = now.toUTC().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz-")) + QUuid::createUuid().toString(QUuid::Id128).left(6);
    fresh.backup.savedAt = now.toUTC();
    fresh.backup.project = QFileInfo(projectPathFor(archivePath)).fileName();
    fresh.manifest = manifestEntry(fresh.backup.id);
    QHash<QString, QByteArray> newBlobs;
    for (auto it = package.files.begin(); it != package.files.end(); ++it) {
        const QString blob = blobName(it.value(), it.key());
        fresh.files.insert(it.key(), blob);
        if (!old.has(blob)) newBlobs.insert(blob, it.value());
    }
    for (const QString& name : package.skipped) {
        const QString blob = known.value(package.imageKeys.value(name));
        if (blob.isEmpty() || !haveOld || !old.has(blob)) {
            result.error = QStringLiteral("An image this autosave counted on is no longer in the autosave file.");
            return result;
        }
        fresh.files.insert(name, blob);
    }

    QList<Record> kept{fresh};
    for (const Record& r : previous) {
        if (kept.size() >= keep) break;
        // An older backup is kept only if everything it needs is still there.
        bool whole = old.has(r.manifest);
        for (const QString& blob : r.files) whole = whole && (old.has(blob) || newBlobs.contains(blob));
        if (whole) kept.append(r);
    }

    if (!QDir().mkpath(workFolder)) {
        result.error = QStringLiteral("The app's autosave folder can't be written to.");
        return result;
    }
    Cleanup cleanup{workFile(workFolder, QStringLiteral("write-")), false};
    {
        QFile out(cleanup.path);
        if (!out.open(QIODevice::WriteOnly)) {
            result.error = QStringLiteral("The app's autosave folder can't be written to.");
            return result;
        }
        ZipWriter zip(out);
        QSet<QString> written;
        bool ok = true;
        for (const Record& r : kept) {
            for (const QString& blob : r.files) {
                if (!ok || written.contains(blob)) continue;
                written.insert(blob);
                ok = newBlobs.contains(blob) ? zip.add(blob, newBlobs.value(blob)) : old.copyTo(zip, blob);
            }
            if (!ok) break;
            ok = r.backup.id == fresh.backup.id ? zip.add(r.manifest, package.manifest) : old.copyTo(zip, r.manifest);
            if (!ok) break;
        }
        ok = ok && zip.add(kIndexName, indexJson(kept)) && zip.finish() && out.flush();
        out.close();
        if (!ok || out.error() != QFileDevice::NoError) {
            result.error = QStringLiteral("The autosave couldn't be written. There may not be enough disk space.");
            return result;
        }
    }
    old.file().close();

    // One replace beside the project: the old .comp1 stays whole until the new one is complete.
    QFile in(cleanup.path);
    QSaveFile target(archivePath);
    if (!in.open(QIODevice::ReadOnly) || !target.open(QIODevice::WriteOnly)) {
        result.error = QStringLiteral("The autosave file beside the project can't be written.");
        return result;
    }
    while (!in.atEnd()) {
        const QByteArray chunk = in.read(kChunk);
        if (chunk.isEmpty() || target.write(chunk) != chunk.size()) {
            target.cancelWriting();
            break;
        }
    }
    if (!target.commit()) {
        result.error = QStringLiteral("The autosave file beside the project couldn't be replaced.");
        return result;
    }
    result.backupId = fresh.backup.id;
    for (auto it = package.imageKeys.begin(); it != package.imageKeys.end(); ++it)
        if (fresh.files.contains(it.key())) result.blobs.insert(it.value(), fresh.files.value(it.key()));
    return result;
}

ProjectStore::LoadResult restore(const QString& archivePath, const QString& backupId, const QString& workFolder) {
    ProjectStore::LoadResult result;
    ZipReader zip(archivePath);
    const auto records = zip.open() ? readIndex(zip) : std::nullopt;
    if (!records) {
        result.error = QStringLiteral("The autosave file is damaged or from a newer version.");
        return result;
    }
    const auto record = std::find_if(records->begin(), records->end(), [&](const Record& r) { return r.backup.id == backupId; });
    if (record == records->end()) {
        result.error = QStringLiteral("That autosave is no longer in the file.");
        return result;
    }
    if (!QDir().mkpath(workFolder)) {
        result.error = QStringLiteral("The app's autosave folder can't be written to.");
        return result;
    }
    Cleanup cleanup{workFile(workFolder, QStringLiteral("restore-")), true};
    const QString package = QDir(cleanup.path).filePath(QStringLiteral("Restored.comp"));
    const QString damaged = QStringLiteral("This autosave is damaged and can't be opened.");
    if (!QDir().mkpath(package + QStringLiteral("/images"))) {
        result.error = QStringLiteral("The app's autosave folder can't be written to.");
        return result;
    }
    const auto put = [&](const QString& entry, const QString& path) {
        const auto data = zip.read(entry, std::numeric_limits<qint64>::max());
        if (!data) return false;
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(*data) == data->size();
    };
    if (!put(record->manifest, package + QStringLiteral("/manifest.json"))) {
        result.error = damaged;
        return result;
    }
    for (auto it = record->files.begin(); it != record->files.end(); ++it) {
        if (!put(it.value(), package + QStringLiteral("/images/") + it.key())) {
            result.error = damaged;
            return result;
        }
    }
    zip.file().close();
    return ProjectStore::load(package);
}

} // namespace pe::Autosave
