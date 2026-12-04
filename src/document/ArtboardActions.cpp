#include "document/Artboard.h"
#include "document/EditorSession.h"

#include <QSet>
#include <cmath>

namespace pe {

namespace {

QString nextArtboardName(const Document& document) {
    QSet<QString> names;
    for (const Layer& layer : document.layers) names.insert(layer.name);
    int number = 1;
    while (names.contains(QStringLiteral("Artboard %1").arg(number))) ++number;
    return QStringLiteral("Artboard %1").arg(number);
}

// Where a layer draws on the document; empty for one that draws nothing. Folders: what's inside them.
QRectF layerBox(const Document& document, const Layer& layer) {
    if (const auto board = artboard(layer)) return board->rect;
    if (layer.isGroup) {
        QRectF box;
        for (const QUuid& id : document.descendantIDs(layer.id))
            if (const Layer* child = document.layer(id); child && !child->isGroup) box |= layerBox(document, *child);
        return box;
    }
    if (layer.hasAdjustment() || !layer.transform.isValid()) return {};
    if (layer.image.isNull() && !liveVector(layer)) return {};
    return TransformMath::bounds(layer.transform);
}

} // namespace

bool EditorSession::addArtboard(std::optional<QRectF> rect) {
    if (!document_ || !canEditLayers() || document_->layers.size() >= DocumentLimits::maxLayers) return false;
    commitTransform();
    finishOpacityEdit();
    const Document& document = *document_;
    const QList<const Layer*> boards = artboards(document);
    if (!rect) {
        QRectF around;
        for (const QUuid& id : selectedLayerIDs())
            if (const Layer* layer = document.layer(id); layer && layer->parentID.isNull() && !artboard(*layer) && !artboardOf(document, id))
                around |= layerBox(document, *layer);
        if (!boards.isEmpty()) {
            const QRectF last = artboard(*boards.last())->rect;
            rect = QRectF(last.right() + std::round(std::max(40.0, last.width() * 0.1)), last.top(), last.width(), last.height());
        } else if (!around.isEmpty()) rect = around.toAlignedRect();
        else rect = QRectF(0, 0, document.width, document.height);
    }
    QRectF frame = *rect;
    frame.moveTo(std::max(0.0, frame.x()), std::max(0.0, frame.y()));
    frame = QRectF(std::round(frame.x()), std::round(frame.y()), std::round(frame.width()), std::round(frame.height()));
    if (frame.width() < 1 || frame.height() < 1 || frame.right() > DocumentLimits::maxSide || frame.bottom() > DocumentLimits::maxSide)
        return false;
    // Top-level layers wholly inside the frame (not the whole-canvas background, unless the frame is the canvas).
    QList<QUuid> moving;
    for (const Layer& layer : document.layers) {
        if (!layer.parentID.isNull() || artboard(layer)) continue;
        const QRectF box = layerBox(document, layer);
        if (!box.isEmpty() && frame.adjusted(-0.5, -0.5, 0.5, 0.5).contains(box)) moving.append(layer.id);
    }
    Layer board;
    board.id = QUuid::createUuid();
    board.name = nextArtboardName(document);
    board.isGroup = true;
    setArtboard(board, Artboard{frame});
    edit(QStringLiteral("New Artboard"), [&](Document& doc) {
        doc.width = std::max(doc.width, int(std::ceil(frame.right())));
        doc.height = std::max(doc.height, int(std::ceil(frame.bottom())));
        board.transform.size = QSizeF(doc.width, doc.height);
        QList<Layer> layers;
        QList<Layer> inside;
        for (const Layer& layer : doc.layers) {
            if (moving.contains(layer.id)) {
                Layer child = layer;
                child.parentID = board.id;
                inside.append(child);
            } else layers.append(layer);
        }
        // The artboard goes above everything else at the top level, its layers inside it in their order.
        layers.append(board);
        layers.append(inside);
        // Folders' children follow them in the list wherever they were; keeping the order of everything else.
        doc.layers = layers;
        doc.activeLayerID = board.id;
    });
    collapsed_.remove(board.id);
    emit activeLayerChanged();
    return true;
}

bool EditorSession::canRemoveArtboard() const {
    const Layer* layer = activeLayer();
    return layer && artboard(*layer) && canEditLayers();
}

void EditorSession::removeArtboard() {
    if (!canRemoveArtboard()) return;
    const QUuid id = activeLayer()->id;
    edit(QStringLiteral("Remove Artboard"), [&](Document& doc) {
        if (Layer* layer = doc.layer(id)) setArtboard(*layer, std::nullopt);
    });
}

void EditorSession::setArtboardBackground(const QUuid& id, const std::optional<QColor>& background) {
    const Layer* layer = document_ ? document_->layer(id) : nullptr;
    auto board = layer ? artboard(*layer) : std::nullopt;
    if (!board || board->background == background) return;
    board->background = background;
    edit(QStringLiteral("Artboard Background"), [&](Document& doc) {
        if (Layer* target = doc.layer(id)) setArtboard(*target, board);
    });
}

void EditorSession::startArtboardDrag(const QUuid& id, QPointF from, Qt::Edges edges) {
    const Layer* layer = document_ ? document_->layer(id) : nullptr;
    const auto board = layer ? artboard(*layer) : std::nullopt;
    if (!board || !canEditLayers()) return;
    commitTransform();
    artboardDrag_ = ArtboardDrag{id, from, edges, board->rect, board->rect};
    if (document_->activeLayerID != id) selectLayers({id}, id);
}

void EditorSession::dragArtboard(QPointF to) {
    if (!artboardDrag_) return;
    ArtboardDrag& drag = *artboardDrag_;
    const QPointF d(std::round(to.x() - drag.from.x()), std::round(to.y() - drag.from.y()));
    QRectF rect = drag.start;
    if (!drag.edges) {
        rect.translate(d);
        rect.moveTo(std::max(0.0, rect.x()), std::max(0.0, rect.y()));
    } else {
        if (drag.edges & Qt::LeftEdge) rect.setLeft(std::clamp(rect.left() + d.x(), 0.0, rect.right() - 1));
        if (drag.edges & Qt::RightEdge) rect.setRight(std::max(rect.right() + d.x(), rect.left() + 1));
        if (drag.edges & Qt::TopEdge) rect.setTop(std::clamp(rect.top() + d.y(), 0.0, rect.bottom() - 1));
        if (drag.edges & Qt::BottomEdge) rect.setBottom(std::max(rect.bottom() + d.y(), rect.top() + 1));
    }
    if (rect == drag.rect) return;
    drag.rect = rect;
    emit documentChanged();
}

void EditorSession::applyArtboardDrag(Document& doc, const ArtboardDrag& drag) const {
    Layer* layer = doc.layer(drag.id);
    auto board = layer ? artboard(*layer) : std::nullopt;
    if (!board) return;
    if (!drag.edges) {
        const QPointF shift = drag.rect.topLeft() - drag.start.topLeft();
        translateLayer(*layer, shift);
        for (const QUuid& id : doc.descendantIDs(drag.id))
            if (Layer* child = doc.layer(id)) translateLayer(*child, shift);
    } else {
        board->rect = drag.rect;
        setArtboard(*layer, board);
    }
    doc.width = std::max(doc.width, int(std::ceil(drag.rect.right())));
    doc.height = std::max(doc.height, int(std::ceil(drag.rect.bottom())));
}

void EditorSession::endArtboardDrag() {
    if (!artboardDrag_) return;
    const ArtboardDrag drag = *std::exchange(artboardDrag_, std::nullopt);
    if (drag.rect != drag.start)
        edit(drag.edges ? QStringLiteral("Resize Artboard") : QStringLiteral("Move Artboard"),
             [&](Document& doc) { applyArtboardDrag(doc, drag); });
    emit documentChanged();
}

bool EditorSession::fitCanvasToArtboards() {
    if (!document_) return false;
    QRectF all;
    for (const Layer* layer : artboards(*document_)) all |= artboard(*layer)->rect;
    if (all.isEmpty()) return false;
    const QRect box = all.toAlignedRect();
    return resizeCanvas(box.width(), box.height(), 0, std::nullopt, -QPointF(box.topLeft()), QStringLiteral("Fit Canvas to Artboards"));
}

} // namespace pe
