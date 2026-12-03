#pragma once

#include <QImage>
#include <QPainterPath>
#include <QRect>
#include <QTransform>
#include <functional>
#include <optional>

namespace pe {

// A document-space selection outline, clipped to the canvas (Selection.swift, DocumentSelection). No selection is
// std::nullopt on the document; one whose path is empty is an explicit empty selection, which edits treat as
// "touch nothing", never as "touch everything". Part of the document so undo covers it; never saved.
struct Selection {
    QPainterPath path;
    bool antialiased = true;
    double feather = 0; // How far the edge fades, in document pixels.

    bool isEmpty() const;
    // The outline and the soft falloff a feather adds around it.
    QRectF coverageBounds() const;
    friend bool operator==(const Selection& a, const Selection& b) {
        return a.antialiased == b.antialiased && a.feather == b.feather && a.path == b.path;
    }
};

// Coverage of `region` of the document: 0–255 a pixel (Format_Alpha8), feathered as the selection is.
QImage selectionCoverage(const Selection& selection, const QRect& region);

// Selection coverage for one region of the canvas, ready to limit an edit. With no coverage (an empty selection)
// it allows nothing.
struct SelectionClip {
    QRect rect;
    QImage coverage; // Format_Alpha8, rect-sized.
    // 0–1 at a document pixel.
    double at(int x, int y) const {
        if (!rect.contains(x, y) || coverage.isNull()) return 0;
        return coverage.constScanLine(y - rect.top())[x - rect.left()] / 255.0;
    }
    // 0–1 at the document point a layer pixel's center lands on.
    double at(QPointF documentPoint) const { return at(int(std::floor(documentPoint.x())), int(std::floor(documentPoint.y()))); }
};
SelectionClip selectionClip(const Selection& selection, QSize canvas);

enum class SelectionMode { Replace, Add, Subtract };
enum class OutlineKind { Freehand, Polygonal, Rectangle, Ellipse };

// The box a drag from `anchor` to `point` spans, in whole pixels; `square` evens the sides, `fromCenter` grows it about
// the anchor (DragBox). Shared by the Marquee and, later, the Shape tool.
QRectF dragBox(QPointF anchor, QPointF point, bool square, bool fromCenter);

// `shape` combined with `current` the way `mode` says, cut to the canvas.
QPainterPath combinedSelectionPath(const std::optional<Selection>& current, const QPainterPath& shape, SelectionMode mode, QSize canvas);
// The outline grown (positive) or shrunk (negative) by `delta` pixels, corners kept sharp.
QPainterPath resizedSelectionPath(const QPainterPath& path, double delta, QSize canvas);

// The outline, along pixel edges in the image's own pixel coordinates, of the pixels whose alpha (`alpha`) or gray
// passes `test` (MaskTracing.swift). Outer edges run clockwise and holes the other way, so the winding rule fills
// exactly those pixels. Empty when none pass.
QPainterPath tracePixels(const QImage& image, bool alpha, const std::function<bool(int)>& test);
// The bounds of an image's pixels with any alpha; empty when it's all transparent.
QRect opaqueBounds(const QImage& image);

// A Gaussian blur of an 8-bit coverage image, in place (separable, edges clamped).
void blurCoverage(QImage& coverage, double sigma);

// Runs `apply(x, y, coverage)` over the pixels of a `size` grid placed on the document by `pixelToDocument`, with the
// clip's coverage at each pixel's center (0 where it allows nothing). Pixels with no coverage are skipped.
template <typename Apply>
void forEachCovered(QSize size, const QTransform& pixelToDocument, const SelectionClip& clip, Apply apply) {
    if (clip.rect.isEmpty() || clip.coverage.isNull()) return;
    const QRect touched = pixelToDocument.inverted().mapRect(QRectF(clip.rect)).toAlignedRect().adjusted(-1, -1, 1, 1).intersected(QRect(QPoint(0, 0), size));
    for (int y = touched.top(); y <= touched.bottom(); ++y)
        for (int x = touched.left(); x <= touched.right(); ++x) {
            const double c = clip.at(pixelToDocument.map(QPointF(x + 0.5, y + 0.5)));
            if (c > 0) apply(x, y, c);
        }
}

} // namespace pe
