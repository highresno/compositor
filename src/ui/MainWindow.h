#pragma once

#include "ui/Tools.h"

#include <QMainWindow>

class QSplitter;

namespace pe {

class CanvasView;
class LayersPanel;
class StatusBar;
class ToolHeaderBar;
class ToolRail;

// The editor window, laid out as the original (ContentView.swift): tool options across the top, tools down the
// left, the canvas, the Layers panel on the right and the status bar along the bottom.
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);

    void selectTool(Tool tool);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void buildMenus();
    void buildToolbar();
    QWidget* divider(Qt::Orientation orientation);

    ToolHeaderBar* header_ = nullptr;
    ToolRail* rail_ = nullptr;
    CanvasView* canvas_ = nullptr;
    LayersPanel* layers_ = nullptr;
    StatusBar* status_ = nullptr;
    QSplitter* splitter_ = nullptr;
    Tool tool_ = Tool::Move;
};

} // namespace pe
