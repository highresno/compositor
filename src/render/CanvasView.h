#pragma once

#include "document/TransformMath.h"
#include "document/Viewport.h"
#include "ui/Tools.h"

#include <QImage>
#include <QPointer>
#include <QUuid>
#include <QCursor>
#include <QWidget>
#include <optional>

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
    void setTool(Tool tool);
    const Viewport& viewport() const { return viewport_; }

    void fit(bool enlarging);
    void zoomToActualPixels();
    void zoomByStep(int step);
    QString rendererDescription() const;

    // Document pixels ↔ this widget's coordinates.
    QPointF documentPoint(QPointF viewPoint) const;
    QPointF viewPoint(QPointF documentPoint) const;

    // What the overlay draws for the Move tool: the box's eight handles in view coordinates (empty when there is
    // no box), snap lines, and the size or angle label beside the pointer while dragging.
    QList<QPointF> transformHandles() const;
    QString dragLabel() const { return dragLabel_; }
    QPointF dragLabelPoint() const { return dragLabelPoint_; }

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
    void leaveEvent(QEvent* event) override;

private:
    void documentChanged();
    // Repaints, on the GPU surface when there is one.
    void refreshView();
    void dropGpuSurface();
    QSizeF documentSize() const;
    void updateCursor();
    void paintCheckerboard(QPainter& painter, const QRectF& rect) const;
    void paintShadow(QPainter& painter, const QRectF& rect) const;
    // Move tool.
    struct Hit {
        TransformMath::Drag::Mode mode;
        int handle = 0;
    };
    std::optional<Hit> hitTransform(QPointF point) const;
    std::optional<QUuid> pressLayer(QPointF pixel, Qt::KeyboardModifiers modifiers, bool& picked) const;
    void beginTransformDrag(QPointF point, Qt::KeyboardModifiers modifiers);
    void dragTransform(QPointF point, Qt::KeyboardModifiers modifiers);
    void finishTransformDrag(bool commit);
    QCursor transformCursor(QPointF point) const;
    QCursor resizeCursor(int handle) const;
    static QCursor rotationCursor(double angle);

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
    QWidget* overlay_ = nullptr;
    std::optional<TransformMath::Drag> drag_;
    bool duplicateOnDrag_ = false;
    QString dragLabel_;
    QPointF dragLabelPoint_;
    QPointF hoverPoint_;
};

} // namespace pe
