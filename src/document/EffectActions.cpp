// Layer effects on the session (LayerEffects.swift's EditorSession extension, from Compositor, MIT).

#include "document/EditorSession.h"

namespace pe {

namespace {
bool takesEffects(const Layer* layer) { return layer && !layer->isGroup && !layer->hasAdjustment() && !layer->image.isNull(); }
} // namespace

bool EditorSession::canEditEffects() const { return canEditLayers() && !brush_ && takesEffects(activeLayer()); }

LayerEffects EditorSession::activeEffects() const {
    const Layer* layer = activeLayer();
    return layer ? layerEffects(*layer) : LayerEffects{};
}

LayerEffects EditorSession::editingEffects() const {
    if (!document_ || !effectsEditing_) return {};
    const Layer* layer = document_->layer(effectsEditing_->layerID);
    return layer ? layerEffects(*layer) : LayerEffects{};
}

std::optional<EditorSession::EffectRef> EditorSession::selectedEffect() const {
    if (!effectSelection_ || !document_ || effectSelection_->layerID != document_->activeLayerID) return std::nullopt;
    if (!activeEffects().contains(effectSelection_->kind)) return std::nullopt;
    return effectSelection_;
}

void EditorSession::addEffect(LayerEffectKind kind) {
    if (!canEditEffects()) return;
    const QUuid id = activeLayer()->id;
    if (effectsEditing_ == EffectRef{id, kind}) return;
    finishEffectsEditing(false);
    const LayerEffects original = activeEffects();
    LayerEffects effects = original;
    // A new stroke or overlay takes the background color: the foreground is usually what the layer is painted in.
    effects.add(kind, backgroundColor());
    setEffects(effects, id, QStringLiteral("Add ") + layerEffectName(kind));
    selectEffect(kind, id, true);
    effectsEditingOriginal_ = original;
}

void EditorSession::selectEffect(LayerEffectKind kind, const QUuid& layerID, bool editing) {
    if (!canEditLayers() || !document_) return;
    const Layer* layer = document_->layer(layerID);
    if (!layer || !layerEffects(*layer).contains(kind)) return;
    const EffectRef selection{layerID, kind};
    if (editing && effectsEditing_ != selection) finishEffectsEditing(false);
    selectLayerTarget(layerID, false);
    effectSelection_ = selection;
    if (editing && effectsEditing_ != selection) {
        if (pickerEffect_) closeColorPicker(false);
        effectsEditingOriginal_ = layerEffects(*document_->layer(layerID));
        effectsEditing_ = selection;
    }
    emit effectsChanged();
}

void EditorSession::clearEffectSelection() {
    if (!effectSelection_) return;
    effectSelection_.reset();
    emit effectsChanged();
}

void EditorSession::finishEffectsEditing(bool commit) {
    if (!effectsEditing_) return;
    const EffectRef editing = *effectsEditing_;
    if (pickerEffect_) closeColorPicker(commit);
    if (!commit && effectsEditingOriginal_ && document_)
        if (const Layer* layer = document_->layer(editing.layerID)) {
            LayerEffects effects = layerEffects(*layer);
            effects.take(editing.kind, *effectsEditingOriginal_);
            setEffects(effects, editing.layerID, QStringLiteral("Cancel ") + layerEffectName(editing.kind));
        }
    effectsEditing_.reset();
    effectsEditingOriginal_.reset();
    if (!selectedEffect()) effectSelection_.reset();
    emit effectsChanged();
}

void EditorSession::setEffects(const LayerEffects& effects, const QUuid& layerID, const QString& name) {
    if (!canEditLayers() || !document_ || !effects.isValid()) return;
    const Layer* layer = document_->layer(layerID);
    if (!takesEffects(layer) || layerEffects(*layer) == effects) return;
    finishOpacityEdit();
    edit(name, [&](Document& doc) { setLayerEffects(*doc.layer(layerID), effects); });
}

void EditorSession::changeEffects(const std::function<void(LayerEffects&)>& change) {
    if (!effectsEditing_ || !document_) return;
    const Layer* layer = document_->layer(effectsEditing_->layerID);
    if (!layer) return;
    LayerEffects effects = layerEffects(*layer);
    if (!effects.contains(effectsEditing_->kind)) return;
    change(effects);
    setEffects(effects, layer->id, QStringLiteral("Edit ") + layerEffectName(effectsEditing_->kind));
}

bool EditorSession::canCopyEffect(LayerEffectKind kind, const QUuid& from, const QUuid& to) const {
    if (!canEditLayers() || !document_ || from == to) return false;
    const Layer* source = document_->layer(from);
    return source && layerEffects(*source).contains(kind) && takesEffects(document_->layer(to));
}

void EditorSession::copyEffect(LayerEffectKind kind, const QUuid& from, const QUuid& to) {
    if (!canCopyEffect(kind, from, to)) return;
    // Close the destination's editor before replacing its effect so a later Cancel can't undo the copy.
    if (effectsEditing_ == EffectRef{to, kind}) finishEffectsEditing(true);
    LayerEffects effects = layerEffects(*document_->layer(to));
    effects.take(kind, layerEffects(*document_->layer(from)));
    setEffects(effects, to, QStringLiteral("Copy ") + layerEffectName(kind));
    selectEffect(kind, to);
}

void EditorSession::toggleEffect(LayerEffectKind kind, const QUuid& layerID) {
    if (!document_) return;
    const Layer* layer = document_->layer(layerID);
    if (!layer) return;
    LayerEffects effects = layerEffects(*layer);
    if (!effects.contains(kind)) return;
    const bool enabled = effects.isEnabled(kind);
    effects.setEnabled(kind, !enabled);
    setEffects(effects, layerID, (enabled ? QStringLiteral("Hide ") : QStringLiteral("Show ")) + layerEffectName(kind));
}

void EditorSession::removeSelectedEffect() {
    const auto selected = selectedEffect();
    if (!selected || !canEditLayers()) return;
    if (effectsEditing_ == *selected) {
        if (pickerEffect_) closeColorPicker(false);
        effectsEditing_.reset();
        effectsEditingOriginal_.reset();
    }
    LayerEffects effects = layerEffects(*document_->layer(selected->layerID));
    effects.remove(selected->kind);
    setEffects(effects, selected->layerID, QStringLiteral("Remove ") + layerEffectName(selected->kind));
    effectSelection_.reset();
    emit effectsChanged();
}

void EditorSession::openEffectColorPicker(LayerEffectKind kind) {
    if (!effectsEditing_ || effectsEditing_->kind != kind) return;
    const auto color = editingEffects().color(kind);
    if (!color) return;
    if (colorPicker_) closeColorPicker(false);
    colorPicker_ = std::make_unique<ColorPickerState>(false, *color);
    pickerEffect_ = kind;
    emit colorPickerChanged();
    emit canvasPreviewChanged();
}

} // namespace pe
