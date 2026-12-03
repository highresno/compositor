#pragma once

#include "document/Viewport.h"
#include "ui/Tools.h"

#include <QImage>
#include <QPointer>
#include <QUuid>
#include <QWidget>

namespace pe {

class EditorSession;

// The canvas: the document on its checkerboard in the middle of the window, zoomed and panned
// (EditorCanvas.swift). Navigation follows the original: Hand and Space drag to pan, Zoom clicks in and Alt-clicks
// out; Ctrl+wheel zooms and the wheel scrolls, as Windows apps do.
class CanvasView : public QWidget {
    Q_OBJECT
public:
    explicit CanvasView(QWidget* parent = nullptr);

    void setSession(EditorSession* session);
    void setTool(Tool tool) { tool_ = tool; updateCursor(); }
    const Viewport& viewport() const { return viewport_; }

    void fit(bool enlarging);
    void zoomToActualPixels();
    void zoomByStep(int step);
    QString rendererDescription() const;

signals:
    void viewportChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    void documentChanged();
    // Repaints, on the GPU surface when there is one.
    void refreshView();
    void dropGpuSurface();
    QSizeF documentSize() const;
    void updateCursor();
    void paintCheckerboard(QPainter& painter, const QRectF& rect) const;
    void paintShadow(QPainter& painter, const QRectF& rect) const;

    QPointer<EditorSession> session_;
    QPointer<QWidget> gpu_; // GpuCanvasSurface when the GPU canvas is in use.
    Viewport viewport_;
    QImage flattened_;
    QSize lastDocumentSize_;
    QUuid lastDocumentID_;
    Tool tool_ = Tool::Move;
    bool spaceHeld_ = false;
    bool panning_ = false;
    QPointF lastPointer_;
};

} // namespace pe
