#pragma once

#include <QTextEdit>

namespace pe {

class CanvasView;
class EditorSession;

// The text being typed with the Type tool, on the canvas over where it will be drawn (InlineTextEditor.swift, from
// Compositor, MIT): Qt's own editor for the caret, selection, input methods, clipboard and typing undo, laid out
// exactly as the text is drawn (layoutText) at the canvas's zoom. Every change goes back to the session's draft.
class CanvasTextEditor : public QTextEdit {
    Q_OBJECT
public:
    CanvasTextEditor(CanvasView* canvas, EditorSession* session);
    // Lays the draft out again (its style changed from the bar, or the zoom did), keeping the selection.
    void rebuild();
    // Moves and sizes itself over the draft's box.
    void place();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;

private:
    void readBack();
    double scale() const;

    CanvasView* canvas_;
    EditorSession* session_;
    bool rebuilding_ = false;
    double laidOutScale_ = 0;
};

} // namespace pe
