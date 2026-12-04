#include "launcher/Library.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace pe::launcher {

Library::Library(QString folder) : folder_(std::move(folder)) {}

QString Library::markerName() { return QStringLiteral("launcher-managed.json"); }

QString Library::defaultFolder() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("versions"));
}

QString Library::pathOf(const QString& id) const { return QDir(folder_).filePath(id); }

QString Library::executableOf(const QString& id) const {
#if defined(Q_OS_WIN)
    return QDir(pathOf(id)).filePath(QStringLiteral(PE_APP_EXECUTABLE ".exe"));
#else
    return QDir(pathOf(id)).filePath(QStringLiteral(PE_APP_EXECUTABLE));
#endif
}

QList<Build> Library::installed() const {
    QList<Build> builds;
    const QDir dir(folder_);
    for (const QString& name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (name.startsWith(QLatin1Char('.'))) continue; // Downloads and unpacking in progress.
        QFile file(QDir(dir.filePath(name)).filePath(markerName()));
        if (!file.open(QIODevice::ReadOnly)) continue;
        Build build = Build::fromJson(QJsonDocument::fromJson(file.readAll()).object());
        build.id = name; // The folder is the truth, should the file have been copied.
        builds.append(build);
    }
    std::stable_sort(builds.begin(), builds.end(), [](const Build& a, const Build& b) {
        if (a.line != b.line) return a.line < b.line;
        if (a.line == Line::PullRequest && a.pullRequest != b.pullRequest) return a.pullRequest > b.pullRequest;
        return Catalog::newer(a.version, b.version);
    });
    return builds;
}

bool Library::isInstalled(const QString& id) const {
    return !id.isEmpty() && QFileInfo::exists(QDir(pathOf(id)).filePath(markerName()));
}

bool Library::writeMarker(const Build& build) const {
    QJsonObject json = build.toJson();
    json.insert(QStringLiteral("installed"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    QSaveFile file(QDir(pathOf(build.id)).filePath(markerName()));
    if (!file.open(QIODevice::WriteOnly)) return false;
    file.write(QJsonDocument(json).toJson());
    return file.commit();
}

bool Library::remove(const QString& id, QString* error) const {
    if (id.isEmpty() || id.contains(QLatin1Char('/')) || id.contains(QLatin1Char('\\')) || id.startsWith(QLatin1Char('.'))) {
        if (error) *error = QStringLiteral("Not an installed version.");
        return false;
    }
    QDir dir(pathOf(id));
    if (!dir.exists()) return true;
    // Moved aside first: a running copy keeps its program locked on Windows, and the move fails before anything is
    // deleted, so a version is never left half removed.
    const QString aside = QDir(folder_).filePath(QStringLiteral(".removing-%1-%2").arg(id).arg(QDateTime::currentMSecsSinceEpoch()));
    if (!QDir().rename(dir.path(), aside)) {
        if (error) *error = QStringLiteral("It couldn’t be removed. Close it if it is running, and try again.");
        return false;
    }
    if (!QDir(aside).removeRecursively()) {
        if (error) *error = QStringLiteral("Some of its files couldn’t be deleted; they are left in %1.").arg(QDir::toNativeSeparators(aside));
        return false;
    }
    return true;
}

bool Library::launch(const QString& id, const QStringList& arguments) const {
    const QString program = executableOf(id);
    if (!QFileInfo(program).isExecutable() && !QFileInfo::exists(program)) return false;
    return QProcess::startDetached(program, arguments, pathOf(id));
}

} // namespace pe::launcher
