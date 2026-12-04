#pragma once

#include "document/Document.h"

#include <QImage>
#include <QTransform>

namespace pe {

// Which layers a tool reads its pixels from (Spot Healing, Clone Stamp, Blur, Smudge, the Magic tool, the Eyedropper):
// the active layer's own pixels, it and every visible layer below it as the canvas shows them, or the whole canvas.
enum class SampleLayers { Current, CurrentAndBelow, All };
QString sampleLayersName(SampleLayers sample); // "Current Layer", "Current & Below", "All Layers".
SampleLayers nextSampleLayers(SampleLayers sample);
inline constexpr SampleLayers allSampleLayers[] = {SampleLayers::Current, SampleLayers::CurrentAndBelow, SampleLayers::All};

// The document with every layer above `layerID` hidden: what Current & Below reads once flattened. The layer's own
// folders, and its contents when it is a folder, stay as they are.
Document documentThrough(const Document& document, const QUuid& layerID);

// Where a layer's pixels land on the document: the image rectangle scaled to the transform's size, flipped, and
// rotated clockwise about its center (LayerTransform.swift).
QTransform layerToDocument(const LayerTransform& transform, QSize pixelSize);

// A layer's mask as it falls on the layer's own pixel grid (`grid`): the mask itself while it covers the layer, or,
// placed apart, resampled into that grid with its edge tone around it. Gray; cached.
QImage maskOnLayerGrid(const Layer& layer, QSize grid);

// The document flattened as the canvas shows it and as PNG export writes it: visible layers bottom to top,
// folders passed through with their opacity and masks, layer masks, clipping masks and blend modes.
// Premultiplied RGBA, the document's size, transparent where nothing is drawn. This is the reference the GPU
// canvas is tested against. Adjustment layers and effects are not applied yet.
QImage flattenDocument(const Document& document);
// Just `region` of it (in document pixels, cut to the canvas), the same pixels as that part of the whole.
QImage flattenDocument(const Document& document, const QRect& region);
// The same at 16 bits a channel (Format_RGBA64_Premultiplied), for merges of 16-bit layers.
QImage flattenDocumentDeep(const Document& document);
// In floats (Format_RGBA32FPx4_Premultiplied, extended sRGB), HDR layers' light kept brighter than white: Export As ›
// OpenEXR.
QImage flattenDocumentHdr(const Document& document);
// Some visible layer is HDR.
bool hasHdrLayers(const Document& document);
// Whether any layer keeps 16 bits a channel.
bool hasDeepLayers(const Document& document);

} // namespace pe
