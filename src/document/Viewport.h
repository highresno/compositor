#pragma once

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QSizeF>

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

    // Fits the document with `margin` view pixels around it; stops at 100% unless `enlarging`.
    void fit(QSizeF documentSize, bool enlarging = false, double margin = 96);
    void recenter();
    void resize(QSizeF size, double backingScale, const QSizeF* documentSize, double margin = 96);
    void setZoom(double value, QPointF anchor, QSizeF documentSize);
    double keyboardZoomTarget(int step) const;
    void translate(QPointF delta);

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
