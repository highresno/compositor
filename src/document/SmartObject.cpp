#include "document/SmartObject.h"

#include "document/Artboard.h"
#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "document/LayerEffects.h"
#include "document/Selection.h"

#include <QHash>
#include <algorithm>
#include <QPolygonF>
#include <QTransform>
#include <cmath>

namespace pe::SmartObject {

QImage render(const Document& contents) {
    if (hasDeepLayers(contents)) return flattenDocumentDeep(contents).convertToFormat(QImage::Format_RGBA64_Premultiplied);
    return flattenDocument(contents).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
}

void setContents(Layer& layer, std::shared_ptr<const Document> contents) {
    layer.smart = std::move(contents);
    layer.image = layer.smart ? render(*layer.smart) : QImage();
    layer.smartImageKey = layer.image.cacheKey();
    // Whatever else the old pixels were (a shape, text, a GIF frame) they aren't any more.
    layer.liveImageKey = 0;
    layer.hdr.reset();
    layer.hdrImageKey = 0;
}

void replaceContents(Layer& layer, std::shared_ptr<const Document> contents) {
    if (!contents) return;
    const QSize before = layer.smart ? QSize(layer.smart->width, layer.smart->height) : layer.image.size();
    const QSize after(contents->width, contents->height);
    const LayerTransform was = layer.transform;
    setContents(layer, std::move(contents));
    if (before == after || before.isEmpty()) return;
    // The same scale as before, about the same center.
    const double sx = was.size.width() / before.width(), sy = was.size.height() / before.height();
    LayerTransform now = was;
    now.size = QSizeF(after.width() * sx, after.height() * sy);
    now.origin = was.center() - QPointF(now.size.width() / 2, now.size.height() / 2);
    if (!now.isValid()) return;
    layer.transform = now;
    // A mask on the layer's own grid would stretch to the new picture: it keeps covering what it covered.
    if (layer.mask && !layer.mask->placement) layer.mask->placement = was;
}

int nestingDepth(const Document& document) {
    int deepest = 0;
    for (const Layer& layer : document.layers)
        if (layer.smart) deepest = std::max(deepest, 1 + nestingDepth(*layer.smart));
    return deepest;
}

namespace {

// Where a layer's box lands on the document.
QRectF documentBounds(const LayerTransform& transform) {
    return layerToDocument(transform, QSize(1, 1)).map(QPolygonF(QRectF(0, 0, 1, 1))).boundingRect();
}

QRect outward(const QRectF& rect) {
    return QRect(QPoint(int(std::floor(rect.left())), int(std::floor(rect.top()))),
                 QPoint(int(std::ceil(rect.right())) - 1, int(std::ceil(rect.bottom())) - 1));
}

// How far a layer's effects can reach past its pixels, at most.
double effectsReach(const Layer& layer) {
    const LayerEffects effects = layerEffects(layer).visible();
    if (effects.isEmpty()) return 0;
    // Generous: strokes, glows and shadows each stay within a few hundred pixels; whatever's left empty is trimmed.
    return 1024;
}

void shiftContents(Document& contents, QPointF shift) {
    for (Layer& layer : contents.layers) translateLayer(layer, shift);
}

} // namespace

std::optional<Packed> pack(const Document& source, const QSet<QUuid>& ids) {
    QSet<QUuid> included;
    for (const QUuid& id : ids) {
        if (!source.layer(id)) continue;
        included.insert(id);
        included |= source.descendantIDs(id);
    }
    if (included.isEmpty()) return std::nullopt;

    Document contents;
    contents.id = QUuid::createUuid();
    contents.resolution = source.resolution;
    QRectF box;
    double reach = 0;
    for (const Layer& layer : source.layers) {
        if (!included.contains(layer.id)) continue;
        Layer copy = layer;
        if (!included.contains(copy.parentID)) copy.parentID = QUuid();
        if (!included.contains(copy.maskSourceID)) copy.maskSourceID = QUuid();
        if (!copy.isGroup && !copy.image.isNull() && !copy.hasAdjustment()) {
            box = box.united(documentBounds(copy.transform));
            reach = std::max(reach, effectsReach(copy));
        }
        contents.layers.append(copy);
    }
    // Nothing with pixels (blank layers, adjustments alone): the canvas.
    if (box.isEmpty()) box = QRectF(0, 0, source.width, source.height);
    QRect bounds = outward(box.adjusted(-reach, -reach, reach, reach));
    if (bounds.width() < 1 || bounds.height() < 1) return std::nullopt;
    if (reach > 0) {
        // Drawn with the room the effects might need, then cut to what they really cover.
        if (bounds.width() > DocumentLimits::maxSide || bounds.height() > DocumentLimits::maxSide) {
            bounds = bounds.intersected(outward(box).adjusted(-256, -256, 256, 256));
        }
        Document probe = contents;
        probe.width = bounds.width();
        probe.height = bounds.height();
        if (probe.width > DocumentLimits::maxSide || probe.height > DocumentLimits::maxSide) return std::nullopt;
        shiftContents(probe, -QPointF(bounds.topLeft()));
        const QRect drawn = opaqueBounds(flattenDocument(probe));
        if (!drawn.isEmpty()) bounds = drawn.translated(bounds.topLeft());
        else bounds = outward(box);
    }
    if (bounds.width() > DocumentLimits::maxSide || bounds.height() > DocumentLimits::maxSide) return std::nullopt;
    contents.width = bounds.width();
    contents.height = bounds.height();
    shiftContents(contents, -QPointF(bounds.topLeft()));
    // The topmost of them is the one chosen inside.
    for (auto it = contents.layers.crbegin(); it != contents.layers.crend(); ++it)
        if (it->parentID.isNull()) {
            contents.activeLayerID = it->id;
            break;
        }
    EditorSession::releaseDetachedClipping(contents.layers);
    return Packed{contents, bounds};
}

Document fromImage(const QImage& image, const QString& name, double resolution) {
    Document contents;
    contents.id = QUuid::createUuid();
    contents.width = image.width();
    contents.height = image.height();
    contents.resolution = resolution;
    Layer layer;
    layer.id = QUuid::createUuid();
    layer.name = name.trimmed().isEmpty() ? QStringLiteral("Layer 1") : name;
    layer.transform.size = QSizeF(image.size());
    layer.image = image.depth() > 32 ? image.convertToFormat(QImage::Format_RGBA64_Premultiplied)
                                     : image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    contents.layers.append(layer);
    contents.activeLayerID = layer.id;
    return contents;
}

Layer makeLayer(std::shared_ptr<const Document> contents, const QString& name, const QRectF& bounds) {
    Layer layer;
    layer.id = QUuid::createUuid();
    layer.name = name.trimmed().isEmpty() ? QStringLiteral("Smart Object") : name;
    layer.transform.origin = bounds.topLeft();
    layer.transform.size = bounds.size();
    layer.transform.sampling = Sampling::High;
    setContents(layer, std::move(contents));
    return layer;
}

std::shared_ptr<const Document> independentCopy(const Document& contents) {
    auto copy = std::make_shared<Document>(contents);
    copy->id = QUuid::createUuid();
    return copy;
}

} // namespace pe::SmartObject
