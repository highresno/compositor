#pragma once

#include "document/Document.h"

#include <QColor>
#include <QRectF>
#include <optional>

namespace pe {

// Artboards (Affinity's, Illustrator's): several pages of one design side by side on one canvas. An artboard is a
// folder with a frame ("artboard" in its manifest entry): what's inside shows only within the frame, over the frame's
// background, and each exports as a file of its own. Older copies of the app, and the Mac original, open it as a
// plain folder.
struct Artboard {
    QRectF rect;                     // Document pixels.
    std::optional<QColor> background = QColor(Qt::white); // None for transparent.
    friend bool operator==(const Artboard&, const Artboard&) = default;
};

std::optional<Artboard> artboard(const Layer& layer);
void setArtboard(Layer& layer, const std::optional<Artboard>& board);
// The document's artboards, bottom to top.
QList<const Layer*> artboards(const Document& document);
// The topmost artboard whose frame holds `point`; null for none.
const Layer* artboardAt(const Document& document, QPointF point);
// The artboard `id` sits in (itself when it is one); null for none.
const Layer* artboardOf(const Document& document, const QUuid& id);
// Moves a layer by `shift` on the document: its placement, its mask (placed apart or not) and its artboard frame.
void translateLayer(Layer& layer, QPointF shift);
// One artboard as a document of its own: its frame becomes the canvas and only what's inside it is kept.
std::optional<Document> artboardDocument(const Document& document, const QUuid& id);

} // namespace pe
