#pragma once

#include "ui/Tools.h"

#include <QHash>
#include <QWidget>

class QButtonGroup;
class QGridLayout;
class QToolButton;
class QVBoxLayout;

namespace pe {

// The tools down the left of the window: one column while it fits the window's height, otherwise two
// (ToolRail.swift).
class ToolRail : public QWidget {
    Q_OBJECT
public:
    explicit ToolRail(QWidget* parent = nullptr);

    void setCurrentTool(Tool tool);
    // The color swatches, under the tools.
    void setPalette(QWidget* palette);
    // A tool whose button shows its current kind (the Marquee's ellipse, the Polygonal Lasso).
    void setToolIcon(Tool tool, Icon icon);
    // Shows only the workspace's tools.
    void setWorkspace(Workspace workspace);

signals:
    void toolSelected(Tool tool);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void layoutButtons(int columns);
    void refreshIcons();
    int heightFor(int columns) const;

    QGridLayout* grid_ = nullptr;
    QButtonGroup* group_ = nullptr;
    QList<QToolButton*> buttons_;
    QHash<int, Icon> iconOverrides_;
    int columns_ = 0;
    Workspace workspace_ = Workspace::Photo;
    QList<QToolButton*> shown() const;
    QWidget* palette_ = nullptr;
    QVBoxLayout* outer_ = nullptr;
};

} // namespace pe
