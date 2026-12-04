#include "document/Symbols.h"

#include "document/Artboard.h"
#include "document/Vector.h"

#include <QHash>
#include <QJsonObject>
#include <QSet>

#include <cmath>

namespace pe::Symbols {

namespace {

const QString symbolKey = QStringLiteral("symbol");

// The layers inside a folder, any depth, in stack order.
QList<int> contents(const Document& document, const QUuid& folder) {
    const QSet<QUuid> inside = document.descendantIDs(folder);
    QList<int> indexes;
    for (int i = 0; i < document.layers.size(); ++i)
        if (inside.contains(document.layers[i].id)) indexes.append(i);
    return indexes;
}

// The same layers, all moved by one shift (none at all counts too). Positions match within a hundredth of a pixel.
bool movedTogether(const Document& before, const QList<int>& was, const Document& after, const QList<int>& now) {
    if (was.size() != now.size()) return false;
    if (was.isEmpty()) return true;
    const QPointF shift = after.layers[now.first()].transform.origin - before.layers[was.first()].transform.origin;
    for (int k = 0; k < was.size(); ++k) {
        Layer moved = before.layers[was[k]];
        const Layer& layer = after.layers[now[k]];
        if (moved.id != layer.id) return false;
        translateLayer(moved, shift);
        if (samePlacement(moved.transform, layer.transform)) moved.transform = layer.transform;
        if (moved.mask && layer.mask && moved.mask->placement && layer.mask->placement &&
            samePlacement(*moved.mask->placement, *layer.mask->placement))
            moved.mask->placement = layer.mask->placement;
        const auto frameA = artboard(moved), frameB = artboard(layer);
        if (frameA && frameB && std::abs(frameA->rect.x() - frameB->rect.x()) < 0.01 && std::abs(frameA->rect.y() - frameB->rect.y()) < 0.01 &&
            std::abs(frameA->rect.width() - frameB->rect.width()) < 0.01 && std::abs(frameA->rect.height() - frameB->rect.height()) < 0.01)
            moved.extra.insert(QStringLiteral("artboard"), layer.extra.value(QStringLiteral("artboard")));
        // A path or text layer drawn again at its new place is the same layer.
        if (!(moved == layer) && moved.extra == layer.extra && moved.transform.size == layer.transform.size &&
            (liveVector(moved) || moved.hasText()) && (liveVector(layer) || layer.hasText())) {
            moved.image = layer.image;
            moved.liveImageKey = layer.liveImageKey;
        }
        if (!(moved == layer)) return false;
    }
    return true;
}

} // namespace

QString symbolID(const Layer& layer) {
    return layer.isGroup ? layer.extra.value(symbolKey).toObject().value(QStringLiteral("id")).toString() : QString();
}

QString symbolName(const Layer& layer) {
    return layer.extra.value(symbolKey).toObject().value(QStringLiteral("name")).toString();
}

void markInstance(Layer& folder, const QString& id, const QString& name) {
    folder.extra.insert(symbolKey, QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("name"), name}});
}

void unmark(Layer& folder) {
    folder.extra.remove(symbolKey);
}

QList<QUuid> instances(const Document& document, const QString& id) {
    QList<QUuid> ids;
    if (id.isEmpty()) return ids;
    for (const Layer& layer : document.layers)
        if (symbolID(layer) == id) ids.append(layer.id);
    return ids;
}

QList<Entry> list(const Document& document) {
    QList<Entry> entries;
    QHash<QString, int> at;
    for (const Layer& layer : document.layers) {
        const QString id = symbolID(layer);
        if (id.isEmpty()) continue;
        if (!at.contains(id)) {
            at.insert(id, int(entries.size()));
            entries.append({id, symbolName(layer), 0});
        }
        ++entries[at.value(id)].count;
    }
    return entries;
}

bool sync(const Document& before, Document& after) {
    bool copied = false;
    for (const Entry& entry : list(after)) {
        if (entry.count < 2) continue;
        const QList<QUuid> ids = instances(after, entry.id);
        // The instance that was edited: the first whose layers changed other than by moving together.
        QUuid source;
        for (const QUuid& id : ids) {
            if (!before.layer(id) || symbolID(*before.layer(id)) != entry.id) continue;
            if (!movedTogether(before, contents(before, id), after, contents(after, id))) {
                source = id;
                break;
            }
        }
        if (source.isNull()) continue;
        const QList<int> was = contents(before, source);
        const QList<Layer> sourceLayers = [&] {
            QList<Layer> layers;
            for (int i : contents(after, source)) layers.append(after.layers[i]);
            return layers;
        }();
        if (was.isEmpty()) continue; // No place to measure the other instances from.
        const QPointF sourceOrigin = before.layers[was.first()].transform.origin;
        for (const QUuid& id : ids) {
            if (id == source) continue;
            const QList<int> now = contents(after, id);
            if (now.isEmpty()) continue;
            // Where this instance sits relative to the edited one, from their matching first layers.
            const QPointF shift = after.layers[now.first()].transform.origin - sourceOrigin;
            QHash<QUuid, QUuid> renamed{{source, id}};
            for (const Layer& layer : sourceLayers) renamed.insert(layer.id, QUuid::createUuid());
            QList<Layer> copies;
            for (const Layer& layer : sourceLayers) {
                Layer copy = layer;
                copy.id = renamed.value(layer.id);
                copy.parentID = renamed.value(layer.parentID, layer.parentID);
                if (!copy.maskSourceID.isNull()) copy.maskSourceID = renamed.value(copy.maskSourceID, copy.maskSourceID);
                translateLayer(copy, shift);
                copies.append(copy);
            }
            const int insertAt = now.first();
            for (auto it = now.crbegin(); it != now.crend(); ++it) after.layers.removeAt(*it);
            for (int k = 0; k < copies.size(); ++k) after.layers.insert(insertAt + k, copies[k]);
            copied = true;
        }
    }
    return copied;
}

} // namespace pe::Symbols
