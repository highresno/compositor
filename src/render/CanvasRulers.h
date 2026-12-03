#pragma once

#include <QPointer>
#include <QWidget>

namespace pe {

class CanvasView;
class EditorSession;

// The rulers along the canvas's top and left (CanvasRulers.swift): document pixels with numbered ticks about 70
// points apart in 1-2-5 steps. Dragging out of one makes a guide; letting go back on a ruler drops it.
class CanvasRuler : public QWidget {
    Q_OBJECT
public:
    CanvasRuler(Qt::Orientation orientation, CanvasView* canvas, QWidget* parent = nullptr);
    void setSession(EditorSession* session);
    static double majorStep(double pointsPerPixel);
    static QString label(double value);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    double documentPosition(QPointF globalPoint) const;
    Qt::Orientation orientation_; // Horizontal: the top ruler, which makes horizontal guides.
    CanvasView* canvas_;
    QPointer<EditorSession> session_;
};

// The square where the rulers meet.
class CanvasRulerCorner : public QWidget {
public:
    explicit CanvasRulerCorner(QWidget* parent = nullptr);

protected:
    void paintEvent(QPaintEvent* event) override;
};

} // namespace pe
