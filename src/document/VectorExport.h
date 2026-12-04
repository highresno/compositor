#pragma once

#include "document/Document.h"
#include "document/Vector.h"

#include <QByteArray>
#include <QImage>
#include <QList>
#include <QPoint>
#include <QSize>
#include <QTransform>

#include <optional>

class QPainter;

namespace pe {

// Writing a document with its paths as paths (SVG, PDF and Illustrator, EPS): the layers split into what stays
// vector and what is drawn as pixels, in drawing order. A path layer stays vector when nothing in it needs pixels:
// Normal blending, no effects, no pixel mask, nothing clipped to it and not clipped itself. Folders that pass through
// (Normal, fully opaque, no mask or effects) keep their paths too; everything else between them is merged into
// images, as the canvas shows it.
struct SceneItem {
    enum Kind { Raster, Path, BeginGroup, EndGroup } kind = Raster;
    QString name;
    // Raster: the merged pixels and where their top left sits on the document.
    QImage image;
    QPoint offset;
    // Path: the object in its frame, drawn through `toDocument`, with the layer's opacity and vector mask.
    VectorObject object;
    QTransform toDocument;
    double opacity = 1;
    std::optional<VectorPath> clip; // Document pixels.
};

namespace VectorExport {
QList<SceneItem> scene(const Document& document);
bool hasPaths(const Document& document); // Any path layer a vector export would keep as a path.

// SVG 1.1, `size` the picture's width and height (the document's size when empty); the view box is the document's.
QByteArray svg(const Document& document, QSize size = {});
// Draws the scene with a painter in document pixels (a PDF page keeps the paths as paths).
void paint(QPainter& painter, const Document& document);
// A PDF page of `size` pixels at the document's resolution, paths as paths, over `background` (none: transparent).
QByteArray pdf(const Document& document, QSize size, const std::optional<QColor>& background);
// Encapsulated PostScript (level 3): paths as paths, gradients as shadings, pixels as masked images.
QByteArray eps(const Document& document);
} // namespace VectorExport

} // namespace pe
