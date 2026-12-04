#pragma once

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QTransform>

namespace pe {

// Zoom and pan of the canvas (CanvasViewport.swift). Document: pixels with a top-left origin. View: the widget's
// logical pixels. Zoom 1 means actual screen pixels, so 100% stays sharp at any Windows scale factor.
class Viewport {
public:
    static constexpr double minZoom = 0.001;
    static constexpr double maxZoom = 32;
    static const QList<double>& keyboardZoomLevels();

    QSizeF viewSize() const { return viewSize_; }
    double backingScale() const { return backingScale_; }
    double zoom() const { return zoom_; }
    QPointF pan() const { return pan_; }
    bool followsFit() const { return followsFit_; }
    double pointsPerPixel() const { return zoom_ / backingScale_; }
    QPointF center() const { return QPointF(viewSize_.width() / 2, viewSize_.height() / 2); }

    QRectF documentRect(QSizeF documentSize) const;
    QPointF documentPoint(QPointF viewPoint, QSizeF documentSize) const;
    QPointF viewPoint(QPointF documentPoint, QSizeF documentSize) const;
    // Document pixels to view coordinates, the same mapping as viewPoint: scaled by pointsPerPixel(), not zoom(),
    // which counts screen pixels and differs from view pixels whenever Windows scales the display.
    QTransform documentToView(QSizeF documentSize) const;

    // Fits the document with `margin` view pixels around it; stops at 100% unless `enlarging`.
    void fit(QSizeF documentSize, bool enlarging = false, double margin = 96);
    void recenter();
    void resize(QSizeF size, double backingScale, const QSizeF* documentSize, double margin = 96);
    void setZoom(double value, QPointF anchor, QSizeF documentSize);
    double keyboardZoomTarget(int step) const;
    void translate(QPointF delta);
    // The part of the document the view shows, in document pixels; past its edges when the view shows more.
    QRectF visibleDocumentRect(QSizeF documentSize) const;
    // Scrolls so `point` (document pixels) is in the middle, at the same zoom; the view stops following Fit.
    void centerOn(QPointF point, QSizeF documentSize);
    // Zooms and scrolls so `area` (document pixels) fills the view with `margin` view pixels around it, centered.
    void frame(QRectF area, QSizeF documentSize, double margin = 96);

    bool operator==(const Viewport&) const = default;

private:
    double clamp(double value) const;

    QSizeF viewSize_;
    double backingScale_ = 1;
    double zoom_ = 1;
    QPointF pan_;
    bool followsFit_ = true;
    bool fitEnlarges_ = false;
};

} // namespace pe
