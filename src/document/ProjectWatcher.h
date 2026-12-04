#pragma once

#include <QByteArray>
#include <QFileSystemWatcher>
#include <QObject>
#include <QTimer>

namespace pe {

// Watches an open .comp package for changes written by something else, an AI agent or a script
// (ProjectWatcher.swift, ProjectDigest.swift). Only a real change in content counts: the manifest byte for byte, and
// each image's name and size. A package that was merely touched, or one caught half written, is left alone.
class ProjectWatcher : public QObject {
    Q_OBJECT
public:
    explicit ProjectWatcher(QObject* parent = nullptr);

    void watch(const QString& packagePath); // Empty stops.
    QString path() const { return path_; }
    // The package as it is now counts as known: after an open, a save, or a reload.
    void remember();
    // Events are held while our own save writes the package.
    void setPaused(bool paused) { paused_ = paused; }

    // A fingerprint of the package; empty when it can't be read (half written, or gone).
    static QByteArray digest(const QString& packagePath);

signals:
    void changedOnDisk(); // The content differs from what was last remembered.

private:
    void noteEvent();
    void check();
    void rewatch();

    QFileSystemWatcher watcher_;
    QTimer settle_; // Writers touch several files; wait for them to finish.
    QTimer poll_;   // Windows: a look every so often instead of watching inside the package (see rewatch).
    QString path_;
    QByteArray known_;
    bool paused_ = false;
};

} // namespace pe
