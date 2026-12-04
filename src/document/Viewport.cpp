#include "document/Viewport.h"

#include <algorithm>
#include <cmath>

namespace pe {

const QList<double>& Viewport::keyboardZoomLevels() {
    static const QList<double> levels = {0.125, 1.0 / 6.0, 0.25, 1.0 / 3.0, 0.5, 2.0 / 3.0, 1, 1.25, 1.5, 2,
                                         3, 4, 5, 6, 8, 12, 16};
    return levels;
}

QRectF Viewport::documentRect(QSizeF size) const {
    const QSizeF scaled(size.width() * pointsPerPixel(), size.height() * pointsPerPixel());
    return QRectF(center().x() - scaled.width() / 2 + pan_.x(), center().y() - scaled.height() / 2 + pan_.y(),
                  scaled.width(), scaled.height());
}

QPointF Viewport::documentPoint(QPointF point, QSizeF documentSize) const {
    const QPointF origin = documentRect(documentSize).topLeft();
    return (point - origin) / pointsPerPixel();
}

QPointF Viewport::viewPoint(QPointF point, QSizeF documentSize) const {
    return documentRect(documentSize).topLeft() + point * pointsPerPixel();
}

QTransform Viewport::documentToView(QSizeF documentSize) const {
    const QPointF origin = documentRect(documentSize).topLeft();
    const double scale = pointsPerPixel();
    return QTransform(scale, 0, 0, scale, origin.x(), origin.y());
}

void Viewport::fit(QSizeF documentSize, bool enlarging, double margin) {
    fitEnlarges_ = enlarging;
    if (viewSize_.width() <= 0 || viewSize_.height() <= 0 || documentSize.isEmpty()) {
        followsFit_ = true;
        return;
    }
    const double fitted = std::min(std::max(1.0, viewSize_.width() - margin) / documentSize.width(),
                                   std::max(1.0, viewSize_.height() - margin) / documentSize.height()) * backingScale_;
    zoom_ = clamp(enlarging ? fitted : std::min(1.0, fitted));
    pan_ = {};
    followsFit_ = true;
}

void Viewport::recenter() {
    pan_ = {};
    followsFit_ = false;
}

void Viewport::resize(QSizeF size, double newScale, const QSizeF* documentSize, double margin) {
    // Keeps the document point in the middle where it was when moving between screens.
    const double oldScale = pointsPerPixel();
    viewSize_ = size;
    backingScale_ = std::max(1.0, newScale);
    if (followsFit_ && documentSize) {
        fit(*documentSize, fitEnlarges_, margin);
    } else {
        const double ratio = pointsPerPixel() / oldScale;
        pan_ *= ratio;
    }
}

void Viewport::setZoom(double value, QPointF anchor, QSizeF documentSize) {
    if (!std::isfinite(value)) return;
    const QPointF pixel = documentPoint(anchor, documentSize);
    zoom_ = clamp(value);
    const QPointF moved = viewPoint(pixel, documentSize);
    pan_ += anchor - moved;
    followsFit_ = false;
}

double Viewport::keyboardZoomTarget(int step) const {
    if (step == 0) return zoom_;
    const double tolerance = std::max(0.000000001, std::abs(zoom_) * 0.000000001);
    const auto& levels = keyboardZoomLevels();
    if (step > 0) {
        for (const double level : levels)
            if (level > zoom_ + tolerance) return level;
        return zoom_;
    }
    for (auto it = levels.rbegin(); it != levels.rend(); ++it)
        if (*it < zoom_ - tolerance) return *it;
    return zoom_;
}

void Viewport::translate(QPointF delta) {
    pan_ += delta;
    followsFit_ = false;
}

QRectF Viewport::visibleDocumentRect(QSizeF documentSize) const {
    const QPointF topLeft = documentPoint(QPointF(0, 0), documentSize);
    const QPointF bottomRight = documentPoint(QPointF(viewSize_.width(), viewSize_.height()), documentSize);
    return QRectF(topLeft, bottomRight).normalized();
}

void Viewport::centerOn(QPointF point, QSizeF documentSize) {
    const double scale = pointsPerPixel();
    const QPointF target(documentSize.width() * scale / 2 - point.x() * scale, documentSize.height() * scale / 2 - point.y() * scale);
    translate(target - pan_);
}

void Viewport::frame(QRectF area, QSizeF documentSize, double margin) {
    area = area.normalized();
    if (viewSize_.width() <= 0 || viewSize_.height() <= 0 || documentSize.isEmpty() || !area.isValid()) return;
    // A point or a line frames at the zoom a pixel-wide box would.
    const double width = std::max(1.0, area.width()), height = std::max(1.0, area.height());
    zoom_ = clamp(std::min(std::max(1.0, viewSize_.width() - margin) / width, std::max(1.0, viewSize_.height() - margin) / height) *
                  backingScale_);
    centerOn(area.center(), documentSize);
}

double Viewport::clamp(double value) const {
    return std::clamp(value, minZoom, maxZoom);
}

} // namespace pe
