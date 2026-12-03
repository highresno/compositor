#pragma once

#include <QDialog>
#include <QPointer>
#include <QWidget>

class QLineEdit;
class QPushButton;
class QToolButton;

namespace pe {

class EditorSession;
class ScrubLabel;
class StepField;

// The foreground and background swatches under the tools, with Reset (D) and Swap (X) beneath them
// (ColorPaletteControls.swift). Clicking a swatch opens the Color Picker on it.
class PaletteSwatches : public QWidget {
    Q_OBJECT
public:
    explicit PaletteSwatches(EditorSession* session, QWidget* parent = nullptr);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    QRectF swatchRect(bool background) const;
    QPointer<EditorSession> session_;
    QToolButton* reset_ = nullptr;
    QToolButton* swap_ = nullptr;
};

// The Color Picker (ColorPickerSheet.swift): saturation/brightness field, hue strip, new over current, RGB and hex,
// Cancel and OK. A floating window, so the canvas stays in view and can be clicked to sample a color.
class ColorPickerPanel : public QDialog {
    Q_OBJECT
public:
    explicit ColorPickerPanel(EditorSession* session, QWidget* parent = nullptr);
    void sync(); // From the session's picker.

protected:
    void reject() override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    QPointer<EditorSession> session_;
    QWidget* field_ = nullptr;
    QWidget* strip_ = nullptr;
    QWidget* preview_ = nullptr;
    StepField* channels_[3] = {};
    QLineEdit* hex_ = nullptr;
};

} // namespace pe
