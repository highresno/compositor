// Layer › Convert to 16-Bit / Convert to 8-Bit (DeepLayers.swift, MIT, Robbie Tilton).

#include "document/EditorSession.h"
#include "document/Gif.h"
#include "pixels/DitherPixels.h"

#include <QSet>

namespace pe {

namespace {

bool isDeep(const QImage& image) { return !image.isNull() && image.depth() > 32; }

// The selected layers and those inside selected folders that hold pixels of their own to convert. GIF layers keep
// their frames in an 8-bit grid, so converting only the shown frame would be lost on playback.
QList<QUuid> depthTargets(const Document& document, const QSet<QUuid>& selected) {
    const auto isSelected = [&](const Layer& layer) {
        QUuid id = layer.id;
        for (int seen = 0; !id.isNull() && seen < 64; ++seen) {
            if (selected.contains(id)) return true;
            const Layer* current = document.layer(id);
            id = current ? current->parentID : QUuid();
        }
        return false;
    };
    QList<QUuid> targets;
    for (const Layer& layer : document.layers)
        if (isSelected(layer) && !layer.isGroup && !layer.hasAdjustment() && !layer.hasText() && !Gif::isAnimated(layer) && !layer.isSmartObject())
            targets.append(layer.id);
    return targets;
}

// 16-bit premultiplied pixels rounded to 8 bits with a step's worth of fixed noise, so gradients don't band.
QImage dithered(const QImage& deep) {
    const QImage wide = deep.convertToFormat(QImage::Format_RGBA64_Premultiplied);
    QImage result(wide.size(), QImage::Format_RGBA8888_Premultiplied);
    if (result.isNull()) return {};
    std::vector<uint16_t> packed(size_t(wide.width()) * size_t(wide.height()) * 4);
    for (int y = 0; y < wide.height(); ++y)
        memcpy(packed.data() + size_t(y) * size_t(wide.width()) * 4, wide.constScanLine(y), size_t(wide.width()) * 8);
    dither_quantize16(packed.data(), result.bits(), size_t(wide.width()), size_t(wide.height()), size_t(result.bytesPerLine()));
    return result;
}

} // namespace

bool EditorSession::canConvertToSixteenBit() const {
    if (!document_ || !canEditLayers()) return false;
    const QList<QUuid> targets = depthTargets(*document_, selectedLayerIDs() + QSet<QUuid>{document_->activeLayerID});
    return std::any_of(targets.cbegin(), targets.cend(), [this](const QUuid& id) { return !isDeep(document_->layer(id)->image); });
}

bool EditorSession::canConvertToEightBit() const {
    if (!document_ || !canEditLayers()) return false;
    const QList<QUuid> targets = depthTargets(*document_, selectedLayerIDs() + QSet<QUuid>{document_->activeLayerID});
    return std::any_of(targets.cbegin(), targets.cend(), [this](const QUuid& id) { return isDeep(document_->layer(id)->image); });
}

void EditorSession::convertLayers(bool toSixteenBit) {
    if (!(toSixteenBit ? canConvertToSixteenBit() : canConvertToEightBit())) return;
    commitTransform();
    const QList<QUuid> targets = depthTargets(*document_, selectedLayerIDs() + QSet<QUuid>{document_->activeLayerID});
    QHash<QUuid, Layer> converted;
    for (const QUuid& id : targets) {
        Layer layer = *document_->layer(id);
        if (toSixteenBit) {
            if (isDeep(layer.image)) continue;
            if (layer.image.isNull()) {
                // A blank layer: clear 16-bit pixels over the canvas, to paint smooth gradients on.
                layer.image = QImage(document_->size(), QImage::Format_RGBA64_Premultiplied);
                if (layer.image.isNull()) continue;
                layer.image.fill(Qt::transparent);
                layer.transform = LayerTransform();
                layer.transform.size = QSizeF(document_->size());
            } else {
                layer.image = layer.image.convertToFormat(QImage::Format_RGBA64_Premultiplied);
            }
        } else {
            if (!isDeep(layer.image)) continue;
            layer.image = dithered(layer.image);
            if (layer.image.isNull()) continue;
        }
        converted.insert(id, layer);
    }
    if (converted.isEmpty()) return;
    edit(toSixteenBit ? tr("Convert to 16-Bit") : tr("Convert to 8-Bit"), [&](Document& doc) {
        for (Layer& layer : doc.layers)
            if (auto it = converted.constFind(layer.id); it != converted.constEnd()) {
                layer.image = it->image;
                layer.transform = it->transform;
            }
    });
}

} // namespace pe
