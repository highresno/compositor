#include "launcher/LocalBuild.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>

namespace pe::launcher {

LocalBuild::LocalBuild(QObject* parent) : QObject(parent) {}

LocalBuild::~LocalBuild() {
    if (process_) process_->disconnect(this);
    stop();
}

QString LocalBuild::script(const QString& repository) {
    if (repository.isEmpty()) return {};
#if defined(Q_OS_WIN)
    const QStringList names{QStringLiteral("bygg.bat")};
#else
    const QStringList names{QStringLiteral("bygg.sh"), QStringLiteral("tools/build-local.sh")};
#endif
    for (const QString& name : names) {
        const QString path = QDir(repository).filePath(name);
        if (QFileInfo::exists(path)) return path;
    }
    return {};
}

QStringList LocalBuild::command(const QString& repository, const QString& branch) {
    const QString path = script(repository);
    if (path.isEmpty()) return {};
    QStringList arguments;
#if defined(Q_OS_WIN)
    arguments << QStringLiteral("cmd.exe") << QStringLiteral("/d") << QStringLiteral("/c") << QDir::toNativeSeparators(path);
#else
    arguments << QStringLiteral("/bin/sh") << path;
#endif
    if (!branch.trimmed().isEmpty()) arguments << branch.trimmed();
    return arguments;
}

bool LocalBuild::running() const { return process_ && process_->state() != QProcess::NotRunning; }

bool LocalBuild::start(const QString& repository, const QString& branch, QString* error) {
    if (running()) return false;
    static const QRegularExpression safeBranch(QStringLiteral("^[A-Za-z0-9._/-]*$"));
    if (!safeBranch.match(branch.trimmed()).hasMatch()) {
        if (error) *error = tr("That isn’t a branch name.");
        return false;
    }
    const QStringList command = LocalBuild::command(repository, branch);
    if (command.isEmpty()) {
        if (error)
            *error = repository.isEmpty() ? tr("Choose the folder of your copy of the repository first.")
                                          : tr("%1 has no build script (bygg.bat). Choose the repository’s folder, or update it.")
                                                .arg(QDir::toNativeSeparators(repository));
        return false;
    }
    auto* process = new QProcess(this);
    process_ = process;
    pending_.clear();
    process->setWorkingDirectory(repository);
    process->setProcessChannelMode(QProcess::MergedChannels);
    connect(process, &QProcess::readyRead, this, [this, process] {
        pending_ += process->readAll();
        qsizetype end;
        while ((end = pending_.indexOf('\n')) >= 0) {
            emit output(QString::fromLocal8Bit(pending_.left(end)).remove(QLatin1Char('\r')));
            pending_.remove(0, end + 1);
        }
    });
    connect(process, &QProcess::finished, this, [this, process](int code, QProcess::ExitStatus status) {
        if (!pending_.isEmpty()) emit output(QString::fromLocal8Bit(pending_).remove(QLatin1Char('\r')));
        pending_.clear();
        process->deleteLater();
        emit finished(status == QProcess::NormalExit && code == 0);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        emit output(tr("The build couldn’t be started: %1").arg(process->errorString()));
        process->deleteLater();
        emit finished(false);
    });
    process->start(command.first(), command.mid(1));
    // The script pauses on failure to keep its window open; there is no window here, so its input is closed.
    process->closeWriteChannel();
    return true;
}

void LocalBuild::stop() {
    if (!running()) return;
#if defined(Q_OS_WIN)
    // The script's compiler and PowerShell too, not only cmd.exe.
    QProcess::execute(QStringLiteral("taskkill"), {QStringLiteral("/T"), QStringLiteral("/F"), QStringLiteral("/PID"),
                                                   QString::number(process_->processId())});
#endif
    process_->kill();
    process_->waitForFinished(3000);
}

} // namespace pe::launcher
