#include "document/Artboard.h"

#include <QJsonObject>

namespace pe {

std::optional<Artboard> artboard(const Layer& layer) {
    if (!layer.isGroup) return std::nullopt;
    const QJsonObject json = layer.extra.value(QStringLiteral("artboard")).toObject();
    if (json.isEmpty()) return std::nullopt;
    Artboard board;
    board.rect = QRectF(json.value(QStringLiteral("x")).toDouble(), json.value(QStringLiteral("y")).toDouble(),
                        json.value(QStringLiteral("width")).toDouble(), json.value(QStringLiteral("height")).toDouble());
    if (!(board.rect.width() >= 1) || !(board.rect.height() >= 1) || !std::isfinite(board.rect.x()) || !std::isfinite(board.rect.y()))
        return std::nullopt;
    const QString background = json.value(QStringLiteral("background")).toString(QStringLiteral("#ffffffff"));
    if (background == QLatin1String("none")) board.background.reset();
    else board.background = QColor::fromString(background).isValid() ? QColor::fromString(background) : QColor(Qt::white);
    return board;
}

void setArtboard(Layer& layer, const std::optional<Artboard>& board) {
    if (!board) {
        layer.extra.remove(QStringLiteral("artboard"));
        return;
    }
    QJsonObject json{{QStringLiteral("x"), board->rect.x()}, {QStringLiteral("y"), board->rect.y()},
                     {QStringLiteral("width"), board->rect.width()}, {QStringLiteral("height"), board->rect.height()}};
    json.insert(QStringLiteral("background"), board->background ? board->background->name(QColor::HexArgb) : QStringLiteral("none"));
    layer.extra.insert(QStringLiteral("artboard"), json);
}

QList<const Layer*> artboards(const Document& document) {
    QList<const Layer*> result;
    for (const Layer& layer : document.layers)
        if (artboard(layer)) result.append(&layer);
    return result;
}

const Layer* artboardAt(const Document& document, QPointF point) {
    const QList<const Layer*> boards = artboards(document);
    for (auto it = boards.rbegin(); it != boards.rend(); ++it)
        if ((*it)->visible && artboard(**it)->rect.contains(point)) return *it;
    return nullptr;
}

const Layer* artboardOf(const Document& document, const QUuid& id) {
    const Layer* layer = document.layer(id);
    for (int depth = 0; layer && depth <= DocumentLimits::maxGroupDepth + 1; ++depth) {
        if (artboard(*layer)) return layer;
        layer = layer->parentID.isNull() ? nullptr : document.layer(layer->parentID);
    }
    return nullptr;
}

void translateLayer(Layer& layer, QPointF shift) {
    layer.transform.origin += shift;
    if (layer.mask && layer.mask->placement) layer.mask->placement->origin += shift;
    if (auto board = artboard(layer)) {
        board->rect.translate(shift);
        setArtboard(layer, board);
    }
}

std::optional<Document> artboardDocument(const Document& document, const QUuid& id) {
    const Layer* boardLayer = document.layer(id);
    const auto board = boardLayer ? artboard(*boardLayer) : std::nullopt;
    if (!board) return std::nullopt;
    const QRect frame = board->rect.toAlignedRect();
    Document out = document;
    out.id = QUuid::createUuid();
    out.width = frame.width();
    out.height = frame.height();
    out.guides.clear();
    out.selection.reset();
    out.layers.clear();
    QSet<QUuid> kept{id};
    for (const Layer& layer : document.layers) {
        if (layer.id != id && !kept.contains(layer.parentID)) continue;
        kept.insert(layer.id);
        Layer copy = layer;
        if (copy.id == id) copy.parentID = QUuid();
        translateLayer(copy, -QPointF(frame.topLeft()));
        out.layers.append(copy);
    }
    out.activeLayerID = id;
    return out;
}

} // namespace pe
