#pragma once

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QString>

namespace pe {

// The Move tool's Align and Distribute commands, as in Photoshop (LayerAlign.swift).
enum class LayerAlignment { Left, HorizontalCenter, Right, Top, VerticalCenter, Bottom };
enum class LayerDistribution { HorizontalCenters, VerticalCenters, HorizontalSpacing, VerticalSpacing };

QString alignmentName(LayerAlignment alignment);       // "Left Edges"…
QString distributionName(LayerDistribution distribution); // "Horizontal Centers"…
// How far `box` moves to line up with `target`.
QPointF alignmentOffset(LayerAlignment alignment, const QRectF& box, const QRectF& target);
// How far each box moves, in their order: the outermost two stay and the rest spread evenly between them, by their
// middles or the gaps between them.
QList<QPointF> distributionOffsets(LayerDistribution distribution, const QList<QRectF>& boxes);

} // namespace pe
