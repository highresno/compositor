#pragma once

#include "launcher/Catalog.h"
#include "launcher/Library.h"

#include <QHash>
#include <QObject>
#include <QPointer>

class QNetworkAccessManager;
class QNetworkReply;

namespace pe::launcher {

// Downloads a build's archive, checks its size and SHA-256, unpacks it with the system's tar (built into Windows 10
// and later, which reads zip too) and moves it into the library, where it is listed once its marker is written.
// Nothing is left half installed: the archive and the unpacked files stay in hidden folders until the last step.
class Installer : public QObject {
    Q_OBJECT
public:
    Installer(Library* library, QNetworkAccessManager* network, QObject* parent = nullptr);

    void install(const Build& build);
    void cancel(const QString& id);
    bool busy(const QString& id) const { return jobs_.contains(id); }
    bool busy() const { return !jobs_.isEmpty(); }

    // Unpacks `archive` into the library as `build`; false, with `error` saying why, when it can't be. Public for tests.
    bool unpack(const QString& archive, const Build& build, QString* error) const;
    // The tar program used to unpack.
    static QString tarProgram();

signals:
    void progress(const QString& id, qint64 received, qint64 total);
    void finished(const QString& id, bool ok, const QString& message);

private:
    struct Job;
    void done(const QString& id, bool ok, const QString& message);

    Library* library_;
    QNetworkAccessManager* network_;
    QHash<QString, Job*> jobs_;
};

} // namespace pe::launcher
