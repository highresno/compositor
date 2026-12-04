#include "ui/MainWindow.h"
#include "ui/RawDevelopDialog.h"
#include "document/Artboard.h"
#include "document/Flatten.h"
#include "document/ImageExport.h"
#include "document/ImageImport.h"
#include "document/PsdImport.h"
#include "document/ProjectStore.h"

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
#include "ui/AppearancePanel.h"
#include "ui/LibraryPanel.h"
#include "document/SvgImport.h"
#include "document/PdfImport.h"
#include "ui/NewCanvasPanel.h"
#include "ui/ProjectTabs.h"
#include "ui/AdjustmentPanel.h"
#include "ui/ColorRangePanel.h"
#include "ui/EditorAutomation.h"
#include "ui/SettingsDialog.h"
#include "ui/EffectsPanel.h"
#include "ui/ModelDownloads.h"
#include "ui/ExportDialog.h"
#include "ui/StatusBar.h"
#include "ui/CanvasPills.h"
#ifdef PE_HAS_MULTIMEDIA
#include "ui/MovieSource.h"
#include "ui/MovieTimeline.h"
#endif
#include "ui/ToolHeaderBar.h"
#include "ui/ToolRail.h"
#include "ui/Shortcuts.h"
#include "app/Updater.h"
#include "ui/GifTimeline.h"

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
#include <QInputDialog>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <QSet>
#include <QSplitter>
#include <QStackedWidget>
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
    QStringList patterns = ImageImport::filePatterns();
#ifdef PE_HAS_MULTIMEDIA
    patterns << Movie::filePatterns();
#endif
    return QObject::tr("Images (%1)").arg(patterns.join(u' '));
}

// File › Open Recent (RecentProjects.swift): the projects last opened or saved, newest first, leaving out any since
// moved or deleted.
const QString recentKey = QStringLiteral("files/recentProjects");
constexpr int recentCount = 10;

void noteRecent(const QString& path) {
    const QString absolute = QFileInfo(path).absoluteFilePath();
    QStringList list = QSettings().value(recentKey).toStringList();
    list.removeAll(absolute);
    list.prepend(absolute);
    QSettings().setValue(recentKey, list.mid(0, recentCount));
}

QStringList recentProjects() {
    QStringList list;
    for (const QString& path : QSettings().value(recentKey).toStringList())
        if (isProjectFolder(path)) list << path;
    return list;
}

QString lastFolder() {
    return QSettings().value(QStringLiteral("files/lastFolder"),
                             QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString();
}

void rememberFolder(const QString& path) {
    QSettings().setValue(QStringLiteral("files/lastFolder"), QFileInfo(path).absolutePath());
}

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setMinimumSize(Theme::size(QStringLiteral("size.window.minWidth")), Theme::size(QStringLiteral("size.window.minHeight")));
    setAcceptDrops(true);
    pages_ = new QStackedWidget(this);
    pages_->setObjectName(QStringLiteral("ProjectPages"));
    setCentralWidget(pages_);
    models_ = new ModelDownloads(this);
    connect(models_, &ModelDownloads::progress, this, [this](ml::Model model, qint64 received, qint64 total) {
        if (status_)
            status_->setHint(tr("Downloading the %1 model… %2%").arg(ml::modelName(model).toLower()).arg(total > 0 ? received * 100 / total : 0));
    });
    connect(models_, &ModelDownloads::finished, this, [this](ml::Model model, const QString& error) {
        if (status_)
            status_->setHint(error.isEmpty() ? tr("The %1 model is ready").arg(ml::modelName(model).toLower())
                                             : tr("Couldn’t download the %1 model: %2").arg(ml::modelName(model).toLower(), error));
        if (error.isEmpty() && session_) session_->refindSubject();
        // Select › Subject chosen while the model was on its way.
        if (model == ml::Model::Subject && selectSubjectWhenReady_) {
            selectSubjectWhenReady_ = false;
            // Without it, a cut-out's own transparency can still show the subject.
            if (session_) session_->selectSubject();
        }
    });

    QSettings settings;
    if (!restoreGeometry(settings.value(QStringLiteral("window/geometry")).toByteArray())) resize(1180, 760);
    if (settings.value(QStringLiteral("window/workspace")).toString() == QLatin1String("vector")) workspace_ = Workspace::Vector;
    showPage(createPage(untitledName()));
    buildToolbar();
    updater_ = new Updater(this, this);
    automation_ = new EditorAutomation(this);
    buildMenus();
    // Once a day at most, quietly, and not before the window is up.
    QTimer::singleShot(3000, updater_, [this] { updater_->checkIfDue(); });
    selectTool(Tool::Move);
    refresh();
    welcome_->focusWidth();
}

// Each project tab is a page of its own: its session, and the panels showing it. The menus, the toolbar and the tab
// strip stay and act on the page showing.
MainWindow::Page* MainWindow::createPage(const QString& name) {
    auto* page = new Page;
    page->id = QUuid::createUuid();
    page->defaultName = name;
    page->session = new EditorSession(this);
    EditorSession* session = page->session;

    auto* root = new QWidget(pages_);
    root->setObjectName(QStringLiteral("EditorRoot"));
    page->root = root;
    auto* column = new QVBoxLayout(root);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    page->header = new ToolHeaderBar(root);
    column->addWidget(page->header);
    QWidget* headerDivider = divider(Qt::Horizontal);
    column->addWidget(headerDivider);

    auto* row = new QHBoxLayout;
    row->setSpacing(0);
    page->rail = new ToolRail(root);
    row->addWidget(page->rail);
    QWidget* railDivider = divider(Qt::Vertical);
    row->addWidget(railDivider);

    page->splitter = new QSplitter(Qt::Horizontal, root);
    page->splitter->setHandleWidth(Theme::size(QStringLiteral("size.divider")));
    page->splitter->setChildrenCollapsible(false);

    // The canvas, with New Canvas over its middle while nothing is open.
    auto* canvasArea = new QWidget(page->splitter);
    auto* stack = new QGridLayout(canvasArea);
    stack->setContentsMargins(0, 0, 0, 0);
    stack->setSpacing(0);
    page->canvas = new CanvasView(canvasArea);
    page->welcome = new NewCanvasPanel(canvasArea);
    // View › Rulers: along the top and left of the canvas.
    auto* corner = new CanvasRulerCorner(canvasArea);
    auto* topRuler = new CanvasRuler(Qt::Horizontal, page->canvas, canvasArea);
    auto* leftRuler = new CanvasRuler(Qt::Vertical, page->canvas, canvasArea);
    page->rulers = {corner, topRuler, leftRuler};
    stack->addWidget(corner, 0, 0);
    stack->addWidget(topRuler, 0, 1);
    stack->addWidget(leftRuler, 1, 0);
    stack->addWidget(page->canvas, 1, 1);
    stack->addWidget(page->welcome, 0, 0, 2, 2, Qt::AlignCenter);
    // The pills naming how the canvas shows the document (CMYK proof, a mask alone), at its foot.
    page->pills = new CanvasPills(canvasArea);
    stack->addWidget(page->pills, 1, 1, Qt::AlignHCenter | Qt::AlignBottom);
    // A GIF layer's frames, under the canvas while it's the active layer.
    page->timeline = new GifTimeline(session, canvasArea);
    stack->addWidget(page->timeline, 2, 0, 1, 2);
#ifdef PE_HAS_MULTIMEDIA
    // A movie layer's playhead, under the canvas while it's the active layer.
    page->movieTimeline = new MovieTimeline(session, canvasArea);
    stack->addWidget(page->movieTimeline, 3, 0, 1, 2);
#endif
    stack->setRowStretch(1, 1);
    stack->setColumnStretch(1, 1);

    page->layers = new LayersPanel(session, page->splitter);
    connect(page->layers, &LayersPanel::adjustmentMenuRequested, this, [this](const QPoint& at) {
        if (adjustmentMenu_ && adjustmentMenu_->menuAction()->isEnabled()) adjustmentMenu_->popup(at);
    });
    connect(page->layers, &LayersPanel::editAdjustmentRequested, this, &MainWindow::editLayerAdjustment);
    connect(page->layers, &LayersPanel::exportLayersRequested, this, &MainWindow::exportLayers);
    // Layers dragged onto another project's tab are copied there, and that project shows; anywhere else on the strip,
    // into a new project. Alt-dragging duplicates within the panel, so it's never a drag to another project.
    connect(page->layers, &LayersPanel::layersDroppedOutside, this, [this, session](const QList<QUuid>& ids, const QPoint& global) {
        if ((QGuiApplication::keyboardModifiers() & Qt::AltModifier) || !canSwitch() || !tabs_->isVisible()) return;
        const QPoint onStrip = tabs_->mapFromGlobal(global);
        if (!tabs_->rect().contains(onStrip)) return;
        Page* target = nullptr;
        if (const auto id = tabs_->tabAt(onStrip)) {
            for (Page* page : projects_)
                if (page->id == *id) target = page;
            if (!target || target->session == session) return;
        } else {
            target = addProject(false);
        }
        target->session->receiveLayers(*session, ids);
        showPage(target);
    });
    connect(page->layers, &LayersPanel::editSmartObjectRequested, this, &MainWindow::editSmartObject);
    connect(page->layers, &LayersPanel::editTextRequested, this, [this] {
        selectTool(Tool::Type);
        session_->editActiveText();
    });
    // The right column: the Vector workspace's Appearance panel over the Layers panel.
    page->side = new QWidget(page->splitter);
    page->side->setMinimumWidth(Theme::size(QStringLiteral("size.layersPanel.minWidth")));
    page->side->setMaximumWidth(Theme::size(QStringLiteral("size.layersPanel.maxWidth")));
    auto* sideColumn = new QVBoxLayout(page->side);
    sideColumn->setContentsMargins(0, 0, 0, 0);
    sideColumn->setSpacing(0);
    page->appearance = new AppearancePanel(session, page->side);
    sideColumn->addWidget(page->appearance);
    page->appearanceDivider = divider(Qt::Horizontal);
    page->appearanceDivider->setParent(page->side);
    sideColumn->addWidget(page->appearanceDivider);
    page->library = new LibraryPanel(session, page->side);
    sideColumn->addWidget(page->library);
    page->libraryDivider = divider(Qt::Horizontal);
    page->libraryDivider->setParent(page->side);
    sideColumn->addWidget(page->libraryDivider);
    sideColumn->addWidget(page->layers, 1);
    const bool vector = workspace_ == Workspace::Vector;
    page->appearance->setVisible(vector);
    page->appearanceDivider->setVisible(vector);
    page->library->setVisible(vector);
    page->libraryDivider->setVisible(vector);
    page->rail->setWorkspace(workspace_);
    page->splitter->addWidget(canvasArea);
    page->splitter->addWidget(page->side);
    page->splitter->setStretchFactor(0, 1);
    page->splitter->setStretchFactor(1, 0);
    row->addWidget(page->splitter, 1);
    column->addLayout(row, 1);

    column->addWidget(divider(Qt::Horizontal));
    page->status = new StatusBar(root);
    page->chrome = {page->header, headerDivider, page->rail, railDivider, page->status, page->side};
    column->addWidget(page->status);
    pages_->addWidget(root);

    page->canvas->setSession(session);
    page->pills->setSession(session);
    topRuler->setSession(session);
    leftRuler->setSession(session);
    page->header->setSession(session);
    page->rail->setPalette(new PaletteSwatches(session, page->rail));
    // The Layers panel as wide as on the page showing, or as it was left.
    if (current_) {
        page->splitter->setSizes(current_->splitter->sizes());
    } else {
        const int layersWidth = QSettings().value(QStringLiteral("window/layersPanelWidth"),
                                                  Theme::size(QStringLiteral("size.layersPanel.minWidth"))).toInt();
        page->splitter->setSizes({width() - layersWidth, layersWidth});
    }

    const auto showing = [this, page] { return current_ == page; };
    connect(session, &EditorSession::viewOptionsChanged, this, [this, showing] { if (showing()) refreshViewOptions(); });
    // The Color Picker floats beside the window, first centered on the canvas, then wherever it was left.
    connect(session, &EditorSession::colorPickerChanged, this, [this, page] {
        if (!page->session->colorPicker()) return;
        if (!page->picker) {
            page->picker = new ColorPickerPanel(page->session, this);
            page->picker->adjustSize();
            const QPoint center = page->canvas->mapToGlobal(page->canvas->rect().center());
            page->picker->move(center - QPoint(page->picker->width() / 2, page->picker->height() / 2));
            if (current_ == page) picker_ = page->picker;
        }
        page->picker->sync();
        if (!page->picker->isVisible()) {
            page->picker->show();
            page->picker->raise();
        }
        refreshTabs();
    });
    // One effect's editor at a time, open while the session edits one, beside the Layers panel.
    connect(session, &EditorSession::effectsChanged, this, [this, page] {
        const auto editing = page->session->effectsEditing();
        if (!editing) return; // The panel closes itself.
        if (page->effects && page->effects->effect() == *editing) return;
        if (page->effects) page->effects->close();
        page->effects = new EffectsPanel(page->session, this);
        page->effects->adjustSize();
        const QPoint corner = page->layers->mapToGlobal(QPoint(0, 0));
        page->effects->move(corner - QPoint(page->effects->width() + 12, 0));
        page->effects->show();
        page->effects->raise();
    });
    connect(page->canvas, &CanvasView::penSeen, page->header, [page] { page->header->setPenSeen(true); });
    connect(session, &EditorSession::brushSettingsChanged, this, &MainWindow::refreshToolHint);
    // A stroke the active layer can't take: explained in a sheet, as the original's alert. Not modal to the app, so
    // painting simply stops.
    connect(session, &EditorSession::paintRefused, this, [this](const QString& message) {
        auto* box = new QMessageBox(QMessageBox::Information, tr("Can’t Paint Here"), message, QMessageBox::Ok, this);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setWindowModality(Qt::WindowModal);
        box->open();
    });
    connect(session, &EditorSession::actionRefused, this, [this](const QString& title, const QString& message) {
        auto* box = new QMessageBox(QMessageBox::Information, title, message, QMessageBox::Ok, this);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setWindowModality(Qt::WindowModal);
        box->open();
    });
    connect(page->rail, &ToolRail::toolSelected, this, &MainWindow::selectTool);
    connect(session, &EditorSession::wandModeChanged, this, [this, session] {
        if (session == session_ && tool_ == Tool::Wand && session->wandMode() == WandMode::Object) models_->ensure(ml::Model::Subject);
    });
    connect(page->header, &ToolHeaderBar::selectionShapesChanged, this, [page] {
        page->rail->setToolIcon(Tool::Marquee, page->session->marqueeKind == OutlineKind::Ellipse ? Icon::ToolMarqueeEllipse : Icon::ToolMarquee);
        page->rail->setToolIcon(Tool::Lasso, page->session->lassoKind == OutlineKind::Polygonal ? Icon::ToolLassoPolygon : Icon::ToolLasso);
    });
    for (auto signal : {&EditorSession::documentChanged, &EditorSession::fileChanged, &EditorSession::activeLayerChanged,
                        &EditorSession::adjustmentChanged})
        connect(session, signal, this, [this, showing] {
            if (showing()) refresh();
            else refreshTabs();
        });
    // Another app changed the project while there's unsaved work here: revert to the disk's version, or keep this one.
    connect(session, &EditorSession::externalChange, this, [this, session] {
        if (externalChangeAnswer_) {
            if (*externalChangeAnswer_) session->reloadFromDisk();
            return;
        }
        QMessageBox box(QMessageBox::Warning, tr("“%1” was changed on disk.").arg(QFileInfo(session->filePath()).fileName()),
                        tr("“%1” was changed on disk.").arg(QFileInfo(session->filePath()).fileName()), QMessageBox::NoButton, this);
        box.setInformativeText(tr("Another app changed this project. You can revert to the version on disk, losing your unsaved "
                                  "changes, or keep what you have."));
        QPushButton* revert = box.addButton(tr("Revert"), QMessageBox::DestructiveRole);
        box.addButton(tr("Keep Mine"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() == revert) session->reloadFromDisk();
    });
    connect(session, &EditorSession::saveFinished, this, [this](const QString& error) {
        if (!error.isEmpty()) showError(tr("The project couldn’t be saved"), error);
    });
    connect(page->canvas, &CanvasView::viewportChanged, this, [this, showing] { if (showing()) refreshStatus(); });
    // The selection's or shape's size as it's drawn.
    for (auto signal : {&EditorSession::selectionDraftChanged, &EditorSession::shapeChanged})
        connect(session, signal, this, [this, showing] { if (showing()) refreshStatus(); });
    connect(page->welcome, &NewCanvasPanel::createRequested, this,
            [session](int w, int h, double resolution, std::optional<QColor> background) { session->newDocument(w, h, resolution, background); });
    connect(page->welcome, &NewCanvasPanel::openRequested, this, &MainWindow::openProject);
    connect(page->welcome, &NewCanvasPanel::importRequested, this, &MainWindow::importImages);
    projects_.append(page);
    return page;
}

void MainWindow::showPage(Page* page) {
    if (!page || page == current_) return;
    if (canvasOnly_) toggleCanvasOnly();
    if (adjustmentPanel_ && adjustmentPanel_->isVisible()) adjustmentPanel_->reject();
    if (colorRangePanel_ && colorRangePanel_->isVisible()) colorRangePanel_->reject();
    if (current_) {
        // What's being dragged or typed on the page left is finished first, as switching tools does.
        if (current_->session->transformEdit()) current_->session->commitTransform();
    }
    const QList<int> sizes = current_ ? current_->splitter->sizes() : QList<int>{};
    current_ = page;
    session_ = page->session;
    header_ = page->header;
    rail_ = page->rail;
    canvas_ = page->canvas;
    welcome_ = page->welcome;
    layers_ = page->layers;
    status_ = page->status;
    splitter_ = page->splitter;
    rulers_ = page->rulers;
    chrome_ = page->chrome;
    picker_ = page->picker;
    // View options are the app's, not a project's: the page takes them as they were last set.
    loadViewOptions();
    pages_->setCurrentWidget(page->root);
    if (!sizes.isEmpty()) splitter_->setSizes(sizes);
    if (undo_) { // Once the menus are there.
        selectTool(tool_);
        refresh();
    }
    canvas_->setFocus();
}

QString MainWindow::untitledName() const {
    const QString base = Brand::current().untitledDocument;
    QSet<QString> taken;
    for (const Page* page : projects_) taken.insert(pageTitle(page));
    if (!taken.contains(base)) return base;
    for (int number = 2;; ++number)
        if (const QString name = QStringLiteral("%1 %2").arg(base).arg(number); !taken.contains(name)) return name;
}

QString MainWindow::pageTitle(const Page* page) const {
    const QString path = page->session->filePath();
    return path.isEmpty() ? page->defaultName : QFileInfo(path).completeBaseName();
}

// Not the only tab while it's blank: the empty start it would only be replaced with.
bool MainWindow::canClose(const Page* page) const {
    return !(projects_.size() == 1 && !page->session->document() && page->session->filePath().isEmpty());
}

// Busy with something that has to be finished or cancelled where it is: the Color Picker.
bool MainWindow::canSwitch() const { return !session_ || !session_->colorPicker(); }

MainWindow::Page* MainWindow::addProject(bool reuseEmpty) {
    if (reuseEmpty && projects_.size() == 1 && !session_->document() && session_->filePath().isEmpty()) return current_;
    Page* page = createPage(untitledName());
    showPage(page);
    return page;
}

void MainWindow::selectProject(const QUuid& id) {
    if (!canSwitch()) return;
    for (Page* page : projects_)
        if (page->id == id) showPage(page);
}

void MainWindow::moveProject(const QUuid& id, int index) {
    const auto it = std::find_if(projects_.begin(), projects_.end(), [&](const Page* page) { return page->id == id; });
    if (it == projects_.end()) return;
    const qsizetype from = it - projects_.begin();
    projects_.move(from, std::clamp<qsizetype>(index, 0, projects_.size() - 1));
    refreshTabs();
}

bool MainWindow::closeProjectTab(const QUuid& id) {
    if (!canSwitch()) return false;
    const auto it = std::find_if(projects_.begin(), projects_.end(), [&](const Page* page) { return page->id == id; });
    if (it == projects_.end() || !canClose(*it)) return false;
    Page* page = *it;
    // A smart object's tab open from this project closes first, so its edits can still go back into it.
    for (Page* child : QList<Page*>(projects_))
        if (child->smart && child->smart->parent == page->session && !closeProjectTab(child->id)) return false;
    if (!projects_.contains(page)) return true;
    // Asked about on screen, so it's clear which project the question is about.
    showPage(page);
    if (!confirmDiscard()) return false;
    const qsizetype index = projects_.indexOf(page);
    projects_.removeAt(index);
    if (projects_.isEmpty()) {
        current_ = nullptr;
        showPage(createPage(untitledName()));
    } else {
        current_ = nullptr;
        showPage(projects_[std::min(index, projects_.size() - 1)]);
    }
    disconnect(page->session, nullptr, this, nullptr);
    if (page->picker) page->picker->deleteLater();
    pages_->removeWidget(page->root);
    page->root->deleteLater();
    page->session->deleteLater();
    delete page;
    refresh();
    return true;
}

void MainWindow::refreshTabs() {
    if (!tabs_) return;
    QList<ProjectTabStrip::Tab> tabs;
    for (const Page* page : projects_) tabs.append({page->id, pageTitle(page), page->session->isModified(), canClose(page)});
    tabs_->setTabs(tabs, current_ ? current_->id : QUuid());
    tabs_->setSwitchingEnabled(canSwitch());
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

CanvasPills* MainWindow::canvasPills() const {
    return current_ ? current_->pills : nullptr;
}

// View › CMYK › Profile › Load Profile: a CMYK ICC profile picked from anywhere, kept and chosen.
void MainWindow::loadCmykProfile() {
    const QString path = cmykProfilePathHook_ ? cmykProfilePathHook_()
                                              : QFileDialog::getOpenFileName(this, tr("Choose a CMYK ICC profile, such as the one your printer gave you"),
                                                                             QString(), tr("ICC Profiles (*.icc *.icm)"));
    if (path.isEmpty()) return;
    QString error;
    if (const auto profile = Cmyk::load(path, &error)) session_->setProofProfile(profile);
    else showError(tr("The profile couldn’t be loaded"), error);
}

void MainWindow::loadViewOptions() {
    QSettings settings;
    loadingViewOptions_ = true;
    for (const ViewSetting& setting : viewSettings)
        session_->setViewOption(setting.option, settings.value(QString::fromLatin1(setting.key), setting.initial).toBool());
    session_->transformAutoSelect = settings.value(QStringLiteral("view/autoSelect"), false).toBool();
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
    // Switching tools applies a pending gradient, as in Photoshop, and drops a shape being drawn; the Shape tool opens
    // on the kind of the selected shape.
    if (tool != tool_ && session_) {
        session_->resolveGradient();
        session_->cancelShape();
        session_->finishText();
        if (tool == Tool::Shape) session_->adoptShapeKindFromSelection();
    }
    // A tool's key from the other workspace goes there, as the tool needs it.
    if (!toolInWorkspace(tool, workspace_)) setWorkspace(workspace_ == Workspace::Photo ? Workspace::Vector : Workspace::Photo);
    tool_ = tool;
    rail_->setCurrentTool(tool);
    header_->setTool(tool);
    canvas_->setTool(tool);
    refreshToolHint();
    refreshViewOptions();
    // The Magic tool's Object mode finds objects with the subject model, fetched the first time it's chosen.
    if (tool == Tool::Wand && session_ && session_->wandMode() == WandMode::Object) models_->ensure(ml::Model::Subject);
}

void MainWindow::setWorkspace(Workspace workspace) {
    const bool changed = workspace != workspace_;
    workspace_ = workspace;
    const bool vector = workspace == Workspace::Vector;
    for (Page* page : projects_) {
        page->rail->setWorkspace(workspace);
        page->appearance->setVisible(vector);
        page->appearanceDivider->setVisible(vector);
        page->library->setVisible(vector);
        page->libraryDivider->setVisible(vector);
    }
    for (int i = 0; i < workspaceButtons_.size(); ++i) workspaceButtons_[i]->setChecked(i == int(workspace));
    for (int i = 0; i < workspaceActions_.size(); ++i) workspaceActions_[i]->setChecked(i == int(workspace));
    if (!changed) return;
    QSettings().setValue(QStringLiteral("window/workspace"), vector ? QStringLiteral("vector") : QStringLiteral("photo"));
    // The tool in hand stays if the new workspace has it; otherwise Move, which both have.
    if (!toolInWorkspace(tool_, workspace)) selectTool(Tool::Move);
    else rail_->setCurrentTool(tool_);
}

// The status bar's hint for the tool in hand; the Blur tool's follows its mode.
void MainWindow::refreshToolHint() {
    QString hint = toolInfo(tool_).hint;
    if (tool_ == Tool::Blur && session_ && session_->blurMode() != BlurToolMode::Blur)
        hint.replace(QStringLiteral("Drag to soften"), session_->blurMode() == BlurToolMode::Smudge ? tr("Drag to smudge") : tr("Drag to push pixels"));
    status_->setHint(hint);
}

void MainWindow::beginAdjustment(AdjustmentKind kind) {
    // One at a time; one that just closed is only waiting to be deleted.
    if (adjustmentPanel_ && adjustmentPanel_->isVisible()) return;
    if (!session_->beginAdjustment(kind)) return;
    // The models these find the subject and depth with, fetched the first time; the layer's transparency and a guess
    // at the depth stand in until they're here.
    if (needsSubject(kind)) models_->ensure(ml::Model::Subject);
    if (kind == AdjustmentKind::VolumetricLight) models_->ensure(ml::Model::Depth);
    showAdjustmentPanel();
}

void MainWindow::selectSubject() {
    // The subject model is fetched the first time; the selection follows once it's here.
    if (ml::isAvailable() && !ml::isInstalled(ml::Model::Subject)) {
        selectSubjectWhenReady_ = true;
        models_->ensure(ml::Model::Subject);
        return;
    }
    session_->selectSubject();
}

void MainWindow::addAdjustmentLayer(AdjustmentKind kind) {
    if (adjustmentPanel_ && adjustmentPanel_->isVisible()) return;
    const QUuid id = session_->addAdjustmentLayer(kind);
    if (!id.isNull() && kind != AdjustmentKind::Invert) editLayerAdjustment(id);
}

void MainWindow::editLayerAdjustment(const QUuid& id) {
    if (adjustmentPanel_ && adjustmentPanel_->isVisible()) return;
    if (!session_->beginLayerAdjustmentEdit(id)) return;
    showAdjustmentPanel();
}

void MainWindow::beginColorRange() {
    if ((adjustmentPanel_ && adjustmentPanel_->isVisible()) || (colorRangePanel_ && colorRangePanel_->isVisible())) return;
    session_->beginColorRange();
    if (!session_->colorRange()) return;
    auto* panel = new ColorRangePanel(session_, this);
    colorRangePanel_ = panel;
    panel->show();
    // Where the adjustment dialogs go (the original shares their panel's place).
    const QRect area(canvas_->mapToGlobal(QPoint(0, 0)), canvas_->size());
    panel->adjustSize();
    panel->move(area.right() - panel->width() / 2, area.center().y() - panel->height() / 2);
}

void MainWindow::showAdjustmentPanel() {
    auto* panel = new AdjustmentPanel(session_, this);
    adjustmentPanel_ = panel;
    panel->show();
    // Over the canvas's right edge, where the layers panel begins, centered top to bottom (FloatingPanelPlacement).
    const QRect area(canvas_->mapToGlobal(QPoint(0, 0)), canvas_->size());
    panel->adjustSize();
    panel->move(area.right() - panel->width() / 2, area.center().y() - panel->height() / 2);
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
    refreshTabs();
    if (closeAction_) closeAction_->setEnabled(current_ && canClose(current_));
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
    // A shape being dragged out, or else the selection: its size, and its feather (ContentView.swift statusBar).
    QString measure;
    if (const auto& draft = session_->shapeDraft()) {
        if (draft->style.kind == ShapeKind::Line && draft->end)
            measure = tr("Line %1 px").arg(qRound(QLineF(draft->anchor, *draft->end).length()));
        else if (draft->style.kind != ShapeKind::Line)
            measure = tr("Shape %1 × %2 px").arg(qRound(draft->rect.width())).arg(qRound(draft->rect.height()));
    } else if (const auto size = session_->selectionSize()) {
        measure = tr("Selection %1 × %2 px").arg(size->width()).arg(size->height());
        if (const auto feather = session_->selectionFeather()) measure += tr(" · Feather %1 px").arg(*feather);
    }
    status_->setMeasure(measure);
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

// A new tab with New Canvas in it; the project showing stays as it is in its own.
void MainWindow::newCanvas() {
    if (!canSwitch()) return;
    addProject(false);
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

// A project folder in a tab of its own; one already open is just shown. Why it couldn't be opened, or empty.
QString MainWindow::openProjectAt(const QString& path) {
    const QString canonical = QFileInfo(path).canonicalFilePath();
    const auto open = std::find_if(projects_.begin(), projects_.end(), [&](const Page* page) {
        return !page->session->filePath().isEmpty() && QFileInfo(page->session->filePath()).canonicalFilePath() == canonical;
    });
    if (open != projects_.end()) {
        noteRecent(path);
        selectProject((*open)->id);
        return {};
    }
    Page* previous = current_;
    Page* page = addProject(true);
    const QString error = session_->open(path);
    if (error.isEmpty()) {
        noteRecent(path);
        return {};
    }
    // A failed open leaves no broken tab behind.
    if (page != previous && !session_->document()) {
        projects_.removeAll(page);
        disconnect(page->session, nullptr, this, nullptr);
        pages_->removeWidget(page->root);
        page->root->deleteLater();
        page->session->deleteLater();
        delete page;
        current_ = nullptr;
        showPage(previous);
    }
    return error;
}

void MainWindow::openPaths(const QStringList& paths) {
    QStringList failures;
    for (const QString& path : paths) {
        rememberFolder(path);
        if (isProjectFolder(path)) {
            if (!canSwitch()) return;
            if (const QString error = openProjectAt(path); !error.isEmpty())
                failures << QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), error);
        } else if (const QString error = importFile(path); !error.isEmpty()) {
            failures << error;
        }
    }
    if (!failures.isEmpty()) showError(tr("Import couldn’t finish"), failures.join(QStringLiteral("\n\n")));
}

// An image, Photoshop file or movie into the project showing; the reason when it couldn't be.
QString MainWindow::importFile(const QString& path, bool interactive) {
    if (PsdImport::matches(path)) return importPhotoshop(path);
    if (Movie::matches(path)) return importMovie(path);
    const bool begins = !session_->document() && session_->filePath().isEmpty();
    // An SVG comes in as paths, each shape a path layer; one the reader can't take is drawn into pixels as before.
    if (ImageImport::isSvg(path)) {
        const SvgImport::Result read = SvgImport::readFile(path);
        if (read.error.isEmpty() && read.paths > 0) {
            session_->importDocument(read.document, QFileInfo(path).completeBaseName(), std::nullopt, tr("Import SVG"));
            if (begins && session_->document()) {
                current_->defaultName = QFileInfo(path).completeBaseName();
                refreshTabs();
                setWorkspace(Workspace::Vector);
            }
            return {};
        }
    }
    // A PDF or Illustrator file comes in as paths, each page an artboard; one with nothing readable is drawn into pixels
    // as before (PDF), or refused (.ai without a PDF part).
    if (PdfImport::matches(path)) {
        const PdfImport::Result read = PdfImport::readFile(path);
        const bool any = std::any_of(read.document.layers.begin(), read.document.layers.end(), [](const Layer& layer) { return !layer.isGroup; });
        if (read.error.isEmpty() && any) {
            session_->importDocument(read.document, QFileInfo(path).completeBaseName(), std::nullopt,
                                     ImageImport::isPdf(path) ? tr("Import PDF") : tr("Import Illustrator File"));
            if (begins && session_->document()) {
                current_->defaultName = QFileInfo(path).completeBaseName();
                refreshTabs();
                setWorkspace(Workspace::Vector);
            }
            lastImportNotes_ = read.skipped;
            if (interactive && !read.skipped.isEmpty()) {
                auto* box = new QMessageBox(QMessageBox::Information, tr("Opened with changes"),
                                            tr("%1 opened as paths. Some things changed on the way in:").arg(QFileInfo(path).fileName()),
                                            QMessageBox::Ok, this);
                box->setInformativeText(QStringLiteral("• ") + read.skipped.join(QStringLiteral("\n• ")));
                box->setAttribute(Qt::WA_DeleteOnClose);
                box->setWindowModality(Qt::WindowModal);
                box->open();
            }
            return {};
        }
        if (!ImageImport::isPdf(path))
            return QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), read.error.isEmpty() ? tr("Nothing in the file could be read.") : read.error);
    }
    // A camera RAW is developed first: what to keep of its range is chosen, not assumed.
    std::optional<RawDevelop::Settings> developed;
    bool opensCameraRaw = false;
    if (interactive && ImageImport::isRaw(path) && ImageImport::canReadRaw()) {
        const auto asShot = RawDevelop::asShot(path);
        if (!asShot) return QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), tr("The file couldn’t be read."));
        RawDevelopDialog dialog(path, *asShot, this);
        if (rawDevelopHook) rawDevelopHook(dialog);
        else if (dialog.exec() != QDialog::Accepted) return {};
        if (dialog.result() != QDialog::Accepted) return {};
        developed = dialog.settings().clamped();
        opensCameraRaw = dialog.opensCameraRaw();
    }
    const QString error = session_->importImage(path, std::nullopt, developed ? &*developed : nullptr);
    if (!error.isEmpty()) return error;
    // A CMYK file: proofing and CMYK export go back to the inks it was made for.
    if (const auto& profile = session_->lastImportCmykProfile()) session_->setProofProfile(Cmyk::adopt(*profile));
    // Developed with Camera Raw… : on into the Camera Raw filter on the new layer.
    if (opensCameraRaw) QTimer::singleShot(0, this, [this] { beginAdjustment(AdjustmentKind::CameraRaw); });
    // A document begun from an image is named after it until it's saved, as an opened project is.
    if (begins && session_->document()) {
        current_->defaultName = QFileInfo(path).completeBaseName();
        refreshTabs();
    }
    return {};
}

// A movie: its first frame as a layer, linked to the file so the timeline under the canvas can pick another.
QString MainWindow::importMovie(const QString& path) {
    const QString fileName = QFileInfo(path).fileName();
#ifdef PE_HAS_MULTIMEDIA
    const MovieSource::Opened opened = MovieSource::open(path);
    if (!opened.error.isEmpty()) return QStringLiteral("%1: %2").arg(fileName, opened.error);
    const QSize size = opened.frame.size();
    if (std::max(size.width(), size.height()) > DocumentLimits::maxSide ||
        qint64(size.width()) * size.height() > DocumentLimits::remainingPixels(session_->document() ? &*session_->document() : nullptr))
        return QStringLiteral("%1: %2").arg(fileName, tr("The movie\u2019s frames are too large for this project."));
    const bool begins = !session_->document() && session_->filePath().isEmpty();
    session_->insertMovie(opened.frame, MovieLink::forFile(path, opened.duration), QFileInfo(path).completeBaseName());
    if (begins && session_->document()) {
        current_->defaultName = QFileInfo(path).completeBaseName();
        refreshTabs();
    }
    return {};
#else
    return QStringLiteral("%1: %2").arg(fileName, tr("This build can\u2019t read movies."));
#endif
}

// A Photoshop file: its conversion report first, then its layers, or each artboard in a tab of its own.
QString MainWindow::importPhotoshop(const QString& path) {
    const QString fileName = QFileInfo(path).fileName();
    const PsdImport::Result read = PsdImport::read(path, DocumentLimits::remainingPixels(session_->document() ? &*session_->document() : nullptr));
    if (!read.error.isEmpty()) return QStringLiteral("%1: %2").arg(fileName, read.error);
    if (!read.conversions.isEmpty()) {
        QStringList lines;
        for (const PsdImport::Conversion& conversion : read.conversions) lines << QStringLiteral("%1: %2").arg(conversion.layerName, conversion.message);
        bool accepted = false;
        if (psdReportAnswer_) {
            lastPsdReport_ = lines;
            accepted = *psdReportAnswer_;
        } else {
            QMessageBox box(QMessageBox::Information, tr("Open “%1”?").arg(fileName),
                            tr("Some layers change on the way in:"), QMessageBox::Cancel, this);
            box.setDetailedText(lines.join(u'\n'));
            box.setInformativeText(lines.mid(0, 8).join(u'\n') + (lines.size() > 8 ? tr("\n…and %1 more").arg(lines.size() - 8) : QString()));
            QPushButton* import = box.addButton(tr("Import"), QMessageBox::AcceptRole);
            box.setDefaultButton(import);
            box.exec();
            accepted = box.clickedButton() == import;
        }
        if (!accepted) return {};
    }
    if (read.artboards) {
        for (const PsdImport::Board& board : read.boards) {
            if (!canSwitch()) break;
            addProject(true);
            session_->importDocument(board.document, board.name);
            current_->defaultName = board.name;
        }
        refreshTabs();
        return {};
    }
    const bool begins = !session_->document() && session_->filePath().isEmpty();
    session_->importDocument(read.boards.first().document, QFileInfo(path).completeBaseName());
    if (begins && session_->document()) {
        // A CMYK file: its profile kept and chosen, so proofing and CMYK export go back to the inks it was made for.
        if (read.cmykProfile) session_->setProofProfile(Cmyk::adopt(*read.cmykProfile));
        current_->defaultName = QFileInfo(path).completeBaseName();
        refreshTabs();
    }
    return {};
}

bool MainWindow::save(bool asNew, bool background) {
    if (!session_->document()) return false;
    if (current_ && current_->smart) {
        if (!asNew) return saveSmartObject(current_);
        // Save As: the contents as a project of their own; the tab still saves into its layer.
        QString path = QFileDialog::getSaveFileName(this, tr("Save Contents As"),
                                                    QDir(lastFolder()).filePath(pageTitle(current_) + QStringLiteral(".comp")),
                                                    tr("Project (*.comp)"));
        if (path.isEmpty()) return false;
        if (!path.endsWith(QLatin1String(".comp"), Qt::CaseInsensitive)) path += QStringLiteral(".comp");
        rememberFolder(path);
        session_->commitTransform();
        if (const QString error = ProjectStore::save(*session_->document(), path); !error.isEmpty()) {
            showError(tr("The project couldn’t be saved"), error);
            return false;
        }
        return true;
    }
    QString path = session_->filePath();
    if (asNew || path.isEmpty()) {
        const QString suggested = QDir(lastFolder()).filePath(
            (path.isEmpty() ? Brand::current().untitledDocument : QFileInfo(path).completeBaseName()) + QStringLiteral(".comp"));
        path = QFileDialog::getSaveFileName(this, asNew ? tr("Save As") : tr("Save"), suggested, tr("Project (*.comp)"));
        if (path.isEmpty()) return false;
        if (!path.endsWith(QLatin1String(".comp"), Qt::CaseInsensitive)) path += QStringLiteral(".comp");
        rememberFolder(path);
    }
    // From the menu the file is written while editing goes on; closing waits for it.
    const QString error = background ? session_->saveInBackground(path) : session_->save(path);
    if (!error.isEmpty()) {
        showError(tr("The project couldn’t be saved"), error);
        return false;
    }
    noteRecent(path);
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

// The layer list's Export Layers as PNGs…: each selected layer alone, trimmed to its pixels and named after it. One
// layer goes to a save dialog; several to a folder, replacing files of the same names there once asked.
void MainWindow::exportLayers() {
    const auto& document = session_->document();
    if (!document) return;
    QSet<QUuid> selected = session_->selectedLayerIDs();
    if (selected.isEmpty() && !document->activeLayerID.isNull()) selected.insert(document->activeLayerID);
    // Top first, as the panel lists them, so the upper of two layers of the same name keeps it.
    QList<const Layer*> layers;
    for (auto it = document->layers.crbegin(); it != document->layers.crend(); ++it)
        if (selected.contains(it->id)) layers.append(&*it);
    if (layers.isEmpty()) return;
    QSet<QString> used;
    QStringList names;
    for (const Layer* layer : layers) {
        QString base = layer->name;
        base.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("-"));
        base = base.trimmed();
        if (base.isEmpty()) base = QStringLiteral("Layer");
        QString name = base;
        for (int number = 2; used.contains(name.toLower()); ++number) name = QStringLiteral("%1 %2").arg(base).arg(number);
        used.insert(name.toLower());
        names.append(name + QStringLiteral(".png"));
    }
    QStringList paths;
    if (layers.size() == 1) {
        QString path = exportLayerPath_.isEmpty()
            ? QFileDialog::getSaveFileName(this, tr("Export Layer as PNG"), QDir(lastFolder()).filePath(names.first()), tr("PNG image (*.png)"))
            : QDir(exportLayerPath_).filePath(names.first());
        if (path.isEmpty()) return;
        if (!path.endsWith(QLatin1String(".png"), Qt::CaseInsensitive)) path += QStringLiteral(".png");
        rememberFolder(path);
        paths << path;
    } else {
        const QString folder = exportLayerPath_.isEmpty()
            ? QFileDialog::getExistingDirectory(this, tr("Export %1 Layers as PNGs").arg(layers.size()), lastFolder())
            : exportLayerPath_;
        if (folder.isEmpty()) return;
        QSettings().setValue(QStringLiteral("files/lastFolder"), folder);
        for (const QString& name : names) paths << QDir(folder).filePath(name);
        const QStringList existing = [&] {
            QStringList found;
            for (const QString& path : paths) if (QFileInfo::exists(path)) found << path;
            return found;
        }();
        if (!existing.isEmpty() && exportLayerPath_.isEmpty()) {
            const QString question = existing.size() == 1
                ? tr("“%1” already exists. Replace it?").arg(QFileInfo(existing.first()).fileName())
                : tr("%1 of these files already exist in “%2”. Replace them?").arg(existing.size()).arg(QDir(folder).dirName());
            if (QMessageBox::question(this, tr("Export Layers as PNGs"), question, QMessageBox::Yes | QMessageBox::Cancel) != QMessageBox::Yes)
                return;
        }
    }
    QStringList empty, failed;
    for (int i = 0; i < layers.size(); ++i) {
        const QByteArray png = ImageExport::layerPng(*document, layers[i]->id);
        if (png.isEmpty()) {
            empty << layers[i]->name;
            continue;
        }
        QSaveFile file(paths[i]);
        if (!file.open(QIODevice::WriteOnly) || file.write(png) != png.size() || !file.commit()) failed << paths[i];
    }
    if (!failed.isEmpty()) showError(tr("Export couldn’t finish"), tr("Couldn’t write %1.").arg(failed.join(QStringLiteral(", "))));
    else if (!empty.isEmpty())
        showError(tr("Nothing to export"), empty.size() == 1 ? tr("“%1” has no pixels to export.").arg(empty.first())
                                                             : tr("These layers have no pixels to export: %1.").arg(empty.join(QStringLiteral(", "))));
}

void MainWindow::exportArtboards() {
    if (!session_->document()) return;
    if (artboards(*session_->document()).isEmpty()) {
        showError(tr("No artboards"), tr("Make an artboard with the Artboard tool (O) or Layer › Artboard › New Artboard first."));
        return;
    }
    const QList<ExportFormat> formats{ExportFormat::PNG, ExportFormat::JPEG, ExportFormat::TIFF, ExportFormat::PDF,
                                      ExportFormat::SVG, ExportFormat::AI, ExportFormat::EPS};
    QStringList names;
    for (ExportFormat format : formats) names << exportFormatName(format);
    const QString remembered = QSettings().value(QStringLiteral("export/artboardFormat"), exportFormatName(ExportFormat::PNG)).toString();
    bool ok = false;
    const QString name = QInputDialog::getItem(this, tr("Export Artboards"), tr("Format:"), names,
                                               std::max(0, int(names.indexOf(remembered))), false, &ok);
    if (!ok) return;
    const ExportFormat format = formats[names.indexOf(name)];
    QSettings().setValue(QStringLiteral("export/artboardFormat"), name);
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Export Artboards"), lastFolder());
    if (folder.isEmpty()) return;
    QSettings().setValue(QStringLiteral("files/lastFolder"), folder);
    exportArtboardsTo(folder, format);
}

QStringList MainWindow::exportArtboardsTo(const QString& folder, ExportFormat format) {
    QStringList written, failed;
    if (!session_->document()) return written;
    if (session_->transformEdit()) session_->commitTransform();
    const Document document = *session_->document();
    QSet<QString> used;
    for (const Layer* layer : artboards(document)) {
        if (!layer->visible) continue;
        const auto board = artboardDocument(document, layer->id);
        if (!board) continue;
        QString base = layer->name;
        base.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("-"));
        base = base.trimmed();
        if (base.isEmpty()) base = QStringLiteral("Artboard");
        QString fileName = base;
        for (int number = 2; used.contains(fileName.toLower()); ++number) fileName = QStringLiteral("%1 %2").arg(base).arg(number);
        used.insert(fileName.toLower());
        ExportSettings settings;
        settings.format = format;
        settings.width = board->width;
        settings.height = board->height;
        const ExportResult result = ImageExport::encode(*board, flattenDocument(*board), settings);
        const QString path = QDir(folder).filePath(fileName + u'.' + exportFormatExtension(format));
        QSaveFile file(path);
        if (!result.error.isEmpty() || !file.open(QIODevice::WriteOnly) || file.write(result.data) != result.data.size() || !file.commit())
            failed << QFileInfo(path).fileName();
        else written << path;
    }
    if (!failed.isEmpty()) showError(tr("Export couldn’t finish"), tr("Couldn’t write %1.").arg(failed.join(QStringLiteral(", "))));
    return written;
}

// File › Close Project: the tab showing; the last one leaves a blank tab behind.
// File › Export As…: the dialog previews and encodes; the file is written where the person chooses.
void MainWindow::exportAs() {
    if (!session_->document() || !current_) return;
    if (session_->transformEdit()) session_->commitTransform();
    const QString remembered = QSettings().value(QStringLiteral("export/lastFormat")).toString();
    const ExportFormat format = current_->exportedFormat.value_or(exportFormatNamed(remembered).value_or(ExportFormat::PNG));
    ExportDialog dialog(*session_->document(), format, this);
    dialog.setCmykProfile(session_->proofProfile() ? session_->proofProfile() : Cmyk::chosen());
    dialog.loadProfile = [this] {
        loadCmykProfile();
        return session_->proofProfile() ? session_->proofProfile() : Cmyk::chosen();
    };
    exportDialog_ = &dialog;
    const int answer = dialog.exec();
    exportDialog_ = nullptr;
    if (answer != QDialog::Accepted || !dialog.isReady()) return;
    const ExportFormat chosen = dialog.settings().format;
    current_->exportedFormat = chosen;
    QSettings().setValue(QStringLiteral("export/lastFormat"), exportFormatName(chosen));
    const QString extension = exportFormatExtension(chosen);
    QString path = exportPathChooser_
        ? exportPathChooser_(chosen)
        : QFileDialog::getSaveFileName(this, tr("Export %1").arg(exportFormatName(chosen)),
                                       QDir(lastFolder()).filePath(pageTitle(current_) + u'.' + extension),
                                       tr("%1 (*.%2)").arg(exportFormatName(chosen), extension));
    if (path.isEmpty()) return;
    if (!path.endsWith(u'.' + extension, Qt::CaseInsensitive) &&
        !(chosen == ExportFormat::JPEG && path.endsWith(QLatin1String(".jpeg"), Qt::CaseInsensitive)) &&
        !(chosen == ExportFormat::TIFF && path.endsWith(QLatin1String(".tif"), Qt::CaseInsensitive)))
        path += u'.' + extension;
    rememberFolder(path);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(dialog.result().data) != dialog.result().data.size() || !file.commit())
        showError(tr("Couldn’t export"), file.errorString());
}

void MainWindow::closeProject() {
    if (current_) closeProjectTab(current_->id);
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
    // The workspace switch, as Affinity's persona buttons: Photo and Vector.
    for (Workspace workspace : {Workspace::Photo, Workspace::Vector}) {
        const bool vector = workspace == Workspace::Vector;
        QPushButton* button = pill(QString(), vector ? tr("Vector workspace: paths, Pencil, Knife and the Appearance panel")
                                                     : tr("Photo workspace: painting, selections, retouching and adjustments"),
                                   vector ? Icon::WorkspaceVector : Icon::WorkspacePhoto);
        button->setObjectName(vector ? QStringLiteral("WorkspaceVector") : QStringLiteral("WorkspacePhoto"));
        button->setProperty("workspacePill", true);
        button->setCheckable(true);
        button->setChecked(workspace == workspace_);
        button->setAccessibleName(vector ? tr("Vector workspace") : tr("Photo workspace"));
        connect(button, &QPushButton::clicked, this, [this, workspace] { setWorkspace(workspace); });
        workspaceButtons_.append(button);
        bar->addWidget(button);
    }
    // The project tabs take the room between New and the zoom buttons; they never push those aside.
    tabs_ = new ProjectTabStrip(bar);
    connect(tabs_, &ProjectTabStrip::selectRequested, this, &MainWindow::selectProject);
    connect(tabs_, &ProjectTabStrip::closeRequested, this, [this](const QUuid& id) { closeProjectTab(id); });
    connect(tabs_, &ProjectTabStrip::moveRequested, this, &MainWindow::moveProject);
    bar->addWidget(tabs_);

    QPushButton* fit = pill(tr("Fit"), tr("Fit canvas in window (F)"), std::nullopt);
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
    QMenu* recent = file->addMenu(tr("Open &Recent"));
    recent->setObjectName(QStringLiteral("openRecentMenu"));
    connect(recent, &QMenu::aboutToShow, this, [this, recent] {
        recent->clear();
        const QStringList paths = recentProjects();
        for (const QString& path : paths) {
            QAction* action = recent->addAction(QFileInfo(path).completeBaseName(), this, [this, path] { openPaths({path}); });
            action->setToolTip(QDir::toNativeSeparators(path));
        }
        recent->addSeparator();
        QAction* clear = recent->addAction(tr("Clear Menu"), this, [] { QSettings().remove(recentKey); });
        clear->setEnabled(!paths.isEmpty());
    });
    add(file, tr("&Import…"), {}, &MainWindow::importImages, false);
    add(file, tr("Place &Embedded…"), {}, &MainWindow::placeEmbedded, false)->setObjectName(QStringLiteral("file.placeEmbedded"));
    file->addSeparator();
    add(file, tr("&Save"), {QKeySequence(Qt::CTRL | Qt::Key_S)}, [this] { save(false, true); }, true);
    add(file, tr("Save &As…"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S)}, [this] { save(true, true); }, true);
    file->addSeparator();
    add(file, tr("&Export PNG…"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E)}, &MainWindow::exportPng, true);
    // Ctrl+Alt+Shift+S, Photoshop's long-standing Save for Web; its newer Export As key, Ctrl+Alt+Shift+W, works too.
    add(file, tr("Export &As…"),
        {QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_S), QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_W)},
        [this] { exportAs(); }, true);
    add(file, tr("Export Ar&tboards…"), {}, &MainWindow::exportArtboards, true)->setObjectName(QStringLiteral("file.exportArtboards"));
    file->addSeparator();
    closeAction_ = add(file, tr("&Close Project"), {QKeySequence(Qt::CTRL | Qt::Key_W)}, &MainWindow::closeProject, false);
    file->addSeparator();
    add(file, tr("E&xit"), {QKeySequence(Qt::CTRL | Qt::Key_Q)}, &QWidget::close, false);

    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    undo_ = add(edit, tr("&Undo"), {QKeySequence(Qt::CTRL | Qt::Key_Z)}, [this] { session_->undo(); }, false);
    redo_ = add(edit, tr("&Redo"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), QKeySequence(Qt::CTRL | Qt::Key_Y)},
                [this] { session_->redo(); }, false);

    {
        const auto addEditAction = [&](const QString& text, const QList<QKeySequence>& keys, auto slot, std::function<bool()> enabled) {
            QAction* action = add(edit, text, keys, slot, false);
            layerActions_.append({action, std::move(enabled)});
            return action;
        };
        edit->addSeparator();
        addEditAction(tr("Cu&t"), {QKeySequence::Cut}, [this] { putOnClipboard(session_->cutSelection()); },
                      [this] { return session_->selection() && session_->canCopyPixels(); });
        addEditAction(tr("&Copy"), {QKeySequence::Copy}, [this] { putOnClipboard(session_->copySelection()); },
                      [this] { return session_->canCopyPixels() || session_->canCopyLayer(); });
        addEditAction(tr("Copy &Merged"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C)},
                      [this] { putOnClipboard(session_->copyMergedSelection()); }, [this] { return session_->canCopyMerged(); });
        addEditAction(tr("&Paste"), {QKeySequence::Paste}, &MainWindow::pasteFromClipboard,
                      [this] { return session_->canEditLayers(); });
        edit->addSeparator();
        addEditAction(tr("Fill with &Foreground Color"), {QKeySequence(Qt::ALT | Qt::Key_Backspace)},
                      [this] { session_->fillSelection(false); }, [this] { return session_->canEditPixels(); });
        addEditAction(tr("Fill with &Background Color"), {QKeySequence(Qt::CTRL | Qt::Key_Backspace)},
                      [this] { session_->fillSelection(true); }, [this] { return session_->canEditPixels(); });
        addEditAction(tr("C&lear Selection Pixels"), {}, [this] { session_->clearSelectedPixels(); },
                      [this] { return session_->selection() && session_->canEditPixels(); });
        addEditAction(tr("Content-&Aware Fill…"), {QKeySequence(Qt::SHIFT | Qt::Key_Backspace)},
                      [this] { beginAdjustment(AdjustmentKind::ContentAwareFill); },
                      [this] { return session_->canContentAwareFill(); })
            ->setObjectName(QStringLiteral("edit.contentAwareFill"));
        // Whatever another app copies since replaces what Copy kept here.
        connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
            const QMimeData* data = QGuiApplication::clipboard()->mimeData();
            if (!data || !data->hasFormat(QString::fromLatin1(copyMarker))) session_->forgetCopy();
        });
    }
    edit->addSeparator();
    add(edit, tr("&Keyboard Shortcuts…"), {}, &MainWindow::editShortcuts, false)->setObjectName(QStringLiteral("edit.keyboardShortcuts"));
    add(edit, tr("Se&ttings…"), {QKeySequence(Qt::CTRL | Qt::Key_K)}, &MainWindow::showSettings, false)
        ->setObjectName(QStringLiteral("edit.settings"));
    QMenu* image = menuBar()->addMenu(tr("&Image"));
    {
        const struct {
            AdjustmentKind kind;
            QList<QKeySequence> keys;
        } adjustments[] = {{AdjustmentKind::Curves, {QKeySequence(Qt::CTRL | Qt::Key_M)}},
                           {AdjustmentKind::Levels, {QKeySequence(Qt::CTRL | Qt::Key_L)}},
                           {AdjustmentKind::HueSaturation, {QKeySequence(Qt::CTRL | Qt::Key_U)}},
                           {AdjustmentKind::BlackWhite, {}},
                           {AdjustmentKind::ColorBalance, {}},
                           {AdjustmentKind::Exposure, {}},
                           {AdjustmentKind::GradientMap, {}},
                           {AdjustmentKind::Grain, {}}};
        for (const auto& adjustment : adjustments) {
            const AdjustmentKind kind = adjustment.kind;
            QAction* action = add(image, adjustmentName(kind) + QStringLiteral("…"), adjustment.keys, [this, kind] { beginAdjustment(kind); }, false);
            action->setObjectName(QStringLiteral("adjustment.") + adjustmentName(kind));
            layerActions_.append({action, [this] { return session_->canAdjustColors(); }});
        }
        QAction* invert = add(image, tr("&Invert"), {QKeySequence(Qt::CTRL | Qt::Key_I)}, [this] { session_->invertPixels(); }, false);
        layerActions_.append({invert, [this] { return session_->canInvert(); }});
        titledActions_.append({invert, [this] { return session_->isMaskSelected() ? tr("&Invert Mask") : tr("&Invert"); }});
        image->addSeparator();
        QAction* canvasSize = add(image, tr("Can&vas Size…"), {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C)},
                                  [this] { showCanvasSizeDialog(this, session_); }, false);
        layerActions_.append({canvasSize, [this] { return session_->canEditLayers(); }});
        QAction* imageSize = add(image, tr("Image &Size…"), {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_I)},
                                 [this] { showImageSizeDialog(this, session_); }, false);
        layerActions_.append({imageSize, [this] { return session_->canEditLayers(); }});
        QAction* trim = add(image, tr("&Trim…"), {}, [this] { showTrimDialog(this, session_); }, false);
        layerActions_.append({trim, [this] { return session_->canEditLayers(); }});
        QAction* split = add(image, tr("Split C&hannels"), {}, [this] { session_->splitChannels(); }, false);
        layerActions_.append({split, [this] { return session_->canSplitChannels(); }});
        image->addSeparator();
        const auto canvasAction = [&](const QString& text, auto slot) {
            QAction* action = add(image, text, {}, slot, false);
            layerActions_.append({action, [this] { return session_->canEditLayers(); }});
        };
        canvasAction(tr("Rotate Canvas 90° &Clockwise"), [this] { session_->rotateCanvas(true); });
        canvasAction(tr("Rotate Canvas 90° C&ounterclockwise"), [this] { session_->rotateCanvas(false); });
        canvasAction(tr("Flip Canvas &Horizontal"), [this] { session_->flipCanvas(true); });
        canvasAction(tr("Flip Canvas &Vertical"), [this] { session_->flipCanvas(false); });
    }
    QMenu* layer = menuBar()->addMenu(tr("&Layer"));
    const auto addLayerAction = [&](const QString& text, const QList<QKeySequence>& keys, auto slot, std::function<bool()> enabled) {
        QAction* action = add(layer, text, keys, slot, false);
        layerActions_.append({action, std::move(enabled)});
        return action;
    };
    // Ctrl+T: with a selection, its pixels float with transform handles until Apply; else the layer's handles.
    QAction* transform = addLayerAction(tr("&Transform Layer"), {QKeySequence(Qt::CTRL | Qt::Key_T)},
                                        [this] {
                                            selectTool(Tool::Move);
                                            session_->transformCommand();
                                        },
                                        [this] { return session_->canTransform() || session_->canTransformSelection(); });
    transform->setObjectName(QStringLiteral("layer.transform"));
    titledActions_.append({transform, [this] { return session_->canTransformSelection() ? tr("&Transform Selection") : tr("&Transform Layer"); }});
    QAction* duplicate = addLayerAction(tr("D&uplicate Layer"), {QKeySequence(Qt::CTRL | Qt::Key_J)}, [this] { session_->layerViaCopy(); },
                                        [this] {
                                            return session_->selection() ? session_->canCopyPixels()
                                                                        : session_->canEditLayers() && session_->activeLayer();
                                        });
    titledActions_.append({duplicate, [this] { return session_->selection() ? tr("Layer via &Copy") : tr("D&uplicate Layer"); }});
    layer->addSeparator();
    QAction* clipping = addLayerAction(tr("Create &Clipping Mask"), {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_G)},
                                       [this] { session_->toggleSelectedClipping(); },
                                       [this] { return session_->canToggleSelectedClipping(); });
    titledActions_.append({clipping, [this] {
                               return session_->releasesSelectedClipping() ? tr("Release &Clipping Mask") : tr("Create &Clipping Mask");
                           }});
    layer->addSeparator();
    // The Image menu's adjustments, then the Filter menu's filters, each in its menu's order.
    adjustmentMenu_ = layer->addMenu(tr("New &Adjustment Layer"));
    for (int i = 0; i <= int(lastLayerKind); ++i) {
        const AdjustmentKind kind = AdjustmentKind(i);
        if (kind == AdjustmentKind::GaussianBlur) adjustmentMenu_->addSeparator();
        QAction* action = adjustmentMenu_->addAction(adjustmentName(kind) + (kind == AdjustmentKind::Invert ? QString() : QStringLiteral("…")));
        connect(action, &QAction::triggered, this, [this, kind] { addAdjustmentLayer(kind); });
    }
    layerActions_.append({adjustmentMenu_->menuAction(), [this] { return session_->canEditLayers() && !session_->adjustmentEdit(); }});
    addLayerAction(tr("&Edit Adjustment…"), {}, [this] { if (session_->activeLayer()) editLayerAdjustment(session_->activeLayer()->id); },
                   [this] { return session_->canEditLayerAdjustment(); });
    layer->addSeparator();
    addLayerAction(tr("New Blank &Layer"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N)}, [this] { session_->addBlankLayer(); },
                   [this] { return session_->canEditLayers(); });
    addLayerAction(tr("&Group Selected Layers"), {QKeySequence(Qt::CTRL | Qt::Key_G)}, [this] { session_->groupSelectedLayers(); },
                   [this] { return session_->canEditLayers(); });
    addLayerAction(tr("&Ungroup Layers"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G)}, [this] { session_->ungroupLayers(); },
                   [this] { return session_->canUngroupLayers(); });
    addLayerAction(tr("Move &Out of Folder"), {}, [this] { session_->moveActiveLayerOutOfGroup(); },
                   [this] { return session_->activeLayer() && !session_->activeLayer()->parentID.isNull(); });
    addLayerAction(tr("&Rename Layer…"), {}, [this] { layers_->renameActiveLayer(); },
                   [this] { return session_->activeLayer() != nullptr; });
    visibilityAction_ = addLayerAction(tr("&Hide Layer"), {QKeySequence(Qt::CTRL | Qt::Key_Comma)},
                                       [this] { session_->toggleSelectedLayersVisibility(); },
                                       [this] { return session_->activeLayer() != nullptr; });
    layer->addSeparator();
    addLayerAction(tr("Move Layer &Up"), {QKeySequence(Qt::CTRL | Qt::Key_BracketRight)}, [this] { session_->moveActiveLayer(1); },
                   [this] { return session_->canMoveActiveLayer(1); });
    addLayerAction(tr("Move Layer &Down"), {QKeySequence(Qt::CTRL | Qt::Key_BracketLeft)}, [this] { session_->moveActiveLayer(-1); },
                   [this] { return session_->canMoveActiveLayer(-1); });
    QAction* merge = addLayerAction(tr("&Merge Down"), {QKeySequence(Qt::CTRL | Qt::Key_E)}, [this] { session_->mergeLayers(); },
                                    [this] { return session_->canMergeLayers(); });
    titledActions_.append({merge, [this] { return session_->mergeTitle(); }});
    // As in the original: whichever would change a selected layer, both for a mix.
    QAction* sixteen = addLayerAction(tr("Convert to &16-Bit"), {}, [this] { session_->convertLayers(true); },
                                      [this] { return session_->canConvertToSixteenBit(); });
    QAction* eight = addLayerAction(tr("Convert to &8-Bit"), {}, [this] { session_->convertLayers(false); },
                                    [this] { return session_->canConvertToEightBit(); });
    connect(layer, &QMenu::aboutToShow, this, [this, sixteen, eight] {
        const bool toSixteen = session_ && session_->canConvertToSixteenBit(), toEight = session_ && session_->canConvertToEightBit();
        sixteen->setVisible(toSixteen || !toEight);
        eight->setVisible(toEight);
    });
    {
        // Smart objects, as Photoshop's Layer › Smart Objects.
        QMenu* smart = layer->addMenu(tr("S&mart Objects"));
        smart->setObjectName(QStringLiteral("layer.smartObjects"));
        const auto addSmart = [&](const QString& text, const QString& name, auto slot, std::function<bool()> enabled) {
            QAction* action = add(smart, text, {}, slot, false);
            action->setObjectName(name);
            layerActions_.append({action, std::move(enabled)});
            return action;
        };
        addSmart(tr("&Convert to Smart Object"), QStringLiteral("smart.convert"), [this] { session_->convertToSmartObject(); },
                 [this] { return session_->canConvertToSmartObject(); });
        addSmart(tr("New Smart Object via &Copy"), QStringLiteral("smart.viaCopy"), [this] { session_->newSmartObjectViaCopy(); },
                 [this] { return session_->smartObjectLayer() != nullptr; });
        smart->addSeparator();
        addSmart(tr("&Edit Contents"), QStringLiteral("smart.edit"),
                 [this] { if (const Layer* layer = session_->smartObjectLayer()) editSmartObject(layer->id); },
                 [this] { return session_->smartObjectLayer() != nullptr; });
        addSmart(tr("&Replace Contents…"), QStringLiteral("smart.replace"), &MainWindow::replaceSmartContents,
                 [this] { return session_->smartObjectLayer() != nullptr; });
        addSmart(tr("E&xport Contents…"), QStringLiteral("smart.export"), &MainWindow::exportSmartContents,
                 [this] { return session_->smartObjectLayer() != nullptr; });
        smart->addSeparator();
        addSmart(tr("Ra&sterize Layer"), QStringLiteral("smart.rasterize"), [this] { session_->rasterizeSmartObject(); },
                 [this] { return session_->smartObjectLayer() != nullptr; });
    }
    layer->addSeparator();
    addLayerAction(tr("Flip Layer &Horizontal"), {}, [this] { session_->flipLayers(true); }, [this] { return session_->canTransform(); });
    addLayerAction(tr("Flip Layer &Vertical"), {}, [this] { session_->flipLayers(false); }, [this] { return session_->canTransform(); });
    {
        // Vector masks: a path clipping the layer under it, live; and paths from and to selections.
        QMenu* vectorMenu = layer->addMenu(tr("&Vector Mask"));
        vectorMenu->setObjectName(QStringLiteral("layer.vectorMask"));
        const auto addVector = [&](const QString& text, auto slot, std::function<bool()> enabled) {
            QAction* action = add(vectorMenu, text, {}, slot, false);
            layerActions_.append({action, std::move(enabled)});
            return action;
        };
        addVector(tr("&Mask Layer Below with Path"), [this] { session_->usePathAsVectorMask(); }, [this] { return session_->canUsePathAsMask(); })
            ->setObjectName(QStringLiteral("vectorMask.use"));
        addVector(tr("&Release Vector Mask"), [this] { session_->releaseVectorMask(); }, [this] { return session_->hasVectorMask(); });
        addVector(tr("Ra&sterize Vector Mask"), [this] { session_->rasterizeVectorMask(); }, [this] { return session_->hasVectorMask(); });
        QAction* toggle = addVector(tr("&Disable Vector Mask"), [this] {
            const Layer* active = session_->activeLayer();
            session_->setVectorMaskEnabled(!(active && vectorMaskEnabled(*active)));
        }, [this] { return session_->hasVectorMask(); });
        addVector(tr("D&elete Vector Mask"), [this] { session_->deleteVectorMask(); }, [this] { return session_->hasVectorMask(); });
        connect(vectorMenu, &QMenu::aboutToShow, this, [this, toggle] {
            const Layer* active = session_ ? session_->activeLayer() : nullptr;
            toggle->setText(active && !vectorMaskEnabled(*active) && session_->hasVectorMask() ? tr("&Enable Vector Mask") : tr("&Disable Vector Mask"));
        });
        addLayerAction(tr("New &Path from Selection"), {}, [this] { session_->pathFromSelection(); },
                       [this] { return session_->canEditLayers() && session_->selection(); });
        // Illustrator's Create Outlines (Ctrl+Shift+O there too).
        addLayerAction(tr("Convert Text to C&urves"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O)}, [this] { session_->convertTextToCurves(); },
                       [this] { return session_->canConvertTextToCurves(); })->setObjectName(QStringLiteral("text.toCurves"));
        addLayerAction(tr("&Text on Path"), {}, [this] { session_->putTextOnPath(); },
                       [this] { return session_->canPutTextOnPath(); })->setObjectName(QStringLiteral("text.onPath"));
        // Path operations on the selected path layers, as Affinity's Geometry menu: the result keeps the lowest's look.
        QMenu* geometry = layer->addMenu(tr("Path &Operations"));
        geometry->setObjectName(QStringLiteral("layer.pathOperations"));
        const auto addOperation = [&](const QString& text, const QString& name, PathOperation operation) {
            QAction* action = add(geometry, text, {}, [this, operation] { session_->combineSelectedPaths(operation); }, false);
            action->setObjectName(name);
            layerActions_.append({action, [this] { return session_->canCombinePaths(); }});
        };
        addOperation(tr("&Unite"), QStringLiteral("path.unite"), PathOperation::Unite);
        addOperation(tr("&Subtract"), QStringLiteral("path.subtract"), PathOperation::Subtract);
        addOperation(tr("&Intersect"), QStringLiteral("path.intersect"), PathOperation::Intersect);
        addOperation(tr("E&xclude"), QStringLiteral("path.exclude"), PathOperation::Exclude);
        geometry->addSeparator();
        QAction* expand = add(geometry, tr("Expand &Stroke"), {}, [this] { session_->expandActiveStroke(); }, false);
        expand->setObjectName(QStringLiteral("path.expandStroke"));
        layerActions_.append({expand, [this] { return session_->canExpandStroke(); }});
    }
    {
        // Artboards, as Affinity's: pages of one design side by side.
        QMenu* boards = layer->addMenu(tr("Art&board"));
        boards->setObjectName(QStringLiteral("layer.artboard"));
        QAction* newBoard = add(boards, tr("&New Artboard"), {}, [this] { session_->addArtboard(); }, false);
        newBoard->setObjectName(QStringLiteral("artboard.new"));
        layerActions_.append({newBoard, [this] { return session_->canEditLayers(); }});
        QAction* removeBoard = add(boards, tr("&Remove Artboard"), {}, [this] { session_->removeArtboard(); }, false);
        removeBoard->setObjectName(QStringLiteral("artboard.remove"));
        layerActions_.append({removeBoard, [this] { return session_->canRemoveArtboard(); }});
        QAction* transparent = add(boards, tr("&Transparent Background"), {}, [this](bool on) {
            if (const Layer* board = session_->document() ? artboardOf(*session_->document(), session_->document()->activeLayerID) : nullptr)
                session_->setArtboardBackground(board->id, on ? std::nullopt : std::optional<QColor>(Qt::white));
        }, false);
        transparent->setCheckable(true);
        transparent->setObjectName(QStringLiteral("artboard.transparent"));
        layerActions_.append({transparent, [this] {
            return session_->document() && artboardOf(*session_->document(), session_->document()->activeLayerID) && session_->canEditLayers();
        }});
        connect(boards, &QMenu::aboutToShow, this, [this, transparent] {
            const Layer* board = session_ && session_->document() ? artboardOf(*session_->document(), session_->document()->activeLayerID) : nullptr;
            const auto frame = board ? artboard(*board) : std::nullopt;
            transparent->setChecked(frame && !frame->background);
        });
        boards->addSeparator();
        QAction* fit = add(boards, tr("&Fit Canvas to Artboards"), {}, [this] { session_->fitCanvasToArtboards(); }, false);
        fit->setObjectName(QStringLiteral("artboard.fitCanvas"));
        layerActions_.append({fit, [this] { return session_->document() && !artboards(*session_->document()).isEmpty(); }});
    }
    {
        // Symbols: instances that stay alike (the Library panel lists them).
        QMenu* symbols = layer->addMenu(tr("S&ymbol"));
        symbols->setObjectName(QStringLiteral("layer.symbol"));
        QAction* create = add(symbols, tr("&Create Symbol"), {QKeySequence(Qt::Key_F8)}, [this] { session_->createSymbol(); }, false);
        create->setObjectName(QStringLiteral("symbol.create"));
        layerActions_.append({create, [this] { return session_->canCreateSymbol(); }});
        QAction* place = add(symbols, tr("&Place Another Instance"), {}, [this] { session_->placeSymbol(session_->activeSymbol()); }, false);
        place->setObjectName(QStringLiteral("symbol.place"));
        layerActions_.append({place, [this] { return session_->canDetachSymbol(); }});
        QAction* detach = add(symbols, tr("&Detach Symbol"), {}, [this] { session_->detachSymbol(); }, false);
        detach->setObjectName(QStringLiteral("symbol.detach"));
        layerActions_.append({detach, [this] { return session_->canDetachSymbol(); }});
    }
    {
        QMenu* alignMenu = layer->addMenu(tr("&Align"));
        layerActions_.append({alignMenu->menuAction(), [this] { return session_->canAlignLayers(); }});
        for (LayerAlignment alignment : {LayerAlignment::Left, LayerAlignment::HorizontalCenter, LayerAlignment::Right, LayerAlignment::Top,
                                         LayerAlignment::VerticalCenter, LayerAlignment::Bottom}) {
            QAction* action = add(alignMenu, alignmentName(alignment), {}, [this, alignment] { session_->alignLayers(alignment); }, false);
            layerActions_.append({action, [this] { return session_->canAlignLayers(); }});
        }
        QMenu* distributeMenu = layer->addMenu(tr("D&istribute"));
        layerActions_.append({distributeMenu->menuAction(), [this] { return session_->canDistributeLayers(); }});
        for (LayerDistribution distribution : {LayerDistribution::HorizontalCenters, LayerDistribution::VerticalCenters,
                                               LayerDistribution::HorizontalSpacing, LayerDistribution::VerticalSpacing}) {
            QAction* action = add(distributeMenu, distributionName(distribution), {},
                                  [this, distribution] { session_->distributeLayers(distribution); }, false);
            layerActions_.append({action, [this] { return session_->canDistributeLayers(); }});
        }
    }
    layer->addSeparator();
    QAction* deleteAction = addLayerAction(tr("&Delete Layer"), {}, [this] {
        if (session_->isMaskSelected()) session_->deleteLayerMask();
        else session_->deleteSelectedLayers();
    }, [this] { return session_->activeLayer() != nullptr; });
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
        addSelectAction(tr("&All"), {QKeySequence(Qt::CTRL | Qt::Key_A)}, [this] { session_->selectAll(); },
                        [this] { return session_->canEditSelection(); });
        addSelectAction(tr("&Deselect"), {QKeySequence(Qt::CTRL | Qt::Key_D)}, [this] { session_->deselect(); },
                        [this] { return session_->canEditSelection() && session_->selection(); });
        addSelectAction(tr("&Inverse"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I)}, [this] { session_->invertSelection(); },
                        [this] { return session_->canEditSelection() && session_->selection(); });
        addSelectAction(tr("&Layer's Pixels"), {}, [this] { session_->loadLayerSelection(session_->activeLayer()->id); },
                        [this] { return session_->canLoadLayerSelection(); });
        addSelectAction(tr("&Subject"), {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_A)}, [this] { selectSubject(); },
                        [this] { return session_->canSelectSubject(); })
            ->setObjectName(QStringLiteral("select.subject"));
        addSelectAction(tr("C&olor Range…"), {}, [this] { beginColorRange(); },
                        [this] { return session_->canSelectColorRange(); })
            ->setObjectName(QStringLiteral("select.colorRange"));
        addSelectAction(tr("&Mask's Black Areas"), {}, [this] { session_->loadMaskSelection(session_->activeLayer()->id); },
                        [this] { return session_->canLoadMaskSelection(); });
        // Ctrl+Enter, as Photoshop loads a path as a selection.
        addSelectAction(tr("&Path"), {QKeySequence(Qt::CTRL | Qt::Key_Return), QKeySequence(Qt::CTRL | Qt::Key_Enter)},
                        [this] { session_->selectPath(SelectionMode::Replace); }, [this] { return session_->canSelectPath(); })
            ->setObjectName(QStringLiteral("select.path"));
        select->addSeparator();
        addSelectAction(tr("&Expand…"), {}, [this] { askSelectionAmount(SelectionAmount::Expand); },
                        [this] { return session_->canModifySelection(); });
        addSelectAction(tr("&Contract…"), {}, [this] { askSelectionAmount(SelectionAmount::Contract); },
                        [this] { return session_->canModifySelection(); });
        addSelectAction(tr("&Feather…"), {}, [this] { askSelectionAmount(SelectionAmount::Feather); },
                        [this] { return session_->canModifySelection(); });
    }
    QMenu* filter = menuBar()->addMenu(tr("Fil&ter"));
    {
        // Last Filter: Ctrl+Alt+F, as Photoshop has it on Windows (the original's ⌃⌘F); Ctrl+F searches commands.
        QAction* last = add(filter, tr("&Last Filter"), {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F)}, [this] { session_->repeatLastFilter(); },
                            false);
        last->setObjectName(QStringLiteral("filter.last"));
        layerActions_.append({last, [this] { return session_->canRepeatLastFilter(); }});
        titledActions_.append({last, [this] {
                                   const auto kind = session_->lastFilter();
                                   return kind ? tr("&Last Filter: %1").arg(adjustmentName(*kind)) : tr("&Last Filter");
                               }});
        filter->addSeparator();
        // Those that can also be adjustment layers, in that menu's order, then the rest.
        for (int i = int(lastImageAdjustment) + 1; i <= int(lastFilterMenuKind); ++i) {
            const AdjustmentKind kind = AdjustmentKind(i);
            if (i == int(lastLayerKind) + 1) filter->addSeparator();
            QAction* action = add(filter, adjustmentName(kind) + QStringLiteral("…"), {}, [this, kind] { beginAdjustment(kind); }, false);
            action->setObjectName(QStringLiteral("filter.") + adjustmentName(kind));
            layerActions_.append({action, [this, kind] { return session_->canFilter(kind); }});
        }
    }

    QMenu* view = menuBar()->addMenu(tr("&View"));
    add(view, tr("&Search Commands…"), {QKeySequence(Qt::CTRL | Qt::Key_Space)}, &MainWindow::searchCommands, false);
    // A plain F; a text field with focus takes the F first.
    QAction* fullscreen = add(view, tr("Toggle &Fullscreen"), {QKeySequence(Qt::CTRL | Qt::Key_F)}, &MainWindow::toggleCanvasOnly, true);
    fullscreen->setCheckable(true);
    connect(fullscreen, &QAction::toggled, this, [fullscreen, this] {
        const QSignalBlocker blocker(fullscreen);
        fullscreen->setChecked(canvasOnly_);
    });
    view->addSeparator();
    {
        QMenu* workspaces = view->addMenu(tr("&Workspace"));
        workspaces->setObjectName(QStringLiteral("view.workspace"));
        for (Workspace workspace : {Workspace::Photo, Workspace::Vector}) {
            QAction* action = add(workspaces, workspace == Workspace::Vector ? tr("&Vector") : tr("&Photo"),
                                  {QKeySequence(Qt::CTRL | Qt::ALT | (workspace == Workspace::Vector ? Qt::Key_2 : Qt::Key_1))},
                                  [this, workspace] { setWorkspace(workspace); }, false);
            action->setCheckable(true);
            action->setChecked(workspace == workspace_);
            action->setObjectName(workspace == Workspace::Vector ? QStringLiteral("workspace.vector") : QStringLiteral("workspace.photo"));
            workspaceActions_.append(action);
        }
    }
    view->addSeparator();
    add(view, tr("&Fit Canvas"), {QKeySequence(Qt::Key_F), QKeySequence(Qt::CTRL | Qt::Key_0)}, [this] { canvas_->fit(true); }, true);
    add(view, tr("&Actual Pixels"), {QKeySequence(Qt::CTRL | Qt::Key_1)}, [this] { canvas_->zoomToActualPixels(); }, true);
    add(view, tr("Zoom &In"), {QKeySequence(Qt::CTRL | Qt::Key_Plus), QKeySequence(Qt::CTRL | Qt::Key_Equal)},
        [this] { canvas_->zoomByStep(1); }, true);
    add(view, tr("Zoom &Out"), {QKeySequence(Qt::CTRL | Qt::Key_Minus)}, [this] { canvas_->zoomByStep(-1); }, true);
    add(view, tr("Zoom to &Selection"), {}, [this] { canvas_->frameSelected(); }, true)->setObjectName(QStringLiteral("zoomToSelection"));
    QAction* navigator = view->addAction(tr("&Navigator (300% and above)"));
    navigator->setCheckable(true);
    navigator->setChecked(QSettings().value(QStringLiteral("navigator/visible"), false).toBool());
    canvas_->navigator()->setEnabledByMenu(navigator->isChecked());
    connect(navigator, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("navigator/visible"), on);
        canvas_->navigator()->setEnabledByMenu(on);
    });
    QAction* pixelGrid = view->addAction(tr("&Pixel Grid (800% and above)"));
    pixelGrid->setObjectName(QStringLiteral("pixelGridAction"));
    pixelGrid->setCheckable(true);
    pixelGrid->setChecked(QSettings().value(QStringLiteral("view/pixelGrid"), true).toBool());
    canvas_->setShowsPixelGrid(pixelGrid->isChecked());
    connect(pixelGrid, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("view/pixelGrid"), on);
        canvas_->setShowsPixelGrid(on);
    });
    // Outline: paths as thin lines, unfilled and unstroked, to see and pick their points (Affinity's Outline view).
    QAction* outline = add(view, tr("&Outline"), {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Y)}, [this](bool on) {
        for (Page* page : projects_) page->canvas->setOutlineView(on);
    }, false);
    outline->setObjectName(QStringLiteral("view.outline"));
    outline->setCheckable(true);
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
        view->addSeparator();
        // Print: the canvas as the chosen CMYK profile will print it, tucked in a submenu as few need it. No shortcuts
        // (Photoshop's Ctrl+Y sits by Ctrl+U and would be hit by mistake); Search Commands and Keyboard Shortcuts find them.
        QMenu* cmyk = view->addMenu(tr("CM&YK"));
        cmyk->setObjectName(QStringLiteral("cmykMenu"));
        QAction* proof = add(cmyk, tr("&Proof Colors"), {}, [this](bool on) { session_->setProofsColors(on); }, true);
        proof->setObjectName(QStringLiteral("proofColorsAction"));
        proof->setCheckable(true);
        QAction* gamut = add(cmyk, tr("&Gamut Warning"), {}, [this](bool on) { session_->setShowsGamutWarning(on); }, true);
        gamut->setObjectName(QStringLiteral("gamutWarningAction"));
        gamut->setCheckable(true);
        cmyk->addSeparator();
        QMenu* profiles = cmyk->addMenu(tr("P&rofile"));
        profiles->setObjectName(QStringLiteral("cmykProfileMenu"));
        connect(cmyk, &QMenu::aboutToShow, this, [this, proof, gamut] {
            proof->setChecked(session_->proofsColors());
            gamut->setChecked(session_->showsGamutWarning());
        });
        connect(profiles, &QMenu::aboutToShow, this, [this, profiles] {
            profiles->clear();
            const std::optional<CmykProfile> current = session_->proofProfile() ? session_->proofProfile() : Cmyk::chosen();
            auto* choices = new QActionGroup(profiles);
            for (const CmykProfile& profile : Cmyk::installed()) {
                QAction* action = profiles->addAction(profile.name);
                action->setCheckable(true);
                action->setChecked(current && current->name == profile.name);
                choices->addAction(action);
                connect(action, &QAction::triggered, this, [this, profile] { session_->setProofProfile(profile); });
            }
            if (!profiles->isEmpty()) profiles->addSeparator();
            profiles->addAction(tr("&Load Profile…"), this, &MainWindow::loadCmykProfile);
        });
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

    QMenu* window = menuBar()->addMenu(tr("&Window"));
    // Windows' keys for the next and previous tab.
    const auto step = [this](int by) {
        if (projects_.size() < 2 || !canSwitch()) return;
        const qsizetype index = (projects_.indexOf(current_) + by + projects_.size()) % projects_.size();
        selectProject(projects_[index]->id);
    };
    add(window, tr("Show &Next Tab"), {QKeySequence(Qt::CTRL | Qt::Key_Tab)}, [step] { step(1); }, false);
    add(window, tr("Show &Previous Tab"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), QKeySequence(Qt::CTRL | Qt::Key_Backtab)},
        [step] { step(-1); }, false);
    QMenu* help = menuBar()->addMenu(tr("&Help"));
    add(help, tr("Check for &Updates…"), {}, [this] { updater_->checkNow(); }, false)->setObjectName(QStringLiteral("help.checkForUpdates"));
    QAction* automatic = help->addAction(tr("Check for Updates Automatically"));
    automatic->setCheckable(true);
    automatic->setChecked(updater_->checksAutomatically());
    connect(automatic, &QAction::toggled, this, [this](bool on) { updater_->setChecksAutomatically(on); });
    help->addSeparator();
    QAction* renderer = help->addAction(QString());
    renderer->setEnabled(false);
    connect(help, &QMenu::aboutToShow, this, [this, renderer] { renderer->setText(tr("Renderer: %1").arg(canvas_->rendererDescription())); });

    // The menu bar hides in fullscreen; its commands keep their keys.
    for (QAction* action : menuBar()->findChildren<QAction*>())
        if (!action->shortcuts().isEmpty()) addAction(action);

    // Tool keys, without modifiers, as in Photoshop and the original.
    for (const ToolInfo& info : railTools()) {
        auto* action = new QAction(tr("%1 Tool").arg(info.title), this);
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
    // Shift-U: the Shape tool's next shape.
    auto* nextShape = new QAction(tr("Next Shape"), this);
    nextShape->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_U));
    connect(nextShape, &QAction::triggered, this, [this] {
        if (tool_ == Tool::Shape) session_->toggleShapeKind();
        else selectTool(Tool::Shape);
    });
    addAction(nextShape);
    // D and X: default colors and swap.
    auto* resetColors = new QAction(tr("Default Colors"), this);
    resetColors->setShortcut(QKeySequence(Qt::Key_D));
    connect(resetColors, &QAction::triggered, this, [this] { session_->resetPaletteColors(); });
    addAction(resetColors);
    auto* swapColors = new QAction(tr("Swap Colors"), this);
    swapColors->setShortcut(QKeySequence(Qt::Key_X));
    connect(swapColors, &QAction::triggered, this, [this] { session_->swapPaletteColors(); });
    addAction(swapColors);
    auto* eraser = new QAction(tr("Eraser"), this);
    eraser->setShortcut(QKeySequence(Qt::Key_E));
    eraser->setShortcutContext(Qt::WindowShortcut);
    connect(eraser, &QAction::triggered, this, [this] {
        session_->setBrushErasing(true);
        selectTool(Tool::Brush);
    });
    addAction(eraser);
    auto* none = new QAction(tr("No Tool"), this);
    none->setShortcut(QKeySequence() /* A is the Node tool now, as in vector apps; assignable in Keyboard Shortcuts */);
    connect(none, &QAction::triggered, this, [this] { selectTool(Tool::Idle); });
    addAction(none);
    shortcuts_.attach(this);
}

void MainWindow::editShortcuts() {
    ShortcutsDialog dialog(&shortcuts_, this);
    if (shortcutsDialogHook_) shortcutsDialogHook_(&dialog);
    else dialog.exec();
}

void MainWindow::showSettings() {
    if (settingsDialog_) {
        settingsDialog_->raise();
        settingsDialog_->activateWindow();
        return;
    }
    auto* dialog = new SettingsDialog(&shortcuts_, updater_, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    settingsDialog_ = dialog;
    dialog->show();
}

// Search Commands (Ctrl+Space): every menu command and tool, by name.
void MainWindow::searchCommands() {
    if (!palette_) palette_ = new CommandPalette(this);
    if (palette_->isVisible()) {
        palette_->hide();
        return;
    }
    palette_->open(commandEntries());
}

// Every menu command and tool, with menu titles and states as they are now.
QList<CommandEntry> MainWindow::commandEntries() {
    refresh();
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
        {tr("Magic Wand"), Tool::Wand, [this] { session_->setWandMode(WandMode::Wand); }},
        {tr("Object Selection"), Tool::Wand, [this] { session_->setWandMode(WandMode::Object); }},
        {tr("Crop"), Tool::Crop, {}},
        {tr("Brush"), Tool::Brush, [this] { session_->setBrushErasing(false); }},
        {tr("Eraser"), Tool::Brush, [this] { session_->setBrushErasing(true); }},
        {tr("Spot Healing Brush"), Tool::SpotHealing, {}},
        {tr("Clone Stamp"), Tool::CloneStamp, {}},
        {tr("Blur"), Tool::Blur, {}},
        {tr("Gradient"), Tool::Gradient, {}},
        {tr("Rectangle"), Tool::Shape, [this] { session_->setShapeKind(ShapeKind::Rectangle); }},
        {tr("Ellipse"), Tool::Shape, [this] { session_->setShapeKind(ShapeKind::Ellipse); }},
        {tr("Line"), Tool::Shape, [this] { session_->setShapeKind(ShapeKind::Line); }},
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
    return entries;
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
    dropPaths(paths, event->position().toPoint());
}

void MainWindow::dropPaths(const QStringList& paths, QPoint at) {
    // On the tab strip: onto a tab, into that project; anywhere else on it, each image in a new project.
    const QPoint onStrip = tabs_->mapFrom(this, at);
    if (tabs_->isVisible() && tabs_->rect().contains(onStrip) && canSwitch()) {
        if (const auto id = tabs_->tabAt(onStrip)) {
            selectProject(*id);
            openPaths(paths);
        } else {
            for (const QString& path : paths) {
                if (!isProjectFolder(path)) addProject(true);
                openPaths({path});
            }
        }
        return;
    }
    openPaths(paths);
}

// MARK: - Smart objects

EditorSession* MainWindow::smartObjectParent(EditorSession* session) const {
    for (const Page* page : projects_)
        if (page->session == session) return page->smart ? page->smart->parent.data() : nullptr;
    return nullptr;
}

void MainWindow::editSmartObject(const QUuid& layerID) {
    if (!session_ || !session_->document() || !canSwitch()) return;
    const Layer* layer = session_->document()->layer(layerID);
    if (!layer || !layer->isSmartObject()) return;
    const QUuid contentID = layer->smart->id;
    EditorSession* parent = session_;
    // Open already: that tab.
    for (Page* page : projects_)
        if (page->smart && page->smart->parent == parent && page->smart->contentID == contentID) {
            showPage(page);
            return;
        }
    session_->commitTransform();
    const Document contents = *layer->smart;
    const QString name = layer->name;
    const qsizetype parentIndex = projects_.indexOf(current_);
    Page* page = createPage(name);
    page->smart = Page::SmartLink{parent, contentID};
    page->session->openContents(contents);
    // Right after the project it belongs to.
    projects_.move(projects_.indexOf(page), std::clamp<qsizetype>(parentIndex + 1, 0, projects_.size() - 1));
    showPage(page);
    refreshTabs();
}

bool MainWindow::saveSmartObject(Page* page) {
    if (!page || !page->smart || !page->session->document()) return false;
    EditorSession* parent = page->smart->parent;
    if (!parent || !parent->document()) {
        showError(tr("The smart object couldn’t be saved"), tr("The project it belongs to has been closed."));
        return false;
    }
    page->session->endBrushStroke();
    page->session->commitTransform();
    page->session->finishOpacityEdit();
    if (!parent->updateSmartObject(page->smart->contentID, *page->session->document())) {
        showError(tr("The smart object couldn’t be saved"),
                  tr("Its layer is no longer in the project it came from: it was deleted, rasterized or undone."));
        return false;
    }
    page->session->markSaved();
    refreshTabs();
    return true;
}

QString MainWindow::placeEmbeddedFile(const QString& path) {
    QString error;
    const std::optional<Document> contents = EditorSession::readEmbeddable(path, error);
    if (!contents) return error;
    const QFileInfo info(path);
    session_->placeEmbedded(*contents, info.completeBaseName());
    return {};
}

QString MainWindow::replaceSmartObjectContents(const QString& path) {
    QString error;
    const std::optional<Document> contents = EditorSession::readEmbeddable(path, error);
    if (!contents) return error;
    if (!session_->replaceSmartObjectContents(*contents)) return tr("The contents couldn’t be replaced.");
    return {};
}

void MainWindow::placeEmbedded() {
    if (!canSwitch()) return;
    const QString path = QFileDialog::getOpenFileName(this, tr("Place Embedded"), lastFolder(),
                                                      tr("Images (%1)").arg(ImageImport::filePatterns().join(u' ')));
    if (path.isEmpty()) return;
    rememberFolder(path);
    if (const QString error = placeEmbeddedFile(path); !error.isEmpty()) showError(tr("The file couldn’t be placed"), error);
}

void MainWindow::replaceSmartContents() {
    if (!session_->smartObjectLayer()) return;
    const QString path = QFileDialog::getOpenFileName(this, tr("Replace Contents"), lastFolder(),
                                                      tr("Images (%1)").arg(ImageImport::filePatterns().join(u' ')));
    if (path.isEmpty()) return;
    rememberFolder(path);
    if (const QString error = replaceSmartObjectContents(path); !error.isEmpty()) showError(tr("The contents couldn’t be replaced"), error);
}

void MainWindow::exportSmartContents() {
    const Layer* layer = session_->smartObjectLayer();
    if (!layer) return;
    const Document contents = *layer->smart;
    QString base = layer->name;
    base.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("-"));
    QString path = QFileDialog::getSaveFileName(this, tr("Export Contents"), QDir(lastFolder()).filePath(base + QStringLiteral(".comp")),
                                                tr("Project (*.comp)"));
    if (path.isEmpty()) return;
    if (!path.endsWith(QLatin1String(".comp"), Qt::CaseInsensitive)) path += QStringLiteral(".comp");
    rememberFolder(path);
    if (const QString error = ProjectStore::save(contents, path); !error.isEmpty()) showError(tr("The contents couldn’t be exported"), error);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // Each project with unsaved changes is asked about: the one showing first, then the rest left to right.
    QList<Page*> order = projects_;
    if (current_) order.move(order.indexOf(current_), 0);
    // Smart objects' tabs before the projects they save into, the deepest first.
    const auto depth = [this](const Page* page) {
        int levels = 0;
        for (EditorSession* parent = page->smart ? page->smart->parent.data() : nullptr; parent && levels < 64; ++levels)
            parent = smartObjectParent(parent);
        return levels;
    };
    std::stable_sort(order.begin(), order.end(), [&](const Page* a, const Page* b) { return depth(a) > depth(b); });
    for (Page* page : order) {
        page->session->waitForSave(); // A save in flight counts once it's written.
        if (!page->session->isModified()) continue;
        showPage(page);
        if (!confirmDiscard()) {
            event->ignore();
            return;
        }
    }
    QSettings settings;
    settings.setValue(QStringLiteral("window/geometry"), saveGeometry());
    if (splitter_->sizes().size() == 2) settings.setValue(QStringLiteral("window/layersPanelWidth"), splitter_->sizes().at(1));
    event->accept();
}

} // namespace pe
