#pragma once

#include "document/ProjectStore.h"

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QString>

namespace pe {

// Autosave backups. Saving writes the project (.comp) and nothing else; autosave never touches it. Every backup of a
// project lives in one file beside it, the project's name with a 1 after it (Photo.comp → Photo.comp1), newest first,
// as many as the person keeps.
//
// The .comp1 is a plain zip (stored, not compressed: the images are PNGs already), so any zip tool can open it:
//   autosave.json                    the backups, newest first: id, when, and which blob holds each project file
//   backups/<id>/manifest.json       each backup's manifest
//   blobs/<sha256>.<ext>             the images, each stored once however many backups use it
//
// A new .comp1 is put together in the app's own folder (workFolder), then copied over the old one in a single
// replace, so the file beside the project is always whole; the work file is removed whatever happens.
namespace Autosave {

constexpr int defaultMinutes = 5;
constexpr int defaultKeep = 5;
constexpr int maxKeep = 50;

// Settings › General › Autosave.
bool enabled();
void setEnabled(bool on);
int intervalMinutes();
void setIntervalMinutes(int minutes);
int keepCount();
void setKeepCount(int count);

// Photo.comp → Photo.comp1, and back. Empty when the path isn't one.
QString archivePathFor(const QString& projectPath);
QString projectPathFor(const QString& archivePath);
bool isArchive(const QString& path);

// Where .comp1 files are put together and backups unpacked: AppLocalDataLocation/autosave.
QString defaultWorkFolder();
// What an earlier run left behind there (a crash mid-write). Only files older than `age` go, so another copy of the
// app writing at the same time keeps its own.
void cleanWorkFolder(const QString& folder, qint64 ageSeconds = 3600);

struct Backup {
    QString id;
    QDateTime savedAt; // UTC.
    QString project;   // The project's file name when it was written.
};

struct ArchiveIndex {
    QList<Backup> backups; // Newest first.
    QString error;         // Set when the file exists but can't be read.
};
ArchiveIndex list(const QString& archivePath);

struct WriteResult {
    QString error;
    QString backupId;
    // Each image's cacheKey and the blob now holding it: pass it back as `known` next time and unchanged layers
    // aren't encoded or hashed again.
    QHash<qint64, QString> blobs;
};
// Adds a backup of `package` at the front of archivePath, keeping `keep` in all. Files the package skipped
// (ProjectStore::encode's alreadyStored) are taken from the archive by way of `known`.
WriteResult write(const ProjectStore::Package& package, const QString& archivePath, int keep, const QString& workFolder,
                  const QHash<qint64, QString>& known = {}, const QDateTime& now = QDateTime::currentDateTimeUtc());

// Unpacks one backup and reads it as a project (ProjectStore::load), leaving nothing behind in workFolder.
ProjectStore::LoadResult restore(const QString& archivePath, const QString& backupId, const QString& workFolder);

} // namespace Autosave
} // namespace pe
