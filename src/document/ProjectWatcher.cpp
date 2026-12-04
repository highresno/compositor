#include "document/ProjectWatcher.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QtEndian>

namespace pe {

ProjectWatcher::ProjectWatcher(QObject* parent) : QObject(parent) {
    settle_.setSingleShot(true);
    settle_.setInterval(250);
    connect(&settle_, &QTimer::timeout, this, &ProjectWatcher::check);
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, &ProjectWatcher::noteEvent);
    connect(&watcher_, &QFileSystemWatcher::fileChanged, this, &ProjectWatcher::noteEvent);
    poll_.setInterval(1500);
    connect(&poll_, &QTimer::timeout, this, &ProjectWatcher::check);
}

QByteArray ProjectWatcher::digest(const QString& packagePath) {
    QFile manifest(QDir(packagePath).filePath(QStringLiteral("manifest.json")));
    if (!manifest.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(manifest.readAll());
    QDir images(QDir(packagePath).filePath(QStringLiteral("images")));
    const QFileInfoList files = images.entryInfoList(QDir::Files, QDir::Name);
    for (const QFileInfo& file : files) {
        hash.addData(file.fileName().toUtf8());
        char size[8];
        qToLittleEndian<quint64>(quint64(file.size()), size);
        hash.addData(QByteArrayView(size, 8));
    }
    return hash.result();
}

void ProjectWatcher::watch(const QString& packagePath) {
    if (!watcher_.files().isEmpty()) watcher_.removePaths(watcher_.files());
    if (!watcher_.directories().isEmpty()) watcher_.removePaths(watcher_.directories());
    settle_.stop();
    poll_.stop();
    path_ = packagePath;
    known_.clear();
    if (path_.isEmpty()) return;
    rewatch();
    remember();
}

void ProjectWatcher::rewatch() {
#if defined(Q_OS_WIN)
    // Windows won't rename a folder while anything inside it is held open, and saving (ours or another writer's)
    // swaps the whole package by renaming it. So only the folder around the package is watched, which sees the swap,
    // and a cheap look at the digest every so often catches files rewritten in place.
    const QString around = QFileInfo(path_).absolutePath();
    if (QFileInfo::exists(around) && !watcher_.directories().contains(around)) watcher_.addPath(around);
    if (!poll_.isActive()) poll_.start();
    return;
#endif
    // A writer that replaces the manifest (write, then rename) drops it from the watch: add it back each time.
    for (const QString& path : {path_, QDir(path_).filePath(QStringLiteral("images")), QDir(path_).filePath(QStringLiteral("manifest.json"))})
        if (QFileInfo::exists(path) && !watcher_.files().contains(path) && !watcher_.directories().contains(path)) watcher_.addPath(path);
}

void ProjectWatcher::remember() {
    if (!path_.isEmpty()) known_ = digest(path_);
}

void ProjectWatcher::noteEvent() {
    if (path_.isEmpty()) return;
    settle_.start();
}

void ProjectWatcher::check() {
    rewatch();
    if (paused_) return;
    const QByteArray now = digest(path_);
    if (now.isEmpty() || now == known_) return;
    known_ = now;
    emit changedOnDisk();
}

} // namespace pe
