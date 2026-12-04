#pragma once

#include "document/Document.h"

#include <QString>

namespace pe {

// Symbols, as in Illustrator and Affinity: a folder marked as an instance of a symbol (extra "symbol": {id, name}).
// Every instance of one symbol holds the same layers, each where its own instance sits; edit the layers inside any
// instance and the others follow. Moving or scaling a whole instance changes only that one.
namespace Symbols {

QString symbolID(const Layer& layer);   // Empty unless the layer is an instance.
QString symbolName(const Layer& layer);
void markInstance(Layer& folder, const QString& id, const QString& name);
void unmark(Layer& folder);
// The instance folders of `id`, in stack order.
QList<QUuid> instances(const Document& document, const QString& id);
struct Entry {
    QString id;
    QString name;
    int count = 0;
};
// Each symbol in the document once, in the order first met.
QList<Entry> list(const Document& document);
// After an edit from `before`: an instance whose layers changed (other than moving all together) gives its layers
// to the other instances of its symbol, each placed where that instance is. Whether anything was copied.
bool sync(const Document& before, Document& after);

} // namespace Symbols

} // namespace pe
