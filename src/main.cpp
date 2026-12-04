#include "app/Brand.h"
#include "icons/SvgIconProvider.h"
#include "ml/Models.h"
#include "theme/Theme.h"
#include "ui/EditorAutomation.h"
#include "ui/MainWindow.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>
#include <QSettings>
#include <QTimer>

int main(int argc, char* argv[]) {
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    // Fusion draws the same on every Windows version, so the style sheet alone decides the look.
    QApplication::setStyle(QStringLiteral("Fusion"));

    const pe::Brand& brand = pe::Brand::current();
    QApplication::setApplicationName(brand.settingsKey);
    QApplication::setApplicationDisplayName(brand.displayName);
    QApplication::setOrganizationName(brand.organization);
    QApplication::setApplicationVersion(QStringLiteral(PE_VERSION));
    // The app icon for every window (title bar, taskbar, Alt+Tab, Linux docks), at the sizes packaging/icons made.
    QIcon appIcon;
    for (int size : {32, 64, 128, 256, 512}) appIcon.addFile(QStringLiteral(":/brand/app-icon-%1.png").arg(size), QSize(size, size));
    QApplication::setWindowIcon(appIcon);

    // The subject and depth models, for the filters that light or cut out the subject, once they're downloaded.
    pe::ml::install();

    // The icon library: swap this folder (and its map.json) to change every icon in the app.
    pe::Icons::install(std::make_unique<pe::SvgIconProvider>(QStringLiteral(":/icons/tabler")));

    // Dark unless chosen otherwise, as in the original.
    const QString saved = QSettings().value(QStringLiteral("appearance"), QStringLiteral("Dark")).toString();
    pe::Theme::instance().apply(app, saved == QStringLiteral("Light") ? pe::ThemeMode::Light : pe::ThemeMode::Dark);
    QObject::connect(&pe::Theme::instance(), &pe::Theme::changed, [] { pe::Icons::provider().invalidate(); });

    // --screenshot <file.png>: render the window once, save it and quit. Used for visual checks in CI.
    QCommandLineParser parser;
    QCommandLineOption screenshot(QStringLiteral("screenshot"), QStringLiteral("Save a screenshot and quit."), QStringLiteral("file"));
    parser.addOption(screenshot);
    parser.addPositionalArgument(QStringLiteral("files"), QStringLiteral("Projects or images to open."), QStringLiteral("[files...]"));
    parser.process(app);

    pe::MainWindow window;
    window.show();
    if (!parser.positionalArguments().isEmpty()) window.openPaths(parser.positionalArguments());
    // AI apps reach this copy of the editor over MCP (docs/mcp.md); a screenshot run doesn't listen.
    if (!parser.isSet(screenshot)) window.automation()->listen();
    if (parser.isSet(screenshot)) {
        const QString path = parser.value(screenshot);
        QTimer::singleShot(500, &window, [&window, path] {
            window.grab().save(path);
            QCoreApplication::exit(0); // Not quit(): that would close the window and ask about unsaved changes.
        });
    }
    return app.exec();
}
