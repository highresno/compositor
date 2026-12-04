#pragma once

#include "document/Document.h"

#include <QImage>
#include <QRect>
#include <QSet>
#include <memory>
#include <optional>

namespace pe {

// Smart objects, as Photoshop's: a layer that holds a whole document of its own (its contents), shown as the picture
// of that document. Moving, scaling, turning and flipping the layer only change where the picture sits, so nothing is
// lost however often it's transformed; editing the contents (in a tab of their own) draws the picture again. Layers
// sharing contents (the same Document::id) are instances: an edit to one shows in all of them.
namespace SmartObject {

// How deep smart objects may sit inside one another.
constexpr int maxDepth = 16;

// The contents as the canvas shows them, at their own size: 16 bits a channel when any layer in them is.
QImage render(const Document& contents);

// Makes `layer` a smart object of `contents`: its picture drawn again, the layer's placement left as it is.
void setContents(Layer& layer, std::shared_ptr<const Document> contents);

// The contents swapped for new ones (edited, or replaced): the layer keeps its scale, turn and flips, and stays centered
// where it was when the new contents are another size. A mask covering the layer stays where it was on the document.
void replaceContents(Layer& layer, std::shared_ptr<const Document> contents);

// How many smart objects deep the deepest one inside `document` sits (0 when there are none).
int nestingDepth(const Document& document);

// Some layers of `source` packed into contents of their own: the layers in `ids` (folders with everything inside them)
// moved so the contents just hold their pixels (and effects), folders and clipping inside kept, and where those
// contents sit on `source`. None when they would be too large to hold.
struct Packed {
    Document contents;
    QRect bounds; // On `source`, in document pixels.
};
std::optional<Packed> pack(const Document& source, const QSet<QUuid>& ids);

// Contents holding a single image as their one layer, at the image's size.
Document fromImage(const QImage& image, const QString& name, double resolution);

// The smart object a layer is, as Layer::isSmartObject says; a new layer of `contents` placed over `bounds`.
Layer makeLayer(std::shared_ptr<const Document> contents, const QString& name, const QRectF& bounds);

// Contents of their own for a copy that's no longer an instance of the original ("New Smart Object via Copy"): the
// same layers under a new id.
std::shared_ptr<const Document> independentCopy(const Document& contents);

} // namespace SmartObject
} // namespace pe
