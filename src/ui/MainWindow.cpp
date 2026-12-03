#include "ui/MainWindow.h"

#include "app/Brand.h"
#include "document/EditorSession.h"
#include "render/CanvasRulers.h"
#include "render/CanvasView.h"
#include "render/Navigator.h"
#include "theme/Theme.h"
#include "ui/ColorPalette.h"
#include "ui/CommandPalette.h"
#include "ui/ImageDialogs.h"
#include "ui/Controls.h"
#include "ui/LayersPanel.h"
#include "ui/NewCanvasPanel.h"
#include "ui/StatusBar.h"
#include "ui/ToolHeaderBar.h"
#include "ui/ToolRail.h"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDialog>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QStandardPaths>
#include <QKeyEvent>
#include <QToolBar>
#include <QVBoxLayout>

namespace pe {

namespace {

bool isProjectFolder(const QString& path) {
    const QFileInfo info(path);
    return info.isDir() && QFileInfo::exists(info.filePath() + QStringLiteral("/manifest.json"));
}

QString imageFilter() {
    QStringList patterns;
    for (const QByteArray& format : QImageReader::supportedImageFormats()) patterns << QStringLiteral("*.") + QString::fromLatin1(format);
    return QObject::tr("Images (%1)").arg(patterns.join(u' '));
}

QString lastFolder() {
    return QSettings().value(QStringLiteral("files/lastFolder"),
                             QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString();
}

void rememberFolder(const QString& path) {
    QSettings().setValue(QStringLiteral("files/lastFolder"), QFileInfo(path).absolutePath());
}

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent), session_(new EditorSession(this)) {
    setMinimumSize(Theme::size(QStringLiteral("size.window.minWidth")), Theme::size(QStringLiteral("size.window.minHeight")));
    setAcceptDrops(true);

    auto* root = new QWidget(this);
    root->setObjectName(QStringLiteral("EditorRoot"));
    auto* column = new QVBoxLayout(root);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    header_ = new ToolHeaderBar(root);
    column->addWidget(header_);
    QWidget* headerDivider = divider(Qt::Horizontal);
    column->addWidget(headerDivider);

    auto* row = new QHBoxLayout;
    row->setSpacing(0);
    rail_ = new ToolRail(root);
    row->addWidget(rail_);
    QWidget* railDivider = divider(Qt::Vertical);
    row->addWidget(railDivider);

    splitter_ = new QSplitter(Qt::Horizontal, root);
    splitter_->setHandleWidth(Theme::size(QStringLiteral("size.divider")));
    splitter_->setChildrenCollapsible(false);

    // The canvas, with New Canvas over its middle while nothing is open.
    auto* canvasArea = new QWidget(splitter_);
    auto* stack = new QGridLayout(canvasArea);
    stack->setContentsMargins(0, 0, 0, 0);
    stack->setSpacing(0);
    canvas_ = new CanvasView(canvasArea);
    welcome_ = new NewCanvasPanel(canvasArea);
    // View › Rulers: along the top and left of the canvas.
    auto* corner = new CanvasRulerCorner(canvasArea);
    auto* topRuler = new CanvasRuler(Qt::Horizontal, canvas_, canvasArea);
    auto* leftRuler = new CanvasRuler(Qt::Vertical, canvas_, canvasArea);
    rulers_ = {corner, topRuler, leftRuler};
    stack->addWidget(corner, 0, 0);
    stack->addWidget(topRuler, 0, 1);
    stack->addWidget(leftRuler, 1, 0);
    stack->addWidget(canvas_, 1, 1);
    stack->addWidget(welcome_, 0, 0, 2, 2, Qt::AlignCenter);
    stack->setRowStretch(1, 1);
    stack->setColumnStretch(1, 1);

    layers_ = new LayersPanel(session_, splitter_);
    splitter_->addWidget(canvasArea);
    splitter_->addWidget(layers_);
    splitter_->setStretchFactor(0, 1);
    splitter_->setStretchFactor(1, 0);
    row->addWidget(splitter_, 1);
    column->addLayout(row, 1);

    column->addWidget(divider(Qt::Horizontal));
    status_ = new StatusBar(root);
    chrome_ = {header_, headerDivider, rail_, railDivider, status_, layers_};
    column->addWidget(status_);
    setCentralWidget(root);

    canvas_->setSession(session_);
    topRuler->setSession(session_);
    leftRuler->setSession(session_);
    header_->setSession(session_);
    loadViewOptions();
    connect(session_, &EditorSession::viewOptionsChanged, this, &MainWindow::refreshViewOptions);
    rail_->setPalette(new PaletteSwatches(session_, rail_));
    // The Color Picker floats beside the window, first centered on the canvas, then wherever it was left.
    connect(session_, &EditorSession::colorPickerChanged, this, [this] {
        if (!session_->colorPicker()) return;
        if (!picker_) {
            picker_ = new ColorPickerPanel(session_, this);
            picker_->adjustSize();
            const QPoint center = canvas_->mapToGlobal(canvas_->rect().center());
            picker_->move(center - QPoint(picker_->width() / 2, picker_->height() / 2));
        }
        picker_->sync();
        if (!picker_->isVisible()) {
            picker_->show();
            picker_->raise();
        }
    });
    connect(canvas_, &CanvasView::penSeen, header_, [this] { header_->setPenSeen(true); });
    // A stroke the active layer can't take: explained in a sheet, as the original's alert. Not modal to the app, so
    // painting simply stops.
    connect(session_, &EditorSession::paintRefused, this, [this](const QString& message) {
        auto* box = new QMessageBox(QMessageBox::Information, tr("Can’t Paint Here"), message, QMessageBox::Ok, this);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setWindowModality(Qt::WindowModal);
        box->open();
    });
    buildToolbar();
    buildMenus();
    connect(rail_, &ToolRail::toolSelected, this, &MainWindow::selectTool);
    connect(header_, &ToolHeaderBar::selectionShapesChanged, this, [this] {
        rail_->setToolIcon(Tool::Marquee, session_->marqueeKind == OutlineKind::Ellipse ? Icon::ToolMarqueeEllipse : Icon::ToolMarquee);
        rail_->setToolIcon(Tool::Lasso, session_->lassoKind == OutlineKind::Polygonal ? Icon::ToolLassoPolygon : Icon::ToolLasso);
    });
    connect(session_, &EditorSession::documentChanged, this, &MainWindow::refresh);
    connect(session_, &EditorSession::fileChanged, this, &MainWindow::refresh);
    connect(session_, &EditorSession::activeLayerChanged, this, &MainWindow::refresh);
    connect(canvas_, &CanvasView::viewportChanged, this, &MainWindow::refreshStatus);
    connect(welcome_, &NewCanvasPanel::createRequested, this,
            [this](int w, int h, double resolution, std::optional<QColor> background) { session_->newDocument(w, h, resolution, background); });
    connect(welcome_, &NewCanvasPanel::openRequested, this, &MainWindow::openProject);
    connect(welcome_, &NewCanvasPanel::importRequested, this, &MainWindow::importImages);

    QSettings settings;
    if (!restoreGeometry(settings.value(QStringLiteral("window/geometry")).toByteArray())) resize(1180, 760);
    const int layersWidth = settings.value(QStringLiteral("window/layersPanelWidth"),
                                           Theme::size(QStringLiteral("size.layersPanel.minWidth"))).toInt();
    splitter_->setSizes({width() - layersWidth, layersWidth});

    selectTool(Tool::Move);
    refresh();
    welcome_->focusWidth();
}

namespace {
// Where each View option is kept between launches, with its first value.
struct ViewSetting {
    EditorSession::ViewOption option;
    const char* key;
    bool initial;
};
constexpr ViewSetting viewSettings[] = {
    {EditorSession::ViewOption::Grid, "view/grid", false},
    {EditorSession::ViewOption::Guides, "view/guides", true},
    {EditorSession::ViewOption::Rulers, "view/rulers", false},
    {EditorSession::ViewOption::Snap, "view/snap", true},
    {EditorSession::ViewOption::SnapToGuides, "view/snapGuides", true},
    {EditorSession::ViewOption::SnapToGrid, "view/snapGrid", false},
    {EditorSession::ViewOption::SnapToLayers, "view/snapLayers", true},
    {EditorSession::ViewOption::SnapToDocumentBounds, "view/snapBounds", true},
    {EditorSession::ViewOption::LockGuides, "view/lockGuides", false},
    {EditorSession::ViewOption::Distances, "view/distances", false},
    {EditorSession::ViewOption::TransformControls, "view/transformControls", true},
};
} // namespace

void MainWindow::loadViewOptions() {
    QSettings settings;
    loadingViewOptions_ = true;
    for (const ViewSetting& setting : viewSettings)
        session_->setViewOption(setting.option, settings.value(QString::fromLatin1(setting.key), setting.initial).toBool());
    GridAppearance appearance;
    const int preset = GridAppearance::presetNames().indexOf(settings.value(QStringLiteral("view/gridColor")).toString());
    if (preset >= 0) appearance.preset = GridAppearance::Preset(preset);
    if (const QColor custom(settings.value(QStringLiteral("view/gridCustomColor")).toString()); custom.isValid()) appearance.customColor = custom;
    const int style = GridAppearance::styleNames().indexOf(settings.value(QStringLiteral("view/gridStyle")).toString());
    if (style >= 0) appearance.style = GridAppearance::Style(style);
    appearance.opacity = std::clamp(settings.value(QStringLiteral("view/gridOpacity"), appearance.opacity).toInt(),
                                    GridAppearance::minOpacity, GridAppearance::maxOpacity);
    session_->setLayoutGrid(LayoutGrid(settings.value(QStringLiteral("view/gridSpacing"), 64).toInt(),
                                       settings.value(QStringLiteral("view/gridSubdivisions"), 8).toInt()),
                            appearance);
    loadingViewOptions_ = false;
    savedTransformControls_ = session_->viewOption(EditorSession::ViewOption::TransformControls);
}

void MainWindow::saveViewOptions() {
    QSettings settings;
    for (const ViewSetting& setting : viewSettings) settings.setValue(QString::fromLatin1(setting.key), session_->viewOption(setting.option));
    const GridAppearance& appearance = session_->gridAppearance();
    settings.setValue(QStringLiteral("view/gridColor"), GridAppearance::presetNames().value(int(appearance.preset)));
    settings.setValue(QStringLiteral("view/gridCustomColor"), appearance.customColor.name());
    settings.setValue(QStringLiteral("view/gridStyle"), GridAppearance::styleNames().value(int(appearance.style)));
    settings.setValue(QStringLiteral("view/gridOpacity"), appearance.opacity);
    settings.setValue(QStringLiteral("view/gridSpacing"), session_->layoutGrid().spacing());
    settings.setValue(QStringLiteral("view/gridSubdivisions"), session_->layoutGrid().subdivisions());
}

void MainWindow::toggleCanvasOnly() {
    if (!canvasOnly_ && !session_->document()) return;
    canvasOnly_ = !canvasOnly_;
    for (QWidget* widget : chrome_) widget->setVisible(!canvasOnly_);
    toolbar_->setVisible(!canvasOnly_);
    menuBar()->setVisible(!canvasOnly_);
    canvas_->setCanvasOnly(canvasOnly_);
    refreshViewOptions();
    if (canvasOnly_) {
        wasMaximized_ = isMaximized();
        showFullScreen();
    } else if (wasMaximized_) {
        showMaximized();
    } else {
        showNormal();
    }
    canvas_->setFocus();
}

void MainWindow::keyPressEvent(QKeyEvent* event) {
    // Escape that nothing on the canvas used leaves fullscreen.
    if (event->key() == Qt::Key_Escape && canvasOnly_) {
        toggleCanvasOnly();
        return;
    }
    QMainWindow::keyPressEvent(event);
}

void MainWindow::refreshViewOptions() {
    // The Move bar's Show Controls changes an option too; it's kept like the menu's.
    if (!loadingViewOptions_ && session_->viewOption(EditorSession::ViewOption::TransformControls) != savedTransformControls_) {
        savedTransformControls_ = session_->viewOption(EditorSession::ViewOption::TransformControls);
        saveViewOptions();
    }
    if (extras_) {
        const bool move = tool_ == Tool::Move;
        const QSignalBlocker blocker(extras_);
        extras_->setText(move ? tr("Show &Transform Controls") : tr("Show E&xtras"));
        extras_->setChecked(move ? session_->viewOption(EditorSession::ViewOption::TransformControls) : session_->showsExtras());
    }
    for (const auto& [action, option] : viewToggles_) {
        const QSignalBlocker blocker(action);
        action->setChecked(session_->viewOption(EditorSession::ViewOption(option)));
    }
    const bool rulers = session_->document() && !canvasOnly_ && session_->viewOption(EditorSession::ViewOption::Rulers);
    for (QWidget* ruler : rulers_) ruler->setVisible(rulers);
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
    canvas_->setTool(tool);
    status_->setHint(toolInfo(tool).hint);
    refreshViewOptions();
}

void MainWindow::refresh() {
    const bool open = session_->document().has_value();
    welcome_->setVisible(!open);
    for (QAction* action : documentActions_) action->setEnabled(open);
    for (QPushButton* button : zoomButtons_) button->setEnabled(open);
    refreshViewOptions();
    const History& history = session_->history();
    for (const auto& [action, enabled] : layerActions_) action->setEnabled(enabled());
    for (const auto& [action, title] : titledActions_) action->setText(title());
    if (const Layer* active = session_->activeLayer())
        visibilityAction_->setText(active->visible ? tr("&Hide Layer") : tr("&Show Layer"));
    undo_->setEnabled(open && history.canUndo());
    redo_->setEnabled(open && history.canRedo());
    undo_->setText(history.canUndo() ? tr("&Undo %1").arg(history.undoLabel()) : tr("&Undo"));
    redo_->setText(history.canRedo() ? tr("&Redo %1").arg(history.redoLabel()) : tr("&Redo"));

    const QString name = session_->filePath().isEmpty() ? Brand::current().untitledDocument
                                                        : QFileInfo(session_->filePath()).completeBaseName();
    setWindowTitle(open ? QStringLiteral("%1[*] — %2").arg(name, Brand::current().displayName) : Brand::current().displayName);
    setWindowModified(session_->isModified());
    refreshStatus();
}

void MainWindow::refreshStatus() {
    const auto& document = session_->document();
    if (!document) {
        status_->setDocumentInfo({}, {});
        return;
    }
    const double percent = canvas_->viewport().zoom() * 100;
    const QString zoom = std::abs(percent - std::round(percent)) < 0.05 ? QStringLiteral("%1%").arg(qRound(percent))
                                                                       : QStringLiteral("%1%").arg(percent, 0, 'f', 1);
    status_->setDocumentInfo(zoom, tr("%1 × %2 px").arg(document->width).arg(document->height));
}

void MainWindow::showError(const QString& title, const QString& message) {
    QMessageBox::warning(this, title, message);
}

bool MainWindow::confirmDiscard() {
    if (!session_->isModified()) return true;
    const QString name = session_->filePath().isEmpty() ? Brand::current().untitledDocument
                                                        : QFileInfo(session_->filePath()).completeBaseName();
    const auto answer = QMessageBox::question(this, Brand::current().displayName,
                                              tr("Do you want to save the changes to “%1”?").arg(name),
                                              QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Cancel) return false;
    if (answer == QMessageBox::Save) return save(false);
    return true;
}

void MainWindow::newCanvas() {
    if (!confirmDiscard()) return;
    session_->close();
    welcome_->focusWidth();
}

void MainWindow::openProject() {
    const QString path = QFileDialog::getExistingDirectory(this, tr("Open Project"), lastFolder());
    if (path.isEmpty()) return;
    openPaths({path});
}

void MainWindow::importImages() {
    const QStringList paths = QFileDialog::getOpenFileNames(this, tr("Import"), lastFolder(), imageFilter());
    if (paths.isEmpty()) return;
    openPaths(paths);
}

void MainWindow::openPaths(const QStringList& paths) {
    QStringList failures;
    for (const QString& path : paths) {
        rememberFolder(path);
        if (isProjectFolder(path)) {
            if (!confirmDiscard()) return;
            const QString error = session_->open(path);
            if (!error.isEmpty()) failures << QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), error);
        } else {
            const QString error = session_->importImage(path);
            if (!error.isEmpty()) failures << error;
        }
    }
    if (!failures.isEmpty()) showError(tr("Import couldn’t finish"), failures.join(QStringLiteral("\n\n")));
}

bool MainWindow::save(bool asNew) {
    if (!session_->document()) return false;
    QString path = session_->filePath();
    if (asNew || path.isEmpty()) {
        const QString suggested = QDir(lastFolder()).filePath(
            (path.isEmpty() ? Brand::current().untitledDocument : QFileInfo(path).completeBaseName()) + QStringLiteral(".comp"));
        path = QFileDialog::getSaveFileName(this, asNew ? tr("Save As") : tr("Save"), suggested, tr("Project (*.comp)"));
        if (path.isEmpty()) return false;
        if (!path.endsWith(QLatin1String(".comp"), Qt::CaseInsensitive)) path += QStringLiteral(".comp");
        rememberFolder(path);
    }
    const QString error = session_->save(path);
    if (!error.isEmpty()) {
        showError(tr("The project couldn’t be saved"), error);
        return false;
    }
    return true;
}

void MainWindow::exportPng() {
    if (!session_->document()) return;
    const QString base = session_->filePath().isEmpty() ? Brand::current().untitledDocument
                                                        : QFileInfo(session_->filePath()).completeBaseName();
    QString path = QFileDialog::getSaveFileName(this, tr("Export PNG"), QDir(lastFolder()).filePath(base + QStringLiteral(".png")),
                                                tr("PNG image (*.png)"));
    if (path.isEmpty()) return;
    if (!path.endsWith(QLatin1String(".png"), Qt::CaseInsensitive)) path += QStringLiteral(".png");
    rememberFolder(path);
    const QString error = session_->exportPng(path);
    if (!error.isEmpty()) showError(tr("Export couldn’t finish"), error);
}

void MainWindow::closeProject() {
    if (!confirmDiscard()) return;
    session_->close();
}

void MainWindow::buildToolbar() {
    auto* bar = new QToolBar(this);
    toolbar_ = bar;
    bar->setObjectName(QStringLiteral("MainToolbar"));
    bar->setMovable(false);
    bar->setFloatable(false);
    bar->toggleViewAction()->setVisible(false);

    auto pill = [this, bar](const QString& text, const QString& tooltip, std::optional<Icon> icon) {
        auto* button = new QPushButton(text, bar);
        button->setObjectName(QStringLiteral("ToolbarPill"));
        button->setToolTip(tooltip);
        if (icon) {
            const Icon which = *icon;
            button->setIcon(Icons::get(which));
            connect(&Theme::instance(), &Theme::changed, button, [button, which] { button->setIcon(Icons::get(which)); });
        }
        button->setFocusPolicy(Qt::NoFocus);
        return button;
    };

    QPushButton* add = pill(QString(), tr("New canvas (Ctrl+N)"), Icon::Add);
    connect(add, &QPushButton::clicked, this, &MainWindow::newCanvas);
    bar->addWidget(add);
    auto* spacer = new QWidget(bar);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(spacer);

    QPushButton* fit = pill(tr("Fit"), tr("Fit canvas in window (Ctrl+0)"), std::nullopt);
    QPushButton* actual = pill(tr("100%"), tr("Actual pixels (Ctrl+1)"), std::nullopt);
    QPushButton* in = pill(QString(), tr("Zoom in (Ctrl++)"), Icon::ZoomIn);
    QPushButton* out = pill(QString(), tr("Zoom out (Ctrl+-)"), Icon::ZoomOut);
    connect(fit, &QPushButton::clicked, this, [this] { canvas_->fit(true); });
    connect(actual, &QPushButton::clicked, this, [this] { canvas_->zoomToActualPixels(); });
    connect(in, &QPushButton::clicked, this, [this] { canvas_->zoomByStep(1); });
    connect(out, &QPushButton::clicked, this, [this] { canvas_->zoomByStep(-1); });
    zoomButtons_ = {fit, actual, in, out};
    for (QPushButton* button : zoomButtons_) bar->addWidget(button);
    addToolBar(Qt::TopToolBarArea, bar);
}

void MainWindow::buildMenus() {
    const auto add = [this](QMenu* menu, const QString& text, const QList<QKeySequence>& keys, auto slot, bool needsDocument) {
        QAction* action = menu->addAction(text);
        action->setShortcuts(keys);
        connect(action, &QAction::triggered, this, slot);
        if (needsDocument) documentActions_.append(action);
        return action;
    };

    // Shortcuts follow the original with Ctrl for Cmd and Alt for Option.
    QMenu* file = menuBar()->addMenu(tr("&File"));
    add(file, tr("&New Canvas…"), {QKeySequence(Qt::CTRL | Qt::Key_N)}, &MainWindow::newCanvas, false);
    add(file, tr("&Open Project…"), {QKeySequence(Qt::CTRL | Qt::Key_O)}, &MainWindow::openProject, false);
    add(file, tr("&Import…"), {}, &MainWindow::importImages, false);
    file->addSeparator();
    add(file, tr("&Save"), {QKeySequence(Qt::CTRL | Qt::Key_S)}, [this] { save(false); }, true);
    add(file, tr("Save &As…"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S)}, [this] { save(true); }, true);
    file->addSeparator();
    add(file, tr("&Export PNG…"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E)}, &MainWindow::exportPng, true);
    file->addSeparator();
    add(file, tr("&Close Project"), {QKeySequence(Qt::CTRL | Qt::Key_W)}, &MainWindow::closeProject, true);
    file->addSeparator();
    add(file, tr("E&xit"), {QKeySequence(Qt::CTRL | Qt::Key_Q)}, &QWidget::close, false);

    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    undo_ = add(edit, tr("&Undo"), {QKeySequence(Qt::CTRL | Qt::Key_Z)}, [this] { session_->undo(); }, false);
    redo_ = add(edit, tr("&Redo"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), QKeySequence(Qt::CTRL | Qt::Key_Y)},
                [this] { session_->redo(); }, false);

    EditorSession* session = session_;
    {
        const auto addEditAction = [&](const QString& text, const QList<QKeySequence>& keys, auto slot, std::function<bool()> enabled) {
            QAction* action = add(edit, text, keys, slot, false);
            layerActions_.append({action, std::move(enabled)});
            return action;
        };
        edit->addSeparator();
        addEditAction(tr("Cu&t"), {QKeySequence::Cut}, [this] { putOnClipboard(session_->cutSelection()); },
                      [session] { return session->selection() && session->canCopyPixels(); });
        addEditAction(tr("&Copy"), {QKeySequence::Copy}, [this] { putOnClipboard(session_->copySelection()); },
                      [session] { return session->canCopyPixels() || session->canCopyLayer(); });
        addEditAction(tr("Copy &Merged"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C)},
                      [this] { putOnClipboard(session_->copyMergedSelection()); }, [session] { return session->canCopyMerged(); });
        addEditAction(tr("&Paste"), {QKeySequence::Paste}, &MainWindow::pasteFromClipboard,
                      [session] { return session->canEditLayers(); });
        edit->addSeparator();
        addEditAction(tr("Fill with &Foreground Color"), {QKeySequence(Qt::ALT | Qt::Key_Backspace)},
                      [session] { session->fillSelection(false); }, [session] { return session->canEditPixels(); });
        addEditAction(tr("Fill with &Background Color"), {QKeySequence(Qt::CTRL | Qt::Key_Backspace)},
                      [session] { session->fillSelection(true); }, [session] { return session->canEditPixels(); });
        addEditAction(tr("C&lear Selection Pixels"), {}, [session] { session->clearSelectedPixels(); },
                      [session] { return session->selection() && session->canEditPixels(); });
        // Whatever another app copies since replaces what Copy kept here.
        connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
            const QMimeData* data = QGuiApplication::clipboard()->mimeData();
            if (!data || !data->hasFormat(QString::fromLatin1(copyMarker))) session_->forgetCopy();
        });
    }
    QMenu* image = menuBar()->addMenu(tr("&Image"));
    {
        QAction* invert = add(image, tr("&Invert"), {QKeySequence(Qt::CTRL | Qt::Key_I)}, [session] { session->invertPixels(); }, false);
        layerActions_.append({invert, [session] { return session->canInvert(); }});
        titledActions_.append({invert, [this] { return session_->isMaskSelected() ? tr("&Invert Mask") : tr("&Invert"); }});
        image->addSeparator();
        QAction* canvasSize = add(image, tr("Can&vas Size…"), {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C)},
                                  [this] { showCanvasSizeDialog(this, session_); }, false);
        layerActions_.append({canvasSize, [session] { return session->canEditLayers(); }});
        QAction* imageSize = add(image, tr("Image &Size…"), {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_I)},
                                 [this] { showImageSizeDialog(this, session_); }, false);
        layerActions_.append({imageSize, [session] { return session->canEditLayers(); }});
        QAction* trim = add(image, tr("&Trim…"), {}, [this] { showTrimDialog(this, session_); }, false);
        layerActions_.append({trim, [session] { return session->canEditLayers(); }});
        image->addSeparator();
        const auto canvasAction = [&](const QString& text, auto slot) {
            QAction* action = add(image, text, {}, slot, false);
            layerActions_.append({action, [session] { return session->canEditLayers(); }});
        };
        canvasAction(tr("Rotate Canvas 90° &Clockwise"), [session] { session->rotateCanvas(true); });
        canvasAction(tr("Rotate Canvas 90° C&ounterclockwise"), [session] { session->rotateCanvas(false); });
        canvasAction(tr("Flip Canvas &Horizontal"), [session] { session->flipCanvas(true); });
        canvasAction(tr("Flip Canvas &Vertical"), [session] { session->flipCanvas(false); });
    }
    QMenu* layer = menuBar()->addMenu(tr("&Layer"));
    const auto addLayerAction = [&](const QString& text, const QList<QKeySequence>& keys, auto slot, std::function<bool()> enabled) {
        QAction* action = add(layer, text, keys, slot, false);
        layerActions_.append({action, std::move(enabled)});
        return action;
    };
    QAction* duplicate = addLayerAction(tr("D&uplicate Layer"), {QKeySequence(Qt::CTRL | Qt::Key_J)}, [session] { session->layerViaCopy(); },
                                        [session] {
                                            return session->selection() ? session->canCopyPixels()
                                                                        : session->canEditLayers() && session->activeLayer();
                                        });
    titledActions_.append({duplicate, [this] { return session_->selection() ? tr("Layer via &Copy") : tr("D&uplicate Layer"); }});
    layer->addSeparator();
    QAction* clipping = addLayerAction(tr("Create &Clipping Mask"), {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_G)},
                                       [session] { session->toggleSelectedClipping(); },
                                       [session] { return session->canToggleSelectedClipping(); });
    titledActions_.append({clipping, [this] {
                               return session_->releasesSelectedClipping() ? tr("Release &Clipping Mask") : tr("Create &Clipping Mask");
                           }});
    layer->addSeparator();
    addLayerAction(tr("New Blank &Layer"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N)}, [session] { session->addBlankLayer(); },
                   [session] { return session->canEditLayers(); });
    addLayerAction(tr("&Group Selected Layers"), {QKeySequence(Qt::CTRL | Qt::Key_G)}, [session] { session->groupSelectedLayers(); },
                   [session] { return session->canEditLayers(); });
    addLayerAction(tr("&Ungroup Layers"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G)}, [session] { session->ungroupLayers(); },
                   [session] { return session->canUngroupLayers(); });
    addLayerAction(tr("Move &Out of Folder"), {}, [session] { session->moveActiveLayerOutOfGroup(); },
                   [session] { return session->activeLayer() && !session->activeLayer()->parentID.isNull(); });
    addLayerAction(tr("&Rename Layer…"), {}, [this] { layers_->renameActiveLayer(); },
                   [session] { return session->activeLayer() != nullptr; });
    visibilityAction_ = addLayerAction(tr("&Hide Layer"), {QKeySequence(Qt::CTRL | Qt::Key_Comma)},
                                       [session] { session->toggleSelectedLayersVisibility(); },
                                       [session] { return session->activeLayer() != nullptr; });
    layer->addSeparator();
    addLayerAction(tr("Move Layer &Up"), {QKeySequence(Qt::CTRL | Qt::Key_BracketRight)}, [session] { session->moveActiveLayer(1); },
                   [session] { return session->canMoveActiveLayer(1); });
    addLayerAction(tr("Move Layer &Down"), {QKeySequence(Qt::CTRL | Qt::Key_BracketLeft)}, [session] { session->moveActiveLayer(-1); },
                   [session] { return session->canMoveActiveLayer(-1); });
    QAction* merge = addLayerAction(tr("&Merge Down"), {QKeySequence(Qt::CTRL | Qt::Key_E)}, [session] { session->mergeLayers(); },
                                    [session] { return session->canMergeLayers(); });
    titledActions_.append({merge, [this] { return session_->mergeTitle(); }});
    layer->addSeparator();
    addLayerAction(tr("Flip Layer &Horizontal"), {}, [session] { session->flipLayers(true); }, [session] { return session->canTransform(); });
    addLayerAction(tr("Flip Layer &Vertical"), {}, [session] { session->flipLayers(false); }, [session] { return session->canTransform(); });
    {
        QMenu* alignMenu = layer->addMenu(tr("&Align"));
        layerActions_.append({alignMenu->menuAction(), [session] { return session->canAlignLayers(); }});
        for (LayerAlignment alignment : {LayerAlignment::Left, LayerAlignment::HorizontalCenter, LayerAlignment::Right, LayerAlignment::Top,
                                         LayerAlignment::VerticalCenter, LayerAlignment::Bottom}) {
            QAction* action = add(alignMenu, alignmentName(alignment), {}, [session, alignment] { session->alignLayers(alignment); }, false);
            layerActions_.append({action, [session] { return session->canAlignLayers(); }});
        }
        QMenu* distributeMenu = layer->addMenu(tr("D&istribute"));
        layerActions_.append({distributeMenu->menuAction(), [session] { return session->canDistributeLayers(); }});
        for (LayerDistribution distribution : {LayerDistribution::HorizontalCenters, LayerDistribution::VerticalCenters,
                                               LayerDistribution::HorizontalSpacing, LayerDistribution::VerticalSpacing}) {
            QAction* action = add(distributeMenu, distributionName(distribution), {},
                                  [session, distribution] { session->distributeLayers(distribution); }, false);
            layerActions_.append({action, [session] { return session->canDistributeLayers(); }});
        }
    }
    layer->addSeparator();
    QAction* deleteAction = addLayerAction(tr("&Delete Layer"), {}, [session] {
        if (session->isMaskSelected()) session->deleteLayerMask();
        else session->deleteSelectedLayers();
    }, [session] { return session->activeLayer() != nullptr; });
    titledActions_.append({deleteAction, [this] {
                               return session_->isMaskSelected()                    ? tr("&Delete Layer Mask")
                                      : session_->selectedLayerIDs().size() > 1 ? tr("&Delete Layers")
                                                                                 : tr("&Delete Layer");
                           }});
    QMenu* select = menuBar()->addMenu(tr("&Select"));
    {
        const auto addSelectAction = [&](const QString& text, const QList<QKeySequence>& keys, auto slot, std::function<bool()> enabled) {
            QAction* action = add(select, text, keys, slot, false);
            layerActions_.append({action, std::move(enabled)});
            return action;
        };
        addSelectAction(tr("&All"), {QKeySequence(Qt::CTRL | Qt::Key_A)}, [session] { session->selectAll(); },
                        [session] { return session->canEditSelection(); });
        addSelectAction(tr("&Deselect"), {QKeySequence(Qt::CTRL | Qt::Key_D)}, [session] { session->deselect(); },
                        [session] { return session->canEditSelection() && session->selection(); });
        addSelectAction(tr("&Inverse"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I)}, [session] { session->invertSelection(); },
                        [session] { return session->canEditSelection() && session->selection(); });
        addSelectAction(tr("&Layer's Pixels"), {}, [session] { session->loadLayerSelection(session->activeLayer()->id); },
                        [session] { return session->canLoadLayerSelection(); });
        addSelectAction(tr("&Mask's Black Areas"), {}, [session] { session->loadMaskSelection(session->activeLayer()->id); },
                        [session] { return session->canLoadMaskSelection(); });
        select->addSeparator();
        addSelectAction(tr("&Expand…"), {}, [this] { askSelectionAmount(SelectionAmount::Expand); },
                        [session] { return session->canModifySelection(); });
        addSelectAction(tr("&Contract…"), {}, [this] { askSelectionAmount(SelectionAmount::Contract); },
                        [session] { return session->canModifySelection(); });
        addSelectAction(tr("&Feather…"), {}, [this] { askSelectionAmount(SelectionAmount::Feather); },
                        [session] { return session->canModifySelection(); });
    }
    menuBar()->addMenu(tr("Fil&ter"));

    QMenu* view = menuBar()->addMenu(tr("&View"));
    add(view, tr("&Search Commands…"), {QKeySequence(Qt::CTRL | Qt::Key_F)}, &MainWindow::searchCommands, false);
    // A plain F; a text field with focus takes the F first.
    QAction* fullscreen = add(view, tr("Toggle &Fullscreen"), {QKeySequence(Qt::Key_F)}, &MainWindow::toggleCanvasOnly, true);
    fullscreen->setCheckable(true);
    connect(fullscreen, &QAction::toggled, this, [fullscreen, this] {
        const QSignalBlocker blocker(fullscreen);
        fullscreen->setChecked(canvasOnly_);
    });
    view->addSeparator();
    add(view, tr("&Fit on Screen"), {QKeySequence(Qt::CTRL | Qt::Key_0)}, [this] { canvas_->fit(true); }, true);
    add(view, tr("&Actual Pixels"), {QKeySequence(Qt::CTRL | Qt::Key_1)}, [this] { canvas_->zoomToActualPixels(); }, true);
    add(view, tr("Zoom &In"), {QKeySequence(Qt::CTRL | Qt::Key_Plus), QKeySequence(Qt::CTRL | Qt::Key_Equal)},
        [this] { canvas_->zoomByStep(1); }, true);
    add(view, tr("Zoom &Out"), {QKeySequence(Qt::CTRL | Qt::Key_Minus)}, [this] { canvas_->zoomByStep(-1); }, true);
    QAction* navigator = view->addAction(tr("&Navigator (300% and above)"));
    navigator->setCheckable(true);
    navigator->setChecked(QSettings().value(QStringLiteral("navigator/visible"), false).toBool());
    canvas_->navigator()->setEnabledByMenu(navigator->isChecked());
    connect(navigator, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("navigator/visible"), on);
        canvas_->navigator()->setEnabledByMenu(on);
    });
    view->addSeparator();
    {
        using Option = EditorSession::ViewOption;
        const auto toggle = [&](QMenu* menu, const QString& text, Option option, const QList<QKeySequence>& keys) {
            QAction* action = add(menu, text, keys, [this, option](bool on) {
                session_->setViewOption(option, on);
                saveViewOptions();
            }, true);
            action->setCheckable(true);
            viewToggles_.append({action, int(option)});
            return action;
        };
        // Ctrl+H: the Move tool's transform box there; the selection's edges and the guides everywhere else.
        extras_ = add(view, tr("Show &Transform Controls"), {QKeySequence(Qt::CTRL | Qt::Key_H)}, [this](bool on) {
            if (tool_ == Tool::Move) {
                session_->setViewOption(Option::TransformControls, on);
                saveViewOptions();
            } else {
                session_->setShowsExtras(on);
            }
        }, true);
        extras_->setCheckable(true);
        QMenu* show = view->addMenu(tr("S&how"));
        toggle(show, tr("&Grid"), Option::Grid, {QKeySequence(Qt::CTRL | Qt::Key_Apostrophe)});
        toggle(show, tr("G&uides"), Option::Guides, {QKeySequence(Qt::CTRL | Qt::Key_Semicolon)});
        toggle(show, tr("&Distances"), Option::Distances, {});
        add(view, tr("Grid &Settings…"), {}, [this] {
            showGridSettingsDialog(this, session_, [this] { saveViewOptions(); });
        }, true);
        toggle(view, tr("&Rulers"), Option::Rulers, {QKeySequence(Qt::CTRL | Qt::Key_R)});
        view->addSeparator();
        // Shift with ; types : on most layouts, so both are listened for.
        toggle(view, tr("S&nap"), Option::Snap,
               {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Semicolon), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Colon)});
        QMenu* snapTo = view->addMenu(tr("Snap &To"));
        toggle(snapTo, tr("&Guides"), Option::SnapToGuides, {});
        toggle(snapTo, tr("G&rid"), Option::SnapToGrid, {});
        toggle(snapTo, tr("&Layers"), Option::SnapToLayers, {});
        toggle(snapTo, tr("&Document Bounds"), Option::SnapToDocumentBounds, {});
        view->addSeparator();
        toggle(view, tr("&Lock Guides"), Option::LockGuides, {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Semicolon)});
        QAction* clear = add(view, tr("&Clear Guides"), {}, [this] { session_->clearGuides(); }, false);
        layerActions_.append({clear, [this] { return session_->canClearGuides(); }});
    }
    view->addSeparator();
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

    // The menu bar hides in fullscreen; its commands keep their keys.
    for (QAction* action : menuBar()->findChildren<QAction*>())
        if (!action->shortcuts().isEmpty()) addAction(action);

    // Tool keys, without modifiers, as in Photoshop and the original.
    for (const ToolInfo& info : railTools()) {
        auto* action = new QAction(this);
        action->setShortcut(info.shortcut);
        action->setShortcutContext(Qt::WindowShortcut);
        const Tool tool = info.tool;
        connect(action, &QAction::triggered, this, [this, tool] {
            // B is the Brush in Paint mode; E (below) is the same tool erasing.
            if (tool == Tool::Brush) session_->setBrushErasing(false);
            selectTool(tool);
        });
        addAction(action);
    }
    // D and X: default colors and swap.
    auto* resetColors = new QAction(this);
    resetColors->setShortcut(QKeySequence(Qt::Key_D));
    connect(resetColors, &QAction::triggered, session_, &EditorSession::resetPaletteColors);
    addAction(resetColors);
    auto* swapColors = new QAction(this);
    swapColors->setShortcut(QKeySequence(Qt::Key_X));
    connect(swapColors, &QAction::triggered, session_, &EditorSession::swapPaletteColors);
    addAction(swapColors);
    auto* eraser = new QAction(this);
    eraser->setShortcut(QKeySequence(Qt::Key_E));
    eraser->setShortcutContext(Qt::WindowShortcut);
    connect(eraser, &QAction::triggered, this, [this] {
        session_->setBrushErasing(true);
        selectTool(Tool::Brush);
    });
    addAction(eraser);
    auto* none = new QAction(this);
    none->setShortcut(QKeySequence(Qt::Key_A));
    connect(none, &QAction::triggered, this, [this] { selectTool(Tool::Idle); });
    addAction(none);
}

// Search Commands (Ctrl+F): every menu command and tool, by name.
void MainWindow::searchCommands() {
    if (!palette_) palette_ = new CommandPalette(this);
    if (palette_->isVisible()) {
        palette_->hide();
        return;
    }
    refresh(); // Menu titles and states as they are now.
    QList<CommandEntry> entries =
        CommandSearch::menuEntries(menuBar(), {tr("Search Commands…"), tr("Window"), tr("Help"), tr("Appearance")});
    const bool open = session_->document().has_value();
    // Tools, with their modes as separate entries.
    struct ToolEntry {
        QString name;
        Tool tool;
        std::function<void()> mode;
    };
    const QList<ToolEntry> tools = {
        {tr("Move / Transform"), Tool::Move, {}},
        {tr("Rectangular Marquee"), Tool::Marquee, [this] { session_->marqueeKind = OutlineKind::Rectangle; }},
        {tr("Elliptical Marquee"), Tool::Marquee, [this] { session_->marqueeKind = OutlineKind::Ellipse; }},
        {tr("Lasso"), Tool::Lasso, [this] { session_->lassoKind = OutlineKind::Freehand; }},
        {tr("Polygonal Lasso"), Tool::Lasso, [this] { session_->lassoKind = OutlineKind::Polygonal; }},
        {tr("Magic Wand"), Tool::Wand, {}},
        {tr("Crop"), Tool::Crop, {}},
        {tr("Brush"), Tool::Brush, [this] { session_->setBrushErasing(false); }},
        {tr("Eraser"), Tool::Brush, [this] { session_->setBrushErasing(true); }},
        {tr("Spot Healing Brush"), Tool::SpotHealing, {}},
        {tr("Clone Stamp"), Tool::CloneStamp, {}},
        {tr("Blur"), Tool::Blur, {}},
        {tr("Gradient"), Tool::Gradient, {}},
        {tr("Shape"), Tool::Shape, {}},
        {tr("Type"), Tool::Type, {}},
        {tr("Eyedropper"), Tool::Eyedropper, {}},
        {tr("Hand"), Tool::Hand, {}},
        {tr("Zoom"), Tool::Zoom, {}},
    };
    for (const ToolEntry& tool : tools) {
        CommandEntry entry;
        entry.title = tr("Tool › %1").arg(tool.name);
        entry.shortcut = toolInfo(tool.tool).shortcut.toString(QKeySequence::NativeText);
        entry.enabled = open;
        const Tool which = tool.tool;
        const auto mode = tool.mode;
        entry.perform = [this, which, mode] {
            if (mode) mode();
            selectTool(which);
            emit header_->selectionShapesChanged();
        };
        entries.append(entry);
    }
    palette_->open(entries);
}

// Copied pixels go on the system clipboard as an image for other apps, marked so Paste here knows they're its own and
// puts them back where they came from. Layers copied whole carry only the mark.
void MainWindow::putOnClipboard(const std::optional<QImage>& copied) {
    if (!copied) return;
    auto* data = new QMimeData;
    data->setData(QString::fromLatin1(copyMarker), QByteArray("1"));
    if (!copied->isNull()) data->setImageData(*copied);
    QGuiApplication::clipboard()->setMimeData(data);
}

void MainWindow::pasteFromClipboard() {
    const QMimeData* data = QGuiApplication::clipboard()->mimeData();
    if (data && data->hasFormat(QString::fromLatin1(copyMarker)) && session_->hasCopy()) {
        session_->paste();
        return;
    }
    if (data && data->hasImage()) {
        const QImage image = qvariant_cast<QImage>(data->imageData());
        if (!image.isNull()) {
            session_->pasteImage(image.convertToFormat(QImage::Format_ARGB32_Premultiplied));
            return;
        }
    }
    if (session_->hasCopy()) session_->paste();
}

// Select › Expand, Contract and Feather ask for an amount in pixels (SelectionAmountSheet).
void MainWindow::askSelectionAmount(SelectionAmount operation) {
    if (!session_->canModifySelection()) return;
    const int maximum = operation == SelectionAmount::Feather ? 250 : 500;
    const QString name = operation == SelectionAmount::Expand ? tr("Expand") : operation == SelectionAmount::Contract ? tr("Contract") : tr("Feather");
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("SelectionAmountPanel"));
    dialog.setWindowTitle(tr("%1 Selection").arg(name));
    auto* layout = new QVBoxLayout(&dialog);
    const int padding = int(Theme::size(QStringLiteral("size.selectionAmount.padding")));
    layout->setContentsMargins(padding, padding, padding, padding);
    layout->setSpacing(int(Theme::size(QStringLiteral("size.selectionAmount.spacing"))));
    auto* amount = new NumberControl(tr("Amount"), 1, maximum, true, tr("px"), &dialog);
    int value = std::min(session_->selectionModifyAmount, maximum);
    amount->setValue(value);
    layout->addWidget(amount);
    auto* hint = new QLabel(tr("Enter a whole number from 1 to %1 px.").arg(maximum), &dialog);
    hint->setObjectName(QStringLiteral("ToolHeaderNote"));
    hint->setVisible(false);
    layout->addWidget(hint);
    auto* buttons = new QHBoxLayout;
    auto* cancel = new QPushButton(tr("Cancel"), &dialog);
    auto* ok = new QPushButton(tr("OK"), &dialog);
    ok->setObjectName(QStringLiteral("PrimaryButton"));
    ok->setDefault(true);
    buttons->addWidget(cancel);
    buttons->addStretch(1);
    buttons->addWidget(ok);
    layout->addLayout(buttons);
    dialog.setFixedWidth(int(Theme::size(QStringLiteral("size.selectionAmount.width"))));
    connect(amount, &NumberControl::valueEdited, &dialog, [&value](int v) { value = v; });
    connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
    amount->field()->setFocus();
    amount->field()->selectAll();
    if (dialog.exec() != QDialog::Accepted || value < 1 || value > maximum) return;
    session_->selectionModifyAmount = value;
    switch (operation) {
    case SelectionAmount::Expand: session_->expandSelection(value); break;
    case SelectionAmount::Contract: session_->contractSelection(value); break;
    case SelectionAmount::Feather: session_->featherSelection(value); break;
    }
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* event) {
    QStringList paths;
    for (const QUrl& url : event->mimeData()->urls())
        if (url.isLocalFile()) paths << url.toLocalFile();
    if (paths.isEmpty()) return;
    event->acceptProposedAction();
    openPaths(paths);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (!confirmDiscard()) {
        event->ignore();
        return;
    }
    QSettings settings;
    settings.setValue(QStringLiteral("window/geometry"), saveGeometry());
    if (splitter_->sizes().size() == 2) settings.setValue(QStringLiteral("window/layersPanelWidth"), splitter_->sizes().at(1));
    event->accept();
}

} // namespace pe
