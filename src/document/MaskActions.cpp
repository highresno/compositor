// Layer masks, inverting pixels and clipping masks on the session (LayerMask.swift, SelectionEdits.swift,
// LiveLayerMask.swift).

#include "document/EditorSession.h"

#include <algorithm>

namespace pe {

bool EditorSession::canEditMask() const { return canEditLayers() && selectedLayerIDs().size() == 1 && activeLayer(); }

bool EditorSession::isMaskSelected() const {
    const Layer* layer = activeLayer();
    return layer && layer->id == maskTarget_ && layer->mask && selectedLayerIDs().size() == 1;
}

void EditorSession::selectLayerTarget(const QUuid& id, bool mask) {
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
    const QUuid id = activeLayer()->id;
    LayerMask mask;
    mask.pixels = QImage(1, 1, QImage::Format_Grayscale8);
    mask.pixels.fill(revealing ? QColor(Qt::white) : QColor(Qt::black));
    maskTarget_ = id;
    edit(revealing ? QStringLiteral("Add Reveal-All Mask") : QStringLiteral("Add Hide-All Mask"), [&](Document& doc) {
        if (Layer* layer = doc.layer(id)) layer->mask = mask;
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
    const QUuid id = activeLayer()->id;
    const bool mask = isMaskSelected();
    edit(mask ? QStringLiteral("Invert Mask") : QStringLiteral("Invert"), [&](Document& doc) {
        Layer* layer = doc.layer(id);
        if (!layer) return;
        if (mask) layer->mask->pixels = inverted(layer->mask->pixels.convertToFormat(QImage::Format_Grayscale8));
        else layer->image = inverted(layer->image);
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
