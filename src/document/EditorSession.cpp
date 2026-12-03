#include "document/EditorSession.h"

#include "document/ProjectStore.h"

namespace pe {

EditorSession::EditorSession(QObject* parent) : QObject(parent) {}

void EditorSession::newDocument(int width, int height, double resolution, bool whiteBackground) {
    Document doc;
    doc.width = width;
    doc.height = height;
    doc.resolution = resolution;
    Layer background;
    background.id = QUuid::createUuid();
    background.name = whiteBackground ? QStringLiteral("Background") : QStringLiteral("Layer 1");
    background.transform.origin = QPointF(0, 0);
    background.transform.size = QSizeF(width, height);
    if (whiteBackground) {
        background.image = QImage(width, height, QImage::Format_RGBA8888_Premultiplied);
        background.image.fill(Qt::white);
    }
    doc.layers.append(background);
    doc.activeLayerID = background.id;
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
    document_ = std::move(result.document);
    if (document_->activeLayerID.isNull() && !document_->layers.isEmpty()) document_->activeLayerID = document_->layers.last().id;
    history_ = History();
    savedPosition_ = history_.position();
    filePath_ = packagePath;
    emit fileChanged();
    emit documentChanged();
    return {};
}

QString EditorSession::save(const QString& packagePath) {
    if (!document_) return QStringLiteral("There is nothing to save.");
    const QString path = packagePath.isEmpty() ? filePath_ : packagePath;
    if (path.isEmpty()) return QStringLiteral("Choose where to save the project.");
    const QString error = ProjectStore::save(*document_, path);
    if (!error.isEmpty()) return error;
    filePath_ = path;
    savedPosition_ = history_.position();
    emit fileChanged();
    return {};
}

void EditorSession::close() {
    document_.reset();
    history_ = History();
    filePath_.clear();
    savedPosition_ = 0;
    emit fileChanged();
    emit documentChanged();
}

bool EditorSession::edit(const QString& label, const std::function<void(Document&)>& change) {
    if (!document_) return false;
    const Document before = *document_;
    change(*document_);
    history_.record(before, label);
    emit documentChanged();
    emit fileChanged();
    return true;
}

void EditorSession::undo() {
    if (!document_ || !history_.canUndo()) return;
    document_ = history_.undo(*document_);
    emit documentChanged();
    emit fileChanged();
}

void EditorSession::redo() {
    if (!document_ || !history_.canRedo()) return;
    document_ = history_.redo(*document_);
    emit documentChanged();
    emit fileChanged();
}

void EditorSession::setActiveLayer(const QUuid& id) {
    if (!document_ || !document_->layer(id) || document_->activeLayerID == id) return;
    document_->activeLayerID = id;
    emit documentChanged();
}

} // namespace pe
