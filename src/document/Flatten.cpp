#include "document/Flatten.h"

#include "document/AdjustmentJson.h"
#include "document/Adjustments.h"
#include "document/BlendMath.h"
#include "document/LayerEffects.h"

#include <QHash>
#include <QCache>
#include <QMutex>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace pe {

QTransform layerToDocument(const LayerTransform& t, QSize pixelSize) {
    const double sx = t.size.width() / std::max(1, pixelSize.width());
    const double sy = t.size.height() / std::max(1, pixelSize.height());
    const QPointF center = t.center();
    QTransform m;
    m.translate(center.x(), center.y());
    m.rotate(t.rotation);
    m.scale(t.flipX ? -sx : sx, t.flipY ? -sy : sy);
    m.translate(-pixelSize.width() / 2.0, -pixelSize.height() / 2.0);
    return m;
}

namespace {

using Surface = QImage; // Format_ARGB32_Premultiplied, document-sized.

Surface blankSurface(QSize size) {
    Surface s(size, QImage::Format_ARGB32_Premultiplied);
    s.fill(Qt::transparent);
    return s;
}

// A grayscale mask as an alpha-only image QPainter can combine with DestinationIn.
QImage maskAlpha(const QImage& mask) {
    QImage alpha(mask.size(), QImage::Format_Alpha8);
    for (int y = 0; y < mask.height(); ++y) memcpy(alpha.scanLine(y), mask.constScanLine(y), size_t(mask.width()));
    return alpha;
}

} // namespace

// Placed masks resampled into their layers' grids, kept for the redraws that follow.
QImage maskOnLayerGrid(const Layer& layer, QSize grid) {
    if (!layer.mask || layer.mask->pixels.isNull()) return {};
    const LayerMask& mask = *layer.mask;
    if (!mask.placement || samePlacement(*mask.placement, layer.transform) || grid.isEmpty()) return mask.pixels;
    static QCache<QString, QImage> cache(256 * 1024 * 1024);
    static QMutex guard; // Export flattens off the main thread.
    const LayerTransform& at = *mask.placement;
    const auto describe = [](const LayerTransform& t) {
        return QStringLiteral("%1,%2,%3,%4,%5,%6,%7").arg(t.origin.x()).arg(t.origin.y()).arg(t.size.width()).arg(t.size.height())
            .arg(t.rotation).arg(int(t.flipX)).arg(int(t.flipY));
    };
    const QString key = QStringLiteral("%1|%2|%3|%4x%5").arg(mask.pixels.cacheKey()).arg(describe(at), describe(layer.transform)).arg(grid.width()).arg(grid.height());
    {
        QMutexLocker lock(&guard);
        if (const QImage* hit = cache.object(key)) return *hit;
    }
    const int background = maskBackground(mask.pixels);
    QImage canvas(grid, QImage::Format_RGB32);
    if (canvas.isNull()) return mask.pixels;
    canvas.fill(QColor(background, background, background));
    {
        QPainter p(&canvas);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setTransform(layerToDocument(at, mask.pixels.size()) * layerToDocument(layer.transform, grid).inverted());
        p.drawImage(QPointF(0, 0), mask.pixels.convertToFormat(QImage::Format_RGB32));
    }
    QImage gray = canvas.convertToFormat(QImage::Format_Grayscale8);
    QMutexLocker lock(&guard);
    cache.insert(key, new QImage(gray), int(std::min<qint64>(qint64(gray.sizeInBytes()), INT_MAX)));
    return gray;
}

namespace {

// `toDocument` maps the image's pixels onto the document; `origin` is the document point at the surface's top-left.
void drawPlaced(QPainter& painter, const QImage& image, const QTransform& toDocument, const LayerTransform& transform, QPoint origin) {
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform, transform.sampling != Sampling::Nearest);
    painter.setRenderHint(QPainter::Antialiasing, transform.rotation != 0);
    painter.setTransform(toDocument * QTransform::fromTranslate(-origin.x(), -origin.y()));
    painter.drawImage(QPointF(0, 0), image);
    painter.restore();
}

class Flattener {
public:
    Flattener(const Document& doc, QRect region) : doc_(doc), region_(region) {
        for (const Layer& layer : doc.layers) byID_.insert(layer.id, &layer);
    }

    QImage run() {
        Surface canvas = blankSurface(region_.size());
        drawChildren(QUuid(), canvas, 1.0, {});
        return canvas.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    }

private:
    // A layer's own pixels with its raster mask applied, placed on the document, with its effects unless `bare` (a
    // clipping base clips by its pixels alone). Null when it draws nothing.
    Surface placedLayer(const Layer& layer, bool bare = false) {
        if (layer.image.isNull() || layer.isGroup || layer.hasAdjustment()) return {};
        const LayerEffects effects = bare ? LayerEffects{} : layerEffects(layer).visible();
        QHash<QUuid, Surface>& placed = effects.isEmpty() ? placed_ : styled_;
        if (auto it = placed.constFind(layer.id); it != placed.constEnd()) return *it;
        if (!effects.isEmpty()) {
            const QImage mask = layer.mask && layer.mask->enabled && !layer.mask->pixels.isNull() ? maskOnLayerGrid(layer, layer.image.size()) : QImage();
            const auto rendered = LayerEffectsRenderer::cached(layer.image, mask, effects);
            if (!rendered.image.isNull()) {
                const LayerTransform grown = LayerEffectsRenderer::placed(layer.transform, layer.image.size(), rendered.inset);
                Surface surface = blankSurface(region_.size());
                QPainter p(&surface);
                drawPlaced(p, rendered.image, layerToDocument(grown, rendered.image.size()), grown, region_.topLeft());
                p.end();
                styled_.insert(layer.id, surface);
                return surface;
            }
        }
        const QTransform toDocument = layerToDocument(layer.transform, layer.image.size());
        // Only the pixels that land in the region (with a margin for smooth sampling).
        const QRect crop = toDocument.inverted().mapRect(QRectF(region_)).toAlignedRect().adjusted(-2, -2, 2, 2).intersected(layer.image.rect());
        Surface surface = blankSurface(region_.size());
        if (crop.isEmpty()) {
            placed_.insert(layer.id, surface);
            return surface;
        }
        QImage pixels = (crop == layer.image.rect() ? layer.image : layer.image.copy(crop)).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (layer.mask && layer.mask->enabled && !layer.mask->pixels.isNull()) {
            QPainter p(&pixels);
            p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            // A mask covers the layer's own pixels; a 1x1 mask stretches over all of them.
            p.drawImage(QRectF(QPointF(-crop.x(), -crop.y()), QSizeF(layer.image.size())), maskAlpha(maskOnLayerGrid(layer, layer.image.size())));
        }
        QPainter p(&surface);
        drawPlaced(p, pixels, QTransform::fromTranslate(crop.x(), crop.y()) * toDocument, layer.transform, region_.topLeft());
        p.end();
        placed_.insert(layer.id, surface);
        return surface;
    }

    // What a clipping base contributes as alpha: its own coverage, itself clipped to its base in turn.
    Surface clipCoverage(const Layer& base, int depth) {
        Surface coverage = placedLayer(base, true);
        if (coverage.isNull()) return blankSurface(region_.size());
        if (!base.maskSourceID.isNull() && depth < 256) {
            if (const Layer* next = byID_.value(base.maskSourceID)) {
                QPainter p(&coverage);
                p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
                p.drawImage(0, 0, clipCoverage(*next, depth + 1));
            }
        }
        return coverage;
    }

    // A folder's raster mask placed on the document through the folder's transform.
    Surface folderMask(const Layer& folder) {
        if (folder.mask->placement) return placedMask(*folder.mask);
        Surface surface = blankSurface(region_.size());
        QPainter p(&surface);
        QImage alpha = maskAlpha(folder.mask->pixels).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        drawPlaced(p, alpha, layerToDocument(folder.transform, alpha.size()), folder.transform, region_.topLeft());
        return surface;
    }

    // A mask placed apart on the document, its edge tone all around it.
    Surface placedMask(const LayerMask& mask) {
        Surface surface = blankSurface(region_.size());
        surface.fill(QColor(0, 0, 0, maskBackground(mask.pixels)));
        QPainter p(&surface);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setTransform(layerToDocument(*mask.placement, mask.pixels.size()) * QTransform::fromTranslate(-region_.x(), -region_.y()));
        p.drawImage(QPointF(0, 0), maskAlpha(mask.pixels).convertToFormat(QImage::Format_ARGB32_Premultiplied));
        return surface;
    }

    // Children of `parentID` bottom to top. Folders pass through: their children blend straight onto `canvas`,
    // carrying the folder's opacity and masks.
    void drawChildren(const QUuid& parentID, Surface& canvas, double opacity, const QList<Surface>& masks) {
        for (const int index : doc_.childIndexes(parentID)) {
            const Layer& layer = doc_.layers[index];
            if (!layer.visible) continue;
            // A layer clipped to a hidden base doesn't show either.
            if (!layer.maskSourceID.isNull()) {
                const Layer* base = byID_.value(layer.maskSourceID);
                if (!base || !base->visible) continue;
            }
            if (layer.isGroup) {
                QList<Surface> inner = masks;
                if (layer.mask && layer.mask->enabled && !layer.mask->pixels.isNull()) inner.append(folderMask(layer));
                drawChildren(layer.id, canvas, opacity * layer.opacity, inner);
                continue;
            }
            if (layer.hasAdjustment()) {
                drawAdjustment(layer, canvas, opacity * layer.opacity, masks);
                continue;
            }
            Surface source = placedLayer(layer);
            if (source.isNull()) continue;
            source = source.copy();
            QPainter p(&source);
            p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            for (const Surface& mask : masks) p.drawImage(0, 0, mask);
            if (!layer.maskSourceID.isNull())
                if (const Layer* base = byID_.value(layer.maskSourceID)) p.drawImage(0, 0, clipCoverage(*base, 0));
            p.end();
            composite(source, canvas, layer.blendMode, opacity * layer.opacity);
        }
    }

    // An adjustment layer (EditorCanvas.swift adjusted, covered): everything under it so far, changed, shown through its
    // mask, its folders' masks and its opacity. In a blend mode the changed colors blend with those under them at full
    // coverage, and the coverage under them comes back after, so soft edges aren't thickened.
    void drawAdjustment(const Layer& layer, Surface& canvas, double opacity, const QList<Surface>& masks) {
        const auto settings = AdjustmentJson::decode(layer.extra.value(QStringLiteral("adjustment")).toObject());
        if (!settings || settings->isIdentity() || !(opacity > 0)) return;
        // A filter runs on the canvas as drawn so far: carried on past the document's edges, Vignette framing the document.
        FilterJob job;
        const QRect document(QPoint(0, 0), doc_.size());
        if (region_.left() <= document.left()) job.canvasSides |= FilterJob::Left;
        if (region_.top() <= document.top()) job.canvasSides |= FilterJob::Top;
        if (region_.right() >= document.right()) job.canvasSides |= FilterJob::Right;
        if (region_.bottom() >= document.bottom()) job.canvasSides |= FilterJob::Bottom;
        job.frame = QRectF(document.translated(-region_.topLeft()));
        job.toPixels = QTransform::fromTranslate(-region_.left(), -region_.top());
        job.side = std::max(document.width(), document.height());
        QImage changed = Adjustments::apply(canvas, *settings, QPointF(region_.topLeft()), 1, job)
                             .convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (layer.blendMode != BlendMode::Normal) {
            for (int y = 0; y < canvas.height(); ++y) {
                const QRgb* below = reinterpret_cast<const QRgb*>(canvas.constScanLine(y));
                QRgb* out = reinterpret_cast<QRgb*>(changed.scanLine(y));
                for (int x = 0; x < canvas.width(); ++x) {
                    const int a = qAlpha(below[x]);
                    if (a == 0) continue;
                    const QRgb s = qUnpremultiply(out[x]), d = qUnpremultiply(below[x]);
                    const float sp[4] = {qRed(s) / 255.0f, qGreen(s) / 255.0f, qBlue(s) / 255.0f, 1};
                    float dp[4] = {qRed(d) / 255.0f, qGreen(d) / 255.0f, qBlue(d) / 255.0f, 1};
                    blendPixel(layer.blendMode, sp, dp);
                    const auto to8 = [a](float v) { return int(std::lround(std::clamp(v, 0.0f, 1.0f) * a)); };
                    out[x] = qRgba(to8(dp[0]), to8(dp[1]), to8(dp[2]), a);
                }
            }
        }
        Surface coverage(region_.size(), QImage::Format_ARGB32_Premultiplied);
        coverage.fill(Qt::white);
        {
            QPainter p(&coverage);
            p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            if (layer.mask && layer.mask->enabled && !layer.mask->pixels.isNull() && layer.mask->placement) {
                p.drawImage(0, 0, placedMask(*layer.mask));
            } else if (layer.mask && layer.mask->enabled && !layer.mask->pixels.isNull()) {
                LayerTransform placement = layer.transform;
                if (!placement.isValid()) {
                    placement = LayerTransform();
                    placement.size = QSizeF(doc_.size());
                }
                const QImage alpha = maskAlpha(layer.mask->pixels).convertToFormat(QImage::Format_ARGB32_Premultiplied);
                drawPlaced(p, alpha, layerToDocument(placement, alpha.size()), placement, region_.topLeft());
            }
            for (const Surface& mask : masks) p.drawImage(0, 0, mask);
            if (!layer.maskSourceID.isNull())
                if (const Layer* base = byID_.value(layer.maskSourceID)) p.drawImage(0, 0, clipCoverage(*base, 0));
        }
        const float strength = float(std::min(1.0, opacity));
        for (int y = 0; y < canvas.height(); ++y) {
            const QRgb* c = reinterpret_cast<const QRgb*>(coverage.constScanLine(y));
            const QRgb* s = reinterpret_cast<const QRgb*>(changed.constScanLine(y));
            QRgb* d = reinterpret_cast<QRgb*>(canvas.scanLine(y));
            for (int x = 0; x < canvas.width(); ++x) {
                const float t = qAlpha(c[x]) / 255.0f * strength;
                if (t <= 0 || d[x] == s[x]) continue;
                const auto mix = [t](int from, int to) { return int(std::lround(from + (to - from) * t)); };
                d[x] = qRgba(mix(qRed(d[x]), qRed(s[x])), mix(qGreen(d[x]), qGreen(s[x])), mix(qBlue(d[x]), qBlue(s[x])),
                             mix(qAlpha(d[x]), qAlpha(s[x])));
            }
        }
    }

    static void composite(const Surface& source, Surface& canvas, BlendMode mode, double opacity) {
        const float alpha = float(opacity);
        for (int y = 0; y < canvas.height(); ++y) {
            const QRgb* src = reinterpret_cast<const QRgb*>(source.constScanLine(y));
            QRgb* dst = reinterpret_cast<QRgb*>(canvas.scanLine(y));
            for (int x = 0; x < canvas.width(); ++x) {
                const QRgb s = src[x];
                if (qAlpha(s) == 0) continue;
                const float sp[4] = {qRed(s) / 255.0f * alpha, qGreen(s) / 255.0f * alpha, qBlue(s) / 255.0f * alpha,
                                     qAlpha(s) / 255.0f * alpha};
                float dp[4] = {qRed(dst[x]) / 255.0f, qGreen(dst[x]) / 255.0f, qBlue(dst[x]) / 255.0f, qAlpha(dst[x]) / 255.0f};
                blendPixel(mode, sp, dp);
                const auto to8 = [](float v) { return int(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
                const int a = to8(dp[3]);
                dst[x] = qRgba(std::min(to8(dp[0]), a), std::min(to8(dp[1]), a), std::min(to8(dp[2]), a), a);
            }
        }
    }

    const Document& doc_;
    QRect region_;
    QHash<QUuid, const Layer*> byID_;
    QHash<QUuid, Surface> placed_;
    QHash<QUuid, Surface> styled_; // With their effects.
};

} // namespace

QImage flattenDocument(const Document& document) {
    if (document.width <= 0 || document.height <= 0) return {};
    return Flattener(document, QRect(QPoint(0, 0), document.size())).run();
}

QImage flattenDocument(const Document& document, const QRect& region) {
    const QRect clipped = region.intersected(QRect(QPoint(0, 0), document.size()));
    if (clipped.isEmpty()) return {};
    return Flattener(document, clipped).run();
}

} // namespace pe
