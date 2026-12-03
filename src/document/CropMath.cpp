#include "document/CropMath.h"

#include <QStringList>
#include <cmath>

namespace pe::CropMath {

std::optional<double> ratio(const QString& text) {
    const QStringList parts = text.split(QLatin1Char(':'));
    if (parts.size() != 2) return std::nullopt;
    bool okW = false, okH = false;
    const double width = parts[0].trimmed().replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&okW);
    const double height = parts[1].trimmed().replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&okH);
    if (!okW || !okH || !std::isfinite(width) || !std::isfinite(height) || width <= 0 || height <= 0) return std::nullopt;
    const double value = width / height;
    const double limit = DocumentLimits::maxSide;
    if (!std::isfinite(value) || value < 1 / limit || value > limit) return std::nullopt;
    return value;
}

QRectF snapped(const QRectF& rect) {
    const QRectF r = rect.normalized();
    const double x = std::round(r.left()), y = std::round(r.top());
    return QRectF(x, y, std::max(1.0, std::round(r.right()) - x), std::max(1.0, std::round(r.bottom()) - y));
}

bool valid(const QRectF& rect) {
    const double limit = DocumentLimits::maxSide;
    return std::isfinite(rect.x()) && std::isfinite(rect.y()) && std::isfinite(rect.width()) && std::isfinite(rect.height()) &&
           rect.width() >= 1 && rect.width() <= limit && rect.height() >= 1 && rect.height() <= limit &&
           std::abs(rect.x()) <= 1'000'000 && std::abs(rect.y()) <= 1'000'000;
}

QRectF create(QPointF start, QPointF end, std::optional<double> ratio, bool symmetric) {
    double dx = end.x() - start.x(), dy = end.y() - start.y();
    if (ratio) {
        if (std::abs(dx) > std::abs(dy) * *ratio) dy = (dy < 0 ? -1 : 1) * std::abs(dx) / *ratio;
        else dx = (dx < 0 ? -1 : 1) * std::abs(dy) * *ratio;
    }
    if (symmetric)
        return snapped(QRectF(start.x() - std::abs(dx), start.y() - std::abs(dy), std::abs(dx) * 2, std::abs(dy) * 2));
    return snapped(QRectF(std::min(start.x(), start.x() + dx), std::min(start.y(), start.y() + dy), std::abs(dx), std::abs(dy)));
}

QRectF Drag::updated(QPointF point, std::optional<double> ratio, bool symmetric) const {
    switch (mode) {
    case Mode::Create: return create(start, point, ratio, symmetric);
    case Mode::Move: return snapped(original.translated(point - start));
    case Mode::Resize: {
        LayerTransform box;
        box.origin = original.topLeft();
        box.size = original.size();
        const TransformMath::Drag drag{box, start, TransformMath::Drag::Mode::Resize, handle};
        const LayerTransform next = drag.updated(point, ratio.has_value(), false, symmetric);
        return snapped(QRectF(next.origin, next.size));
    }
    }
    return original;
}

namespace {
std::optional<double> nearest(double value, const QList<double>& targets, double tolerance) {
    std::optional<double> best;
    for (double target : targets) {
        if (std::abs(target - value) > tolerance) continue;
        if (best && std::abs(*best - value) <= std::abs(target - value)) continue;
        best = target;
    }
    return best;
}
} // namespace

QRectF Snap::apply(const QRectF& rect, const Drag& drag, QPointF point, std::optional<double> ratio, bool symmetric) const {
    if (tolerance <= 0) return rect;
    bool horizontal = true, vertical = true;
    switch (drag.mode) {
    case Drag::Mode::Move: {
        const auto shift = [&](std::initializer_list<double> edges, const QList<double>& targets) {
            std::optional<double> best;
            for (double edge : edges)
                if (const auto target = nearest(edge, targets, tolerance)) {
                    const double delta = *target - edge;
                    if (!best || std::abs(delta) < std::abs(*best)) best = delta;
                }
            return best.value_or(0);
        };
        return rect.translated(shift({rect.left(), rect.right()}, xs), shift({rect.top(), rect.bottom()}, ys));
    }
    case Drag::Mode::Create:
        if (ratio) return rect;
        break;
    case Drag::Mode::Resize: {
        if (ratio) return rect;
        const QPointF handle = TransformMath::handles()[drag.handle];
        horizontal = handle.x() != 0.5;
        vertical = handle.y() != 0.5;
        break;
    }
    }
    double left = rect.left(), top = rect.top(), right = rect.right(), bottom = rect.bottom();
    if (horizontal) {
        if (std::abs(point.x() - left) <= std::abs(point.x() - right)) {
            if (const auto x = nearest(left, xs, tolerance); x && *x < right) left = *x;
        } else if (const auto x = nearest(right, xs, tolerance); x && *x > left) right = *x;
    }
    if (vertical) {
        if (std::abs(point.y() - top) <= std::abs(point.y() - bottom)) {
            if (const auto y = nearest(top, ys, tolerance); y && *y < bottom) top = *y;
        } else if (const auto y = nearest(bottom, ys, tolerance); y && *y > top) bottom = *y;
    }
    if (symmetric) {
        // The snapped (dragged) edge sets the half size; the opposite edge mirrors it about the center.
        const QPointF center = drag.mode == Drag::Mode::Create ? drag.start : drag.original.center();
        if (horizontal) {
            const double half = point.x() >= center.x() ? right - center.x() : center.x() - left;
            if (half >= 0.5) { left = center.x() - half; right = center.x() + half; }
        }
        if (vertical) {
            const double half = point.y() >= center.y() ? bottom - center.y() : center.y() - top;
            if (half >= 0.5) { top = center.y() - half; bottom = center.y() + half; }
        }
    }
    return QRectF(left, top, right - left, bottom - top);
}

} // namespace pe::CropMath
