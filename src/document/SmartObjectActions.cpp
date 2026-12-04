// Smart objects on the session (SmartObject.h): converting layers into one, edits coming back from the contents' tab,
// rasterizing, copies with contents of their own, replacing the contents and placing files as smart objects.

#include "document/EditorSession.h"

#include "document/ImageImport.h"
#include "document/ProjectStore.h"
#include "document/ProjectWatcher.h"
#include "document/PsdImport.h"
#include "document/SmartObject.h"

#include <QFileInfo>
#include <algorithm>
#include <cmath>

namespace pe {

namespace {

QList<QUuid> ancestorsOf(const Document& document, const QUuid& id) {
    QList<QUuid> result;
    const Layer* layer = document.layer(id);
    for (QUuid parent = layer ? layer->parentID : QUuid(); !parent.isNull() && result.size() <= DocumentLimits::maxGroupDepth;) {
        result.append(parent);
        const Layer* folder = document.layer(parent);
        parent = folder ? folder->parentID : QUuid();
    }
    result.append(QUuid());
    return result;
}

QString tooDeepMessage() {
    return EditorSession::tr("Smart objects can sit at most %1 deep inside one another.").arg(SmartObject::maxDepth);
}

} // namespace

bool EditorSession::canConvertToSmartObject() const {
    return document_ && canEditLayers() && activeLayer() && !brush_ && !warp_ && !adjustment_;
}

void EditorSession::convertToSmartObject() {
    if (!canConvertToSmartObject()) return;
    commitTransform();
    finishOpacityEdit();
    const Document& document = *document_;
    const QSet<QUuid> selected = selectedLayerIDs();
    // A selected folder carries its subtree; selected layers inside it go with it.
    QSet<QUuid> roots;
    for (const QUuid& id : selected) {
        if (!document.layer(id)) continue;
        bool inside = false;
        for (const QUuid& ancestor : ancestorsOf(document, id))
            if (!ancestor.isNull() && selected.contains(ancestor)) inside = true;
        if (!inside) roots.insert(id);
    }
    QList<QUuid> ordered;
    for (const Layer& layer : document.layers)
        if (roots.contains(layer.id)) ordered.append(layer.id);
    if (ordered.isEmpty()) return;

    const auto packed = SmartObject::pack(document, roots);
    if (!packed) {
        emit actionRefused(tr("Can’t Make a Smart Object"),
                           tr("These layers reach too far to hold in one smart object: at most %1 pixels a side.").arg(DocumentLimits::maxSide));
        return;
    }
    if (SmartObject::nestingDepth(packed->contents) >= SmartObject::maxDepth) {
        emit actionRefused(tr("Can’t Make a Smart Object"), tooDeepMessage());
        return;
    }
    QSet<QUuid> removed = roots;
    for (const QUuid& id : roots) removed |= document.descendantIDs(id);

    // The innermost folder holding them all, and where the topmost of them sits in it.
    QUuid parent;
    for (const QUuid& candidate : ancestorsOf(document, ordered.first())) {
        bool common = true;
        for (const QUuid& id : ordered) common = common && ancestorsOf(document, id).contains(candidate);
        if (common) {
            parent = candidate;
            break;
        }
    }
    QSet<QUuid> branches;
    for (const QUuid& id : ordered) {
        QUuid branch = id;
        while (true) {
            const Layer* layer = document.layer(branch);
            if (!layer || layer->parentID == parent) break;
            branch = layer->parentID;
        }
        branches.insert(branch);
    }
    int highest = -1;
    for (int i = 0; i < document.layers.size(); ++i)
        if (branches.contains(document.layers[i].id) || roots.contains(document.layers[i].id)) highest = i;

    // Named after the topmost of the layers, as in Photoshop.
    QString name;
    for (auto it = document.layers.crbegin(); it != document.layers.crend() && name.isEmpty(); ++it)
        if (roots.contains(it->id)) name = it->name;
    Layer smart = SmartObject::makeLayer(std::make_shared<const Document>(packed->contents), name, QRectF(packed->bounds));
    smart.parentID = parent;

    QList<Layer> layers;
    qsizetype insertion = 0;
    for (int i = 0; i < document.layers.size(); ++i) {
        const Layer& layer = document.layers[i];
        if (removed.contains(layer.id)) continue;
        layers.append(layer);
        if (i <= highest) ++insertion;
    }
    layers.insert(std::min(insertion, layers.size()), smart);
    // Layers clipped to one that went inside clip to the smart object now.
    for (Layer& layer : layers)
        if (removed.contains(layer.maskSourceID)) layer.maskSourceID = smart.id;
    releaseDetachedClipping(layers);
    if (!parent.isNull()) collapsed_.remove(parent);
    edit(QStringLiteral("Convert to Smart Object"), [&](Document& doc) {
        doc.layers = layers;
        doc.activeLayerID = smart.id;
    });
    selected_ = {smart.id};
    emit activeLayerChanged();
}

const Layer* EditorSession::smartObjectLayer() const {
    const Layer* layer = activeLayer();
    if (!layer || !layer->isSmartObject() || selectedLayerIDs().size() > 1) return nullptr;
    return layer;
}

bool EditorSession::updateSmartObject(const QUuid& contentID, const Document& contents) {
    if (!document_ || contentID.isNull()) return false;
    const bool held = std::any_of(document_->layers.cbegin(), document_->layers.cend(), [&](const Layer& layer) {
        return layer.isSmartObject() && layer.smart->id == contentID;
    });
    if (!held) return false;
    auto stored = std::make_shared<Document>(contents);
    stored->id = contentID;
    stored->selection.reset(); // Session-only, as in any saved project.
    const std::shared_ptr<const Document> shared = stored;
    commitTransform();
    finishOpacityEdit();
    edit(QStringLiteral("Edit Smart Object"), [&](Document& doc) {
        for (Layer& layer : doc.layers)
            if (layer.isSmartObject() && layer.smart->id == contentID) SmartObject::replaceContents(layer, shared);
    });
    return true;
}

void EditorSession::rasterizeSmartObject() {
    if (!document_) return;
    QSet<QUuid> targets = selectedLayerIDs();
    targets.insert(document_->activeLayerID);
    commitTransform();
    finishOpacityEdit();
    edit(QStringLiteral("Rasterize Layer"), [&](Document& doc) {
        for (Layer& layer : doc.layers)
            if (targets.contains(layer.id) && layer.smart) {
                layer.smart.reset();
                layer.smartImageKey = 0;
            }
    });
}

void EditorSession::newSmartObjectViaCopy() {
    const Layer* source = smartObjectLayer();
    if (!source || document_->layers.size() >= DocumentLimits::maxLayers) return;
    commitTransform();
    finishOpacityEdit();
    Layer copy = *source;
    copy.id = QUuid::createUuid();
    copy.name = source->name + QStringLiteral(" copy");
    copy.smart = SmartObject::independentCopy(*source->smart);
    const int index = document_->indexOf(source->id);
    edit(QStringLiteral("New Smart Object via Copy"), [&](Document& doc) {
        doc.layers.insert(index + 1, copy);
        adoptClipping(copy.id, doc.layers);
        releaseDetachedClipping(doc.layers);
        doc.activeLayerID = copy.id;
    });
    selected_ = {copy.id};
    emit activeLayerChanged();
}

bool EditorSession::replaceSmartObjectContents(const Document& contents) {
    const Layer* layer = smartObjectLayer();
    if (!layer || contents.width < 1 || contents.height < 1) return false;
    if (SmartObject::nestingDepth(contents) >= SmartObject::maxDepth) {
        emit actionRefused(tr("Can’t Replace Contents"), tooDeepMessage());
        return false;
    }
    const QUuid contentID = layer->smart->id;
    auto stored = std::make_shared<Document>(contents);
    stored->id = contentID;
    stored->selection.reset();
    const std::shared_ptr<const Document> shared = stored;
    commitTransform();
    finishOpacityEdit();
    return edit(QStringLiteral("Replace Contents"), [&](Document& doc) {
        for (Layer& each : doc.layers)
            if (each.isSmartObject() && each.smart->id == contentID) SmartObject::replaceContents(each, shared);
    });
}

void EditorSession::placeEmbedded(const Document& contents, const QString& name, std::optional<QPointF> center) {
    if (contents.width < 1 || contents.height < 1) return;
    if (SmartObject::nestingDepth(contents) >= SmartObject::maxDepth) {
        emit actionRefused(tr("Can’t Place This File"), tooDeepMessage());
        return;
    }
    // Each placement is a smart object of its own, even of the same file.
    auto stored = std::make_shared<Document>(contents);
    stored->id = QUuid::createUuid();
    stored->selection.reset();
    const std::shared_ptr<const Document> shared = stored;
    lastImportWasRaw_ = false;
    if (!document_) {
        Layer layer = SmartObject::makeLayer(shared, name, QRectF(0, 0, contents.width, contents.height));
        Document doc;
        doc.width = contents.width;
        doc.height = contents.height;
        doc.resolution = contents.resolution;
        doc.layers.append(layer);
        doc.activeLayerID = layer.id;
        resetEditing();
        collapsed_.clear();
        document_ = std::move(doc);
        history_ = History();
        savedPosition_ = -1; // A new, unsaved document made from the file.
        filePath_.clear();
        emit fileChanged();
        emit documentChanged();
        return;
    }
    if (document_->layers.size() >= DocumentLimits::maxLayers) return;
    commitTransform();
    finishOpacityEdit();
    // Fitted inside the canvas when it's larger, as Photoshop places files.
    const double fit = std::min({1.0, double(document_->width) / contents.width, double(document_->height) / contents.height});
    const QSizeF size(contents.width * fit, contents.height * fit);
    const QPointF middle = center.value_or(QPointF(document_->width / 2.0, document_->height / 2.0));
    QPointF origin = middle - QPointF(size.width() / 2, size.height() / 2);
    if (fit == 1.0) origin = QPointF(std::floor(origin.x()), std::floor(origin.y()));
    Layer layer = SmartObject::makeLayer(shared, name, QRectF(origin, size));
    if (const Layer* active = activeLayer()) layer.parentID = active->isGroup ? active->id : active->parentID;
    if (!layer.parentID.isNull()) collapsed_.remove(layer.parentID);
    edit(QStringLiteral("Place Embedded"), [&](Document& doc) {
        doc.layers.insert(newLayerIndex(doc), layer);
        adoptClipping(layer.id, doc.layers);
        doc.activeLayerID = layer.id;
    });
    selected_ = {layer.id};
    emit activeLayerChanged();
}

std::optional<Document> EditorSession::readEmbeddable(const QString& path, QString& error) {
    const QFileInfo info(path);
    if (info.isDir()) {
        ProjectStore::LoadResult loaded = ProjectStore::load(path);
        if (!loaded.document) error = loaded.error;
        return loaded.document;
    }
    if (PsdImport::matches(path)) {
        PsdImport::Result read = PsdImport::read(path, DocumentLimits::documentPixelBudget());
        if (read.boards.isEmpty()) {
            error = read.error.isEmpty() ? tr("The Photoshop file couldn’t be read.") : read.error;
            return std::nullopt;
        }
        Document contents = read.boards.first().document;
        contents.id = QUuid::createUuid();
        return contents;
    }
    ImageImport::Result decoded = ImageImport::decode(path, std::nullopt, DocumentLimits::documentPixelBudget());
    if (decoded.pictures.isEmpty()) {
        error = decoded.error.isEmpty() ? tr("The file couldn’t be read.") : decoded.error;
        return std::nullopt;
    }
    const double resolution = decoded.resolution.value_or(72);
    if (decoded.pictures.size() == 1) return SmartObject::fromImage(decoded.pictures.first().image, decoded.pictures.first().name, resolution);
    // Several pictures (a PDF's pages): each a layer, centered on a canvas holding the largest.
    QSize canvas;
    for (const ImageImport::Picture& picture : decoded.pictures) canvas = canvas.expandedTo(picture.image.size());
    Document contents = SmartObject::fromImage(decoded.pictures.first().image, decoded.pictures.first().name, resolution);
    contents.width = canvas.width();
    contents.height = canvas.height();
    contents.layers.clear();
    for (const ImageImport::Picture& picture : decoded.pictures) {
        Document one = SmartObject::fromImage(picture.image, picture.name, resolution);
        Layer layer = one.layers.first();
        layer.transform.origin = QPointF((canvas.width() - picture.image.width()) / 2, (canvas.height() - picture.image.height()) / 2);
        contents.layers.append(layer);
    }
    contents.activeLayerID = contents.layers.last().id;
    return contents;
}

void EditorSession::openContents(const Document& contents) {
    waitForSave();
    watcher_->watch(QString());
    resetEditing();
    collapsed_.clear();
    document_ = contents;
    if ((document_->activeLayerID.isNull() || !document_->layer(document_->activeLayerID)) && !document_->layers.isEmpty())
        document_->activeLayerID = document_->layers.last().id;
    history_ = History();
    savedPosition_ = history_.position();
    filePath_.clear();
    emit fileChanged();
    emit documentChanged();
}

void EditorSession::markSaved() {
    if (!document_) return;
    savedPosition_ = history_.position();
    emit fileChanged();
}

} // namespace pe
