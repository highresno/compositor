// The launcher (docs/launcher.md): lists the ready-made builds on GitHub, installs them side by side and starts them.

#include "app/Brand.h"
#include "icons/SvgIconProvider.h"
#include "launcher/LauncherWindow.h"
#include "theme/Theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFile>
#include <QSettings>
#include <QTimer>

int main(int argc, char* argv[]) {
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    QApplication::setStyle(QStringLiteral("Fusion"));

    const pe::Brand& brand = pe::Brand::current();
    QApplication::setOrganizationName(brand.organization);
    QApplication::setApplicationName(brand.settingsKey + QStringLiteral("Launcher"));
    QApplication::setApplicationDisplayName(QObject::tr("%1 Launcher").arg(brand.displayName));
    QApplication::setApplicationVersion(QStringLiteral(PE_VERSION));
    QApplication::setWindowIcon(pe::Brand::appIcon());

    pe::Icons::install(std::make_unique<pe::SvgIconProvider>(QStringLiteral(":/icons/tabler")));
    // Light or dark as the editor is set.
    const QString appearance = QSettings(brand.organization, brand.settingsKey).value(QStringLiteral("appearance"), QStringLiteral("Dark")).toString();
    pe::Theme::instance().apply(app, appearance == QStringLiteral("Light") ? pe::ThemeMode::Light : pe::ThemeMode::Dark);

    // --screenshot <file.png> [--releases <file.json>] [--library <folder>]: render once from the given releases
    // instead of GitHub's, save and quit. Used for visual checks in CI.
    QCommandLineParser parser;
    QCommandLineOption screenshot(QStringLiteral("screenshot"), QStringLiteral("Save a screenshot and quit."), QStringLiteral("file"));
    QCommandLineOption releases(QStringLiteral("releases"), QStringLiteral("Read the releases from this file."), QStringLiteral("file"));
    QCommandLineOption library(QStringLiteral("library"), QStringLiteral("Keep versions in this folder."), QStringLiteral("folder"));
    parser.addOptions({screenshot, releases, library});
    parser.addHelpOption();
    parser.process(app);

    pe::launcher::LauncherWindow::Options options;
    options.libraryFolder = parser.value(library);
    options.useNetwork = !parser.isSet(releases);
    pe::launcher::LauncherWindow window(options);
    if (parser.isSet(releases)) {
        QFile file(parser.value(releases));
        if (file.open(QIODevice::ReadOnly)) window.setReleases(file.readAll());
    }
    window.show();
    if (parser.isSet(screenshot)) {
        const QString path = parser.value(screenshot);
        QTimer::singleShot(500, &window, [&window, path] {
            window.grab().save(path);
            QCoreApplication::exit(0);
        });
    }
    return app.exec();
}
