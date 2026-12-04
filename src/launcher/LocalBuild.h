#pragma once

#include <QObject>
#include <QPointer>
#include <QStringList>

class QProcess;

namespace pe::launcher {

// Developer mode: builds a branch on this computer from a clone of the repository with its one-click build script
// (bygg.bat, docs/bygge-lokalt.md), which fetches the branch, compiles what changed and starts the app. Its output is
// passed on line by line.
class LocalBuild : public QObject {
    Q_OBJECT
public:
    explicit LocalBuild(QObject* parent = nullptr);
    ~LocalBuild() override;

    // The script in a clone of the repository; empty when `repository` has none.
    static QString script(const QString& repository);
    // The program and arguments that build `branch` (empty: the branch checked out) in `repository`.
    static QStringList command(const QString& repository, const QString& branch);

    bool running() const;
    // False, with `error` saying why, when it can't start.
    bool start(const QString& repository, const QString& branch, QString* error = nullptr);
    void stop();

signals:
    void output(const QString& line);
    void finished(bool ok);

private:
    QPointer<QProcess> process_;
    QByteArray pending_;
};

} // namespace pe::launcher
