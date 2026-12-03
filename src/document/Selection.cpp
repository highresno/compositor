#include "document/Selection.h"

#include <QPainter>
#include <QPainterPathStroker>
#include <algorithm>
#include <cmath>
#include <vector>

namespace pe {

bool Selection::isEmpty() const {
    const QRectF box = path.boundingRect();
    return path.isEmpty() || box.width() <= 0 || box.height() <= 0;
}

QRectF Selection::coverageBounds() const {
    // Four standard deviations keep the visible falloff outside the outline.
    const double reach = std::ceil(feather * 2);
    return path.boundingRect().adjusted(-reach, -reach, reach, reach);
}

void blurCoverage(QImage& coverage, double sigma) {
    if (sigma <= 0 || coverage.isNull()) return;
    const int radius = std::max(1, int(std::ceil(sigma * 3)));
    std::vector<double> kernel(size_t(radius * 2 + 1));
    double total = 0;
    for (int i = -radius; i <= radius; ++i) total += kernel[size_t(i + radius)] = std::exp(-(i * i) / (2 * sigma * sigma));
    for (double& k : kernel) k /= total;
    const int w = coverage.width(), h = coverage.height();
    std::vector<double> line(size_t(std::max(w, h)));
    // Rows, then columns; past the edge the edge pixel carries on.
    for (int y = 0; y < h; ++y) {
        uchar* row = coverage.scanLine(y);
        for (int x = 0; x < w; ++x) {
            double sum = 0;
            for (int i = -radius; i <= radius; ++i) sum += kernel[size_t(i + radius)] * row[std::clamp(x + i, 0, w - 1)];
            line[size_t(x)] = sum;
        }
        for (int x = 0; x < w; ++x) row[x] = uchar(std::lround(std::clamp(line[size_t(x)], 0.0, 255.0)));
    }
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            double sum = 0;
            for (int i = -radius; i <= radius; ++i) sum += kernel[size_t(i + radius)] * coverage.constScanLine(std::clamp(y + i, 0, h - 1))[x];
            line[size_t(y)] = sum;
        }
        for (int y = 0; y < h; ++y) coverage.scanLine(y)[x] = uchar(std::lround(std::clamp(line[size_t(y)], 0.0, 255.0)));
    }
}

QImage selectionCoverage(const Selection& selection, const QRect& region) {
    if (region.isEmpty()) return {};
    // A feathered edge fades either side of the outline: drawn with a margin so the blur near the region's edge reads
    // what lies past it.
    const int margin = selection.feather > 0 ? int(std::ceil(selection.feather * 1.5)) + 1 : 0;
    const QRect area = region.adjusted(-margin, -margin, margin, margin);
    QImage coverage(area.size(), QImage::Format_Alpha8);
    if (coverage.isNull()) return {};
    coverage.fill(0);
    if (!selection.isEmpty()) {
        QPainter painter(&coverage);
        painter.setRenderHint(QPainter::Antialiasing, selection.antialiased || selection.feather > 0);
        painter.translate(-area.topLeft());
        QPainterPath path = selection.path;
        path.setFillRule(Qt::WindingFill);
        painter.fillPath(path, QColor(0, 0, 0, 255));
    }
    if (selection.feather <= 0) return coverage;
    blurCoverage(coverage, selection.feather / 2);
    return coverage.copy(QRect(QPoint(margin, margin), region.size()));
}

SelectionClip selectionClip(const Selection& selection, QSize canvas) {
    SelectionClip clip;
    if (selection.isEmpty()) return clip;
    const QRect region = selection.coverageBounds().adjusted(-1, -1, 1, 1).toAlignedRect().intersected(QRect(QPoint(0, 0), canvas));
    if (region.isEmpty()) return clip;
    clip.rect = region;
    clip.coverage = selectionCoverage(selection, region);
    return clip;
}

QRectF dragBox(QPointF anchor, QPointF point, bool square, bool fromCenter) {
    double dx = std::round(point.x()) - anchor.x(), dy = std::round(point.y()) - anchor.y();
    if (square) {
        const double side = std::max(std::abs(dx), std::abs(dy));
        dx = dx < 0 ? -side : side;
        dy = dy < 0 ? -side : side;
    }
    if (fromCenter) return QRectF(anchor.x() - std::abs(dx), anchor.y() - std::abs(dy), std::abs(dx) * 2, std::abs(dy) * 2);
    return QRectF(std::min(anchor.x(), anchor.x() + dx), std::min(anchor.y(), anchor.y() + dy), std::abs(dx), std::abs(dy));
}

namespace {
QPainterPath canvasPath(QSize canvas) {
    QPainterPath path;
    path.addRect(QRectF(QPointF(0, 0), QSizeF(canvas)));
    return path;
}
} // namespace

QPainterPath combinedSelectionPath(const std::optional<Selection>& current, const QPainterPath& shape, SelectionMode mode, QSize canvas) {
    QPainterPath outline = shape;
    outline.setFillRule(Qt::WindingFill);
    const QPainterPath clipped = outline.intersected(canvasPath(canvas));
    switch (mode) {
    case SelectionMode::Replace: return clipped.simplified();
    case SelectionMode::Add: return current ? current->path.united(clipped).simplified() : clipped.simplified();
    case SelectionMode::Subtract: return current ? current->path.subtracted(clipped).simplified() : QPainterPath();
    }
    return clipped;
}

QPainterPath resizedSelectionPath(const QPainterPath& path, double delta, QSize canvas) {
    // A band |delta| wide each side of the outline, added or taken away; mitered so corners stay sharp.
    QPainterPathStroker stroker;
    stroker.setWidth(std::abs(delta) * 2);
    stroker.setJoinStyle(Qt::MiterJoin);
    stroker.setMiterLimit(3);
    stroker.setCapStyle(Qt::FlatCap);
    QPainterPath band = stroker.createStroke(path);
    band.setFillRule(Qt::WindingFill);
    if (delta > 0) return path.united(band).intersected(canvasPath(canvas)).simplified();
    return path.subtracted(band).simplified();
}

} // namespace pe
