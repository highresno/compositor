#pragma once

#include "document/Document.h"
#include "document/History.h"

#include <QColor>
#include <QObject>
#include <functional>
#include <optional>

namespace pe {

// The open project: its document, undo history, file and saved state (EditorSession.swift, document parts).
// Every change goes through edit(), which records undo and tells the interface.
class EditorSession : public QObject {
    Q_OBJECT
public:
    explicit EditorSession(QObject* parent = nullptr);

    const std::optional<Document>& document() const { return document_; }
    QString filePath() const { return filePath_; }
    bool isModified() const { return document_ && history_.position() != savedPosition_; }
    const History& history() const { return history_; }

    // A new canvas with one layer: a Background filled with `background`, or an empty Layer 1 when transparent.
    void newDocument(int width, int height, double resolution, std::optional<QColor> background);
    // Open a .comp project. Returns an error message, or empty on success.
    QString open(const QString& packagePath);
    // Save to `packagePath`, or to the current file when empty. Returns an error message, or empty on success.
    QString save(const QString& packagePath = {});
    void close();

    // Bring in an image file as a new layer on top, centered (or centered on `center`, in document pixels).
    // With no document open, the image starts one at its own size. Returns an error message, or empty.
    QString importImage(const QString& path, std::optional<QPointF> center = std::nullopt);
    // The flattened document as PNG, with the document's resolution. Doesn't change the saved state.
    QString exportPng(const QString& path) const;

    // Apply `change` to the document as one undoable step named `label`. Returns false (and records nothing)
    // when there is no document or the change leaves it as it was.
    bool edit(const QString& label, const std::function<void(Document&)>& change);
    void undo();
    void redo();
    void setActiveLayer(const QUuid& id); // Not an undo step, as in the original.

signals:
    void documentChanged();
    void fileChanged();

private:
    std::optional<Document> document_;
    History history_;
    QString filePath_;
    int savedPosition_ = 0;
};

} // namespace pe
