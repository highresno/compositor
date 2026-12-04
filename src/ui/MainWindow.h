#pragma once

#include <functional>
#include <optional>

#include "document/Adjustments.h"
#include "document/ImageExport.h"
#include "ui/AdjustmentPanel.h"
#include "ui/ColorRangePanel.h"
#include "ui/CommandPalette.h"
#include "ui/SettingsDialog.h"
#include "ui/Shortcuts.h"
#include "ui/Tools.h"

#include <QImage>
#include <QMainWindow>
#include <QPointer>
#include <QUuid>

class QAction;
class QMenu;
class QPushButton;
class QSplitter;
class QStackedWidget;

class QToolBar;

namespace pe {

class CanvasView;
class ModelDownloads;
class CommandPalette;
class EditorSession;
class LayersPanel;
class NewCanvasPanel;
class StatusBar;
class ToolHeaderBar;
class ColorPickerPanel;
class EffectsPanel;
class ToolRail;
class ProjectTabStrip;

// The editor window, laid out as the original (ContentView.swift): tool options across the top, tools down the
// left, the canvas, the Layers panel on the right and the status bar along the bottom.
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    CommandPalette* commandPalette() const { return palette_; }
    explicit MainWindow(QWidget* parent = nullptr);

    EditorSession* session() const { return session_; }
    CanvasView* canvas() const { return canvas_; }
    LayersPanel* layersPanel() const { return layers_; }
    ToolHeaderBar* toolHeader() const { return header_; }
    ColorPickerPanel* colorPickerPanel() const { return picker_; }
    void selectTool(Tool tool);
    // Photo or Vector (View › Workspace, or the switch in the toolbar): the tools in the rail and the panels.
    void setWorkspace(Workspace workspace);
    Workspace workspace() const { return workspace_; }
    void refreshToolHint();
    // Opens a project folder or imports image files, as dropping them on the window does.
    void openPaths(const QStringList& paths);
    // Files dropped at a point in the window: on a tab into that project, elsewhere on the tab strip each in a new one,
    // anywhere else into the project showing.
    void dropPaths(const QStringList& paths, QPoint at);
    // One project folder, or one file to import into the project showing: why it couldn't be done, or empty.
    QString openProjectAt(const QString& path);
    // `interactive`: a camera RAW opens Develop first (automation takes it as shot). For tests, rawDevelopHook works the
    // dialog instead of it opening, and closes it with done().
    QString importFile(const QString& path, bool interactive = true);
    std::function<void(class RawDevelopDialog&)> rawDevelopHook;
    // Every menu command and tool, as Search Commands lists them.
    QList<CommandEntry> commandEntries();
    class EditorAutomation* automation() const { return automation_; }
    // Edit › Settings… (Ctrl+K, as Photoshop's Preferences): General, Shortcuts and Updates.
    void showSettings();
    class SettingsDialog* settingsDialog() const { return settingsDialog_; }
    // Project tabs (ProjectWorkspace.swift): each its own session and panels; the menus act on the one showing.
    int projectCount() const { return int(projects_.size()); }
    ProjectTabStrip* projectTabs() const { return tabs_; }
    void selectProject(const QUuid& id);
    bool closeProjectTab(const QUuid& id);
    // Smart objects: a layer's contents opened in a tab of their own, next to the project's (or that tab again when it's
    // open). Saving there (Ctrl+S) puts the contents back into the layer and every instance of it, as one undo step in
    // the project; Save As writes a copy of the contents as a project of their own.
    void editSmartObject(const QUuid& layerID);
    // The project a smart object's tab saves into: none for an ordinary project.
    EditorSession* smartObjectParent(EditorSession* session) const;
    // File › Place Embedded…: an image, Photoshop file or project as a smart object. Why it couldn't be, or empty.
    QString placeEmbeddedFile(const QString& path);
    // Layer › Smart Objects › Replace Contents…, with the file chosen.
    QString replaceSmartObjectContents(const QString& path);

protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void buildMenus();
    void buildToolbar();
    QWidget* divider(Qt::Orientation orientation);
    void refresh();
    void refreshStatus();
    void showError(const QString& title, const QString& message);
    // Asks to save unsaved changes. False when the person cancels.
    bool confirmDiscard();

    void newCanvas();
    void openProject();
    void importImages();
    bool save(bool asNew, bool background = false);
    void exportPng();
public:
    void exportAs();
    // For tests: Export As's dialog while it's open, and where its file goes instead of asking.
    class ExportDialog* exportDialog() const { return exportDialog_; }
    std::function<QString(ExportFormat)> exportPathChooser_;
    // The layer list's Export Layer(s) as PNG…; for tests, exportLayerPath_ is the folder used instead of asking.
    void exportLayers();
    // File › Export Artboards…: each artboard a file of its own named after it, in a folder chosen after its format.
    void exportArtboards();
    // The files written (empty when there's no artboard); errors are shown.
    QStringList exportArtboardsTo(const QString& folder, ExportFormat format);
    // Photoshop files: the conversion report, then the layers. For tests, psdReportAnswer_ answers the report.
    QString importPhotoshop(const QString& path);
    std::optional<bool> psdReportAnswer_;
    std::optional<bool> externalChangeAnswer_; // For tests: answers "changed on disk" (true reverts).
    QStringList lastPsdReport_;
    QStringList lastImportNotes_; // What a PDF or Illustrator import changed, as its note said.
    QString exportLayerPath_;
    // Edit › Keyboard Shortcuts…; for tests, shortcutsDialogHook_ gets the dialog instead of it opening.
    void editShortcuts();
    Shortcuts& shortcuts() { return shortcuts_; }
    std::function<void(ShortcutsDialog*)> shortcutsDialogHook_;
    class Updater* updater() const { return updater_; }
    QString importMovie(const QString& path);
    class MovieTimeline* movieTimeline() const { return current_ ? current_->movieTimeline : nullptr; }
    // View › CMYK › Profile › Load Profile…; for tests, cmykProfilePathHook_ answers instead of the file dialog.
    void loadCmykProfile();
    std::function<QString()> cmykProfilePathHook_;
    class CanvasPills* canvasPills() const;
    // Image › Adjustments: opens the adjustment's panel beside the canvas (Ctrl+M Curves, Ctrl+L Levels, Ctrl+U Hue/Saturation).
    void beginAdjustment(AdjustmentKind kind);
    void selectSubject(); // Select › Subject, once the subject model is here.
    AdjustmentPanel* adjustmentPanel() const { return adjustmentPanel_; }
    ColorRangePanel* colorRangePanel() const { return colorRangePanel_; }
    void beginColorRange();
    // Layer › New Adjustment Layer, then its panel (Invert has none); Edit Adjustment… and a thumbnail's double-click.
    void addAdjustmentLayer(AdjustmentKind kind);
    void editLayerAdjustment(const QUuid& id);
    QMenu* adjustmentMenu() const { return adjustmentMenu_; }
private:
    friend class EditorAutomation;
    class EditorAutomation* automation_ = nullptr;
    QPointer<class SettingsDialog> settingsDialog_;
    class ExportDialog* exportDialog_ = nullptr;
    QPointer<AdjustmentPanel> adjustmentPanel_;
    QPointer<ColorRangePanel> colorRangePanel_;
    QMenu* adjustmentMenu_ = nullptr;
    void showAdjustmentPanel();
    void closeProject();

    struct Page {
        QUuid id;
        QString defaultName; // Shown until saved: Untitled, Untitled 2, …
        EditorSession* session = nullptr;
        QWidget* root = nullptr;
        ToolHeaderBar* header = nullptr;
        ToolRail* rail = nullptr;
        class GifTimeline* timeline = nullptr;
        class MovieTimeline* movieTimeline = nullptr;
        CanvasView* canvas = nullptr;
        class CanvasPills* pills = nullptr;
        NewCanvasPanel* welcome = nullptr;
        LayersPanel* layers = nullptr;
        class AppearancePanel* appearance = nullptr; // Above the layers, in the Vector workspace.
        QWidget* appearanceDivider = nullptr;
        class LibraryPanel* library = nullptr; // Swatches and symbols, under Appearance in the Vector workspace.
        QWidget* libraryDivider = nullptr;
        QWidget* side = nullptr;                     // The right column: Appearance and Layers.
        StatusBar* status = nullptr;
        QSplitter* splitter = nullptr;
        ColorPickerPanel* picker = nullptr;
        QPointer<EffectsPanel> effects;
        QList<QWidget*> rulers, chrome;
        std::optional<ExportFormat> exportedFormat; // What Export As starts on next time.
        // A smart object's contents being edited: the project they go back into, and which contents they are.
        struct SmartLink {
            QPointer<EditorSession> parent;
            QUuid contentID;
        };
        std::optional<SmartLink> smart;
    };
    bool saveSmartObject(Page* page);
    void placeEmbedded();
    void replaceSmartContents();
    void exportSmartContents();
    Page* createPage(const QString& name);
    void showPage(Page* page);
    Page* addProject(bool reuseEmpty);
    void moveProject(const QUuid& id, int index);
    void refreshTabs();
    QString untitledName() const;
    QString pageTitle(const Page* page) const;
    bool canClose(const Page* page) const;
    bool canSwitch() const;
    Workspace workspace_ = Workspace::Photo;
    QList<QPushButton*> workspaceButtons_;
    QList<QAction*> workspaceActions_;
    QList<Page*> projects_;
    Page* current_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    ProjectTabStrip* tabs_ = nullptr;
    QAction* closeAction_ = nullptr;
    // The page showing's session and panels.
    EditorSession* session_ = nullptr;
    ToolHeaderBar* header_ = nullptr;
    ColorPickerPanel* picker_ = nullptr;
    ToolRail* rail_ = nullptr;
    CanvasView* canvas_ = nullptr;
    NewCanvasPanel* welcome_ = nullptr;
    LayersPanel* layers_ = nullptr;
    StatusBar* status_ = nullptr;
    ModelDownloads* models_ = nullptr; // The subject and depth models, fetched the first time a filter wants them.
    bool selectSubjectWhenReady_ = false;
    QSplitter* splitter_ = nullptr;
    QList<QWidget*> rulers_; // Both rulers and their corner.
    QList<std::pair<QAction*, int>> viewToggles_; // Checkable View items and the EditorSession::ViewOption each shows.
    void loadViewOptions();
    void saveViewOptions();
    void refreshViewOptions();
    bool loadingViewOptions_ = false;
    bool savedTransformControls_ = true;
    QAction* extras_ = nullptr; // Show Transform Controls with the Move tool, Show Extras with the rest.
    // Toggle Fullscreen (Ctrl+F): the canvas alone on black over the whole screen; again, or Escape with nothing to cancel,
    // the window as it was.
    void toggleCanvasOnly();
    bool canvasOnly_ = false;
    bool wasMaximized_ = false;
    QList<QWidget*> chrome_; // Everything but the canvas.
    QToolBar* toolbar_ = nullptr;
    QList<QAction*> documentActions_;
    enum class SelectionAmount { Expand, Contract, Feather };
    void askSelectionAmount(SelectionAmount operation);
    static constexpr const char* copyMarker = "application/x-photoeditor-copy";
    void putOnClipboard(const std::optional<QImage>& copied);
    void pasteFromClipboard();
    void searchCommands();
    CommandPalette* palette_ = nullptr;
    Shortcuts shortcuts_;
    class Updater* updater_ = nullptr;
    QList<QPushButton*> zoomButtons_;
    QList<std::pair<QAction*, std::function<bool()>>> layerActions_;
    QAction* visibilityAction_ = nullptr;
    QList<std::pair<QAction*, std::function<QString()>>> titledActions_; // Titles that follow the state.
    QAction* undo_ = nullptr;
    QAction* redo_ = nullptr;
    Tool tool_ = Tool::Move;
};

} // namespace pe
