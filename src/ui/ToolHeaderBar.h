#pragma once

#include "ui/Tools.h"

#include <QPointer>
#include <QWidget>

class QCheckBox;
class QLabel;
class QStackedWidget;
class QToolButton;

namespace pe {

class EditorSession;
class NumberControl;
class SegmentedControl;

// The bar across the top with the current tool's title and options (ToolHeaderStyle.swift, BrushControls.swift).
// Tools whose options aren't ported yet show the title alone.
class ToolHeaderBar : public QWidget {
    Q_OBJECT
public:
    explicit ToolHeaderBar(QWidget* parent = nullptr);
    void setSession(EditorSession* session);
    void setTool(Tool tool);
    // A pen has been used: the pressure buttons appear, as in the original once a tablet is seen.
    void setPenSeen(bool seen);

private:
    QWidget* makeBrushControls();
    void syncBrush();

    QPointer<EditorSession> session_;
    Tool tool_ = Tool::Idle;
    bool penSeen_ = false;
    QLabel* title_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    QWidget* empty_ = nullptr;
    QWidget* brush_ = nullptr;
    SegmentedControl* brushMode_ = nullptr;
    NumberControl* size_ = nullptr;
    NumberControl* hardness_ = nullptr;
    NumberControl* opacity_ = nullptr;
    NumberControl* smoothing_ = nullptr;
    QToolButton* pressureSize_ = nullptr;
    QToolButton* pressureOpacity_ = nullptr;
    QCheckBox* antialias_ = nullptr;
    QLabel* maskNote_ = nullptr;
};

} // namespace pe
