// Swatches, global colors and symbols: the document's library.

#include "document/Artboard.h"
#include "document/EditorSession.h"
#include "document/Swatches.h"
#include "document/Symbols.h"
#include "document/Vector.h"

#include <QSet>
#include <QUuid>

namespace pe {

QList<ColorSwatch> EditorSession::documentSwatches() const {
    return document_ ? swatches(*document_) : QList<ColorSwatch>();
}

QString EditorSession::addSwatch(const QColor& color, bool global, const QString& name) {
    if (!document_ || !color.isValid()) return {};
    ColorSwatch swatch;
    swatch.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    swatch.color = color;
    swatch.global = global;
    swatch.name = name.isEmpty() ? color.name(QColor::HexRgb).toUpper() : name;
    edit(QStringLiteral("Add ColorSwatch"), [&](Document& doc) {
        QList<ColorSwatch> list = swatches(doc);
        list.append(swatch);
        setSwatches(doc, list);
    });
    return swatch.id;
}

void EditorSession::removeSwatch(const QString& id) {
    if (!document_) return;
    edit(QStringLiteral("Delete ColorSwatch"), [&](Document& doc) {
        QList<ColorSwatch> list = swatches(doc);
        list.removeIf([&](const ColorSwatch& s) { return s.id == id; });
        setSwatches(doc, list);
        releaseSwatch(doc, id);
    });
}

void EditorSession::renameSwatch(const QString& id, const QString& name) {
    if (!document_ || name.trimmed().isEmpty()) return;
    edit(QStringLiteral("Rename ColorSwatch"), [&](Document& doc) {
        QList<ColorSwatch> list = swatches(doc);
        for (ColorSwatch& s : list)
            if (s.id == id) s.name = name.trimmed();
        setSwatches(doc, list);
    });
}

void EditorSession::setSwatchGlobal(const QString& id, bool global) {
    if (!document_) return;
    edit(QStringLiteral("Global Color"), [&](Document& doc) {
        QList<ColorSwatch> list = swatches(doc);
        for (ColorSwatch& s : list)
            if (s.id == id) s.global = global;
        setSwatches(doc, list);
        if (!global) releaseSwatch(doc, id);
    });
}

void EditorSession::setSwatchColor(const QString& id, const QColor& color) {
    if (!document_ || !color.isValid()) return;
    edit(QStringLiteral("Edit ColorSwatch"), [&](Document& doc) {
        QList<ColorSwatch> list = swatches(doc);
        bool global = false;
        for (ColorSwatch& s : list)
            if (s.id == id) {
                // A name that was the old color's code follows the new color.
                if (s.name == s.color.name(QColor::HexRgb).toUpper()) s.name = color.name(QColor::HexRgb).toUpper();
                s.color = color;
                global = s.global;
            }
        setSwatches(doc, list);
        if (global) applyGlobalSwatch(doc, id, color);
    });
    emit vectorChanged();
}

void EditorSession::useSwatch(const QString& id, bool fill) {
    if (!document_) return;
    const QList<ColorSwatch> list = swatches(*document_);
    const ColorSwatch* swatch = findSwatch(list, id);
    if (!swatch) return;
    if (vectorStyleLayer()) {
        VectorStyle style = displayedVectorStyle();
        if (fill && style.fills.isEmpty()) style.fills.append(VectorPaint::solid(swatch->color));
        if (!fill && style.strokes.isEmpty()) style.strokes.append(VectorStroke());
        VectorPaint& paint = fill ? style.fills.last() : style.strokes.last().paint;
        paint.kind = PaintKind::Solid;
        paint.color = swatch->color;
        paint.swatch = swatch->global ? swatch->id : QString();
        setDisplayedVectorStyle(style);
        return;
    }
    setPaletteColor(swatch->color, !fill);
}

namespace {

// The innermost symbol instance holding `id` (itself included); null for none.
QUuid instanceOf(const Document& document, QUuid id) {
    for (int depth = 0; !id.isNull() && depth < 64; ++depth) {
        const Layer* layer = document.layer(id);
        if (!layer) break;
        if (!Symbols::symbolID(*layer).isEmpty()) return layer->id;
        id = layer->parentID;
    }
    return {};
}

} // namespace

bool EditorSession::canCreateSymbol() const {
    return document_ && !selectedLayerIDs().isEmpty();
}

void EditorSession::createSymbol() {
    if (!canCreateSymbol()) return;
    beginEdit(QStringLiteral("Create Symbol"));
    const QSet<QUuid> selected = selectedLayerIDs();
    QUuid folder;
    // A single plain folder becomes the symbol itself; anything else goes into a new folder first.
    if (selected.size() == 1) {
        const Layer* only = document_->layer(*selected.begin());
        if (only && only->isGroup && Symbols::symbolID(*only).isEmpty() && !artboard(*only)) folder = only->id;
    }
    if (folder.isNull()) {
        groupSelectedLayers();
        const Layer* made = activeLayer();
        if (made && made->isGroup) folder = made->id;
    }
    if (!folder.isNull()) {
        QSet<QString> names;
        for (const Symbols::Entry& entry : Symbols::list(*document_)) names.insert(entry.name);
        int number = 1;
        while (names.contains(QStringLiteral("Symbol %1").arg(number))) ++number;
        const QString name = QStringLiteral("Symbol %1").arg(number);
        edit(QStringLiteral("Create Symbol"), [&](Document& doc) {
            if (Layer* layer = doc.layer(folder)) {
                Symbols::markInstance(*layer, QUuid::createUuid().toString(QUuid::WithoutBraces), name);
                layer->name = name;
            }
        });
    }
    endEdit();
}

void EditorSession::placeSymbol(const QString& id) {
    if (!document_) return;
    const QList<QUuid> found = Symbols::instances(*document_, id);
    if (found.isEmpty()) return;
    beginEdit(QStringLiteral("Place Symbol"));
    duplicateLayers({found.last()}, QStringLiteral("Place Symbol"));
    const QUuid made = document_->activeLayerID;
    if (made != found.last()) {
        const QString name = Symbols::symbolName(*document_->layer(found.last()));
        edit(QStringLiteral("Place Symbol"), [&](Document& doc) {
            QSet<QUuid> moving = doc.descendantIDs(made);
            moving.insert(made);
            for (Layer& layer : doc.layers)
                if (moving.contains(layer.id)) translateLayer(layer, QPointF(20, 20));
            if (Layer* folder = doc.layer(made)) folder->name = name;
        });
    }
    endEdit();
}

bool EditorSession::canDetachSymbol() const {
    return document_ && !instanceOf(*document_, document_->activeLayerID).isNull();
}

QString EditorSession::activeSymbol() const {
    if (!document_) return {};
    const Layer* instance = document_->layer(instanceOf(*document_, document_->activeLayerID));
    return instance ? Symbols::symbolID(*instance) : QString();
}

void EditorSession::detachSymbol() {
    if (!canDetachSymbol()) return;
    const QUuid folder = instanceOf(*document_, document_->activeLayerID);
    edit(QStringLiteral("Detach Symbol"), [&](Document& doc) {
        if (Layer* layer = doc.layer(folder)) Symbols::unmark(*layer);
    });
}

void EditorSession::renameSymbol(const QString& id, const QString& name) {
    if (!document_ || name.trimmed().isEmpty()) return;
    edit(QStringLiteral("Rename Symbol"), [&](Document& doc) {
        for (Layer& layer : doc.layers)
            if (Symbols::symbolID(layer) == id) Symbols::markInstance(layer, id, name.trimmed());
    });
}

QList<Symbols::Entry> EditorSession::documentSymbols() const {
    return document_ ? Symbols::list(*document_) : QList<Symbols::Entry>();
}

} // namespace pe
