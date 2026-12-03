#include "document/Document.h"

#include <QHash>

#include <cmath>

namespace pe {

QString samplingName(Sampling sampling) {
    switch (sampling) {
    case Sampling::Nearest: return QStringLiteral("Nearest");
    case Sampling::Smooth: return QStringLiteral("Smooth");
    case Sampling::High: return QStringLiteral("High quality");
    }
    return {};
}

std::optional<Sampling> samplingFromName(const QString& name) {
    if (name == QLatin1String("Nearest")) return Sampling::Nearest;
    if (name == QLatin1String("Smooth")) return Sampling::Smooth;
    if (name == QLatin1String("High quality")) return Sampling::High;
    return std::nullopt;
}

bool LayerTransform::isValid() const {
    const double values[] = {origin.x(), origin.y(), size.width(), size.height(), rotation};
    for (const double v : values)
        if (!std::isfinite(v)) return false;
    return size.width() >= 1 && size.width() <= 300000 && size.height() >= 1 && size.height() <= 300000 &&
           std::abs(origin.x()) <= 1000000 && std::abs(origin.y()) <= 1000000;
}

int Document::indexOf(const QUuid& layerID) const {
    for (int i = 0; i < layers.size(); ++i)
        if (layers[i].id == layerID) return i;
    return -1;
}

const Layer* Document::layer(const QUuid& layerID) const {
    const int i = indexOf(layerID);
    return i < 0 ? nullptr : &layers[i];
}

Layer* Document::layer(const QUuid& layerID) {
    const int i = indexOf(layerID);
    return i < 0 ? nullptr : &layers[i];
}

QList<int> Document::childIndexes(const QUuid& parentID) const {
    QList<int> result;
    for (int i = 0; i < layers.size(); ++i)
        if (layers[i].parentID == parentID) result.append(i);
    return result;
}

bool Document::isEffectivelyVisible(const Layer& start) const {
    const Layer* current = &start;
    for (int depth = 0; current && depth <= DocumentLimits::maxGroupDepth + 1; ++depth) {
        if (!current->visible) return false;
        if (current->parentID.isNull()) return true;
        current = layer(current->parentID);
    }
    return true;
}

QSet<QUuid> Document::descendantIDs(const QUuid& folderID) const {
    QSet<QUuid> result;
    QList<QUuid> pending{folderID};
    while (!pending.isEmpty()) {
        const QUuid parent = pending.takeLast();
        for (const Layer& child : layers)
            if (!child.parentID.isNull() && child.parentID == parent && !result.contains(child.id)) {
                result.insert(child.id);
                pending.append(child.id);
            }
    }
    return result;
}

QList<LayerEntry> layerEntries(const Document& document, bool topFirst, const QSet<QUuid>& collapsed) {
    QHash<QUuid, QList<int>> children;
    for (int i = 0; i < document.layers.size(); ++i) children[document.layers[i].parentID].append(i);
    QList<LayerEntry> result;
    const auto visit = [&](auto&& self, const QUuid& parent, int depth, bool visible) -> void {
        if (depth > DocumentLimits::maxGroupDepth) return;
        const QList<int> siblings = children.value(parent);
        // Bottom up: a layer clipped to one below it that doesn't show is hidden too.
        QSet<QUuid> shown, below;
        for (int i : siblings) {
            const Layer& layer = document.layers[i];
            const bool baseHidden = !layer.maskSourceID.isNull() && below.contains(layer.maskSourceID) && !shown.contains(layer.maskSourceID);
            if (visible && layer.visible && !baseHidden) shown.insert(layer.id);
            below.insert(layer.id);
        }
        for (int k = 0; k < siblings.size(); ++k) {
            const int i = siblings[topFirst ? siblings.size() - 1 - k : k];
            const Layer& layer = document.layers[i];
            const bool effective = shown.contains(layer.id);
            result.append(LayerEntry{i, depth, effective});
            if (layer.isGroup && !collapsed.contains(layer.id)) self(self, layer.id, depth + 1, effective);
        }
    };
    visit(visit, QUuid(), 0, true);
    return result;
}

} // namespace pe
