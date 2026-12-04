#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>

namespace pe::launcher {

// The lines of builds the launcher offers, in the order it lists them.
enum class Line { Stable, Experimental, PullRequest };

QString lineId(Line line);  // "stable", "experimental", "pr"
Line lineFromId(const QString& id);

// One ready-made build of the app: a GitHub release of the repository with a portable archive for this system.
// CI publishes them (docs/launcher.md): Stable from v* tags, Experimental from every approved push to the experimental
// branch, and one per open pull request, replaced on every push to it and removed when it closes.
struct Build {
    QString id;           // Unique, and the folder it installs to: "stable-0.2.0", "experimental-0.1.0.134", "pr-7-0.1.0.150".
    Line line = Line::Stable;
    int pullRequest = 0;  // The pull request's number, for Line::PullRequest.
    QString title;        // What the pull request does; empty for the channels.
    QString branch;       // The branch it was built from.
    QString version;      // Comparable: "0.1.0.134".
    QString shownVersion; // As people read it: "0.1.0 (Experimental 134)".
    QStringList notes;    // What's new, a line a change ("New: …", "Improved: …", "Fixed: …" or plain).
    QDateTime published;
    QUrl page;            // The release on GitHub.
    QUrl download;        // The portable archive.
    QString archiveName;
    qint64 size = 0;
    QByteArray sha256;    // Hex, when GitHub reports it.

    // The heading it is listed under: "Stable", "Experimental" or "#7 Canvas overlays follow the pointer".
    QString heading() const;
    QJsonObject toJson() const;
    static Build fromJson(const QJsonObject& json);
};

// Reading GitHub's list of releases (GET /repos/{owner}/{name}/releases) into builds.
class Catalog {
public:
    // "windows" or "linux": which archive a release must carry to count, and what it is called (*-windows.zip,
    // *-linux.tar.gz).
    static QString systemName();
    static QString archiveSuffix(const QString& system);

    // Every release of `json` (an array of releases, or one release) with an archive for `system`, newest first.
    // Releases of other kinds (the launcher's own, installers only) are left out.
    static QList<Build> parse(const QByteArray& json, const QString& system = systemName());
    // The newest build of each line: Stable, Experimental, then each pull request by number, newest first.
    static QList<Build> newestOfEach(const QList<Build>& builds);
    // The notes of a release's text: one line a change, list marks, headings and comments dropped.
    static QStringList notesFromBody(const QString& body);
    // Whether version `a` is newer than `b`.
    static bool newer(const QString& a, const QString& b);
    // Whether `a` and `b` are builds of the same line (the same pull request, for pull requests).
    static bool sameLine(const Build& a, const Build& b);
};

} // namespace pe::launcher
