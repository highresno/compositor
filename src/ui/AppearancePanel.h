#pragma once

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QToolButton;
class QVBoxLayout;

namespace pe {

class EditorSession;
class NumberControl;
class SegmentedControl;

// The Vector workspace's Appearance panel (Affinity's Appearance and Stroke panels together): the selected path's
// fills and strokes as a stack, top first, each shown or hidden and picked to edit below: its paint (none, a color,
// a linear or radial gradient with its two colors and angle) and opacity, and a stroke's width, where it sits, its
// ends, corners and dashes. With no path selected it edits the style of the next path drawn.
class AppearancePanel : public QWidget {
    Q_OBJECT
public:
    explicit AppearancePanel(EditorSession* session, QWidget* parent = nullptr);
    void sync();
    // The entry being edited: a fill or stroke and its index in the style's list.
    bool editingFill() const { return fill_; }
    int editingIndex() const { return index_; }
    void editEntry(bool fill, int index);

private:
    void rebuildStack();
    void syncEditor();
    template <typename Change> void restyle(Change&& change);

    EditorSession* session_;
    QLabel* subject_ = nullptr;
    QWidget* stack_ = nullptr;
    QVBoxLayout* stackLayout_ = nullptr;
    QToolButton *addFill_ = nullptr, *addStroke_ = nullptr, *remove_ = nullptr, *raise_ = nullptr, *lower_ = nullptr;
    // The editor for the picked entry.
    QWidget* editor_ = nullptr;
    SegmentedControl* kind_ = nullptr;
    QToolButton *color_ = nullptr, *startColor_ = nullptr, *endColor_ = nullptr;
    QWidget *solidRow_ = nullptr, *gradientRow_ = nullptr;
    NumberControl* angle_ = nullptr;
    NumberControl* opacity_ = nullptr;
    QWidget* strokeBox_ = nullptr;
    NumberControl* width_ = nullptr;
    QComboBox *align_ = nullptr, *cap_ = nullptr, *join_ = nullptr, *dash_ = nullptr, *profile_ = nullptr;
    bool fill_ = true;
    int index_ = 0;
    QString shownSignature_;
};

} // namespace pe
