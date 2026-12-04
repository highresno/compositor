// The Layers panel's actions on EditorSession: new layers and folders, delete, rename, visibility, opacity, blend
// mode, moving layers between folders (EditorSession.swift, LayerGroups.swift, LayerAppearance.swift,
// LiveLayerMask.swift).

#include "document/EditorSession.h"
#include "document/ImageExport.h"

#include <QHash>
#include <algorithm>
#include <cmath>

namespace pe {

namespace {

// Every parent link points at a folder that exists, without loops, no deeper than the limit, and clipping
// bases are siblings below their clipped layers (LayerHierarchy.validate, in short).
bool hierarchyIsValid(const QList<Layer>& layers) {
    QHash<QUuid, int> byID;
    for (int i = 0; i < layers.size(); ++i) byID.insert(layers[i].id, i);
    for (int i = 0; i < layers.size(); ++i) {
        QUuid parent = layers[i].parentID;
        int depth = 0;
        while (!parent.isNull()) {
            const auto found = byID.constFind(parent);
            if (found == byID.constEnd() || !layers[*found].isGroup) return false;
            if (++depth > DocumentLimits::maxGroupDepth) return false;
            parent = layers[*found].parentID;
        }
        if (!layers[i].maskSourceID.isNull()) {
            const auto base = byID.constFind(layers[i].maskSourceID);
            if (base == byID.constEnd() || *base >= i || layers[*base].isGroup || layers[i].isGroup ||
                layers[*base].parentID != layers[i].parentID)
                return false;
        }
    }
    return true;
}

} // namespace

const Layer* EditorSession::activeLayer() const {
    return document_ ? document_->layer(document_->activeLayerID) : nullptr;
}

QSet<QUuid> EditorSession::selectedLayerIDs() const {
    const Layer* active = activeLayer();
    if (!active) return {};
    if (!selected_.contains(active->id)) return {active->id};
    QSet<QUuid> result;
    for (const QUuid& id : selected_)
        if (document_->layer(id)) result.insert(id);
    return result;
}

void EditorSession::selectLayers(const QSet<QUuid>& ids, const QUuid& primary) {
    if (!document_ || !document_->layer(primary)) return;
    selected_ = ids;
    selected_.insert(primary);
    if (document_->activeLayerID == primary) emit activeLayerChanged();
    else setActiveLayer(primary);
}

void EditorSession::toggleLayerSelection(const QUuid& id) {
    if (!document_ || !document_->layer(id)) return;
    QSet<QUuid> selection = selectedLayerIDs();
    if (!selection.contains(id)) {
        selection.insert(id);
        selectLayers(selection, id);
        return;
    }
    if (selection.size() == 1) return; // The last one stays.
    selection.remove(id);
    // The active layer moves to the topmost one still selected.
    QUuid primary = document_->activeLayerID;
    if (primary == id)
        for (qsizetype i = document_->layers.size() - 1; i >= 0; --i)
            if (selection.contains(document_->layers[i].id)) {
                primary = document_->layers[i].id;
                break;
            }
    selectLayers(selection, primary);
}

bool EditorSession::canEditAppearance() const {
    const Layer* layer = activeLayer();
    return layer && !layer->isGroup && selectedLayerIDs().size() == 1;
}

bool EditorSession::canEditOpacity() const { return activeLayer() != nullptr && selectedLayerIDs().size() == 1; }

QString EditorSession::nextLayerName() const {
    QSet<QString> names;
    if (document_)
        for (const Layer& layer : document_->layers) names.insert(layer.name);
    int number = 1;
    while (names.contains(QStringLiteral("Layer %1").arg(number))) ++number;
    return QStringLiteral("Layer %1").arg(number);
}

int EditorSession::newLayerIndex(const Document& document) {
    const int active = document.indexOf(document.activeLayerID);
    int insertion = active >= 0 ? active + 1 : int(document.layers.size());
    if (active >= 0 && document.layers[active].isGroup) {
        const QSet<QUuid> inside = document.descendantIDs(document.activeLayerID);
        for (int i = int(document.layers.size()) - 1; i >= 0; --i)
            if (inside.contains(document.layers[i].id)) {
                insertion = std::max(insertion, i + 1);
                break;
            }
    }
    return insertion;
}

void EditorSession::adoptClipping(const QUuid& id, QList<Layer>& layers) {
    const auto position = std::find_if(layers.begin(), layers.end(), [&](const Layer& l) { return l.id == id; });
    if (position == layers.end() || position->isGroup) return;
    QList<const Layer*> siblings;
    for (const Layer& layer : layers)
        if (layer.parentID == position->parentID) siblings.append(&layer);
    const auto found = std::find_if(siblings.begin(), siblings.end(), [&](const Layer* l) { return l->id == id; });
    const qsizetype index = found - siblings.begin();
    if (index <= 0 || index + 1 >= siblings.size()) return;
    const QUuid source = siblings[index + 1]->maskSourceID;
    if (source.isNull() || source == id) return;
    const Layer* below = siblings[index - 1];
    if (below->id == source || below->maskSourceID == source) position->maskSourceID = source;
}

void EditorSession::releaseDetachedClipping(QList<Layer>& layers) {
    QHash<QUuid, QList<int>> stacks;
    for (int i = 0; i < layers.size(); ++i) stacks[layers[i].parentID].append(i);
    QSet<QUuid> release;
    for (const QList<int>& stack : std::as_const(stacks)) {
        QUuid base;
        for (int i : stack) {
            const Layer& layer = layers[i];
            if (!layer.maskSourceID.isNull()) {
                if (layer.maskSourceID != base) {
                    release.insert(layer.id);
                    base = layer.id;
                }
            } else {
                base = layer.isGroup ? QUuid() : layer.id;
            }
        }
    }
    for (Layer& layer : layers)
        if (release.contains(layer.id)) layer.maskSourceID = QUuid();
}

void EditorSession::addBlankLayer() {
    if (!document_ || document_->layers.size() >= DocumentLimits::maxLayers) return;
    finishOpacityEdit();
    Layer layer;
    layer.id = QUuid::createUuid();
    layer.name = nextLayerName();
    layer.transform.size = QSizeF(document_->width, document_->height);
    if (const Layer* active = activeLayer()) layer.parentID = active->isGroup ? active->id : active->parentID;
    if (!layer.parentID.isNull()) collapsed_.remove(layer.parentID);
    edit(QStringLiteral("New Blank Layer"), [&](Document& doc) {
        doc.layers.insert(newLayerIndex(doc), layer);
        // Added in the middle of a clipping group, it joins the group.
        adoptClipping(layer.id, doc.layers);
        doc.activeLayerID = layer.id;
    });
}

void EditorSession::addGroup() {
    if (!document_ || document_->layers.size() >= DocumentLimits::maxLayers) return;
    finishOpacityEdit();
    QSet<QString> names;
    for (const Layer& layer : document_->layers) names.insert(layer.name);
    int number = 1;
    while (names.contains(QStringLiteral("Folder %1").arg(number))) ++number;
    Layer group;
    group.id = QUuid::createUuid();
    group.name = QStringLiteral("Folder %1").arg(number);
    group.isGroup = true;
    group.transform.size = QSizeF(document_->width, document_->height);
    if (const Layer* active = activeLayer()) group.parentID = active->isGroup ? active->id : active->parentID;
    QList<Layer> layers = document_->layers;
    const int active = document_->indexOf(document_->activeLayerID);
    layers.insert(active >= 0 ? active + 1 : layers.size(), group);
    if (!hierarchyIsValid(layers)) return;
    if (!group.parentID.isNull()) collapsed_.remove(group.parentID);
    edit(QStringLiteral("New Folder"), [&](Document& doc) {
        doc.layers = layers;
        doc.activeLayerID = group.id;
    });
}

bool EditorSession::canSplitChannels() const {
    const Layer* layer = activeLayer();
    return canEditLayers() && !isMaskSelected() && selectedLayerIDs().size() <= 1 && layer && !layer->isGroup &&
           !layer->hasAdjustment() && !layer->image.isNull();
}

void EditorSession::splitChannels() {
    if (!canSplitChannels()) return;
    commitTransform();
    finishOpacityEdit();
    const Layer layer = *activeLayer();
    const int index = document_->indexOf(layer.id);
    Layer group;
    group.id = QUuid::createUuid();
    group.name = layer.name;
    group.isGroup = true;
    group.parentID = layer.parentID;
    group.transform.size = QSizeF(document_->width, document_->height);
    const QList<QImage> planes = ImageExport::splitChannels(layer.image);
    static const char* const names[] = {"Red", "Green", "Blue", "Alpha"};
    QList<Layer> children;
    // Bottom to top: Alpha, Blue, Green, then Red, so the panel reads R, G, B, A from the top.
    for (int channel = 3; channel >= 0; --channel) {
        Layer child;
        child.id = QUuid::createUuid();
        child.name = QString::fromLatin1(names[channel]);
        child.image = planes[channel];
        child.transform = layer.transform;
        child.parentID = group.id;
        children.append(child);
    }
    QList<Layer> layers = document_->layers;
    layers[index] = group;
    for (int i = 0; i < children.size(); ++i) layers.insert(index + 1 + i, children[i]);
    if (!hierarchyIsValid(layers)) return;
    collapsed_.remove(group.id);
    edit(QStringLiteral("Split Channels"), [&](Document& doc) {
        doc.layers = layers;
        doc.activeLayerID = children.last().id;
    });
}

void EditorSession::deleteLayer(const QUuid& id) {
    if (!document_) return;
    const int index = document_->indexOf(id);
    if (index < 0) return;
    finishOpacityEdit();
    QSet<QUuid> removed = document_->descendantIDs(id);
    removed.insert(id);
    edit(QStringLiteral("Delete Layer"), [&](Document& doc) {
        doc.layers.removeIf([&](const Layer& layer) { return removed.contains(layer.id); });
        for (Layer& layer : doc.layers)
            if (!layer.maskSourceID.isNull() && removed.contains(layer.maskSourceID)) layer.maskSourceID = QUuid();
        if (removed.contains(doc.activeLayerID))
            doc.activeLayerID = doc.layers.isEmpty() ? QUuid() : doc.layers[std::min<qsizetype>(index, doc.layers.size() - 1)].id;
    });
    for (const QUuid& gone : removed) collapsed_.remove(gone);
}

void EditorSession::deleteSelectedLayers() {
    if (!document_) return;
    const QSet<QUuid> selection = selectedLayerIDs();
    if (selection.size() <= 1) return deleteActiveLayer();
    finishOpacityEdit();
    QList<QUuid> ids;
    for (const Layer& layer : document_->layers)
        if (selection.contains(layer.id)) ids.append(layer.id);
    beginEdit(QStringLiteral("Delete Layers"));
    for (const QUuid& id : ids) deleteLayer(id);
    endEdit();
}

void EditorSession::groupSelectedLayers() {
    if (!document_ || document_->layers.size() >= DocumentLimits::maxLayers) return;
    finishOpacityEdit();
    const Document& document = *document_;
    const QSet<QUuid> selected = selectedLayerIDs();
    const auto ancestors = [&](const QUuid& id) {
        QList<QUuid> result;
        const Layer* layer = document.layer(id);
        for (QUuid parent = layer ? layer->parentID : QUuid(); !parent.isNull() && result.size() <= DocumentLimits::maxGroupDepth;) {
            result.append(parent);
            const Layer* folder = document.layer(parent);
            parent = folder ? folder->parentID : QUuid();
        }
        result.append(QUuid());
        return result;
    };
    // A selected folder carries its subtree; selected layers inside it stay where they are.
    QSet<QUuid> roots;
    for (const QUuid& id : selected) {
        bool inside = false;
        for (const QUuid& ancestor : ancestors(id))
            if (!ancestor.isNull() && selected.contains(ancestor)) inside = true;
        if (!inside) roots.insert(id);
    }
    QList<QUuid> ordered;
    for (const Layer& layer : document.layers)
        if (roots.contains(layer.id)) ordered.append(layer.id);
    if (ordered.isEmpty() && document.layers.isEmpty()) return addGroup();
    if (ordered.isEmpty()) return;
    // The innermost folder holding them all.
    QUuid parent;
    for (const QUuid& candidate : ancestors(ordered.first())) {
        bool common = true;
        for (const QUuid& id : ordered) common = common && ancestors(id).contains(candidate);
        if (common) {
            parent = candidate;
            break;
        }
    }
    QSet<QString> names;
    for (const Layer& layer : document.layers) names.insert(layer.name);
    int number = 1;
    while (names.contains(QStringLiteral("Folder %1").arg(number))) ++number;
    Layer group;
    group.id = QUuid::createUuid();
    group.name = QStringLiteral("Folder %1").arg(number);
    group.isGroup = true;
    group.parentID = parent;
    group.transform.size = QSizeF(document.width, document.height);
    // The folder goes where the topmost selected branch sits in the common parent.
    QSet<QUuid> branches;
    for (const QUuid& id : ordered) {
        QUuid branch = id;
        while (true) {
            const Layer* layer = document.layer(branch);
            if (!layer || layer->parentID == parent) break;
            branch = layer->parentID;
        }
        branches.insert(branch);
    }
    int highest = -1;
    for (int i = 0; i < document.layers.size(); ++i)
        if (branches.contains(document.layers[i].id)) highest = i;
    QList<Layer> layers;
    for (const Layer& layer : document.layers)
        if (!roots.contains(layer.id)) layers.append(layer);
    qsizetype insertion = layers.size();
    if (highest >= 0) {
        insertion = 0;
        for (int i = 0; i <= highest; ++i)
            if (!roots.contains(document.layers[i].id)) ++insertion;
    }
    layers.insert(std::min(insertion, layers.size()), group);
    for (const QUuid& id : ordered) {
        Layer child = *document.layer(id);
        child.parentID = group.id;
        layers.append(child);
    }
    releaseDetachedClipping(layers);
    if (!hierarchyIsValid(layers)) return;
    if (!parent.isNull()) collapsed_.remove(parent);
    edit(QStringLiteral("Group Layers"), [&](Document& doc) {
        doc.layers = layers;
        doc.activeLayerID = group.id;
    });
}

void EditorSession::ungroupLayers() {
    if (!canUngroupLayers()) return;
    const Layer group = *activeLayer();
    QSet<QUuid> childIDs;
    QList<Layer> children;
    for (const Layer& layer : document_->layers)
        if (layer.parentID == group.id) {
            childIDs.insert(layer.id);
            children.append(layer);
            children.last().parentID = group.parentID;
        }
    // Spliced in at the folder's own spot, so they land exactly where it sat among its siblings.
    QList<Layer> layers;
    for (const Layer& layer : document_->layers) {
        if (layer.id == group.id) layers.append(children);
        else if (!childIDs.contains(layer.id)) layers.append(layer);
    }
    releaseDetachedClipping(layers);
    if (!hierarchyIsValid(layers)) return;
    finishOpacityEdit();
    collapsed_.remove(group.id);
    edit(QStringLiteral("Ungroup Layers"), [&](Document& doc) {
        doc.layers = layers;
        doc.activeLayerID = children.isEmpty() ? (layers.isEmpty() ? QUuid() : layers.last().id) : children.first().id;
    });
    selected_ = childIDs;
    if (!document_->activeLayerID.isNull()) selected_.insert(document_->activeLayerID);
    emit activeLayerChanged();
}

void EditorSession::toggleSelectedLayersVisibility() {
    const Layer* active = activeLayer();
    if (!active) return;
    const bool visible = !active->visible;
    const QSet<QUuid> ids = selectedLayerIDs();
    finishOpacityEdit();
    edit(visible ? QStringLiteral("Show Layer") : QStringLiteral("Hide Layer"), [&](Document& doc) {
        for (Layer& layer : doc.layers)
            if (ids.contains(layer.id)) layer.visible = visible;
    });
}

void EditorSession::moveActiveLayerOutOfGroup() {
    const Layer* layer = activeLayer();
    if (!layer || layer->parentID.isNull()) return;
    const Layer* group = document_->layer(layer->parentID);
    if (!group) return;
    placeLayer(layer->id, group->parentID, group->id);
}

bool EditorSession::canMoveActiveLayer(int offset) const {
    const Layer* active = activeLayer();
    if (!active) return false;
    QList<int> siblings = document_->childIndexes(active->parentID);
    const qsizetype index = siblings.indexOf(document_->indexOf(active->id));
    return index + offset >= 0 && index + offset < siblings.size();
}

void EditorSession::moveActiveLayer(int offset) {
    if (!canMoveActiveLayer(offset)) return;
    const Layer* active = activeLayer();
    const QList<int> siblings = document_->childIndexes(active->parentID);
    const int a = document_->indexOf(active->id);
    const int b = siblings[siblings.indexOf(a) + offset];
    finishOpacityEdit();
    edit(QStringLiteral("Reorder Layers"), [&](Document& doc) { doc.layers.swapItemsAt(a, b); });
}

void EditorSession::deleteActiveLayer() {
    if (document_ && !document_->activeLayerID.isNull()) deleteLayer(document_->activeLayerID);
}

void EditorSession::renameLayer(const QUuid& id, const QString& name) {
    const QString trimmed = name.trimmed();
    if (!document_ || trimmed.isEmpty() || !document_->layer(id) || document_->layer(id)->name == trimmed) return;
    edit(QStringLiteral("Rename Layer"), [&](Document& doc) { doc.layer(id)->name = trimmed; });
}

QList<QUuid> EditorSession::hiddenClippingStack(const QUuid& id) const {
    if (!document_) return {};
    const Layer* layer = document_->layer(id);
    if (!layer || layer->maskSourceID.isNull()) return {};
    const Layer* base = document_->layer(layer->maskSourceID);
    if (!base || base->parentID != layer->parentID || base->visible) return {};
    QList<QUuid> stack{base->id};
    for (const Layer& other : document_->layers)
        if (other.maskSourceID == base->id && other.parentID == base->parentID) stack.append(other.id);
    return stack;
}

void EditorSession::toggleLayerVisibility(const QUuid& id) {
    if (beginVisibilitySwipe(id)) endVisibilitySwipe();
}

std::optional<bool> EditorSession::beginVisibilitySwipe(const QUuid& id) {
    if (!document_) return std::nullopt;
    const Layer* layer = document_->layer(id);
    if (!layer) return std::nullopt;
    const QList<QUuid> stack = hiddenClippingStack(id);
    if (!stack.isEmpty()) {
        beginEdit(QStringLiteral("Show Layers"));
        for (const QUuid& member : stack) setVisibilityInSwipe(member, true);
        return true;
    }
    const bool visible = !layer->visible;
    beginEdit(visible ? QStringLiteral("Show Layer") : QStringLiteral("Hide Layer"));
    setVisibilityInSwipe(id, visible);
    return visible;
}

void EditorSession::setVisibilityInSwipe(const QUuid& id, bool visible) {
    if (!document_) return;
    Layer* layer = document_->layer(id);
    if (!layer || layer->visible == visible) return;
    layer->visible = visible;
    changed();
}

void EditorSession::beginOpacityEdit() {
    if (!canEditOpacity() || !opacityEditLayer_.isNull()) return;
    beginEdit(QStringLiteral("Layer Opacity"));
    opacityEditLayer_ = document_->activeLayerID;
}

void EditorSession::finishOpacityEdit() {
    if (opacityEditLayer_.isNull()) return;
    opacityEditLayer_ = QUuid();
    endEdit();
}

void EditorSession::setLayerOpacity(double opacity) {
    if (!std::isfinite(opacity) || !canEditOpacity()) return;
    const QUuid id = opacityEditLayer_.isNull() ? document_->activeLayerID : opacityEditLayer_;
    Layer* layer = document_->layer(id);
    if (!layer) return;
    const double value = std::clamp(opacity, 0.0, 1.0);
    if (layer->opacity == value) return;
    const bool standalone = opacityEditLayer_.isNull();
    if (standalone) beginEdit(QStringLiteral("Layer Opacity"));
    layer->opacity = value;
    changed();
    if (standalone) endEdit();
}

void EditorSession::setLayerBlendMode(BlendMode mode) {
    blendPreview_.reset();
    if (!canEditAppearance()) return;
    finishOpacityEdit();
    if (activeLayer()->blendMode == mode) {
        emit canvasPreviewChanged(); // Drop the preview.
        return;
    }
    edit(QStringLiteral("Layer Blend Mode"), [&](Document& doc) { doc.layer(doc.activeLayerID)->blendMode = mode; });
}

void EditorSession::previewBlendMode(std::optional<BlendMode> mode) {
    const std::optional<BlendMode> next = mode && canEditAppearance() ? mode : std::nullopt;
    if (next == blendPreview_) return;
    blendPreview_ = next;
    emit canvasPreviewChanged();
}

bool EditorSession::canPlaceLayer(const QUuid& id, const QUuid& parent) const {
    if (!document_ || !document_->layer(id)) return false;
    if (parent.isNull()) return true;
    const Layer* folder = document_->layer(parent);
    return parent != id && folder && folder->isGroup && !document_->descendantIDs(id).contains(parent);
}

bool EditorSession::duplicateLayerTo(const QUuid& id, const QUuid& parent, const QUuid& above, bool atBottom) {
    if (!canPlaceLayer(id, parent)) return false;
    beginEdit(QStringLiteral("Duplicate Layer"));
    duplicateLayers({id});
    const QUuid copy = document_ ? document_->activeLayerID : QUuid();
    const bool made = !copy.isNull() && copy != id;
    // Dropped just above the original, the copy is already where it goes and placing it changes nothing.
    if (made) placeLayer(copy, parent, above, atBottom);
    endEdit();
    return made;
}

bool EditorSession::placeLayer(const QUuid& id, const QUuid& parent, const QUuid& above, bool atBottom) {
    if (!canPlaceLayer(id, parent) || above == id) return false;
    finishOpacityEdit();
    QList<Layer> layers = document_->layers;
    const int index = document_->indexOf(id);
    // A folder moves with its contents, which keep their order.
    const QSet<QUuid> inside = document_->descendantIDs(id);
    QList<Layer> moving;
    Layer layer = layers.takeAt(index);
    layer.parentID = parent;
    for (int i = 0; i < layers.size();)
        if (inside.contains(layers[i].id)) moving.append(layers.takeAt(i));
        else ++i;
    qsizetype insertion = atBottom ? 0 : layers.size();
    if (!above.isNull()) {
        const auto target = std::find_if(layers.begin(), layers.end(), [&](const Layer& l) { return l.id == above && l.parentID == parent; });
        if (target == layers.end()) return false;
        insertion = (target - layers.begin()) + 1;
        // Above a folder means above everything in it too.
        const QSet<QUuid> targetInside = document_->descendantIDs(above);
        for (qsizetype i = layers.size() - 1; i >= insertion; --i)
            if (targetInside.contains(layers[i].id)) {
                insertion = i + 1;
                break;
            }
    }
    // Contents first (they sit below their folder in the list), then the layer itself.
    for (qsizetype k = 0; k < moving.size(); ++k) layers.insert(insertion + k, moving[k]);
    layers.insert(insertion + moving.size(), layer);
    adoptClipping(id, layers);
    releaseDetachedClipping(layers);
    if (!hierarchyIsValid(layers)) return false;
    if (layers == document_->layers) return false;
    if (!parent.isNull()) collapsed_.remove(parent);
    return edit(QStringLiteral("Move Layer"), [&](Document& doc) {
        doc.layers = layers;
        doc.activeLayerID = id;
    });
}

void EditorSession::toggleGroupExpansion(const QUuid& id) {
    if (!document_) return;
    const Layer* folder = document_->layer(id);
    if (!folder || !folder->isGroup) return;
    if (collapsed_.contains(id)) {
        collapsed_.remove(id);
    } else {
        // Closing the folder that holds the active layer makes the folder active.
        if (document_->descendantIDs(id).contains(document_->activeLayerID)) setActiveLayer(id);
        collapsed_.insert(id);
    }
    emit layerListChanged();
}

} // namespace pe
