#pragma once

#include "document/Document.h"

#include <QColor>
#include <QList>
#include <QString>

namespace pe {

// The document's swatches (Illustrator's Swatches panel, Affinity's document palette): named colors kept with the
// project. A global swatch stays tied to the paths painted with it: change its color and every fill and stroke
// that uses it changes too, as Illustrator's global colors do.
struct ColorSwatch {
    QString id;
    QString name;
    QColor color;
    bool global = false;
    friend bool operator==(const ColorSwatch&, const ColorSwatch&) = default;
};

QList<ColorSwatch> swatches(const Document& document);
void setSwatches(Document& document, const QList<ColorSwatch>& list);
const ColorSwatch* findSwatch(const QList<ColorSwatch>& list, const QString& id);
// Every path paint tied to the global swatch `id` takes its color; the layers are drawn again. How many changed.
int applyGlobalSwatch(Document& document, const QString& id, const QColor& color);
// Paints tied to `id` keep their color but let go of it (the swatch is deleted or no longer global).
int releaseSwatch(Document& document, const QString& id);
// How many fills and strokes use the global swatch.
int swatchUses(const Document& document, const QString& id);

} // namespace pe
