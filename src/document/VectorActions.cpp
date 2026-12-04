#include "document/EditorSession.h"
#include "document/Flatten.h"

#include <QLineF>
#include <QSet>

#include <cmath>

// The Pen and Node tools (Vector.h): drawing Bézier paths onto vector layers and editing their points.
namespace pe {

namespace {

using Part = EditorSession::NodeRef::Part;

QPointF lerp(QPointF a, QPointF b, double t) { return a + (b - a) * t; }

// A cubic's point at t.
QPointF cubicAt(QPointF p0, QPointF p1, QPointF p2, QPointF p3, double t) {
    const QPointF a = lerp(p0, p1, t), b = lerp(p1, p2, t), c = lerp(p2, p3, t);
    return lerp(lerp(a, b, t), lerp(b, c, t), t);
}

// The segment from node i to the next (wrapping when closed); none past the end of an open contour.
bool segmentEnds(const VectorContour& contour, int i, int& j) {
    j = i + 1;
    if (j >= contour.nodes.size()) {
        if (!contour.closed || contour.nodes.size() < 2) return false;
        j = 0;
    }
    return true;
}

// The nearest point on any segment of `path`: its contour, segment start, parameter and distance.
struct Nearest {
    int contour = -1, node = -1;
    double t = 0, distance = std::numeric_limits<double>::infinity();
    QPointF point;
};
Nearest nearestOnPath(const VectorPath& path, QPointF target) {
    Nearest best;
    for (int c = 0; c < path.contours.size(); ++c) {
        const VectorContour& contour = path.contours[c];
        for (int i = 0; i < contour.nodes.size(); ++i) {
            int j;
            if (!segmentEnds(contour, i, j)) continue;
            const VectorNode &a = contour.nodes[i], &b = contour.nodes[j];
            // Sample, then refine around the best sample.
            const int steps = 48;
            double bestT = 0, bestD = std::numeric_limits<double>::infinity();
            for (int k = 0; k <= steps; ++k) {
                const double t = double(k) / steps;
                const double d = QLineF(cubicAt(a.point, a.out, b.in, b.point, t), target).length();
                if (d < bestD) bestD = d, bestT = t;
            }
            for (double step = 0.5 / steps; step > 1e-5; step /= 2)
                for (double t : {bestT - step, bestT + step}) {
                    if (t < 0 || t > 1) continue;
                    const double d = QLineF(cubicAt(a.point, a.out, b.in, b.point, t), target).length();
                    if (d < bestD) bestD = d, bestT = t;
                }
            if (bestD < best.distance) best = {c, i, bestT, bestD, cubicAt(a.point, a.out, b.in, b.point, bestT)};
        }
    }
    return best;
}

QPointF& partOf(VectorNode& node, Part part) {
    return part == Part::In ? node.in : part == Part::Out ? node.out : node.point;
}

// The other handle follows one being dragged: mirrored for symmetric nodes, along the same line for smooth ones.
void followHandle(VectorNode& node, Part moved) {
    if (node.kind == NodeKind::Sharp) return;
    const QPointF dragged = moved == Part::In ? node.in : node.out;
    QPointF& other = moved == Part::In ? node.out : node.in;
    const QPointF away = node.point - dragged;
    const double length = std::hypot(away.x(), away.y());
    if (length < 1e-9) return;
    if (node.kind == NodeKind::Symmetric) other = node.point + away;
    else {
        const double keep = QLineF(node.point, other).length();
        other = node.point + away / length * (keep > 1e-9 ? keep : length);
    }
}

QPointF constrained45(QPointF from, QPointF to) {
    const QPointF d = to - from;
    const double angle = std::round(std::atan2(d.y(), d.x()) / (M_PI / 4)) * (M_PI / 4);
    const double length = std::hypot(d.x(), d.y());
    return from + QPointF(std::cos(angle), std::sin(angle)) * length;
}

QString nextName(const Document& document, const QString& base) {
    QSet<QString> names;
    for (const Layer& layer : document.layers) names.insert(layer.name);
    int number = 1;
    while (names.contains(base + QLatin1Char(' ') + QString::number(number))) ++number;
    return base + QLatin1Char(' ') + QString::number(number);
}

} // namespace

// MARK: Pen

void EditorSession::setPenStyle(const VectorStyle& style) {
    penStyle_ = style;
    emit vectorChanged();
}

void EditorSession::penPress(QPointF point, double closeTolerance) {
    if (!document_ || !canEditLayers()) return;
    if (!penDraft_) {
        penDraft_ = PenDraft();
        // Adding to the selected vector layer keeps its style; otherwise a new layer gets the Pen's.
        if (const Layer* layer = activeLayer(); layer && liveVector(*layer)) {
            penDraft_->layerID = layer->id;
            penDraft_->path = documentPath(*layer);
        }
        penDraft_->path.contours.append(VectorContour());
    }
    VectorContour& contour = penDraft_->path.contours.last();
    // A click on the first point closes the contour.
    if (contour.nodes.size() > 1 && QLineF(contour.nodes.first().point, point).length() <= closeTolerance) {
        contour.closed = true;
        penDraft_->dragging = false;
        emit vectorChanged();
        finishPen();
        return;
    }
    contour.nodes.append(VectorNode{point, point, point});
    penDraft_->dragging = true;
    penDraft_->hover = point;
    emit vectorChanged();
}

void EditorSession::penDrag(QPointF point, bool breakHandle) {
    if (!penDraft_ || !penDraft_->dragging || penDraft_->path.contours.last().nodes.isEmpty()) return;
    VectorNode& node = penDraft_->path.contours.last().nodes.last();
    node.out = point;
    if (breakHandle) node.kind = NodeKind::Sharp;
    else {
        node.in = node.point * 2 - point;
        node.kind = NodeKind::Symmetric;
    }
    penDraft_->hover = point;
    emit vectorChanged();
}

void EditorSession::penRelease() {
    if (!penDraft_) return;
    penDraft_->dragging = false;
    emit vectorChanged();
}

void EditorSession::penHover(QPointF point) {
    if (!penDraft_ || penDraft_->dragging) return;
    penDraft_->hover = point;
    emit vectorChanged();
}

void EditorSession::cancelPen() {
    if (!penDraft_) return;
    penDraft_.reset();
    emit vectorChanged();
}

void EditorSession::finishPen() {
    if (!penDraft_) return;
    PenDraft draft = *penDraft_;
    penDraft_.reset();
    emit vectorChanged();
    // A contour of one point is no path.
    if (!draft.path.contours.isEmpty() && draft.path.contours.last().nodes.size() < 2) draft.path.contours.removeLast();
    if (draft.path.isEmpty() || !document_) return;
    if (!draft.layerID.isNull() && document_->layer(draft.layerID)) {
        storeNodePath(draft.layerID, draft.path, QStringLiteral("Add Path"));
        return;
    }
    addVectorLayer(draft.path, penStyle_, nextName(*document_, QStringLiteral("Path")));
}

QUuid EditorSession::addVectorLayer(const VectorPath& path, const VectorStyle& style, const QString& name) {
    if (!document_ || !canEditLayers() || path.isEmpty()) return {};
    Layer made;
    if (!placeVector(made, path, style)) return {};
    if (qint64(made.image.width()) * made.image.height() > qint64(DocumentLimits::maxSide) * DocumentLimits::maxSide) {
        emit paintRefused(tr("That path is too large."));
        return {};
    }
    beginEdit(name.section(QLatin1Char(' '), 0, 0));
    addPixelLayer(made.image, made.transform.origin.toPoint(), name.section(QLatin1Char(' '), 0, 0), false);
    QUuid id;
    if (const Layer* added = activeLayer()) {
        id = added->id;
        edit(name, [&](Document& doc) {
            Layer* layer = doc.layer(id);
            layer->name = name;
            layer->image = made.image;
            layer->transform = made.transform;
            layer->extra.insert(QStringLiteral("vector"), made.extra.value(QStringLiteral("vector")));
            layer->liveImageKey = layer->image.cacheKey();
        });
    }
    endEdit();
    return id;
}

// MARK: Node

const Layer* EditorSession::nodeLayer() const {
    const Layer* layer = activeLayer();
    return layer && (liveVector(*layer) || vectorMask(*layer)) ? layer : nullptr;
}

VectorPath EditorSession::nodePath() const {
    const Layer* layer = nodeLayer();
    if (!layer) return {};
    if (nodeDrag_ && nodeDrag_->layerID == layer->id) return nodeDrag_->path;
    return editablePath(*layer);
}

void EditorSession::setSelectedNodes(const QList<NodeRef>& nodes) {
    if (selectedNodes_ == nodes) return;
    selectedNodes_ = nodes;
    emit vectorChanged();
}

std::optional<EditorSession::NodeRef> EditorSession::nodeAt(QPointF point, double tolerance) const {
    const VectorPath path = nodePath();
    std::optional<NodeRef> best;
    double bestDistance = tolerance;
    const auto consider = [&](QPointF p, NodeRef ref) {
        const double d = QLineF(p, point).length();
        if (d <= bestDistance) bestDistance = d, best = ref;
    };
    // Handles first, of selected anchors only, so a handle over its anchor can still be taken.
    for (const NodeRef& selected : selectedNodes_) {
        if (selected.part != Part::Anchor || selected.contour >= path.contours.size()) continue;
        const VectorContour& contour = path.contours[selected.contour];
        if (selected.node >= contour.nodes.size()) continue;
        const VectorNode& node = contour.nodes[selected.node];
        if (node.hasIn()) consider(node.in, {selected.contour, selected.node, Part::In});
        if (node.hasOut()) consider(node.out, {selected.contour, selected.node, Part::Out});
    }
    if (best) return best;
    for (int c = 0; c < path.contours.size(); ++c)
        for (int i = 0; i < path.contours[c].nodes.size(); ++i) consider(path.contours[c].nodes[i].point, {c, i, Part::Anchor});
    return best;
}

bool EditorSession::beginNodeDrag(QPointF point, double tolerance, bool add) {
    const Layer* layer = nodeLayer();
    if (!layer) return false;
    const VectorPath path = editablePath(*layer);
    NodeDrag drag{layer->id, path, path, point, std::nullopt, false};
    if (const auto hit = nodeAt(point, tolerance)) {
        if (hit->part != Part::Anchor) drag.handle = hit;
        else if (add) {
            QList<NodeRef> nodes = selectedNodes_;
            if (nodes.contains(*hit)) nodes.removeAll(*hit);
            else nodes.append(*hit);
            setSelectedNodes(nodes);
        } else if (!selectedNodes_.contains(*hit)) setSelectedNodes({*hit});
    } else if (nearestOnPath(path, point).distance <= tolerance || path.painterPath().contains(point)) {
        drag.whole = true;
    } else {
        setSelectedNodes({});
        return false;
    }
    nodeDrag_ = drag;
    emit vectorChanged();
    return true;
}

void EditorSession::dragNodes(QPointF point, bool breakHandles, double snapTolerance) {
    if (!nodeDrag_) return;
    NodeDrag& drag = *nodeDrag_;
    drag.path = drag.start;
    QPointF delta = point - drag.from;
    // The selected point nearest where the drag began leads, and snaps; the others follow it.
    vectorSnap_.reset();
    if (snapTolerance > 0 && !drag.handle && !drag.whole && !selectedNodes_.isEmpty()) {
        std::optional<QPointF> lead;
        double nearest = std::numeric_limits<double>::infinity();
        for (const NodeRef& ref : selectedNodes_)
            if (ref.contour < drag.start.contours.size() && ref.node < drag.start.contours[ref.contour].nodes.size()) {
                const QPointF p = drag.start.contours[ref.contour].nodes[ref.node].point;
                if (const double d = QLineF(p, drag.from).length(); d < nearest) nearest = d, lead = p;
            }
        if (lead) {
            const QPointF snapped = snappedVectorPoint(*lead + delta, snapTolerance, selectedNodes_);
            delta = snapped - *lead;
        }
    }
    if (drag.handle) {
        const NodeRef h = *drag.handle;
        if (h.contour < drag.path.contours.size() && h.node < drag.path.contours[h.contour].nodes.size()) {
            VectorNode& node = drag.path.contours[h.contour].nodes[h.node];
            partOf(node, h.part) += delta;
            if (breakHandles) node.kind = NodeKind::Sharp;
            followHandle(node, h.part);
        }
    } else {
        for (int c = 0; c < drag.path.contours.size(); ++c)
            for (int i = 0; i < drag.path.contours[c].nodes.size(); ++i)
                if (drag.whole || selectedNodes_.contains(NodeRef{c, i, Part::Anchor})) {
                    VectorNode& node = drag.path.contours[c].nodes[i];
                    node.point += delta;
                    node.in += delta;
                    node.out += delta;
                }
    }
    emit vectorChanged();
    emit documentChanged();
}

QPointF EditorSession::snappedVectorPoint(QPointF point, double tolerance, const QList<NodeRef>& excluding) {
    vectorSnap_.reset();
    if (!snappingEnabled || !document_ || tolerance <= 0) return point;
    // Points of the visible paths first: both axes at once.
    const Layer* editing = nodeLayer();
    std::optional<QPointF> best;
    double bestDistance = tolerance;
    for (const Layer& layer : document_->layers) {
        if (!document_->isEffectivelyVisible(layer)) continue;
        const bool own = editing && layer.id == editing->id;
        const VectorPath path = liveVector(layer) ? documentPath(layer) : vectorMask(layer).value_or(VectorPath());
        for (int c = 0; c < path.contours.size(); ++c)
            for (int i = 0; i < path.contours[c].nodes.size(); ++i) {
                if (own && excluding.contains(NodeRef{c, i, Part::Anchor})) continue;
                const QPointF p = path.contours[c].nodes[i].point;
                if (const double d = QLineF(p, point).length(); d <= bestDistance) bestDistance = d, best = p;
            }
    }
    // The Pen's own points too, but not the one being placed.
    if (penDraft_)
        for (const VectorContour& contour : penDraft_->path.contours)
            for (const VectorNode& node : contour.nodes)
                if (const double d = QLineF(node.point, point).length(); d <= bestDistance && d > 0) bestDistance = d, best = node.point;
    if (best) {
        vectorSnap_ = *best;
        emit overlayChanged();
        return *best;
    }
    // Then each axis onto guides, the grid, the canvas and layers.
    QList<double> xs, ys;
    alignmentSnapTargets(editing ? QSet<QUuid>{editing->id} : QSet<QUuid>{}, true, xs, ys);
    QPointF snapped = point;
    bool any = false;
    const auto snapAxis = [&](double value, const QList<double>& targets, double& out) {
        double nearest = tolerance;
        for (double target : targets)
            if (std::abs(target - value) <= nearest) nearest = std::abs(target - value), out = target, any = true;
    };
    snapAxis(point.x(), xs, snapped.rx());
    snapAxis(point.y(), ys, snapped.ry());
    if (any) vectorSnap_ = snapped;
    emit overlayChanged();
    return snapped;
}

void EditorSession::clearVectorSnap() {
    if (!vectorSnap_) return;
    vectorSnap_.reset();
    emit overlayChanged();
}

void EditorSession::endNodeDrag() {
    vectorSnap_.reset();
    if (!nodeDrag_) return;
    const NodeDrag drag = *nodeDrag_;
    nodeDrag_.reset();
    if (!(drag.path == drag.start)) storeNodePath(drag.layerID, drag.path, QStringLiteral("Edit Path"));
    emit vectorChanged();
    emit documentChanged();
}

void EditorSession::storeNodePath(const QUuid& layerID, const VectorPath& path, const QString& label) {
    const Layer* layer = document_ ? document_->layer(layerID) : nullptr;
    if (!layer) return;
    // A vector mask's path: the mask changes, the layer's pixels stay.
    if (!liveVector(*layer) && vectorMask(*layer)) {
        const bool enabled = vectorMaskEnabled(*layer);
        edit(label, [&](Document& doc) {
            if (Layer* target = doc.layer(layerID)) setVectorMask(*target, path.isEmpty() ? std::nullopt : std::optional(path), enabled);
        });
        if (path.isEmpty()) selectedNodes_.clear();
        return;
    }
    const auto object = liveVector(*layer);
    if (!object) return;
    if (path.isEmpty()) {
        // No points left: the layer goes, as an empty path would draw nothing.
        edit(label, [&](Document& doc) { doc.layers.removeAt(doc.indexOf(layerID)); });
        selectedNodes_.clear();
        return;
    }
    Layer placed = *layer;
    if (!placeVector(placed, path, object->style, layer->transform)) return;
    edit(label, [&](Document& doc) {
        if (Layer* target = doc.layer(layerID)) {
            target->image = placed.image;
            target->transform = placed.transform;
            target->mask = placed.mask;
            target->extra = placed.extra;
            target->liveImageKey = target->image.cacheKey();
        }
    });
}

bool EditorSession::insertNodeAt(QPointF point, double tolerance) {
    const Layer* layer = nodeLayer();
    if (!layer) return false;
    VectorPath path = editablePath(*layer);
    const Nearest near = nearestOnPath(path, point);
    if (near.contour < 0 || near.distance > tolerance) return false;
    VectorContour& contour = path.contours[near.contour];
    int j;
    segmentEnds(contour, near.node, j);
    VectorNode &a = contour.nodes[near.node], &b = contour.nodes[j];
    const double t = near.t;
    // De Casteljau: the two halves keep the curve exactly.
    const QPointF p01 = lerp(a.point, a.out, t), p12 = lerp(a.out, b.in, t), p23 = lerp(b.in, b.point, t);
    const QPointF p012 = lerp(p01, p12, t), p123 = lerp(p12, p23, t), mid = lerp(p012, p123, t);
    const bool curved = a.hasOut() || b.hasIn();
    VectorNode made{mid, curved ? p012 : mid, curved ? p123 : mid, curved ? NodeKind::Smooth : NodeKind::Sharp};
    if (curved) {
        a.out = p01;
        b.in = p23;
    }
    contour.nodes.insert(near.node + 1, made);
    storeNodePath(layer->id, path, QStringLiteral("Add Point"));
    setSelectedNodes({NodeRef{near.contour, near.node + 1, Part::Anchor}});
    return true;
}

void EditorSession::deleteSelectedNodes() {
    const Layer* layer = nodeLayer();
    if (!layer || selectedNodes_.isEmpty()) return;
    VectorPath path = editablePath(*layer);
    for (int c = int(path.contours.size()) - 1; c >= 0; --c) {
        QList<VectorNode>& nodes = path.contours[c].nodes;
        for (int i = int(nodes.size()) - 1; i >= 0; --i)
            if (selectedNodes_.contains(NodeRef{c, i, Part::Anchor})) nodes.removeAt(i);
        if (nodes.size() < 2) path.contours.removeAt(c);
    }
    const QUuid id = layer->id;
    selectedNodes_.clear();
    storeNodePath(id, path, QStringLiteral("Delete Points"));
    emit vectorChanged();
}

void EditorSession::setSelectedNodeKind(NodeKind kind) {
    const Layer* layer = nodeLayer();
    if (!layer || selectedNodes_.isEmpty()) return;
    VectorPath path = editablePath(*layer);
    for (const NodeRef& ref : selectedNodes_) {
        if (ref.part != Part::Anchor || ref.contour >= path.contours.size()) continue;
        VectorContour& contour = path.contours[ref.contour];
        if (ref.node >= contour.nodes.size()) continue;
        VectorNode& node = contour.nodes[ref.node];
        node.kind = kind;
        if (kind == NodeKind::Sharp) {
            node.in = node.out = node.point;
            continue;
        }
        // Handles along the line between the neighbours, a third of the way to each.
        const int n = int(contour.nodes.size());
        const bool hasPrev = contour.closed || ref.node > 0, hasNext = contour.closed || ref.node < n - 1;
        const QPointF prev = hasPrev ? contour.nodes[(ref.node - 1 + n) % n].point : node.point;
        const QPointF next = hasNext ? contour.nodes[(ref.node + 1) % n].point : node.point;
        QPointF direction = next - prev;
        const double length = std::hypot(direction.x(), direction.y());
        if (length < 1e-9) continue;
        direction /= length;
        const double back = QLineF(prev, node.point).length() / 3, ahead = QLineF(node.point, next).length() / 3;
        const double reach = kind == NodeKind::Symmetric ? (back + ahead) / 2 : 0;
        node.in = hasPrev ? node.point - direction * (reach > 0 ? reach : back) : node.point;
        node.out = hasNext ? node.point + direction * (reach > 0 ? reach : ahead) : node.point;
    }
    storeNodePath(layer->id, path, kind == NodeKind::Sharp ? QStringLiteral("Corner Points") : QStringLiteral("Smooth Points"));
}

void EditorSession::toggleNodeKindAt(const NodeRef& ref) {
    const VectorPath path = nodePath();
    if (ref.contour < 0 || ref.contour >= path.contours.size() || ref.node >= path.contours[ref.contour].nodes.size()) return;
    const VectorNode& node = path.contours[ref.contour].nodes[ref.node];
    const QList<NodeRef> before = selectedNodes_;
    selectedNodes_ = {NodeRef{ref.contour, ref.node, Part::Anchor}};
    setSelectedNodeKind(node.hasIn() || node.hasOut() ? NodeKind::Sharp : NodeKind::Smooth);
    selectedNodes_ = before.contains(selectedNodes_.first()) ? before : selectedNodes_;
    emit vectorChanged();
}

// MARK: Style

const Layer* EditorSession::vectorStyleLayer() const {
    const Layer* layer = activeLayer();
    return layer && liveVector(*layer) ? layer : nullptr;
}

VectorStyle EditorSession::displayedVectorStyle() const {
    if (const Layer* layer = vectorStyleLayer()) return liveVector(*layer)->style;
    return penStyle_;
}

void EditorSession::setDisplayedVectorStyle(const VectorStyle& style) {
    const Layer* layer = vectorStyleLayer();
    if (!layer) {
        setPenStyle(style);
        return;
    }
    const auto object = liveVector(*layer);
    if (object->style == style || !canEditLayers()) return;
    Layer placed = *layer;
    if (!placeVector(placed, documentPath(*layer), style, layer->transform)) return;
    const QUuid id = layer->id;
    edit(QStringLiteral("Path Style"), [&](Document& doc) {
        if (Layer* target = doc.layer(id)) {
            target->image = placed.image;
            target->transform = placed.transform;
            target->mask = placed.mask;
            target->extra = placed.extra;
            target->liveImageKey = target->image.cacheKey();
        }
    });
    emit vectorChanged();
}

void EditorSession::beginVectorStyleEdit() {
    const Layer* layer = vectorStyleLayer();
    if (!vectorStyleEditLayerID_.isNull() || !layer || !canEditLayers()) return;
    if (pickerVector_) closeColorPicker(true);
    beginEdit(QStringLiteral("Path Style"));
    vectorStyleEditLayerID_ = layer->id;
}

void EditorSession::finishVectorStyleEdit() {
    if (vectorStyleEditLayerID_.isNull()) return;
    vectorStyleEditLayerID_ = QUuid();
    endEdit();
}

void EditorSession::setVectorColor(VectorStyle& style, const VectorPick& pick, const QColor& color) {
    if (pick.fill && style.fills.isEmpty()) style.fills.append(VectorPaint::solid(color));
    if (!pick.fill && style.strokes.isEmpty()) style.strokes.append(VectorStroke());
    const int count = int(pick.fill ? style.fills.size() : style.strokes.size());
    const int index = pick.index >= 0 && pick.index < count ? pick.index : count - 1;
    VectorPaint& paint = pick.fill ? style.fills[index] : style.strokes[index].paint;
    if (pick.stop >= 0 && pick.stop < paint.stops.size() && (paint.kind == PaintKind::Linear || paint.kind == PaintKind::Radial)) {
        paint.stops[pick.stop].second = color;
        return;
    }
    paint.kind = PaintKind::Solid;
    paint.color = color;
    paint.swatch.clear(); // A color picked by hand lets go of its global swatch.
}

namespace {
const VectorPaint* pickedPaint(const VectorStyle& style, bool fill, int index) {
    const int count = int(fill ? style.fills.size() : style.strokes.size());
    if (count == 0) return nullptr;
    const int i = index >= 0 && index < count ? index : count - 1;
    return fill ? &style.fills[i] : &style.strokes[i].paint;
}
} // namespace

void EditorSession::openVectorColorPicker(bool fill, int index, int stop) {
    if (!canEditPalette() || colorPicker_) return;
    const VectorStyle style = displayedVectorStyle();
    QColor start = fill ? foregroundColor() : Qt::black;
    if (const VectorPaint* paint = pickedPaint(style, fill, index)) {
        if (stop >= 0 && stop < paint->stops.size() && paint->kind != PaintKind::None && paint->kind != PaintKind::Solid)
            start = paint->stops[stop].second;
        else if (paint->kind != PaintKind::None) start = paint->color;
    }
    colorPicker_ = std::make_unique<ColorPickerState>(false, start);
    const Layer* layer = vectorStyleLayer();
    pickerVector_ = VectorPick{fill, layer ? layer->id : QUuid(), index, stop};
    emit colorPickerChanged();
}

void EditorSession::closeVectorColorPicker(bool commit) {
    const std::unique_ptr<ColorPickerState> picker = std::move(colorPicker_);
    const VectorPick pick = *std::exchange(pickerVector_, std::nullopt);
    if (commit && picker) {
        VectorStyle style = displayedVectorStyle();
        setVectorColor(style, pick, picker->color());
        setDisplayedVectorStyle(style);
    }
    emit colorPickerChanged();
    emit canvasPreviewChanged();
    emit vectorChanged();
}

// MARK: Vector masks

namespace {
// The pixel layer right under `index` in the same folder, which a path above it would mask.
int layerBelow(const Document& doc, int index) {
    const Layer& above = doc.layers[index];
    for (int i = index - 1; i >= 0; --i) {
        const Layer& candidate = doc.layers[i];
        if (candidate.parentID != above.parentID) continue;
        if (candidate.isGroup || candidate.hasAdjustment() || candidate.image.isNull()) return -1;
        return i;
    }
    return -1;
}

VectorStyle releasedStyle() {
    VectorStyle style;
    VectorStroke stroke;
    stroke.paint = VectorPaint::solid(Qt::black);
    stroke.width = 1;
    style.strokes.append(stroke);
    return style;
}
} // namespace

bool EditorSession::canUsePathAsMask() const {
    if (!document_ || !canEditLayers()) return false;
    const int index = document_->indexOf(document_->activeLayerID);
    return index > 0 && liveVector(document_->layers[index]) && layerBelow(*document_, index) >= 0;
}

void EditorSession::usePathAsVectorMask() {
    if (!canUsePathAsMask()) return;
    const int index = document_->indexOf(document_->activeLayerID);
    const QUuid pathID = document_->layers[index].id, targetID = document_->layers[layerBelow(*document_, index)].id;
    const VectorPath path = documentPath(document_->layers[index]);
    edit(QStringLiteral("Vector Mask"), [&](Document& doc) {
        if (Layer* target = doc.layer(targetID)) setVectorMask(*target, path);
        doc.layers.removeAt(doc.indexOf(pathID));
        doc.activeLayerID = targetID;
    });
    emit activeLayerChanged();
}

bool EditorSession::hasVectorMask() const {
    const Layer* layer = activeLayer();
    return layer && vectorMask(*layer).has_value();
}

void EditorSession::releaseVectorMask() {
    const Layer* layer = activeLayer();
    if (!layer || !canEditLayers()) return;
    const auto path = vectorMask(*layer);
    if (!path) return;
    Layer made;
    if (!placeVector(made, *path, releasedStyle())) return;
    const QUuid id = layer->id, madeID = QUuid::createUuid();
    edit(QStringLiteral("Release Vector Mask"), [&](Document& doc) {
        const int index = doc.indexOf(id);
        Layer& target = doc.layers[index];
        setVectorMask(target, std::nullopt);
        made.id = madeID;
        made.name = nextName(doc, QStringLiteral("Path"));
        made.parentID = target.parentID;
        doc.layers.insert(index + 1, made);
        doc.activeLayerID = madeID;
    });
    emit activeLayerChanged();
}

void EditorSession::rasterizeVectorMask() {
    const Layer* layer = activeLayer();
    if (!layer || !vectorMask(*layer) || !canEditLayers()) return;
    const QUuid id = layer->id;
    edit(QStringLiteral("Rasterize Vector Mask"), [&](Document& doc) {
        Layer& target = *doc.layer(id);
        QImage shape = vectorMaskPixels(target);
        if (target.mask && !target.mask->pixels.isNull()) {
            // Both masks at once: what each lets through.
            QImage pixels = maskOnLayerGrid(target, shape.size()).convertToFormat(QImage::Format_Grayscale8);
            for (int y = 0; y < pixels.height(); ++y) {
                uchar* m = pixels.scanLine(y);
                const uchar* v = shape.constScanLine(y);
                for (int x = 0; x < pixels.width(); ++x) m[x] = uchar((m[x] * v[x] + 127) / 255);
            }
            target.mask->pixels = pixels;
            target.mask->placement.reset();
        } else {
            LayerMask mask;
            mask.pixels = shape;
            target.mask = mask;
        }
        setVectorMask(target, std::nullopt);
    });
}

void EditorSession::deleteVectorMask() {
    const Layer* layer = activeLayer();
    if (!layer || !vectorMask(*layer)) return;
    const QUuid id = layer->id;
    edit(QStringLiteral("Delete Vector Mask"), [&](Document& doc) { setVectorMask(*doc.layer(id), std::nullopt); });
}

void EditorSession::setVectorMaskEnabled(bool on) {
    const Layer* layer = activeLayer();
    if (!layer) return;
    const auto path = vectorMask(*layer);
    if (!path || vectorMaskEnabled(*layer) == on) return;
    const QUuid id = layer->id;
    edit(on ? QStringLiteral("Enable Vector Mask") : QStringLiteral("Disable Vector Mask"),
         [&](Document& doc) { setVectorMask(*doc.layer(id), path, on); });
}

// MARK: Paths and selections

bool EditorSession::canSelectPath() const {
    const Layer* layer = activeLayer();
    return layer && !editablePath(*layer).isEmpty();
}

void EditorSession::selectPath(SelectionMode mode) {
    if (penDraft_) finishPen();
    const Layer* layer = activeLayer();
    if (!layer) return;
    const VectorPath path = editablePath(*layer);
    if (path.isEmpty()) return;
    QPainterPath outline = path.painterPath();
    outline.closeSubpath();
    applySelection(outline, mode, QStringLiteral("Selection from Path"));
}

void EditorSession::pathFromSelection() {
    if (!document_ || !document_->selection || document_->selection->isEmpty()) return;
    QPainterPath outline = document_->selection->path.simplified();
    VectorPath path = VectorPath::fromPainterPath(outline);
    for (VectorContour& contour : path.contours) contour.closed = true;
    addVectorLayer(path, releasedStyle(), nextName(*document_, QStringLiteral("Path")));
}

} // namespace pe

// MARK: Pencil, path operations, Expand Stroke, Knife

namespace pe {

void EditorSession::addPencilPath(const QList<QPointF>& points, double tolerance, const QList<double>& pressures) {
    if (!document_ || !canEditLayers() || points.size() < 2) return;
    // Ending near the start closes the loop.
    double extent = 0;
    for (const QPointF& p : points) extent = std::max(extent, QLineF(p, points.first()).length());
    const bool closed = points.size() > 3 && QLineF(points.first(), points.last()).length() <= std::max(tolerance * 4, extent * 0.06);
    QList<QPointF> run = points;
    if (closed) run.removeLast();
    VectorPath path;
    path.contours.append(fitCurve(run, tolerance, closed));
    if (path.contours.first().nodes.size() < 2) return;
    VectorStyle style = penStyle_;
    if (!closed) style.fills.clear();
    // Pressure along the line, sampled at even steps of its length, as the stroke's width profile.
    if (pressures.size() == points.size() && !style.strokes.isEmpty()) {
        const auto [low, high] = std::minmax_element(pressures.begin(), pressures.end());
        if (*high - *low > 0.08 && *high > 0) {
            QList<double> along{0};
            for (qsizetype i = 1; i < points.size(); ++i) along.append(along.last() + QLineF(points[i - 1], points[i]).length());
            const double total = along.last();
            QList<QPointF> profile;
            constexpr int steps = 12;
            for (int k = 0; k <= steps && total > 0; ++k) {
                const double at = total * k / steps;
                qsizetype i = 1;
                while (i < along.size() - 1 && along[i] < at) ++i;
                const double span = along[i] - along[i - 1];
                const double f = span > 0 ? std::clamp((at - along[i - 1]) / span, 0.0, 1.0) : 0;
                const double p = pressures[i - 1] + (pressures[i] - pressures[i - 1]) * f;
                profile.append(QPointF(double(k) / steps, std::clamp(p / *high, 0.05, 1.0)));
            }
            style.strokes.last().profile = profile;
            style.strokes.last().width = std::max(style.strokes.last().width, 4.0);
        }
    }
    addVectorLayer(path, style, nextName(*document_, QStringLiteral("Curve")));
}

namespace {

// The selected live path layers, bottom first.
QList<QUuid> selectedPathLayers(const Document& doc, const QSet<QUuid>& ids) {
    QList<QUuid> result;
    for (const Layer& layer : doc.layers)
        if (ids.contains(layer.id) && liveVector(layer)) result.append(layer.id);
    return result;
}

QString operationName(PathOperation operation) {
    switch (operation) {
    case PathOperation::Unite: return QStringLiteral("Unite Paths");
    case PathOperation::Subtract: return QStringLiteral("Subtract Paths");
    case PathOperation::Intersect: return QStringLiteral("Intersect Paths");
    case PathOperation::Exclude: return QStringLiteral("Exclude Paths");
    }
    return {};
}

} // namespace

bool EditorSession::canCombinePaths() const {
    return document_ && canEditLayers() && selectedPathLayers(*document_, selectedLayerIDs()).size() >= 2;
}

void EditorSession::combineSelectedPaths(PathOperation operation) {
    if (!canCombinePaths()) return;
    const QList<QUuid> ids = selectedPathLayers(*document_, selectedLayerIDs());
    const Layer& base = *document_->layer(ids.first());
    const VectorObject object = *liveVector(base);
    VectorPath result = documentPath(base);
    for (int i = 1; i < ids.size(); ++i) result = combinePaths(result, documentPath(*document_->layer(ids[i])), operation);
    if (result.isEmpty()) {
        emit paintRefused(tr("Nothing is left of those paths."));
        return;
    }
    Layer placed = base;
    if (!placeVector(placed, result, object.style)) return;
    const QUuid baseID = base.id;
    edit(operationName(operation), [&](Document& doc) {
        for (int i = 1; i < ids.size(); ++i) doc.layers.removeAt(doc.indexOf(ids[i]));
        Layer* layer = doc.layer(baseID);
        layer->image = placed.image;
        layer->transform = placed.transform;
        layer->extra = placed.extra;
        layer->liveImageKey = placed.liveImageKey;
        doc.activeLayerID = baseID;
    });
    selectLayers({baseID}, baseID);
    selectedNodes_.clear();
    emit activeLayerChanged();
    emit vectorChanged();
}

bool EditorSession::canExpandStroke() const {
    const Layer* layer = activeLayer();
    if (!layer || !canEditLayers()) return false;
    const auto object = liveVector(*layer);
    if (!object) return false;
    for (const VectorStroke& stroke : object->style.strokes)
        if (stroke.paint.isVisible() && stroke.width > 0) return true;
    return false;
}

void EditorSession::expandActiveStroke() {
    if (!canExpandStroke()) return;
    const Layer& layer = *activeLayer();
    const VectorObject object = *liveVector(layer);
    const VectorPath path = documentPath(layer);
    // The topmost visible stroke becomes the shape; inside and outside strokes are half on one side.
    VectorStroke stroke;
    for (const VectorStroke& candidate : object.style.strokes)
        if (candidate.paint.isVisible() && candidate.width > 0) stroke = candidate;
    VectorPath outline;
    if (stroke.align == StrokeAlign::Center || !path.contours.first().closed) {
        outline = expandStroke(path, stroke);
    } else {
        VectorStroke doubled = stroke;
        doubled.width *= 2;
        const VectorPath both = expandStroke(path, doubled);
        outline = combinePaths(both, path, stroke.align == StrokeAlign::Inside ? PathOperation::Intersect : PathOperation::Subtract);
    }
    if (outline.isEmpty()) return;
    VectorStyle filled;
    filled.fills.append(stroke.paint);
    bool hasFill = false;
    for (const VectorPaint& fill : object.style.fills) hasFill = hasFill || fill.isVisible();
    Layer strokeLayer;
    if (!placeVector(strokeLayer, outline, filled, layer.transform)) return;
    const QUuid id = layer.id, madeID = QUuid::createUuid();
    edit(QStringLiteral("Expand Stroke"), [&](Document& doc) {
        const int index = doc.indexOf(id);
        Layer& original = doc.layers[index];
        if (hasFill) {
            // The fill stays as it was, without the stroke; the stroke's shape goes above it.
            VectorStyle fillOnly = object.style;
            fillOnly.strokes.clear();
            placeVector(original, path, fillOnly, original.transform);
            Layer made = original;
            made.id = madeID;
            made.name = original.name + QStringLiteral(" Stroke");
            made.image = strokeLayer.image;
            made.transform = strokeLayer.transform;
            made.extra = strokeLayer.extra;
            made.liveImageKey = strokeLayer.liveImageKey;
            made.extra.remove(QStringLiteral("vectorMask"));
            doc.layers.insert(index + 1, made);
            doc.activeLayerID = madeID;
        } else {
            original.image = strokeLayer.image;
            original.transform = strokeLayer.transform;
            original.extra.insert(QStringLiteral("vector"), strokeLayer.extra.value(QStringLiteral("vector")));
            original.liveImageKey = strokeLayer.liveImageKey;
        }
    });
    selectedNodes_.clear();
    emit activeLayerChanged();
    emit vectorChanged();
}

bool EditorSession::knifeCut(QPointF from, QPointF to) {
    const Layer* layer = activeLayer();
    if (!layer || !canEditLayers()) return false;
    const auto object = liveVector(*layer);
    if (!object) return false;
    const auto halves = cutPath(documentPath(*layer), from, to);
    if (!halves) return false;
    Layer one = *layer, two = *layer;
    if (!placeVector(one, halves->first, object->style, layer->transform) || !placeVector(two, halves->second, object->style, layer->transform))
        return false;
    const QUuid id = layer->id, twoID = QUuid::createUuid();
    edit(QStringLiteral("Knife"), [&](Document& doc) {
        const int index = doc.indexOf(id);
        Layer& original = doc.layers[index];
        original.image = one.image;
        original.transform = one.transform;
        original.extra = one.extra;
        original.liveImageKey = one.liveImageKey;
        two.id = twoID;
        two.name = nextName(doc, original.name.section(QLatin1Char(' '), 0, 0));
        doc.layers.insert(index + 1, two);
        doc.activeLayerID = twoID;
    });
    selectedNodes_.clear();
    emit activeLayerChanged();
    emit vectorChanged();
    return true;
}

bool EditorSession::canConvertTextToCurves() const {
    const Layer* layer = activeLayer();
    return layer && canEditLayers() && liveText(*layer).has_value();
}

bool EditorSession::convertTextToCurves() {
    if (!canConvertTextToCurves()) return false;
    commitTransform();
    const Layer* layer = activeLayer();
    const auto style = liveText(*layer);
    const auto outlines = textOutlines(*style);
    if (outlines.isEmpty()) return false;
    const QTransform map = layerToDocument(layer->transform, textImageSize(*style));
    Layer base = *layer;
    setLayerText(base, std::nullopt);
    QList<Layer> made;
    for (const auto& [color, outline] : outlines) {
        VectorPath path = VectorPath::fromPainterPath(map.map(outline));
        path.fillRule = Qt::WindingFill;
        Layer part = base;
        part.id = outlines.size() == 1 ? layer->id : QUuid::createUuid();
        part.mask.reset();
        if (outlines.size() > 1) {
            part.extra = QJsonObject();
            part.extraFiles.clear();
            part.opacity = 1;
            part.blendMode = BlendMode::Normal;
            part.maskSourceID = QUuid();
            part.name = QStringLiteral("%1 %2").arg(base.name, color.name());
        } else part.mask = base.mask;
        if (!placeVector(part, path, VectorStyle::filled(color))) return false;
        made.append(part);
    }
    const QUuid id = layer->id;
    edit(QStringLiteral("Convert Text to Curves"), [&](Document& doc) {
        const int index = doc.indexOf(id);
        if (index < 0) return;
        if (made.size() == 1) {
            doc.layers[index] = made.first();
            return;
        }
        // Several colors: a folder in the text's place, its look kept on the folder.
        Layer folder = doc.layers[index];
        folder.isGroup = true;
        folder.image = QImage();
        folder.liveImageKey = 0;
        folder.extra.remove(QStringLiteral("text"));
        folder.transform = LayerTransform();
        folder.transform.size = QSizeF(doc.width, doc.height);
        folder.mask.reset();
        doc.layers[index] = folder;
        for (int i = 0; i < made.size(); ++i) {
            made[i].parentID = id;
            doc.layers.insert(index + 1 + i, made[i]);
        }
        collapsed_.remove(id);
    });
    emit activeLayerChanged();
    emit vectorChanged();
    return true;
}

namespace {

// The selected text layer and path layer, when exactly those two are selected.
std::pair<const Layer*, const Layer*> textAndPath(const Document& document, const QSet<QUuid>& selected) {
    if (selected.size() != 2) return {};
    const Layer* text = nullptr;
    const Layer* path = nullptr;
    for (const QUuid& id : selected) {
        const Layer* layer = document.layer(id);
        if (!layer) return {};
        if (liveText(*layer)) text = layer;
        else if (liveVector(*layer)) path = layer;
    }
    return text && path ? std::pair(text, path) : std::pair<const Layer*, const Layer*>();
}

} // namespace

bool EditorSession::canPutTextOnPath() const {
    if (!document_ || !canEditLayers()) return false;
    return textAndPath(*document_, selectedLayerIDs()).first != nullptr;
}

bool EditorSession::putTextOnPath() {
    if (!canPutTextOnPath()) return false;
    commitTransform();
    const auto [text, pathLayer] = textAndPath(*document_, selectedLayerIDs());
    const auto style = liveText(*text);
    VectorPath line = documentPath(*pathLayer);
    if (line.contours.isEmpty()) return false;
    line.contours = {line.contours.first()};
    const double scale = text->transform.size.width() / std::max(1, textImageSize(*style).width());
    QList<std::pair<QColor, QPainterPath>> colored;
    textAlongPath(*style, line.painterPath(), scale, &colored);
    if (colored.isEmpty()) return false;
    QList<Layer> made;
    const QString name = text->name + QStringLiteral(" on path");
    for (const auto& [color, outline] : colored) {
        Layer part;
        part.id = QUuid::createUuid();
        part.name = colored.size() == 1 ? name : QStringLiteral("%1 %2").arg(name, color.name());
        part.parentID = text->parentID;
        VectorPath path = VectorPath::fromPainterPath(outline);
        path.fillRule = Qt::WindingFill;
        if (!placeVector(part, path, VectorStyle::filled(color))) return false;
        made.append(part);
    }
    const QUuid textID = text->id;
    QUuid top;
    edit(QStringLiteral("Text on Path"), [&](Document& doc) {
        const int index = doc.indexOf(textID);
        if (index < 0) return;
        doc.layers[index].visible = false;
        if (made.size() == 1) {
            doc.layers.insert(index + 1, made.first());
            top = made.first().id;
        } else {
            Layer folder;
            folder.id = QUuid::createUuid();
            folder.name = name;
            folder.isGroup = true;
            folder.parentID = doc.layers[index].parentID;
            folder.transform.size = QSizeF(doc.width, doc.height);
            doc.layers.insert(index + 1, folder);
            for (int i = 0; i < made.size(); ++i) {
                made[i].parentID = folder.id;
                doc.layers.insert(index + 2 + i, made[i]);
            }
            top = folder.id;
        }
        doc.activeLayerID = top;
    });
    selectLayers({top}, top);
    emit vectorChanged();
    return true;
}

} // namespace pe
