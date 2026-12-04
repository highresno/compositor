#pragma once

#include "app/Brand.h"

#include <QDateTime>
#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QUrl>

#include <functional>
#include <optional>

class QNetworkAccessManager;
class QWidget;

namespace pe {

// One line of what's new. The feed writes it as "New: …", "Improved: …" or "Fixed: …" (packaging/release_notes.py);
// a line without one of those words counts as New.
struct ReleaseNote {
    enum class Kind { New, Improved, Fixed };
    Kind kind = Kind::New;
    QString text;
};

// One release in the update feed: a Sparkle-style appcast (the original's), so the same feed format and tools serve
// both. Each <item> holds <sparkle:version>, <sparkle:shortVersionString>, <changes> (plain text, a line a change),
// optionally <sparkle:releaseNotesLink>, and an <enclosure url="…" length="…" sparkle:os="windows|linux"
// sparkle:sha256="…"/>.
struct UpdateItem {
    QString version;      // Compared, as a version number.
    QString shownVersion; // As people read it.
    // What's new. In the item newest() offers: every build's changes from just after the installed version up to this
    // one, newest first and each change once, so skipping a few builds still shows all they brought.
    QStringList changes;
    int builds = 1; // How many of the feed's builds those changes come from.
    QUrl notesLink; // The release's page, for the full notes.
    QUrl download;
    qint64 length = 0;
    QByteArray sha256; // Hex.
};

// Help › Check for Updates… and the daily check in the background (UpdateDriver.swift, Sparkle's role): the newest
// release for this system, offered with what's new; Install Update downloads it, checks its size and SHA-256 and, on
// Windows, that it is signed by the same publisher as this copy, then runs the installer and quits. Remind Me Later
// asks again next time; Skip This Version stays quiet until a newer one. Each update channel (brand.json
// "updateChannels": Stable from main, Experimental from the experimental branch) has its own feed; the one chosen in
// Settings › Updates is read, and right after a switch its newest build is offered even when it is older than this
// copy, so going back to Stable is one install. Without a feed, the menu says updates aren't set up for this build.
class Updater : public QObject {
    Q_OBJECT
public:
    enum class Choice { Install, Later, Skip };

    explicit Updater(QWidget* window, QObject* parent = nullptr);

    static QString currentVersion();
    // Whether this copy was installed by the launcher (launcher-managed.json beside the program): the launcher keeps
    // it up to date, so the editor doesn't check or install updates itself.
    static bool managedByLauncher();
    static QString systemName(); // "windows", "linux" or "macos", as sparkle:os says it.
    // The newest item in `appcast` for `system` that is newer than `current`; none when there's nothing newer.
    // `switching`: the channel was just changed, so its newest build counts whenever it isn't this very version.
    static std::optional<UpdateItem> newest(const QByteArray& appcast, const QString& current, const QString& system,
                                            bool switching = false);
    // `changes` sorted into kinds, in the order given: New, then Improved, then Fixed.
    static QList<ReleaseNote> releaseNotes(const QStringList& changes);

    static const QList<UpdateChannel>& channels();
    // The channel followed: the saved one, else the first.
    static UpdateChannel channel();
    // Follows another channel: its feed from now on, nothing skipped, and its newest build offered at the next check.
    void setChannel(const QString& id);
    // Whether the next check follows a channel switch.
    static bool switchingChannel();
    // Whether `file` is the download `item` describes.
    static bool matches(const QString& file, const UpdateItem& item);

    QUrl feed() const { return feed_; }
    void setFeed(const QUrl& feed) { feed_ = feed; }
    // When the feed was last read; null before the first check.
    static QDateTime lastChecked();
    bool checksAutomatically() const;
    void setChecksAutomatically(bool on);
    bool downloadsAutomatically() const;
    void setDownloadsAutomatically(bool on);

    // Help › Check for Updates…: says so when there's nothing new. `appcast` given, for tests, instead of the feed.
    void checkNow(std::optional<QByteArray> appcast = std::nullopt);
    // At launch: once a day, unless turned off, and only speaking up when there's something new.
    void checkIfDue();

    // For tests: answers the offer instead of asking, and receives the message shown when nothing is new.
    std::function<Choice(const UpdateItem&)> answer_;
    std::function<void(const QString&)> notice_;
    std::optional<UpdateItem> lastOffer_;

signals:
    void finished();

private:
    void handle(const QByteArray& appcast, bool quiet);
    Choice offer(const UpdateItem& item);
    void install(const UpdateItem& item);
    void tell(const QString& title, const QString& message);

    QPointer<QWidget> window_;
    QNetworkAccessManager* network_ = nullptr;
    QUrl feed_;
    bool busy_ = false;
    bool offeredSwitch_ = false;
};

} // namespace pe
