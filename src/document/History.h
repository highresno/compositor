#pragma once

#include "document/Document.h"

#include <QList>
#include <QString>

namespace pe {

// Undo and redo as whole-document snapshots (DocumentHistory.swift). Documents share their images until one is
// changed, so a snapshot costs little more than the layer records.
class History {
public:
    explicit History(int limit = 100) : limit_(limit) {}

    // Call with the document as it was before an edit named `label` ("Move Layer", "Brush Stroke" ...).
    void record(const Document& before, const QString& label);
    bool canUndo() const { return !undo_.isEmpty(); }
    bool canRedo() const { return !redo_.isEmpty(); }
    QString undoLabel() const { return canUndo() ? undo_.last().label : QString(); }
    QString redoLabel() const { return canRedo() ? redo_.last().label : QString(); }
    // Each returns the document to show, given the one showing now.
    Document undo(const Document& current);
    Document redo(const Document& current);
    void clear();
    // Counts edits so a saved state can be recognised after undo and redo.
    int position() const { return position_; }

private:
    struct Step {
        Document document;
        QString label;
        int position;
    };
    QList<Step> undo_;
    QList<Step> redo_;
    int limit_;
    int position_ = 0;
    int nextPosition_ = 1;
};

} // namespace pe
