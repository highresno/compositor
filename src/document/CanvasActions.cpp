// Image › Canvas Size, Image Size and Trim (CanvasResizer.swift, ImageResizer.swift, ImageTrim.swift).

#include "document/Artboard.h"
#include "document/EditorSession.h"
#include "document/CropMath.h"
#include "document/Flatten.h"

#include <QPainter>
#include <algorithm>
#include <cmath>

namespace pe {

bool EditorSession::resizeCanvas(int width, int height, int anchor, std::optional<QColor> fill, std::optional<QPointF> offset,
                                 const QString& label) {
    commitTransform();
    if (!document_ || !canEditLayers() || width < 1 || height < 1 || width > DocumentLimits::maxSide ||
        height > DocumentLimits::maxSide || anchor < 0 || anchor > 8)
        return false;
    const int oldWidth = document_->width, oldHeight = document_->height;
    // Floor puts the extra pixel on the right or bottom when growing, and takes it from the left or top when shrinking
    // around the center.
    const QPointF shift = offset.value_or(QPointF(std::floor((width - oldWidth) * (anchor % 3) / 2.0),
                                                  std::floor((height - oldHeight) * (anchor / 3) / 2.0)));
    if (!std::isfinite(shift.x()) || !std::isfinite(shift.y())) return false;
    if (width == oldWidth && height == oldHeight && shift.isNull()) return false;
    std::optional<Layer> extension;
    if (fill && (width > oldWidth || height > oldHeight) && document_->layers.size() < DocumentLimits::maxLayers) {
        // The added canvas only: where the old canvas was stays transparent, holes in the artwork included.
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.name = QStringLiteral("Canvas Extension");
        layer.image = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
        if (layer.image.isNull()) return false;
        layer.image.fill(fill->toRgb());
        {
            QPainter painter(&layer.image);
            painter.setCompositionMode(QPainter::CompositionMode_Clear);
            painter.fillRect(QRectF(shift, QSizeF(oldWidth, oldHeight)), Qt::transparent);
        }
        layer.transform.size = QSizeF(width, height);
        extension = layer;
    }
    finishOpacityEdit();
    edit(label, [&](Document& doc) {
        doc.width = width;
        doc.height = height;
        for (Layer& layer : doc.layers) translateLayer(layer, shift);
        for (Guide& guide : doc.guides) guide.position += guide.axis == Qt::Vertical ? shift.x() : shift.y();
        if (doc.selection) doc.selection->path.translate(shift);
        if (extension) doc.layers.prepend(*extension);
    });
    return true;
}

namespace {

// The layer's pixels (or its mask, `background` around it) drawn as the document shows them, scaled by (sx, sy),
// into the upright box `box`.
QImage resampled(const QImage& source, const LayerTransform& transform, double sx, double sy, const QRect& box, Sampling sampling,
                 std::optional<int> background) {
    const bool gray = background.has_value();
    QImage out(box.size(), gray ? QImage::Format_ARGB32_Premultiplied
                                : source.depth() > 32 ? QImage::Format_RGBA64_Premultiplied : QImage::Format_ARGB32_Premultiplied);
    if (out.isNull()) return {};
    out.fill(gray ? QColor(*background, *background, *background) : QColor(Qt::transparent));
    QPainter painter(&out);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, sampling != Sampling::Nearest);
    painter.setRenderHint(QPainter::Antialiasing, sampling != Sampling::Nearest);
    painter.translate(-box.topLeft());
    painter.scale(sx, sy);
    painter.setTransform(layerToDocument(transform, source.size()), true);
    painter.drawImage(QPointF(0, 0), gray ? source.convertToFormat(QImage::Format_RGB32) : source);
    painter.end();
    return gray ? out.convertToFormat(QImage::Format_Grayscale8) : out;
}

} // namespace

bool EditorSession::resizeImage(int width, int height, double resolution, Sampling sampling) {
    commitTransform();
    if (!document_ || !canEditLayers() || width < 1 || height < 1 || width > DocumentLimits::maxSide ||
        height > DocumentLimits::maxSide || !std::isfinite(resolution) || resolution < 1 || resolution > 9600)
        return false;
    const Document& doc = *document_;
    if (width == doc.width && height == doc.height) {
        if (resolution == doc.resolution) return false;
        finishOpacityEdit();
        edit(QStringLiteral("Image Size"), [&](Document& d) { d.resolution = resolution; });
        return true;
    }
    const double sx = double(width) / doc.width, sy = double(height) / doc.height;
    QList<Layer> layers = doc.layers;
    for (Layer& layer : layers) {
        // A smart object keeps its picture and only scales where it sits, unless a turned one is stretched unevenly
        // (a shear, which its box can't describe).
        if (layer.isSmartObject() && (std::abs(sx - sy) < 1e-9 || std::fmod(std::abs(layer.transform.rotation), 180.0) < 1e-9)) {
            LayerTransform scaled = layer.transform;
            const QPointF center(layer.transform.center().x() * sx, layer.transform.center().y() * sy);
            scaled.size = QSizeF(layer.transform.size.width() * sx, layer.transform.size.height() * sy);
            scaled.origin = center - QPointF(scaled.size.width() / 2, scaled.size.height() / 2);
            if (!scaled.isValid()) return false;
            if (layer.mask && layer.mask->placement) {
                LayerTransform& at = *layer.mask->placement;
                at.origin = QPointF(at.origin.x() * sx, at.origin.y() * sy);
                at.size = QSizeF(at.size.width() * sx, at.size.height() * sy);
            }
            layer.transform = scaled;
            continue;
        }
        // Each layer into its own upright box: stretching a turned rectangle unevenly shears it, which a width,
        // height and angle can't describe.
        const QPolygonF corners = QTransform::fromScale(sx, sy).map(layerToDocument(layer.transform, QSize(1, 1)).map(QPolygonF(QRectF(0, 0, 1, 1))));
        const QRectF bounds = corners.boundingRect();
        const QRect box(QPoint(int(std::floor(bounds.left())), int(std::floor(bounds.top()))),
                        QPoint(int(std::ceil(bounds.right())) - 1, int(std::ceil(bounds.bottom())) - 1));
        if (box.width() < 1 || box.height() < 1 || box.width() > DocumentLimits::maxSide || box.height() > DocumentLimits::maxSide) return false;
        LayerTransform placed;
        placed.origin = box.topLeft();
        placed.size = box.size();
        placed.sampling = sampling;
        if (!layer.image.isNull()) {
            layer.image = resampled(layer.image, layer.transform, sx, sy, box, sampling, std::nullopt);
            if (layer.image.isNull()) return false;
        }
        if (layer.mask && layer.mask->placement) {
            // A mask placed apart keeps its pixels and scales where it sits.
            LayerTransform& at = *layer.mask->placement;
            at.origin = QPointF(at.origin.x() * sx, at.origin.y() * sy);
            at.size = QSizeF(at.size.width() * sx, at.size.height() * sy);
        } else if (layer.mask) {
            const QImage pixels = layer.mask->pixels.convertToFormat(QImage::Format_Grayscale8);
            if (pixels.size() != QSize(1, 1)) {
                // A mask is on its layer's grid: the layer's new pixels, or one a document pixel for a blank layer.
                const QImage maskSource = expandedMaskPixels(layer);
                LayerTransform maskTransform = layer.transform;
                layer.mask->pixels = resampled(maskSource, maskTransform, sx, sy, box, sampling, 0);
                if (layer.mask->pixels.isNull()) return false;
            }
        }
        if (layer.image.isNull() && layer.mask && layer.mask->pixels.size() != QSize(1, 1)) placed.size = layer.mask->pixels.size();
        layer.transform = placed;
    }
    finishOpacityEdit();
    edit(QStringLiteral("Image Size"), [&](Document& d) {
        d.width = width;
        d.height = height;
        d.resolution = resolution;
        d.layers = layers;
        for (Guide& guide : d.guides) guide.position *= guide.axis == Qt::Vertical ? sx : sy;
        if (d.selection) d.selection->path = QTransform::fromScale(sx, sy).map(d.selection->path);
    });
    return true;
}

QRect EditorSession::trimRect(const TrimOptions& options) const {
    if (!document_ || !(options.top || options.bottom || options.left || options.right)) return {};
    Document shown = *document_;
    shown.selection.reset();
    const QImage image = flattenDocument(shown).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int width = image.width(), height = image.height();
    if (width < 1 || height < 1) return {};
    QRgb target = 0;
    if (options.basis == TrimBasis::TopLeftColor) target = image.pixel(0, 0);
    if (options.basis == TrimBasis::BottomRightColor) target = image.pixel(width - 1, height - 1);
    const int tolerance = std::clamp(options.tolerance, 0, 255);
    const auto trimmed = [&](QRgb p) {
        if (options.basis == TrimBasis::TransparentPixels) return qAlpha(p) == 0;
        return std::abs(qRed(p) - qRed(target)) <= tolerance && std::abs(qGreen(p) - qGreen(target)) <= tolerance &&
               std::abs(qBlue(p) - qBlue(target)) <= tolerance && std::abs(qAlpha(p) - qAlpha(target)) <= tolerance;
    };
    int left = width, right = 0, top = height, bottom = 0;
    for (int y = 0; y < height; ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        int first = 0;
        while (first < width && trimmed(row[first])) ++first;
        if (first == width) continue;
        int last = width;
        while (last > first && trimmed(row[last - 1])) --last;
        left = std::min(left, first);
        right = std::max(right, last);
        top = std::min(top, y);
        bottom = y + 1;
    }
    if (right == 0) return {};
    const int minX = options.left ? left : 0, minY = options.top ? top : 0;
    const int maxX = options.right ? right : width, maxY = options.bottom ? bottom : height;
    if (maxX <= minX || maxY <= minY) return {};
    return QRect(minX, minY, maxX - minX, maxY - minY);
}

bool EditorSession::trim(const TrimOptions& options) {
    const QRect rect = trimRect(options);
    if (rect.isEmpty() || rect == QRect(0, 0, document_->width, document_->height)) return false;
    return resizeCanvas(rect.width(), rect.height(), 4, std::nullopt, QPointF(-rect.x(), -rect.y()), QStringLiteral("Trim"));
}

} // namespace pe

// MARK: - Crop tool (Crop.swift)

namespace pe {

QRectF EditorSession::visibleCropRect() const {
    if (cropRect_) return *cropRect_;
    return document_ ? QRectF(0, 0, document_->width, document_->height) : QRectF();
}

void EditorSession::setCropRect(const QRectF& rect) {
    if (!document_ || !CropMath::valid(rect) || cropRect_ == rect) return;
    cropRect_ = rect;
    emit cropChanged();
}

std::optional<double> EditorSession::cropRatio() const {
    if (cropRatioChoice_ == QLatin1String("Canvas"))
        return document_ ? std::optional<double>(double(document_->width) / document_->height) : std::nullopt;
    return CropMath::ratio(cropRatioChoice_);
}

void EditorSession::setCropRatioChoice(const QString& choice) {
    cropRatioChoice_ = choice;
    if (const auto ratio = cropRatio(); ratio && document_) {
        const QRectF rect = visibleCropRect();
        const double height = std::min(double(DocumentLimits::maxSide), std::max(1.0, rect.width() / *ratio));
        const QRectF next = CropMath::snapped(QRectF(rect.left(), rect.center().y() - height / 2, height * *ratio, height));
        if (CropMath::valid(next)) cropRect_ = next;
    }
    emit cropChanged();
}

void EditorSession::startCrop() {
    if (!document_ || cropRect_) return;
    cropRatioChoice_ = QStringLiteral("Free");
    const QRectF canvas(0, 0, document_->width, document_->height);
    // With a selection the frame starts at its bounds, as Photoshop's does: C, then Enter, crops to it.
    cropRect_ = canvas;
    if (document_->selection && !document_->selection->isEmpty()) {
        const QRectF bounds = QRectF(document_->selection->path.boundingRect().toAlignedRect()).intersected(canvas);
        if (CropMath::valid(bounds)) cropRect_ = bounds;
    }
    emit cropChanged();
}

void EditorSession::cancelCrop() {
    if (!cropRect_) return;
    cropRect_.reset();
    emit cropChanged();
}

bool EditorSession::commitCrop() {
    if (!document_ || !cropRect_ || !CropMath::valid(*cropRect_)) return false;
    const QRectF rect = *cropRect_;
    const bool changed = resizeCanvas(int(rect.width()), int(rect.height()), 4, std::nullopt, -rect.topLeft(), QStringLiteral("Crop"));
    cropRect_.reset();
    emit cropChanged();
    return changed;
}

void EditorSession::cropSnapTargets(QList<double>& xs, QList<double>& ys) const {
    alignmentSnapTargets({}, false, xs, ys);
}

} // namespace pe
