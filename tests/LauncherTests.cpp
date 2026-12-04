// The launcher: GitHub's releases read into builds, versions installed side by side and removed, and its window.

#include "icons/SvgIconProvider.h"
#include "launcher/Catalog.h"
#include "launcher/Installer.h"
#include "launcher/LauncherWindow.h"
#include "launcher/Library.h"
#include "launcher/LocalBuild.h"
#include "theme/Theme.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace pe::launcher;

namespace {

QJsonObject asset(const QString& name, qint64 size = 1000, const QString& digest = {}) {
    QJsonObject a{{QStringLiteral("name"), name},
                  {QStringLiteral("size"), double(size)},
                  {QStringLiteral("browser_download_url"), QStringLiteral("https://example.com/") + name}};
    if (!digest.isEmpty()) a.insert(QStringLiteral("digest"), digest);
    return a;
}

QJsonObject release(const QString& tag, const QString& name, const QString& body, const QJsonArray& assets,
                    const QString& published = QStringLiteral("2026-12-04T08:00:00Z")) {
    return {{QStringLiteral("tag_name"), tag},
            {QStringLiteral("name"), name},
            {QStringLiteral("body"), body},
            {QStringLiteral("draft"), false},
            {QStringLiteral("prerelease"), !tag.startsWith(QLatin1Char('v'))},
            {QStringLiteral("published_at"), published},
            {QStringLiteral("html_url"), QStringLiteral("https://github.com/o/r/releases/tag/") + tag},
            {QStringLiteral("assets"), assets}};
}

// Releases as CI publishes them, for this system.
QByteArray sampleReleases() {
    const QString sys = Catalog::systemName();
    const QString suffix = Catalog::archiveSuffix(sys);
    QJsonArray releases;
    releases.append(release(QStringLiteral("pr-7"), QStringLiteral("PR #7: Canvas overlays follow the pointer"),
                            QStringLiteral("<!-- launcher {\"pr\":7,\"branch\":\"claude/overlays\",\"title\":\"Canvas overlays follow the pointer\"} -->\n"
                                           "Fixed: Overlays follow the pointer on scaled displays"),
                            {asset(QStringLiteral("Compositor-0.1.0.150") + suffix, 5000, QStringLiteral("sha256:ABCDEF"))}));
    releases.append(release(QStringLiteral("experimental-0.1.0.134"), QStringLiteral("0.1.0 (Experimental 134)"),
                            QStringLiteral("New: Variable stroke width\n- Improved: Sharper text"),
                            {asset(QStringLiteral("Compositor-0.1.0.134-setup.exe")), asset(QStringLiteral("Compositor-0.1.0.134") + suffix)}));
    releases.append(release(QStringLiteral("experimental-0.1.0.131"), QStringLiteral("0.1.0 (Experimental 131)"),
                            QStringLiteral("Paths stay sharp"), {asset(QStringLiteral("Compositor-0.1.0.131") + suffix)}));
    // Installer only: not offered, as it can't be kept beside the others.
    releases.append(release(QStringLiteral("experimental-0.1.0.120"), QStringLiteral("0.1.0 (Experimental 120)"), QString(),
                            {asset(QStringLiteral("Compositor-0.1.0.120-setup.exe"))}));
    releases.append(release(QStringLiteral("pr-5"), QStringLiteral("PR #5: Show a short What's new"), QStringLiteral("New: What's new window"),
                            {asset(QStringLiteral("Compositor-0.1.0.149") + suffix)}));
    releases.append(release(QStringLiteral("launcher"), QStringLiteral("Launcher"), QString(), {asset(QStringLiteral("Compositor-Launcher-windows.zip"))}));
    releases.append(release(QStringLiteral("v0.1.0"), QStringLiteral("0.1.0"), QStringLiteral("## What's new\n* First release"),
                            {asset(QStringLiteral("Compositor-0.1.0") + suffix)}));
    return QJsonDocument(releases).toJson();
}

QString program() {
#if defined(Q_OS_WIN)
    return QStringLiteral(PE_APP_EXECUTABLE ".exe");
#else
    return QStringLiteral(PE_APP_EXECUTABLE);
#endif
}

// A portable archive holding a stand-in program, in `folder`; inside `top` when given.
QString makeArchive(const QString& folder, const QString& name, const QString& top = {}) {
    QDir content(QDir(folder).filePath(QStringLiteral("content-") + name));
    content.removeRecursively();
    QDir dir(top.isEmpty() ? content.path() : content.filePath(top));
    dir.mkpath(QStringLiteral("."));
    QFile exe(dir.filePath(program()));
    exe.open(QIODevice::WriteOnly);
    exe.write("stand-in");
    exe.close();
    QFile other(dir.filePath(QStringLiteral("LICENSE")));
    other.open(QIODevice::WriteOnly);
    other.write("MIT");
    other.close();
    const QString archive = QDir(folder).filePath(name);
    QProcess tar;
    tar.setWorkingDirectory(content.path());
#if defined(Q_OS_WIN)
    tar.start(Installer::tarProgram(), {QStringLiteral("-a"), QStringLiteral("-cf"), QDir::toNativeSeparators(archive), QStringLiteral(".")});
#else
    tar.start(Installer::tarProgram(), {QStringLiteral("-czf"), archive, QStringLiteral(".")});
#endif
    tar.waitForFinished();
    return archive;
}

Build buildFor(const QString& archive, Line line, const QString& version, int pr = 0) {
    Build b;
    b.line = line;
    b.pullRequest = pr;
    b.version = version;
    b.shownVersion = version;
    b.id = line == Line::PullRequest ? QStringLiteral("pr-%1-%2").arg(pr).arg(version) : QStringLiteral("%1-%2").arg(lineId(line), version);
    b.download = QUrl::fromLocalFile(archive);
    b.archiveName = QFileInfo(archive).fileName();
    QFile file(archive);
    file.open(QIODevice::ReadOnly);
    const QByteArray data = file.readAll();
    b.size = data.size();
    b.sha256 = QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
    return b;
}

} // namespace

class LauncherTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("PhotoEditorTests"));
        QCoreApplication::setApplicationName(QStringLiteral("LauncherTests"));
        QSettings().clear();
        pe::Icons::install(std::make_unique<pe::SvgIconProvider>(QStringLiteral(":/icons/tabler")));
        pe::Theme::instance().apply(*qApp, pe::ThemeMode::Dark);
    }

    void cleanupTestCase() { QSettings().clear(); }

    void readsReleases() {
        const QList<Build> builds = Catalog::parse(sampleReleases());
        QStringList ids;
        for (const Build& b : builds) ids << b.id;
        QCOMPARE(ids, (QStringList{QStringLiteral("stable-0.1.0"), QStringLiteral("experimental-0.1.0.134"), QStringLiteral("experimental-0.1.0.131"),
                                   QStringLiteral("pr-7-0.1.0.150"), QStringLiteral("pr-5-0.1.0.149")}));
        const Build& pr = builds[3];
        QCOMPARE(pr.line, Line::PullRequest);
        QCOMPARE(pr.pullRequest, 7);
        QCOMPARE(pr.title, QStringLiteral("Canvas overlays follow the pointer"));
        QCOMPARE(pr.branch, QStringLiteral("claude/overlays"));
        QCOMPARE(pr.heading(), QStringLiteral("#7 Canvas overlays follow the pointer"));
        QCOMPARE(pr.notes, QStringList{QStringLiteral("Fixed: Overlays follow the pointer on scaled displays")});
        QCOMPARE(pr.sha256, QByteArray("abcdef"));
        QCOMPARE(pr.size, 5000);
        const Build& experimental = builds[1];
        QCOMPARE(experimental.shownVersion, QStringLiteral("0.1.0 (Experimental 134)"));
        QCOMPARE(experimental.branch, QStringLiteral("experimental"));
        QCOMPARE(experimental.notes, (QStringList{QStringLiteral("New: Variable stroke width"), QStringLiteral("Improved: Sharper text")}));
        QVERIFY(experimental.archiveName.endsWith(Catalog::archiveSuffix(Catalog::systemName())));
        QCOMPARE(builds[0].notes, QStringList{QStringLiteral("First release")});
        // The PR title from the release's name when CI left no details.
        QCOMPARE(Catalog::parse(sampleReleases()).last().title, QStringLiteral("Show a short What's new"));
        // Another system's archive doesn't count.
        QVERIFY(Catalog::parse(sampleReleases(), QStringLiteral("plan9")).isEmpty());
        // One release, as /releases/latest gives it.
        const QJsonArray all = QJsonDocument::fromJson(sampleReleases()).array();
        QCOMPARE(Catalog::parse(QJsonDocument(all.last().toObject()).toJson()).size(), 1);
    }

    void newestOfEachLine() {
        const QList<Build> newest = Catalog::newestOfEach(Catalog::parse(sampleReleases()));
        QStringList ids;
        for (const Build& b : newest) ids << b.id;
        QCOMPARE(ids, (QStringList{QStringLiteral("stable-0.1.0"), QStringLiteral("experimental-0.1.0.134"), QStringLiteral("pr-7-0.1.0.150"),
                                   QStringLiteral("pr-5-0.1.0.149")}));
        QVERIFY(Catalog::newer(QStringLiteral("0.1.0.10"), QStringLiteral("0.1.0.9")));
        QVERIFY(!Catalog::newer(QStringLiteral("0.1.0"), QStringLiteral("0.1.0")));
    }

    void entriesCombineCatalogAndInstalled() {
        const QList<Build> catalog = Catalog::parse(sampleReleases());
        Build oldExperimental = catalog[2]; // 131 installed, 134 out.
        Build closedPr;
        closedPr.line = Line::PullRequest;
        closedPr.pullRequest = 3;
        closedPr.version = QStringLiteral("0.1.0.140");
        closedPr.id = QStringLiteral("pr-3-0.1.0.140");
        const QList<Entry> entries = LauncherWindow::entries(catalog, {oldExperimental, closedPr}, true);
        QStringList keys;
        for (const Entry& e : entries) keys << e.key();
        QCOMPARE(keys, (QStringList{QStringLiteral("stable"), QStringLiteral("experimental"), QStringLiteral("pr-7"), QStringLiteral("pr-5"),
                                    QStringLiteral("pr-3")}));
        QVERIFY(entries[1].updateAvailable());
        QVERIFY(!entries[0].updateAvailable()); // Not installed: a download, not an update.
        QVERIFY(!entries[4].available);
        QCOMPARE(entries[4].installed.size(), 1);
        // The channels are listed even when nothing is known.
        QCOMPARE(LauncherWindow::entries({}, {}, false).size(), 2);
    }

    void installsAndRemoves() {
        QTemporaryDir temp;
        Library library(temp.filePath(QStringLiteral("versions")));
        QDir().mkpath(library.folder());
        QNetworkAccessManager network;
        Installer installer(&library, &network);
        const QString suffix = Catalog::archiveSuffix(Catalog::systemName());

        const Build first = buildFor(makeArchive(temp.path(), QStringLiteral("a") + suffix), Line::Experimental, QStringLiteral("0.1.0.131"));
        QSignalSpy finished(&installer, &Installer::finished);
        installer.install(first);
        QVERIFY(installer.busy(first.id));
        QVERIFY(finished.wait(20000));
        QVERIFY2(finished.first().at(1).toBool(), qPrintable(finished.first().at(2).toString()));
        QVERIFY(library.isInstalled(first.id));
        QVERIFY(QFile::exists(library.executableOf(first.id)));
        QVERIFY(QFile::exists(QDir(library.pathOf(first.id)).filePath(QStringLiteral("LICENSE"))));

        // An archive with everything in one folder is unpacked the same.
        const Build second = buildFor(makeArchive(temp.path(), QStringLiteral("b") + suffix, QStringLiteral("Compositor")), Line::PullRequest,
                                      QStringLiteral("0.1.0.150"), 7);
        installer.install(second);
        QVERIFY(finished.wait(20000));
        QVERIFY2(finished.last().at(1).toBool(), qPrintable(finished.last().at(2).toString()));
        QVERIFY(QFile::exists(library.executableOf(second.id)));

        const QList<Build> installed = library.installed();
        QCOMPARE(installed.size(), 2);
        QCOMPARE(installed[0].id, first.id);
        QCOMPARE(installed[1].pullRequest, 7);
        QCOMPARE(installed[1].line, Line::PullRequest);

        // A download that doesn't match its checksum isn't installed.
        Build corrupt = buildFor(makeArchive(temp.path(), QStringLiteral("c") + suffix), Line::Stable, QStringLiteral("0.2.0"));
        corrupt.sha256 = QByteArray(64, '0');
        installer.install(corrupt);
        QVERIFY(finished.wait(20000));
        QVERIFY(!finished.last().at(1).toBool());
        QVERIFY(!library.isInstalled(corrupt.id));

        // An archive without the program isn't either.
        QString error;
        Build empty = corrupt;
        QFile junk(temp.filePath(QStringLiteral("junk.txt")));
        junk.open(QIODevice::WriteOnly);
        junk.write("x");
        junk.close();
        QVERIFY(!installer.unpack(temp.filePath(QStringLiteral("junk.txt")), empty, &error));
        QVERIFY(!error.isEmpty());

        QVERIFY(library.remove(first.id, &error));
        QVERIFY(!library.isInstalled(first.id));
        QVERIFY(!QDir(library.pathOf(first.id)).exists());
        QVERIFY(!library.remove(QStringLiteral("../x"), &error));
        QCOMPARE(library.installed().size(), 1);
        // Nothing is left in the hidden working folders.
        QVERIFY(QDir(library.folder()).entryList({QStringLiteral(".unpacking-*"), QStringLiteral(".removing-*")}, QDir::Dirs | QDir::Hidden).isEmpty());
    }

    void localBuildCommand() {
        QTemporaryDir repo;
        QVERIFY(LocalBuild::command(repo.path(), QStringLiteral("main")).isEmpty());
#if defined(Q_OS_WIN)
        QFile script(repo.filePath(QStringLiteral("bygg.bat")));
#else
        QFile script(repo.filePath(QStringLiteral("bygg.sh")));
#endif
        script.open(QIODevice::WriteOnly);
        script.write("echo built\n");
        script.close();
        const QStringList command = LocalBuild::command(repo.path(), QStringLiteral("claude/x"));
        QVERIFY(!command.isEmpty());
        QCOMPARE(command.last(), QStringLiteral("claude/x"));
        LocalBuild build;
        QString error;
        QVERIFY(!build.start(repo.path(), QStringLiteral("a; rm -rf /"), &error));
        QVERIFY(!error.isEmpty());
        QSignalSpy output(&build, &LocalBuild::output);
        QSignalSpy finished(&build, &LocalBuild::finished);
        QVERIFY(build.start(repo.path(), QString(), &error));
        QVERIFY(finished.wait(10000));
        QVERIFY(finished.first().at(0).toBool());
        bool saw = false;
        for (const auto& line : output) saw |= line.at(0).toString().contains(QStringLiteral("built"));
        QVERIFY(saw);
    }

    void windowListsAndInstalls() {
        QTemporaryDir temp;
        LauncherWindow::Options options;
        options.libraryFolder = temp.filePath(QStringLiteral("versions"));
        options.useNetwork = false;
        LauncherWindow window(options);
        window.show();
        window.setReleases(sampleReleases());
        QCOMPARE(window.currentEntries().size(), 4);
        QCOMPARE(window.findChildren<QFrame*>(QStringLiteral("LauncherRow")).size(), 4);

        // Selecting a line shows its notes.
        window.select(QStringLiteral("pr-7"));
        auto showing = [&window](const QString& text) {
            const QList<QLabel*> labels = window.findChildren<QLabel*>();
            return std::any_of(labels.cbegin(), labels.cend(), [&](QLabel* l) { return l->isVisible() && l->text().contains(text); });
        };
        QTRY_VERIFY(showing(QStringLiteral("Overlays follow the pointer on scaled displays")));

        // A download through the window: the archive is local here.
        const QString suffix = Catalog::archiveSuffix(Catalog::systemName());
        const Build local = buildFor(makeArchive(temp.path(), QStringLiteral("x") + suffix), Line::Experimental, QStringLiteral("0.1.0.134"));
        QJsonArray releases = QJsonDocument::fromJson(sampleReleases()).array();
        for (int i = 0; i < releases.size(); ++i) {
            QJsonObject r = releases[i].toObject();
            if (r.value(QStringLiteral("tag_name")).toString() != QLatin1String("experimental-0.1.0.134")) continue;
            QJsonObject a{{QStringLiteral("name"), QStringLiteral("Compositor-0.1.0.134") + suffix},
                          {QStringLiteral("size"), double(local.size)},
                          {QStringLiteral("digest"), QStringLiteral("sha256:") + QString::fromLatin1(local.sha256)},
                          {QStringLiteral("browser_download_url"), local.download.toString()}};
            r.insert(QStringLiteral("assets"), QJsonArray{a});
            releases[i] = r;
        }
        window.setReleases(QJsonDocument(releases).toJson());
        QSignalSpy finished(&window.installer(), &Installer::finished);
        window.activate(QStringLiteral("experimental"));
        QVERIFY(finished.wait(20000));
        QVERIFY2(finished.first().at(1).toBool(), qPrintable(finished.first().at(2).toString()));
        QTRY_VERIFY(window.library().isInstalled(QStringLiteral("experimental-0.1.0.134")));
        const auto entries = window.currentEntries();
        QCOMPARE(entries[1].installed.size(), 1);
        QVERIFY(!entries[1].updateAvailable());
        // Its button now starts it.
        QFrame* row = nullptr;
        for (QFrame* r : window.findChildren<QFrame*>(QStringLiteral("LauncherRow")))
            if (r->property("key").toString() == QLatin1String("experimental") && !r->property("key").isNull()) row = r;
        QVERIFY(row);
        bool start = false;
        for (QPushButton* b : row->findChildren<QPushButton*>()) start |= !b->isHidden() && b->text() == QStringLiteral("Start");
        QVERIFY(start);

        QVERIFY(window.removeVersion(QStringLiteral("experimental-0.1.0.134")));
        QVERIFY(!window.library().isInstalled(QStringLiteral("experimental-0.1.0.134")));
    }
};

QTEST_MAIN(LauncherTests)
#include "LauncherTests.moc"
