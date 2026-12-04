#pragma once

#include "launcher/Catalog.h"

#include <QList>
#include <QString>

namespace pe::launcher {

// The versions installed side by side: a folder each under the library's folder, named by the build's id, holding the
// unpacked portable build and launcher-managed.json (the Build it came from). The editor sees that file beside it and
// leaves updating to the launcher (src/app/Updater.cpp).
class Library {
public:
    explicit Library(QString folder);

    static QString markerName(); // "launcher-managed.json"
    // The default folder: the launcher's data folder (%LOCALAPPDATA%\…), "versions" in it.
    static QString defaultFolder();

    QString folder() const { return folder_; }
    QString pathOf(const QString& id) const;
    // The editor's program in an installed build's folder.
    QString executableOf(const QString& id) const;

    // Every installed build, newest first within each line, in the catalog's order.
    QList<Build> installed() const;
    bool isInstalled(const QString& id) const;
    // Records `build` as installed in its folder (written by the installer once the archive is unpacked).
    bool writeMarker(const Build& build) const;
    // Removes an installed build; false (and `error` says why) when its files are in use or can't be deleted.
    bool remove(const QString& id, QString* error = nullptr) const;
    // Starts an installed build, detached; false when it couldn't be started.
    bool launch(const QString& id, const QStringList& arguments = {}) const;

private:
    QString folder_;
};

} // namespace pe::launcher
