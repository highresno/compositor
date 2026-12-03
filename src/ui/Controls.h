#pragma once

#include <QLabel>
#include <QLineEdit>
#include <QWidget>
#include <functional>

class QPushButton;
class QSlider;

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
    QLineEdit* field() const { return field_; }
signals:
    void valueEdited(int value);

private:
    void apply(int value);
    int minimum_, maximum_, value_ = 0;
    double scrubRest_ = 0;
    StepField* field_ = nullptr;
    QSlider* slider_ = nullptr;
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

} // namespace pe
