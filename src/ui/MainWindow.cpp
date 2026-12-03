#include "ui/MainWindow.h"

#include "app/Brand.h"
#include "render/CanvasView.h"
#include "theme/Theme.h"
#include "ui/LayersPanel.h"
#include "ui/StatusBar.h"
#include "ui/ToolHeaderBar.h"
#include "ui/ToolRail.h"

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QMenuBar>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QToolBar>
#include <QVBoxLayout>

namespace pe {

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(Brand::current().untitledDocument + QStringLiteral(" — ") + Brand::current().displayName);
    setMinimumSize(Theme::size(QStringLiteral("size.window.minWidth")), Theme::size(QStringLiteral("size.window.minHeight")));

    auto* root = new QWidget(this);
    root->setObjectName(QStringLiteral("EditorRoot"));
    auto* column = new QVBoxLayout(root);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    header_ = new ToolHeaderBar(root);
    column->addWidget(header_);
    column->addWidget(divider(Qt::Horizontal));

    auto* row = new QHBoxLayout;
    row->setSpacing(0);
    rail_ = new ToolRail(root);
    row->addWidget(rail_);
    row->addWidget(divider(Qt::Vertical));

    splitter_ = new QSplitter(Qt::Horizontal, root);
    splitter_->setHandleWidth(Theme::size(QStringLiteral("size.divider")));
    splitter_->setChildrenCollapsible(false);
    canvas_ = new CanvasView(splitter_);
    layers_ = new LayersPanel(splitter_);
    splitter_->addWidget(canvas_);
    splitter_->addWidget(layers_);
    splitter_->setStretchFactor(0, 1);
    splitter_->setStretchFactor(1, 0);
    row->addWidget(splitter_, 1);
    column->addLayout(row, 1);

    column->addWidget(divider(Qt::Horizontal));
    status_ = new StatusBar(root);
    column->addWidget(status_);
    setCentralWidget(root);

    buildToolbar();
    buildMenus();
    connect(rail_, &ToolRail::toolSelected, this, &MainWindow::selectTool);

    QSettings settings;
    if (!restoreGeometry(settings.value(QStringLiteral("window/geometry")).toByteArray())) resize(1180, 760);
    const int layersWidth = settings.value(QStringLiteral("window/layersPanelWidth"),
                                           Theme::size(QStringLiteral("size.layersPanel.minWidth"))).toInt();
    splitter_->setSizes({width() - layersWidth, layersWidth});

    selectTool(Tool::Move);
}

QWidget* MainWindow::divider(Qt::Orientation orientation) {
    auto* line = new QFrame(this);
    line->setObjectName(QStringLiteral("Divider"));
    const int thickness = Theme::size(QStringLiteral("size.divider"));
    if (orientation == Qt::Horizontal) line->setFixedHeight(thickness);
    else line->setFixedWidth(thickness);
    return line;
}

void MainWindow::selectTool(Tool tool) {
    tool_ = tool;
    rail_->setCurrentTool(tool);
    header_->setTool(tool);
    status_->setHint(toolInfo(tool).hint);
}

void MainWindow::buildToolbar() {
    auto* bar = new QToolBar(this);
    bar->setObjectName(QStringLiteral("MainToolbar"));
    bar->setMovable(false);
    bar->setFloatable(false);
    bar->toggleViewAction()->setVisible(false);

    auto pill = [this, bar](const QString& text, const QString& tooltip, Icon icon, bool hasIcon) {
        auto* button = new QPushButton(text, bar);
        button->setObjectName(QStringLiteral("ToolbarPill"));
        button->setToolTip(tooltip);
        if (hasIcon) {
            button->setIcon(Icons::get(icon));
            connect(&Theme::instance(), &Theme::changed, button, [button, icon] { button->setIcon(Icons::get(icon)); });
        }
        button->setFocusPolicy(Qt::NoFocus);
        return button;
    };

    bar->addWidget(pill(QString(), tr("New canvas (Ctrl+N)"), Icon::Add, true));
    auto* spacer = new QWidget(bar);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(spacer);
    // Disabled until a document is open, as in the original.
    for (QPushButton* button : {pill(tr("Fit"), tr("Fit canvas in window (Ctrl+0)"), Icon::Add, false),
                                pill(tr("100%"), tr("Actual pixels (Ctrl+1)"), Icon::Add, false),
                                pill(QString(), tr("Zoom in (Ctrl++)"), Icon::ZoomIn, true),
                                pill(QString(), tr("Zoom out (Ctrl+-)"), Icon::ZoomOut, true)}) {
        button->setEnabled(false);
        bar->addWidget(button);
    }
    addToolBar(Qt::TopToolBarArea, bar);
}

void MainWindow::buildMenus() {
    QMenu* file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("&New…"))->setShortcut(QKeySequence::New);
    file->addAction(tr("&Open…"))->setShortcut(QKeySequence::Open);
    file->addSeparator();
    file->addAction(tr("E&xit"), QKeySequence::Quit, this, &QWidget::close);

    menuBar()->addMenu(tr("&Edit"));
    menuBar()->addMenu(tr("&Image"));
    menuBar()->addMenu(tr("&Layer"));
    menuBar()->addMenu(tr("&Select"));
    menuBar()->addMenu(tr("Fil&ter"));

    QMenu* view = menuBar()->addMenu(tr("&View"));
    QMenu* appearance = view->addMenu(tr("Appearance"));
    auto* group = new QActionGroup(this);
    const auto addMode = [&](const QString& name, ThemeMode mode) {
        QAction* action = appearance->addAction(name);
        action->setCheckable(true);
        action->setChecked(Theme::instance().mode() == mode);
        group->addAction(action);
        connect(action, &QAction::triggered, this, [mode] {
            Theme::instance().apply(*qApp, mode);
            QSettings().setValue(QStringLiteral("appearance"), mode == ThemeMode::Dark ? QStringLiteral("Dark") : QStringLiteral("Light"));
        });
    };
    addMode(tr("Dark"), ThemeMode::Dark);
    addMode(tr("Light"), ThemeMode::Light);

    menuBar()->addMenu(tr("&Window"));
    QMenu* help = menuBar()->addMenu(tr("&Help"));
    QAction* renderer = help->addAction(QString());
    renderer->setEnabled(false);
    connect(help, &QMenu::aboutToShow, this, [this, renderer] { renderer->setText(tr("Renderer: %1").arg(canvas_->rendererDescription())); });

    // Tool keys, without modifiers, as in Photoshop and the original.
    for (const ToolInfo& info : railTools()) {
        auto* action = new QAction(this);
        action->setShortcut(info.shortcut);
        action->setShortcutContext(Qt::WindowShortcut);
        const Tool tool = info.tool;
        connect(action, &QAction::triggered, this, [this, tool] { selectTool(tool); });
        addAction(action);
    }
    auto* none = new QAction(this);
    none->setShortcut(QKeySequence(Qt::Key_A));
    connect(none, &QAction::triggered, this, [this] { selectTool(Tool::Idle); });
    addAction(none);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    QSettings settings;
    settings.setValue(QStringLiteral("window/geometry"), saveGeometry());
    if (splitter_->sizes().size() == 2) settings.setValue(QStringLiteral("window/layersPanelWidth"), splitter_->sizes().at(1));
    event->accept();
}

} // namespace pe
