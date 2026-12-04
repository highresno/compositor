#include "document/Flatten.h"
#include "document/Artboard.h"
#include "document/Vector.h"

#include "document/AdjustmentJson.h"
#include "document/Adjustments.h"
#include "document/BlendMath.h"
#include "document/Hdr.h"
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

using Surface = QImage; // Document-sized: Format_ARGB32_Premultiplied, or Format_RGBA64_Premultiplied for 16-bit merges.

QImage::Format surfaceFormat(bool deep) { return deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_ARGB32_Premultiplied; }


// One pixel layout's channels as 0...1 floats, so the blending loops run on 8- and 16-bit surfaces alike.
template <typename P> struct Channels;
template <> struct Channels<QRgb> {
    static constexpr float max = 255.0f;
    static int r(QRgb p) { return qRed(p); }
    static int g(QRgb p) { return qGreen(p); }
    static int b(QRgb p) { return qBlue(p); }
    static int a(QRgb p) { return qAlpha(p); }
    static QRgb make(int r, int g, int b, int a) { return qRgba(r, g, b, a); }
    static QRgb unpremultiplied(QRgb p) { return qUnpremultiply(p); }
};
template <> struct Channels<QRgba64> {
    static constexpr float max = 65535.0f;
    static int r(QRgba64 p) { return p.red(); }
    static int g(QRgba64 p) { return p.green(); }
    static int b(QRgba64 p) { return p.blue(); }
    static int a(QRgba64 p) { return p.alpha(); }
    static QRgba64 make(int r, int g, int b, int a) { return QRgba64::fromRgba64(quint16(r), quint16(g), quint16(b), quint16(a)); }
    static QRgba64 unpremultiplied(QRgba64 p) { return p.unpremultiplied(); }
};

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

// An HDR layer's light as floats, decoded once from its OpenEXR.
QImage hdrPixels(const Layer& layer) {
    static QCache<qint64, QImage> cache(256 * 1024 * 1024);
    static QMutex guard;
    const qint64 key = layer.hdrImageKey; // Unique to the picture, unlike the OpenEXR's address.
    {
        QMutexLocker lock(&guard);
        if (const QImage* found = cache.object(key)) return *found;
    }
    QImage image = Hdr::floatImage(*layer.hdr);
    if (image.size() != layer.image.size()) return {};
    QMutexLocker lock(&guard);
    cache.insert(key, new QImage(image), int(std::min<qint64>(qint64(image.sizeInBytes()), INT_MAX)));
    return image;
}

class Flattener {
public:
    // `hdr`: in floats, keeping HDR layers' light brighter than white (16-bit merges otherwise).
    Flattener(const Document& doc, QRect region, bool deep, bool hdr = false)
        : doc_(doc), region_(region), deep_(deep || hdr), hdr_(hdr),
          format_(hdr ? QImage::Format_RGBA32FPx4_Premultiplied : surfaceFormat(deep)) {
        for (const Layer& layer : doc.layers) byID_.insert(layer.id, &layer);
    }

    QImage run() {
        Surface canvas = blank();
        drawChildren(QUuid(), canvas, 1.0, {});
        return deep_ ? canvas : canvas.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    }

private:
    Surface blank() const {
        Surface s(region_.size(), format_);
        s.fill(Qt::transparent);
        return s;
    }

    // A layer's own pixels with its raster mask applied, placed on the document, with its effects unless `bare` (a
    // clipping base clips by its pixels alone). Null when it draws nothing.
    Surface placedLayer(const Layer& layer, bool bare = false) {
        if (layer.image.isNull() || layer.isGroup || layer.hasAdjustment()) return {};
        const LayerEffects effects = bare ? LayerEffects{} : layerEffects(layer).visible();
        QHash<QUuid, Surface>& placed = effects.isEmpty() ? placed_ : styled_;
        if (auto it = placed.constFind(layer.id); it != placed.constEnd()) return *it;
        if (!effects.isEmpty()) {
            QImage mask = layer.mask && layer.mask->enabled && !layer.mask->pixels.isNull() ? maskOnLayerGrid(layer, layer.image.size()) : QImage();
            // A vector mask shapes the effects too (a shadow of what shows), on the layer's own grid.
            if (vectorMaskEnabled(layer)) {
                const QImage shape = vectorMaskPixels(layer);
                if (mask.isNull()) mask = shape;
                else {
                    mask = mask.convertToFormat(QImage::Format_Grayscale8).scaled(shape.size());
                    for (int y = 0; y < mask.height(); ++y) {
                        uchar* m = mask.scanLine(y);
                        const uchar* v = shape.constScanLine(y);
                        for (int x = 0; x < mask.width(); ++x) m[x] = uchar((m[x] * v[x] + 127) / 255);
                    }
                }
            }
            const auto rendered = LayerEffectsRenderer::cached(layer.image, mask, effects);
            if (!rendered.image.isNull()) {
                const LayerTransform grown = LayerEffectsRenderer::placed(layer.transform, layer.image.size(), rendered.inset);
                Surface surface = blank();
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
        Surface surface = blank();
        if (crop.isEmpty()) {
            placed_.insert(layer.id, surface);
            return surface;
        }
        QImage own = layer.image;
        if (hdr_ && layer.isHdr())
            if (QImage light = hdrPixels(layer); !light.isNull()) own = light;
        QImage pixels = (crop == own.rect() ? own : own.copy(crop)).convertToFormat(format_);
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
        clipToVectorMask(layer, surface);
        placed_.insert(layer.id, surface);
        return surface;
    }

    // A vector mask clips the placed layer to its path, drawn sharp at the region's resolution.
    void clipToVectorMask(const Layer& layer, Surface& surface) const {
        if (!vectorMaskEnabled(layer)) return;
        const auto path = vectorMask(layer);
        if (!path) return;
        QImage coverage(surface.size(), QImage::Format_ARGB32_Premultiplied);
        coverage.fill(Qt::transparent);
        QPainter c(&coverage);
        c.setRenderHint(QPainter::Antialiasing);
        c.translate(-region_.x(), -region_.y());
        c.fillPath(path->painterPath(), Qt::black);
        c.end();
        QPainter p(&surface);
        p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        p.drawImage(0, 0, coverage);
    }

    // A path's coverage over the region, drawn sharp at its resolution.
    Surface pathCoverage(const QPainterPath& path) const {
        Surface coverage(region_.size(), QImage::Format_ARGB32_Premultiplied);
        coverage.fill(Qt::transparent);
        QPainter c(&coverage);
        c.setRenderHint(QPainter::Antialiasing);
        c.translate(-region_.x(), -region_.y());
        c.fillPath(path, Qt::black);
        return coverage;
    }

    // What a clipping base contributes as alpha: its own coverage, itself clipped to its base in turn.
    Surface clipCoverage(const Layer& base, int depth) {
        Surface coverage = placedLayer(base, true);
        if (coverage.isNull()) return blank();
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
        Surface surface = blank();
        QPainter p(&surface);
        QImage alpha = maskAlpha(folder.mask->pixels).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        drawPlaced(p, alpha, layerToDocument(folder.transform, alpha.size()), folder.transform, region_.topLeft());
        return surface;
    }

    // A mask placed apart on the document, its edge tone all around it.
    Surface placedMask(const LayerMask& mask) {
        Surface surface = blank();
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
                if (vectorMaskEnabled(layer))
                    if (const auto path = vectorMask(layer)) inner.append(pathCoverage(path->painterPath()));
                if (const auto board = artboard(layer)) {
                    // An artboard shows its content only within its frame, over its background.
                    QPainterPath frame;
                    frame.addRect(board->rect);
                    inner.append(pathCoverage(frame));
                    if (board->background && board->background->alpha() > 0) {
                        Surface fill = blank();
                        fill.fill(*board->background);
                        QPainter p(&fill);
                        p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
                        for (const Surface& mask : inner) p.drawImage(0, 0, mask);
                        p.end();
                        composite(fill, canvas, BlendMode::Normal, opacity * layer.opacity);
                    }
                }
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
        if (hdr_) {
            // Adjustments work at 16 bits: what's under one comes back to white.
            Surface deep = canvas.convertToFormat(QImage::Format_RGBA64_Premultiplied);
            const QImage::Format format = format_;
            hdr_ = false;
            format_ = QImage::Format_RGBA64_Premultiplied;
            drawAdjustment(layer, deep, opacity, masks);
            hdr_ = true;
            format_ = format;
            canvas = deep.convertToFormat(format_);
            return;
        }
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
        QImage changed = Adjustments::apply(canvas, *settings, QPointF(region_.topLeft()), 1, job).convertToFormat(format_);
        if (layer.blendMode != BlendMode::Normal) {
            if (deep_) blendChanged<QRgba64>(canvas, changed, layer.blendMode);
            else blendChanged<QRgb>(canvas, changed, layer.blendMode);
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
        if (deep_) mixThrough<QRgba64>(canvas, changed, coverage, strength);
        else mixThrough<QRgb>(canvas, changed, coverage, strength);
    }

    // An adjustment's changed colors blended with those under them at full coverage, the coverage under them kept.
    template <typename P> static void blendChanged(const Surface& canvas, Surface& changed, BlendMode mode) {
        using C = Channels<P>;
        for (int y = 0; y < canvas.height(); ++y) {
            const P* below = reinterpret_cast<const P*>(canvas.constScanLine(y));
            P* out = reinterpret_cast<P*>(changed.scanLine(y));
            for (int x = 0; x < canvas.width(); ++x) {
                const int a = C::a(below[x]);
                if (a == 0) continue;
                const P s = C::unpremultiplied(out[x]), d = C::unpremultiplied(below[x]);
                const float sp[4] = {C::r(s) / C::max, C::g(s) / C::max, C::b(s) / C::max, 1};
                float dp[4] = {C::r(d) / C::max, C::g(d) / C::max, C::b(d) / C::max, 1};
                blendPixel(mode, sp, dp);
                const auto scaled = [a](float v) { return int(std::lround(std::clamp(v, 0.0f, 1.0f) * a)); };
                out[x] = C::make(scaled(dp[0]), scaled(dp[1]), scaled(dp[2]), a);
            }
        }
    }

    // `changed` shown over `canvas` through `coverage` (8-bit alpha) at `strength`.
    template <typename P> static void mixThrough(Surface& canvas, const Surface& changed, const Surface& coverage, float strength) {
        using C = Channels<P>;
        for (int y = 0; y < canvas.height(); ++y) {
            const QRgb* c = reinterpret_cast<const QRgb*>(coverage.constScanLine(y));
            const P* s = reinterpret_cast<const P*>(changed.constScanLine(y));
            P* d = reinterpret_cast<P*>(canvas.scanLine(y));
            for (int x = 0; x < canvas.width(); ++x) {
                const float t = qAlpha(c[x]) / 255.0f * strength;
                if (t <= 0 || d[x] == s[x]) continue;
                const auto mix = [t](int from, int to) { return int(std::lround(from + (to - from) * t)); };
                d[x] = C::make(mix(C::r(d[x]), C::r(s[x])), mix(C::g(d[x]), C::g(s[x])), mix(C::b(d[x]), C::b(s[x])),
                               mix(C::a(d[x]), C::a(s[x])));
            }
        }
    }

    void composite(const Surface& source, Surface& canvas, BlendMode mode, double opacity) const {
        if (hdr_) compositeFloat(source, canvas, mode, opacity);
        else if (deep_) compositeAs<QRgba64>(source, canvas, mode, opacity);
        else compositeAs<QRgb>(source, canvas, mode, opacity);
    }

    template <typename P> static void compositeAs(const Surface& source, Surface& canvas, BlendMode mode, double opacity) {
        using C = Channels<P>;
        const float alpha = float(opacity);
        for (int y = 0; y < canvas.height(); ++y) {
            const P* src = reinterpret_cast<const P*>(source.constScanLine(y));
            P* dst = reinterpret_cast<P*>(canvas.scanLine(y));
            for (int x = 0; x < canvas.width(); ++x) {
                const P s = src[x];
                if (C::a(s) == 0) continue;
                const float sp[4] = {C::r(s) / C::max * alpha, C::g(s) / C::max * alpha, C::b(s) / C::max * alpha, C::a(s) / C::max * alpha};
                float dp[4] = {C::r(dst[x]) / C::max, C::g(dst[x]) / C::max, C::b(dst[x]) / C::max, C::a(dst[x]) / C::max};
                blendPixel(mode, sp, dp);
                const auto scaled = [](float v) { return int(std::lround(std::clamp(v, 0.0f, 1.0f) * C::max)); };
                const int a = scaled(dp[3]);
                dst[x] = C::make(std::min(scaled(dp[0]), a), std::min(scaled(dp[1]), a), std::min(scaled(dp[2]), a), a);
            }
        }
    }

    // In floats: light past white stays (never below black, and coverage within 0...1).
    static void compositeFloat(const Surface& source, Surface& canvas, BlendMode mode, double opacity) {
        const float alpha = float(opacity);
        for (int y = 0; y < canvas.height(); ++y) {
            const auto* src = reinterpret_cast<const float*>(source.constScanLine(y));
            auto* dst = reinterpret_cast<float*>(canvas.scanLine(y));
            for (int x = 0; x < canvas.width() * 4; x += 4) {
                if (src[x + 3] <= 0) continue;
                const float sp[4] = {src[x] * alpha, src[x + 1] * alpha, src[x + 2] * alpha, src[x + 3] * alpha};
                float dp[4] = {dst[x], dst[x + 1], dst[x + 2], dst[x + 3]};
                blendPixel(mode, sp, dp);
                for (int c = 0; c < 3; ++c) dst[x + c] = std::isfinite(dp[c]) ? std::max(0.0f, dp[c]) : 0.0f;
                dst[x + 3] = std::clamp(dp[3], 0.0f, 1.0f);
            }
        }
    }

    const Document& doc_;
    QRect region_;
    bool deep_;
    bool hdr_;
    QImage::Format format_;
    QHash<QUuid, const Layer*> byID_;
    QHash<QUuid, Surface> placed_;
    QHash<QUuid, Surface> styled_; // With their effects.
};

} // namespace

QImage flattenDocument(const Document& document) {
    if (document.width <= 0 || document.height <= 0) return {};
    return Flattener(document, QRect(QPoint(0, 0), document.size()), false).run();
}

QString sampleLayersName(SampleLayers sample) {
    switch (sample) {
    case SampleLayers::Current: return QStringLiteral("Current Layer");
    case SampleLayers::CurrentAndBelow: return QStringLiteral("Current & Below");
    case SampleLayers::All: return QStringLiteral("All Layers");
    }
    return {};
}

SampleLayers nextSampleLayers(SampleLayers sample) { return SampleLayers((int(sample) + 1) % 3); }

Document documentThrough(const Document& document, const QUuid& layerID) {
    Document result = document;
    const int active = document.indexOf(layerID);
    if (active < 0) return result;
    QSet<QUuid> kept = document.descendantIDs(layerID);
    for (const Layer* layer = &document.layers[active]; layer && !layer->parentID.isNull(); layer = document.layer(layer->parentID)) {
        if (kept.contains(layer->parentID)) break; // A loop in broken data.
        kept.insert(layer->parentID);
    }
    for (int index = active + 1; index < result.layers.size(); ++index)
        if (!kept.contains(result.layers[index].id)) result.layers[index].visible = false;
    return result;
}

QImage flattenDocument(const Document& document, const QRect& region) {
    const QRect clipped = region.intersected(QRect(QPoint(0, 0), document.size()));
    if (clipped.isEmpty()) return {};
    return Flattener(document, clipped, false).run();
}

QImage flattenDocumentDeep(const Document& document) {
    if (document.width <= 0 || document.height <= 0) return {};
    return Flattener(document, QRect(QPoint(0, 0), document.size()), true).run();
}

QImage flattenDocumentHdr(const Document& document) {
    if (document.width <= 0 || document.height <= 0) return {};
    return Flattener(document, QRect(QPoint(0, 0), document.size()), true, true).run();
}

bool hasHdrLayers(const Document& document) {
    return std::any_of(document.layers.cbegin(), document.layers.cend(), [](const Layer& layer) { return layer.visible && layer.isHdr(); });
}

bool hasDeepLayers(const Document& document) {
    return std::any_of(document.layers.cbegin(), document.layers.cend(),
                       [](const Layer& layer) { return !layer.image.isNull() && layer.image.depth() > 32; });
}

} // namespace pe
