// The Magic tool: Wand (MagicWand.swift, WandPixels.c) and Object (ObjectSelection.swift), from Compositor, MIT.

#include "document/MagicWand.h"

#include "document/SubjectRemoval.h"

#include <QCoreApplication>
#include <QPolygonF>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace pe {

QString wandModeName(WandMode mode) {
    return mode == WandMode::Object ? QCoreApplication::translate("MagicWand", "Object") : QCoreApplication::translate("MagicWand", "Wand");
}

QString wandSampleSizeName(WandSampleSize size) {
    switch (size) {
    case WandSampleSize::Point: return QCoreApplication::translate("MagicWand", "Point Sample");
    case WandSampleSize::ThreeByThree: return QCoreApplication::translate("MagicWand", "3 by 3 Average");
    case WandSampleSize::FiveByFive: return QCoreApplication::translate("MagicWand", "5 by 5 Average");
    }
    return {};
}

namespace {

enum { East = 1, South = 2, West = 4, North = 8 };
// Outlines with more pixel edges than this are refused: the path would be too slow to draw.
constexpr size_t edgeLimit = 8000000;

inline bool matches(const uchar* p, const int reference[4], int tolerance) {
    for (int c = 0; c < 4; ++c) {
        const int d = int(p[c]) - reference[c];
        if (d < -tolerance || d > tolerance) return false;
    }
    return true;
}

// Headings, clockwise on screen (y grows downward): east, south, west, north.
inline int turnRight(int d) { return d == North ? East : d << 1; }
inline int turnLeft(int d) { return d == East ? North : d >> 1; }

} // namespace

QString MagicWand::tooDetailedMessage() {
    return QCoreApplication::translate("MagicWand", "That selection is too detailed to outline. Try a different Tolerance, or turn on Contiguous.");
}

QImage MagicWand::mask(const QImage& source, QPoint seed, const WandSettings& settings) {
    if (source.isNull() || !source.rect().contains(seed)) return {};
    const QImage image = source.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const int width = image.width(), height = image.height();
    QImage out(width, height, QImage::Format_Grayscale8);
    out.fill(0);
    const int radius = int(settings.sampleSize);
    const int tolerance = std::clamp(settings.tolerance, 0, 255);
    const int x0 = std::max(0, seed.x() - radius), x1 = std::min(width - 1, seed.x() + radius);
    const int y0 = std::max(0, seed.y() - radius), y1 = std::min(height - 1, seed.y() + radius);
    unsigned long sums[4] = {0, 0, 0, 0}, samples = 0;
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x, ++samples)
            for (int c = 0; c < 4; ++c) sums[c] += image.constScanLine(y)[x * 4 + c];
    int reference[4];
    for (int c = 0; c < 4; ++c) reference[c] = int((sums[c] + samples / 2) / samples);

    if (!settings.contiguous) {
        for (int y = 0; y < height; ++y) {
            const uchar* row = image.constScanLine(y);
            uchar* mask = out.scanLine(y);
            for (int x = 0; x < width; ++x)
                if (matches(row + x * 4, reference, tolerance)) mask[x] = 255;
        }
        return out;
    }
    // Scanline flood fill: each popped seed fills its whole horizontal run, then pushes one seed per matching run in
    // the rows directly above and below it.
    std::vector<std::pair<int, int>> stack{{seed.x(), seed.y()}};
    while (!stack.empty()) {
        const auto [x, y] = stack.back();
        stack.pop_back();
        const uchar* row = image.constScanLine(y);
        uchar* mask = out.scanLine(y);
        if (mask[x] || !matches(row + x * 4, reference, tolerance)) continue;
        int left = x, right = x;
        while (left > 0 && !mask[left - 1] && matches(row + (left - 1) * 4, reference, tolerance)) --left;
        while (right + 1 < width && !mask[right + 1] && matches(row + (right + 1) * 4, reference, tolerance)) ++right;
        std::memset(mask + left, 255, size_t(right - left + 1));
        for (const int ny : {y - 1, y + 1}) {
            if (ny < 0 || ny >= height) continue;
            const uchar* nrow = image.constScanLine(ny);
            const uchar* nmask = out.constScanLine(ny);
            bool inRun = false;
            for (int nx = left; nx <= right; ++nx) {
                const bool candidate = !nmask[nx] && matches(nrow + nx * 4, reference, tolerance);
                if (candidate && !inRun) stack.emplace_back(nx, ny);
                inRun = candidate;
            }
        }
    }
    return out;
}

TracedOutline MagicWand::outline(const QImage& source) {
    TracedOutline result;
    if (source.isNull()) return result;
    const QImage mask = source.convertToFormat(QImage::Format_Grayscale8);
    const int width = mask.width(), height = mask.height();
    const auto on = [&](int x, int y) { return mask.constScanLine(y)[x] != 0; };
    // Each vertex of the (width + 1) × (height + 1) grid records the directed boundary edges leaving it: a selected
    // pixel's unselected sides, walked clockwise around the pixel.
    const size_t stride = size_t(width) + 1, vertices = stride * size_t(height + 1);
    std::vector<uchar> out(vertices, 0);
    size_t edges = 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (!on(x, y)) continue;
            const size_t v = size_t(y) * stride + size_t(x);
            if (y == 0 || !on(x, y - 1)) out[v] |= East, ++edges;
            if (x + 1 == width || !on(x + 1, y)) out[v + 1] |= South, ++edges;
            if (y + 1 == height || !on(x, y + 1)) out[v + stride + 1] |= West, ++edges;
            if (x == 0 || !on(x - 1, y)) out[v + stride] |= North, ++edges;
        }
        if (edges > edgeLimit) {
            result.error = tooDetailedMessage();
            return result;
        }
    }
    result.path.setFillRule(Qt::WindingFill);
    QPolygonF corners;
    for (size_t start = 0; start < vertices; ++start) {
        while (out[start]) {
            corners.clear();
            size_t v = start;
            int heading = 0, initial = 0;
            do {
                const int bits = out[v];
                int d;
                // Where two loops meet at a corner, turning right keeps them apart.
                if (!heading) d = bits & -bits;
                else if (bits & turnRight(heading)) d = turnRight(heading);
                else if (bits & heading) d = heading;
                else if (bits & turnLeft(heading)) d = turnLeft(heading);
                else d = bits & -bits;
                if (!d) break;
                out[v] &= uchar(~d);
                if (d != heading) corners.append(QPointF(double(v % stride), double(v / stride)));
                if (!heading) initial = d;
                heading = d;
                v = d == East ? v + 1 : d == West ? v - 1 : d == South ? v + stride : v - stride;
            } while (v != start);
            // The start is a corner unless the loop arrives on the heading it left with.
            if (heading == initial && !corners.isEmpty()) corners.removeFirst();
            if (corners.size() < 3) continue;
            result.path.addPolygon(corners);
            result.path.closeSubpath();
        }
    }
    return result;
}

TracedOutline MagicWand::select(const QImage& image, QPoint seed, const WandSettings& settings) {
    const QImage selected = mask(image, seed, settings);
    if (selected.isNull()) return {};
    return outline(selected);
}

// MARK: - Object

namespace {

QImage eroded(const QImage& mask, bool grow) {
    const int width = mask.width(), height = mask.height();
    QImage result = mask.copy();
    for (int y = 0; y < height; ++y) {
        uchar* out = result.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const bool on = mask.constScanLine(y)[x] != 0;
            if (on == grow) continue;
            // Eroding: a selected pixel with any unselected neighbor goes; growing: an unselected one with any selected
            // neighbor joins.
            bool flips = false;
            for (int ny = std::max(0, y - 1); ny <= std::min(height - 1, y + 1) && !flips; ++ny)
                for (int nx = std::max(0, x - 1); nx <= std::min(width - 1, x + 1); ++nx)
                    if ((mask.constScanLine(ny)[nx] != 0) != on) {
                        flips = true;
                        break;
                    }
            if (flips) out[x] = grow ? 255 : 0;
        }
    }
    return result;
}

// Douglas–Peucker on an open polyline.
void simplify(const QPolygonF& points, int first, int last, double tolerance, QPolygonF& into) {
    if (last <= first + 1) {
        into.append(points[last]);
        return;
    }
    const QPointF a = points[first], b = points[last];
    const double dx = b.x() - a.x(), dy = b.y() - a.y(), length = std::hypot(dx, dy);
    int farthest = first + 1;
    double greatest = 0;
    for (int i = first + 1; i < last; ++i) {
        const QPointF p = points[i];
        const double distance = length > 0 ? std::abs(dy * p.x() - dx * p.y() + b.x() * a.y() - b.y() * a.x()) / length
                                           : std::hypot(p.x() - a.x(), p.y() - a.y());
        if (distance > greatest) greatest = distance, farthest = i;
    }
    if (greatest <= tolerance) {
        into.append(b);
        return;
    }
    simplify(points, first, farthest, tolerance, into);
    simplify(points, farthest, last, tolerance, into);
}

QPolygonF simplifyClosed(QPolygonF points, double tolerance) {
    if (points.size() > 1 && points.first() == points.last()) points.removeLast();
    if (points.size() < 4) return points;
    // Break at a stable extreme so the open-polyline simplifier keeps the whole closed contour.
    int start = 0;
    for (int i = 1; i < points.size(); ++i)
        if (points[i].x() < points[start].x() || (points[i].x() == points[start].x() && points[i].y() < points[start].y())) start = i;
    QPolygonF open = points.mid(start) + points.mid(0, start);
    open.append(open.first());
    QPolygonF simplified{open.first()};
    simplify(open, 0, int(open.size()) - 1, tolerance, simplified);
    if (simplified.size() > 1 && simplified.first() == simplified.last()) simplified.removeLast();
    return simplified.size() >= 3 ? simplified : points;
}

QPolygonF chaikin(QPolygonF points, int iterations) {
    if (points.size() > 1 && points.first() == points.last()) points.removeLast();
    if (points.size() < 3) return points;
    for (int n = 0; n < iterations; ++n) {
        QPolygonF next;
        next.reserve(points.size() * 2);
        for (int i = 0; i < points.size(); ++i) {
            const QPointF a = points[i], b = points[(i + 1) % points.size()];
            next.append(a * 0.75 + b * 0.25);
            next.append(a * 0.25 + b * 0.75);
        }
        points = next;
    }
    return points;
}

} // namespace

QPainterPath ObjectSelection::smoothed(const QPainterPath& path) {
    QPainterPath result;
    result.setFillRule(Qt::WindingFill);
    for (const QPolygonF& subpath : path.toSubpathPolygons()) {
        if (subpath.size() < 3) continue;
        const QPolygonF points = chaikin(simplifyClosed(subpath, 1.6), 3);
        if (points.size() < 3) continue;
        result.addPolygon(points);
        result.closeSubpath();
    }
    return result;
}

TracedOutline ObjectSelection::select(const QImage& image, const QImage& subject, QPoint seed, int edgeOffset, bool smoothEdges) {
    if (image.isNull() || subject.isNull() || !image.rect().contains(seed)) return {};
    const int width = image.width(), height = image.height();
    const QImage found = subject.convertToFormat(QImage::Format_Grayscale8).scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (found.constScanLine(seed.y())[seed.x()] < 128) return {};
    // The finder doesn't tell objects apart, so the object is the part of what it found that touches the click.
    QImage object(width, height, QImage::Format_Grayscale8);
    object.fill(0);
    std::vector<QPoint> stack{seed};
    object.scanLine(seed.y())[seed.x()] = 255;
    while (!stack.empty()) {
        const QPoint p = stack.back();
        stack.pop_back();
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int x = p.x() + dx, y = p.y() + dy;
                if (x < 0 || y < 0 || x >= width || y >= height || object.constScanLine(y)[x] || found.constScanLine(y)[x] < 128) continue;
                object.scanLine(y)[x] = 255;
                stack.emplace_back(x, y);
            }
    }
    // Its edge follows the picture's own edges, as the original's edge-preserving upsample does.
    QImage refined = GuidedMatte::refine(object, image, 5, 1400).convertToFormat(QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        uchar* row = refined.scanLine(y);
        for (int x = 0; x < width; ++x) row[x] = row[x] >= 128 ? 255 : 0;
    }
    for (int step = 0; step < std::min(10, std::abs(edgeOffset)); ++step) refined = eroded(refined, edgeOffset < 0);
    TracedOutline traced = MagicWand::outline(refined);
    if (smoothEdges && !traced.path.isEmpty()) traced.path = smoothed(traced.path);
    return traced;
}

} // namespace pe
