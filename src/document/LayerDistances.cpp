#include "document/LayerDistances.h"

#include "document/EditorSession.h"
#include "document/TransformMath.h"

#include <cmath>
#include <limits>
#include <optional>

namespace pe {

namespace {
bool overlap(double a0, double a1, double b0, double b1) { return a0 < b1 && a1 > b0; }

// Where a line between `box` and `other` runs across: the middle of the span they share, or of `box` if none.
double middle(const QRectF& box, const QRectF& other, bool horizontal) {
    const double low = horizontal ? std::max(box.top(), other.top()) : std::max(box.left(), other.left());
    const double high = horizontal ? std::min(box.bottom(), other.bottom()) : std::min(box.right(), other.right());
    return high > low ? (low + high) / 2 : horizontal ? box.center().y() : box.center().x();
}
} // namespace

QList<DistanceLine> LayerDistances::moving(const QRectF& box, const QList<QRectF>& others, QSizeF canvas) {
    QList<QRectF> all = others;
    all.append(QRectF(QPointF(0, 0), canvas));
    QList<DistanceLine> lines;
    for (const bool horizontal : {true, false}) {
        const double low = horizontal ? box.left() : box.top(), high = horizontal ? box.right() : box.bottom();
        std::optional<std::pair<double, QRectF>> before, after;
        for (const QRectF& rect : all) {
            const bool level = horizontal ? overlap(rect.top(), rect.bottom(), box.top(), box.bottom())
                                          : overlap(rect.left(), rect.right(), box.left(), box.right());
            if (!level) continue;
            for (const double edge : horizontal ? std::initializer_list<double>{rect.left(), rect.right()}
                                                : std::initializer_list<double>{rect.top(), rect.bottom()}) {
                if (edge <= low && edge > (before ? before->first : -std::numeric_limits<double>::infinity())) before = std::pair{edge, rect};
                if (edge >= high && edge < (after ? after->first : std::numeric_limits<double>::infinity())) after = std::pair{edge, rect};
            }
        }
        if (before && low - before->first >= 0.5)
            lines.append({horizontal, before->first, low, middle(box, before->second, horizontal)});
        if (after && after->first - high >= 0.5)
            lines.append({horizontal, high, after->first, middle(box, after->second, horizontal)});
    }
    return lines;
}

QList<DistanceLine> LayerDistances::between(const QRectF& box, const QRectF& other) {
    QList<DistanceLine> gaps, insets;
    for (const bool horizontal : {true, false}) {
        const double low = horizontal ? box.left() : box.top(), high = horizontal ? box.right() : box.bottom();
        const double otherLow = horizontal ? other.left() : other.top(), otherHigh = horizontal ? other.right() : other.bottom();
        const double across = middle(box, other, horizontal);
        if (otherLow >= high) gaps.append({horizontal, high, otherLow, across});
        else if (otherHigh <= low) gaps.append({horizontal, otherHigh, low, across});
        else
            for (const auto& [a, b] : {std::pair{low, otherLow}, std::pair{high, otherHigh}})
                if (std::abs(a - b) >= 0.5) insets.append({horizontal, std::min(a, b), std::max(a, b), across});
    }
    // Side by side, only the gap between them; the sides' insets count only when one overlaps the other.
    return gaps.isEmpty() ? insets : gaps;
}

// MARK: - EditorSession

QList<QRectF> EditorSession::layerBoxes(const QSet<QUuid>& excluding) const {
    QList<QRectF> boxes;
    if (!document_) return boxes;
    for (const Layer& layer : document_->layers)
        if (!layer.isGroup && !layer.image.isNull() && !excluding.contains(layer.id) && document_->isEffectivelyVisible(layer))
            boxes.append(TransformMath::bounds(layer.transform));
    return boxes;
}

void EditorSession::showMovingDistances(const LayerTransform& draft) {
    if (!document_ || !viewOption(ViewOption::Distances)) return setDistanceLines({});
    setDistanceLines(LayerDistances::moving(TransformMath::bounds(draft), layerBoxes(movingLayerIDs()),
                                            QSizeF(document_->width, document_->height)));
}

void EditorSession::showHoverDistances(QPointF pixel) {
    const auto edited = editedTransform();
    if (!document_ || !viewOption(ViewOption::Distances) || !edited) return setDistanceLines({});
    const QRectF box = TransformMath::bounds(*edited);
    QSet<QUuid> selected = selectedLayerIDs();
    selected.unite(movingLayerIDs());
    for (const QUuid& id : groupTransformMembers()) selected.insert(id);
    if (const Layer* active = activeLayer()) selected.insert(active->id);
    std::optional<QRectF> under;
    for (const QRectF& other : layerBoxes(selected))
        if (other.contains(pixel)) under = other; // The topmost one there.
    setDistanceLines(LayerDistances::between(box, under.value_or(QRectF(0, 0, document_->width, document_->height))));
}

void EditorSession::setDistanceLines(const QList<DistanceLine>& lines) {
    if (lines == distanceLines_) return;
    distanceLines_ = lines;
    emit overlayChanged();
}

} // namespace pe
