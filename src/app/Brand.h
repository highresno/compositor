#pragma once

#include <QIcon>
#include <QList>
#include <QString>

namespace pe {

// A line of releases people can follow (Settings › Updates): its own branch, and its own appcast.
struct UpdateChannel {
    QString id;          // Saved in settings: "stable", "experimental".
    QString name;        // As shown.
    QString branch;      // The branch its builds come from.
    QString description; // One line on what it brings.
    QString feed;        // Its appcast; empty when this build has none for it.
};

// The product's name and the strings tied to it. Read from resources/brand/brand.json, so renaming the app
// means editing that file (and the icon in resources/brand/icon) and nothing else. Code never spells the product name.
struct Brand {
    QString displayName;
    QString organization;
    QString untitledDocument;
    QString settingsKey;
    // The GitHub repository ("owner/name") whose releases the launcher lists.
    QString repository;
    // The update channels, the first the default. An older brand.json with one "updateFeed" has one Stable channel.
    QList<UpdateChannel> updateChannels;

    static const Brand& current();
    // The app icon at every size in resources/brand/icon/png, for the window and taskbar. The .exe's own icon
    // (Explorer, installer) is app.ico from the same folder, built into the program by CMake.
    static QIcon appIcon();
};

} // namespace pe
