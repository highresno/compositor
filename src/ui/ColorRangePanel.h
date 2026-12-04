#pragma once

#include <QDialog>
#include <QList>

class QCheckBox;
class QLabel;
class QToolButton;

namespace pe {

class AdjustmentSlider;
class EditorSession;

// Select › Color Range's panel (ColorRangeSheet.swift): the eyedroppers, a black-and-white preview of the selection,
// Fuzziness and Invert. It floats beside the canvas without blocking it, so clicks on the image pick the colors; the
// selection updates on the canvas as they change. OK keeps it as one undo step, Cancel (or closing) puts back the one
// there was.
class ColorRangePanel : public QDialog {
    Q_OBJECT
public:
    explicit ColorRangePanel(EditorSession* session, QWidget* parent = nullptr);
    void accept() override;
    void reject() override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void sync();
    EditorSession* session_;
    QList<QToolButton*> samplers_;
    QLabel* preview_ = nullptr;
    QLabel* hint_ = nullptr;
    QLabel* error_ = nullptr;
    AdjustmentSlider* fuzziness_ = nullptr;
    QCheckBox* invert_ = nullptr;
    bool syncing_ = false;
};

} // namespace pe
