#pragma once

#include <QLabel>
#include <QLineEdit>
#include <QWidget>
#include <functional>

class QPushButton;
class QSlider;
class QComboBox;

namespace pe {

// A label that changes its value when dragged sideways, a step a point (ten with Shift), as the original's
// scrubbable labels.
class ScrubLabel : public QLabel {
    Q_OBJECT
public:
    using QLabel::QLabel;
signals:
    void scrubStarted();
    void scrubbed(double delta);
    void scrubFinished();

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;

private:
    double lastX_ = 0;
    bool scrubbing_ = false;
};

// A number field: Up and Down nudge the value by one, or ten with Shift; Escape leaves it.
class StepField : public QLineEdit {
public:
    using QLineEdit::QLineEdit;
    std::function<void(int)> step;

protected:
    void keyPressEvent(QKeyEvent* event) override;
};

// A labelled number setting for the tool bar: a scrubbable title, an optional slider, a field and its unit
// (the original's Size, Hardness, Opacity, Smoothing). Values are whole numbers in the shown unit.
class NumberControl : public QWidget {
    Q_OBJECT
public:
    NumberControl(const QString& title, int minimum, int maximum, bool slider, const QString& unit, QWidget* parent = nullptr);
    void setValue(int value); // Shown without signalling.
    int value() const { return value_; }
    void setFieldToolTip(const QString& tip);
    // The slider covers everyday values; typing or scrubbing reaches the whole range.
    void setSliderMaximum(int maximum);
    void setTitle(const QString& title); // Opacity is Strength for the Blur tool.
    QLineEdit* field() const { return field_; }
signals:
    void valueEdited(int value);
    // A slider drag or a scrub, so its changes can be one undo step.
    void dragStarted();
    void dragFinished();

private:
    void apply(int value);
    int minimum_, maximum_, value_ = 0;
    double scrubRest_ = 0;
    StepField* field_ = nullptr;
    QSlider* slider_ = nullptr;
    class ScrubLabel* label_ = nullptr;
};

// A typed value for the Move tool's bar (TransformValueField): a scrubbable label, a field that changes the value as
// it's typed, and a suffix. Whole numbers show bare, others with two decimals. `finished` comes once the field lets go
// (Return, Tab, a click elsewhere) or a scrub ends.
class ValueField : public QWidget {
    Q_OBJECT
public:
    ValueField(const QString& title, double minimum, double maximum, const QString& suffix, int fieldWidth, QWidget* parent = nullptr);
    void setValue(double value); // Shown without signalling; left alone while being typed in.
    QLineEdit* field() const { return field_; }
    static QString formatted(double value);
signals:
    void changed(double value);
    void finished();

private:
    double minimum_, maximum_, value_ = 0;
    StepField* field_ = nullptr;
};

// Two or more choices side by side in a rounded pill (the original's segmented pickers).
class SegmentedControl : public QWidget {
    Q_OBJECT
public:
    SegmentedControl(const QStringList& titles, QWidget* parent = nullptr);
    void setCurrent(int index);
    int current() const { return current_; }
    void setSegmentToolTip(int index, const QString& tip);
signals:
    void picked(int index);

private:
    QList<QPushButton*> buttons_;
    int current_ = 0;
};

// A titled pop-up menu in the tool header: "Sample  [All Layers ▾]".
class ChoiceControl : public QWidget {
    Q_OBJECT
public:
    ChoiceControl(const QString& title, const QStringList& items, QWidget* parent = nullptr);
    void setCurrent(int index); // Without picked.
    int current() const;
    QComboBox* comboBox() const { return combo_; }
signals:
    void picked(int index);

private:
    QComboBox* combo_ = nullptr;
};

} // namespace pe
