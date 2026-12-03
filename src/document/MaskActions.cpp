// Layer masks, inverting pixels and clipping masks on the session (LayerMask.swift, SelectionEdits.swift,
// LiveLayerMask.swift).

#include "document/EditorSession.h"
#include "document/Flatten.h"

#include <algorithm>

namespace pe {

bool EditorSession::canEditMask() const { return canEditLayers() && selectedLayerIDs().size() == 1 && activeLayer(); }

bool EditorSession::isMaskSelected() const {
    const Layer* layer = activeLayer();
    return layer && layer->id == maskTarget_ && layer->mask && selectedLayerIDs().size() == 1;
}

void EditorSession::selectLayerTarget(const QUuid& id, bool mask) {
    resolveGradient();
    if (!document_ || !document_->layer(id) || brush_) return;
    const bool before = isMaskSelected();
    selectLayers({id}, id);
    maskTarget_ = mask && document_->layer(id)->mask ? id : QUuid();
    if (before != isMaskSelected()) {
        emit activeLayerChanged();
        emit paletteChanged();
    }
}

void EditorSession::addLayerMask(bool revealing) {
    if (!canEditMask() || activeLayer()->mask) return;
    finishOpacityEdit();
    const Layer& layer = *activeLayer();
    const QUuid id = layer.id;
    LayerMask mask;
    const auto clip = currentSelectionClip();
    if (clip) {
        // With a selection, as Photoshop's Add Layer Mask: Reveal Selection (white inside, black outside) or, with Alt,
        // Hide Selection, on the layer's own pixel grid. The selection is used up in the same step.
        mask.pixels = QImage(layerPixelGrid(layer), QImage::Format_Grayscale8);
        if (mask.pixels.isNull()) return;
        mask.pixels.fill(revealing ? QColor(Qt::black) : QColor(Qt::white));
        const double inside = revealing ? 255 : 0, outside = 255 - inside;
        forEachCovered(mask.pixels.size(), layerToDocument(maskTransform(layer), mask.pixels.size()), *clip, [&](int x, int y, double c) {
            mask.pixels.scanLine(y)[x] = uchar(std::lround(inside * c + outside * (1 - c)));
        });
    } else {
        mask.pixels = QImage(1, 1, QImage::Format_Grayscale8);
        mask.pixels.fill(revealing ? QColor(Qt::white) : QColor(Qt::black));
    }
    maskTarget_ = id;
    const QString label = clip ? (revealing ? QStringLiteral("Reveal Selection") : QStringLiteral("Hide Selection"))
                               : (revealing ? QStringLiteral("Add Reveal-All Mask") : QStringLiteral("Add Hide-All Mask"));
    edit(label, [&](Document& doc) {
        if (Layer* target = doc.layer(id)) target->mask = mask;
        if (clip) doc.selection.reset();
    });
    emit paletteChanged();
}

void EditorSession::toggleLayerMask() {
    if (!canEditMask() || !activeLayer()->mask) return;
    finishOpacityEdit();
    const QUuid id = activeLayer()->id;
    const bool enabled = activeLayer()->mask->enabled;
    edit(enabled ? QStringLiteral("Disable Layer Mask") : QStringLiteral("Enable Layer Mask"), [&](Document& doc) {
        if (Layer* layer = doc.layer(id); layer && layer->mask) layer->mask->enabled = !enabled;
    });
}

void EditorSession::toggleMaskAlone(const QUuid& id) {
    const bool showing = maskAloneLayerID() == id;
    selectLayerTarget(id, true);
    if (!document_ || document_->activeLayerID != id || !isMaskSelected()) return;
    maskAloneID_ = showing ? QUuid() : id;
    emit viewOptionsChanged();
    emit canvasPreviewChanged();
}

void EditorSession::stopViewingMaskAlone() {
    if (std::exchange(maskAloneID_, QUuid()).isNull()) return;
    emit viewOptionsChanged();
    emit canvasPreviewChanged();
}

QUuid EditorSession::maskAloneLayerID() const {
    const Layer* layer = activeLayer();
    return !maskAloneID_.isNull() && isMaskSelected() && layer && layer->id == maskAloneID_ && layer->mask ? layer->id : QUuid();
}

bool EditorSession::canCopyMask(const QUuid& source, const QUuid& target) const {
    if (!document_ || !canEditLayers() || source == target) return false;
    const Layer* from = document_->layer(source);
    const Layer* to = document_->layer(target);
    return from && from->mask && to && !to->isGroup;
}

void EditorSession::copyMask(const QUuid& source, const QUuid& target) {
    if (!canCopyMask(source, target)) return;
    commitTransform();
    finishOpacityEdit();
    const Layer* from = document_->layer(source);
    LayerMask mask = *from->mask;
    mask.placement = maskTransform(*from);
    const bool replacing = document_->layer(target)->mask.has_value();
    edit(replacing ? QStringLiteral("Replace Layer Mask") : QStringLiteral("Copy Layer Mask"), [&](Document& doc) {
        Layer* layer = doc.layer(target);
        if (!layer) return;
        // A uniform mask looks the same anywhere; one that lands exactly on its new layer covers it.
        if (mask.pixels.size() == QSize(1, 1) || samePlacement(*mask.placement, layer->transform)) mask.placement.reset();
        layer->mask = mask;
    });
    selectLayerTarget(target, true);
}

void EditorSession::toggleMaskLink(const QUuid& id) {
    const Layer* layer = document_ ? document_->layer(id) : nullptr;
    if (!layer || !layer->mask || !canEditLayers()) return;
    commitTransform();
    finishOpacityEdit();
    const bool linked = layer->mask->linked;
    edit(linked ? QStringLiteral("Unlink Layer Mask") : QStringLiteral("Link Layer Mask"), [&](Document& doc) {
        if (Layer* target = doc.layer(id); target && target->mask) target->mask->linked = !linked;
    });
}

void EditorSession::deleteLayerMask() {
    if (!canEditMask() || !activeLayer()->mask) return;
    finishOpacityEdit();
    const QUuid id = activeLayer()->id;
    maskTarget_ = QUuid();
    edit(QStringLiteral("Delete Layer Mask"), [&](Document& doc) {
        if (Layer* layer = doc.layer(id)) layer->mask.reset();
    });
    emit paletteChanged();
}

bool EditorSession::canInvert() const {
    if (!canPaint()) return false;
    return isMaskSelected() || !activeLayer()->image.isNull();
}

namespace {

// Premultiplied, a color's inverse is its alpha less itself; transparent pixels stay transparent.
QImage inverted(const QImage& image) {
    QImage result = image;
    if (image.format() == QImage::Format_Grayscale8) {
        result.invertPixels();
        return result;
    }
    if (image.depth() > 32) {
        result = result.convertToFormat(QImage::Format_RGBA64_Premultiplied);
        for (int y = 0; y < result.height(); ++y) {
            QRgba64* row = reinterpret_cast<QRgba64*>(result.scanLine(y));
            for (int x = 0; x < result.width(); ++x) {
                const quint16 a = row[x].alpha();
                row[x] = QRgba64::fromRgba64(quint16(a - std::min(a, row[x].red())), quint16(a - std::min(a, row[x].green())),
                                             quint16(a - std::min(a, row[x].blue())), a);
            }
        }
        return result;
    }
    const QImage::Format format = image.format();
    result = result.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < result.height(); ++y) {
        QRgb* row = reinterpret_cast<QRgb*>(result.scanLine(y));
        for (int x = 0; x < result.width(); ++x) {
            const int a = qAlpha(row[x]);
            row[x] = qRgba(a - std::min(a, qRed(row[x])), a - std::min(a, qGreen(row[x])), a - std::min(a, qBlue(row[x])), a);
        }
    }
    return result.convertToFormat(format);
}

} // namespace

void EditorSession::invertPixels() {
    if (!canInvert()) {
        if (const QString refusal = paintRefusal(); !refusal.isEmpty()) emit paintRefused(refusal);
        return;
    }
    finishOpacityEdit();
    const Layer& active = *activeLayer();
    const QUuid id = active.id;
    const bool mask = isMaskSelected();
    const auto clip = currentSelectionClip();
    // A uniform 1×1 mask can't hold a partial selection; it gets the layer's pixel grid first.
    QImage original = mask ? (clip ? expandedMaskPixels(active) : active.mask->pixels.convertToFormat(QImage::Format_Grayscale8)) : active.image;
    QImage result = inverted(original);
    if (clip) {
        // Only inside the selection: the inverse over the original through the selection's coverage.
        QImage blended = original.convertToFormat(result.format());
        const QTransform toDocument = layerToDocument(active.transform, original.size());
        const int channels = result.depth() / 8;
        if (result.depth() > 32) {
            forEachCovered(result.size(), toDocument, *clip, [&](int x, int y, double c) {
                const quint16* in = reinterpret_cast<const quint16*>(result.constScanLine(y)) + x * 4;
                quint16* out = reinterpret_cast<quint16*>(blended.scanLine(y)) + x * 4;
                for (int i = 0; i < 4; ++i) out[i] = quint16(std::lround(in[i] * c + out[i] * (1 - c)));
            });
        } else {
            forEachCovered(result.size(), toDocument, *clip, [&](int x, int y, double c) {
                const uchar* in = result.constScanLine(y) + x * channels;
                uchar* out = blended.scanLine(y) + x * channels;
                for (int i = 0; i < channels; ++i) out[i] = uchar(std::lround(in[i] * c + out[i] * (1 - c)));
            });
        }
        result = blended;
    }
    edit(mask ? QStringLiteral("Invert Mask") : QStringLiteral("Invert"), [&](Document& doc) {
        Layer* layer = doc.layer(id);
        if (!layer) return;
        if (mask) layer->mask->pixels = result;
        else layer->image = result;
    });
}

// MARK: - Clipping masks

namespace {

// The layers the clipping command works on: the selected ones, bottom up.
QList<int> clippingTargets(const Document& doc, const QSet<QUuid>& selected) {
    QList<int> indexes;
    for (int i = 0; i < doc.layers.size(); ++i)
        if (selected.contains(doc.layers[i].id)) indexes.append(i);
    return indexes;
}

// The sibling just below `index` in its folder, or -1.
int siblingBelow(const Document& doc, int index) {
    const QUuid parent = doc.layers[index].parentID;
    for (int i = index - 1; i >= 0; --i) {
        if (doc.layers[i].parentID == parent) return i;
    }
    return -1;
}

} // namespace

bool EditorSession::releasesSelectedClipping() const {
    if (!document_) return false;
    const QList<int> targets = clippingTargets(*document_, selectedLayerIDs());
    return !targets.isEmpty() &&
           std::all_of(targets.begin(), targets.end(), [&](int i) { return !document_->layers[i].maskSourceID.isNull(); });
}

bool EditorSession::canToggleSelectedClipping() const {
    if (!document_ || !canEditLayers()) return false;
    const QList<int> targets = clippingTargets(*document_, selectedLayerIDs());
    if (targets.isEmpty()) return false;
    if (releasesSelectedClipping()) return true;
    // Each one not clipped yet needs a layer below it, and folders can't be clipped.
    for (int i : targets) {
        const Layer& layer = document_->layers[i];
        if (!layer.maskSourceID.isNull()) continue;
        if (layer.isGroup || siblingBelow(*document_, i) < 0) return false;
    }
    return true;
}

// Create Clipping Mask clips each selected layer to the one below it, or to that one's base when it's clipped, so a run
// of selected layers all clip to the layer under the lowest. Release lets go of them and of the layers clipped above
// them to the same base.
void EditorSession::toggleSelectedClipping() {
    if (!canToggleSelectedClipping()) return;
    finishOpacityEdit();
    const bool release = releasesSelectedClipping();
    const QSet<QUuid> selected = selectedLayerIDs();
    edit(release ? QStringLiteral("Release Clipping Mask") : QStringLiteral("Create Clipping Mask"), [&](Document& doc) {
        if (release) {
            QSet<QUuid> releasing = selected;
            // Layers above a released one, clipped to the same base, can't stay clipped across the gap.
            for (int i = 0; i < doc.layers.size(); ++i) {
                if (!releasing.contains(doc.layers[i].id)) continue;
                const QUuid base = doc.layers[i].maskSourceID;
                for (int above = i + 1; above < doc.layers.size(); ++above) {
                    if (doc.layers[above].parentID != doc.layers[i].parentID) continue;
                    if (doc.layers[above].maskSourceID != base) break;
                    releasing.insert(doc.layers[above].id);
                }
            }
            for (Layer& layer : doc.layers)
                if (releasing.contains(layer.id)) layer.maskSourceID = QUuid();
            return;
        }
        for (int i : clippingTargets(doc, selected)) {
            Layer& layer = doc.layers[i];
            if (!layer.maskSourceID.isNull()) continue;
            const int below = siblingBelow(doc, i);
            if (below < 0) continue;
            const Layer& under = doc.layers[below];
            layer.maskSourceID = under.maskSourceID.isNull() ? under.id : under.maskSourceID;
        }
    });
}

} // namespace pe
