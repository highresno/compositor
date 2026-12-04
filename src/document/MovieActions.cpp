#include "document/EditorSession.h"
#include "document/Movie.h"

#include <cmath>

namespace pe {

const Layer* EditorSession::movieLayer() const {
    const Layer* layer = activeLayer();
    return layer && !layer->isGroup && Movie::link(*layer) ? layer : nullptr;
}

void EditorSession::insertMovie(const QImage& frame, const MovieLink& link, const QString& name, std::optional<QPointF> center) {
    if (frame.isNull()) return;
    Layer layer;
    layer.id = QUuid::createUuid();
    layer.name = name.trimmed().isEmpty() ? QStringLiteral("Movie") : name;
    layer.image = frame.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    layer.transform.size = QSizeF(frame.size());
    Movie::setLink(layer, link);
    lastImportWasRaw_ = false;
    if (!document_) {
        Document doc;
        doc.width = frame.width();
        doc.height = frame.height();
        doc.layers.append(layer);
        doc.activeLayerID = layer.id;
        importDocument(doc, layer.name);
        return;
    }
    if (document_->layers.size() >= DocumentLimits::maxLayers) return;
    commitTransform();
    finishOpacityEdit();
    edit(QStringLiteral("Import"), [&](Document& doc) {
        const QPointF middle = center.value_or(QPointF(doc.width / 2.0, doc.height / 2.0));
        layer.transform.origin = QPointF(std::floor(middle.x() - frame.width() / 2.0), std::floor(middle.y() - frame.height() / 2.0));
        if (const Layer* active = doc.layer(doc.activeLayerID)) layer.parentID = active->isGroup ? active->id : active->parentID;
        doc.layers.insert(newLayerIndex(doc), layer);
        doc.activeLayerID = layer.id;
    });
    selectLayers({layer.id}, layer.id);
}

void EditorSession::selectMovieFrame(const QUuid& id, const QImage& frame, double seconds) {
    moviePreview_.reset();
    const Layer* layer = document_ ? document_->layer(id) : nullptr;
    auto link = layer ? Movie::link(*layer) : std::nullopt;
    if (!link || frame.isNull()) {
        emit canvasPreviewChanged();
        return;
    }
    link->seconds = std::clamp(seconds, 0.0, link->duration);
    edit(QStringLiteral("Select Movie Frame"), [&](Document& doc) {
        Layer* target = doc.layer(id);
        // The frame fills the layer's box as the first did, wherever it's been moved or scaled.
        target->image = frame.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        Movie::setLink(*target, link);
    });
}

void EditorSession::grabMovieFrame(const QUuid& id) {
    clearMoviePreview();
    const Layer* layer = document_ ? document_->layer(id) : nullptr;
    const auto link = layer ? Movie::link(*layer) : std::nullopt;
    if (!link || layer->image.isNull() || document_->layers.size() >= DocumentLimits::maxLayers) return;
    if (qint64(layer->image.width()) * layer->image.height() > DocumentLimits::remainingPixels(&*document_)) {
        emit paintRefused(tr("The frame doesn’t fit in this project’s memory budget."));
        return;
    }
    Layer still = *layer;
    still.id = QUuid::createUuid();
    still.name = QStringLiteral("%1 · %2").arg(layer->name, Movie::timeText(link->seconds));
    still.mask.reset();
    still.maskSourceID = {};
    still.extra = {};
    still.extraFiles = {};
    still.liveImageKey = 0;
    still.opacity = 1;
    still.blendMode = BlendMode::Normal;
    still.visible = true;
    commitTransform();
    edit(QStringLiteral("Grab Movie Frame"), [&](Document& doc) {
        const int index = doc.indexOf(id);
        doc.layers.insert(index + 1, still);
    });
}

void EditorSession::relinkMovie(const QUuid& id, const MovieLink& link, const QImage& frame) {
    moviePreview_.reset();
    if (!document_ || !document_->layer(id) || frame.isNull()) return;
    edit(QStringLiteral("Relink Movie"), [&](Document& doc) {
        Layer* target = doc.layer(id);
        target->image = frame.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        Movie::setLink(*target, link);
    });
}

void EditorSession::setMoviePreview(const QUuid& id, const QImage& frame) {
    moviePreview_ = std::pair{id, frame};
    emit canvasPreviewChanged();
}

void EditorSession::clearMoviePreview() {
    if (!moviePreview_) return;
    moviePreview_.reset();
    emit canvasPreviewChanged();
}

} // namespace pe
