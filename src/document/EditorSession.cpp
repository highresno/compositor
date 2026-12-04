#include "document/EditorSession.h"
#include "document/Artboard.h"
#include "document/Hdr.h"

#include <QPainter>

#include "document/Flatten.h"
#include "document/Gif.h"
#include "document/ImageImport.h"
#include "document/ProjectWatcher.h"
#include "document/ProjectStore.h"

#include <QFile>
#include <QFileInfo>
#include <QtConcurrent/QtConcurrentRun>
#include <QImageReader>
#include <QImageWriter>
#include <cmath>

namespace pe {

EditorSession::EditorSession(QObject* parent) : QObject(parent) {
    // An open project follows what others write to it: reloaded at once, or asked about when there's unsaved work.
    watcher_ = new ProjectWatcher(this);
    connect(watcher_, &ProjectWatcher::changedOnDisk, this, [this] {
        if (!document_ || filePath_.isEmpty() || isSaving()) return;
        if (isModified()) emit externalChange();
        else reloadFromDisk();
    });
    // A pending gradient follows the palette.
    connect(this, &EditorSession::paletteChanged, this, &EditorSession::refreshGradient);
}

void EditorSession::newDocument(int width, int height, double resolution, std::optional<QColor> background) {
    Document doc;
    doc.width = width;
    doc.height = height;
    doc.resolution = resolution;
    Layer layer;
    layer.id = QUuid::createUuid();
    layer.name = background ? QStringLiteral("Background") : QStringLiteral("Layer 1");
    layer.transform.origin = QPointF(0, 0);
    layer.transform.size = QSizeF(width, height);
    if (background) {
        layer.image = QImage(width, height, QImage::Format_RGBA8888_Premultiplied);
        layer.image.fill(*background);
    }
    doc.layers.append(layer);
    doc.activeLayerID = layer.id;
    resetEditing();
    collapsed_.clear();
    document_ = std::move(doc);
    history_ = History();
    savedPosition_ = history_.position();
    filePath_.clear();
    emit fileChanged();
    emit documentChanged();
}

QString EditorSession::open(const QString& packagePath) {
    ProjectStore::LoadResult result = ProjectStore::load(packagePath);
    if (!result.document) return result.error;
    resetEditing();
    collapsed_.clear();
    document_ = std::move(result.document);
    if (document_->activeLayerID.isNull() && !document_->layers.isEmpty()) document_->activeLayerID = document_->layers.last().id;
    history_ = History();
    savedPosition_ = history_.position();
    resetAutosave();
    filePath_ = packagePath;
    watcher_->watch(packagePath);
    emit fileChanged();
    emit documentChanged();
    return {};
}

void EditorSession::openRestored(Document document, const QString& packagePath) {
    waitForSave();
    resetEditing();
    collapsed_.clear();
    document_ = std::move(document);
    if (document_->activeLayerID.isNull() && !document_->layers.isEmpty()) document_->activeLayerID = document_->layers.last().id;
    history_ = History();
    savedPosition_ = -1; // Unsaved until Save writes it over the project.
    resetAutosave();
    filePath_ = packagePath;
    watcher_->watch(QFileInfo(packagePath).isDir() ? packagePath : QString());
    emit fileChanged();
    emit documentChanged();
}

void EditorSession::resetAutosave() {
    ++autosaveGeneration_;
    autosavedPosition_ = -1;
    autosaveDirtySince_.invalidate();
    autosaveBlobs_.clear();
}

bool EditorSession::autosaveIfDue(qint64 intervalMs, int keep, const QString& workFolder) {
    const QString archive = Autosave::archivePathFor(filePath_);
    const int position = history_.position();
    if (!document_ || archive.isEmpty() || !isModified() || position == autosavedPosition_) {
        autosaveDirtySince_.invalidate();
        return false;
    }
    if (!autosaveDirtySince_.isValid()) autosaveDirtySince_.start();
    if (autosaveDirtySince_.elapsed() < intervalMs) return false;
    // Not in the middle of something: the backup is of finished steps only.
    if (autosaveWatcher_ || saveWatcher_ || isPainting() || transform_ || editStart_ || editDepth_ > 0 || textDraft_ || pixelMove_)
        return false;
    const Document snapshot = savable();
    const QHash<qint64, QString> known = autosaveBlobs_;
    const int generation = autosaveGeneration_;
    autosaveWatcher_ = new QFutureWatcher<Autosave::WriteResult>(this);
    connect(autosaveWatcher_, &QFutureWatcher<Autosave::WriteResult>::finished, this, [this, position, generation] {
        QFutureWatcher<Autosave::WriteResult>* watcher = std::exchange(autosaveWatcher_, nullptr);
        if (!watcher) return;
        watcher->deleteLater();
        const Autosave::WriteResult result = watcher->result();
        if (generation == autosaveGeneration_) {
            autosaveDirtySince_.invalidate();
            if (result.error.isEmpty()) {
                autosavedPosition_ = position;
                autosaveBlobs_ = result.blobs;
            } else {
                autosaveBlobs_.clear(); // The next try encodes everything afresh.
            }
        }
        emit autosaveFinished(result.error);
    });
    autosaveWatcher_->setFuture(QtConcurrent::run([snapshot, known, archive, keep, workFolder] {
        const auto encodeAndWrite = [&](const QHash<qint64, QString>& reuse) {
            ProjectStore::Package package;
            if (const QString error = ProjectStore::encode(snapshot, package, [&](qint64 key) { return reuse.contains(key); });
                !error.isEmpty())
                return Autosave::WriteResult{error, {}, {}};
            return Autosave::write(package, archive, keep, workFolder, reuse);
        };
        Autosave::WriteResult result = encodeAndWrite(known);
        // The .comp1 changed under us (another copy of the app, or it was deleted): once more, encoding everything.
        if (!result.error.isEmpty() && !known.isEmpty()) result = encodeAndWrite({});
        return result;
    }));
    return true;
}

void EditorSession::waitForAutosave() {
    if (autosaveWatcher_) autosaveWatcher_->waitForFinished();
}

QString EditorSession::reloadFromDisk() {
    if (filePath_.isEmpty()) return QStringLiteral("The project hasn't been saved.");
    ProjectStore::LoadResult result = ProjectStore::load(filePath_);
    // Half written or mid-sync: the open document stays, and the next change is checked afresh.
    if (!result.document) return result.error;
    const QUuid active = document_ ? document_->activeLayerID : QUuid();
    const QSet<QUuid> selected = selected_;
    const QSet<QUuid> collapsed = collapsed_;
    resetEditing();
    document_ = std::move(result.document);
    QSet<QUuid> ids;
    for (const Layer& layer : document_->layers) ids.insert(layer.id);
    collapsed_ = collapsed & ids;
    if (ids.contains(active)) {
        document_->activeLayerID = active;
        selected_ = (selected & ids) | QSet<QUuid>{active};
    } else if (document_->activeLayerID.isNull() && !document_->layers.isEmpty()) {
        document_->activeLayerID = document_->layers.last().id;
    }
    history_ = History();
    savedPosition_ = history_.position();
    resetAutosave();
    watcher_->remember();
    emit fileChanged();
    emit documentChanged();
    emit activeLayerChanged();
    return {};
}

QString EditorSession::save(const QString& packagePath) {
    waitForSave();
    endBrushStroke();
    commitTransform();
    finishOpacityEdit();
    if (!document_) return QStringLiteral("There is nothing to save.");
    const QString path = packagePath.isEmpty() ? filePath_ : packagePath;
    if (path.isEmpty()) return QStringLiteral("Choose where to save the project.");
    watcher_->setPaused(true);
    const QString error = ProjectStore::save(savable(), path);
    watcher_->setPaused(false);
    if (!error.isEmpty()) return error;
    if (watcher_->path() != path) watcher_->watch(path);
    else watcher_->remember();
    filePath_ = path;
    savedPosition_ = history_.position();
    emit fileChanged();
    return {};
}

// The document as it's written: a GIF layer's painted frame kept with its frames.
Document EditorSession::savable() const {
    Document doc = *document_;
    for (Layer& layer : doc.layers)
        if (Gif::isAnimated(layer)) Gif::storeSelected(layer);
    return doc;
}

QString EditorSession::saveInBackground(const QString& packagePath) {
    // One save at a time: the next one starts from what the last one left.
    waitForSave();
    endBrushStroke();
    commitTransform();
    finishOpacityEdit();
    if (!document_) return QStringLiteral("There is nothing to save.");
    const QString path = packagePath.isEmpty() ? filePath_ : packagePath;
    if (path.isEmpty()) return QStringLiteral("Choose where to save the project.");
    // Layers' images are shared, not copied: the copy is cheap and editing goes on with its own.
    const Document snapshot = savable();
    const int position = history_.position();
    watcher_->setPaused(true);
    saveWatcher_ = new QFutureWatcher<QString>(this);
    const auto finish = [this, path, position] {
        QFutureWatcher<QString>* watcher = saveWatcher_;
        if (!watcher) return;
        saveWatcher_ = nullptr;
        watcher->disconnect(this);
        watcher->deleteLater();
        const QString error = watcher->result();
        watcher_->setPaused(false);
        if (error.isEmpty()) {
            if (watcher_->path() != path) watcher_->watch(path);
            else watcher_->remember();
            filePath_ = path;
            savedPosition_ = position;
            emit fileChanged();
        }
        emit saveFinished(error);
    };
    connect(saveWatcher_, &QFutureWatcher<QString>::finished, this, finish);
    finishSave_ = finish;
    saveWatcher_->setFuture(QtConcurrent::run([snapshot, path] { return ProjectStore::save(snapshot, path); }));
    return {};
}

EditorSession::~EditorSession() {
    // A save in flight finishes writing its file.
    if (saveWatcher_) saveWatcher_->waitForFinished();
    if (autosaveWatcher_) autosaveWatcher_->waitForFinished();
}

void EditorSession::waitForSave() {
    if (!saveWatcher_) return;
    saveWatcher_->waitForFinished();
    // Deliver the outcome now rather than on the next turn of the event loop.
    const auto finish = std::exchange(finishSave_, nullptr);
    if (finish) finish();
}

void EditorSession::close() {
    waitForSave();
    watcher_->watch(QString());
    resetEditing();
    collapsed_.clear();
    document_.reset();
    history_ = History();
    filePath_.clear();
    savedPosition_ = 0;
    resetAutosave();
    emit fileChanged();
    emit documentChanged();
}

QString EditorSession::importImage(const QString& path, std::optional<QPointF> center, const RawDevelop::Settings* raw) {
    if (QFileInfo(path).suffix().compare(QLatin1String("gif"), Qt::CaseInsensitive) == 0) {
        QFile file(path);
        if (file.size() <= DocumentLimits::maxAssetBytes && file.open(QIODevice::ReadOnly)) {
            QString error;
            if (std::optional<Layer> animated = Gif::makeLayer(file.readAll(), QFileInfo(path).completeBaseName(), &error)) {
                lastImportWasRaw_ = false;
                if (!document_) {
                    Document doc;
                    doc.width = animated->image.width();
                    doc.height = animated->image.height();
                    doc.layers.append(*animated);
                    doc.activeLayerID = animated->id;
                    importDocument(doc, animated->name);
                    return {};
                }
                edit(QStringLiteral("Import"), [&](Document& doc) {
                    const QPointF middle = center.value_or(QPointF(doc.width / 2.0, doc.height / 2.0));
                    animated->transform.origin = QPointF(std::floor(middle.x() - animated->image.width() / 2.0),
                                                         std::floor(middle.y() - animated->image.height() / 2.0));
                    if (const Layer* active = doc.layer(doc.activeLayerID)) animated->parentID = active->isGroup ? active->id : active->parentID;
                    doc.layers.append(*animated);
                    doc.activeLayerID = animated->id;
                });
                return {};
            }
            if (!error.isEmpty()) return QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), error);
        }
    }
    const std::optional<QSizeF> fitting = document_ ? std::optional(QSizeF(document_->width, document_->height)) : std::nullopt;
    const ImageImport::Result imported = ImageImport::decode(path, fitting, DocumentLimits::remainingPixels(document_ ? &*document_ : nullptr), raw);
    if (!imported.error.isEmpty()) return QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), imported.error);
    lastImportWasRaw_ = imported.isRaw;
    lastImportCmyk_ = imported.cmykProfile;

    const auto makeLayer = [](const ImageImport::Picture& picture) {
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.name = picture.name;
        layer.image = picture.image;
        layer.transform.size = QSizeF(picture.image.width(), picture.image.height());
        if (picture.hdr) {
            layer.hdr = picture.hdr;
            layer.hdrImageKey = layer.image.cacheKey();
        }
        return layer;
    };
    QList<ImageImport::Picture> pictures = imported.pictures;
    if (!document_) {
        // The top picture (a PDF's first page) sets the canvas; the rest are centered on it.
        const QImage& top = pictures.last().image;
        Document doc;
        doc.width = top.width();
        doc.height = top.height();
        if (imported.resolution) doc.resolution = *imported.resolution;
        for (const ImageImport::Picture& picture : pictures) {
            Layer layer = makeLayer(picture);
            layer.transform.origin = QPointF(std::floor((doc.width - picture.image.width()) / 2.0),
                                             std::floor((doc.height - picture.image.height()) / 2.0));
            doc.layers.append(layer);
            doc.activeLayerID = layer.id;
        }
        resetEditing();
        collapsed_.clear();
        document_ = std::move(doc);
        history_ = History();
        savedPosition_ = -1; // A new, unsaved document made from the image.
        filePath_.clear();
        emit fileChanged();
        emit documentChanged();
        return {};
    }
    edit(QStringLiteral("Import"), [&](Document& doc) {
        const QPointF middle = center.value_or(QPointF(doc.width / 2.0, doc.height / 2.0));
        // Into the active layer's folder, or into the active folder itself.
        QUuid parent;
        if (const Layer* active = doc.layer(doc.activeLayerID)) parent = active->isGroup ? active->id : active->parentID;
        for (const ImageImport::Picture& picture : pictures) {
            Layer layer = makeLayer(picture);
            layer.transform.origin = QPointF(std::floor(middle.x() - picture.image.width() / 2.0),
                                             std::floor(middle.y() - picture.image.height() / 2.0));
            layer.parentID = parent;
            doc.layers.append(layer);
            doc.activeLayerID = layer.id;
        }
    });
    return {};
}

void EditorSession::importDocument(const Document& source, const QString& name, std::optional<QPointF> center, const QString& label) {
    lastImportWasRaw_ = false;
    if (!document_) {
        resetEditing();
        collapsed_.clear();
        document_ = source;
        history_ = History();
        savedPosition_ = -1; // A new, unsaved document made from the file.
        filePath_.clear();
        emit fileChanged();
        emit documentChanged();
        return;
    }
    edit(label.isEmpty() ? QStringLiteral("Import Photoshop File") : label, [&](Document& doc) {
        const QPointF middle = center.value_or(QPointF(doc.width / 2.0, doc.height / 2.0));
        const QPointF shift(std::floor(middle.x() - source.width / 2.0), std::floor(middle.y() - source.height / 2.0));
        Layer folder;
        folder.id = QUuid::createUuid();
        folder.isGroup = true;
        folder.name = name.trimmed().isEmpty() ? QStringLiteral("Photoshop") : name;
        folder.transform.size = QSizeF(doc.width, doc.height);
        if (const Layer* active = doc.layer(doc.activeLayerID)) folder.parentID = active->isGroup ? active->id : active->parentID;
        doc.layers.append(folder);
        for (Layer layer : source.layers) {
            if (layer.parentID.isNull()) layer.parentID = folder.id;
            const bool covers = layer.isGroup || layer.image.isNull();
            if (layer.mask) {
                // A folder's or blank layer's mask was on the file's canvas; it stays there, wherever that lands.
                if (!layer.mask->placement && covers) {
                    LayerTransform placement;
                    placement.size = QSizeF(source.width, source.height);
                    layer.mask->placement = placement;
                }
                if (layer.mask->placement) layer.mask->placement->origin += shift;
            }
            if (covers) {
                // A folder's vector mask and artboard frame are on the file's canvas: moved with it.
                const auto mask = vectorMask(layer);
                const bool maskOn = vectorMaskEnabled(layer);
                layer.transform.origin = QPointF();
                layer.transform.size = QSizeF(doc.width, doc.height);
                if (mask) setVectorMask(layer, mask->mapped(QTransform::fromTranslate(shift.x(), shift.y())), maskOn);
                if (auto board = artboard(layer)) {
                    board->rect.translate(shift);
                    setArtboard(layer, board);
                }
            } else {
                layer.transform.origin += shift;
            }
            doc.layers.append(layer);
        }
        doc.activeLayerID = folder.id;
    });
}

QString EditorSession::exportPng(const QString& path) const {
    if (!document_) return QStringLiteral("There is nothing to export.");
    QImage flat = flattenDocument(*document_).convertToFormat(QImage::Format_RGBA8888);
    const int dpm = int(std::lround(document_->resolution / 0.0254));
    flat.setDotsPerMeterX(dpm);
    flat.setDotsPerMeterY(dpm);
    QImageWriter writer(path, "png");
    if (!writer.write(flat)) return QStringLiteral("The PNG couldn't be written: %1").arg(writer.errorString());
    return {};
}

bool EditorSession::edit(const QString& label, const std::function<void(Document&)>& change) {
    if (!document_) return false;
    beginEdit(label);
    change(*document_);
    changed();
    const bool recorded = editDepth_ == 1 && editStart_ && !(*editStart_ == *document_);
    endEdit();
    return recorded;
}

void EditorSession::beginEdit(const QString& label) {
    if (!document_) return;
    if (editDepth_++ == 0) {
        editStart_ = *document_;
        editLabel_ = label;
    }
}

void EditorSession::endEdit() {
    if (editDepth_ == 0) return;
    if (--editDepth_ > 0) return;
    if (document_ && editStart_) keepHdrLight(*editStart_, *document_);
    // Edited inside one symbol instance: the others follow.
    if (document_ && editStart_ && Symbols::sync(*editStart_, *document_)) changed();
    if (document_ && editStart_ && !(*editStart_ == *document_)) {
        // Choosing a layer alone isn't a step; it rides along with the next real change.
        Document before = *editStart_;
        before.activeLayerID = document_->activeLayerID;
        if (!(before == *document_)) {
            history_.record(*editStart_, editLabel_);
            emit fileChanged();
        }
    }
    editStart_.reset();
    editLabel_.clear();
}

// HDR layers painted on in this step keep their light where the paint didn't go (BrushStroke.swift sixteenBit);
// one left with none past white is a plain 16-bit layer.
void EditorSession::keepHdrLight(const Document& before, Document& after) {
    for (Layer& layer : after.layers) {
        if (!layer.hdr || layer.isHdr()) continue;
        std::shared_ptr<const QByteArray> light;
        for (const Layer& was : before.layers)
            if (was.id == layer.id && was.isHdr() && was.hdr == layer.hdr) {
                light = Hdr::repainted(*was.hdr, was.image, layer.image);
                break;
            }
        layer.hdr = light;
        layer.hdrImageKey = light ? layer.image.cacheKey() : 0;
    }
}

void EditorSession::changed() {
    emit documentChanged();
}

void EditorSession::resetEditing() {
    if (adjustment_) {
        adjustment_.reset();
        emit adjustmentChanged();
    }
    hueTarget_.reset();
    transform_.reset();
    transformDuplicate_ = false;
    snapX_.clear();
    snapY_.clear();
    editDepth_ = 0;
    editStart_.reset();
    opacityEditLayer_ = QUuid();
    blendPreview_.reset();
    brush_.reset();
    warp_.reset();
    pixelMove_.reset();
    cloneSource_.reset();
    cloneOffset_.reset();
    lassoDraft_.reset();
    selectionMoveOrigin_.reset();
    cropRect_.reset();
    guideDrag_.reset();
    brushAnchor_.reset();
    brushPointer_.reset();
    lastBrushPoint_.reset();
    maskTarget_ = QUuid();
}

void EditorSession::undo() {
    cancelAdjustment();
    endBrushStroke();
    endSelectionMove();
    cancelLasso();
    commitTransform();
    finishOpacityEdit();
    if (!document_ || editDepth_ > 0 || !history_.canUndo()) return;
    document_ = history_.undo(*document_);
    emit documentChanged();
    emit fileChanged();
}

void EditorSession::redo() {
    cancelAdjustment();
    endBrushStroke();
    endSelectionMove();
    cancelLasso();
    commitTransform();
    finishOpacityEdit();
    if (!document_ || editDepth_ > 0 || !history_.canRedo()) return;
    document_ = history_.redo(*document_);
    emit documentChanged();
    emit fileChanged();
}

void EditorSession::setActiveLayer(const QUuid& id) {
    if (!document_ || !document_->layer(id) || document_->activeLayerID == id) return;
    // Text being typed is done once another layer is chosen.
    if (textDraft_ && textDraft_->layerID != id) finishText();
    endBrushStroke();
    commitTransform();
    finishOpacityEdit();
    blendPreview_.reset();
    document_->activeLayerID = id;
    if (!selected_.contains(id)) selected_.clear();
    if (!selectedNodes_.isEmpty()) {
        selectedNodes_.clear();
        emit vectorChanged();
    }
    if (maskTarget_ != id) maskTarget_ = QUuid();
    emit activeLayerChanged();
}

Document EditorSession::displayDocument() const {
    if (!document_) return {};
    Document shown = *document_;
    if (blendPreview_)
        if (Layer* layer = shown.layer(shown.activeLayerID)) layer->blendMode = *blendPreview_;
    // The Color Picker on an effect's color previews it on the layer.
    if (pickerEffect_ && colorPicker_ && effectsEditing_)
        if (Layer* layer = shown.layer(effectsEditing_->layerID)) {
            LayerEffects effects = layerEffects(*layer);
            effects.setColor(*pickerEffect_, colorPicker_->color());
            setLayerEffects(*layer, effects);
        }
    // Text being typed shows in the editor on the canvas, not twice.
    if (textDraft_ && !textDraft_->layerID.isNull())
        if (Layer* layer = shown.layer(textDraft_->layerID)) layer->visible = false;
    // The Color Picker on a shape's fill or stroke redraws it in the color being picked.
    if (pickerPreviewsLayer() && colorPicker_)
        if (Layer* layer = shown.layer(pickerShape_->layerID))
            if (auto style = liveShape(*layer)) {
                if (pickerShape_->fill) style->color = colorPicker_->color();
                else if (style->strokeWidth > 0) style->setStroke(style->strokeWidth, colorPicker_->color());
                layer->image = shapeImage(*style, layer->image.size());
            }
    // The Color Picker on a path's fill or stroke redraws it in the color being picked.
    if (pickerVector_ && colorPicker_ && !pickerVector_->layerID.isNull())
        if (Layer* layer = shown.layer(pickerVector_->layerID))
            if (auto object = liveVector(*layer)) {
                setVectorColor(object->style, *pickerVector_, colorPicker_->color());
                placeVector(*layer, documentPath(*layer), object->style, layer->transform);
            }
    // Points being dragged with the Node tool redraw the path as it goes.
    if (nodeDrag_)
        if (Layer* layer = shown.layer(nodeDrag_->layerID))
            if (const auto object = liveVector(*layer)) placeVector(*layer, nodeDrag_->path, object->style, layer->transform);
            else if (vectorMask(*layer)) setVectorMask(*layer, nodeDrag_->path, vectorMaskEnabled(*layer));
    if (artboardDrag_) applyArtboardDrag(shown, *artboardDrag_);
    if (brush_)
        if (Layer* layer = shown.layer(brush_->layerID())) {
            if (brush_->isMask()) {
                if (layer->mask) layer->mask->pixels = brush_->image();
            } else {
                layer->image = brush_->image();
                layer->transform = brush_->transform();
            }
        }
    // Selected pixels being moved float over what's left of their layer.
    if (pixelMove_)
        if (const int index = shown.indexOf(pixelMove_->layerID); index >= 0) {
            Layer& layer = shown.layers[index];
            const Layer original = layer;
            layer.image = pixelMove_->cleared.image;
            layer.transform = pixelMove_->cleared.transform;
            layer.mask = pixelMove_->cleared.mask;
            Layer floating;
            floating.id = pixelMove_->floatingID;
            floating.name = QStringLiteral("Floating Selection");
            floating.parentID = original.parentID;
            floating.opacity = original.opacity;
            floating.blendMode = original.blendMode;
            floating.image = pixelMove_->lifted;
            floating.transform.origin = QPointF(pixelMove_->origin + pixelMove_->offset);
            floating.transform.size = QSizeF(pixelMove_->lifted.size());
            shown.layers.insert(index + 1, floating);
            shown.selection = displayedSelection();
        }
    // A movie playing or being scrubbed shows its frame in place of the one chosen.
    if (moviePreview_)
        if (Layer* layer = shown.layer(moviePreview_->first); layer && !moviePreview_->second.isNull())
            layer->image = moviePreview_->second.convertToFormat(layer->image.isNull() ? QImage::Format_ARGB32_Premultiplied : layer->image.format());
    // Smudge and Liquify show their working copy, at canvas size, in place of the layer.
    if (warp_)
        if (Layer* layer = shown.layer(warp_->layerID())) {
            layer->image = warp_->image();
            layer->transform = LayerTransform{QPointF(0, 0), QSizeF(shown.size()), 0, false, false, Sampling::Nearest};
            if (layer->mask && !warp_->maskImage().isNull()) layer->mask->pixels = warp_->maskImage();
        }
    if (adjustment_ && !adjustment_->shown.isNull())
        if (Layer* layer = shown.layer(adjustment_->layerID); layer && layer->image.cacheKey() == adjustment_->layerKey) {
            layer->image = adjustment_->shown;
            if (adjustment_->transform) layer->transform = *adjustment_->transform;
        }
    if (transform_ && transform_->corners) {
        applyDistortPreview(shown);
    } else if (transform_) {
        if (transform_->group) {
            for (auto it = transform_->originals.cbegin(); it != transform_->originals.cend(); ++it)
                if (Layer* layer = shown.layer(it.key())) {
                    const LayerTransform moved = TransformMath::following(it.value(), transform_->box, transform_->draft);
                    if (moved.isValid()) moveLayer(*layer, moved);
                }
        } else if (Layer* layer = shown.layer(transform_->layerID)) {
            if (transform_->mask && layer->mask) layer->mask->placement = transform_->draft;
            else moveLayer(*layer, transform_->draft);
        }
    }
    // A mask viewed alone: just it, in grayscale, over the whole canvas.
    if (const QUuid alone = maskAloneLayerID(); !alone.isNull())
        if (const Layer* layer = shown.layer(alone); layer && layer->mask && !layer->mask->pixels.isNull()) {
            const LayerMask& mask = *layer->mask;
            const int edge = mask.pixels.size() == QSize(1, 1) ? qGray(mask.pixels.pixel(0, 0)) : 0;
            QImage gray(shown.size(), QImage::Format_ARGB32_Premultiplied);
            if (!gray.isNull()) {
                gray.fill(QColor(edge, edge, edge));
                {
                    QPainter painter(&gray);
                    painter.setRenderHint(QPainter::SmoothPixmapTransform);
                    painter.setTransform(layerToDocument(maskTransform(*layer), mask.pixels.size()));
                    painter.drawImage(QPointF(0, 0), mask.pixels.convertToFormat(QImage::Format_RGB32));
                }
                Layer only;
                only.id = layer->id;
                only.name = layer->name;
                only.image = gray;
                only.transform.size = QSizeF(shown.size());
                shown.layers = {only};
            }
        }
    return shown;
}

} // namespace pe
