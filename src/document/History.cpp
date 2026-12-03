#include "document/History.h"

namespace pe {

void History::record(const Document& before, const QString& label) {
    undo_.append(Step{before, label, position_});
    if (undo_.size() > limit_) undo_.removeFirst();
    redo_.clear();
    position_ = nextPosition_++;
}

Document History::undo(const Document& current) {
    if (undo_.isEmpty()) return current;
    Step step = undo_.takeLast();
    redo_.append(Step{current, step.label, position_});
    position_ = step.position;
    return step.document;
}

Document History::redo(const Document& current) {
    if (redo_.isEmpty()) return current;
    Step step = redo_.takeLast();
    undo_.append(Step{current, step.label, position_});
    position_ = step.position;
    return step.document;
}

void History::clear() {
    undo_.clear();
    redo_.clear();
}

} // namespace pe
