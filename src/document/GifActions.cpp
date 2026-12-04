// Animated GIF layers in the session (EditorSession+GIF.swift): the frame shown, frames duplicated and deleted, and
// their delays. Showing a frame isn't a step of its own; the others are.

#include "document/EditorSession.h"
#include "document/Gif.h"

namespace pe {

const Layer* EditorSession::gifLayer() const {
    const Layer* layer = activeLayer();
    return layer && Gif::isAnimated(*layer) ? layer : nullptr;
}

bool EditorSession::selectGifFrame(int index) {
    const Layer* layer = gifLayer();
    if (!layer || Gif::selectedFrame(*layer) == index) return false;
    commitTransform();
    finishOpacityEdit();
    Layer* editing = document_->layer(layer->id);
    if (!Gif::select(*editing, index)) return false;
    // Not a step: the frame painted before keeps its paint, and undo doesn't walk the timeline.
    changed();
    emit gifChanged();
    return true;
}

void EditorSession::duplicateGifFrame(int index) {
    const Layer* layer = gifLayer();
    if (!layer || !canEditLayers()) return;
    const QUuid id = layer->id;
    Layer copy = *layer;
    if (!Gif::duplicate(copy, index)) return;
    commitTransform();
    finishOpacityEdit();
    edit(QStringLiteral("Duplicate GIF Frame"), [&](Document& doc) { *doc.layer(id) = copy; });
    emit gifChanged();
}

void EditorSession::deleteGifFrame(int index) {
    const Layer* layer = gifLayer();
    if (!layer || !canEditLayers()) return;
    const QUuid id = layer->id;
    Layer copy = *layer;
    if (!Gif::remove(copy, index)) return;
    commitTransform();
    finishOpacityEdit();
    edit(QStringLiteral("Delete GIF Frame"), [&](Document& doc) { *doc.layer(id) = copy; });
    emit gifChanged();
}

void EditorSession::setGifTiming(bool uniform, double seconds) {
    const Layer* layer = gifLayer();
    if (!layer || !canEditLayers()) return;
    const QUuid id = layer->id;
    Layer copy = *layer;
    Gif::setTiming(copy, uniform, seconds);
    if (copy.extra == layer->extra) return;
    finishOpacityEdit();
    edit(QStringLiteral("Change GIF Delays"), [&](Document& doc) { *doc.layer(id) = copy; });
    emit gifChanged();
}

} // namespace pe
