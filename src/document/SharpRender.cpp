#include "document/SharpRender.h"

#include "document/Artboard.h"
#include "document/Flatten.h"
#include "document/Text.h"
#include "document/TransformMath.h"
#include "document/Vector.h"

#include <QPainter>
#include <cmath>

namespace pe {

bool hasSharpLayers(const Document& document, const QRectF& region) {
    for (const Layer& layer : document.layers) {
        if (!(liveVector(layer) || liveText(layer)) || !document.isEffectivelyVisible(layer) || !layer.transform.isValid()) continue;
        if (TransformMath::bounds(layer.transform).intersects(region)) return true;
    }
    return false;
}

QImage renderSharp(const Document& source, const QRectF& region, double scale) {
    if (!(scale > 0) || region.isEmpty() || !hasSharpLayers(source, region)) return {};
    const QSize size(int(std::ceil(region.width() * scale)), int(std::ceil(region.height() * scale)));
    if (size.isEmpty() || qint64(size.width()) * size.height() > 40'000'000) return {};
    // The region becomes the whole canvas, `scale` times as large.
    const QTransform toCanvas = QTransform::fromTranslate(-region.x(), -region.y()) * QTransform::fromScale(scale, scale);
    Document doc = source;
    doc.width = size.width();
    doc.height = size.height();
    doc.selection.reset();
    doc.guides.clear();
    LayerTransform canvas;
    canvas.size = QSizeF(size);
    for (Layer& layer : doc.layers) {
        const LayerTransform old = layer.transform;
        const auto vector = liveVector(layer);
        const auto text = liveText(layer);
        const auto clip = vectorMask(layer);
        const bool clipOn = vectorMaskEnabled(layer);
        if (auto board = artboard(layer)) {
            board->rect = toCanvas.mapRect(board->rect);
            setArtboard(layer, board);
        }
        // A mask on the layer's own pixels is placed where it shows, as those pixels are about to be redrawn.
        if ((vector || text) && layer.mask && !layer.mask->placement) layer.mask->placement = old;
        if (layer.mask && layer.mask->placement && layer.mask->placement->isValid())
            layer.mask->placement = TransformMath::placing(TransformMath::unitToDocument(*layer.mask->placement) * toCanvas, *layer.mask->placement);
        const bool shows = old.isValid() && TransformMath::bounds(old).intersects(region);
        if ((vector || text) && shows) {
            QImage pixels(size, QImage::Format_ARGB32_Premultiplied);
            pixels.fill(Qt::transparent);
            QPainter painter(&pixels);
            painter.setRenderHint(QPainter::Antialiasing);
            if (vector) {
                painter.setTransform(frameToDocument(*vector, old) * toCanvas);
                paintVector(painter, vector->path, vector->style, 1);
            } else {
                painter.setTransform(layerToDocument(old, textImageSize(*text)) * toCanvas);
                painter.setPen(Qt::NoPen);
                for (const auto& [color, outline] : textOutlines(*text)) painter.fillPath(outline, color);
            }
            painter.end();
            layer.image = pixels;
            layer.transform = canvas;
            layer.liveImageKey = 0;
        } else if (old.isValid()) {
            layer.transform = TransformMath::placing(TransformMath::unitToDocument(old) * toCanvas, old);
        }
        if (clip) setVectorMask(layer, clip->mapped(toCanvas), clipOn);
    }
    return flattenDocument(doc);
}

} // namespace pe
