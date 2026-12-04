#include "document/Swatches.h"

#include "document/Vector.h"

#include <QJsonArray>
#include <QUuid>

namespace pe {

namespace {

const QString swatchesKey = QStringLiteral("swatches");

// Runs `visit` on each paint of each live path layer; a layer whose paints changed is drawn again.
template <typename Visit> int eachPaint(Document& document, Visit&& visit) {
    int changed = 0;
    for (Layer& layer : document.layers) {
        auto object = liveVector(layer);
        if (!object) continue;
        int here = 0;
        for (VectorPaint& paint : object->style.fills) here += visit(paint) ? 1 : 0;
        for (VectorStroke& stroke : object->style.strokes) here += visit(stroke.paint) ? 1 : 0;
        if (here == 0) continue;
        layer.image = vectorImage(*object, layer.image.size());
        setLayerVector(layer, object);
        changed += here;
    }
    return changed;
}

} // namespace

QList<ColorSwatch> swatches(const Document& document) {
    QList<ColorSwatch> list;
    for (const QJsonValue& value : document.extra.value(swatchesKey).toArray()) {
        const QJsonObject json = value.toObject();
        ColorSwatch swatch;
        swatch.id = json.value(QStringLiteral("id")).toString();
        swatch.name = json.value(QStringLiteral("name")).toString();
        swatch.color = QColor::fromString(json.value(QStringLiteral("color")).toString());
        swatch.global = json.value(QStringLiteral("global")).toBool();
        if (swatch.id.isEmpty()) swatch.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (swatch.color.isValid()) list.append(swatch);
    }
    return list;
}

void setSwatches(Document& document, const QList<ColorSwatch>& list) {
    if (list.isEmpty()) {
        document.extra.remove(swatchesKey);
        return;
    }
    QJsonArray array;
    for (const ColorSwatch& swatch : list) {
        QJsonObject json{{QStringLiteral("id"), swatch.id}, {QStringLiteral("name"), swatch.name},
                         {QStringLiteral("color"), swatch.color.name(QColor::HexArgb)}};
        if (swatch.global) json.insert(QStringLiteral("global"), true);
        array.append(json);
    }
    document.extra.insert(swatchesKey, array);
}

const ColorSwatch* findSwatch(const QList<ColorSwatch>& list, const QString& id) {
    for (const ColorSwatch& swatch : list)
        if (swatch.id == id) return &swatch;
    return nullptr;
}

int applyGlobalSwatch(Document& document, const QString& id, const QColor& color) {
    if (id.isEmpty()) return 0;
    return eachPaint(document, [&](VectorPaint& paint) {
        if (paint.swatch != id || paint.kind != PaintKind::Solid || paint.color == color) return false;
        paint.color = color;
        return true;
    });
}

int releaseSwatch(Document& document, const QString& id) {
    if (id.isEmpty()) return 0;
    return eachPaint(document, [&](VectorPaint& paint) {
        if (paint.swatch != id) return false;
        paint.swatch.clear();
        return true;
    });
}

int swatchUses(const Document& document, const QString& id) {
    int uses = 0;
    for (const Layer& layer : document.layers)
        if (const auto object = liveVector(layer)) {
            for (const VectorPaint& paint : object->style.fills) uses += paint.swatch == id ? 1 : 0;
            for (const VectorStroke& stroke : object->style.strokes) uses += stroke.paint.swatch == id ? 1 : 0;
        }
    return uses;
}

} // namespace pe
