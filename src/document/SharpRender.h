#pragma once

#include "document/Document.h"

#include <QImage>
#include <QRectF>

namespace pe {

// The canvas zoomed in: `region` (document pixels) drawn at `scale` image pixels a document pixel, with path and text
// layers drawn again at that size so their edges stay sharp, the rest enlarged as the canvas shows it. Null when
// nothing in the region is a path or text (the document's own pixels show it as well), or it would be too large.
QImage renderSharp(const Document& document, const QRectF& region, double scale);
// Whether any visible path or text layer reaches into `region`.
bool hasSharpLayers(const Document& document, const QRectF& region);

} // namespace pe
