// The window driven as a person would, on the offscreen platform: the Layers panel's rows and buttons, and the Move
// tool's drags on the canvas. Screenshots of each state go to the folder in PE_TEST_SHOTS, when it's set.

#include "app/Brand.h"
#include "document/Artboard.h"
#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "icons/SvgIconProvider.h"
#include "ml/Models.h"
#include "render/CanvasView.h"
#include "render/Navigator.h"
#include "theme/Theme.h"
#include "ui/LayerList.h"
#include "ui/AppearancePanel.h"
#include "ui/LibraryPanel.h"
#include "document/Symbols.h"
#include "document/Swatches.h"
#include "ui/ColorPalette.h"
#include "ui/CommandPalette.h"
#include "ui/LayersPanel.h"
#include "ui/MainWindow.h"
#include "ui/StatusBar.h"
#include "app/Updater.h"
#include "ui/ToolRail.h"
#include "ui/GifTimeline.h"
#include "ui/FontPicker.h"
#include "ui/RawDevelopDialog.h"
#include "document/ImageImport.h"
#include "document/RawDevelop.h"
#include <QListWidget>
#ifdef PE_HAS_MULTIMEDIA
#include "ui/MovieTimeline.h"
#endif
#include "document/Gif.h"
#include "ui/ExportDialog.h"
#include "ui/AdjustmentControls.h"
#include "ui/AdjustmentPanel.h"
#include "ui/ColorRangePanel.h"
#include "ui/EditorAutomation.h"
#include "ui/McpConnect.h"
#include "document/ProjectStore.h"
#include "ui/SettingsDialog.h"
#include "ui/UpdateDialog.h"
#include "document/Navigation.h"
#include "automation/AutomationProtocol.h"
#include "document/Flatten.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QDateTime>
#include "ui/CameraRawPanel.h"
#include "ui/EffectsPanel.h"
#include "ui/Controls.h"
#include "render/CanvasTextEditor.h"
#include <QTextCursor>
#include "ui/Controls.h"
#include "ui/ProjectTabs.h"
#include "ui/ToolHeaderBar.h"

#include <QApplication>
#include <QCheckBox>
#include <QSlider>
#include <QTimer>
#include <QDropEvent>
#include <QMimeData>
#include <QTemporaryDir>
#include <QSettings>
#include <QStandardPaths>
#include "TestCmykProfile.h"
#include "ui/CanvasPills.h"
#include <QCryptographicHash>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QToolButton>
#include <QComboBox>
#include <QPainter>
#include <QSettings>
#include <QMenuBar>
#include <QtTest>
#include <QStyleHints>
#include <functional>

using namespace pe;

namespace {

QUuid addPixels(EditorSession& session, const QString& name, const QRectF& rect, QColor color) {
    session.addBlankLayer();
    const QUuid id = session.activeLayer()->id;
    session.edit("Paint", [&](Document& doc) {
        Layer* layer = doc.layer(id);
        layer->name = name;
        layer->image = QImage(int(rect.width()), int(rect.height()), QImage::Format_RGBA8888_Premultiplied);
        layer->image.fill(color);
        layer->transform.origin = rect.topLeft();
        layer->transform.size = rect.size();
    });
    return id;
}

void shoot(QWidget* window, const QString& name) {
    const QString folder = qEnvironmentVariable("PE_TEST_SHOTS");
    if (!folder.isEmpty()) window->grab().save(folder + QLatin1Char('/') + name + QStringLiteral(".png"));
}

} // namespace

class InterfaceTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        Icons::install(std::make_unique<SvgIconProvider>(QStringLiteral(":/icons/tabler")));
        Theme::instance().apply(*qApp, ThemeMode::Dark);
        // Settings of their own, cleared before each test, so View options don't carry over.
        QCoreApplication::setOrganizationName(QStringLiteral("PhotoEditorTests"));
        QCoreApplication::setApplicationName(QStringLiteral("InterfaceTests"));
        // No models: an empty folder, and downloads that fail at once rather than fetching the real ones.
        ml::setModelDirectory(models_.path());
        for (ml::Model model : {ml::Model::Subject, ml::Model::Depth})
            ml::setDownloadUrl(model, QUrl::fromLocalFile(models_.filePath(QStringLiteral("missing.onnx"))));
    }

    void init() {
        QSettings().clear();
        Navigation::setPreset(NavigationPreset::Standard);
        window_ = std::make_unique<MainWindow>();
        window_->resize(1180, 760);
        window_->show();
        QVERIFY(QTest::qWaitForWindowExposed(window_.get()));
        session().newDocument(400, 300, 72, QColor(Qt::white));
        QTest::qWait(20);
    }

    void cleanup() {
        session().close(); // No save prompt on the way out.
        window_.reset();
    }

    void appIconComesInEverySize() {
        const QIcon icon = Brand::appIcon();
        QVERIFY(!icon.isNull());
        for (int size : {16, 24, 32, 48, 256}) QVERIFY2(icon.availableSizes().contains(QSize(size, size)), qPrintable(QString::number(size)));
    }

    void dragMovesTheActiveLayerAndSnaps() {
        const QUuid id = addPixels(session(), "Box", QRectF(50, 50, 100, 80), Qt::red);
        window_->selectTool(Tool::Move);
        CanvasView* canvas = window_->canvas();
        canvas->fit(true);
        const QPointF start = canvas->viewPoint(QPointF(100, 90));
        // Moved by about (+30, +20) document pixels.
        const QPointF end = canvas->viewPoint(QPointF(130, 110));
        QTest::mousePress(canvas, Qt::LeftButton, {}, start.toPoint());
        QTest::mouseMove(canvas, ((start + end) / 2).toPoint());
        QTest::mouseMove(canvas, end.toPoint());
        shoot(window_.get(), "move-dragging");
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, end.toPoint());
        const QPointF origin = session().document()->layer(id)->transform.origin;
        QVERIFY2(std::abs(origin.x() - 80) <= 2 && std::abs(origin.y() - 70) <= 2, qPrintable(QString("%1,%2").arg(origin.x()).arg(origin.y())));
        QCOMPARE(session().history().undoLabel(), QString("Transform Layer"));
        // Dragged near the canvas's left edge, it snaps to it.
        const QPointF from = canvas->viewPoint(QPointF(100, 100));
        const QPointF to = canvas->viewPoint(QPointF(100 - 78, 100));
        QTest::mousePress(canvas, Qt::LeftButton, {}, from.toPoint());
        QTest::mouseMove(canvas, to.toPoint());
        QVERIFY(!session().snapGuidesX().isEmpty());
        shoot(window_.get(), "move-snapping");
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, to.toPoint());
        QCOMPARE(session().document()->layer(id)->transform.origin.x(), 0.0);
    }

    void cornerHandleResizesInProportion() {
        const QUuid id = addPixels(session(), "Box", QRectF(50, 50, 100, 50), Qt::blue);
        window_->selectTool(Tool::Move);
        CanvasView* canvas = window_->canvas();
        const QPointF corner = canvas->viewPoint(QPointF(150, 100));
        const QPointF out = canvas->viewPoint(QPointF(250, 150));
        QTest::mousePress(canvas, Qt::LeftButton, {}, corner.toPoint());
        QTest::mouseMove(canvas, out.toPoint());
        QVERIFY(canvas->dragLabel().endsWith(QStringLiteral("px")));
        shoot(window_.get(), "move-resizing");
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, out.toPoint());
        const LayerTransform t = session().document()->layer(id)->transform;
        QCOMPARE(t.origin, QPointF(50, 50));
        QVERIFY2(std::abs(t.size.width() / t.size.height() - 2) < 0.05, qPrintable(QString::number(t.size.width() / t.size.height())));
        QVERIFY(t.size.width() > 150);
    }

    void autoSelectPicksTheLayerUnderThePointerWithCtrl() {
        const QUuid lower = addPixels(session(), "Lower", QRectF(20, 20, 60, 60), Qt::green);
        const QUuid upper = addPixels(session(), "Upper", QRectF(200, 150, 60, 60), Qt::yellow);
        session().setActiveLayer(lower);
        window_->selectTool(Tool::Move);
        CanvasView* canvas = window_->canvas();
        const QPointF on = canvas->viewPoint(QPointF(230, 180));
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::ControlModifier, on.toPoint());
        QCOMPARE(session().activeLayer()->id, upper);
    }

    void arrowKeysNudge() {
        const QUuid id = addPixels(session(), "Box", QRectF(10, 10, 20, 20), Qt::red);
        window_->selectTool(Tool::Move);
        CanvasView* canvas = window_->canvas();
        canvas->setFocus();
        QTest::keyClick(canvas, Qt::Key_Right);
        QTest::keyClick(canvas, Qt::Key_Down, Qt::ShiftModifier);
        QCOMPARE(session().document()->layer(id)->transform.origin, QPointF(11, 20));
        QTest::keyClick(canvas, Qt::Key_5);
        QCOMPARE(session().document()->layer(id)->opacity, 0.5);
    }

    void layerRowsChooseAndHide() {
        const QUuid a = addPixels(session(), "A", QRectF(0, 0, 50, 50), Qt::red);
        const QUuid b = addPixels(session(), "B", QRectF(60, 0, 50, 50), Qt::blue);
        auto* list = window_->layersPanel()->findChild<LayerListView*>();
        QVERIFY(list);
        auto* model = static_cast<LayerListModel*>(list->model());
        QCOMPARE(model->rowCount(), 3);
        QCOMPARE(model->layerAt(0)->id, b);
        // A click on the second row's name chooses A.
        const QRect row = list->visualRect(model->index(1));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, QPoint(row.right() - 30, row.center().y()));
        QCOMPARE(session().activeLayer()->id, a);
        // Its eye hides it.
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, QPoint(row.left() + 18, row.center().y()));
        QVERIFY(!session().document()->layer(a)->visible);
        // Ctrl-click adds B to the selection.
        const QRect top = list->visualRect(model->index(0));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::ControlModifier, QPoint(top.right() - 30, top.center().y()));
        QCOMPARE(session().selectedLayerIDs().size(), 2);
        shoot(window_.get(), "layers-selection");
    }

    void draggingARowOntoAFolderNestsIt() {
        addPixels(session(), "Inside", QRectF(0, 0, 50, 50), Qt::red);
        session().addGroup();
        const QUuid folder = session().activeLayer()->id;
        auto* list = window_->layersPanel()->findChild<LayerListView*>();
        auto* model = static_cast<LayerListModel*>(list->model());
        // Rows: Folder 1, Inside, Background. Drag Inside onto the folder's middle.
        QCOMPARE(model->layerAt(1)->name, QString("Inside"));
        const QRect from = list->visualRect(model->index(1));
        const QRect onto = list->visualRect(model->index(0));
        QTest::mousePress(list->viewport(), Qt::LeftButton, {}, QPoint(from.right() - 30, from.center().y()));
        QTest::mouseMove(list->viewport(), QPoint(from.right() - 30, from.center().y() - 10));
        QTest::mouseMove(list->viewport(), QPoint(onto.right() - 30, onto.center().y()));
        shoot(window_.get(), "layers-dragging");
        QTest::mouseRelease(list->viewport(), Qt::LeftButton, {}, QPoint(onto.right() - 30, onto.center().y()));
        const Layer* inside = nullptr;
        for (const Layer& layer : session().document()->layers)
            if (layer.name == QLatin1String("Inside")) inside = &layer;
        QVERIFY(inside);
        QCOMPARE(inside->parentID, folder);
    }

    void altClickingARowsBottomEdgeClipsIt() {
        addPixels(session(), "Base", QRectF(0, 0, 50, 50), Qt::red);
        const QUuid top = addPixels(session(), "Top", QRectF(0, 0, 50, 50), Qt::blue);
        auto* list = window_->layersPanel()->findChild<LayerListView*>();
        auto* model = static_cast<LayerListModel*>(list->model());
        QCOMPARE(model->layerAt(0)->name, QString("Top"));
        const QRect row = list->visualRect(model->index(0));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::AltModifier, QPoint(row.center().x(), row.bottom() - 2));
        QVERIFY(!session().document()->layer(top)->maskSourceID.isNull());
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::AltModifier, QPoint(row.center().x(), row.bottom() - 2));
        QVERIFY(session().document()->layer(top)->maskSourceID.isNull());
    }

    void altDraggingARowDuplicatesIt() {
        addPixels(session(), "Inside", QRectF(0, 0, 50, 50), Qt::red);
        session().addGroup();
        const QUuid folder = session().activeLayer()->id;
        auto* list = window_->layersPanel()->findChild<LayerListView*>();
        auto* model = static_cast<LayerListModel*>(list->model());
        const QRect from = list->visualRect(model->index(1));
        const QRect onto = list->visualRect(model->index(0));
        QTest::mousePress(list->viewport(), Qt::LeftButton, {}, QPoint(from.right() - 30, from.center().y()));
        QTest::mouseMove(list->viewport(), QPoint(from.right() - 30, from.center().y() - 10));
        QTest::mouseMove(list->viewport(), QPoint(onto.right() - 30, onto.center().y()));
        QTest::mouseRelease(list->viewport(), Qt::LeftButton, Qt::AltModifier, QPoint(onto.right() - 30, onto.center().y()));
        QCOMPARE(session().history().undoLabel(), QStringLiteral("Duplicate Layer"));
        int inFolder = 0, atRoot = 0;
        for (const Layer& layer : session().document()->layers) {
            if (layer.name == QLatin1String("Inside copy") && layer.parentID == folder) ++inFolder;
            if (layer.name == QLatin1String("Inside") && layer.parentID.isNull()) ++atRoot;
        }
        QCOMPARE(inFolder, 1);
        QCOMPARE(atRoot, 1);
        session().undo();
        QCOMPARE(int(session().document()->layers.size()), 3);
    }

    void footerButtonsAddAndDelete() {
        auto* panel = window_->layersPanel();
        const int before = int(session().document()->layers.size());
        QToolButton* add = nullptr;
        QToolButton* remove = nullptr;
        for (QToolButton* button : panel->findChildren<QToolButton*>(QStringLiteral("LayersFooterButton"))) {
            if (button->toolTip().startsWith(QStringLiteral("New blank layer"))) add = button;
            if (button->toolTip().startsWith(QStringLiteral("Delete"))) remove = button;
        }
        QVERIFY(add && remove);
        QTest::mouseClick(add, Qt::LeftButton);
        QCOMPARE(int(session().document()->layers.size()), before + 1);
        QTest::mouseClick(remove, Qt::LeftButton);
        QCOMPARE(int(session().document()->layers.size()), before);
    }

    void brushStrokePaintsWhileDragging() {
        session().addBlankLayer();
        const QUuid id = session().activeLayer()->id;
        QTest::keyClick(window_.get(), Qt::Key_B);
        CanvasView* canvas = window_->canvas();
        canvas->fit(true);
        BrushSettings settings = session().brushSettings();
        settings.diameter = 12;
        settings.color = Qt::red;
        session().setBrushSettings(settings);
        const QPointF start = canvas->viewPoint(QPointF(60, 150)), middle = canvas->viewPoint(QPointF(200, 150)),
                      end = canvas->viewPoint(QPointF(340, 150));
        QTest::mousePress(canvas, Qt::LeftButton, {}, start.toPoint());
        QTest::mouseMove(canvas, middle.toPoint());
        QTest::mouseMove(canvas, end.toPoint());
        // On the canvas before the stroke is committed.
        const QImage shown = canvas->grab().toImage();
        const QColor painted = shown.pixelColor(canvas->viewPoint(QPointF(130, 150)).toPoint() * shown.devicePixelRatio());
        QVERIFY2(painted.red() > 200 && painted.green() < 60, qPrintable(painted.name()));
        shoot(window_.get(), "brush-painting");
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, end.toPoint());
        QCOMPARE(session().history().undoLabel(), QString("Brush Stroke"));
        QVERIFY(!session().document()->layer(id)->image.isNull());
        // E is the same tool, erasing; the bar says so.
        QTest::keyClick(window_.get(), Qt::Key_E);
        QVERIFY(session().brushErasing());
        auto* title = window_->toolHeader()->findChild<QLabel*>(QStringLiteral("ToolHeaderTitle"));
        QCOMPARE(title->text(), QString("Eraser"));
        QTest::mousePress(canvas, Qt::LeftButton, {}, middle.toPoint());
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, middle.toPoint());
        QCOMPARE(session().history().undoLabel(), QString("Erase"));
        QTest::keyClick(window_.get(), Qt::Key_B);
        QVERIFY(!session().brushErasing());
        QCOMPARE(title->text(), QString("Brush"));
        shoot(window_.get(), "brush-done");
    }

    void bracketsSizeTheBrushAndTheBarFollows() {
        window_->selectTool(Tool::Brush);
        CanvasView* canvas = window_->canvas();
        canvas->setFocus();
        QTest::keyClick(canvas, Qt::Key_BracketRight);
        QCOMPARE(session().brushSettings().diameter, 48.0);
        QLineEdit* size = nullptr;
        for (QLineEdit* field : window_->toolHeader()->findChildren<QLineEdit*>(QStringLiteral("ToolHeaderField")))
            if (field->text() == QLatin1String("48")) size = field;
        QVERIFY(size);
        // Typed into the bar, it reaches the brush.
        size->setFocus();
        size->selectAll();
        QTest::keyClicks(size, QStringLiteral("100"));
        QTest::keyClick(size, Qt::Key_Return);
        QCOMPARE(session().brushSettings().diameter, 100.0);
        QTest::mouseMove(canvas, canvas->rect().center());
        QVERIFY(canvas->brushCircle());
        QVERIFY(std::abs(canvas->brushCircle()->width() - 100 * canvas->viewport().zoom()) < 1e-6);
        shoot(window_.get(), "brush-cursor");
    }

    void paintingAHiddenLayerExplainsWhy() {
        session().addBlankLayer();
        session().toggleLayerVisibility(session().activeLayer()->id);
        window_->selectTool(Tool::Brush);
        CanvasView* canvas = window_->canvas();
        QTest::mouseClick(canvas, Qt::LeftButton, {}, canvas->rect().center());
        QMessageBox* box = nullptr;
        QTRY_VERIFY((box = window_->findChild<QMessageBox*>()) != nullptr);
        QVERIFY(box->text().contains(QStringLiteral("hidden")));
        shoot(window_.get(), "brush-refused");
        box->accept();
    }

    void swatchesOpenThePickerAndTheCanvasSamples() {
        addPixels(session(), "Green", QRectF(100, 100, 50, 50), QColor(0, 200, 0));
        auto* swatches = window_->findChild<PaletteSwatches*>();
        QVERIFY(swatches && swatches->isVisible());
        // The foreground swatch is at the top left.
        QTest::mouseClick(swatches, Qt::LeftButton, {}, QPoint(swatches->width() / 2 - 10, 6));
        QVERIFY(session().colorPicker());
        QVERIFY(!session().colorPicker()->background());
        QTRY_VERIFY(window_->colorPickerPanel() && window_->colorPickerPanel()->isVisible());
        CanvasView* canvas = window_->canvas();
        QTest::mouseClick(canvas, Qt::LeftButton, {}, canvas->viewPoint(QPointF(120, 120)).toPoint());
        QCOMPARE(session().colorPicker()->color(), QColor(0, 200, 0));
        window_->colorPickerPanel()->grab().save(qEnvironmentVariable("PE_TEST_SHOTS", QStringLiteral("/tmp")) + "/color-picker.png");
        auto* hex = window_->colorPickerPanel()->findChild<QLineEdit*>(QStringLiteral("PickerHexField"));
        QCOMPARE(hex->text(), QString("00C800"));
        QPushButton* ok = nullptr;
        for (QPushButton* button : window_->colorPickerPanel()->findChildren<QPushButton*>())
            if (button->text() == QLatin1String("OK")) ok = button;
        QTest::mouseClick(ok, Qt::LeftButton);
        QVERIFY(!session().colorPicker());
        QTRY_VERIFY(!window_->colorPickerPanel()->isVisible());
        QCOMPARE(session().foregroundColor(), QColor(0, 200, 0));
        shoot(window_.get(), "palette");
        // X swaps, D resets.
        QTest::keyClick(window_.get(), Qt::Key_X);
        QCOMPARE(session().backgroundColor(), QColor(0, 200, 0));
        QTest::keyClick(window_.get(), Qt::Key_D);
        QCOMPARE(session().foregroundColor(), QColor(Qt::black));
    }

    void maskButtonThumbnailAndContextMenu() {
        const QUuid id = addPixels(session(), "Red", QRectF(0, 0, 400, 300), Qt::red);
        auto* panel = window_->layersPanel();
        QToolButton* maskButton = nullptr;
        for (QToolButton* button : panel->findChildren<QToolButton*>(QStringLiteral("LayersFooterButton")))
            if (button->toolTip().startsWith(QStringLiteral("Add layer mask"))) maskButton = button;
        QVERIFY(maskButton && maskButton->isEnabled());
        QTest::mouseClick(maskButton, Qt::LeftButton);
        QVERIFY(session().document()->layer(id)->mask);
        QVERIFY(session().isMaskSelected());
        QVERIFY(!maskButton->isEnabled());
        auto* list = panel->findChild<LayerListView*>();
        auto* model = static_cast<LayerListModel*>(list->model());
        const QRect row = list->visualRect(model->index(0));
        const LayerRowGeometry g = LayerRowGeometry::of(row, *session().document()->layer(id), 0, session().document()->size());
        QVERIFY(!g.mask.isNull());
        // The layer's thumbnail makes the pixels the target, the mask's the mask; Shift-click turns it off.
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, g.thumbnail.center());
        QVERIFY(!session().isMaskSelected());
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::ShiftModifier, g.mask.center());
        QVERIFY(session().isMaskSelected());
        QVERIFY(!session().document()->layer(id)->mask->enabled);
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::ShiftModifier, g.mask.center());
        QVERIFY(session().document()->layer(id)->mask->enabled);
        // Painting on it hides the layer there.
        window_->selectTool(Tool::Brush);
        CanvasView* canvas = window_->canvas();
        const QPointF at = canvas->viewPoint(QPointF(200, 150));
        QTest::mousePress(canvas, Qt::LeftButton, {}, at.toPoint());
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at.toPoint());
        QCOMPARE(session().history().undoLabel(), QString("Paint Mask"));
        shoot(window_.get(), "mask-painted");
        // The row's menu.
        QContextMenuEvent menuEvent(QContextMenuEvent::Mouse, g.mask.center(), list->viewport()->mapToGlobal(g.mask.center()));
        QApplication::sendEvent(list->viewport(), &menuEvent);
        QMenu* menu = nullptr;
        QTRY_VERIFY((menu = list->findChild<QMenu*>(QStringLiteral("LayerContextMenu"))) != nullptr);
        QStringList titles;
        for (QAction* action : menu->actions()) titles << action->text();
        QVERIFY2(titles.contains(QStringLiteral("Delete Mask")) && titles.contains(QStringLiteral("Disable Mask")) &&
                     titles.contains(QStringLiteral("Create Clipping Mask")),
                 qPrintable(titles.join(", ")));
        for (QAction* action : menu->actions())
            if (action->text() == QLatin1String("Disable Mask")) action->trigger();
        QVERIFY(!session().document()->layer(id)->mask->enabled);
        menu->close();
    }

    void marqueeDrawsMovesAndClears() {
        addPixels(session(), "Red", QRectF(0, 0, 400, 300), Qt::red);
        QTest::keyClick(window_.get(), Qt::Key_M);
        CanvasView* canvas = window_->canvas();
        canvas->fit(true);
        const auto at = [&](double x, double y) { return canvas->viewPoint(QPointF(x, y)).toPoint(); };
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(50, 50));
        QTest::mouseMove(canvas, at(100, 80));
        QTest::mouseMove(canvas, at(150, 120));
        QVERIFY(session().lassoDraft());
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(150, 120));
        QCOMPARE(session().history().undoLabel(), QString("Rectangular Marquee"));
        const QRectF box = session().selection()->path.boundingRect();
        QVERIFY2(std::abs(box.left() - 50) <= 1 && std::abs(box.right() - 150) <= 1, qPrintable(QString::number(box.left())));
        // The bar offers Deselect once something is selected.
        QPushButton* deselect = nullptr;
        for (QPushButton* button : window_->toolHeader()->findChildren<QPushButton*>(QStringLiteral("ToolHeaderButton")))
            if (button->text() == QLatin1String("Deselect")) deselect = button;
        QVERIFY(deselect && deselect->isVisible());
        shoot(window_.get(), "marquee");
        // Shift adds an ellipse; dragging inside moves the outline.
        session().marqueeKind = OutlineKind::Ellipse;
        QTest::mousePress(canvas, Qt::LeftButton, Qt::ShiftModifier, at(200, 150));
        QTest::mouseMove(canvas, at(260, 200));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::ShiftModifier, at(260, 200));
        QCOMPARE(session().history().undoLabel(), QString("Elliptical Marquee"));
        QVERIFY(session().canMoveSelection(QPointF(230, 175)));
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(100, 100));
        QTest::mouseMove(canvas, at(110, 100));
        QTest::mouseMove(canvas, at(120, 100));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(120, 100));
        QCOMPARE(session().history().undoLabel(), QString("Move Selection"));
        // Delete clears the pixels inside.
        QTest::keyClick(canvas, Qt::Key_Delete);
        QCOMPARE(session().history().undoLabel(), QString("Clear"));
        QCOMPARE(flattenDocument(*session().document()).pixel(110, 100), qRgb(255, 255, 255));
        QCOMPARE(flattenDocument(*session().document()).pixel(10, 10), qRgb(255, 0, 0));
        shoot(window_.get(), "marquee-cleared");
        // A click without a drag deselects.
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at(110, 100));
        QVERIFY(!session().selection());
    }

    // Every selection tool's outline is drawn where the pointer is: the outline being dragged and the marching ants
    // after, mapped to view coordinates as the overlay draws them, at several zooms and pans. CTest runs this again
    // with QT_SCALE_FACTOR=1.5, as on a Windows display scaled to 150%, where outlines used to grow away from the
    // pointer.
    void selectionOutlinesFollowThePointer() {
        addPixels(session(), "Square", QRectF(150, 100, 100, 100), QColor(30, 120, 200));
        CanvasView* canvas = window_->canvas();
        const double expectedScale = qEnvironmentVariableIsSet("QT_SCALE_FACTOR") ? qEnvironmentVariable("QT_SCALE_FACTOR").toDouble() : 0;
        if (expectedScale > 0) QCOMPARE(canvas->devicePixelRatioF(), expectedScale);
        QCOMPARE(canvas->viewport().backingScale(), std::max(1.0, canvas->devicePixelRatioF()));
        const auto near = [](QPointF a, QPointF b, double tolerance) { return QLineF(a, b).length() <= tolerance; };
        const auto text = [](QPointF p) { return QString("%1,%2").arg(p.x()).arg(p.y()); };
        // A press and drag in view coordinates, starting from the document's middle.
        const struct View {
            const char* name;
            std::function<void()> set;
        } views[] = {
            {"fit", [&] { canvas->fit(true); }},
            {"100%", [&] { canvas->zoomToActualPixels(); }},
            {"300% panned", [&] { canvas->zoomTo(3); canvas->centerOn(QPointF(180, 130)); }},
            {"50% panned", [&] { canvas->zoomTo(0.5); canvas->centerOn(QPointF(260, 90)); }},
        };
        for (const View& view : views) {
            view.set();
            QTest::qWait(10);
            const QTransform toView = canvas->documentToView();
            const QPointF middle = canvas->viewPoint(QPointF(200, 150));
            const QPoint a = (middle + QPointF(-30, -20)).toPoint(), b = (middle + QPointF(25, 18)).toPoint(),
                         c = (middle + QPointF(-10, 30)).toPoint();
            // The Marquee, both kinds: the box's corners sit under the press and the pointer.
            window_->selectTool(Tool::Marquee);
            for (const OutlineKind kind : {OutlineKind::Rectangle, OutlineKind::Ellipse}) {
                session().deselect();
                session().marqueeKind = kind;
                QTest::mousePress(canvas, Qt::LeftButton, {}, a);
                QTest::mouseMove(canvas, (QPointF(a + b) / 2).toPoint());
                QTest::mouseMove(canvas, b);
                QVERIFY(session().lassoDraft());
                QRectF drawn;
                for (const QPointF& p : session().lassoDraft()->points) drawn = drawn.united(QRectF(toView.map(p), QSizeF(0.001, 0.001)));
                // Marquee corners snap to whole document pixels: up to one pixel's width on screen.
                const double tolerance = 1.5 + toView.m11();
                QVERIFY2(near(drawn.topLeft(), a, tolerance) && near(drawn.bottomRight(), b, tolerance),
                         qPrintable(QString("%1: drawn %2 – %3, pointer %4 – %5").arg(view.name, text(drawn.topLeft()), text(drawn.bottomRight()),
                                                                                       text(a), text(b))));
                QTest::mouseRelease(canvas, Qt::LeftButton, {}, b);
                QVERIFY(session().selection());
                const QRectF ants = toView.map(session().selection()->path).boundingRect();
                QVERIFY2(near(ants.topLeft(), a, tolerance) && near(ants.bottomRight(), b, tolerance),
                         qPrintable(QString("%1: ants %2 – %3").arg(view.name, text(ants.topLeft()), text(ants.bottomRight()))));
            }
            // The freehand Lasso: each point of the line under where the pointer went.
            window_->selectTool(Tool::Lasso);
            session().deselect();
            session().lassoKind = OutlineKind::Freehand;
            QTest::mousePress(canvas, Qt::LeftButton, {}, a);
            QTest::mouseMove(canvas, b);
            QTest::mouseMove(canvas, c);
            QVERIFY(session().lassoDraft());
            QVERIFY2(near(toView.map(session().lassoDraft()->points.first()), a, 1.5) && near(toView.map(session().lassoDraft()->points.last()), c, 1.5),
                     qPrintable(QString("%1: lasso ends at %2").arg(view.name, text(toView.map(session().lassoDraft()->points.last())))));
            QTest::mouseRelease(canvas, Qt::LeftButton, {}, c);
            // The Polygonal Lasso: corners and the rubber band to the pointer.
            session().deselect();
            session().lassoKind = OutlineKind::Polygonal;
            // Clicks apart in time, so neither reads as the double-click that closes the outline.
            const int apart = QGuiApplication::styleHints()->mouseDoubleClickInterval() + 30;
            QTest::qWait(apart);
            QTest::mouseClick(canvas, Qt::LeftButton, {}, a);
            QTest::qWait(apart);
            QTest::mouseClick(canvas, Qt::LeftButton, {}, b);
            QTest::mouseMove(canvas, (QPointF(b + c) / 2).toPoint());
            QTest::mouseMove(canvas, c);
            QVERIFY(session().lassoDraft() && session().lassoDraft()->cursor);
            QVERIFY2(near(toView.map(session().lassoDraft()->points.at(1)), b, 1.5) && near(toView.map(*session().lassoDraft()->cursor), c, 1.5),
                     qPrintable(QString("%1: corner at %2, band to %3").arg(view.name, text(toView.map(session().lassoDraft()->points.at(1))),
                                                                          text(toView.map(*session().lassoDraft()->cursor)))));
            QTest::keyClick(canvas, Qt::Key_Escape);
            // The Magic Wand: the square selected around the click, outlined around it on screen.
            window_->selectTool(Tool::Wand);
            session().deselect();
            QTest::mouseClick(canvas, Qt::LeftButton, {}, middle.toPoint());
            QVERIFY(session().selection());
            const QRectF square = toView.map(session().selection()->path).boundingRect();
            const QRectF expected(canvas->viewPoint(QPointF(150, 100)), canvas->viewPoint(QPointF(250, 200)));
            QVERIFY2(near(square.topLeft(), expected.topLeft(), 1.5) && near(square.bottomRight(), expected.bottomRight(), 1.5),
                     qPrintable(QString("%1: wand outline %2 – %3, square %4 – %5").arg(view.name, text(square.topLeft()), text(square.bottomRight()),
                                                                                        text(expected.topLeft()), text(expected.bottomRight()))));
            session().deselect();
        }
    }

    void polygonalLassoAndSelectMenu() {
        QTest::keyClick(window_.get(), Qt::Key_L);
        session().lassoKind = OutlineKind::Polygonal;
        CanvasView* canvas = window_->canvas();
        canvas->fit(true);
        const auto at = [&](double x, double y) { return canvas->viewPoint(QPointF(x, y)).toPoint(); };
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at(50, 50));
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at(250, 60));
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at(150, 250));
        QTest::mouseMove(canvas, at(100, 200));
        QCOMPARE(session().lassoDraft()->points.size(), 3);
        shoot(window_.get(), "polygonal-lasso");
        // A click on the first corner closes it.
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at(50, 50) + QPoint(2, 2));
        QCOMPARE(session().history().undoLabel(), QString("Polygonal Lasso"));
        // The Select menu.
        QAction* inverse = nullptr;
        QAction* deselect = nullptr;
        for (QAction* action : window_->findChildren<QAction*>()) {
            if (action->text() == QLatin1String("&Inverse")) inverse = action;
            if (action->text() == QLatin1String("&Deselect")) deselect = action;
        }
        QVERIFY(inverse && deselect);
        QVERIFY(inverse->isEnabled());
        inverse->trigger();
        QCOMPARE(session().history().undoLabel(), QString("Inverse"));
        QCOMPARE(deselect->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_D));
        deselect->trigger();
        QVERIFY(!session().selection());
    }

    void copyPasteFillAndMergeFromTheMenus() {
        addPixels(session(), "Red", QRectF(0, 0, 200, 150), Qt::red);
        const auto action = [&](const QString& text) -> QAction* {
            for (QAction* a : window_->findChildren<QAction*>())
                if (a->text().remove(QLatin1Char('&')) == text) return a;
            return nullptr;
        };
        QPainterPath box;
        box.addRect(QRectF(10, 10, 40, 30));
        session().applySelection(box, SelectionMode::Replace, "Rectangular Marquee");
        QVERIFY(action("Layer via Copy"));
        QVERIFY(action("Copy") && action("Copy")->isEnabled());
        action("Copy")->trigger();
        action("Paste")->trigger();
        QCOMPARE(session().history().undoLabel(), QString("Paste"));
        QCOMPARE(session().activeLayer()->transform.origin, QPointF(10, 10));
        QCOMPARE(action("Merge Down")->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_E));
        action("Merge Down")->trigger();
        QCOMPARE(session().history().undoLabel(), QString("Merge Down"));
        session().setPaletteColor(Qt::blue, false);
        QTest::keyClick(window_->canvas(), Qt::Key_Backspace, Qt::AltModifier);
        QCOMPARE(session().history().undoLabel(), QString("Fill"));
        QCOMPARE(flattenDocument(*session().document()).pixel(20, 20), qRgb(0, 0, 255));
        action("Rotate Canvas 90° Clockwise")->trigger();
        QCOMPARE(session().document()->width, 300);
        shoot(window_.get(), "rotated");
    }

    void searchRanksLikeALauncher() {
        // Whole at a word's start beats letters spread through a longer title.
        QVERIFY(*CommandSearch::score("lasso", "Tool › Lasso") > *CommandSearch::score("lasso", "Layer › New Adjustment Layer › Hue/Saturation"));
        QVERIFY(*CommandSearch::score("gb", "Filter › Gaussian Blur…") > 0);
        QVERIFY(!CommandSearch::score("xyz", "Edit › Copy"));
        // Each typed word starting a word, in order.
        QVERIFY(*CommandSearch::score("new layer", "Layer › New Blank Layer") > 3900000);
        QVERIFY(!CommandSearch::score("new layer", "File › New Canvas…"));
    }

    void searchCommandsRunsWhatIsChosen() {
        addPixels(session(), "Red", QRectF(0, 0, 100, 100), Qt::red);
        QTest::keyClick(window_.get(), Qt::Key_Space, Qt::ControlModifier);
        CommandPalette* palette = window_->commandPalette();
        QVERIFY(palette && palette->isVisible());
        QTest::keyClicks(palette->field(), "merge down");
        QVERIFY2(!palette->results().isEmpty(), qPrintable(palette->field()->text()));
        QCOMPARE(palette->results().first().title, QString("Layer › Merge Down"));
        shoot(palette, "search-commands");
        QTest::keyClick(palette->field(), Qt::Key_Return);
        QVERIFY(!palette->isVisible());
        QTRY_COMPARE(session().history().undoLabel(), QString("Merge Down"));
        // Tools are there too.
        QAction* search = nullptr;
        for (QAction* a : window_->findChildren<QAction*>())
            if (a->text().startsWith(QLatin1String("&Search Commands"))) search = a;
        QVERIFY(search);
        search->trigger();
        QVERIFY(palette->isVisible());
        QTest::keyClicks(palette->field(), "polygonal");
        QCOMPARE(palette->results().first().title, QString("Tool › Polygonal Lasso"));
        QTest::keyClick(palette->field(), Qt::Key_Return);
        QTRY_COMPARE(session().lassoKind, OutlineKind::Polygonal);
        search->trigger();
        QTest::keyClick(palette->field(), Qt::Key_Escape);
        QVERIFY(!palette->isVisible());
    }

    void canvasSizeAndImageSizeDialogs() {
        const auto action = [&](const QString& prefix) -> QAction* {
            for (QAction* a : window_->findChildren<QAction*>())
                if (a->text().remove(QLatin1Char('&')).startsWith(prefix)) return a;
            return nullptr;
        };
        action("Canvas Size")->trigger();
        QDialog* dialog = nullptr;
        QTRY_VERIFY((dialog = window_->findChild<QDialog*>()) != nullptr && dialog->isVisible());
        auto* width = dialog->findChild<QLineEdit*>(QStringLiteral("CanvasWidthField"));
        QVERIFY(width);
        width->selectAll();
        QTest::keyClicks(width, "500");
        shoot(dialog, "canvas-size");
        for (QPushButton* b : dialog->findChildren<QPushButton*>())
            if (b->text() == QLatin1String("OK")) b->click();
        QCOMPARE(session().document()->width, 500);
        QCOMPARE(session().history().undoLabel(), QString("Canvas Size"));
        QTRY_VERIFY(!dialog || !dialog->isVisible());
        QTest::qWait(10);
        action("Image Size")->trigger();
        QDialog* image = nullptr;
        QTRY_VERIFY((image = window_->findChild<QDialog*>()) != nullptr && image->isVisible());
        auto* imageWidth = image->findChild<QLineEdit*>(QStringLiteral("ImageWidthField"));
        imageWidth->selectAll();
        QTest::keyClicks(imageWidth, "250");
        shoot(image, "image-size");
        for (QPushButton* b : image->findChildren<QPushButton*>())
            if (b->text() == QLatin1String("Resize")) b->click();
        QCOMPARE(session().document()->width, 250);
        QCOMPARE(session().document()->height, 150); // Locked to the aspect ratio.
    }


    void cropToolDrawsAndApplies() {
        addPixels(session(), "Red", QRectF(0, 0, 200, 150), Qt::red);
        QTest::keyClick(window_.get(), Qt::Key_C);
        CanvasView* canvas = window_->canvas();
        canvas->fit(true);
        QCOMPARE(*session().cropRect(), QRectF(0, 0, 400, 300));
        auto* ratio = window_->toolHeader()->findChild<QComboBox*>(QStringLiteral("CropRatio"));
        QVERIFY(ratio && ratio->isVisible());
        QCOMPARE(ratio->currentData().toString(), QString("Free"));
        const auto at = [&](double x, double y) { return canvas->viewPoint(QPointF(x, y)).toPoint(); };
        // A drag inside the whole-canvas frame draws a new one; its right edge snaps to the red layer's.
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(40, 30));
        QTest::mouseMove(canvas, at(120, 90));
        QTest::mouseMove(canvas, at(198, 140));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(198, 140));
        const QRectF frame = *session().cropRect();
        QCOMPARE(frame.right(), 200.0);
        QVERIFY2(std::abs(frame.left() - 40) <= 1 && std::abs(frame.bottom() - 140) <= 1, qPrintable(QStringLiteral("%1 %2 %3 %4 zoom %5").arg(frame.left()).arg(frame.top()).arg(frame.right()).arg(frame.bottom()).arg(canvas->viewport().zoom())));
        auto* size = window_->toolHeader()->findChild<QLabel*>(QStringLiteral("CropSize"));
        QVERIFY(size && size->text().contains(QString::number(int(frame.width()))));
        shoot(window_.get(), "crop");
        // Dragging inside moves it; Escape lets go of it; Enter applies.
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(100, 80));
        QTest::mouseMove(canvas, at(95, 80));
        QTest::mouseMove(canvas, at(90, 80));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(90, 80));
        QVERIFY(std::abs(session().cropRect()->left() - (frame.left() - 10)) <= 1);
        session().setCropRect(QRectF(10, 10, 100, 50));
        QTest::keyClick(canvas, Qt::Key_Return);
        QCOMPARE(session().history().undoLabel(), QString("Crop"));
        QCOMPARE(session().document()->size(), QSize(100, 50));
        QVERIFY(!session().cropRect());
        // Choosing Crop again starts a new frame at the canvas; leaving the tool drops it.
        QTest::keyClick(window_.get(), Qt::Key_C);
        QCOMPARE(*session().cropRect(), QRectF(0, 0, 100, 50));
        QTest::keyClick(window_.get(), Qt::Key_V);
        QVERIFY(!session().cropRect());
    }


    void rulersGuidesAndGrid() {
        addPixels(session(), "Red", QRectF(100, 50, 200, 150), Qt::red);
        CanvasView* canvas = window_->canvas();
        auto* top = window_->findChild<QWidget*>(QStringLiteral("HorizontalRuler"));
        auto* left = window_->findChild<QWidget*>(QStringLiteral("VerticalRuler"));
        QVERIFY(top && left && !top->isVisible());
        QTest::keyClick(window_.get(), Qt::Key_R, Qt::ControlModifier);
        QVERIFY(top->isVisible() && left->isVisible());
        QVERIFY(session().viewOption(EditorSession::ViewOption::Rulers));
        QCOMPARE(QSettings().value("view/rulers").toBool(), true);
        canvas->fit(true);
        QTest::qWait(20);
        canvas->fit(true);
        const auto at = [&](double x, double y) { return canvas->viewPoint(QPointF(x, y)).toPoint(); };
        // Out of the left ruler: a vertical guide, which snaps to the red layer's left edge.
        const QPoint start = left->mapFromGlobal(canvas->mapToGlobal(QPoint(-5, at(0, 150).y())));
        QTest::mousePress(left, Qt::LeftButton, {}, start);
        const auto moveTo = [&](QWidget* from, QPoint canvasPoint) {
            QMouseEvent move(QEvent::MouseMove, QPointF(from->mapFromGlobal(canvas->mapToGlobal(canvasPoint))), QPointF(canvas->mapToGlobal(canvasPoint)),
                             Qt::NoButton, Qt::LeftButton, {});
            QApplication::sendEvent(from, &move);
        };
        moveTo(left, at(60, 150));
        moveTo(left, at(98, 150));
        QVERIFY(session().guideDrag());
        QCOMPARE(session().guideDrag()->position, 100.0);
        const QPoint end = at(98, 150);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(left->mapFromGlobal(canvas->mapToGlobal(end))), QPointF(canvas->mapToGlobal(end)),
                            Qt::LeftButton, Qt::NoButton, {});
        QApplication::sendEvent(left, &release);
        QCOMPARE(session().history().undoLabel(), QString("New Guide"));
        QCOMPARE(session().document()->guides.size(), 1);
        QCOMPARE(session().document()->guides.first().axis, Qt::Vertical);
        // A horizontal one from the top ruler, and the grid.
        session().addGuide(Qt::Horizontal, 120);
        QTest::keyClick(window_.get(), Qt::Key_Apostrophe, Qt::ControlModifier);
        QVERIFY(session().visibleGrid().has_value());
        shoot(window_.get(), "rulers-guides-grid");
        // The Move tool drags a guide; letting go on the ruler deletes it.
        QTest::keyClick(window_.get(), Qt::Key_V);
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(100, 250));
        QTest::mouseMove(canvas, at(150, 250));
        QTest::mouseMove(canvas, at(160, 250));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(160, 250));
        QCOMPARE(session().history().undoLabel(), QString("Move Guide"));
        QVERIFY(std::abs(session().document()->guides.first().position - 160) <= 1);
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(160, 250));
        QTest::mouseMove(canvas, QPoint(-5, at(160, 250).y()));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, QPoint(-5, at(160, 250).y()));
        QCOMPARE(session().history().undoLabel(), QString("Delete Guide"));
        QCOMPARE(session().document()->guides.size(), 1);
        // Locked guides stay put and the Move tool moves the layer instead; Clear Guides removes them all.
        session().setViewOption(EditorSession::ViewOption::LockGuides, true);
        QVERIFY(!canvas->hitGuide(at(200, 120)));
        session().setViewOption(EditorSession::ViewOption::LockGuides, false);
        QVERIFY(canvas->hitGuide(at(200, 120)));
        session().clearGuides();
        QCOMPARE(session().history().undoLabel(), QString("Clear Guides"));
    }

    void gridSettingsPreviewsAndSaves() {
        QAction* settings = nullptr;
        for (QAction* a : window_->findChildren<QAction*>())
            if (a->text().remove(QLatin1Char('&')).startsWith(QLatin1String("Grid Settings"))) settings = a;
        QVERIFY(settings);
        settings->trigger();
        auto* dialog = window_->findChild<QDialog*>(QStringLiteral("GridSettingsDialog"));
        QVERIFY(dialog && dialog->isVisible());
        // Shown while it's open, even with the grid off, and gone again on Cancel.
        QVERIFY(session().visibleGrid().has_value());
        auto* spacing = dialog->findChild<QLineEdit*>(QStringLiteral("GridSpacingField"));
        spacing->selectAll();
        QTest::keyClicks(spacing, "100");
        QCOMPARE(session().visibleGrid()->first.spacing(), 100);
        shoot(dialog, "grid-settings");
        dialog->reject();
        QVERIFY(!session().visibleGrid().has_value());
        QCOMPARE(session().layoutGrid().spacing(), 64);
        // OK keeps it, in the settings too.
        settings->trigger();
        dialog = window_->findChild<QDialog*>(QStringLiteral("GridSettingsDialog"));
        spacing = dialog->findChild<QLineEdit*>(QStringLiteral("GridSpacingField"));
        spacing->selectAll();
        QTest::keyClicks(spacing, "32");
        dialog->findChild<QComboBox*>(QStringLiteral("GridStyle"))->setCurrentIndex(1);
        for (QPushButton* button : dialog->findChildren<QPushButton*>())
            if (button->text() == QLatin1String("OK")) button->click();
        QCOMPARE(session().layoutGrid().spacing(), 32);
        QCOMPARE(session().gridAppearance().style, GridAppearance::Style::DashedLines);
        QCOMPARE(QSettings().value("view/gridSpacing").toInt(), 32);
    }

    void gifTimelineShowsAndPlaysFrames() {
        QList<QImage> frames;
        for (QColor color : {QColor(Qt::red), QColor(Qt::green), QColor(Qt::blue), QColor(Qt::yellow)}) {
            QImage frame(400, 300, QImage::Format_RGBA8888);
            frame.fill(color);
            frames.append(frame);
        }
        QTemporaryDir folder;
        const QString path = folder.filePath("Loop.gif");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(Gif::encode(frames, {0.05, 0.05, 0.05, 0.05}));
        file.close();
        GifTimeline* timeline = nullptr;
        for (GifTimeline* candidate : window_->findChildren<GifTimeline*>())
            if (candidate->parentWidget()->isVisible()) timeline = candidate;
        QVERIFY(timeline);
        QVERIFY(!timeline->isVisible());
        QCOMPARE(session().importImage(path), QString());
        QApplication::processEvents();
        QVERIFY(timeline->isVisible());
        auto* counter = timeline->findChild<QLabel*>(QStringLiteral("GifFrameCounter"));
        QCOMPARE(counter->text(), QString("01 / 04"));
        QTest::mouseClick(timeline->strip(), Qt::LeftButton, {}, timeline->thumbnailRect(2).center());
        QCOMPARE(counter->text(), QString("03 / 04"));
        QCOMPARE(session().activeLayer()->image.pixelColor(5, 5), QColor(Qt::blue));
        shoot(window_.get(), "gif-timeline");
        timeline->setPlaying(true);
        QTRY_COMPARE_WITH_TIMEOUT(counter->text(), QString("01 / 04"), 2000);
        timeline->setPlaying(false);
        // Another layer active: the strip goes away.
        session().addBlankLayer();
        QApplication::processEvents();
        QVERIFY(!timeline->isVisible());
    }

    void toolRailFoldsIntoTwoColumns() {
        auto* rail = window_->findChild<ToolRail*>();
        QVERIFY(rail);
        window_->resize(1180, 1400);
        QApplication::processEvents();
        QCOMPARE(rail->width(), Theme::size(QStringLiteral("size.toolRail.width")));
        window_->resize(1180, 600);
        QApplication::processEvents();
        QCOMPARE(rail->width(), Theme::size(QStringLiteral("size.toolRail.widthTwoColumns")));
        window_->resize(1180, 760);
        QApplication::processEvents();
    }

    void pixelGridFromEightHundredPercent() {
        CanvasView* canvas = window_->canvas();
        auto* toggle = window_->findChild<QAction*>(QStringLiteral("pixelGridAction"));
        QVERIFY(toggle);
        toggle->setChecked(true);
        const auto lineAndMiddle = [&] {
            const QImage shown = canvas->grab().toImage();
            const double ratio = shown.devicePixelRatio();
            const QPoint line = (canvas->viewPoint(QPointF(200, 150.5)) * ratio).toPoint();
            const QPoint middle = (canvas->viewPoint(QPointF(200.5, 150.5)) * ratio).toPoint();
            // The darkest pixel next to the boundary: the hairline lands on either side of it.
            QColor darkest = shown.pixelColor(line);
            for (int dx = -1; dx <= 1; ++dx)
                if (shown.pixelColor(line + QPoint(dx, 0)).lightness() < darkest.lightness()) darkest = shown.pixelColor(line + QPoint(dx, 0));
            return std::pair(darkest, shown.pixelColor(middle));
        };
        canvas->zoomToActualPixels();
        canvas->centerOn(QPointF(200, 150));
        auto [line, middle] = lineAndMiddle();
        QCOMPARE(line, middle); // Under 800%, no grid.
        while (canvas->viewport().zoom() < 8) canvas->zoomByStep(1);
        canvas->centerOn(QPointF(200, 150));
        shoot(window_.get(), "pixel-grid");
        std::tie(line, middle) = lineAndMiddle();
        QVERIFY2(line != middle, qPrintable(line.name() + " " + middle.name() + " " + QString::number(canvas->viewport().zoom())));
        toggle->setChecked(false);
        std::tie(line, middle) = lineAndMiddle();
        QCOMPARE(line, middle);
        toggle->setChecked(true);
        canvas->fit(true);
    }

    void fullscreenAndNavigator() {
        addPixels(session(), "Red", QRectF(0, 0, 200, 150), Qt::red);
        CanvasView* canvas = window_->canvas();
        // F frames the whole canvas.
        canvas->zoomToActualPixels();
        canvas->zoomByStep(1);
        QVERIFY(!canvas->viewport().followsFit());
        QTest::keyClick(canvas, Qt::Key_F);
        QVERIFY(canvas->viewport().followsFit());
        QVERIFY(!canvas->isCanvasOnly());
        // Ctrl+F: the canvas alone, on black; commands keep their keys; Escape comes back.
        QTest::keyClick(canvas, Qt::Key_F, Qt::ControlModifier);
        QVERIFY(canvas->isCanvasOnly());
        QVERIFY(!window_->menuBar()->isVisible());
        QVERIFY(!window_->toolHeader()->isVisible());
        QVERIFY(!window_->findChild<QWidget*>(QStringLiteral("LayersPanel"))->isVisible());
        QCOMPARE(canvas->surroundColor(), QColor(Qt::black));
        QTest::qWait(20);
        shoot(window_.get(), "fullscreen");
        const int layers = session().document()->layers.size();
        QTest::keyClick(canvas, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(session().document()->layers.size(), layers); // Undo took the paint step, not the layer.
        QTest::keyClick(canvas, Qt::Key_Escape);
        QVERIFY(!canvas->isCanvasOnly());
        QVERIFY(window_->menuBar()->isVisible() && window_->toolHeader()->isVisible());
        // The Navigator shows from 300%, in the top right, and moves the view where it's clicked.
        QAction* toggle = nullptr;
        for (QAction* a : window_->findChildren<QAction*>())
            if (a->text().remove(QLatin1Char('&')).startsWith(QLatin1String("Navigator"))) toggle = a;
        QVERIFY(toggle);
        toggle->setChecked(true);
        auto* navigator = canvas->navigator();
        canvas->fit(true);
        QVERIFY(!navigator->isVisible());
        canvas->zoomToActualPixels();
        while (canvas->viewport().zoom() < 3) canvas->zoomByStep(1);
        QVERIFY2(canvas->viewport().zoom() >= 3, qPrintable(QString::number(canvas->viewport().zoom())));
        QVERIFY(navigator->isVisible());
        QCOMPARE(navigator->size(), QSize(120, 90)); // 400 × 300 fitted inside 126 × 90.
        QVERIFY(!navigator->picture().isNull());
        QTest::mouseClick(navigator, Qt::LeftButton, {}, QPoint(30, 22));
        const QRectF shown = canvas->viewport().visibleDocumentRect(QSizeF(400, 300));
        QVERIFY2(std::abs(shown.center().x() - 100) <= 2 && std::abs(shown.center().y() - 73.3) <= 2,
                 qPrintable(QStringLiteral("%1, %2").arg(shown.center().x()).arg(shown.center().y())));
        QTest::qWait(20);
        shoot(window_.get(), "navigator");
        toggle->setChecked(false);
        QVERIFY(!navigator->isVisible());
    }

    // Settings › General › Canvas Navigation: Blender's wheel, middle button and view keys, and back to Standard.
    void blenderNavigation() {
        CanvasView* canvas = window_->canvas();
        canvas->fit(true);
        QTest::qWait(20);
        const auto wheel = [&](QPoint at, int notches, Qt::KeyboardModifiers modifiers) {
            QWheelEvent event(QPointF(at), QPointF(canvas->mapToGlobal(at)), QPoint(), QPoint(0, notches * 120), Qt::NoButton,
                              modifiers, Qt::NoScrollPhase, false);
            QApplication::sendEvent(canvas, &event);
        };
        const auto mouse = [&](QEvent::Type type, QPoint at, Qt::MouseButton button, Qt::MouseButtons held, Qt::KeyboardModifiers modifiers) {
            QMouseEvent event(type, QPointF(at), QPointF(canvas->mapToGlobal(at)), button, held, modifiers);
            QApplication::sendEvent(canvas, &event);
        };
        // Standard: the wheel scrolls at the same zoom.
        double zoom = canvas->viewport().zoom();
        QPointF pan = canvas->viewport().pan();
        wheel(QPoint(300, 300), 1, {});
        QCOMPARE(canvas->viewport().zoom(), zoom);
        QVERIFY(canvas->viewport().pan() != pan);

        // Picked in Settings, and kept.
        window_->findChild<QAction*>("edit.settings")->trigger();
        SettingsDialog* dialog = window_->settingsDialog();
        QVERIFY(dialog);
        dialog->showPage(0);
        auto* control = dialog->findChild<SegmentedControl*>("SettingsNavigation");
        QVERIFY(control);
        QCOMPARE(control->current(), 0);
        const QList<QPushButton*> segments = control->findChildren<QPushButton*>();
        QCOMPARE(segments.size(), 2);
        segments[1]->click();
        QCOMPARE(Navigation::preset(), NavigationPreset::Blender);
        QCOMPARE(QSettings().value(Navigation::settingsKey).toString(), QString("Blender"));
        QVERIFY(dialog->findChild<QLabel*>("SettingsNavigationNote")->text().contains("Home"));
        dialog->close();
        canvas->setFocus();

        // The wheel zooms about the pointer: the document point under it stays put.
        canvas->fit(true);
        const QPoint at(320, 260);
        const QPointF under = canvas->documentPoint(QPointF(at));
        zoom = canvas->viewport().zoom();
        wheel(at, 2, {});
        QVERIFY(canvas->viewport().zoom() > zoom * 1.3);
        QVERIFY(QLineF(canvas->viewPoint(under), QPointF(at)).length() < 0.01);
        wheel(at, -2, {});
        QVERIFY(std::abs(canvas->viewport().zoom() - zoom) < 1e-9);
        // Ctrl+wheel scrolls across, Shift+wheel down, at the same zoom.
        pan = canvas->viewport().pan();
        wheel(at, 1, Qt::ControlModifier);
        QCOMPARE(canvas->viewport().zoom(), zoom);
        QVERIFY(canvas->viewport().pan().x() != pan.x() && canvas->viewport().pan().y() == pan.y());
        pan = canvas->viewport().pan();
        wheel(at, 1, Qt::ShiftModifier);
        QVERIFY(canvas->viewport().pan().x() == pan.x() && canvas->viewport().pan().y() != pan.y());

        // Middle-drag pans; Ctrl+middle-drag zooms, up zooming in.
        pan = canvas->viewport().pan();
        mouse(QEvent::MouseButtonPress, at, Qt::MiddleButton, Qt::MiddleButton, {});
        mouse(QEvent::MouseMove, at + QPoint(30, 10), Qt::NoButton, Qt::MiddleButton, {});
        mouse(QEvent::MouseButtonRelease, at + QPoint(30, 10), Qt::MiddleButton, Qt::NoButton, {});
        QCOMPARE(canvas->viewport().pan(), pan + QPointF(30, 10));
        QCOMPARE(canvas->viewport().zoom(), zoom);
        mouse(QEvent::MouseButtonPress, at, Qt::MiddleButton, Qt::MiddleButton, Qt::ControlModifier);
        mouse(QEvent::MouseMove, at - QPoint(0, 100), Qt::NoButton, Qt::MiddleButton, Qt::ControlModifier);
        QVERIFY(std::abs(canvas->viewport().zoom() - zoom * 2) < 1e-9);
        mouse(QEvent::MouseButtonRelease, at - QPoint(0, 100), Qt::MiddleButton, Qt::NoButton, Qt::ControlModifier);
        mouse(QEvent::MouseMove, at + QPoint(0, 100), Qt::NoButton, Qt::NoButton, {});
        QVERIFY(std::abs(canvas->viewport().zoom() - zoom * 2) < 1e-9); // Done once let go.

        // Home frames the canvas; numpad 2 is 200%, Ctrl+numpad 4 is 25%; numpad + and − step.
        QTest::keyClick(canvas, Qt::Key_Home);
        QVERIFY(canvas->viewport().followsFit());
        QTest::keyClick(canvas, Qt::Key_2, Qt::KeypadModifier);
        QCOMPARE(canvas->viewport().zoom(), 2.0);
        QTest::keyClick(canvas, Qt::Key_4, Qt::KeypadModifier | Qt::ControlModifier);
        QCOMPARE(canvas->viewport().zoom(), 0.25);
        QTest::keyClick(canvas, Qt::Key_Plus, Qt::KeypadModifier);
        QCOMPARE(canvas->viewport().zoom(), 1.0 / 3.0);
        QTest::keyClick(canvas, Qt::Key_Minus, Qt::KeypadModifier);
        QCOMPARE(canvas->viewport().zoom(), 0.25);
        // The top row's digits still set opacity.
        const QUuid id = addPixels(session(), "Box", QRectF(100, 100, 50, 40), Qt::red);
        QTest::keyClick(canvas, Qt::Key_5);
        QCOMPARE(session().document()->layer(id)->opacity, 0.5);

        // Numpad . frames the selection, else the active layer.
        QPainterPath box;
        box.addRect(QRectF(20, 30, 40, 20));
        session().setSelection(Selection{box}, QStringLiteral("Select"));
        QTest::keyClick(canvas, Qt::Key_Period, Qt::KeypadModifier);
        QRectF shown = canvas->viewport().visibleDocumentRect(QSizeF(400, 300));
        QVERIFY2(std::abs(shown.center().x() - 40) < 0.5 && std::abs(shown.center().y() - 40) < 0.5,
                 qPrintable(QStringLiteral("%1, %2").arg(shown.center().x()).arg(shown.center().y())));
        QVERIFY(shown.contains(QRectF(20, 30, 40, 20)) && shown.width() < 200);
        session().deselect();
        window_->findChild<QAction*>("zoomToSelection")->trigger();
        shown = canvas->viewport().visibleDocumentRect(QSizeF(400, 300));
        QVERIFY(std::abs(shown.center().x() - 125) < 0.5 && std::abs(shown.center().y() - 120) < 0.5);

        // Back to Standard: Home does nothing on the canvas and the wheel scrolls again.
        Navigation::setPreset(NavigationPreset::Standard);
        zoom = canvas->viewport().zoom();
        QTest::keyClick(canvas, Qt::Key_Home);
        QVERIFY(!canvas->viewport().followsFit());
        wheel(at, 1, {});
        QCOMPARE(canvas->viewport().zoom(), zoom);
    }

    void moveBarValuesAndAlign() {
        const QUuid id = addPixels(session(), "Red", QRectF(50, 50, 100, 80), Qt::red);
        QTest::keyClick(window_.get(), Qt::Key_V);
        auto* bar = window_->toolHeader();
        QLineEdit* w = nullptr;
        QLineEdit* h = nullptr;
        for (QLineEdit* field : bar->findChildren<QLineEdit*>()) {
            if (field->accessibleName() == QLatin1String("W")) w = field;
            if (field->accessibleName() == QLatin1String("H")) h = field;
        }
        QVERIFY(w && h && w->isVisible());
        QCOMPARE(w->text(), QString("100"));
        QCOMPARE(h->text(), QString("80"));
        // Width with the ratio locked: the height follows; applied when the field lets go.
        w->setFocus();
        w->selectAll();
        QTest::keyClicks(w, "200");
        QCOMPARE(session().transformEdit()->draft.size, QSizeF(200, 160));
        QTest::keyClick(w, Qt::Key_Return);
        QCOMPARE(session().history().undoLabel(), QString("Transform Layer"));
        QCOMPARE(session().document()->layer(id)->transform.size, QSizeF(200, 160));
        QCOMPARE(h->text(), QString("160"));
        shoot(window_.get(), "move-bar");
        // Align, from its popup: one layer lines up with the canvas.
        QPushButton* align = nullptr;
        for (QPushButton* button : bar->findChildren<QPushButton*>())
            if (button->text() == QLatin1String("Align")) align = button;
        QVERIFY(align && align->isEnabled());
        align->click();
        auto* popup = bar->findChild<QFrame*>(QStringLiteral("AlignPopup"));
        QVERIFY(popup && popup->isVisible());
        shoot(popup, "align-popup");
        QToolButton* left = nullptr;
        for (QToolButton* button : popup->findChildren<QToolButton*>())
            if (button->accessibleName() == QLatin1String("Align Left Edges")) left = button;
        QVERIFY(left && left->isEnabled());
        left->click();
        QCOMPARE(session().history().undoLabel(), QString("Align Left Edges"));
        QCOMPARE(session().document()->layer(id)->transform.origin.x(), 0.0);
        popup->close();
    }

    void ctrlDragDistortsUntilApplied() {
        const QUuid id = addPixels(session(), "Red", QRectF(100, 100, 200, 100), Qt::red);
        QTest::keyClick(window_.get(), Qt::Key_V);
        CanvasView* canvas = window_->canvas();
        canvas->fit(true);
        const auto at = [&](double x, double y) { return canvas->viewPoint(QPointF(x, y)).toPoint(); };
        // Ctrl on the top-right handle: that corner alone moves.
        QTest::mousePress(canvas, Qt::LeftButton, Qt::ControlModifier, at(300, 100));
        QTest::mouseMove(canvas, at(330, 80));
        QTest::mouseMove(canvas, at(350, 60));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::ControlModifier, at(350, 60));
        QVERIFY(session().transformEdit() && session().transformEdit()->corners);
        const QPointF moved = (*session().transformEdit()->corners)[1];
        QVERIFY2(std::abs(moved.x() - 350) <= 1 && std::abs(moved.y() - 60) <= 1, qPrintable(QString::number(moved.x())));
        QCOMPARE((*session().transformEdit()->corners)[0], QPointF(100, 100));
        // It waits: Apply shows in the bar, and the numbers are off.
        QPushButton* apply = nullptr;
        for (QPushButton* button : window_->toolHeader()->findChildren<QPushButton*>())
            if (button->text() == QLatin1String("Apply")) apply = button;
        QVERIFY(apply && apply->isVisible());
        // Handles go on distorting without Ctrl: the bottom edge moves both its corners.
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(200, 200));
        QTest::mouseMove(canvas, at(200, 220));
        QTest::mouseMove(canvas, at(200, 240));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(200, 240));
        QVERIFY(std::abs((*session().transformEdit()->corners)[2].y() - 240) <= 1);
        shoot(window_.get(), "distort");
        QTest::keyClick(canvas, Qt::Key_Return);
        QVERIFY(!session().transformEdit());
        QCOMPARE(session().history().undoLabel(), QString("Distort"));
        QVERIFY(!apply->isVisible());
        QCOMPARE(session().document()->layer(id)->transform.rotation, 0.0);
    }

    void distancesShowWhileMovingAndWithCtrl() {
        addPixels(session(), "Red", QRectF(100, 100, 100, 100), Qt::red);
        QTest::keyClick(window_.get(), Qt::Key_V);
        CanvasView* canvas = window_->canvas();
        canvas->fit(true);
        const auto at = [&](double x, double y) { return canvas->viewPoint(QPointF(x, y)).toPoint(); };
        // Off by default; View › Show › Distances turns it on and remembers it.
        QAction* option = nullptr;
        for (QAction* action : window_->findChildren<QAction*>())
            if (action->text().remove('&') == QLatin1String("Distances")) option = action;
        QVERIFY(option && option->isCheckable() && !option->isChecked());
        option->trigger();
        QVERIFY(session().viewOption(EditorSession::ViewOption::Distances));
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(150, 150));
        QTest::mouseMove(canvas, at(160, 150));
        QTest::mouseMove(canvas, at(173, 150));
        QCOMPARE(session().distanceLines().size(), 4);
        shoot(window_.get(), "distances");
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(173, 150));
        QVERIFY(session().distanceLines().isEmpty());
        // Ctrl over the canvas measures from the layer to the canvas edges.
        const QPoint empty = at(20, 20);
        QMouseEvent move(QEvent::MouseMove, empty, canvas->mapToGlobal(empty), Qt::NoButton, Qt::NoButton, Qt::ControlModifier);
        QApplication::sendEvent(canvas, &move);
        QCOMPARE(session().distanceLines().size(), 4);
        QTest::keyRelease(canvas, Qt::Key_Control);
        QVERIFY(session().distanceLines().isEmpty());
    }

    void ctrlHHidesControlsOrExtras() {
        addPixels(session(), "Red", QRectF(100, 100, 100, 100), Qt::red);
        QTest::keyClick(window_.get(), Qt::Key_V);
        CanvasView* canvas = window_->canvas();
        canvas->fit(true);
        QCOMPARE(canvas->transformHandles().size(), 8);
        QCheckBox* showControls = nullptr;
        for (QCheckBox* box : window_->toolHeader()->findChildren<QCheckBox*>())
            if (box->text() == QLatin1String("Show Controls")) showControls = box;
        QVERIFY(showControls && showControls->isChecked());
        // With the Move tool, Ctrl+H hides the box; a drag anywhere still moves the layer.
        QTest::keyClick(window_.get(), Qt::Key_H, Qt::ControlModifier);
        QVERIFY(canvas->transformHandles().isEmpty());
        QVERIFY(!showControls->isChecked());
        QVERIFY(!QSettings().value("view/transformControls").toBool());
        const auto at = [&](double x, double y) { return canvas->viewPoint(QPointF(x, y)).toPoint(); };
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(150, 150));
        QTest::mouseMove(canvas, at(160, 150));
        QTest::mouseMove(canvas, at(170, 150));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(170, 150));
        QCOMPARE(session().activeLayer()->transform.origin, QPointF(120, 100));
        showControls->click();
        QCOMPARE(canvas->transformHandles().size(), 8);
        // Elsewhere it's Show Extras: the selection's edges and the guides go and come back together.
        session().addGuide(Qt::Vertical, 50);
        QTest::keyClick(window_.get(), Qt::Key_M);
        session().selectAll();
        QTest::keyClick(window_.get(), Qt::Key_H, Qt::ControlModifier);
        QVERIFY(!session().showsSelectionEdges());
        QVERIFY(!session().guidesShown());
        QVERIFY(session().viewOption(EditorSession::ViewOption::Guides));
        QTest::keyClick(window_.get(), Qt::Key_H, Qt::ControlModifier);
        QVERIFY(session().showsSelectionEdges() && session().guidesShown());
        QTest::keyClick(window_.get(), Qt::Key_V);
        QCOMPARE(canvas->transformHandles().size(), 8);
    }

    void projectTabLayoutOverflows() {
        const QUuid a = QUuid::createUuid(), b = QUuid::createUuid(), c = QUuid::createUuid();
        const QHash<QUuid, double> widths{{a, 100}, {b, 100}, {c, 100}};
        const auto pill = [](int) { return 80.0; };
        // Everything fits: no pill.
        ProjectTabOverflow all = projectTabOverflow({a, b, c}, widths, c, 400, pill, 6);
        QCOMPARE(all.visible.size(), 3);
        QVERIFY(!all.pill);
        QCOMPARE(all.visible[2].x, 212.0);
        // Too narrow: the oldest go behind the pill.
        ProjectTabOverflow narrow = projectTabOverflow({a, b, c}, widths, c, 300, pill, 6);
        QCOMPARE(narrow.hidden, (QList<QUuid>{a}));
        QCOMPARE(narrow.visible[0].x, 86.0);
        // The selected one is never hidden: it takes the first slot.
        ProjectTabOverflow selected = projectTabOverflow({a, b, c}, widths, a, 300, pill, 6);
        QCOMPARE(selected.visible[0].id, a);
        QCOMPARE(selected.hidden, (QList<QUuid>{b}));
        QCOMPARE(projectTabOverflowLabel(1), QString("1 more tab"));
        QCOMPARE(projectTabOverflowLabel(3), QString("3 more tabs"));
    }

    void projectsOpenInTabs() {
        ProjectTabStrip* strip = window_->projectTabs();
        QVERIFY(strip && strip->isVisible());
        QCOMPARE(strip->tabs().size(), 1);
        QCOMPARE(strip->tabs()[0].title, QString("Untitled"));
        EditorSession* first = window_->session();
        addPixels(*first, "Red", QRectF(10, 10, 50, 50), Qt::red);
        QVERIFY(strip->tabs()[0].modified);
        // New Canvas opens a tab of its own, beside the one with work in it.
        QTest::keyClick(window_.get(), Qt::Key_N, Qt::ControlModifier);
        QCOMPARE(window_->projectCount(), 2);
        EditorSession* second = window_->session();
        QVERIFY(second != first && !second->document());
        QCOMPARE(strip->tabs()[1].title, QString("Untitled 2"));
        QVERIFY(!strip->tabs()[1].modified);
        second->newDocument(200, 100, 72, QColor(Qt::white));
        QTest::qWait(20);
        shoot(window_.get(), "tabs");
        // Clicking a tab shows its project; the menus act on it.
        const QRectF firstTab = *strip->tabRect(strip->tabs()[0].id);
        QTest::mouseClick(strip, Qt::LeftButton, {}, firstTab.center().toPoint());
        QCOMPARE(window_->session(), first);
        QCOMPARE(window_->session()->document()->width, 400);
        QTest::keyClick(window_.get(), Qt::Key_Tab, Qt::ControlModifier);
        QCOMPARE(window_->session(), second);
        // Dragging the second tab to the left puts it first.
        const QUuid secondID = strip->tabs()[1].id;
        const QPoint grab = strip->tabRect(secondID)->center().toPoint();
        QTest::mousePress(strip, Qt::LeftButton, {}, grab);
        QTest::mouseMove(strip, grab - QPoint(20, 0));
        QTest::mouseMove(strip, grab - QPoint(150, 0));
        QTest::mouseRelease(strip, Qt::LeftButton, {}, grab - QPoint(150, 0));
        QCOMPARE(strip->tabs()[0].id, secondID);
        QCOMPARE(window_->session(), second);
        // Closing a tab with nothing unsaved needs no question; the next one shows.
        second->close();
        QVERIFY(window_->closeProjectTab(secondID));
        QCOMPARE(window_->projectCount(), 1);
        QCOMPARE(window_->session(), first);
        // An image dropped on the strip beside the tabs opens in a new project named after it.
        {
            QTemporaryDir folder;
            QImage picture(30, 20, QImage::Format_ARGB32);
            picture.fill(Qt::blue);
            const QString path = folder.filePath("Sky.png");
            QVERIFY(picture.save(path));
            const int before = window_->projectCount();
            window_->dropPaths({path}, strip->mapTo(window_.get(), QPoint(int(strip->layout().contentWidth()) + 40, strip->height() / 2)));
            QCOMPARE(window_->projectCount(), before + 1);
            QCOMPARE(strip->tabs().last().title, QString("Sky"));
            QCOMPARE(window_->session()->document()->width, 30);
        }
        // Many tabs: the oldest go behind "N more tabs"; the one showing stays in view.
        for (int i = 0; i < 12; ++i) QTest::keyClick(window_.get(), Qt::Key_N, Qt::ControlModifier);
        QCOMPARE(window_->projectCount(), 14);
        QVERIFY(strip->overflowRect());
        QVERIFY(strip->tabRect(strip->tabs().last().id));
        QVERIFY(!strip->tabRect(strip->tabs().first().id));
        shoot(window_.get(), "tabs-overflow");
        // The only blank tab has no close button.
        window_->session()->close();
        while (window_->projectCount() > 1) {
            window_->session()->close(); // Nothing to ask about.
            QVERIFY(window_->closeProjectTab(window_->projectTabs()->tabs().last().id));
        }
        first->close();
        QCOMPARE(window_->projectCount(), 1);
        QVERIFY(!window_->session()->document());
        QVERIFY(!strip->tabs()[0].closable);
        QVERIFY(!strip->closeRect(strip->tabs()[0].id));
        session().newDocument(400, 300, 72, QColor(Qt::white)); // As init() left it, for cleanup().
    }

    void smartObjectsOpenInATabAndSaveBack() {
        EditorSession* parent = window_->session();
        const QUuid red = addPixels(*parent, "Red", QRectF(20, 20, 60, 40), Qt::red);
        const QUuid blue = addPixels(*parent, "Blue", QRectF(50, 40, 80, 60), Qt::blue);
        parent->selectLayers({red, blue}, blue);
        QTest::qWait(20);
        auto* convert = window_->findChild<QAction*>(QStringLiteral("smart.convert"));
        QVERIFY(convert && convert->isEnabled());
        convert->trigger();
        const Layer* smart = parent->activeLayer();
        QVERIFY(smart && smart->isSmartObject());
        const QUuid smartID = smart->id;
        QCOMPARE(parent->document()->layers.size(), 2);
        QTest::qWait(20);
        shoot(window_.get(), "smart-object");
        // Edit Contents: a tab of its own, right after the project, named after the layer.
        auto* editContents = window_->findChild<QAction*>(QStringLiteral("smart.edit"));
        QVERIFY(editContents && editContents->isEnabled());
        editContents->trigger();
        QCOMPARE(window_->projectCount(), 2);
        EditorSession* contents = window_->session();
        QVERIFY(contents != parent);
        QCOMPARE(window_->smartObjectParent(contents), parent);
        ProjectTabStrip* strip = window_->projectTabs();
        QCOMPARE(strip->tabs()[1].title, QString("Blue"));
        QVERIFY(!strip->tabs()[1].modified);
        QCOMPARE(contents->document()->layers.size(), 2);
        QCOMPARE(contents->document()->width, 110);
        // Opening it again shows the same tab.
        window_->selectProject(strip->tabs()[0].id);
        window_->editSmartObject(smartID);
        QCOMPARE(window_->session(), contents);
        QCOMPARE(window_->projectCount(), 2);
        // An edit inside, saved with Ctrl+S, goes back into the layer as one step there.
        addPixels(*contents, "Green", QRectF(0, 0, 10, 10), Qt::green);
        QVERIFY(strip->tabs()[1].modified);
        QTest::keyClick(window_.get(), Qt::Key_S, Qt::ControlModifier);
        QVERIFY(!contents->isModified());
        QCOMPARE(parent->document()->layer(smartID)->smart->layers.size(), 3);
        QCOMPARE(parent->history().undoLabel(), QString("Edit Smart Object"));
        QCOMPARE(QColor(parent->document()->layer(smartID)->image.pixel(2, 2)), QColor(Qt::green));
        // Closing the project closes the contents' tab first.
        const QUuid parentTab = strip->tabs()[0].id;
        parent->close();
        QVERIFY(window_->closeProjectTab(parentTab));
        QCOMPARE(window_->projectCount(), 1);
        QVERIFY(!window_->session()->document());
        session().newDocument(400, 300, 72, QColor(Qt::white)); // As init() left it, for cleanup().
    }

    void placeEmbeddedBringsAFileInAsASmartObject() {
        QTemporaryDir folder;
        QImage picture(80, 60, QImage::Format_ARGB32);
        picture.fill(Qt::magenta);
        const QString path = folder.filePath("Logo.png");
        QVERIFY(picture.save(path));
        QCOMPARE(window_->placeEmbeddedFile(path), QString());
        const Layer* placed = window_->session()->activeLayer();
        QVERIFY(placed->isSmartObject());
        QCOMPARE(placed->name, QString("Logo"));
        QCOMPARE(placed->transform.size, QSizeF(80, 60));
        // Painting on it is explained, not done.
        QVERIFY(!window_->session()->canPaint());
        auto* rasterize = window_->findChild<QAction*>(QStringLiteral("smart.rasterize"));
        QTest::qWait(20);
        QVERIFY(rasterize && rasterize->isEnabled());
        rasterize->trigger();
        QVERIFY(!window_->session()->activeLayer()->smart);
        QVERIFY(window_->session()->canPaint());
    }

    void toolOptionsCarryAcrossProjects() {
        // Auto Select is the person's, like View's options: a new project starts with it as last set.
        auto* autoSelect = window_->findChild<QCheckBox*>();
        for (auto* box : window_->findChildren<QCheckBox*>())
            if (box->text() == QStringLiteral("Auto Select")) autoSelect = box;
        QVERIFY(autoSelect && autoSelect->text() == QStringLiteral("Auto Select"));
        EditorSession* first = window_->session();
        autoSelect->setChecked(!first->transformAutoSelect);
        const bool chosen = first->transformAutoSelect;
        QTest::keyClick(window_.get(), Qt::Key_N, Qt::ControlModifier);
        EditorSession* second = window_->session();
        QVERIFY(second != first);
        QCOMPARE(second->transformAutoSelect, chosen);
        QVERIFY(window_->closeProjectTab(window_->projectTabs()->tabs()[1].id));
        first->transformAutoSelect = false;
        QSettings().setValue(QStringLiteral("view/autoSelect"), false);
    }

    void layersDraggedOntoAnotherProjectsTab() {
        ProjectTabStrip* strip = window_->projectTabs();
        EditorSession* first = window_->session();
        addPixels(*first, "Red", QRectF(10, 10, 50, 50), Qt::red);
        QTest::keyClick(window_.get(), Qt::Key_N, Qt::ControlModifier);
        EditorSession* second = window_->session();
        second->newDocument(200, 100, 72, QColor(Qt::white));
        const QUuid secondID = strip->tabs()[1].id;
        QTest::mouseClick(strip, Qt::LeftButton, {}, strip->tabRect(strip->tabs()[0].id)->center().toPoint());
        QCOMPARE(window_->session(), first);
        QTest::qWait(10);
        auto* list = window_->layersPanel()->findChild<LayerListView*>();
        auto* model = static_cast<LayerListModel*>(list->model());
        QCOMPARE(model->layerAt(0)->name, QString("Red"));
        const QRect row = list->visualRect(model->index(0));
        const QPoint from(row.right() - 30, row.center().y());
        const QPoint onto = list->viewport()->mapFromGlobal(strip->mapToGlobal(strip->tabRect(secondID)->center().toPoint()));
        QTest::mousePress(list->viewport(), Qt::LeftButton, {}, from);
        QTest::mouseMove(list->viewport(), from + QPoint(0, 12));
        QTest::mouseMove(list->viewport(), onto);
        QTest::mouseRelease(list->viewport(), Qt::LeftButton, {}, onto);
        QCOMPARE(window_->session(), second);
        QCOMPARE(second->document()->layers.size(), 2);
        QCOMPARE(second->document()->layers.last().name, QString("Red"));
        QCOMPARE(second->history().undoLabel(), QString("Copy Layers from Project"));
        // Centered on the canvas there.
        QCOMPARE(second->document()->layers.last().transform.origin, QPointF(75, 25));
        QCOMPARE(first->document()->layers.size(), 2);
        // Onto the strip past the tabs: a new project the size of the layer.
        QTest::mouseClick(strip, Qt::LeftButton, {}, strip->tabRect(strip->tabs()[0].id)->center().toPoint());
        QCOMPARE(window_->session(), first);
        QTest::qWait(10);
        const QPoint empty(strip->width() - 4, strip->height() / 2);
        QVERIFY(!strip->tabAt(empty));
        const QPoint past = list->viewport()->mapFromGlobal(strip->mapToGlobal(empty));
        QTest::mousePress(list->viewport(), Qt::LeftButton, {}, from);
        QTest::mouseMove(list->viewport(), from + QPoint(0, 12));
        QTest::mouseMove(list->viewport(), past);
        QTest::mouseRelease(list->viewport(), Qt::LeftButton, {}, past);
        QCOMPARE(strip->tabs().size(), 3);
        EditorSession* third = window_->session();
        QVERIFY(third != first && third != second);
        QVERIFY(third->document());
        QCOMPARE(third->document()->width, 50);
        QCOMPARE(third->document()->height, 50);
        QCOMPARE(third->document()->layers.size(), 1);
        QCOMPARE(third->document()->layers.first().transform.origin, QPointF(0, 0));
        third->close();
        QVERIFY(window_->closeProjectTab(strip->tabs()[2].id));
        second->close();
        QVERIFY(window_->closeProjectTab(secondID));
        QCOMPARE(window_->session(), first);
    }

    void adjustmentPanelsPreviewAndApply() {
        const QUuid id = addPixels(session(), "Photo", QRectF(40, 30, 320, 240), QColor(90, 140, 200));
        window_->canvas()->fit(true);
        // Ctrl+L opens Levels beside the canvas, not blocking it.
        QTest::keyClick(window_.get(), Qt::Key_L, Qt::ControlModifier);
        AdjustmentPanel* panel = window_->adjustmentPanel();
        QVERIFY(panel);
        QCOMPARE(panel->kind(), AdjustmentKind::Levels);
        QVERIFY(!panel->isModal());
        auto* white = panel->findChild<QLineEdit*>(QStringLiteral("levelsInputwhite"));
        QVERIFY(white);
        white->setText(QStringLiteral("200"));
        emit white->editingFinished();
        QCOMPARE(session().adjustmentEdit()->settings.levels.ranges[0].white, 200.0);
        QTest::qWait(30);
        shoot(window_.get(), "levels-window");
        shoot(panel, "levels-panel");
        // The Black eyedropper samples the layer under a click on the canvas.
        QPushButton* black = nullptr;
        for (auto* button : panel->findChildren<QPushButton*>(QStringLiteral("LevelsSample")))
            if (button->text() == QStringLiteral("Black")) black = button;
        QVERIFY(black);
        black->click();
        QVERIFY(session().adjustmentEdit()->levelsSample.has_value());
        const QPoint onLayer = window_->canvas()->viewPoint(QPointF(100, 100)).toPoint();
        QTest::mouseClick(window_->canvas(), Qt::LeftButton, {}, onLayer);
        QCOMPARE(qRound(session().adjustmentEdit()->settings.levels.ranges[3].black), 200);
        panel->findChild<QPushButton*>(QStringLiteral("PrimaryButton"))->click();
        QTest::qWait(10);
        QVERIFY(!window_->adjustmentPanel());
        QCOMPARE(session().history().undoLabel(), QString("Levels"));
        session().undo();

        // Each of the others opens its panel; Cancel leaves the layer as it was.
        const QImage before = session().document()->layer(id)->image;
        for (AdjustmentKind kind : {AdjustmentKind::Curves, AdjustmentKind::HueSaturation, AdjustmentKind::BlackWhite, AdjustmentKind::ColorBalance,
                                    AdjustmentKind::Exposure, AdjustmentKind::GradientMap, AdjustmentKind::Grain}) {
            window_->beginAdjustment(kind);
            AdjustmentPanel* open = window_->adjustmentPanel();
            QVERIFY(open);
            QCOMPARE(open->kind(), kind);
            const QString name = adjustmentName(kind).toLower().remove(QLatin1Char(' ')).remove(QLatin1Char('&')).remove(QLatin1Char('/'));
            QTest::qWait(10);
            shoot(open, name + "-panel");
            open->reject();
            QTest::qWait(10);
            QVERIFY(!window_->adjustmentPanel());
        }
        QCOMPARE(session().document()->layer(id)->image, before);

        // Hue/Saturation: a slider drives the preview, Colorize switches the ranges off.
        window_->beginAdjustment(AdjustmentKind::HueSaturation);
        panel = window_->adjustmentPanel();
        AdjustmentSlider* hue = nullptr;
        for (auto* slider : panel->findChildren<AdjustmentSlider*>())
            if (slider->accessibleName() == QStringLiteral("Hue")) hue = slider;
        QVERIFY(hue);
        hue->field()->setText(QStringLiteral("90"));
        emit hue->field()->editingFinished();
        QCOMPARE(session().adjustmentEdit()->settings.hueSaturation.current().hue, 90.0);
        QVERIFY(!session().adjustmentEdit()->shown.isNull());
        auto* range = panel->findChild<QComboBox*>(QStringLiteral("HueRange"));
        range->setCurrentIndex(int(ColorRange::Blues));
        QTest::qWait(10);
        QVERIFY(panel->findChild<SpectrumEditor*>()->isVisible());
        shoot(panel, "huesaturation-blues-panel");
        panel->findChild<QCheckBox*>(QStringLiteral("HueColorize"))->setChecked(true);
        QVERIFY(session().adjustmentEdit()->settings.hueSaturation.colorize);
        QVERIFY(!range->isEnabled());
        panel->accept();
        QCOMPARE(session().history().undoLabel(), QString("Hue/Saturation"));

        // Curves: a click on the graph adds a point and bends the curve.
        window_->beginAdjustment(AdjustmentKind::Curves);
        panel = window_->adjustmentPanel();
        auto* graph = panel->findChild<CurvesGraph*>();
        QTest::mouseClick(graph, Qt::LeftButton, {}, QPoint(graph->width() / 4, graph->height() / 4));
        QCOMPARE(session().adjustmentEdit()->settings.curves.channels[0].size(), 3);
        QTest::qWait(10);
        shoot(panel, "curves-point-panel");
        panel->accept();
        QCOMPARE(session().history().undoLabel(), QString("Curves"));
    }

    void adjustmentLayersFromTheLayerMenu() {
        addPixels(session(), "Photo", QRectF(40, 30, 320, 240), QColor(90, 140, 200));
        QMenu* menu = window_->adjustmentMenu();
        QVERIFY(menu && menu->menuAction()->isEnabled());
        QAction* hue = nullptr;
        for (QAction* action : menu->actions())
            if (action->text().startsWith(QStringLiteral("Hue/Saturation"))) hue = action;
        QVERIFY(hue);
        hue->trigger();
        AdjustmentPanel* panel = window_->adjustmentPanel();
        QVERIFY(panel);
        QVERIFY(session().adjustmentEdit()->layerEdit);
        QVERIFY(!panel->findChild<QCheckBox*>(QStringLiteral("HueColorize"))->isChecked());
        panel->findChild<QCheckBox*>(QStringLiteral("HueColorize"))->setChecked(true);
        QTest::qWait(20);
        shoot(window_.get(), "adjustment-layer-editing");
        panel->accept();
        QTest::qWait(10);
        QCOMPARE(session().history().undoLabel(), QString("Edit Hue/Saturation Adjustment"));
        QVERIFY(session().activeLayer()->hasAdjustment());
        QVERIFY(session().layerAdjustment(session().activeLayer()->id)->hueSaturation.colorize);
        // The canvas shows it: colorized, the blue is gone toward the warm default.
        const QImage flat = flattenDocument(session().displayDocument());
        const QColor shown = flat.pixelColor(200, 150);
        QVERIFY(shown.red() >= shown.blue());
        shoot(window_->layersPanel(), "adjustment-layer-row");
        // Invert has nothing to set: it's added without a panel.
        for (QAction* action : menu->actions())
            if (action->text() == QStringLiteral("Invert")) action->trigger();
        QVERIFY(!window_->adjustmentPanel() || !window_->adjustmentPanel()->isVisible());
        QCOMPARE(session().history().undoLabel(), QString("New Invert Adjustment"));
    }

    void filterMenuPreviewsAppliesAndRepeats() {
        const QUuid id = addPixels(session(), "Photo", QRectF(40, 30, 320, 240), QColor(90, 140, 200));
        window_->canvas()->fit(true);
        QMenu* filterMenu = nullptr;
        for (QAction* action : window_->menuBar()->actions())
            if (action->text().remove(QLatin1Char('&')) == QStringLiteral("Filter")) filterMenu = action->menu();
        QVERIFY(filterMenu);
        QAction* last = window_->findChild<QAction*>(QStringLiteral("filter.last"));
        QVERIFY(last);
        QVERIFY(!last->isEnabled());
        QAction* blur = window_->findChild<QAction*>(QStringLiteral("filter.Gaussian Blur"));
        QVERIFY(blur && blur->isEnabled());
        blur->trigger();
        AdjustmentPanel* panel = window_->adjustmentPanel();
        QVERIFY(panel);
        QCOMPARE(panel->kind(), AdjustmentKind::GaussianBlur);
        AdjustmentSlider* radius = nullptr;
        for (auto* slider : panel->findChildren<AdjustmentSlider*>())
            if (slider->accessibleName() == QStringLiteral("Radius")) radius = slider;
        QVERIFY(radius);
        radius->field()->setText(QStringLiteral("12"));
        emit radius->field()->editingFinished();
        QCOMPARE(session().adjustmentEdit()->settings.filter.radius, 12.0);
        QVERIFY(!session().adjustmentEdit()->shown.isNull());
        QTest::qWait(20);
        shoot(window_.get(), "gaussian-blur-window");
        shoot(panel, "gaussianblur-panel");
        panel->accept();
        QTest::qWait(10);
        QCOMPARE(session().history().undoLabel(), QString("Gaussian Blur"));
        QVERIFY(session().document()->layer(id)->image.width() > 320);
        QVERIFY(last->isEnabled());
        QCOMPARE(last->text().remove(QLatin1Char('&')), QStringLiteral("Last Filter: Gaussian Blur"));
        // Each of the others opens its panel.
        for (AdjustmentKind kind : {AdjustmentKind::MotionBlur, AdjustmentKind::Sharpen, AdjustmentKind::ReduceNoise, AdjustmentKind::AddNoise,
                                    AdjustmentKind::Vignette, AdjustmentKind::BloomGlow, AdjustmentKind::LensEffects, AdjustmentKind::TonalContrast, AdjustmentKind::Dither,
                                    AdjustmentKind::Scanlines, AdjustmentKind::LensCorrection}) {
            window_->beginAdjustment(kind);
            AdjustmentPanel* open = window_->adjustmentPanel();
            QVERIFY(open);
            QCOMPARE(open->kind(), kind);
            const QString name = adjustmentName(kind).toLower().remove(QLatin1Char(' ')).remove(QLatin1Char('/'));
            QTest::qWait(10);
            shoot(open, name + "-panel");
            if (kind == AdjustmentKind::Dither) {
                // Halftone shows its cell and angle, not Tones or Diffusion.
                auto* style = open->findChild<QComboBox*>(QStringLiteral("DitherStyle"));
                QVERIFY(style);
                style->setCurrentIndex(style->findData(int(DitherStyle::Dots)));
                emit style->activated(style->currentIndex());
                QCOMPARE(session().adjustmentEdit()->settings.filter.dither.style, DitherStyle::Dots);
                QTest::qWait(20);
                shoot(window_.get(), "dither-window");
                shoot(open, "dither-halftone-panel");
            }
            if (kind == AdjustmentKind::LensEffects) {
                // Each effect shows its own controls: Starburst its points, Bokeh its shape.
                auto* effect = open->findChild<QComboBox*>(QStringLiteral("LensEffect"));
                QVERIFY(effect);
                auto* points = open->findChild<SegmentedControl*>(QStringLiteral("StarPoints"));
                auto* shape = open->findChild<QComboBox*>(QStringLiteral("BokehShape"));
                QVERIFY(points && shape);
                QVERIFY(!points->isVisible() && !shape->isVisible());
                effect->setCurrentIndex(int(LensEffect::Starburst));
                emit effect->activated(effect->currentIndex());
                QCOMPARE(session().adjustmentEdit()->settings.filter.lens.effect, LensEffect::Starburst);
                QVERIFY(points->isVisible() && !shape->isVisible());
                emit points->picked(2);
                QCOMPARE(session().adjustmentEdit()->settings.filter.lens.starPoints, 8);
                QTest::qWait(20);
                shoot(window_.get(), "starburst-window");
                shoot(open, "lenseffects-starburst-panel");
                effect->setCurrentIndex(int(LensEffect::Bokeh));
                emit effect->activated(effect->currentIndex());
                QVERIFY(!points->isVisible() && shape->isVisible());
                shoot(open, "lenseffects-bokeh-panel");
            }
            open->reject();
            QTest::qWait(10);
        }
        // Ctrl+Alt+F: the last one again, no panel.
        QTest::keyClick(window_.get(), Qt::Key_F, Qt::ControlModifier | Qt::AltModifier);
        QVERIFY(!window_->adjustmentPanel() || !window_->adjustmentPanel()->isVisible());
        QCOMPARE(session().history().undoLabel(), QString("Gaussian Blur"));
        // Filter layers sit in New Adjustment Layer, after the Image menu's.
        bool listed = false;
        for (QAction* action : window_->adjustmentMenu()->actions()) listed |= action->text() == QStringLiteral("Vignette…");
        QVERIFY(listed);
    }

    void rimAndVolumetricLight() {
        // A cut-out figure on its own layer: Rim Light finds it by its transparency.
        const QUuid backdrop = addPixels(session(), "Backdrop", QRectF(0, 0, 400, 300), QColor(25, 30, 45));
        Q_UNUSED(backdrop);
        const QUuid id = addPixels(session(), "Figure", QRectF(0, 0, 400, 300), QColor(0, 0, 0, 0));
        session().edit("Figure", [&](Document& doc) {
            QImage& image = doc.layer(id)->image;
            image.fill(Qt::transparent);
            QPainter painter(&image);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(150, 120, 100));
            painter.drawEllipse(QPointF(200, 100), 40, 50);
            painter.drawRoundedRect(QRectF(130, 160, 140, 200), 50, 50);
        });
        window_->canvas()->fit(true);
        window_->beginAdjustment(AdjustmentKind::RimLight);
        AdjustmentPanel* panel = window_->adjustmentPanel();
        QVERIFY(panel);
        QVERIFY(!panel->findChild<QLabel*>(QStringLiteral("FilterFailure"))->isVisible());
        auto* add = panel->findChild<QPushButton*>(QStringLiteral("AddRimLight"));
        QVERIFY(add && add->isVisible());
        QVERIFY(!panel->findChild<QWidget*>(QStringLiteral("RimLight2"))->isVisible());
        add->click();
        QCOMPARE(session().adjustmentEdit()->settings.filter.rimLight.lights.size(), size_t(2));
        QVERIFY(panel->findChild<QWidget*>(QStringLiteral("RimLight2"))->isVisible());
        QTest::qWait(20);
        shoot(window_.get(), "rim-light-window");
        shoot(panel, "rimlight-panel");
        panel->accept();
        QTest::qWait(10);
        QCOMPARE(session().history().undoLabel(), QString("Rim Light"));
        // Volumetric Light on the backdrop: it opens on the brightest area, and a click moves the light.
        session().setActiveLayer(backdrop);
        window_->beginAdjustment(AdjustmentKind::VolumetricLight);
        panel = window_->adjustmentPanel();
        QVERIFY(panel);
        QVERIFY(session().adjustmentEdit()->settings.filter.volumetric.center);
        QTest::mouseClick(window_->canvas(), Qt::LeftButton, {}, window_->canvas()->viewPoint(QPointF(320, 60)).toPoint());
        const QPointF moved = *session().adjustmentEdit()->settings.filter.volumetric.center;
        QVERIFY(std::abs(moved.x() - 320) < 2 && std::abs(moved.y() - 60) < 2);
        QTest::qWait(20);
        shoot(window_.get(), "volumetric-light-window");
        shoot(panel, "volumetriclight-panel");
        panel->accept();
        QTest::qWait(10);
        QCOMPARE(session().history().undoLabel(), QString("Volumetric Light"));
        // An opaque photo has no subject for Rim Light: the panel says why, and OK changes nothing.
        window_->beginAdjustment(AdjustmentKind::RimLight);
        panel = window_->adjustmentPanel();
        QVERIFY(panel->findChild<QLabel*>(QStringLiteral("FilterFailure"))->isVisible());
        panel->accept();
        QTest::qWait(10);
        QCOMPARE(session().history().undoLabel(), QString("Volumetric Light"));
    }

    void removeBackgroundFromTheFilterMenu() {
        addPixels(session(), "Backdrop", QRectF(0, 0, 400, 300), QColor(60, 120, 90));
        const QUuid id = addPixels(session(), "Figure", QRectF(0, 0, 400, 300), QColor(0, 0, 0, 0));
        session().edit("Figure", [&](Document& doc) {
            QImage& image = doc.layer(id)->image;
            image.fill(QColor(230, 225, 215, 40)); // A faint haze over the background.
            QPainter painter(&image);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(150, 100, 80));
            painter.drawEllipse(QPointF(200, 110), 50, 60);
        });
        window_->canvas()->fit(true);
        auto* action = window_->findChild<QAction*>(QStringLiteral("filter.Remove Background"));
        QVERIFY(action && action->isEnabled());
        action->trigger();
        AdjustmentPanel* panel = window_->adjustmentPanel();
        QVERIFY(panel);
        QCOMPARE(panel->kind(), AdjustmentKind::RemoveBackground);
        auto* quality = panel->findChild<SegmentedControl*>(QStringLiteral("BackgroundQuality"));
        QVERIFY(quality);
        const auto sliders = [&] { return panel->findChildren<AdjustmentSlider*>(); };
        for (AdjustmentSlider* slider : sliders()) QVERIFY(!slider->isVisible());
        AdjustmentSettings advanced = session().adjustmentEdit()->settings;
        advanced.filter.background.quality = BackgroundQuality::Advanced;
        session().updateAdjustment(advanced, true);
        QTest::qWait(20);
        QCOMPARE(quality->current(), 1);
        for (AdjustmentSlider* slider : sliders()) QVERIFY(slider->isVisible());
        shoot(window_.get(), "remove-background-window");
        shoot(panel, "removebackground-panel");
        panel->accept();
        QTest::qWait(10);
        QCOMPARE(session().history().undoLabel(), QString("Remove Background"));
        QVERIFY(session().document()->layer(id)->mask);
        QVERIFY(session().isMaskSelected());
    }

    void eyedropperPicksTheForegroundColor() {
        addPixels(session(), "Swatch", QRectF(0, 0, 400, 300), QColor(40, 160, 90));
        window_->selectTool(Tool::Eyedropper);
        CanvasView* canvas = window_->canvas();
        canvas->fit(true);
        auto* ring = window_->findChild<QCheckBox*>(QStringLiteral("EyedropperSampleRing"));
        QVERIFY(ring && ring->isVisible() && ring->isChecked());
        const QPoint at = canvas->viewPoint(QPointF(200, 150)).toPoint();
        QTest::mousePress(canvas, Qt::LeftButton, {}, at);
        QCOMPARE(session().foregroundColor(), QColor(40, 160, 90));
        QVERIFY(canvas->sampleRing().has_value());
        shoot(window_.get(), "eyedropper-sampling");
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at);
        QVERIFY(!canvas->sampleRing().has_value());
        // Alt with the Brush samples too, without painting.
        session().resetPaletteColors();
        window_->selectTool(Tool::Brush);
        const auto before = session().history().undoLabel();
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::AltModifier, at);
        QCOMPARE(session().foregroundColor(), QColor(40, 160, 90));
        QCOMPARE(session().history().undoLabel(), before);
        ring->setChecked(false);
        QVERIFY(!session().showsSampleRing());
        ring->setChecked(true);
    }

    void magicToolSelectsOnTheCanvas() {
        addPixels(session(), "Field", QRectF(0, 0, 400, 300), QColor(40, 90, 200));
        const QUuid id = addPixels(session(), "Spot", QRectF(0, 0, 400, 300), QColor(0, 0, 0, 0));
        session().edit("Spot", [&](Document& doc) {
            QPainter painter(&doc.layer(id)->image);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(230, 180, 40));
            painter.drawEllipse(QPointF(200, 150), 70, 50);
        });
        window_->selectTool(Tool::Wand);
        CanvasView* canvas = window_->canvas();
        canvas->fit(true);
        auto* mode = window_->findChild<SegmentedControl*>(QStringLiteral("WandMode"));
        auto* tolerance = window_->findChild<NumberControl*>(QStringLiteral("WandTolerance"));
        QVERIFY(mode && mode->isVisible() && tolerance && tolerance->isVisible());
        QCOMPARE(mode->current(), 0);
        const QPoint center = canvas->viewPoint(QPointF(200, 150)).toPoint();
        QTest::mouseClick(canvas, Qt::LeftButton, {}, center);
        QCOMPARE(session().history().undoLabel(), QString("Magic Wand"));
        const QRectF box = session().selection()->path.boundingRect();
        QVERIFY2(box.width() > 120 && box.width() <= 141 && box.height() > 80 && box.height() <= 101,
                 qPrintable(QString("%1x%2").arg(box.width()).arg(box.height())));
        QTest::qWait(30);
        shoot(window_.get(), "magic-wand");
        // Tab switches to Object, with its own options.
        canvas->setFocus();
        QTest::keyClick(canvas, Qt::Key_Tab);
        QCOMPARE(session().wandMode(), WandMode::Object);
        QCOMPARE(mode->current(), 1);
        QVERIFY(!tolerance->isVisible());
        auto* edge = window_->findChild<NumberControl*>(QStringLiteral("ObjectEdge"));
        QVERIFY(edge && edge->isVisible());
        session().objectSelectionSettings.sample = SampleLayers::Current;
        QSignalSpy done(&session(), &EditorSession::objectSelected);
        session().deselect();
        QTest::mouseClick(canvas, Qt::LeftButton, {}, center);
        QVERIFY(done.wait(10000));
        QCOMPARE(session().history().undoLabel(), QString("Object Selection"));
        shoot(window_.get(), "object-selection");
        QTest::keyClick(canvas, Qt::Key_Tab);
        QCOMPARE(session().wandMode(), WandMode::Wand);
    }

    void typeToolTypesOnTheCanvas() {
        window_->canvas()->fit(true);
        window_->selectTool(Tool::Type);
        session().setPaletteColor(QColor(30, 60, 160), false);
        auto* bar = window_->findChild<QWidget*>(QStringLiteral("TypeControls"));
        QVERIFY(bar && bar->isVisible());
        auto* size = bar->findChild<NumberControl*>(QStringLiteral("TypeSize"));
        QVERIFY(size);
        emit size->valueEdited(48);
        CanvasView* canvas = window_->canvas();
        const QPoint at = canvas->viewPoint(QPointF(40, 120)).toPoint();
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at);
        QVERIFY(session().textDraft().has_value());
        CanvasTextEditor* editor = canvas->textEditor();
        QVERIFY(editor && editor->isVisible());
        QTest::keyClicks(editor, QStringLiteral("Hello"));
        QTest::keyClick(editor, Qt::Key_Return);
        QTest::keyClicks(editor, QStringLiteral("world"));
        QCOMPARE(session().textDraft()->style.content, QStringLiteral("Hello\nworld"));
        // Color the second line from the bar's picker.
        QTextCursor cursor = editor->textCursor();
        cursor.setPosition(6);
        cursor.setPosition(11, QTextCursor::KeepAnchor);
        editor->setTextCursor(cursor);
        QCOMPARE(session().textDraft()->selectionLength, 5);
        session().openTextColorPicker();
        session().sampleIntoColorPicker(QColor(220, 40, 40));
        session().closeColorPicker(true);
        QCOMPARE(session().textDraft()->style.colorAt(7), QColor(220, 40, 40));
        QCOMPARE(session().textDraft()->style.colorAt(1), QColor(30, 60, 160));
        // The font list: a search narrows the faces, highlighting one tries it on the selected letters, Escape puts
        // them back, and Return chooses.
        auto* fonts = bar->findChild<FontPicker*>(QStringLiteral("TypeFont"));
        QVERIFY(fonts);
        const QStringList faces = FontFaces::names();
        // Windows offscreen sees no system fonts; the real app does.
        if (faces.size() >= 2) {
            const QString faceBefore = session().textDraft()->style.fontNameAt(7);
            const QString other = faces.first() == faceBefore ? faces[1] : faces.first();
            fonts->showPopup();
            FontListPopup* list = fonts->popup();
            QVERIFY(list && list->isVisible());
            shoot(list, "font-list");
            QTest::keyClicks(list->field(), other);
            QVERIFY(list->list()->count() >= 1);
            for (int i = 0; i < list->list()->count(); ++i) QVERIFY(FontFaces::matches(list->list()->item(i)->text(), other));
            const int row = int(list->list()->findItems(other, Qt::MatchExactly).isEmpty() ? -1 : list->list()->row(list->list()->findItems(other, Qt::MatchExactly).first()));
            QVERIFY(row >= 0);
            list->list()->setCurrentRow(row);
            emit list->highlighted(other);
            QCOMPARE(session().textDraft()->style.fontNameAt(7), other);
            QCOMPARE(session().textDraft()->style.fontNameAt(1), faceBefore);
            QTest::keyClick(list->field(), Qt::Key_Escape); // Clears the search.
            QVERIFY(list->field()->text().isEmpty());
            QTest::keyClick(list->field(), Qt::Key_Escape); // Closes, putting the face back.
            QTRY_VERIFY(!fonts->popup());
            QCOMPARE(session().textDraft()->style.fontNameAt(7), faceBefore);
            QTest::qWait(300); // Not straight away again: a click on the control while it's open only closes it.
            fonts->showPopup();
            list = fonts->popup();
            QVERIFY(list);
            QTest::keyClicks(list->field(), other);
            list->list()->setCurrentRow(list->list()->row(list->list()->findItems(other, Qt::MatchExactly).first()));
            QTest::keyClick(list->field(), Qt::Key_Return);
            QTRY_VERIFY(!fonts->popup());
            QCOMPARE(session().textDraft()->style.fontNameAt(7), other);
            QCOMPARE(session().textDraft()->style.fontNameAt(1), faceBefore);
            QCOMPARE(fonts->currentText(), other);
        } else {
            qWarning("Fewer than two font faces here; the font list is not tested");
        }
        // Dragging the box's right edge turns point text into a paragraph box, wider by the drag.
        const QList<QPointF> handles = canvas->textBoxHandles();
        QCOMPARE(handles.size(), 8);
        const QRectF before = session().textDraftRect();
        const QPoint edge = handles[3].toPoint();
        const QPoint further = canvas->viewPoint(canvas->documentPoint(edge) + QPointF(60, 0)).toPoint();
        QTest::mousePress(canvas, Qt::LeftButton, {}, edge);
        QTest::mouseMove(canvas, further);
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, further);
        QVERIFY(session().textDraft().has_value());
        QVERIFY(session().textDraft()->style.boxSize.has_value());
        QVERIFY(std::abs(session().textDraftRect().width() - before.width() - 60) <= 2);
        QVERIFY(std::abs(session().textDraftRect().left() - before.left()) <= 0.5);
        QCOMPARE(session().textDraft()->style.content, QStringLiteral("Hello\nworld"));
        shoot(window_.get(), "type-editing");
        auto* done = bar->findChild<QPushButton*>();
        Q_UNUSED(done);
        QTest::keyClick(editor, Qt::Key_Return, Qt::ControlModifier);
        QVERIFY(!session().textDraft());
        QTest::qWait(10);
        QVERIFY(!canvas->textEditor());
        const Layer* layer = session().activeLayer();
        QCOMPARE(layer->name, QStringLiteral("Hello world"));
        QVERIFY(liveText(*layer).has_value());
        QCOMPARE(liveText(*layer)->fontSize, 48.0);
        shoot(window_.get(), "type-done");
        // A click on it edits it again.
        QTest::mouseClick(canvas, Qt::LeftButton, {}, canvas->viewPoint(layer->transform.center()).toPoint());
        QVERIFY(session().textDraft().has_value());
        QCOMPARE(session().textDraft()->layerID, layer->id);
        QTest::keyClick(canvas->textEditor(), Qt::Key_Escape);
        QVERIFY(!session().textDraft());
    }

    void svgFilesOpenAsPaths() {
        // Into the open canvas: a folder of path layers, one undo step.
        const int before = int(session().document()->layers.size());
        window_->openPaths({QStringLiteral(PE_TEST_DATA "/vector-sample.svg")});
        int paths = 0;
        for (const Layer& layer : session().document()->layers) paths += liveVector(layer).has_value();
        QCOMPARE(paths, 5);
        QVERIFY(int(session().document()->layers.size()) > before + 5);
        QCOMPARE(session().history().undoLabel(), QString("Import SVG"));
        session().undo();
        QCOMPARE(int(session().document()->layers.size()), before);
    }

    void pdfFilesOpenAsPathsOnArtboards() {
        // Into the open canvas: a folder holding a page artboard each, moved with it.
        window_->importFile(QStringLiteral(PE_TEST_DATA "/vector-sample.pdf"), false);
        QCOMPARE(session().history().undoLabel(), QString("Import PDF"));
        const QList<const Layer*> boards = artboards(*session().document());
        QCOMPARE(boards.size(), 2);
        // The 640 × 400 file centered on the 400 × 300 canvas.
        QCOMPARE(artboard(*boards.first())->rect, QRectF(-120, -50, 400, 400));
        QVERIFY(window_->lastImportNotes_.join(' ').contains("Text"));
        int paths = 0;
        for (const Layer& layer : session().document()->layers) paths += liveVector(layer).has_value();
        QVERIFY(paths >= 8);
        session().undo();
        // Opened on its own: the canvas is the pages, in the Vector workspace.
        session().close();
        window_->importFile(QStringLiteral(PE_TEST_DATA "/vector-sample.pdf"), false);
        QCOMPARE(session().document()->size(), QSize(640, 400));
        QCOMPARE(window_->workspace(), Workspace::Vector);
        window_->canvas()->fit(true);
        QTest::qWait(20);
        shoot(window_.get(), "pdf-import");
    }

    void vectorWorkspaceAndAppearance() {
        window_->canvas()->fit(true);
        auto* vectorButton = window_->findChild<QPushButton*>(QStringLiteral("WorkspaceVector"));
        QVERIFY(vectorButton);
        QCOMPARE(window_->workspace(), Workspace::Photo);
        auto* appearance = window_->findChild<AppearancePanel*>();
        QVERIFY(appearance && !appearance->isVisible());
        const auto railButton = [&](Tool tool) -> QToolButton* {
            for (QToolButton* button : window_->findChildren<QToolButton*>(QStringLiteral("ToolRailButton")))
                if (button->property("tool").toInt() == int(tool) && button->window() == window_.get() && button->isVisibleTo(window_.get()))
                    return button;
            return nullptr;
        };
        QVERIFY(railButton(Tool::Brush) && !railButton(Tool::Pencil));
        vectorButton->click();
        QCOMPARE(window_->workspace(), Workspace::Vector);
        QVERIFY(appearance->isVisible());
        QVERIFY(!railButton(Tool::Brush) && railButton(Tool::Pencil) && railButton(Tool::Knife) && railButton(Tool::Pen));
        // A filled path: one fill in the stack; add a stroke, widen it, then make the fill a gradient.
        QPainterPath box;
        box.addRect(40, 40, 200, 120);
        session().addVectorLayer(VectorPath::fromPainterPath(box), VectorStyle::filled(QColor(255, 0, 0)), "Box");
        QVERIFY(appearance->findChild<QWidget*>(QStringLiteral("AppearanceFill0")));
        QVERIFY(!appearance->findChild<QWidget*>(QStringLiteral("AppearanceStroke0")));
        appearance->findChild<QToolButton*>(QStringLiteral("AppearanceAddStroke"))->click();
        QCOMPARE(liveVector(*session().activeLayer())->style.strokes.size(), 1);
        QVERIFY(!appearance->editingFill());
        auto* width = appearance->findChild<NumberControl*>(QStringLiteral("AppearanceStrokeWidth"));
        width->setValue(8);
        emit width->valueEdited(8);
        QCOMPARE(liveVector(*session().activeLayer())->style.strokes.first().width, 8.0);
        appearance->editEntry(true, 0);
        auto* kind = appearance->findChild<SegmentedControl*>(QStringLiteral("AppearanceKind"));
        emit kind->picked(int(PaintKind::Linear));
        const VectorPaint fill = liveVector(*session().activeLayer())->style.fills.first();
        QCOMPARE(fill.kind, PaintKind::Linear);
        QCOMPARE(fill.stops.size(), 2);
        QCOMPARE(fill.stops.first().second, QColor(255, 0, 0));
        // The end color from the picker.
        appearance->findChild<QToolButton*>(QStringLiteral("AppearanceEndColor"))->click();
        QVERIFY(session().colorPicker());
        session().colorPicker()->pick(QColor(0, 0, 255));
        session().closeColorPicker(true);
        QCOMPARE(liveVector(*session().activeLayer())->style.fills.first().stops.last().second, QColor(0, 0, 255));
        const QImage flat = flattenDocument(*session().document());
        QVERIFY(flat.pixelColor(60, 100).red() > 200 && flat.pixelColor(220, 100).blue() > 200);
        shoot(window_.get(), "vector-workspace");
        // A Photo tool's key goes back to Photo.
        QTest::keyClick(window_->canvas(), Qt::Key_B);
        QCOMPARE(window_->workspace(), Workspace::Photo);
        QVERIFY(!appearance->isVisible());
    }

    void vectorPointsSnapAndOutlineView() {
        window_->canvas()->fit(true);
        CanvasView* canvas = window_->canvas();
        const auto at = [&](QPointF p) { return canvas->viewPoint(p).toPoint(); };
        QPainterPath box;
        box.addRect(100, 100, 100, 80);
        const QUuid first = session().addVectorLayer(VectorPath::fromPainterPath(box), VectorStyle::filled(QColor(0, 160, 0)), "Box");
        QVERIFY(!first.isNull());
        // The Pen's first click lands on the box's corner when it's close.
        window_->selectTool(Tool::Pen);
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at(QPointF(201.5, 99)));
        QVERIFY(session().penDraft());
        QCOMPARE(session().penDraft()->path.contours.last().nodes.first().point, QPointF(200, 100));
        // And onto the canvas's edge, one axis at a time.
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at(QPointF(301, 1.5)));
        QCOMPARE(session().penDraft()->path.contours.last().nodes.last().point.y(), 0.0);
        QTest::keyClick(canvas, Qt::Key_Return);
        // The Pen added the line to the selected path, as a second contour.
        QCOMPARE(session().activeLayer()->id, first);
        QCOMPARE(session().nodePath().contours.size(), 2);
        // A dragged point snaps onto another point.
        window_->selectTool(Tool::Node);
        session().setSelectedNodes({});
        const QPointF end = session().nodePath().contours[1].nodes[1].point;
        QVERIFY(session().beginNodeDrag(end, 3, false));
        session().dragNodes(QPointF(99, 181.5), false, 4);
        QVERIFY(session().vectorSnap());
        session().endNodeDrag();
        QCOMPARE(session().nodePath().contours[1].nodes[1].point, QPointF(100, 180));
        // Outline view hides the fills and draws the paths as lines.
        auto* outline = window_->findChild<QAction*>(QStringLiteral("view.outline"));
        QVERIFY(outline);
        outline->trigger();
        QVERIFY(canvas->outlineView());
        shoot(window_.get(), "outline-view");
        outline->trigger();
        QVERIFY(!canvas->outlineView());
    }

    void artboardsDrawMoveAndExport() {
        window_->setWorkspace(Workspace::Vector);
        window_->canvas()->fit(true);
        CanvasView* canvas = window_->canvas();
        const auto at = [&](QPointF p) { return canvas->viewPoint(p).toPoint(); };
        session().addVectorLayer(VectorPath::fromPainterPath([] { QPainterPath p; p.addEllipse(QPointF(90, 80), 40, 40); return p; }()),
                                 VectorStyle::filled(QColor(30, 120, 220)), "Dot");
        // The Artboard tool: a drag makes one, the dot inside it moving in.
        window_->selectTool(Tool::Artboard);
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(QPointF(20, 20)));
        QTest::mouseMove(canvas, at(QPointF(100, 100)));
        QTest::mouseMove(canvas, at(QPointF(180, 150)));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(QPointF(180, 150)));
        QList<const Layer*> boards = artboards(*session().document());
        QCOMPARE(boards.size(), 1);
        const QUuid board = boards.first()->id;
        const QRectF first = artboard(*boards.first())->rect;
        QVERIFY(std::abs(first.left() - 20) <= 1 && std::abs(first.width() - 160) <= 2);
        const Layer* dot = nullptr;
        for (const Layer& layer : session().document()->layers)
            if (layer.name == "Dot") dot = &layer;
        QVERIFY(dot);
        QCOMPARE(dot->parentID, board);
        // Dragging inside it moves it with the dot.
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(QPointF(100, 100)));
        QTest::mouseMove(canvas, at(QPointF(120, 110)));
        QTest::mouseMove(canvas, at(QPointF(140, 120)));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(QPointF(140, 120)));
        const QRectF moved = artboard(*session().document()->layer(board))->rect;
        QVERIFY2(std::abs(moved.left() - first.left() - 40) <= 1 && std::abs(moved.top() - first.top() - 20) <= 1, qPrintable(QString::number(moved.left())));
        // A second one beside it from the menu; the canvas grows to hold it.
        auto* add = window_->findChild<QAction*>(QStringLiteral("artboard.new"));
        QVERIFY(add && add->isEnabled());
        session().setActiveLayer(session().document()->layers.first().id);
        add->trigger();
        QCOMPARE(artboards(*session().document()).size(), 2);
        QVERIFY(session().document()->width > 400);
        session().setActiveLayer(board);
        window_->canvas()->fit(true);
        QTest::qWait(20);
        shoot(window_.get(), "artboards");
        // Each exports as a file of its own.
        QTemporaryDir folder;
        const QStringList written = window_->exportArtboardsTo(folder.path(), ExportFormat::PNG);
        QCOMPARE(written.size(), 2);
        const QImage page(written.first());
        QCOMPARE(page.size(), moved.size().toSize());
        QCOMPARE(page.pixelColor(page.width() / 2 - 10, page.height() / 2 - 15).rgb(), QColor(30, 120, 220).rgb());
        QCOMPARE(page.pixelColor(2, 2).rgb(), QColor(Qt::white).rgb());
        QCOMPARE(window_->exportArtboardsTo(folder.path(), ExportFormat::SVG).size(), 2);
    }

    void swatchesAndSymbolsInTheLibrary() {
        window_->setWorkspace(Workspace::Vector);
        auto* library = window_->findChild<LibraryPanel*>(QStringLiteral("LibraryPanel"));
        QVERIFY(library && library->isVisible());
        const QUuid dot = session().addVectorLayer(
            VectorPath::fromPainterPath([] { QPainterPath p; p.addEllipse(QPointF(80, 80), 30, 30); return p; }()),
            VectorStyle::filled(QColor(30, 120, 220)), "Dot");
        session().selectLayers({dot}, dot);
        // "+ Global" keeps the selected fill as a global color, tied to the dot.
        auto* addGlobal = library->findChild<QToolButton*>(QStringLiteral("LibraryAddGlobal"));
        QVERIFY(addGlobal);
        addGlobal->click();
        QCOMPARE(session().documentSwatches().size(), 1);
        const QString id = session().documentSwatches().first().id;
        QVERIFY(session().documentSwatches().first().global);
        session().addSwatch(QColor(240, 180, 20), false, "Amber");
        session().addSwatch(QColor(40, 40, 40), true, "Ink");
        // Make the dot a symbol and place two more instances.
        auto* create = window_->findChild<QAction*>(QStringLiteral("symbol.create"));
        QVERIFY(create);
        QVERIFY(create->isEnabled());
        create->trigger();
        const QString symbol = session().activeSymbol();
        QVERIFY(!symbol.isEmpty());
        auto* place = library->findChild<QToolButton*>(QStringLiteral("LibraryPlaceSymbol"));
        QVERIFY(place && place->isEnabled());
        place->click();
        place->click();
        QCOMPARE(Symbols::instances(*session().document(), symbol).size(), 3);
        auto* list = library->findChild<QListWidget*>(QStringLiteral("LibrarySymbols"));
        QVERIFY(list && list->count() == 1 && list->item(0)->text().contains("(3)"));
        // Changing the global swatch recolors all three dots.
        session().setSwatchColor(id, QColor(200, 40, 90));
        int recolored = 0;
        for (const Layer& layer : session().document()->layers)
            if (const auto object = liveVector(layer); object && object->style.fills.last().color == QColor(200, 40, 90)) ++recolored;
        QCOMPARE(recolored, 3);
        window_->canvas()->fit(true);
        QTest::qWait(20);
        shoot(window_.get(), "library");
    }

    void zoomedInPathsAndTextStaySharp() {
        CanvasView* canvas = window_->canvas();
        QPainterPath ring;
        ring.addEllipse(QPointF(200, 150), 60, 60);
        session().addVectorLayer(VectorPath::fromPainterPath(ring), VectorStyle::filled(QColor(0, 0, 0)), "Disc");
        canvas->zoomTo(1);
        QTest::qWait(150);
        QVERIFY(canvas->sharpImage().isNull()); // At 100% the document's own pixels are already sharp.
        canvas->zoomTo(8);
        canvas->centerOn(QPointF(260, 150)); // The disc's right edge.
        QTRY_VERIFY_WITH_TIMEOUT(!canvas->sharpImage().isNull(), 2000);
        const QImage sharp = canvas->sharpImage();
        const QRectF region = canvas->sharpRegion();
        QVERIFY(region.contains(QPointF(260, 150)));
        QCOMPARE(sharp.size(), (region.size() * 8).toSize());
        // Across the edge at eight times: the in-between band is about a screen pixel, not eight.
        const int y = int((150 - region.top()) * 8);
        int partial = 0;
        for (int x = 0; x < sharp.width(); ++x) {
            const int gray = qGray(sharp.pixel(x, y));
            if (gray > 30 && gray < 225) ++partial;
        }
        QVERIFY2(partial <= 3, qPrintable(QString::number(partial)));
        shoot(window_.get(), "zoomed-sharp");
        // An edit drops the copy until the view settles again.
        session().addVectorLayer(VectorPath::fromPainterPath(ring), VectorStyle::filled(QColor(200, 0, 0)), "Disc 2");
        QVERIFY(canvas->sharpImage().isNull());
        QTRY_VERIFY_WITH_TIMEOUT(!canvas->sharpImage().isNull(), 2000);
    }

    void pencilKnifeAndPathOperations() {
        window_->canvas()->fit(true);
        CanvasView* canvas = window_->canvas();
        const auto at = [&](QPointF p) { return canvas->viewPoint(p).toPoint(); };
        // The Pencil: a freehand arc becomes a few smooth curves on a new layer.
        window_->selectTool(Tool::Pencil);
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(QPointF(40, 200)));
        for (int i = 1; i <= 40; ++i) {
            const double a = M_PI * i / 40;
            QTest::mouseMove(canvas, at(QPointF(140 - 100 * std::cos(a), 200 - 100 * std::sin(a))));
        }
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(QPointF(240, 200)));
        const Layer* curve = session().activeLayer();
        QVERIFY(curve && liveVector(*curve));
        QCOMPARE(curve->name, QString("Curve 1"));
        QVERIFY(documentPath(*curve).nodeCount() <= 6);
        QVERIFY(!documentPath(*curve).contours[0].closed);
        // Two circles, united into the lower one.
        const auto circle = [](QPointF c, double r) {
            QPainterPath p;
            p.addEllipse(c, r, r);
            return VectorPath::fromPainterPath(p);
        };
        const QUuid a = session().addVectorLayer(circle({120, 150}, 60), VectorStyle::filled(QColor(220, 40, 40)), "A");
        const QUuid b = session().addVectorLayer(circle({200, 150}, 60), VectorStyle::filled(QColor(40, 40, 220)), "B");
        session().selectLayers({a, b}, b);
        QVERIFY(session().canCombinePaths());
        auto* unite = window_->findChild<QAction*>(QStringLiteral("path.unite"));
        QVERIFY(unite);
        QVERIFY(unite->isEnabled());
        unite->trigger();
        QVERIFY(!session().document()->layer(b));
        QCOMPARE(session().activeLayer()->id, a);
        QImage flat = flattenDocument(*session().document());
        QCOMPARE(flat.pixelColor(70, 150), QColor(220, 40, 40));
        QCOMPARE(flat.pixelColor(250, 150), QColor(220, 40, 40));
        shoot(window_.get(), "path-unite");
        session().undo();
        QVERIFY(session().document()->layer(b));
        // Subtract cuts the upper one out of the lower one.
        session().selectLayers({a, b}, b);
        session().combineSelectedPaths(PathOperation::Subtract);
        flat = flattenDocument(*session().document());
        QCOMPARE(flat.pixelColor(70, 150), QColor(220, 40, 40));
        QCOMPARE(flat.pixelColor(200, 150), QColor(Qt::white));
        // The Knife cuts it in two layers.
        window_->selectTool(Tool::Knife);
        const int count = int(session().document()->layers.size());
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(QPointF(100, 40)));
        QTest::mouseMove(canvas, at(QPointF(100, 260)));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(QPointF(100, 260)));
        QCOMPARE(int(session().document()->layers.size()), count + 1);
        QVERIFY(documentPath(*session().activeLayer()).bounds().left() >= 99);
        // Expand Stroke: the curve's stroke becomes a filled shape.
        session().setActiveLayer(curve->id);
        QVERIFY(session().canExpandStroke());
        session().expandActiveStroke();
        const auto expanded = liveVector(*session().activeLayer());
        QVERIFY(expanded && expanded->style.strokes.isEmpty() && expanded->style.fills.size() == 1);
        QVERIFY(documentPath(*session().activeLayer()).contours[0].closed);
    }

    void penAndNodeToolsDrawAndEditPaths() {
        window_->canvas()->fit(true);
        CanvasView* canvas = window_->canvas();
        window_->selectTool(Tool::Pen);
        const int before = int(session().document()->layers.size());
        const auto at = [&](QPointF p) { return canvas->viewPoint(p).toPoint(); };
        // A click, a drag (a curve), another click, then a click on the first point closes and keeps it.
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at(QPointF(60, 60)));
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(QPointF(200, 60)));
        QTest::mouseMove(canvas, at(QPointF(240, 100)));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(QPointF(240, 100)));
        QVERIFY(session().penDraft());
        QCOMPARE(session().penDraft()->path.contours.last().nodes.size(), 2);
        QVERIFY(session().penDraft()->path.contours.last().nodes[1].hasOut());
        QTest::mouseMove(canvas, at(QPointF(130, 180)));
        shoot(window_.get(), "pen-drawing");
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at(QPointF(130, 180)));
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at(QPointF(60, 60)));
        QVERIFY(!session().penDraft());
        QCOMPARE(int(session().document()->layers.size()), before + 1);
        const Layer* layer = session().activeLayer();
        QVERIFY(layer && liveVector(*layer));
        QCOMPARE(layer->name, QString("Path 1"));
        VectorPath path = documentPath(*layer);
        QCOMPARE(path.contours.size(), 1);
        QVERIFY(path.contours[0].closed);
        QCOMPARE(path.contours[0].nodes.size(), 3);
        QVERIFY(QLineF(path.contours[0].nodes[0].point, QPointF(60, 60)).length() < 1);
        // Scaling the layer draws it again sharp at the new size.
        const QSize drawn = layer->image.size();
        const QUuid id = layer->id;
        session().edit("Scale", [&](Document& doc) {
            Layer* l = doc.layer(id);
            LayerTransform t = l->transform;
            t.size *= 2;
            moveLayer(*l, t);
            redrawVector(*l);
        });
        QCOMPARE(session().activeLayer()->image.size(), drawn * 2);
        QVERIFY(liveVector(*session().activeLayer()));
        session().undo();

        // The Node tool: drag a point, add one on a segment, delete it, change a point's kind; each one step.
        window_->selectTool(Tool::Node);
        QCOMPARE(session().nodePath().nodeCount(), 3);
        const QPointF third = session().nodePath().contours[0].nodes[2].point;
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(third));
        QTest::mouseMove(canvas, at(third + QPointF(0, 40)));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(third + QPointF(0, 40)));
        path = documentPath(*session().activeLayer());
        QVERIFY(QLineF(path.contours[0].nodes[2].point, third + QPointF(0, 40)).length() < 1.5);
        QCOMPARE(session().selectedNodes().size(), 1);
        shoot(window_.get(), "node-editing");
        QVERIFY(session().insertNodeAt(QPointF(130, 60), 4) || session().insertNodeAt(path.painterPath().pointAtPercent(0.05), 4));
        QCOMPARE(session().nodePath().nodeCount(), 4);
        QTest::keyClick(canvas, Qt::Key_Delete);
        QCOMPARE(session().nodePath().nodeCount(), 3);
        session().setSelectedNodes({EditorSession::NodeRef{0, 0}});
        session().setSelectedNodeKind(NodeKind::Smooth);
        QVERIFY(session().nodePath().contours[0].nodes[0].hasIn());
        session().undo();
        QVERIFY(!session().nodePath().contours[0].nodes[0].hasIn());
        // The bar restyles the selected path: a width, a fill switched on, a stroke color from the picker.
        {
            auto* bar = window_->findChild<QWidget*>(QStringLiteral("VectorControls"));
            QVERIFY(bar && bar->isVisible());
            auto* width = bar->findChild<NumberControl*>(QStringLiteral("VectorStrokeWidth"));
            auto* fillOn = bar->findChild<QCheckBox*>(QStringLiteral("VectorFillOn"));
            QVERIFY(width && fillOn);
            QCOMPARE(width->value(), 2);
            width->setValue(6);
            emit width->valueEdited(6);
            QCOMPARE(liveVector(*session().activeLayer())->style.strokes.last().width, 6.0);
            QVERIFY(!fillOn->isChecked());
            fillOn->click();
            QVERIFY(liveVector(*session().activeLayer())->style.fills.last().kind != PaintKind::None);
            session().openVectorColorPicker(false);
            QVERIFY(session().colorPicker());
            session().colorPicker()->pick(QColor(200, 0, 0));
            session().closeColorPicker(true);
            QCOMPARE(liveVector(*session().activeLayer())->style.strokes.last().paint.color, QColor(200, 0, 0));
            shoot(window_.get(), "path-style");
            session().undo();
            session().undo();
            session().undo();
            QCOMPARE(liveVector(*session().activeLayer())->style.strokes.last().width, 2.0);
        }
        // A whole-path drag moves the layer's path.
        const QPointF first = session().nodePath().contours[0].nodes[0].point;
        session().setSelectedNodes({});
        const QPointF inside = session().nodePath().painterPath().boundingRect().center();
        QVERIFY(session().beginNodeDrag(inside, 2, false));
        session().dragNodes(inside + QPointF(10, 5), false);
        session().endNodeDrag();
        QVERIFY(QLineF(session().nodePath().contours[0].nodes[0].point, first + QPointF(10, 5)).length() < 1);
        // Saved and opened again, the path is still a path.
        {
            QTemporaryDir folder;
            const QString file = folder.filePath("Paths.comp");
            QCOMPARE(ProjectStore::save(*session().document(), file), QString());
            const ProjectStore::LoadResult loaded = ProjectStore::load(file);
            QVERIFY2(loaded.error.isEmpty(), qPrintable(loaded.error));
            const Layer* opened = loaded.document->layer(id);
            QVERIFY(opened && liveVector(*opened));
            QCOMPARE(documentPath(*opened).nodeCount(), 3);
        }
        // Ctrl+Enter selects the path; the selection becomes a path again.
        QTest::keyClick(window_.get(), Qt::Key_Return, Qt::ControlModifier);
        QVERIFY(session().selection());
        QVERIFY(session().selection()->path.boundingRect().contains(session().nodePath().painterPath().boundingRect().center()));
        const int withPath = int(session().document()->layers.size());
        session().pathFromSelection();
        QCOMPARE(int(session().document()->layers.size()), withPath + 1);
        QVERIFY(liveVector(*session().activeLayer()));
        session().undo();
        session().deselect();

        // The path masks the layer under it, live: outside it the layer is gone, inside it shows; the Node tool then
        // edits the mask; released, it is a path again; rasterized, a pixel mask.
        const QUuid photo = addPixels(session(), "Photo", QRectF(0, 0, 400, 300), QColor(20, 140, 220));
        session().moveActiveLayer(-1); // Under the path.
        QVERIFY(session().document()->indexOf(photo) < session().document()->indexOf(id));
        session().setActiveLayer(id);
        QVERIFY(session().canUsePathAsMask());
        const QPointF centre = session().nodePath().painterPath().boundingRect().center();
        session().usePathAsVectorMask();
        QCOMPARE(session().activeLayer()->id, photo);
        QVERIFY(session().hasVectorMask());
        QVERIFY(!session().document()->layer(id));
        const QImage flat = flattenDocument(*session().document());
        QCOMPARE(flat.pixelColor(centre.toPoint()), QColor(20, 140, 220));
        QCOMPARE(flat.pixelColor(QPoint(380, 280)), QColor(Qt::white));
        {
            const Layer* masked = session().activeLayer();
            const auto g = LayerRowGeometry::of(QRect(0, 0, 300, 60), *masked, 0, session().document()->size());
            QVERIFY(!g.vectorMask.isNull());
            QVERIFY(g.name.left() > g.vectorMask.right());
        }
        shoot(window_.get(), "vector-mask");
        window_->selectTool(Tool::Node);
        QCOMPARE(session().nodePath().nodeCount(), 3);
        const QPointF corner = session().nodePath().contours[0].nodes[0].point;
        QVERIFY(session().beginNodeDrag(corner, 3, false));
        session().dragNodes(corner + QPointF(-20, 0), false);
        session().endNodeDrag();
        QVERIFY(QLineF(vectorMask(*session().activeLayer())->contours[0].nodes[0].point, corner + QPointF(-20, 0)).length() < 0.5);
        session().setVectorMaskEnabled(false);
        QCOMPARE(flattenDocument(*session().document()).pixelColor(QPoint(380, 280)), QColor(20, 140, 220));
        session().setVectorMaskEnabled(true);
        session().releaseVectorMask();
        QVERIFY(liveVector(*session().activeLayer()));
        QVERIFY(!vectorMask(*session().document()->layer(photo)));
        session().undo();
        session().rasterizeVectorMask();
        QVERIFY(!session().hasVectorMask());
        QVERIFY(session().activeLayer()->mask);
        QCOMPARE(flattenDocument(*session().document()).pixelColor(QPoint(380, 280)), QColor(Qt::white));
        session().undo();
        session().undo();
        session().undo();

        // Escape drops a path being drawn.
        window_->selectTool(Tool::Pen);
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at(QPointF(20, 20)));
        QVERIFY(session().penDraft());
        QTest::keyClick(canvas, Qt::Key_Escape);
        QVERIFY(!session().penDraft());
        window_->selectTool(Tool::Move);
    }

    void shapeToolDrawsAndEditsShapes() {
        window_->canvas()->fit(true);
        window_->selectTool(Tool::Shape);
        session().setPaletteColor(QColor(230, 120, 40), false);
        auto* bar = window_->findChild<QWidget*>(QStringLiteral("ShapeControls"));
        QVERIFY(bar && bar->isVisible());
        CanvasView* canvas = window_->canvas();
        const auto drag = [&](QPointF a, QPointF b) {
            const QPoint from = canvas->viewPoint(a).toPoint(), to = canvas->viewPoint(b).toPoint();
            QTest::mousePress(canvas, Qt::LeftButton, {}, from);
            QTest::mouseMove(canvas, to);
            QTest::mouseRelease(canvas, Qt::LeftButton, {}, to);
        };
        drag(QPointF(40, 40), QPointF(220, 160));
        QVERIFY(session().activeLayer() && liveShape(*session().activeLayer()));
        // The bar edits the new rectangle.
        auto* radius = bar->findChild<NumberControl*>(QStringLiteral("ShapeRadius"));
        auto* stroke = bar->findChild<NumberControl*>(QStringLiteral("ShapeStrokeWidth"));
        QVERIFY(radius && radius->isVisible() && stroke && stroke->isVisible());
        emit radius->valueEdited(30);
        emit stroke->valueEdited(8);
        QCOMPARE(liveShape(*session().activeLayer())->cornerRadius, 30.0);
        QCOMPARE(liveShape(*session().activeLayer())->strokeWidth, 8.0);
        // Tab goes to Ellipse, then Line, whose bar shows the line's settings.
        QTest::keyClick(canvas, Qt::Key_Tab);
        QCOMPARE(session().shapeKind(), ShapeKind::Ellipse);
        drag(QPointF(240, 60), QPointF(360, 180));
        QTest::keyClick(canvas, Qt::Key_Tab);
        QCOMPARE(session().shapeKind(), ShapeKind::Line);
        auto* lineWidth = bar->findChild<NumberControl*>(QStringLiteral("ShapeLineWidth"));
        QVERIFY(lineWidth && lineWidth->isVisible() && !radius->isVisible());
        emit lineWidth->valueEdited(6);
        auto* style = bar->findChild<QComboBox*>(QStringLiteral("ShapeLineStyle"));
        QVERIFY(style);
        session().setDisplayedLineStyle(ShapeLineStyle::Dashed);
        drag(QPointF(30, 250), QPointF(370, 250));
        const auto line = liveShape(*session().activeLayer());
        QVERIFY(line && line->kind == ShapeKind::Line && line->lineStyle == ShapeLineStyle::Dashed);
        QCOMPARE(session().document()->layers.size(), qsizetype(4));
        shoot(window_.get(), "shape-window");
    }

    void gradientToolDragsAndApplies() {
        session().addBlankLayer();
        window_->canvas()->fit(true);
        window_->selectTool(Tool::Gradient);
        session().setPaletteColor(QColor(40, 90, 200), false);
        auto* bar = window_->findChild<QWidget*>(QStringLiteral("GradientControls"));
        QVERIFY(bar && bar->isVisible());
        CanvasView* canvas = window_->canvas();
        const QPoint from = canvas->viewPoint(QPointF(40, 150)).toPoint(), to = canvas->viewPoint(QPointF(360, 150)).toPoint();
        QTest::mousePress(canvas, Qt::LeftButton, {}, from);
        QTest::mouseMove(canvas, to);
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, to);
        QVERIFY(session().gradientEdit().has_value());
        auto* apply = bar->findChild<QPushButton*>();
        QVERIFY(apply);
        // Radial from the bar re-fills it while pending.
        auto* shape = bar->findChild<SegmentedControl*>(QStringLiteral("GradientShape"));
        QVERIFY(shape);
        emit shape->picked(1);
        QCOMPARE(session().gradientSettings().shape, GradientShape::Radial);
        shoot(window_.get(), "gradient-window");
        // Dragging the end moves it.
        QTest::mousePress(canvas, Qt::LeftButton, {}, to);
        const QPoint further = canvas->viewPoint(QPointF(200, 280)).toPoint();
        QTest::mouseMove(canvas, further);
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, further);
        QVERIFY(std::abs(session().gradientEdit()->end.y() - 280) < 2);
        QVERIFY(std::abs(session().gradientEdit()->start.x() - 40) < 2);
        // Switching tools applies it.
        window_->selectTool(Tool::Move);
        QVERIFY(!session().gradientEdit());
        QCOMPARE(session().history().undoLabel(), QStringLiteral("Gradient"));
    }

    void marqueeScrollsPastTheViewsEdge() {
        addPixels(session(), "Wide", QRectF(0, 0, 2000, 1500), QColor(200, 200, 200));
        CanvasView* canvas = window_->canvas();
        canvas->zoomToActualPixels();
        window_->selectTool(Tool::Marquee);
        const QPoint start(canvas->width() / 2, canvas->height() / 2);
        QTest::mousePress(canvas, Qt::LeftButton, {}, start);
        QTest::mouseMove(canvas, QPoint(canvas->width() - 40, canvas->height() / 2 + 20));
        const QPointF before = canvas->documentPoint(QPointF(start));
        // Past the right edge: the document slides along while the pointer holds still.
        QTest::mouseMove(canvas, QPoint(canvas->width() + 30, canvas->height() / 2 + 20));
        QTest::qWait(250);
        const QPointF after = canvas->documentPoint(QPointF(start));
        QVERIFY2(after.x() > before.x() + 20, qPrintable(QString("%1 → %2").arg(before.x()).arg(after.x())));
        const double width = session().lassoDraft() ? QPolygonF(session().lassoDraft()->points).boundingRect().width() : 0;
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, QPoint(canvas->width() + 30, canvas->height() / 2 + 20));
        QVERIFY2(width > canvas->width() / 2, qPrintable(QString::number(width)));
    }

    void ctrlDragMovesSelectedPixels() {
        addPixels(session(), "Square", QRectF(40, 40, 60, 60), QColor(30, 120, 200));
        window_->canvas()->fit(true);
        window_->selectTool(Tool::Marquee);
        CanvasView* canvas = window_->canvas();
        const auto view = [&](double x, double y) { return canvas->viewPoint(QPointF(x, y)).toPoint(); };
        QTest::mousePress(canvas, Qt::LeftButton, {}, view(40, 40));
        QTest::mouseMove(canvas, view(100, 100));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, view(100, 100));
        QVERIFY(session().selection().has_value());
        QTest::mousePress(canvas, Qt::LeftButton, Qt::ControlModifier, view(70, 70));
        QVERIFY(session().isMovingPixels());
        QTest::mouseMove(canvas, view(170, 90));
        shoot(window_.get(), "move-pixels-window");
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::ControlModifier, view(170, 90));
        QVERIFY(!session().isMovingPixels());
        QCOMPARE(session().history().undoLabel(), QStringLiteral("Move Pixels"));
        QVERIFY(std::abs(session().selection()->path.boundingRect().left() - 140) <= 1);
    }

    void retouchToolsShareTheBrushBar() {
        const QUuid id = addPixels(session(), "Photo", QRectF(0, 0, 400, 300), QColor(240, 240, 235));
        session().edit("Spot", [&](Document& doc) {
            QPainter painter(&doc.layer(id)->image);
            painter.fillRect(QRect(60, 60, 40, 40), QColor(200, 40, 40));
        });
        window_->canvas()->fit(true);
        CanvasView* canvas = window_->canvas();
        auto* bar = window_->findChild<QWidget*>(QStringLiteral("BrushControls"));
        QVERIFY(bar);
        // Clone Stamp: Aligned and Sample; Alt-click sets the source, then a drag copies from it.
        window_->selectTool(Tool::CloneStamp);
        QVERIFY(bar->isVisible());
        QVERIFY(bar->findChild<QCheckBox*>(QStringLiteral("CloneAligned"))->isVisible());
        QVERIFY(!bar->findChild<QWidget*>(QStringLiteral("BlurMode"))->isVisible());
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::AltModifier, canvas->viewPoint(QPointF(80, 80)).toPoint());
        QCOMPARE(session().cloneSource(), std::optional<QPointF>(canvas->documentPoint(canvas->viewPoint(QPointF(80, 80)).toPoint())));
        const QPoint at = canvas->viewPoint(QPointF(250, 200)).toPoint();
        QTest::mouseMove(canvas, at);
        QVERIFY(canvas->cloneSourceMark().has_value());
        shoot(window_.get(), "clone-stamp-window");
        QTest::mousePress(canvas, Qt::LeftButton, {}, at);
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at);
        QCOMPARE(session().history().undoLabel(), QStringLiteral("Clone Stamp"));
        // The Blur tool: its modes, Strength, and Radius only in Blur mode; Tab switches the mode.
        window_->selectTool(Tool::Blur);
        auto* mode = bar->findChild<SegmentedControl*>(QStringLiteral("BlurMode"));
        QVERIFY(mode->isVisible());
        QVERIFY(!bar->findChild<QWidget*>(QStringLiteral("BlurRadius"))->isVisible());
        canvas->setFocus();
        QTest::keyClick(canvas, Qt::Key_Tab);
        QCOMPARE(session().blurMode(), BlurToolMode::Blur);
        QVERIFY(bar->findChild<QWidget*>(QStringLiteral("BlurRadius"))->isVisible());
        shoot(window_.get(), "blur-tool-window");
        QVERIFY(bar->findChild<QWidget*>(QStringLiteral("BlurSample"))->isVisible());
        // Spot Healing: its types, and which layers it samples.
        window_->selectTool(Tool::SpotHealing);
        QVERIFY(bar->findChild<QWidget*>(QStringLiteral("SpotHealingType"))->isVisible());
        QVERIFY(!mode->isVisible());
        QVERIFY(!bar->findChild<QWidget*>(QStringLiteral("BlurSample"))->isVisible());
        auto* sample = bar->findChild<ChoiceControl*>(QStringLiteral("SpotHealingSample"));
        QVERIFY(sample && sample->isVisible());
        QCOMPARE(sample->comboBox()->count(), 3);
        QCOMPARE(sample->comboBox()->itemText(1), QStringLiteral("Current & Below"));
        emit sample->comboBox()->activated(2);
        QCOMPARE(session().spotHealingSample(), SampleLayers::All);
        QCOMPARE(sample->current(), 2);
        session().setSpotHealingSample(SampleLayers::Current);
        QCOMPARE(sample->current(), 0);
        const QPoint spot = canvas->viewPoint(QPointF(80, 80)).toPoint();
        QTest::mousePress(canvas, Qt::LeftButton, {}, spot);
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, spot);
        QCOMPARE(session().history().undoLabel(), QStringLiteral("Spot Healing"));
    }

    void layerEffectsAddEditAndRemove() {
        const QUuid id = addPixels(session(), "Badge", QRectF(0, 0, 400, 300), QColor(0, 0, 0, 0));
        session().edit("Badge", [&](Document& doc) {
            QPainter painter(&doc.layer(id)->image);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setBrush(QColor(230, 90, 60));
            painter.setPen(Qt::NoPen);
            painter.drawEllipse(QRectF(120, 70, 160, 160));
        });
        window_->canvas()->fit(true);
        // The footer's effects button offers each effect; Stroke opens its editor.
        QToolButton* button = nullptr;
        for (QToolButton* b : window_->findChildren<QToolButton*>())
            if (b->toolTip() == QStringLiteral("Add layer effect") && b->isVisible()) button = b;
        QVERIFY(button && button->isEnabled());
        button->click();
        QTest::qWait(20);
        auto* menu = window_->findChild<QMenu*>(QStringLiteral("LayerEffectsMenu"));
        QVERIFY(menu);
        QCOMPARE(menu->actions().size(), 6);
        menu->actions().first()->trigger();
        menu->close();
        QTest::qWait(20);
        QVERIFY(session().effectsEditing().has_value());
        auto* panel = window_->findChild<EffectsPanel*>();
        QVERIFY(panel && panel->isVisible());
        QCOMPARE(panel->kind(), LayerEffectKind::Stroke);
        AdjustmentSlider* size = nullptr;
        for (AdjustmentSlider* slider : panel->findChildren<AdjustmentSlider*>())
            if (slider->accessibleName() == QStringLiteral("Size")) size = slider;
        QVERIFY(size);
        emit size->edited(12);
        QTest::qWait(20);
        QCOMPARE(session().activeEffects().stroke->size, 12.0);
        session().changeEffects([](LayerEffects& e) { e.setColor(LayerEffectKind::Stroke, QColor(30, 40, 90)); });
        shoot(panel, "effects-panel");
        panel->accept();
        QTest::qWait(20);
        QVERIFY(!session().effectsEditing());
        // The stroke shows around the circle, and its row sits under the layer's.
        const QImage flat = flattenDocument(*session().document());
        QVERIFY(qBlue(flat.pixel(200, 64)) < 120 && qRed(flat.pixel(200, 64)) < 60);
        auto* list = window_->findChild<LayerListView*>();
        QVERIFY(list);
        const QRect row = list->visualRect(list->model()->index(0, 0));
        QCOMPARE(row.height(), Theme::size("size.layerRow.height") + Theme::size("size.layerRow.effectHeight"));
        shoot(window_.get(), "effects-window");
        // Click the effect's row to select it; its eye hides it; Delete removes it.
        const QPoint effectRow(row.center().x(), row.bottom() - Theme::size("size.layerRow.effectHeight") / 2);
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, effectRow);
        QVERIFY(session().selectedEffect().has_value());
        QTest::keyClick(list, Qt::Key_Delete);
        QTest::qWait(20);
        QVERIFY(!session().activeEffects().stroke);
        QVERIFY(session().document()->layer(id)); // The layer itself stays.
    }

    void cameraRawPanelEditsTheGrade() {
        const QUuid id = addPixels(session(), "Photo", QRectF(0, 0, 400, 300), QColor(0, 0, 0, 0));
        session().edit("Photo", [&](Document& doc) {
            QImage& image = doc.layer(id)->image;
            QPainter painter(&image);
            QLinearGradient sky(0, 0, 400, 300);
            sky.setColorAt(0, QColor(40, 70, 120));
            sky.setColorAt(1, QColor(230, 180, 120));
            painter.fillRect(image.rect(), sky);
        });
        window_->canvas()->fit(true);
        auto* action = window_->findChild<QAction*>(QStringLiteral("filter.Camera Raw Filter"));
        QVERIFY(action && action->isEnabled());
        action->trigger();
        AdjustmentPanel* panel = window_->adjustmentPanel();
        QVERIFY(panel);
        QCOMPARE(panel->kind(), AdjustmentKind::CameraRaw);
        auto* raw = panel->findChild<CameraRawPanel*>();
        QVERIFY(raw);
        QVERIFY(raw->isExpanded(CameraRawGroup::Light) && raw->isExpanded(CameraRawGroup::Grading));
        QVERIFY(!raw->isExpanded(CameraRawGroup::Detail));
        // A slider edits the grade, and the section's reset puts it back.
        AdjustmentSlider* exposure = nullptr;
        for (AdjustmentSlider* slider : raw->findChildren<AdjustmentSlider*>())
            if (slider->accessibleName() == QStringLiteral("Exposure")) exposure = slider;
        QVERIFY(exposure);
        emit exposure->edited(0.8);
        QTest::qWait(20);
        QCOMPARE(session().adjustmentEdit()->settings.filter.cameraRaw.exposure, 0.8);
        QToolButton* reset = nullptr;
        for (QToolButton* button : raw->findChildren<QToolButton*>(QStringLiteral("CameraRawReset")))
            if (button->accessibleName() == QStringLiteral("Reset Light")) reset = button;
        QVERIFY(reset && reset->isVisible());
        shoot(panel, "camera-raw-panel");
        reset->click();
        QTest::qWait(20);
        QCOMPARE(session().adjustmentEdit()->settings.filter.cameraRaw.exposure, 0.0);
        QVERIFY(!reset->isVisible());
        // On the canvas: the pointer reads out its color, the white balance eyedropper neutralizes the clicked pixel,
        // and a drag with Draw Guides places a guide.
        CanvasView* canvas = window_->canvas();
        const QPoint corner = canvas->viewPoint(QPointF(380, 280)).toPoint();
        QTest::mouseMove(canvas, corner);
        QVERIFY(session().adjustmentEdit()->cameraRaw.readout.has_value());
        session().updateCameraRawView([](CameraRawView& v) { v.samplesWhiteBalance = true; });
        QTest::mouseClick(canvas, Qt::LeftButton, {}, corner);
        QTest::qWait(20);
        QVERIFY(session().adjustmentEdit()->settings.filter.cameraRaw.temperature < 0);
        session().updateCameraRawView([](CameraRawView& v) { v.samplesWhiteBalance = false, v.drawingGuide = true; });
        const QPoint from = canvas->viewPoint(QPointF(60, 40)).toPoint(), to = canvas->viewPoint(QPointF(80, 260)).toPoint();
        QTest::mousePress(canvas, Qt::LeftButton, {}, from);
        QTest::mouseMove(canvas, to);
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, to);
        QTest::qWait(20);
        QCOMPARE(session().adjustmentEdit()->settings.filter.cameraRaw.geometry.guides.size(), size_t(1));
        QCOMPARE(session().adjustmentEdit()->settings.filter.cameraRaw.geometry.upright, CameraRawUpright::Guided);
        shoot(window_.get(), "camera-raw-window");
        // Every section opens and lays out.
        for (int group = 0; group < cameraRawGroupCount; ++group) raw->setExpanded(CameraRawGroup(group), true);
        session().updateCameraRawView([](CameraRawView& v) { v.pointCurve = true, v.mixerPage = 2; });
        QTest::qWait(20);
        panel->resize(panel->width(), 4000);
        panel->setFixedHeight(4000);
        QTest::qWait(20);
        shoot(panel, "camera-raw-sections");
        AdjustmentSettings warm = session().adjustmentEdit()->settings;
        warm.filter.cameraRaw.temperature = 30;
        session().updateAdjustment(warm, true);
        panel->accept();
        QTest::qWait(10);
        QCOMPARE(session().history().undoLabel(), QString("Camera Raw Filter"));
    }

    void selectSubjectOutlinesTheCutOut() {
        // A cut-out figure on a transparent canvas: its transparency is the subject without a model.
        session().edit("Hide", [&](Document& doc) {
            for (Layer& layer : doc.layers) layer.visible = false;
        });
        const QUuid id = addPixels(session(), "Figure", QRectF(0, 0, 400, 300), QColor(0, 0, 0, 0));
        session().edit("Figure", [&](Document& doc) {
            QImage& image = doc.layer(id)->image;
            image.fill(Qt::transparent);
            QPainter(&image).fillRect(QRect(100, 50, 120, 150), QColor(200, 90, 60));
        });
        auto* action = window_->findChild<QAction*>(QStringLiteral("select.subject"));
        QVERIFY(action);
        QCOMPARE(action->shortcut(), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_A));
        QSignalSpy done(&session(), &EditorSession::subjectSelected);
        action->trigger();
        QTRY_COMPARE(done.count(), 1);
        QVERIFY(session().selection());
        QCOMPARE(session().selection()->path.boundingRect(), QRectF(100, 50, 120, 150));
        QCOMPARE(session().history().undoLabel(), QString("Select Subject"));
    }

    void contentAwareFillFromTheEditMenu() {
        const QUuid id = addPixels(session(), "Photo", QRectF(0, 0, 400, 300), QColor(90, 140, 200));
        session().edit("Spot", [&](Document& doc) {
            QPainter painter(&doc.layer(id)->image);
            for (int x = 0; x < 400; x += 20) painter.fillRect(QRect(x, 0, 10, 300), QColor(250, 220, 90));
            painter.fillRect(QRect(180, 120, 40, 40), Qt::red);
        });
        auto* fill = window_->findChild<QAction*>(QStringLiteral("edit.contentAwareFill"));
        QVERIFY(fill);
        QCOMPARE(fill->shortcut(), QKeySequence(Qt::SHIFT | Qt::Key_Backspace));
        QVERIFY(!fill->isEnabled());
        Selection selection;
        selection.path.addRect(QRectF(170, 110, 60, 60));
        session().setSelection(selection, QStringLiteral("Select"));
        QVERIFY(fill->isEnabled());
        fill->trigger();
        AdjustmentPanel* panel = window_->adjustmentPanel();
        QVERIFY(panel);
        QCOMPARE(panel->kind(), AdjustmentKind::ContentAwareFill);
        QVERIFY(!panel->findChild<QLabel*>(QStringLiteral("FilterFailure"))->isVisible());
        window_->canvas()->fit(true);
        QTest::qWait(20);
        shoot(window_.get(), "content-aware-fill-window");
        shoot(panel, "contentawarefill-panel");
        panel->accept();
        QTest::qWait(10);
        QCOMPARE(session().history().undoLabel(), QString("Content-Aware Fill"));
        const QColor middle = session().document()->layer(id)->image.pixelColor(200, 140);
        QVERIFY(!(middle.red() > 200 && middle.green() < 100));
    }

    void progressiveBlurAndRGBSplitOnTheCanvas() {
        const QUuid id = addPixels(session(), "Photo", QRectF(0, 0, 400, 300), QColor(90, 140, 200));
        session().edit("Stripes", [&](Document& doc) {
            QImage& image = doc.layer(id)->image;
            QPainter painter(&image);
            for (int x = 0; x < 400; x += 20) painter.fillRect(QRect(x, 0, 10, 300), QColor(250, 220, 90));
        });
        window_->canvas()->fit(true);
        window_->beginAdjustment(AdjustmentKind::ProgressiveBlur);
        AdjustmentPanel* panel = window_->adjustmentPanel();
        QVERIFY(panel);
        // It opens with a line down the layer; dragging on the canvas draws a new one, sharp where it starts.
        QVERIFY(session().adjustmentEdit()->settings.filter.progressiveStart);
        QTest::mousePress(window_->canvas(), Qt::LeftButton, {}, window_->canvas()->viewPoint(QPointF(200, 280)).toPoint());
        QTest::mouseMove(window_->canvas(), window_->canvas()->viewPoint(QPointF(200, 40)).toPoint());
        QTest::mouseRelease(window_->canvas(), Qt::LeftButton, {}, window_->canvas()->viewPoint(QPointF(200, 40)).toPoint());
        const FilterSettings& f = session().adjustmentEdit()->settings.filter;
        QVERIFY(std::abs(f.progressiveStart->y() - 280) < 2);
        QVERIFY(std::abs(f.progressiveEnd->y() - 40) < 2);
        QTest::qWait(20);
        shoot(window_.get(), "progressive-blur-window");
        shoot(panel, "progressiveblur-panel");
        panel->accept();
        QTest::qWait(10);
        QCOMPARE(session().history().undoLabel(), QString("Progressive Blur"));
        session().undo();

        window_->beginAdjustment(AdjustmentKind::RGBSplit);
        panel = window_->adjustmentPanel();
        QVERIFY(panel);
        auto* shape = panel->findChild<SegmentedControl*>(QStringLiteral("FilterShape"));
        QVERIFY(shape);
        emit shape->picked(1);
        QVERIFY(session().adjustmentEdit()->settings.filter.rgbSplitRadial);
        QTest::mouseClick(window_->canvas(), Qt::LeftButton, {}, window_->canvas()->viewPoint(QPointF(100, 100)).toPoint());
        QVERIFY(std::abs(session().adjustmentEdit()->settings.filter.rgbSplitCenter->x() - 100) < 2);
        QTest::qWait(20);
        shoot(window_.get(), "rgb-split-window");
        shoot(panel, "rgbsplit-panel");
        // Split to Layers closes the panel and splits the layer it was on.
        auto* split = panel->findChild<QPushButton*>(QStringLiteral("SplitToLayers"));
        QVERIFY(split);
        split->click();
        QTest::qWait(10);
        QVERIFY(!session().adjustmentEdit());
        QCOMPARE(session().history().undoLabel(), QString("Split Channels"));
        QCOMPARE(session().activeLayer()->name, QString("Red"));
    }

    void keyboardShortcutsCanBeChanged() {
        QSettings().remove(QLatin1String(Shortcuts::settingsKey));
        const auto find = [](Shortcuts& shortcuts, const QString& id) -> const Shortcuts::Entry* {
            for (const Shortcuts::Entry& entry : shortcuts.entries())
                if (entry.id == id) return &entry;
            return nullptr;
        };
        Shortcuts& shortcuts = window_->shortcuts();
        const Shortcuts::Entry* undo = find(shortcuts, "Menus:Edit/Undo");
        const Shortcuts::Entry* brush = find(shortcuts, "Canvas & Layers:Brush Tool");
        QVERIFY(undo && brush && find(shortcuts, "Menus:Edit/Keyboard Shortcuts"));
        QCOMPARE(undo->action->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_Z));
        QCOMPARE(brush->action->shortcut(), QKeySequence(Qt::Key_B));
        QVERIFY(shortcuts.problem({}).isEmpty());

        bool opened = false;
        window_->shortcutsDialogHook_ = [&](ShortcutsDialog* dialog) {
            opened = true;
            dialog->record("Menus:Edit/Undo", QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_U));
            // Ctrl+Alt+U twice is a conflict; Save holds back until it's resolved.
            dialog->record("Canvas & Layers:Brush Tool", QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_U));
            QVERIFY(!dialog->findChild<QLabel*>("Warning")->text().isEmpty());
            dialog->saveChanges();
            QCOMPARE(window_->shortcuts().overrides().size(), 0);
            dialog->record("Canvas & Layers:Brush Tool", QKeySequence());
            QVERIFY(dialog->findChild<QLabel*>("Warning")->text().isEmpty());
            dialog->saveChanges();
        };
        window_->editShortcuts();
        window_->shortcutsDialogHook_ = nullptr;
        QVERIFY(opened);
        QCOMPARE(undo->action->shortcut(), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_U));
        QVERIFY(brush->action->shortcuts().isEmpty());

        // A new window reads them back.
        Shortcuts again;
        again.attach(window_.get());
        QCOMPARE(again.overrides().value("Menus:Edit/Undo"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_U));
        QVERIFY(again.overrides().contains("Canvas & Layers:Brush Tool"));
        QVERIFY(again.overrides().value("Canvas & Layers:Brush Tool").isEmpty());

        // Restore Defaults, saved.
        window_->shortcutsDialogHook_ = [&](ShortcutsDialog* dialog) {
            for (QPushButton* button : dialog->findChildren<QPushButton*>())
                if (button->text() == "Restore Defaults") button->click();
            dialog->saveChanges();
        };
        window_->editShortcuts();
        window_->shortcutsDialogHook_ = nullptr;
        QCOMPARE(undo->action->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_Z));
        QCOMPARE(brush->action->shortcut(), QKeySequence(Qt::Key_B));
        QSettings().remove(QLatin1String(Shortcuts::settingsKey));
    }

    void updatesComeFromTheFeed() {
        const auto feed = [](const QByteArray& sha) {
            return QByteArray(
                "<?xml version=\"1.0\"?><rss version=\"2.0\" xmlns:sparkle=\"http://www.andymatuschak.org/xml-namespaces/sparkle\"><channel>"
                "<item><title>Old</title><sparkle:version>0.0.9</sparkle:version>"
                "<enclosure url=\"https://example.com/old.exe\" length=\"5\" sparkle:os=\"windows\" sparkle:sha256=\"" + sha + "\"/></item>"
                "<item><title>New</title><sparkle:version>99.1</sparkle:version><sparkle:shortVersionString>99.1 beta</sparkle:shortVersionString>"
                "<changes>Faster brushes\n\nNew filters</changes>"
                "<enclosure url=\"https://example.com/new.exe\" length=\"5\" sparkle:os=\"windows\" sparkle:sha256=\"" + sha + "\"/></item>"
                "<item><title>Newest elsewhere</title><sparkle:version>100</sparkle:version>"
                "<enclosure url=\"https://example.com/n.AppImage\" length=\"5\" sparkle:os=\"linux\" sparkle:sha256=\"" + sha + "\"/></item>"
                "<item><title>Unsafe</title><sparkle:version>101</sparkle:version>"
                "<enclosure url=\"http://example.com/u.exe\" length=\"5\" sparkle:os=\"windows\" sparkle:sha256=\"" + sha + "\"/></item>"
                "</channel></rss>");
        };
        const QByteArray sha = QCryptographicHash::hash("hello", QCryptographicHash::Sha256).toHex();
        const auto item = Updater::newest(feed(sha), "0.1.0", "windows");
        QVERIFY(item);
        QCOMPARE(item->version, QString("99.1"));
        QCOMPARE(item->shownVersion, QString("99.1 beta"));
        QCOMPARE(item->changes, QStringList({"Faster brushes", "New filters"}));
        QCOMPARE(item->download, QUrl("https://example.com/new.exe"));
        QCOMPARE(Updater::newest(feed(sha), "0.1.0", "linux")->version, QString("100"));
        QVERIFY(!Updater::newest(feed(sha), "100.0", "windows"));
        QVERIFY(!Updater::newest(feed("short"), "0.1.0", "windows"));

        QTemporaryDir folder;
        QFile file(folder.filePath("new.exe"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("hello");
        file.close();
        QVERIFY(Updater::matches(file.fileName(), *item));
        UpdateItem other = *item;
        other.sha256 = QByteArray(64, 'a');
        QVERIFY(!Updater::matches(file.fileName(), other));

        // Offered with what's new; Skip keeps a quiet check quiet about that version; nothing new says so.
        QSettings().remove("updates");
        Updater* updater = window_->updater();
        QString notice;
        int offers = 0;
        updater->notice_ = [&](const QString& text) { notice = text; };
        updater->answer_ = [&](const UpdateItem&) { ++offers; return Updater::Choice::Skip; };
        const QByteArray platformFeed = feed(sha).replace("sparkle:os=\"windows\"", "sparkle:os=\"" + Updater::systemName().toLatin1() + "\"");
        updater->checkNow(platformFeed);
        QCOMPARE(offers, 1);
        QVERIFY(updater->lastOffer_);
        QCOMPARE(QSettings().value("updates/skippedVersion").toString(), updater->lastOffer_->version);
        updater->checkNow(QByteArray("<rss/>"));
        QVERIFY(notice.contains("newest version"));
        QVERIFY(updater->checksAutomatically());
        // Two channels, Stable from main and Experimental from its branch, each with its own feed. After a switch
        // the new channel's newest build is offered even when it is older than this copy (going back to Stable),
        // once; after that only newer ones are.
        const QList<UpdateChannel>& channels = Updater::channels();
        QCOMPARE(channels.size(), 2);
        QCOMPARE(channels[0].id, QString("stable"));
        QCOMPARE(channels[0].branch, QString("main"));
        QCOMPARE(channels[1].id, QString("experimental"));
        QCOMPARE(channels[1].branch, QString("experimental"));
        QVERIFY(channels[0].feed != channels[1].feed);
        QSettings().remove("updates");
        QCOMPARE(Updater::channel().id, QString(PE_UPDATE_CHANNEL).isEmpty() ? QString("stable") : QString(PE_UPDATE_CHANNEL));
        updater->setChannel("experimental");
        QCOMPARE(Updater::channel().id, QString("experimental"));
        QCOMPARE(updater->feed(), QUrl(channels[1].feed));
        updater->setChannel("stable");
        QCOMPARE(updater->feed(), QUrl(channels[0].feed));
        QVERIFY(Updater::switchingChannel());
        const QByteArray stableFeed = "<rss xmlns:sparkle=\"http://www.andymatuschak.org/xml-namespaces/sparkle\"><channel>"
                                      "<item><sparkle:version>2.0</sparkle:version><enclosure url=\"https://example.com/s.exe\" length=\"5\" "
                                      "sparkle:os=\"" + Updater::systemName().toLatin1() + "\" sparkle:sha256=\"" + sha + "\"/></item></channel></rss>";
        QVERIFY(!Updater::newest(stableFeed, "2.0.57", Updater::systemName()));
        QCOMPARE(Updater::newest(stableFeed, "2.0.57", Updater::systemName(), true)->version, QString("2.0"));
        QVERIFY(!Updater::newest(stableFeed, "2.0", Updater::systemName(), true));
        offers = 0;
        QString offered;
        updater->answer_ = [&](const UpdateItem& offer) { ++offers; offered = offer.version; return Updater::Choice::Later; };
        updater->checkNow(platformFeed);
        QCOMPARE(offers, 1);
        QVERIFY(!Updater::switchingChannel());
        // Settings › Updates lists the channels with their branch, the followed one picked.
        auto* settings = new SettingsDialog(&window_->shortcuts(), updater, window_.get());
        auto* stable = settings->findChild<QRadioButton*>("UpdateChannel_stable");
        auto* experimental = settings->findChild<QRadioButton*>("UpdateChannel_experimental");
        QVERIFY(stable && experimental);
        QVERIFY(stable->isChecked());
        experimental->setChecked(true);
        QCOMPARE(Updater::channel().id, QString("experimental"));
        QVERIFY(Updater::switchingChannel());
        settings->showPage(2);
        settings->show();
        shoot(settings, "settings-updates");
        delete settings;
        updater->notice_ = nullptr;
        updater->answer_ = nullptr;
        QSettings().remove("updates");
        updater->setFeed(QUrl(Updater::channel().feed));
        // This build has no feed, so the menu says so instead of reaching out.
        if (updater->feed().isEmpty()) {
            updater->notice_ = [&](const QString& text) { notice = text; };
            updater->checkNow();
            QVERIFY(notice.contains("aren’t set up"));
            updater->notice_ = nullptr;
        }
    }

    void updateShowsWhatsNewSinceTheInstalledVersion() {
        // Three builds newer than the installed one: the offer carries all their changes, newest first, each once,
        // and the link to the newest release's notes. An older build's changes stay out.
        const QByteArray sha = QCryptographicHash::hash("hello", QCryptographicHash::Sha256).toHex();
        const auto build = [&](const char* version, const char* changes) {
            return QByteArray("<item><sparkle:version>") + version + "</sparkle:version><changes>" + changes + "</changes>"
                   "<sparkle:releaseNotesLink>https://example.com/notes/" + version + "</sparkle:releaseNotesLink>"
                   "<enclosure url=\"https://example.com/" + version + ".exe\" length=\"5\" sparkle:os=\"windows\" sparkle:sha256=\"" + sha + "\"/></item>";
        };
        const QByteArray feed = "<rss xmlns:sparkle=\"http://www.andymatuschak.org/xml-namespaces/sparkle\"><channel>"
                                + build("0.1.0.130", "New: Liquify filter\nFixed: Crash when closing a tab")
                                + build("0.1.0.125", "Improved: Faster brush strokes\nFixed: Crash when closing a tab")
                                + build("0.1.0.121", "Older build without a word")
                                + build("0.1.0.120", "New: Already installed") + "</channel></rss>";
        const auto item = Updater::newest(feed, "0.1.0.120", "windows");
        QVERIFY(item);
        QCOMPARE(item->version, QString("0.1.0.130"));
        QCOMPARE(item->builds, 3);
        QCOMPARE(item->changes, QStringList({"New: Liquify filter", "Fixed: Crash when closing a tab",
                                             "Improved: Faster brush strokes", "Older build without a word"}));
        QCOMPARE(item->notesLink, QUrl("https://example.com/notes/0.1.0.130"));
        // A channel switch shows only the offered build's own notes.
        QCOMPARE(Updater::newest(feed, "0.1.0.200", "windows", true)->builds, 1);

        // Sorted into New, Improved and Fixed; a line without a kind is New.
        const QList<ReleaseNote> notes = Updater::releaseNotes(item->changes);
        QCOMPARE(notes.size(), 4);
        QCOMPARE(notes[0].kind, ReleaseNote::Kind::New);
        QCOMPARE(notes[0].text, QString("Liquify filter"));
        QCOMPARE(notes[1].text, QString("Older build without a word"));
        QCOMPARE(notes[2].kind, ReleaseNote::Kind::Improved);
        QCOMPARE(notes[3].kind, ReleaseNote::Kind::Fixed);
        QCOMPARE(notes[3].text, QString("Crash when closing a tab"));

        // The window: what's new listed, the extra lines behind Show all, and each button answering.
        UpdateItem many = *item;
        for (int i = 0; i < 8; ++i) many.changes.append(QString("Fixed: Problem %1").arg(i));
        auto* dialog = new UpdateDialog(many, "0.1.0.120", "Experimental", false, false, window_.get());
        QCOMPARE(dialog->findChildren<QLabel*>("UpdateNote").size(), 12);
        auto* showAll = dialog->findChild<QPushButton*>("UpdateShowAll");
        QVERIFY(showAll);
        QVERIFY(dialog->findChild<QPushButton*>("UpdateNotesLink"));
        QVERIFY(dialog->findChild<QLabel*>("UpdateBuilds"));
        dialog->show();
        QApplication::processEvents();
        int visible = 0;
        for (QLabel* note : dialog->findChildren<QLabel*>("UpdateNote")) visible += note->isVisible();
        QCOMPARE(visible, Theme::size("size.update.collapsed"));
        shoot(dialog, "update-offer");
        showAll->click();
        visible = 0;
        for (QLabel* note : dialog->findChildren<QLabel*>("UpdateNote")) visible += note->isVisible();
        QCOMPARE(visible, 12);
        dialog->findChild<QPushButton*>("UpdateSkip")->click();
        QCOMPARE(dialog->choice(), Updater::Choice::Skip);
        delete dialog;
        dialog = new UpdateDialog(*item, "0.1.0.120", "Experimental", false, true, window_.get());
        QVERIFY(!dialog->findChild<QPushButton*>("UpdateShowAll"));
        QVERIFY(dialog->installsAutomatically());
        dialog->findChild<QPushButton*>("PrimaryButton")->click();
        QCOMPARE(dialog->choice(), Updater::Choice::Install);
        delete dialog;
        UpdateItem bare = *item;
        bare.changes.clear();
        bare.builds = 1;
        dialog = new UpdateDialog(bare, "0.1.0.120", "Experimental", false, false, window_.get());
        QVERIFY(dialog->findChild<QLabel*>("UpdateNoNotes"));
        QVERIFY(!dialog->findChild<QLabel*>("UpdateBuilds"));
        dialog->findChild<QPushButton*>("UpdateLater")->click();
        QCOMPARE(dialog->choice(), Updater::Choice::Later);
        delete dialog;
    }

    void statusBarShowsTheSelectionsSize() {
        auto* status = window_->findChild<StatusBar*>();
        QVERIFY(status);
        Selection selection;
        selection.path.addRect(QRectF(10, 20, 50, 30));
        session().setSelection(selection, "Select");
        QApplication::processEvents();
        QCOMPARE(status->measure(), QString("Selection 50 × 30 px"));
        session().featherSelection(4);
        QVERIFY(status->measure().contains("Feather"));
        session().setSelection(std::nullopt, "Deselect");
        QVERIFY(status->measure().isEmpty());
    }

    void layersExportAsTrimmedPngs() {
        const QUuid a = addPixels(session(), "Left", QRectF(0, 0, 50, 40), Qt::red);
        const QUuid b = addPixels(session(), "Left", QRectF(100, 100, 20, 30), Qt::blue);
        QTemporaryDir folder;
        window_->exportLayerPath_ = folder.path();
        session().selectLayers({a, b}, b);
        window_->exportLayers();
        window_->exportLayerPath_.clear();
        // Top first: the upper layer keeps the name; the lower is numbered.
        QCOMPARE(QImage(folder.filePath("Left.png")).size(), QSize(20, 30));
        QCOMPARE(QImage(folder.filePath("Left 2.png")).size(), QSize(50, 40));
    }

    void cmykProofsOnTheCanvasAndExports() {
        QStandardPaths::setTestModeEnabled(true);
        QDir(Cmyk::loadedFolder()).removeRecursively();
        addPixels(session(), "Red", QRectF(0, 0, 200, 300), Qt::red);
        QTest::qWait(20);
        CanvasView* canvas = window_->canvas();
        const QPoint onRed = canvas->rect().center() - QPoint(20, 0);
        const QColor before = canvas->grab().toImage().pixelColor(onRed * canvas->devicePixelRatio());
        QVERIFY2(before.red() > 240 && before.green() < 20, qPrintable(before.name()));
        // View › CMYK › Profile › Load Profile… takes a printer's profile and chooses it.
        QTemporaryDir folder;
        const QString path = folder.filePath("Press.icc");
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(testing::cmykProfile("Press"));
        }
        window_->cmykProfilePathHook_ = [&] { return path; };
        window_->loadCmykProfile();
        QCOMPARE(session().proofProfile()->name, QString("Press"));
        // Proof Colors: the red as printing gives it back, and a pill saying so.
        auto* proof = window_->findChild<QAction*>("proofColorsAction");
        QVERIFY(proof);
        proof->trigger();
        QVERIFY(session().proofsColors());
        QTRY_COMPARE(window_->canvasPills()->titles(), QStringList{"CMYK Proof"});
        QTest::qWait(20);
        const QColor proofed = canvas->grab().toImage().pixelColor(onRed * canvas->devicePixelRatio());
        QVERIFY2(proofed.red() < 240 && proofed.green() > 20, qPrintable(proofed.name()));
        // Gamut Warning over it marks the red gray.
        window_->findChild<QAction*>("gamutWarningAction")->trigger();
        QTRY_COMPARE(window_->canvasPills()->titles(), (QStringList{"CMYK Proof", "CMYK Gamut Warning"}));
        QTest::qWait(20);
        QCOMPARE(canvas->grab().toImage().pixelColor(onRed * canvas->devicePixelRatio()), QColor(128, 128, 128));
        shoot(window_.get(), "cmyk-proof");
        // A pill's button leaves that view.
        auto* pills = window_->canvasPills();
        pills->findChildren<QToolButton*>("CanvasPillClose").first()->click();
        QVERIFY(!session().proofsColors());
        QTRY_COMPARE(window_->canvasPills()->titles(), QStringList{"CMYK Gamut Warning"});
        session().setShowsGamutWarning(false);
        QTRY_VERIFY(!window_->canvasPills()->isVisible());
        QTest::qWait(20);
        QCOMPARE(canvas->grab().toImage().pixelColor(onRed * canvas->devicePixelRatio()), before);
        // Export As: CMYK through the profile, named under the settings.
        window_->exportPathChooser_ = [&](ExportFormat format) { return folder.filePath("Out." + exportFormatExtension(format)); };
        bool checked = false;
        QTimer::singleShot(0, this, [&] {
            ExportDialog* dialog = window_->exportDialog();
            QVERIFY(dialog);
            dialog->setFormat(ExportFormat::TIFF);
            auto* color = dialog->findChild<QPushButton*>("ExportColor");
            QVERIFY(color && color->isVisible());
            QCOMPARE(color->text(), QString("RGB"));
            dialog->setCmyk(true);
            QCOMPARE(color->text(), QString("CMYK"));
            QVERIFY(dialog->settings().cmyk);
            QVERIFY(dialog->findChild<QToolButton*>("ExportBackground")->isVisible());
            QTRY_VERIFY(dialog->isReady());
            bool named = false;
            for (auto* label : dialog->findChildren<QLabel*>())
                if (label->text() == QStringLiteral("CMYK – Press")) named = true;
            QVERIFY(named);
            shoot(dialog, "export-cmyk");
            // PNG has no CMYK.
            dialog->setFormat(ExportFormat::PNG);
            QVERIFY(!dialog->settings().cmyk);
            QVERIFY(!color->isVisible());
            dialog->setFormat(ExportFormat::JPEG);
            QVERIFY(dialog->settings().cmyk);
            QTRY_VERIFY(dialog->isReady());
            checked = true;
            dialog->findChildren<QPushButton*>("PrimaryButton").first()->click();
        });
        window_->exportAs();
        QVERIFY(checked);
        QFile written(folder.filePath("Out.jpg"));
        QVERIFY(written.open(QIODevice::ReadOnly));
        QVERIFY(written.readAll().contains("ICC_PROFILE"));
        QDir(Cmyk::loadedFolder()).removeRecursively();
    }

#ifdef PE_HAS_MULTIMEDIA
    void moviesComeInAsFramesToPick() {
        // Two seconds: red, then blue.
        QTemporaryDir folder;
        const QString movie = folder.filePath("Clip.mp4");
        QVERIFY(QFile::copy(QStringLiteral(PE_TEST_DATA "/movie.mp4"), movie));
        QSettings().setValue(MovieTimeline::mutedKey, true);
        window_->openPaths({movie});
        const Layer* layer = session().activeLayer();
        QVERIFY(layer);
        QCOMPARE(layer->name, QString("Clip"));
        QCOMPARE(layer->image.size(), QSize(64, 48));
        QVERIFY2(layer->image.pixelColor(32, 24).red() > 200, qPrintable(layer->image.pixelColor(32, 24).name()));
        auto link = Movie::link(*layer);
        QVERIFY(link);
        QVERIFY(std::abs(link->duration - 2.0) < 0.15);
        QCOMPARE(link->seconds, 0.0);
        QCOMPARE(link->path(), QFileInfo(movie).absoluteFilePath());
        MovieTimeline* timeline = window_->movieTimeline();
        QVERIFY(timeline);
        QTRY_VERIFY(timeline->isVisible());
        shoot(window_.get(), "movie-timeline");
        // Picking a frame: blue at 1.5 s, one step.
        const QUuid id = layer->id;
        timeline->seek(1.5);
        QTRY_COMPARE_WITH_TIMEOUT(session().history().undoLabel(), QString("Select Movie Frame"), 10000);
        layer = session().document()->layer(id);
        QVERIFY2(layer->image.pixelColor(32, 24).blue() > 200, qPrintable(layer->image.pixelColor(32, 24).name()));
        QCOMPARE(Movie::link(*layer)->seconds, 1.5);
        QCOMPARE(timeline->slider()->value(), 1500);
        // Grab Frame: a still above it, named for the time.
        timeline->grab();
        QCOMPARE(session().history().undoLabel(), QString("Grab Movie Frame"));
        const int index = session().document()->indexOf(id);
        const Layer& still = session().document()->layers[index + 1];
        QCOMPARE(still.name, QString("Clip · 0:01.50"));
        QVERIFY(!Movie::link(still));
        // Saved and opened again, the link comes back.
        const QString project = folder.filePath("Movie.comp");
        session().selectLayers({id}, id);
        QCOMPARE(session().save(project), QString());
        EditorSession reopened;
        QCOMPARE(reopened.open(project), QString());
        const auto kept = Movie::link(*reopened.document()->layer(id));
        QVERIFY(kept);
        QCOMPARE(kept->seconds, 1.5);
        QCOMPARE(kept->path(), QFileInfo(movie).absoluteFilePath());
        // Played to the end, the last frame is chosen.
        timeline->setPlaying(true);
        QTRY_VERIFY_WITH_TIMEOUT(timeline->isPlaying(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!timeline->isPlaying(), 10000);
        QTRY_VERIFY2_WITH_TIMEOUT(Movie::link(*session().document()->layer(id))->seconds > 1.8, qPrintable(QString::number(Movie::link(*session().document()->layer(id))->seconds) + timeline->failure() + session().history().undoLabel()), 10000);
        // Moved away: it can't be followed, and Relink… finds it again.
        const QString moved = folder.filePath("Moved.mp4");
        timeline->release();
        bool renamed = false;
        QTRY_VERIFY(renamed || (renamed = QFile::rename(movie, moved)));
        timeline->seek(0.2);
        QTRY_VERIFY(timeline->failure().contains("relink"));
        timeline->relinkPathHook = [&] { return moved; };
        timeline->relink();
        QCOMPARE(session().history().undoLabel(), QString("Relink Movie"));
        QCOMPARE(Movie::link(*session().document()->layer(id))->path(), QFileInfo(moved).absoluteFilePath());
        QVERIFY(timeline->failure().isEmpty());
    }
#endif

    void rawFilesOpenDevelopFirst() {
        if (!ImageImport::canReadRaw()) QSKIP("This build can't read camera RAW files.");
        const QString path = QStringLiteral(PE_TEST_DATA "/raw.dng");
        const auto asShot = RawDevelop::asShot(path);
        QVERIFY(asShot);
        if (RawDevelop::develop(path, *asShot).isNull()) QSKIP("This system's RAW codec can't read DNG.");
        const int layers = session().document() ? int(session().document()->layers.size()) : 0;
        // Cancel: nothing comes in.
        window_->rawDevelopHook = [](RawDevelopDialog& dialog) { dialog.done(QDialog::Rejected); };
        QCOMPARE(window_->importFile(path), QString());
        QCOMPARE(session().document() ? int(session().document()->layers.size()) : 0, layers);
        // Brighter by a stop, seen in the preview first, then imported so.
        int shownGreen = 0;
        window_->rawDevelopHook = [&](RawDevelopDialog& dialog) {
            QTRY_VERIFY(dialog.isPreviewReady());
            const int before = dialog.previewImage().pixelColor(dialog.previewImage().width() / 6, dialog.previewImage().height() / 2).green();
            RawDevelop::Settings settings = dialog.settings();
            settings.exposure = 1;
            dialog.setSettings(settings);
            auto* reset = dialog.findChild<QPushButton*>(QStringLiteral("RawReset"));
            QVERIFY(reset && reset->isEnabled());
            QTRY_VERIFY(dialog.isPreviewReady());
            shownGreen = dialog.previewImage().pixelColor(dialog.previewImage().width() / 6, dialog.previewImage().height() / 2).green();
            QVERIFY(shownGreen > before + 25);
            dialog.show();
            shoot(&dialog, "raw-develop");
            dialog.done(QDialog::Accepted);
        };
        QCOMPARE(window_->importFile(path), QString());
        QVERIFY(shownGreen > 0);
        const Layer* layer = session().activeLayer();
        QVERIFY(layer);
        QCOMPARE(layer->name, QString("raw"));
        QVERIFY(std::abs(layer->image.pixelColor(10, 20).green() - shownGreen) <= 6);
        QVERIFY(!session().adjustmentEdit());
        // Camera Raw…: imported, then on into the Camera Raw filter.
        window_->rawDevelopHook = [](RawDevelopDialog& dialog) {
            auto* cameraRaw = dialog.findChild<QPushButton*>(QStringLiteral("RawCameraRaw"));
            QVERIFY(cameraRaw);
            cameraRaw->click();
        };
        QCOMPARE(window_->importFile(path), QString());
        QTRY_VERIFY(session().adjustmentEdit() && session().adjustmentEdit()->settings.kind == AdjustmentKind::CameraRaw);
        session().cancelAdjustment();
        window_->rawDevelopHook = nullptr;
    }

    void recentProjectsAreListed() {
        QTemporaryDir folder;
        const QString project = folder.filePath("Poster.comp");
        QCOMPARE(session().save(project), QString());
        window_->openPaths({project});
        auto* recent = window_->findChild<QMenu*>("openRecentMenu");
        QVERIFY(recent);
        emit recent->aboutToShow();
        QCOMPARE(recent->actions().first()->text(), QString("Poster"));
        // Gone from disk, gone from the menu; Clear Menu empties it.
        const QString other = folder.filePath("Gone.comp");
        QCOMPARE(session().save(other), QString());
        window_->openPaths({other});
        QDir(other).removeRecursively();
        emit recent->aboutToShow();
        QCOMPARE(recent->actions().first()->text(), QString("Poster"));
        recent->actions().last()->trigger();
        emit recent->aboutToShow();
        QCOMPARE(recent->actions().size(), 2); // The separator and a disabled Clear Menu.
        QVERIFY(!recent->actions().last()->isEnabled());
    }

    void colorRangeSelectsPickedColors() {
        // Red left, blue right, a green square in the blue.
        addPixels(session(), "Red", QRectF(0, 0, 200, 300), QColor(220, 30, 30));
        addPixels(session(), "Blue", QRectF(200, 0, 200, 300), QColor(30, 60, 220));
        addPixels(session(), "Green", QRectF(260, 100, 60, 60), QColor(40, 200, 60));
        CanvasView* canvas = window_->canvas();
        canvas->fit(true);
        auto* item = window_->findChild<QAction*>("select.colorRange");
        QVERIFY(item);
        QVERIFY(item->isEnabled());
        item->trigger();
        ColorRangePanel* panel = window_->colorRangePanel();
        QVERIFY(panel && panel->isVisible() && session().colorRange());
        QVERIFY(!item->isEnabled() || !session().canSelectColorRange());
        QVERIFY(!session().selection());
        // A click picks red: the left half.
        QTest::mouseClick(canvas, Qt::LeftButton, {}, canvas->viewPoint(QPointF(100, 150)).toPoint());
        QVERIFY(session().selection());
        QCOMPARE(session().selection()->path.boundingRect(), QRectF(0, 0, 200, 300));
        // Shift adds blue: everything but the green square, which Alt-click on blue then takes away again.
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::ShiftModifier, canvas->viewPoint(QPointF(350, 50)).toPoint());
        QCOMPARE(session().selection()->path.boundingRect(), QRectF(0, 0, 400, 300));
        QVERIFY(!session().selection()->path.contains(QPointF(290, 130)));
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::AltModifier, canvas->viewPoint(QPointF(350, 50)).toPoint());
        QCOMPARE(session().selection()->path.boundingRect(), QRectF(0, 0, 200, 300));
        // Invert: all but red.
        panel->findChild<QCheckBox*>("ColorRangeInvert")->setChecked(true);
        QCOMPARE(session().selection()->path.boundingRect(), QRectF(200, 0, 200, 300));
        auto* fuzziness = panel->findChild<AdjustmentSlider*>("ColorRangeFuzziness");
        QVERIFY(fuzziness);
        fuzziness->field()->setText("200");
        emit fuzziness->field()->editingFinished();
        QCOMPARE(session().colorRange()->fuzziness, 200.0);
        // Every color is then near the blue taken away too, so nothing matches and Invert selects it all.
        QCOMPARE(session().selection()->path.boundingRect(), QRectF(0, 0, 400, 300));
        fuzziness->field()->setText("40");
        emit fuzziness->field()->editingFinished();
        QCOMPARE(session().selection()->path.boundingRect(), QRectF(200, 0, 400 - 200, 300));
        QVERIFY(!panel->findChild<QLabel*>("ColorRangePreview")->pixmap().isNull());
        QTest::qWait(30);
        shoot(window_.get(), "color-range");
        panel->findChild<QCheckBox*>("ColorRangeInvert")->setChecked(false);
        // OK makes it one step, which undo takes back.
        panel->findChild<QPushButton*>("PrimaryButton")->click();
        QVERIFY(!session().colorRange());
        QCOMPARE(session().history().undoLabel(), QString("Color Range"));
        QCOMPARE(session().selection()->path.boundingRect(), QRectF(0, 0, 200, 300));
        session().undo();
        QVERIFY(!session().selection());
        // Cancel puts back the selection there was.
        session().selectAll();
        item->trigger();
        panel = window_->colorRangePanel();
        QVERIFY(panel);
        QTest::mouseClick(canvas, Qt::LeftButton, {}, canvas->viewPoint(QPointF(100, 150)).toPoint());
        QCOMPARE(session().selection()->path.boundingRect(), QRectF(0, 0, 200, 300));
        panel->findChild<QPushButton*>("ColorRangeCancel")->click();
        QVERIFY(!session().colorRange());
        QCOMPARE(session().selection()->path.boundingRect(), QRectF(0, 0, 400, 300));
        QCOMPARE(session().history().undoLabel(), QString("Select All"));
    }

    // What an AI app does over MCP, handed to the window as the companion hands it.
    QJsonObject automate(const QString& action, QJsonObject args = {}, bool withProject = true) {
        if (withProject && !args.contains("project_id")) {
            const QJsonArray projects = QJsonValue(automate("list_projects", {}, false))["result"]["projects"].toArray();
            for (const QJsonValue& project : projects)
                if (project["active"].toBool()) args["project_id"] = project["id"];
        }
        QJsonObject answer;
        bool done = false;
        window_->automation()->handle({{"id", "1"}, {"action", action}, {"arguments", args},
                                       {"deadline", double(QDateTime::currentSecsSinceEpoch() + 60)}},
                                      [&](const QJsonObject& reply) { answer = reply; done = true; });
        if (!done) QTest::qWaitFor([&] { return done; }, 5000);
        return answer;
    }

    void aiAppsWorkThroughMcp() {
        // The first request asks; Don't Allow turns this and later ones away.
        Automation::setAccess(Automation::Access::Undecided);
        int asked = 0;
        window_->automation()->askHook_ = [&] { ++asked; return false; };
        QVERIFY(automate("list_projects", {}, false)["error"].toString().contains("MCP control is off"));
        QCOMPARE(asked, 1);
        QCOMPARE(Automation::access(), Automation::Access::Denied);
        Automation::setAccess(Automation::Access::Allowed);

        QJsonObject answer = automate("new_project", {{"width", 300}, {"height", 200}}, false);
        QVERIFY2(answer.contains("result"), qPrintable(answer["error"].toString()));
        const QString project = std::as_const(answer)["result"]["id"].toString();
        QCOMPARE(std::as_const(answer)["result"]["canvas"]["width"].toInt(), 300);
        QCOMPARE(window_->projectCount(), 2);
        // Editing waits for the active tab's ID.
        QVERIFY(automate("undo", {{"project_id", QUuid::createUuid().toString(QUuid::WithoutBraces)}})["error"].toString().contains("No project"));
        // A shape, text and a stroke, each its own step.
        answer = automate("add_shape", {{"kind", "ellipse"}, {"x", 20}, {"y", 30}, {"width", 100}, {"height", 60}, {"color", "#ff0000"}});
        QVERIFY2(answer.contains("result"), qPrintable(answer["error"].toString()));
        QJsonArray layers = std::as_const(answer)["result"]["layers"].toArray();
        QCOMPARE(layers.last()["kind"].toString(), QString("shape"));
        QCOMPARE(layers.last()["transform"]["width"].toDouble(), 100.0);
        QCOMPARE(session().history().undoLabel(), QString("Ellipse"));
        answer = automate("add_text", {{"text", "Hello"}, {"x", 10}, {"y", 10}, {"font_size", 24}, {"color", "#0000ff"}});
        QVERIFY2(answer.contains("result"), qPrintable(answer["error"].toString()));
        layers = std::as_const(answer)["result"]["layers"].toArray();
        QCOMPARE(layers.last()["kind"].toString(), QString("text"));
        QCOMPARE(layers.last()["text_style"]["content"].toString(), QString("Hello"));
        QCOMPARE(layers.last()["transform"]["x"].toDouble(), 10.0);
        const QString text = layers.last()["id"].toString();
        QVERIFY(automate("add_text", {{"text", "x"}, {"x", 0}, {"y", 0}, {"font_size", 24}, {"color", "blue"}})["error"].toString().contains("color"));
        answer = automate("edit_layer", {{"layer_id", text}, {"opacity", 0.5}, {"blend_mode", "Multiply"}, {"transform", QJsonObject{{"x", 40}}}});
        QVERIFY2(answer.contains("result"), qPrintable(answer["error"].toString()));
        QCOMPARE(session().history().undoLabel(), QString("Edit Layer"));
        QCOMPARE(session().document()->layer(QUuid::fromString(text))->opacity, 0.5);
        QCOMPARE(session().document()->layer(QUuid::fromString(text))->transform.origin.x(), 40.0);
        QVERIFY(automate("add_layer", {{"name", "Paint"}}).contains("result"));
        QCOMPARE(session().activeLayer()->name, QString("Paint"));
        answer = automate("brush_stroke", {{"points", QJsonArray{QJsonObject{{"x", 150}, {"y", 100}}, QJsonObject{{"x", 250}, {"y", 100}}}},
                                           {"diameter", 10}, {"hardness", 1}, {"opacity", 1}, {"color", "#00ff00"}});
        QVERIFY2(answer.contains("result"), qPrintable(answer["error"].toString()));
        QCOMPARE(QColor(flattenDocument(*session().document()).pixel(200, 100)), QColor(0, 255, 0));
        QCOMPARE(session().brushSettings().color, QColor(Qt::black)); // The Brush's own settings are kept.
        // An adjustment layer, changed by its settings.
        answer = automate("add_adjustment", {{"kind", "Exposure"}});
        QVERIFY2(answer.contains("result"), qPrintable(answer["error"].toString()));
        const QJsonObject exposure = std::as_const(answer)["result"]["layers"].toArray().last().toObject();
        QCOMPARE(exposure["kind"].toString(), QString("adjustment"));
        QCOMPARE(exposure["adjustment"]["exposureSettings"]["gamma"].toDouble(), 1.0);
        answer = automate("set_adjustment", {{"layer_id", exposure["id"]}, {"settings", QJsonObject{{"exposureSettings", QJsonObject{{"exposure", 1.5}}}}}});
        QVERIFY2(answer.contains("result"), qPrintable(answer["error"].toString()));
        QCOMPARE(std::as_const(answer)["result"]["layers"].toArray().last()["adjustment"]["exposureSettings"]["exposure"].toDouble(), 1.5);
        QCOMPARE(session().history().undoLabel(), QString("Edit Exposure"));
        QVERIFY(automate("set_adjustment", {{"layer_id", exposure["id"]}, {"settings", QJsonObject{{"exposureSettings", QJsonObject{{"gamma", -3}}}}}})
                    ["error"].toString().contains("Invalid"));
        // Selection, undo, commands and a preview.
        QVERIFY(automate("set_selection", {{"mode", "rectangle"}, {"x", 10}, {"y", 10}, {"width", 50}, {"height", 40}}).contains("result"));
        QCOMPARE(session().selection()->path.boundingRect(), QRectF(10, 10, 50, 40));
        QVERIFY(automate("undo").contains("result"));
        QVERIFY(!session().selection());
        const QJsonArray commands = QJsonValue(automate("list_commands"))["result"]["commands"].toArray();
        QVERIFY(std::any_of(commands.begin(), commands.end(), [](const QJsonValue& c) { return c["id"].toString() == "Select › All"; }));
        QVERIFY(std::none_of(commands.begin(), commands.end(), [](const QJsonValue& c) { return c["id"].toString().startsWith("File"); }));
        answer = automate("run_command", {{"command_id", "Select › All"}});
        QVERIFY2(answer.contains("result"), qPrintable(answer["error"].toString()));
        QCOMPARE(std::as_const(answer)["result"]["waiting_for_person"].toBool(), false);
        QCOMPARE(session().selection()->path.boundingRect(), QRectF(0, 0, 300, 200));
        const QImage preview = QImage::fromData(QByteArray::fromBase64(QJsonValue(automate("preview"))["result"]["png"].toString().toLatin1()), "PNG");
        QCOMPARE(preview.size(), QSize(300, 200));
        // Files go only where nothing is.
        QTemporaryDir folder;
        QVERIFY(automate("export_png", {{"path", folder.filePath("out.png")}}).contains("result"));
        QCOMPARE(QImage(folder.filePath("out.png")).size(), QSize(300, 200));
        QVERIFY(automate("export_png", {{"path", folder.filePath("out.png")}})["error"].toString().contains("already exists"));
        QVERIFY(automate("save_project_copy", {{"path", folder.filePath("Copy.comp")}}).contains("result"));
        QVERIFY(session().filePath().isEmpty());
        QVERIFY(automate("save_project")["error"].toString().contains("save_project_copy"));
        QVERIFY(automate("open_project", {{"path", folder.filePath("Copy.comp")}}, false).contains("result"));
        QCOMPARE(window_->projectCount(), 3);
        QCOMPARE(QFileInfo(session().filePath()).fileName(), QString("Copy.comp"));
        // Switching back takes select_project.
        QVERIFY(automate("select_project", {{"project_id", project}}, false).contains("result"));
        QCOMPARE(session().filePath(), QString());
        // Not while a panel waits for the person.
        session().beginColorRange();
        QVERIFY(automate("add_layer")["error"].toString().contains("Finish the current editor operation"));
        session().cancelColorRange();

#ifndef Q_OS_WIN
        // The companion, end to end: an AI app's tools/call reaches this window.
        QVERIFY(window_->automation()->listen());
        QProcess companion;
        companion.start(PE_MCP_PATH, {});
        QVERIFY(companion.waitForStarted());
        companion.write(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","clientInfo":{"name":"Test"}}})" "\n");
        companion.write(R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"list_projects","arguments":{}}})" "\n");
        QByteArray output;
        QTRY_VERIFY_WITH_TIMEOUT((output += companion.readAllStandardOutput()).count('\n') >= 2, 10000);
        const QJsonObject reply = QJsonDocument::fromJson(output.split('\n')[1]).object();
        QCOMPARE(std::as_const(reply)["result"]["structuredContent"]["projects"].toArray().size(), 3);
        companion.closeWriteChannel();
        QVERIFY(companion.waitForFinished());
#endif
    }

    void settingsConnectAiApps() {
        QTemporaryDir home;
        QDir(home.path()).mkpath("codex");
        QDir(home.path()).mkpath("Claude");
        qputenv("CODEX_HOME", home.filePath("codex").toUtf8());
        qputenv("XDG_CONFIG_HOME", home.path().toUtf8());
        qputenv("APPDATA", home.path().toUtf8());
        const auto write = [](const QString& path, const QByteArray& data) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(data);
        };
        const auto read = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
        };
        const QString toml = home.filePath("codex/config.toml");
        write(toml, "model = \"o3\"\n\n[mcp_servers.other]\ncommand = \"x\"\n");
        const QString claude = home.filePath("Claude/claude_desktop_config.json");
        write(claude, R"({"mcpServers":{"other":{"command":"y"}},"theme":"dark"})");
        Automation::setAccess(Automation::Access::Denied);

        window_->findChild<QAction*>("edit.settings")->trigger();
        SettingsDialog* dialog = window_->settingsDialog();
        QVERIFY(dialog && dialog->isVisible());
        dialog->showPage(0);
        auto* chatGpt = dialog->findChild<QPushButton*>("SettingsConnectChatGPT");
        auto* claudeButton = dialog->findChild<QPushButton*>("SettingsConnectClaude");
        QVERIFY(chatGpt && claudeButton);
        QVERIFY(!chatGpt->isEnabled()); // MCP control is off.
        dialog->findChild<QCheckBox*>("SettingsAllowMcp")->click();
        QCOMPARE(Automation::access(), Automation::Access::Allowed);
        QVERIFY(chatGpt->isEnabled());
        QCOMPARE(chatGpt->text(), QString("Connect"));

        chatGpt->click();
        QString text = read(toml);
        QVERIFY2(text.contains("[mcp_servers.compositor]\ncommand = \"" + McpConnect::helperPath().replace("\\", "\\\\") + "\""), qPrintable(text));
        QVERIFY(text.startsWith("model = \"o3\"\n\n[mcp_servers.other]\ncommand = \"x\"\n"));
        QVERIFY(QFile::exists(toml + ".before-compositor"));
        QCOMPARE(chatGpt->text(), QString("Disconnect"));
        chatGpt->click();
        QCOMPARE(read(toml), QString("model = \"o3\"\n\n[mcp_servers.other]\ncommand = \"x\"\n"));

        claudeButton->click();
        QJsonObject config = QJsonDocument::fromJson(read(claude).toUtf8()).object();
        QCOMPARE(config["theme"].toString(), QString("dark"));
        QVERIFY(config["mcpServers"].toObject().contains("other"));
        QCOMPARE(std::as_const(config)["mcpServers"]["compositor"]["command"].toString(), McpConnect::helperPath());
        QCOMPARE(claudeButton->text(), QString("Disconnect"));
        QTest::qWait(30);
        shoot(dialog, "settings-general");
        claudeButton->click();
        config = QJsonDocument::fromJson(read(claude).toUtf8()).object();
        QVERIFY(!config["mcpServers"].toObject().contains("compositor"));
        QVERIFY(config["mcpServers"].toObject().contains("other"));
        QVERIFY(McpConnect::claudeCodeSetup().startsWith("claude mcp add --scope user compositor -- "));
        // A nested section of its own goes too.
        QCOMPARE(McpConnect::tomlRemoving("a = 1\n[mcp_servers.compositor]\ncommand = \"z\"\n[mcp_servers.compositor.env]\nX = \"1\"\n[b]\nc = 2\n"),
                 QString("a = 1\n[b]\nc = 2"));

        // The other pages.
        dialog->showPage(1);
        QVERIFY(dialog->findChild<ShortcutsDialog*>()->isVisible());
        dialog->showPage(2);
        QVERIFY(dialog->findChild<QLabel*>("SettingsLastChecked")->isVisible());
        dialog->close();
        qunsetenv("CODEX_HOME");
        qunsetenv("XDG_CONFIG_HOME");
    }

    void exportAsPreviewsAndWrites() {
        addPixels(session(), "Red", QRectF(0, 0, 200, 300), Qt::red);
        QTemporaryDir folder;
        window_->exportPathChooser_ = [&](ExportFormat format) { return folder.filePath("Out." + exportFormatExtension(format)); };
        bool checked = false;
        QTimer::singleShot(0, this, [&] {
            ExportDialog* dialog = window_->exportDialog();
            QVERIFY(dialog);
            QCOMPARE(dialog->settings().format, ExportFormat::PNG); // The first time.
            QTRY_VERIFY(dialog->isReady());
            QCOMPARE(dialog->settings().width, 400);
            // JPEG at half size: the quality shows, and a new preview follows.
            auto* everyday = dialog->findChild<SegmentedControl*>("ExportFormat");
            QVERIFY(everyday);
            everyday->findChildren<QPushButton*>().first()->click();
            QCOMPARE(dialog->settings().format, ExportFormat::JPEG);
            QVERIFY(dialog->findChild<QSlider*>("ExportQuality")->isVisible());
            auto* width = dialog->findChild<QLineEdit*>("ExportWidth");
            width->setFocus();
            width->clear();
            QTest::keyClicks(width, "200");
            QCOMPARE(dialog->settings().height, 150);
            QVERIFY(!dialog->isReady());
            QTRY_VERIFY(dialog->isReady());
            QCOMPARE(dialog->preview()->zoom(), std::nullopt);
            dialog->preview()->setZoom(1);
            shoot(dialog, "export-as");
            // The other formats come from the menu beside them.
            dialog->setFormat(ExportFormat::PDF);
            QCOMPARE(dialog->findChild<QPushButton*>("ExportMoreFormats")->text(), QString("PDF"));
            dialog->setFormat(ExportFormat::JPEG);
            QTRY_VERIFY(dialog->isReady());
            checked = true;
            dialog->findChildren<QPushButton*>("PrimaryButton").first()->click();
        });
        window_->exportAs();
        QVERIFY(checked);
        QImage written(folder.filePath("Out.jpg"));
        QCOMPARE(written.size(), QSize(200, 150));
        QVERIFY(written.pixelColor(50, 75).red() > 200);
        // Next time it starts on the format used.
        QCOMPARE(QSettings().value("export/lastFormat").toString(), QString("JPEG"));
    }

private:
    EditorSession& session() { return *window_->session(); }
    std::unique_ptr<MainWindow> window_;
    QTemporaryDir models_;

};

QTEST_MAIN(InterfaceTests)
#include "InterfaceTests.moc"
