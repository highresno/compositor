#include "document/Distort.h"

#include "document/Flatten.h"

#include "document/BrushStroke.h"
#include "document/EditorSession.h"
#include "document/Selection.h"
#include "document/TransformMath.h"

#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QTransform>
#include <algorithm>
#include <cmath>

namespace pe::DistortWarp {

namespace {
double area(QPointF a, QPointF b, QPointF c) { return (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x()); }

// The affine map taking three source points to three destination points.
std::optional<QTransform> affine(const std::array<QPointF, 3>& from, const std::array<QPointF, 3>& to) {
    const QPointF u = from[1] - from[0], v = from[2] - from[0];
    const QPointF uu = to[1] - to[0], vv = to[2] - to[0];
    const double det = u.x() * v.y() - v.x() * u.y();
    if (std::abs(det) <= 1e-9) return std::nullopt;
    const double a = (uu.x() * v.y() - vv.x() * u.y()) / det, c = (vv.x() * u.x() - uu.x() * v.x()) / det;
    const double b = (uu.y() * v.y() - vv.y() * u.y()) / det, d = (vv.y() * u.x() - uu.y() * v.x()) / det;
    return QTransform(a, b, c, d, to[0].x() - (a * from[0].x() + c * from[0].y()), to[0].y() - (b * from[0].x() + d * from[0].y()));
}

// Where each corner of the image's own pixels lands: a flipped layer shows its pixels mirrored.
Corners imageCorners(const Corners& corners, bool flipX, bool flipY) {
    const auto corner = [&](int x, int y) {
        const int u = flipX ? 1 - x : x, v = flipY ? 1 - y : y;
        static constexpr int order[4] = {0, 1, 3, 2};
        return corners[size_t(order[v * 2 + u])];
    };
    return {corner(0, 0), corner(1, 0), corner(1, 1), corner(0, 1)};
}
} // namespace

Corners corners(const LayerTransform& transform) {
    return {TransformMath::point(transform, {0, 0}), TransformMath::point(transform, {1, 0}), TransformMath::point(transform, {1, 1}),
            TransformMath::point(transform, {0, 1})};
}

bool isUsable(const Corners& c) {
    for (const QPointF& p : c)
        if (!std::isfinite(p.x()) || !std::isfinite(p.y()) || std::abs(p.x()) > 1e6 || std::abs(p.y()) > 1e6) return false;
    return std::abs(area(c[0], c[1], c[2])) > 0.01 && std::abs(area(c[0], c[2], c[3])) > 0.01;
}

bool isConvex(const Corners& c) {
    if (!isUsable(c)) return false;
    double sign = 0;
    for (size_t i = 0; i < 4; ++i) {
        const QPointF a = c[i], b = c[(i + 1) % 4], d = c[(i + 2) % 4];
        const double cross = (b.x() - a.x()) * (d.y() - b.y()) - (b.y() - a.y()) * (d.x() - b.x());
        if (std::abs(cross) <= 0.01) return false;
        if (sign == 0) sign = cross < 0 ? -1 : 1;
        else if ((cross < 0) != (sign < 0)) return false;
    }
    return true;
}

std::function<QPointF(QPointF)> homography(const Corners& c) {
    const double sx = c[0].x() - c[1].x() + c[2].x() - c[3].x(), sy = c[0].y() - c[1].y() + c[2].y() - c[3].y();
    double g = 0, h = 0;
    if (std::abs(sx) > 1e-9 || std::abs(sy) > 1e-9) {
        const double dx1 = c[1].x() - c[2].x(), dx2 = c[3].x() - c[2].x(), dy1 = c[1].y() - c[2].y(), dy2 = c[3].y() - c[2].y();
        const double den = dx1 * dy2 - dx2 * dy1;
        if (std::abs(den) > 1e-12) {
            g = (sx * dy2 - dx2 * sy) / den;
            h = (dx1 * sy - sx * dy1) / den;
        }
    }
    const double a = c[1].x() - c[0].x() + g * c[1].x(), b = c[3].x() - c[0].x() + h * c[3].x(), x0 = c[0].x();
    const double d = c[1].y() - c[0].y() + g * c[1].y(), e = c[3].y() - c[0].y() + h * c[3].y(), y0 = c[0].y();
    return [=](QPointF p) {
        const double w = g * p.x() + h * p.y() + 1;
        return QPointF((a * p.x() + b * p.y() + x0) / w, (d * p.x() + e * p.y() + y0) / w);
    };
}

Corners carried(const LayerTransform& placement, const LayerTransform& transform, const Corners& target) {
    // Into the unit square of `transform` (no flips: the corners follow the box), then through the perspective.
    LayerTransform upright = transform;
    upright.flipX = upright.flipY = false;
    const QTransform toUnit = TransformMath::unitToDocument(upright).inverted();
    const auto map = homography(target);
    Corners result;
    const Corners from = corners(placement);
    for (size_t i = 0; i < 4; ++i) result[i] = map(toUnit.map(from[i]));
    return result;
}

std::optional<Warped> warp(const QImage& image, const LayerTransform& transform, const Corners& shape, bool isMask, std::optional<double> limit) {
    if (image.isNull() || !isUsable(shape)) return std::nullopt;
    double minX = shape[0].x(), maxX = minX, minY = shape[0].y(), maxY = minY;
    for (const QPointF& p : shape) {
        minX = std::min(minX, p.x());
        maxX = std::max(maxX, p.x());
        minY = std::min(minY, p.y());
        maxY = std::max(maxY, p.y());
    }
    minX = std::floor(minX);
    minY = std::floor(minY);
    const QRectF bounds(minX, minY, std::ceil(maxX) - minX, std::ceil(maxY) - minY);
    if (bounds.width() < 1 || bounds.height() < 1 || bounds.width() > DocumentLimits::maxSide || bounds.height() > DocumentLimits::maxSide)
        return std::nullopt;
    LayerTransform placed;
    placed.origin = bounds.topLeft();
    placed.size = bounds.size();
    placed.sampling = transform.sampling;
    if (isMask && image.width() == 1 && image.height() == 1) return Warped{image, placed};
    const double factor = limit ? std::min(1.0, *limit / std::max(bounds.width(), bounds.height())) : 1.0;
    const int width = std::max(1, int(std::ceil(bounds.width() * factor)));
    const int height = std::max(1, int(std::ceil(bounds.height() * factor)));
    const Corners target = imageCorners(shape, transform.flipX, transform.flipY);
    const auto local = [&](QPointF p) { return QPointF((p.x() - bounds.left()) * factor, (p.y() - bounds.top()) * factor); };
    const bool deep = !isMask && image.depth() == 64;
    QImage result(width, height, deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_ARGB32_Premultiplied);
    // A mask hides what's outside the shape.
    result.fill(isMask ? Qt::black : Qt::transparent);
    const QImage source = isMask ? image.convertToFormat(QImage::Format_ARGB32_Premultiplied) : image;
    QPainter painter(&result);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, transform.sampling != Sampling::Nearest);
    painter.setRenderHint(QPainter::Antialiasing);
    const double w = image.width(), h = image.height();
    const QPolygonF sourceRect{QPointF(0, 0), QPointF(w, 0), QPointF(w, h), QPointF(0, h)};
    if (isConvex(shape)) {
        QTransform map;
        const QPolygonF destination{local(target[0]), local(target[1]), local(target[2]), local(target[3])};
        if (!QTransform::quadToQuad(sourceRect, destination, map)) return std::nullopt;
        painter.setTransform(map);
        painter.drawImage(QPointF(0, 0), source);
    } else {
        // No perspective takes the image to a folded shape: each half goes there on its own, as two triangles
        // meeting along the diagonal, with hard edges there so they don't blend twice.
        const QPointF s[4] = {{0, 0}, {double(image.width()), 0}, {double(image.width()), double(image.height())}, {0, double(image.height())}};
        const int halves[2][3] = {{0, 1, 2}, {0, 2, 3}};
        for (const auto& half : halves) {
            const std::array<QPointF, 3> from{s[half[0]], s[half[1]], s[half[2]]};
            const std::array<QPointF, 3> to{local(target[size_t(half[0])]), local(target[size_t(half[1])]), local(target[size_t(half[2])])};
            const auto map = affine(from, to);
            if (!map) continue;
            painter.save();
            QPainterPath triangle;
            triangle.addPolygon(QPolygonF{to[0], to[1], to[2]});
            triangle.closeSubpath();
            painter.setClipPath(triangle);
            painter.setTransform(*map);
            painter.drawImage(QPointF(0, 0), source);
            painter.restore();
        }
    }
    painter.end();
    if (isMask) result = result.convertToFormat(QImage::Format_Grayscale8);
    return Warped{result, placed};
}

} // namespace pe::DistortWarp

// MARK: - EditorSession

namespace pe {

void EditorSession::beginDistort() {
    if (!transform_ || transform_->corners || !transform_->draft.isValid()) return;
    // Distorting redraws the pixels, which would turn a smart object into plain pixels without asking.
    QList<QUuid> targets = transform_->group ? transform_->originals.keys() : QList<QUuid>{transform_->layerID};
    for (const QUuid& id : targets)
        if (const Layer* layer = document_ ? document_->layer(id) : nullptr; layer && layer->isSmartObject()) {
            emit actionRefused(tr("Can’t Distort a Smart Object"),
                               tr("“%1” is a smart object. Move, scale, turn and flip it freely, or choose Layer › Smart Objects › "
                                  "Rasterize Layer to distort its pixels.").arg(layer->name));
            return;
        }
    transform_->corners = DistortWarp::corners(transform_->draft);
    transform_->persistent = true;
    transform_->fromFields = false;
    emit overlayChanged();
}

void EditorSession::previewCorners(const DistortWarp::Corners& corners) {
    if (!transform_ || !transform_->corners || !DistortWarp::isUsable(corners) || *transform_->corners == corners) return;
    transform_->corners = corners;
    emit canvasPreviewChanged();
    emit overlayChanged();
}

std::optional<std::pair<LayerTransform, DistortWarp::Corners>> EditorSession::distortTarget(const QUuid& layerID) const {
    if (!transform_ || !transform_->corners) return std::nullopt;
    if (!transform_->group) {
        if (transform_->layerID != layerID) return std::nullopt;
        return std::pair{transform_->draft, *transform_->corners};
    }
    const auto it = transform_->originals.constFind(layerID);
    if (it == transform_->originals.constEnd()) return std::nullopt;
    const LayerTransform transform = TransformMath::following(*it, transform_->box, transform_->draft);
    const DistortWarp::Corners corners = DistortWarp::carried(transform, transform_->draft, *transform_->corners);
    if (!DistortWarp::isUsable(corners)) return std::nullopt;
    return std::pair{transform, corners};
}

namespace {
// A layer resampled into its distorted shape, its mask with it, both trimmed to what shows (`limit` for previews).
std::optional<Layer> distorted(const Layer& layer, const LayerTransform& transform, const DistortWarp::Corners& corners,
                               std::optional<double> limit) {
    const auto warped = DistortWarp::warp(layer.image, transform, corners, false, limit);
    if (!warped) return std::nullopt;
    Layer result = layer;
    result.image = warped->image;
    result.transform = warped->transform;
    QRect crop = warped->image.rect();
    if (!limit) {
        // A distorted shape rarely fills its box: the layer hugs what's there.
        const QRect visible = opaqueBounds(warped->image);
        if (!visible.isEmpty() && visible != crop) {
            crop = visible;
            result.image = warped->image.copy(crop);
            result.transform.origin += QPointF(crop.topLeft());
            result.transform.size = QSizeF(crop.size());
        }
    }
    if (layer.mask) {
        // A mask placed apart is first brought onto the layer's grid, so it warps with the layer and covers it again.
        const QImage mask = layer.mask->pixels.size() == QSize(1, 1) ? layer.mask->pixels
                            : layer.mask->placement   ? maskOnLayerGrid(layer, layerPixelGrid(layer))
                                                      : expandedMaskPixels(layer);
        if (const auto warpedMask = DistortWarp::warp(mask, transform, corners, true, limit)) {
            QImage pixels = warpedMask->image;
            if (pixels.size() != QSize(1, 1) && crop != warped->image.rect()) pixels = pixels.copy(crop);
            result.mask->pixels = pixels;
            result.mask->placement.reset();
        }
    }
    return result;
}
} // namespace

void EditorSession::commitDistort(const TransformEdit& edit) {
    distortPreviews_.clear();
    QList<QUuid> ids;
    if (edit.group)
        for (auto it = edit.originals.cbegin(); it != edit.originals.cend(); ++it) ids.append(it.key());
    else
        ids.append(edit.layerID);
    // The target needs the edit in place; it's put back just for this.
    transform_ = edit;
    QHash<QUuid, Layer> results;
    for (const QUuid& id : ids) {
        const Layer* layer = document_->layer(id);
        const auto target = distortTarget(id);
        if (!layer || !target) continue;
        if (const auto result = distorted(*layer, target->first, target->second, std::nullopt)) results.insert(id, *result);
    }
    transform_.reset();
    if (results.isEmpty()) return;
    this->edit(edit.group ? QStringLiteral("Distort Layers") : QStringLiteral("Distort"), [&](Document& doc) {
        for (Layer& layer : doc.layers)
            if (results.contains(layer.id)) layer = results.value(layer.id);
    });
}

// The canvas's preview of a distortion in progress: each layer warped at preview size, kept while its corners hold.
void EditorSession::applyDistortPreview(Document& shown) const {
    if (!transform_ || !transform_->corners) return;
    for (Layer& layer : shown.layers) {
        const auto target = distortTarget(layer.id);
        if (!target || layer.image.isNull()) continue;
        const Layer* original = document_->layer(layer.id);
        if (!original) continue;
        const auto cached = distortPreviews_.constFind(layer.id);
        if (cached != distortPreviews_.constEnd() && cached->corners == target->second && cached->transform == target->first &&
            cached->layer.id == layer.id) {
            layer = cached->layer;
            continue;
        }
        if (const auto result = distorted(*original, target->first, target->second, 2048.0)) {
            distortPreviews_.insert(layer.id, DistortPreview{target->second, target->first, *result});
            layer = *result;
        }
    }
}

} // namespace pe
