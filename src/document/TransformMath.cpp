#include "document/TransformMath.h"

#include "document/Flatten.h"

#include <QSet>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace pe::TransformMath {

const std::array<QPointF, 8>& handles() {
    static const std::array<QPointF, 8> list = {QPointF(0, 0), QPointF(0.5, 0), QPointF(1, 0), QPointF(1, 0.5),
                                                QPointF(1, 1), QPointF(0.5, 1), QPointF(0, 1), QPointF(0, 0.5)};
    return list;
}

double radians(const LayerTransform& t) { return std::fmod(t.rotation, 360.0) * std::numbers::pi / 180.0; }

QPointF point(const LayerTransform& t, QPointF unit) {
    const double x = (unit.x() - 0.5) * t.size.width(), y = (unit.y() - 0.5) * t.size.height();
    const double a = radians(t);
    const QPointF c = t.center();
    return QPointF(c.x() + x * std::cos(a) - y * std::sin(a), c.y() + x * std::sin(a) + y * std::cos(a));
}

bool contains(const LayerTransform& t, QPointF p) {
    const double x = p.x() - t.center().x(), y = p.y() - t.center().y();
    const double a = radians(t);
    return std::abs(x * std::cos(a) + y * std::sin(a)) <= t.size.width() / 2 &&
           std::abs(-x * std::sin(a) + y * std::cos(a)) <= t.size.height() / 2;
}

std::array<QPointF, 4> corners(const LayerTransform& t) {
    return {point(t, QPointF(0, 0)), point(t, QPointF(1, 0)), point(t, QPointF(1, 1)), point(t, QPointF(0, 1))};
}

QRectF bounds(const LayerTransform& t) {
    const auto c = corners(t);
    double minX = c[0].x(), maxX = minX, minY = c[0].y(), maxY = minY;
    for (const QPointF& p : c) {
        minX = std::min(minX, p.x());
        maxX = std::max(maxX, p.x());
        minY = std::min(minY, p.y());
        maxY = std::max(maxY, p.y());
    }
    return QRectF(QPointF(minX, minY), QPointF(maxX, maxY));
}

LayerTransform rounded(const LayerTransform& t) {
    LayerTransform result = t;
    result.origin = QPointF(std::round(t.origin.x()), std::round(t.origin.y()));
    result.size = QSizeF(std::max(1.0, std::round(t.size.width())), std::max(1.0, std::round(t.size.height())));
    result.rotation = std::round(t.rotation);
    return result;
}

QTransform unitToDocument(const LayerTransform& t) { return layerToDocument(t, QSize(1, 1)); }

LayerTransform placing(const QTransform& map, const LayerTransform& like) {
    const double a = map.m11(), b = map.m12(), c = map.m21(), d = map.m22();
    const double sign = like.flipX ? -1 : 1;
    const double angle = std::atan2(b * sign, a * sign);
    const double along = -c * std::sin(angle) + d * std::cos(angle);
    const QPointF middle = map.map(QPointF(0.5, 0.5));
    LayerTransform result = like;
    result.size = QSizeF(std::hypot(a, b), std::abs(along));
    const double degrees = angle * 180 / std::numbers::pi;
    result.rotation = degrees + std::round((like.rotation - degrees) / 360) * 360;
    result.flipY = along < 0;
    result.origin = QPointF(middle.x() - result.size.width() / 2, middle.y() - result.size.height() / 2);
    return result;
}

LayerTransform following(const LayerTransform& t, const LayerTransform& from, const LayerTransform& to) {
    if (from == to) return t;
    // A plain move carries exactly.
    if (from.size == to.size && from.rotation == to.rotation && from.flipX == to.flipX && from.flipY == to.flipY) {
        LayerTransform moved = t;
        moved.origin += to.origin - from.origin;
        return moved;
    }
    // Qt applies the left matrix first: unit → document → the box's unit square → the new box.
    return placing(unitToDocument(t) * unitToDocument(from).inverted() * unitToDocument(to), t);
}

LayerTransform Drag::updated(QPointF p, bool lockRatio, bool shift, bool fromCenter) const {
    LayerTransform result = original;
    switch (mode) {
    case Mode::Move: {
        double dx = p.x() - start.x(), dy = p.y() - start.y();
        if (shift) (std::abs(dx) >= std::abs(dy) ? dy : dx) = 0;
        result.origin += QPointF(dx, dy);
        break;
    }
    case Mode::Rotate: {
        const QPointF c = original.center();
        const double delta = std::atan2(p.y() - c.y(), p.x() - c.x()) - std::atan2(start.y() - c.y(), start.x() - c.x());
        result.rotation += delta * 180 / std::numbers::pi;
        if (shift) result.rotation = std::round(result.rotation / 15) * 15;
        break;
    }
    case Mode::Resize: {
        const QPointF h = handles()[size_t(handle)];
        const QPointF anchorUnit = fromCenter ? QPointF(0.5, 0.5) : QPointF(1 - h.x(), 1 - h.y());
        const QPointF anchor = point(original, anchorUnit);
        // The handle where it was grabbed plus the pointer's travel, so nothing jumps on the grab.
        const QPointF grabbed = point(original, h);
        const double dx = grabbed.x() + p.x() - start.x() - anchor.x();
        const double dy = grabbed.y() + p.y() - start.y() - anchor.y();
        const double span = fromCenter ? 2 : 1;
        const double r = radians(original);
        const double localX = (dx * std::cos(r) + dy * std::sin(r)) * span;
        const double localY = (-dx * std::sin(r) + dy * std::cos(r)) * span;
        const double sx = h.x() * 2 - 1, sy = h.y() * 2 - 1;
        // Past the opposite side the layer turns over rather than stopping at nothing.
        const double rawWidth = sx == 0 ? original.size.width() : localX * sx;
        const double rawHeight = sy == 0 ? original.size.height() : localY * sy;
        const bool mirroredX = rawWidth < 0, mirroredY = rawHeight < 0;
        double width = std::max(1.0, std::abs(rawWidth));
        double height = std::max(1.0, std::abs(rawHeight));
        if (lockRatio != shift) {
            double factor;
            if (sx == 0) factor = height / original.size.height();
            else if (sy == 0) factor = width / original.size.width();
            else {
                // Projected onto the original diagonal.
                const double w = original.size.width(), hh = original.size.height();
                factor = std::max(1 / std::min(w, hh), (localX * sx * w + localY * sy * hh) / (w * w + hh * hh));
            }
            width = original.size.width() * factor;
            height = original.size.height() * factor;
        }
        result.size = QSizeF(width, height);
        if (mirroredX) result.flipX = !result.flipX;
        if (mirroredY) result.flipY = !result.flipY;
        const double offsetX = (0.5 - anchorUnit.x()) * width * (mirroredX ? -1 : 1);
        const double offsetY = (0.5 - anchorUnit.y()) * height * (mirroredY ? -1 : 1);
        const QPointF center(anchor.x() + offsetX * std::cos(r) - offsetY * std::sin(r),
                             anchor.y() + offsetX * std::sin(r) + offsetY * std::cos(r));
        result.origin = QPointF(center.x() - width / 2, center.y() - height / 2);
        break;
    }
    }
    return result.isValid() ? result : original;
}

namespace {
std::pair<double, std::optional<double>> shift(const QList<double>& guides, const QList<double>& targets, double tolerance) {
    std::optional<std::pair<double, double>> best;
    for (double guide : guides)
        for (double target : targets) {
            const double move = target - guide;
            if (std::abs(move) > tolerance) continue;
            if (best && std::abs(best->first) <= std::abs(move)) continue;
            best = std::make_pair(move, target);
        }
    if (!best) return {0, std::nullopt};
    return {best->first, best->second};
}
} // namespace

Snap snapOffset(const QRectF& box, const QList<double>& xs, const QList<double>& ys, double tolerance) {
    const auto horizontal = shift({box.left(), box.center().x(), box.right()}, xs, tolerance);
    const auto vertical = shift({box.top(), box.center().y(), box.bottom()}, ys, tolerance);
    return Snap{QPointF(horizontal.first, vertical.first), horizontal.second, vertical.second};
}

void snapTargets(const Document& document, const QSet<QUuid>& moving, QList<double>& xs, QList<double>& ys, bool includeCenters) {
    xs = {0.0, double(document.width)};
    ys = {0.0, double(document.height)};
    if (includeCenters) {
        xs << document.width / 2.0;
        ys << document.height / 2.0;
    }
    for (const Layer& layer : document.layers) {
        if (layer.isGroup || layer.image.isNull() || moving.contains(layer.id) || !document.isEffectivelyVisible(layer)) continue;
        const QRectF box = bounds(layer.transform);
        xs << std::round(box.left()) << std::round(box.right());
        ys << std::round(box.top()) << std::round(box.bottom());
        if (includeCenters) {
            xs << std::round(box.center().x());
            ys << std::round(box.center().y());
        }
    }
}

} // namespace pe::TransformMath
