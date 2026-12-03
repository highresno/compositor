// Align and Distribute (LayerAlign.swift), and the Move tool's typed values (TransformInspector.swift).

#include "document/LayerAlign.h"

#include "document/EditorSession.h"
#include "document/TransformMath.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace pe {

QString alignmentName(LayerAlignment alignment) {
    switch (alignment) {
    case LayerAlignment::Left: return QStringLiteral("Left Edges");
    case LayerAlignment::HorizontalCenter: return QStringLiteral("Horizontal Centers");
    case LayerAlignment::Right: return QStringLiteral("Right Edges");
    case LayerAlignment::Top: return QStringLiteral("Top Edges");
    case LayerAlignment::VerticalCenter: return QStringLiteral("Vertical Centers");
    case LayerAlignment::Bottom: return QStringLiteral("Bottom Edges");
    }
    return {};
}

QString distributionName(LayerDistribution distribution) {
    switch (distribution) {
    case LayerDistribution::HorizontalCenters: return QStringLiteral("Horizontal Centers");
    case LayerDistribution::VerticalCenters: return QStringLiteral("Vertical Centers");
    case LayerDistribution::HorizontalSpacing: return QStringLiteral("Horizontal Spacing");
    case LayerDistribution::VerticalSpacing: return QStringLiteral("Vertical Spacing");
    }
    return {};
}

QPointF alignmentOffset(LayerAlignment alignment, const QRectF& box, const QRectF& target) {
    switch (alignment) {
    case LayerAlignment::Left: return {target.left() - box.left(), 0};
    case LayerAlignment::HorizontalCenter: return {target.center().x() - box.center().x(), 0};
    case LayerAlignment::Right: return {target.right() - box.right(), 0};
    case LayerAlignment::Top: return {0, target.top() - box.top()};
    case LayerAlignment::VerticalCenter: return {0, target.center().y() - box.center().y()};
    case LayerAlignment::Bottom: return {0, target.bottom() - box.bottom()};
    }
    return {};
}

QList<QPointF> distributionOffsets(LayerDistribution distribution, const QList<QRectF>& boxes) {
    QList<QPointF> offsets(boxes.size());
    if (boxes.size() <= 2) return offsets;
    const bool horizontal = distribution == LayerDistribution::HorizontalCenters || distribution == LayerDistribution::HorizontalSpacing;
    const auto start = [&](const QRectF& box) { return horizontal ? box.left() : box.top(); };
    const auto length = [&](const QRectF& box) { return horizontal ? box.width() : box.height(); };
    QList<qsizetype> order(boxes.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](qsizetype a, qsizetype b) {
        return start(boxes[a]) + length(boxes[a]) / 2 < start(boxes[b]) + length(boxes[b]) / 2;
    });
    const QRectF& first = boxes[order.first()];
    const QRectF& last = boxes[order.last()];
    const double steps = double(order.size() - 1);
    const auto offset = [&](double delta) { return horizontal ? QPointF(delta, 0) : QPointF(0, delta); };
    if (distribution == LayerDistribution::HorizontalCenters || distribution == LayerDistribution::VerticalCenters) {
        const double from = start(first) + length(first) / 2, to = start(last) + length(last) / 2;
        for (qsizetype rank = 0; rank < order.size(); ++rank) {
            const QRectF& box = boxes[order[rank]];
            offsets[order[rank]] = offset(from + (to - from) * rank / steps - (start(box) + length(box) / 2));
        }
    } else {
        double total = 0;
        for (qsizetype index : order) total += length(boxes[index]);
        const double gap = (start(last) + length(last) - start(first) - total) / steps;
        double position = start(first);
        for (qsizetype index : order) {
            offsets[index] = offset(position - start(boxes[index]));
            position += length(boxes[index]) + gap;
        }
    }
    return offsets;
}

// MARK: - EditorSession

QList<EditorSession::AlignmentItem> EditorSession::alignmentItems() const {
    if (!document_ || !canEditLayers()) return {};
    const QSet<QUuid> selected = selectedLayerIDs();
    const auto selectedAncestor = [&](const QUuid& id) -> QUuid {
        const Layer* layer = document_->layer(id);
        QUuid current = layer ? layer->parentID : QUuid();
        for (int depth = 0; depth < 64 && !current.isNull(); ++depth) {
            if (selected.contains(current)) return current;
            const Layer* parent = document_->layer(current);
            current = parent ? parent->parentID : QUuid();
        }
        return {};
    };
    // Each moving layer, under the outermost selected folder above it, or itself.
    QHash<QUuid, AlignmentItem> groups;
    QList<QUuid> order;
    for (const Layer& layer : document_->layers) {
        if (layer.isGroup || layer.image.isNull() || !document_->isEffectivelyVisible(layer)) continue;
        QUuid owner = selected.contains(layer.id) ? layer.id : QUuid();
        for (QUuid ancestor = selectedAncestor(layer.id); !ancestor.isNull(); ancestor = selectedAncestor(ancestor)) owner = ancestor;
        if (owner.isNull()) continue;
        if (!groups.contains(owner)) order.append(owner);
        AlignmentItem& item = groups[owner];
        item.members.append(layer.id);
        const QRectF box = TransformMath::bounds(layer.transform);
        item.box = item.box.isNull() ? box : item.box.united(box);
    }
    QList<AlignmentItem> items;
    for (const QUuid& owner : order) items.append(groups.value(owner));
    return items;
}

bool EditorSession::canAlignLayers() const { return document_.has_value() && !brush_ && !selectedLayerIDs().isEmpty(); }

bool EditorSession::canDistributeLayers() const { return canAlignLayers() && selectedLayerIDs().size() > 2; }

// With a selection, layers line up with it; one layer lines up with the canvas; several, with the box around them.
void EditorSession::alignLayers(LayerAlignment alignment) {
    commitTransform();
    const QList<AlignmentItem> items = alignmentItems();
    if (!document_ || items.isEmpty()) return;
    QRectF target;
    if (document_->selection && !document_->selection->isEmpty()) target = document_->selection->path.boundingRect();
    else if (items.size() == 1) target = QRectF(0, 0, document_->width, document_->height);
    else
        for (const AlignmentItem& item : items) target = target.isNull() ? item.box : target.united(item.box);
    QList<QPointF> offsets;
    for (const AlignmentItem& item : items) offsets.append(alignmentOffset(alignment, item.box, target));
    moveAlignmentItems(items, offsets, QStringLiteral("Align ") + alignmentName(alignment));
}

void EditorSession::distributeLayers(LayerDistribution distribution) {
    commitTransform();
    const QList<AlignmentItem> items = alignmentItems();
    if (items.size() <= 2) return;
    QList<QRectF> boxes;
    for (const AlignmentItem& item : items) boxes.append(item.box);
    moveAlignmentItems(items, distributionOffsets(distribution, boxes), QStringLiteral("Distribute ") + distributionName(distribution));
}

// Whole pixels, so nothing lands between them and has to be resampled; one undo step.
void EditorSession::moveAlignmentItems(const QList<AlignmentItem>& items, const QList<QPointF>& offsets, const QString& label) {
    QHash<QUuid, QPointF> moves;
    for (qsizetype i = 0; i < items.size() && i < offsets.size(); ++i) {
        const QPointF whole(std::round(offsets[i].x()), std::round(offsets[i].y()));
        if (whole.isNull()) continue;
        for (const QUuid& id : items[i].members) moves.insert(id, whole);
    }
    if (moves.isEmpty()) return;
    finishOpacityEdit();
    edit(label, [&](Document& doc) {
        for (Layer& layer : doc.layers)
            if (moves.contains(layer.id)) {
                LayerTransform moved = layer.transform;
                moved.origin += moves.value(layer.id);
                moveLayer(layer, moved);
            }
    });
}

// MARK: - Typed values

std::optional<QSizeF> EditorSession::transformPixelSize() const {
    if (transform_ && transform_->group) return transform_->box.size;
    if (!transform_ && transformsAsGroup()) {
        if (const auto box = groupTransformBox()) return box->size;
        return std::nullopt;
    }
    const Layer* active = activeLayer();
    if (!active || active->image.isNull()) return std::nullopt;
    return QSizeF(active->image.size());
}

void EditorSession::changeTransformFromFields(const std::function<void(LayerTransform&)>& update) {
    if (!transform_) {
        beginTransform();
        if (!transform_) return;
        transform_->fromFields = true;
    }
    LayerTransform value = transform_->draft;
    update(value);
    previewTransform(value);
}

void EditorSession::finishTransformFields() {
    if (transform_ && transform_->fromFields) commitTransform();
}

} // namespace pe
