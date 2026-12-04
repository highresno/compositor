#include "launcher/Installer.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>

namespace pe::launcher {

struct Installer::Job {
    Build build;
    QPointer<QNetworkReply> reply;
    QFile file;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    bool cancelled = false;
};

Installer::Installer(Library* library, QNetworkAccessManager* network, QObject* parent)
    : QObject(parent), library_(library), network_(network) {}

QString Installer::tarProgram() {
#if defined(Q_OS_WIN)
    // Windows' own bsdtar, which reads zip; a tar earlier on PATH (Git's) may not.
    const QString system = QDir(qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows"))).filePath(QStringLiteral("System32/tar.exe"));
    if (QFileInfo::exists(system)) return system;
#endif
    const QString found = QStandardPaths::findExecutable(QStringLiteral("tar"));
    return found.isEmpty() ? QStringLiteral("tar") : found;
}

void Installer::install(const Build& build) {
    if (jobs_.contains(build.id)) return;
    if (!build.download.isValid()) return done(build.id, false, tr("This version has no download."));
    const QDir downloads(QDir(library_->folder()).filePath(QStringLiteral(".downloads")));
    if (!QDir().mkpath(downloads.path())) return done(build.id, false, tr("The folder %1 couldn’t be made.").arg(downloads.path()));

    auto* job = new Job;
    job->build = build;
    job->file.setFileName(downloads.filePath(build.id + QStringLiteral(".part")));
    if (!job->file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        delete job;
        return done(build.id, false, tr("The download couldn’t be saved in %1.").arg(downloads.path()));
    }
    jobs_.insert(build.id, job);

    QNetworkRequest request(build.download);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PhotoEditorLauncher/" PE_VERSION));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply* reply = network_->get(request);
    job->reply = reply;
    const QString id = build.id;
    connect(reply, &QNetworkReply::readyRead, this, [job, reply] {
        const QByteArray data = reply->readAll();
        job->hash.addData(data);
        job->file.write(data);
    });
    connect(reply, &QNetworkReply::downloadProgress, this, [this, id, job](qint64 received, qint64 total) {
        emit progress(id, received, total > 0 ? total : job->build.size);
    });
    connect(reply, &QNetworkReply::finished, this, [this, id, job, reply] {
        reply->deleteLater();
        const QByteArray rest = reply->readAll();
        job->hash.addData(rest);
        job->file.write(rest);
        job->file.close();
        const QString archive = job->file.fileName();
        auto fail = [&](const QString& message) {
            QFile::remove(archive);
            done(id, false, message);
        };
        if (job->cancelled) return fail(tr("Download cancelled."));
        if (reply->error() != QNetworkReply::NoError) return fail(tr("The download failed: %1").arg(reply->errorString()));
        if (job->build.size > 0 && job->file.size() != job->build.size)
            return fail(tr("The download is incomplete (%1 of %2 bytes). Try again.").arg(job->file.size()).arg(job->build.size));
        if (!job->build.sha256.isEmpty() && job->hash.result().toHex() != job->build.sha256)
            return fail(tr("The download doesn’t match its checksum, so it wasn’t installed. Try again."));
        // Unpacking takes a few seconds: off the interface's thread. received < 0 says it has begun.
        emit progress(id, -1, -1);
        const Build build = job->build;
        auto* watcher = new QFutureWatcher<QString>(this);
        connect(watcher, &QFutureWatcher<QString>::finished, this, [this, id, build, archive, watcher] {
            watcher->deleteLater();
            const QString error = watcher->result();
            QFile::remove(archive);
            done(id, error.isEmpty(), error.isEmpty() ? tr("%1 %2 is installed.").arg(build.heading(), build.shownVersion) : error);
        });
        watcher->setFuture(QtConcurrent::run([this, archive, build] {
            QString error;
            return unpack(archive, build, &error) ? QString() : error;
        }));
    });
}

void Installer::cancel(const QString& id) {
    Job* job = jobs_.value(id);
    if (!job) return;
    job->cancelled = true;
    if (job->reply) job->reply->abort();
}

bool Installer::unpack(const QString& archive, const Build& build, QString* error) const {
    const QDir library(library_->folder());
    const QString staging = library.filePath(QStringLiteral(".unpacking-%1-%2").arg(build.id).arg(QDateTime::currentMSecsSinceEpoch()));
    auto fail = [&](const QString& message) {
        QDir(staging).removeRecursively();
        if (error) *error = message;
        return false;
    };
    if (!QDir().mkpath(staging)) return fail(tr("The folder %1 couldn’t be made.").arg(staging));

    QProcess tar;
    tar.setProcessChannelMode(QProcess::MergedChannels);
    tar.start(tarProgram(), {QStringLiteral("-xf"), QDir::toNativeSeparators(archive), QStringLiteral("-C"), QDir::toNativeSeparators(staging)});
    if (!tar.waitForStarted(10000)) return fail(tr("The archive couldn’t be unpacked: tar wasn’t found."));
    tar.closeWriteChannel();
    if (!tar.waitForFinished(10 * 60 * 1000) || tar.exitStatus() != QProcess::NormalExit || tar.exitCode() != 0)
        return fail(tr("The archive couldn’t be unpacked: %1").arg(QString::fromLocal8Bit(tar.readAll()).trimmed()));

    // The program at the archive's top, or in its only folder.
    QString root = staging;
    const QString program = QFileInfo(library_->executableOf(build.id)).fileName();
    if (!QFileInfo::exists(QDir(root).filePath(program))) {
        const QStringList folders = QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        const QStringList files = QDir(root).entryList(QDir::Files);
        if (folders.size() == 1 && files.isEmpty()) root = QDir(root).filePath(folders.first());
    }
    if (!QFileInfo::exists(QDir(root).filePath(program)))
        return fail(tr("The archive doesn’t hold %1, so it wasn’t installed.").arg(program));

    const QString target = library_->pathOf(build.id);
    if (QFileInfo::exists(target)) {
        QString removeError;
        if (!library_->remove(build.id, &removeError)) return fail(removeError);
    }
    if (!QDir().rename(root, target)) return fail(tr("The version couldn’t be moved into %1.").arg(library_->folder()));
    QDir(staging).removeRecursively();
    if (!library_->writeMarker(build)) {
        QDir(target).removeRecursively();
        if (error) *error = tr("The version couldn’t be recorded in %1.").arg(target);
        return false;
    }
    return true;
}

void Installer::done(const QString& id, bool ok, const QString& message) {
    delete jobs_.take(id);
    emit finished(id, ok, message);
}

} // namespace pe::launcher
