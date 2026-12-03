#pragma once

#include <QImage>
#include <QPointer>
#include <QTimer>
#include <QWidget>

namespace pe {

class CanvasView;
class EditorSession;

// Where the whole document sits in the Navigator's box (fitted, centered, its proportions kept), and the conversions
// between that picture and document pixels (NavigatorGeometry.swift).
struct NavigatorGeometry {
    QSizeF documentSize;
    QSizeF box;
    QRectF imageRect() const;
    QRectF thumbnailRect(const QRectF& documentRect) const;
    QPointF documentPoint(QPointF point) const; // Held to the document's edges.
};

// The Navigator (View › Navigator): a minimap in the canvas's top right corner from 300% zoom, when the view is a
// small part of the document (NavigatorMinimap.swift). The whole document in small with an accent box around what
// the canvas shows; clicking or dragging in it moves the view there. Its picture is redrawn a moment after edits
// settle, and only while it shows.
class NavigatorMinimap : public QWidget {
    Q_OBJECT
public:
    static constexpr double zoomShown = 3;
    explicit NavigatorMinimap(CanvasView* canvas);
    void setSession(EditorSession* session);
    void setEnabledByMenu(bool on); // View › Navigator.
    void refresh();                 // Shown or hidden, sized and placed for the zoom and document.
    static QSize sizeFor(QSizeF document);
    const QImage& picture() const { return picture_; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    void redrawPicture();
    void moveView(QPointF point);
    CanvasView* canvas_;
    QPointer<EditorSession> session_;
    bool menuOn_ = false;
    QImage picture_;
    QTimer settle_;
};

} // namespace pe
