#pragma once

#include "document/Selection.h"

#include "document/BlendMode.h"

#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QPointF>
#include <QSet>
#include <QSizeF>
#include <QString>
#include <QUuid>
#include <memory>
#include <optional>

namespace pe {

enum class Sampling { Nearest, Smooth, High };
QString samplingName(Sampling sampling);
std::optional<Sampling> samplingFromName(const QString& name);

// Unrotated bounds in document pixels; rotation is clockwise, in degrees, around their center
// (LayerTransform.swift).
struct LayerTransform {
    QPointF origin;
    QSizeF size;
    double rotation = 0;
    bool flipX = false;
    bool flipY = false;
    Sampling sampling = Sampling::High;

    QPointF center() const { return origin + QPointF(size.width() / 2, size.height() / 2); }
    bool isValid() const;
    friend bool operator==(const LayerTransform&, const LayerTransform&) = default;
};

// A layer's raster mask: 8-bit grayscale, white shows the layer. Covers the layer's own pixels.
struct LayerMask {
    QImage pixels; // Format_Grayscale8.
    bool enabled = true;
    // Where the mask sits on the document once moved apart from its layer; none while it covers the layer's own
    // pixel grid (and follows every change to it).
    std::optional<LayerTransform> placement;
    // Linked, layer and mask move together; unlinked, each transforms on its own, as in Photoshop.
    bool linked = true;
    friend bool operator==(const LayerMask&, const LayerMask&) = default;
};

// Two placements that put the same pixels in the same place (within a hundredth of a pixel).
bool samePlacement(const LayerTransform& a, const LayerTransform& b);
// Where a layer's mask sits once the layer moves from `before` to `after`: carried along when linked (still covering
// the layer, or its own placement moved the same way); left where it was on the document when unlinked.
std::optional<LayerTransform> maskPlacementFollowing(const LayerMask& mask, const LayerTransform& before, const LayerTransform& after);
// Moves a layer, its mask following as maskPlacementFollowing says.
void moveLayer(struct Layer& layer, const LayerTransform& to);
// Where a layer's mask sits on the document: its own placement, or the layer's.
const LayerTransform& maskTransform(const struct Layer& layer);
// What a mask shows past its pixels once placed apart: white or black, whichever most of its edge is.
int maskBackground(const QImage& pixels);

struct Document;

// One entry in the layer stack (EditorSession.swift, ImageLayer). Folders are layers with isGroup set and no
// pixels. Fields this port doesn't edit yet (adjustment, text, effects, shape, gif, movie, mask placement ...)
// are kept verbatim in `extra`, together with the files they name, so opening and saving never loses them.
struct Layer {
    QUuid id;
    QString name;
    bool visible = true;
    bool isGroup = false;
    QUuid parentID;     // Null at the root.
    double opacity = 1;
    BlendMode blendMode = BlendMode::Normal;
    LayerTransform transform;
    QImage image;       // Premultiplied RGBA (8 or 16 bits a channel). Null for blank layers, folders, adjustments.
    std::optional<LayerMask> mask;
    QUuid maskSourceID; // Clipping mask base; null for none.

    QJsonObject extra;                   // Manifest fields not modelled above.
    QMap<QString, QByteArray> extraFiles; // Files in images/ that `extra` refers to, by file name.
    // The image a shape or text layer's source drew (its cache key): once the pixels change some other way the layer
    // is plain pixels (see liveShape, liveText). Not saved.
    qint64 liveImageKey = 0;
    // An HDR layer's picture as OpenEXR (Hdr.h), shared, while `image` is still the copy shown from it: once the pixels
    // change some other way the layer is plain pixels.
    std::shared_ptr<const QByteArray> hdr;
    qint64 hdrImageKey = 0;
    bool isHdr() const { return hdr && !image.isNull() && image.cacheKey() == hdrImageKey; }
    // A smart object (SmartObject.h): a whole document embedded in the layer, which `image` is the picture of, drawn
    // at the contents' own size so moving, scaling and turning the layer never loses detail. Layers sharing contents
    // (the same Document::id) are instances of one smart object: editing it changes them all. Once the pixels change
    // some other way the layer is plain pixels, as for shapes and HDR.
    std::shared_ptr<const Document> smart;
    qint64 smartImageKey = 0;
    bool isSmartObject() const { return smart && !image.isNull() && image.cacheKey() == smartImageKey; }

    bool hasAdjustment() const { return extra.contains(QStringLiteral("adjustment")); }
    bool hasText() const { return extra.contains(QStringLiteral("text")); }   // Editable text.
    bool hasShape() const { return extra.contains(QStringLiteral("shape")); }
    // Same values; images compare by their shared data first, so an unchanged layer compares quickly.
    friend bool operator==(const Layer&, const Layer&) = default;
};

struct Guide {
    QUuid id;
    Qt::Orientation axis = Qt::Horizontal;
    double position = 0;
    friend bool operator==(const Guide&, const Guide&) = default;
};

// A whole project (EditorSession.swift, CanvasDocument). A value: copying is cheap because images are shared
// until written, which is what undo relies on.
struct Document {
    QUuid id = QUuid::createUuid();
    int width = 0;
    int height = 0;
    double resolution = 72;
    QList<Layer> layers; // Bottom to top.
    QList<Guide> guides;
    QUuid activeLayerID;
    QJsonObject extra;   // Top-level manifest fields not modelled above.
    // Part of the document so undo covers selection changes; not saved.
    std::optional<Selection> selection;

    friend bool operator==(const Document&, const Document&) = default;

    QSize size() const { return QSize(width, height); }
    int indexOf(const QUuid& layerID) const;
    const Layer* layer(const QUuid& layerID) const;
    Layer* layer(const QUuid& layerID);
    // Children of a folder (or of the root for a null id), bottom to top.
    QList<int> childIndexes(const QUuid& parentID) const;
    // Hidden itself or inside a hidden folder.
    bool isEffectivelyVisible(const Layer& layer) const;
    // Every folder inside `folderID`, at any depth, and the layers in them.
    QSet<QUuid> descendantIDs(const QUuid& folderID) const;
};

// One row of the Layers panel: a layer, how deep in folders it sits, and whether it shows on the canvas (its own
// eye, its folders', and a clipped layer's base all count) (LayerHierarchy.entries).
struct LayerEntry {
    int index = -1; // In Document::layers.
    int depth = 0;
    bool visible = true;
};
// Top to bottom when `topFirst`, as the panel lists them; collapsed folders' contents are left out.
QList<LayerEntry> layerEntries(const Document& document, bool topFirst, const QSet<QUuid>& collapsed = {});

namespace DocumentLimits {
constexpr int maxSide = 30000;
constexpr qint64 maxSurfacePixels = 200000000; // A flattened image, as export makes one.
constexpr int maxLayers = 10000;
constexpr int maxGroupDepth = 64;
constexpr int maxGuides = 1000;
constexpr qint64 maxManifestBytes = 4 * 1024 * 1024;
constexpr qint64 maxAssetBytes = 512LL * 1024 * 1024;
// Total raster one document may hold, every layer and mask summed (DocumentLimits.swift): a quarter of the computer's
// memory at 4 bytes a pixel, never less than one surface and never more than 800 megapixels.
qint64 documentPixelBudget();
// What `document` already holds toward it.
qint64 usedPixels(const Document& document);
// What's left for an import, never below zero.
qint64 remainingPixels(const Document* document);
} // namespace DocumentLimits

} // namespace pe
