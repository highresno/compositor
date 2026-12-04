#pragma once

#include "document/Document.h"
#include "document/Shape.h"
#include "document/Text.h"

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QPainterPath>
#include <QStringList>

#include <optional>

namespace pe::PsdLive {

// Photoshop type and shape layers kept editable (PSDText.swift, PSDVector.swift, from Compositor, MIT; Adobe's
// Photoshop File Formats Specification, 2019: TySh, vmsk/vsms, vogk, SoCo, vstk). Whatever the models here can't
// hold (vertical text, shear, uneven scale, paths other than plain rectangles and ellipses) stays pixels.

struct Text {
    TextStyle style;
    QImage image;
    LayerTransform transform;
    QStringList notes;
};
// A type layer as live text, drawn and placed where Photoshop put it; none when it has to stay pixels.
std::optional<Text> text(const QHash<QByteArray, QByteArray>& extra);

struct Shape {
    ShapeStyle style;
    QImage image;
    QRect bounds; // On the canvas.
    QStringList notes;
};
// A filled rectangle or ellipse as a live shape; none for any other shape.
std::optional<Shape> shape(const QHash<QByteArray, QByteArray>& extra, QSize canvas);

// A fill layer's color (SoCo); none when it isn't one.
std::optional<QColor> solidColor(const QByteArray& data);
// A vector mask's path on a canvas of `canvas` pixels; empty when there's none.
QPainterPath vectorPath(const QByteArray& data, QSize canvas);

} // namespace pe::PsdLive
