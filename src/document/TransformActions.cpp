// The Move tool's side of EditorSession: transforming layers (one or several together), nudging, Alt-drag
// duplicates, snapping, and the digit keys for opacity (EditorSession.swift, Crop.swift, Guides.swift,
// SelectionClipboard.swift, EditorSession+Brush.swift).

#include "document/EditorSession.h"

#include <QHash>
#include <algorithm>
#include <cmath>

namespace pe {

using namespace TransformMath;

bool EditorSession::transformsAsGroup() const {
    const QSet<QUuid> selection = selectedLayerIDs();
    const Layer* active = activeLayer();
    return selection.size() > 1 || (selection.size() == 1 && active && active->isGroup);
}

QList<QUuid> EditorSession::groupTransformMembers() const {
    QList<QUuid> members;
    if (!transformsAsGroup()) return members;
    const QSet<QUuid> selection = selectedLayerIDs();
    for (const Layer& layer : document_->layers) {
        if (layer.image.isNull() || layer.isGroup || !document_->isEffectivelyVisible(layer)) continue;
        QUuid current = layer.id;
        for (int depth = 0; depth <= DocumentLimits::maxGroupDepth && !current.isNull(); ++depth) {
            if (selection.contains(current)) {
                members.append(layer.id);
                break;
            }
            const Layer* parent = document_->layer(current);
            current = parent ? parent->parentID : QUuid();
        }
    }
    return members;
}

std::optional<LayerTransform> EditorSession::groupTransformBox() const {
    QRectF box;
    for (const QUuid& id : groupTransformMembers()) box = box.isNull() ? bounds(document_->layer(id)->transform) : box.united(bounds(document_->layer(id)->transform));
    if (box.isNull()) return std::nullopt;
    LayerTransform result;
    result.origin = box.topLeft();
    result.size = QSizeF(std::max(1.0, box.width()), std::max(1.0, box.height()));
    return result;
}

bool EditorSession::canTransform() const {
    if (!document_) return false;
    if (transformsAsGroup()) return !groupTransformMembers().isEmpty();
    const Layer* active = activeLayer();
    return active && !active->image.isNull() && !active->isGroup && document_->isEffectivelyVisible(*active);
}

bool EditorSession::transformTargetsMask() const {
    if (transform_) return transform_->mask;
    const Layer* active = activeLayer();
    return active && isMaskSelected() && active->mask && !active->mask->linked && !transformsAsGroup() &&
           (active->mask->pixels.width() > 1 || active->mask->pixels.height() > 1);
}

std::optional<LayerTransform> EditorSession::editedTransform() const {
    if (transform_) return transform_->draft;
    if (!canTransform()) return std::nullopt;
    if (transformsAsGroup()) return groupTransformBox();
    if (transformTargetsMask()) return activeLayer()->mask->placement.value_or(activeLayer()->transform);
    return activeLayer()->transform;
}

QSet<QUuid> EditorSession::movingLayerIDs() const {
    QSet<QUuid> moving;
    if (transform_) {
        if (transform_->group)
            for (auto it = transform_->originals.cbegin(); it != transform_->originals.cend(); ++it) moving.insert(it.key());
        else
            moving.insert(transform_->layerID);
    }
    return moving;
}

void EditorSession::beginTransform() {
    if (transform_ || !canTransform()) return;
    finishOpacityEdit();
    TransformEdit edit;
    edit.layerID = document_->activeLayerID;
    if (transformsAsGroup()) {
        const auto box = groupTransformBox();
        if (!box) return;
        edit.group = true;
        edit.box = *box;
        edit.draft = *box;
        for (const QUuid& id : groupTransformMembers()) edit.originals.insert(id, document_->layer(id)->transform);
    } else if (transformTargetsMask()) {
        edit.mask = true;
        edit.draft = activeLayer()->mask->placement.value_or(activeLayer()->transform);
    } else {
        edit.draft = activeLayer()->transform;
    }
    transform_ = edit;
    emit overlayChanged();
}

void EditorSession::previewTransform(const LayerTransform& draft) {
    if (!transform_ || !draft.isValid() || transform_->draft == draft) return;
    transform_->draft = draft;
    emit canvasPreviewChanged();
    emit overlayChanged();
}

void EditorSession::commitTransform() {
    clearSnapGuides();
    if (!transform_) return;
    const TransformEdit edit = *transform_;
    transform_.reset();
    if (edit.floating) {
        distortPreviews_.clear();
        mergeFloating(edit);
    } else if (edit.corners) {
        commitDistort(edit);
    } else if (edit.draft.isValid()) {
        if (edit.group) {
            this->edit(QStringLiteral("Transform Layers"), [&](Document& doc) {
                for (auto it = edit.originals.cbegin(); it != edit.originals.cend(); ++it) {
                    const LayerTransform moved = following(it.value(), edit.box, edit.draft);
                    if (Layer* layer = doc.layer(it.key()); layer && moved.isValid()) {
                        moveLayer(*layer, moved);
                        redrawScaledShape(*layer);
                        redrawVector(*layer);
                        redrawText(*layer);
                    }
                }
            });
        } else if (edit.mask) {
            this->edit(QStringLiteral("Transform Mask"), [&](Document& doc) {
                if (Layer* layer = doc.layer(edit.layerID); layer && layer->mask)
                    layer->mask->placement = samePlacement(edit.draft, layer->transform) ? std::nullopt : std::optional(edit.draft);
            });
        } else {
            this->edit(QStringLiteral("Transform Layer"), [&](Document& doc) {
                if (Layer* layer = doc.layer(edit.layerID)) {
                    moveLayer(*layer, edit.draft);
                    redrawScaledShape(*layer);
                    redrawVector(*layer);
                    redrawText(*layer);
                }
            });
        }
    }
    if (transformDuplicate_) {
        transformDuplicate_ = false;
        endEdit();
    }
    emit canvasPreviewChanged();
    emit overlayChanged();
}

void EditorSession::cancelTransform() {
    clearSnapGuides();
    if (!transform_) return;
    const auto floating = transform_->floating;
    transform_.reset();
    distortPreviews_.clear();
    if (floating) {
        // The document exactly as it was before the pixels were lifted.
        edit(QStringLiteral("Transform Selection"), [&](Document& doc) { doc = *floating->before; });
        selectLayers(floating->beforeSelected, floating->before->activeLayerID);
        endEdit();
    }
    if (transformDuplicate_) {
        // Take the copies away again, and whatever else the step did.
        transformDuplicate_ = false;
        endEdit();
        if (history_.canUndo() && history_.undoLabel().startsWith(QStringLiteral("Duplicate"))) undo();
    }
    emit canvasPreviewChanged();
    emit overlayChanged();
}

void EditorSession::nudgeLayer(double dx, double dy) {
    const bool editing = transform_.has_value();
    if (!editing) beginTransform();
    if (!transform_) return;
    LayerTransform value = transform_->draft;
    value.origin += QPointF(dx, dy);
    previewTransform(value);
    if (!editing) commitTransform();
}

void EditorSession::duplicateLayers(const QList<QUuid>& ids, const QString& label) {
    if (!document_ || ids.isEmpty()) return;
    QList<QUuid> copies;
    beginEdit(label);
    for (const QUuid& id : ids) {
        const int index = document_->indexOf(id);
        if (index < 0) continue;
        QSet<QUuid> included = document_->descendantIDs(id);
        included.insert(id);
        QList<Layer> originals;
        for (const Layer& layer : document_->layers)
            if (included.contains(layer.id)) originals.append(layer);
        if (document_->layers.size() + originals.size() > DocumentLimits::maxLayers) continue;
        QHash<QUuid, QUuid> mapping;
        for (const Layer& layer : originals) mapping.insert(layer.id, QUuid::createUuid());
        QList<Layer> made;
        for (Layer copy : originals) {
            copy.id = mapping.value(copy.id);
            if (copy.id == mapping.value(id)) copy.name += QStringLiteral(" copy");
            if (!copy.parentID.isNull()) copy.parentID = mapping.value(copy.parentID, copy.parentID);
            if (!copy.maskSourceID.isNull()) copy.maskSourceID = mapping.value(copy.maskSourceID, copy.maskSourceID);
            made.append(copy);
        }
        // Just above the original (above its contents too, for a folder).
        int insertion = index + 1;
        for (int i = 0; i < document_->layers.size(); ++i)
            if (included.contains(document_->layers[i].id)) insertion = std::max(insertion, i + 1);
        edit(label, [&](Document& doc) {
            for (qsizetype k = 0; k < made.size(); ++k) doc.layers.insert(insertion + k, made[k]);
            adoptClipping(mapping.value(id), doc.layers);
            releaseDetachedClipping(doc.layers);
            doc.activeLayerID = mapping.value(id);
        });
        copies.append(mapping.value(id));
    }
    endEdit();
    if (!copies.isEmpty()) selectLayers(QSet<QUuid>(copies.begin(), copies.end()), copies.last());
}

void EditorSession::beginDuplicateTransform() {
    if (transformDuplicate_ || !document_ || !activeLayer()) return;
    commitTransform();
    if (!canTransform()) return;
    const QSet<QUuid> selection = selectedLayerIDs();
    // Folders carry their contents; layers inside a selected folder aren't copied twice.
    QSet<QUuid> carried;
    for (const QUuid& id : selection) carried.unite(document_->descendantIDs(id));
    QList<QUuid> targets;
    for (const Layer& layer : document_->layers)
        if (selection.contains(layer.id) && !carried.contains(layer.id)) targets.append(layer.id);
    if (targets.isEmpty()) return;
    const QString label = targets.size() > 1 ? QStringLiteral("Duplicate Layers") : QStringLiteral("Duplicate Layer");
    beginEdit(label);
    duplicateLayers(targets, label);
    transformDuplicate_ = true;
    beginTransform();
    if (!transform_) {
        transformDuplicate_ = false;
        endEdit();
    }
}

void EditorSession::duplicateAndNudgeLayer(double dx, double dy) {
    beginDuplicateTransform();
    if (!transformDuplicate_) return;
    nudgeLayer(dx, dy);
    commitTransform();
}

void EditorSession::clearSnapGuides() {
    if (snapX_.isEmpty() && snapY_.isEmpty()) return;
    snapX_.clear();
    snapY_.clear();
    emit overlayChanged();
}

LayerTransform EditorSession::snappedMove(const LayerTransform& draft, double tolerance) {
    if (!snappingEnabled || !document_) {
        clearSnapGuides();
        return draft;
    }
    QList<double> xs, ys;
    alignmentSnapTargets(movingLayerIDs(), true, xs, ys);
    const Snap snap = snapOffset(bounds(draft), xs, ys, tolerance);
    snapX_ = snap.x ? QList<double>{*snap.x} : QList<double>{};
    snapY_ = snap.y ? QList<double>{*snap.y} : QList<double>{};
    emit overlayChanged();
    LayerTransform snapped = draft;
    snapped.origin += snap.offset;
    return snapped;
}

QPointF EditorSession::snappedResizePoint(QPointF point, const Drag& drag, bool proportional, double tolerance,
                                          const std::function<LayerTransform(QPointF)>& update) {
    if (!snappingEnabled || !document_ || drag.mode != Drag::Mode::Resize || radians(drag.original) != 0) {
        clearSnapGuides();
        return point;
    }
    const QPointF handle = handles()[size_t(drag.handle)];
    QList<double> xs, ys;
    alignmentSnapTargets(movingLayerIDs(), true, xs, ys);
    const QPointF grab = TransformMath::point(drag.original, handle);
    // Where the dragged handle is, to tell its edge from the one across from it.
    const QPointF at(grab.x() + point.x() - drag.start.x(), grab.y() + point.y() - drag.start.y());
    const auto edge = [&](const LayerTransform& t, bool horizontal) {
        const QRectF box(t.origin, t.size);
        return horizontal ? (std::abs(box.left() - at.x()) <= std::abs(box.right() - at.x()) ? box.left() : box.right())
                          : (std::abs(box.top() - at.y()) <= std::abs(box.bottom() - at.y()) ? box.top() : box.bottom());
    };
    const auto nearest = [&](double value, const QList<double>& lines) -> std::optional<double> {
        std::optional<double> best;
        for (double line : lines)
            if (std::abs(line - value) <= tolerance && (!best || std::abs(line - value) < std::abs(*best - value))) best = line;
        return best;
    };
    const LayerTransform draft = update(point);
    struct EdgeSnap { bool horizontal; double target; };
    QList<EdgeSnap> snaps;
    if (handle.x() != 0.5)
        if (const auto x = nearest(edge(draft, true), xs)) snaps.append({true, *x});
    if (handle.y() != 0.5)
        if (const auto y = nearest(edge(draft, false), ys)) snaps.append({false, *y});
    if (proportional && snaps.size() == 2) {
        const auto distance = [&](const EdgeSnap& s) { return std::abs(s.target - edge(draft, s.horizontal)); };
        snaps = {distance(snaps[0]) <= distance(snaps[1]) ? snaps[0] : snaps[1]};
    }
    // An edge follows the pointer in a straight line along each axis, so one step measured across a pixel lands it.
    QPointF result = point;
    for (const EdgeSnap& snap : snaps) {
        const double before = edge(update(result), snap.horizontal);
        QPointF nudged = result;
        (snap.horizontal ? nudged.rx() : nudged.ry()) += 1;
        const double perPixel = edge(update(nudged), snap.horizontal) - before;
        if (std::abs(perPixel) <= 0.01) continue;
        (snap.horizontal ? result.rx() : result.ry()) += (snap.target - before) / perPixel;
    }
    snapX_.clear();
    snapY_.clear();
    for (const EdgeSnap& snap : snaps) (snap.horizontal ? snapX_ : snapY_).append(snap.target);
    emit overlayChanged();
    return result;
}

void EditorSession::setSelectedLayersOpacity(double opacity) {
    if (!std::isfinite(opacity) || !document_) return;
    const double value = std::clamp(opacity, 0.0, 1.0);
    const QSet<QUuid> ids = selectedLayerIDs();
    bool changes = false;
    for (const Layer& layer : document_->layers) changes = changes || (ids.contains(layer.id) && layer.opacity != value);
    if (!changes) return;
    finishOpacityEdit();
    edit(QStringLiteral("Layer Opacity"), [&](Document& doc) {
        for (Layer& layer : doc.layers)
            if (ids.contains(layer.id)) layer.opacity = value;
    });
}

void EditorSession::typeOpacityDigit(int digit, qint64 timeMs, OpacityKeys target) {
    if (digit < 0 || digit > 9 || isPainting()) return;
    if (target == OpacityKeys::Layers && !activeLayer()) return;
    int percent = digit == 0 ? 100 : digit * 10;
    if (pendingOpacityDigit_ && timeMs - pendingOpacityDigit_->second < 600) {
        percent = std::max(1, pendingOpacityDigit_->first * 10 + digit);
        pendingOpacityDigit_.reset();
    } else {
        pendingOpacityDigit_ = std::make_pair(digit, timeMs);
    }
    switch (target) {
    case OpacityKeys::Layers: setSelectedLayersOpacity(percent / 100.0); break;
    case OpacityKeys::Brush: {
        BrushSettings settings = brushSettings_;
        settings.opacity = percent / 100.0;
        setBrushSettings(settings);
        break;
    }
    case OpacityKeys::Gradient: {
        GradientSettings settings = gradientSettings_;
        settings.opacity = percent / 100.0;
        setGradientSettings(settings);
        break;
    }
    }
}

} // namespace pe
