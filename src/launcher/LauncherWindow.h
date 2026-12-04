#pragma once

#include "launcher/Catalog.h"
#include "launcher/Library.h"

#include <QHash>
#include <QPointer>
#include <QWidget>

#include <functional>
#include <memory>
#include <optional>

class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QNetworkAccessManager;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTimer;
class QToolButton;
class QVBoxLayout;

namespace pe::launcher {

class Installer;
class LocalBuild;

// One line the launcher lists: a channel, or an open (or closed, but still installed) pull request. `available` is
// its newest build on GitHub; `installed` its versions on this computer, newest first.
struct Entry {
    Line line = Line::Stable;
    int pullRequest = 0;
    std::optional<Build> available;
    QList<Build> installed;

    QString key() const; // "stable", "experimental", "pr-7"
    QString heading() const;
    bool updateAvailable() const;
};

// The launcher's window: Stable, Experimental and every pull request with a build, each with what is installed and
// a button that downloads, updates or starts it; the chosen line's release notes beside the list; and, in developer
// mode, a page that builds a branch on this computer (LocalBuild).
class LauncherWindow : public QWidget {
    Q_OBJECT
public:
    struct Options {
        QString libraryFolder;   // Empty: the saved folder, else Library::defaultFolder().
        bool useNetwork = true;  // False: only setReleases() fills the list (tests, screenshots).
    };

    explicit LauncherWindow(QWidget* parent = nullptr);
    explicit LauncherWindow(Options options, QWidget* parent = nullptr);
    ~LauncherWindow() override;

    // The lines listed, as shown.
    static QList<Entry> entries(const QList<Build>& catalog, const QList<Build>& installed, bool catalogKnown);

    // Fills the list from GitHub's releases (JSON), as a refresh would.
    void setReleases(const QByteArray& releases, const QByteArray& latest = {});
    // Reads the releases from GitHub again.
    void refresh();
    QList<Entry> currentEntries() const { return entries_; }
    QString selectedKey() const { return selected_; }
    void select(const QString& key);

    Library& library() { return *library_; }
    Installer& installer() { return *installer_; }

    // The primary action of a line: download, update or start, whichever its button shows.
    void activate(const QString& key);
    // Removes one installed version.
    bool removeVersion(const QString& id);
    // Opens the developer page with `branch` filled in.
    void showLocalBuild(const QString& branch = {});

    static QString releasesUrl();

signals:
    void listChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void buildInterface();
    void makeInstaller();
    QWidget* buildVersionsPage();
    QWidget* buildLocalBuildPage();
    void rebuildList();
    QFrame* makeRow(const Entry& entry);
    void updateRow(const QString& key);
    void showNotes();
    void openSettings();
    void installBuild(const Build& build);
    void installFinished(const QString& id, bool ok, const QString& message);
    void setStatus(const QString& text);
    void fetch(const QString& url, const QString& cacheName, std::function<void(QByteArray, bool)> done);
    void startLocalBuild();
    void applyDeveloperMode();
    std::optional<Entry> entry(const QString& key) const;

    Options options_;
    std::unique_ptr<Library> library_;
    QNetworkAccessManager* network_ = nullptr;
    Installer* installer_ = nullptr;
    LocalBuild* localBuild_ = nullptr;
    QTimer* refreshTimer_ = nullptr;

    QList<Build> catalog_;
    bool catalogKnown_ = false;
    QList<Entry> entries_;
    QString selected_;
    QHash<QString, QString> installing_; // Build id → the line it belongs to.
    QHash<QString, QPair<qint64, qint64>> progress_;
    int pendingFetches_ = 0;
    QByteArray fetchedReleases_, fetchedLatest_;
    bool fetchFailed_ = false;

    QStackedWidget* pages_ = nullptr;
    QPushButton* versionsTab_ = nullptr;
    QPushButton* buildTab_ = nullptr;
    QToolButton* refreshButton_ = nullptr;
    QVBoxLayout* listLayout_ = nullptr;
    QHash<QString, QPointer<QFrame>> rows_;
    QWidget* notes_ = nullptr;
    QVBoxLayout* notesLayout_ = nullptr;
    QLabel* status_ = nullptr;

    QLineEdit* repository_ = nullptr;
    QComboBox* branch_ = nullptr;
    QPushButton* buildButton_ = nullptr;
    QPlainTextEdit* log_ = nullptr;
};

} // namespace pe::launcher
