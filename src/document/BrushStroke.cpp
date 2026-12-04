#include "document/BrushStroke.h"

#include "document/Filters.h"
#include "document/Flatten.h"
#include "pixels/HealPixels.h"

#include <QPainter>
#include <algorithm>
#include <cmath>

namespace pe {

double BrushSettings::feather() const { return airbrushFalloff && antialiased ? (1 - hardness) * (1 - hardness) : 0; }

double BrushSettings::tipDiameter() const { return diameter * (1 + 0.35 * feather()); }

double BrushSettings::dabSpacing() const {
    return std::max(0.25, tipDiameter() * (hardness >= 1 ? 0.015 : 0.025 + 0.135 * feather()));
}

std::pair<double, double> BrushSettings::dynamics(double pressure) const {
    const double p = std::isfinite(pressure) ? std::clamp(pressure, 0.0, 1.0) : 1.0;
    // Never smaller than a pixel across, so the lightest touch still leaves a line.
    return {pressureSize ? std::max(p, std::min(1.0, 1 / diameter)) : 1.0, pressureOpacity ? p : 1.0};
}

double brushFalloff(double u) {
    const double k = 2.5;
    return std::max(0.0, (std::exp(-k * u * u) - std::exp(-k)) / (1 - std::exp(-k)));
}

namespace {
// The most pixels a stroke's grid may hold before painting past the layer's edges is left out.
constexpr qint64 maxGridPixels = 160'000'000;
} // namespace

BrushStroke::BrushStroke(const Layer& layer, QSize canvas, const BrushSettings& settings) {
    if (!layer.isGroup) setUp(layer, canvas, settings, nullptr);
}

QSize layerPixelGrid(const Layer& layer) {
    return layer.image.isNull()
               ? QSize(std::max(1, qRound(layer.transform.size.width())), std::max(1, qRound(layer.transform.size.height())))
               : layer.image.size();
}

QImage expandedMaskPixels(const Layer& layer) {
    if (!layer.mask || layer.mask->pixels.isNull()) return {};
    QImage pixels = layer.mask->pixels.convertToFormat(QImage::Format_Grayscale8);
    if (pixels.size() == QSize(1, 1)) {
        const int value = qGray(pixels.pixel(0, 0));
        pixels = QImage(layerPixelGrid(layer), QImage::Format_Grayscale8);
        if (pixels.isNull()) return {};
        pixels.fill(QColor(value, value, value));
    }
    return pixels;
}

BrushStroke BrushStroke::onMask(const Layer& layer, QSize canvas, const BrushSettings& settings) {
    BrushStroke stroke;
    // A uniform mask can't hold a stroke; it gets the layer's pixel grid first.
    const QImage pixels = expandedMaskPixels(layer);
    if (pixels.isNull()) return stroke;
    stroke.setUp(layer, canvas, settings, &pixels);
    return stroke;
}

void BrushStroke::setUp(const Layer& layer, QSize canvas, const BrushSettings& settings, const QImage* maskPixels) {
    layerID_ = layer.id;
    settings_ = settings;
    mask_ = maskPixels != nullptr;
    if (mask_) settings_.erasing = false;
    canvas_ = QRectF(QPointF(0, 0), QSizeF(canvas));
    if (canvas.isEmpty() || !layer.transform.isValid() || !std::isfinite(settings.diameter) || settings.diameter < 1 ||
        settings.diameter > BrushSettings::maxDiameter || !std::isfinite(settings.hardness) || settings.hardness < 0 ||
        settings.hardness > 1 || !std::isfinite(settings.opacity) || settings.opacity < 0.01 || settings.opacity > 1)
        return;
    if (!settings_.antialiased) settings_.hardness = 1; // A pencil is always hard.
    // A mask placed apart from its layer is painted where it sits.
    baseTransform_ = mask_ && layer.mask && layer.mask->placement ? *layer.mask->placement : layer.transform;
    // A blank layer is painted one pixel per document pixel.
    originalSize_ = mask_ ? maskPixels->size()
                    : layer.image.isNull()
                        ? QSize(std::max(1, qRound(layer.transform.size.width())), std::max(1, qRound(layer.transform.size.height())))
                        : layer.image.size();
    const QTransform originalMapping = layerToDocument(baseTransform_, originalSize_);
    const QRect originalBounds(QPoint(0, 0), originalSize_);
    QRect extent = originalBounds.united(originalMapping.inverted().mapRect(canvas_).toAlignedRect());
    // A mask stays on its layer's grid.
    if (mask_ || qint64(extent.width()) * extent.height() > maxGridPixels) extent = originalBounds;
    gridSize_ = extent.size();
    sourceRect_ = originalBounds.translated(-extent.topLeft());
    pixelToDocument_ = QTransform::fromTranslate(extent.x(), extent.y()) * originalMapping;
    documentToPixel_ = pixelToDocument_.inverted();
    scaleX_ = std::hypot(pixelToDocument_.m11(), pixelToDocument_.m12());
    scaleY_ = std::hypot(pixelToDocument_.m21(), pixelToDocument_.m22());
    paintTransform_ = baseTransform_;
    paintTransform_.size = QSizeF(gridSize_.width() * baseTransform_.size.width() / originalSize_.width(),
                                  gridSize_.height() * baseTransform_.size.height() / originalSize_.height());
    const QPointF center = originalMapping.map(QRectF(extent).center());
    paintTransform_.origin = center - QPointF(paintTransform_.size.width() / 2, paintTransform_.size.height() / 2);

    const bool deep = !mask_ && !layer.image.isNull() && layer.image.depth() > 32;
    if (mask_) {
        base_ = maskPixels->copy();
        if (base_.isNull()) return;
    } else {
        base_ = QImage(gridSize_, deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_ARGB32_Premultiplied);
        if (base_.isNull()) return;
        base_.fill(Qt::transparent);
    }
    if (!mask_ && !layer.image.isNull()) {
        QPainter painter(&base_);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.drawImage(sourceRect_.topLeft(), layer.image);
    }
    image_ = base_;
    image_.detach();
    coverage_.assign(size_t(gridSize_.width()) * size_t(gridSize_.height()), 0);
    valid_ = true;
}

QRect BrushStroke::gridRect(const QRectF& rect) const {
    return documentToPixel_.mapRect(rect).toAlignedRect().intersected(QRect(QPoint(0, 0), gridSize_));
}

QRectF BrushStroke::documentRect(const QRect& rect) const { return pixelToDocument_.mapRect(QRectF(rect)); }

// MARK: - Walking the pointer

void BrushStroke::append(QPointF point, double pressure) {
    if (!valid_ || !std::isfinite(point.x()) || !std::isfinite(point.y()) || std::abs(point.x()) > 1e7 || std::abs(point.y()) > 1e7) return;
    if (!samples_.isEmpty() && samples_.last() == point) return;
    pressure = std::isfinite(pressure) ? std::clamp(pressure, 0.0, 1.0) : 1.0;
    removeTail();
    samples_.append(point);
    pressures_.append(pressure);
    if (samples_.size() > 4) {
        samples_.removeFirst();
        pressures_.removeFirst();
    }
    const qsizetype count = samples_.size();
    if (count == 1) {
        walk(point, pressure);
    } else if (count >= 3) {
        curve(samples_[count - 3], samples_[count - 2], samples_[std::max<qsizetype>(0, count - 4)], samples_[count - 1],
              pressures_[count - 3], pressures_[count - 2]);
    }
    // The newest piece is drawn straight for now, so the stroke never trails the pointer; the curve replaces it.
    if (count >= 2) drawTail(samples_[count - 2], point, pressure);
    publish();
}

void BrushStroke::fillCanvas() {
    if (!valid_) return;
    const QRect area = gridRect(canvas_);
    for (int y = area.top(); y <= area.bottom(); ++y) {
        quint16* row = coverage_.data() + size_t(y) * size_t(gridSize_.width());
        for (int x = area.left(); x <= area.right(); ++x)
            if (canvas_.contains(pixelToDocument_.map(QPointF(x + 0.5, y + 0.5)))) row[x] = 65535;
    }
    dirtyGrid_ = dirtyGrid_.united(area);
    publish();
}

void BrushStroke::fillGradient(bool radial, QPointF start, QPointF end, const QColor& from, const QColor& to, double opacity) {
    if (!valid_) return;
    const QRect area = gridRect(canvas_).intersected(QRect(QPoint(0, 0), gridSize_));
    const QPointF line = end - start;
    const double lengthSquared = line.x() * line.x() + line.y() * line.y();
    if (area.isEmpty() || lengthSquared <= 0) return;
    const double length = std::sqrt(lengthSquared);
    const QColor a = from.toRgb(), b = to.toRgb();
    const double ca[4] = {a.redF(), a.greenF(), a.blueF(), a.alphaF()}, cb[4] = {b.redF(), b.greenF(), b.blueF(), b.alphaF()};
    // Document points step evenly across a row of the grid, so each row is walked by adding.
    const QPointF stepX = pixelToDocument_.map(QPointF(1.5, 0.5)) - pixelToDocument_.map(QPointF(0.5, 0.5));
    const bool deep = !mask_ && image_.format() != QImage::Format_ARGB32_Premultiplied;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        QPointF p = pixelToDocument_.map(QPointF(area.left() + 0.5, y + 0.5));
        for (int x = area.left(); x <= area.right(); ++x, p += stepX) {
            double t = 0;
            if (radial) {
                t = std::hypot(p.x() - start.x(), p.y() - start.y()) / length;
            } else {
                t = ((p.x() - start.x()) * line.x() + (p.y() - start.y()) * line.y()) / lengthSquared;
            }
            t = std::clamp(t, 0.0, 1.0);
            double c[4];
            for (int i = 0; i < 4; ++i) c[i] = ca[i] + (cb[i] - ca[i]) * t;
            const bool inside = canvas_.contains(p);
            const double alpha = inside ? c[3] * opacity * selectionAt(x, y) : 0.0;
            const double keep = 1 - alpha;
            if (mask_) {
                const uchar s = base_.constScanLine(y)[x];
                const double gray = 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2];
                image_.scanLine(y)[x] = uchar(std::lround(std::clamp(gray * 255 * alpha + s * keep, 0.0, 255.0)));
            } else if (deep) {
                const QRgba64 s = reinterpret_cast<const QRgba64*>(base_.constScanLine(y))[x];
                const auto mix = [&](double paint, quint16 own) { return quint16(std::lround(std::clamp(paint * 65535 * alpha + own * keep, 0.0, 65535.0))); };
                reinterpret_cast<QRgba64*>(image_.scanLine(y))[x] =
                    QRgba64::fromRgba64(mix(c[0], s.red()), mix(c[1], s.green()), mix(c[2], s.blue()), mix(1, s.alpha()));
            } else {
                const QRgb s = reinterpret_cast<const QRgb*>(base_.constScanLine(y))[x];
                const auto mix = [&](double paint, int own) { return int(std::lround(std::clamp(paint * 255 * alpha + own * keep, 0.0, 255.0))); };
                reinterpret_cast<QRgb*>(image_.scanLine(y))[x] = qRgba(mix(c[0], qRed(s)), mix(c[1], qGreen(s)), mix(c[2], qBlue(s)), mix(1, qAlpha(s)));
            }
        }
    }
    dirtyCanvas_ = dirtyCanvas_.united(documentRect(area).toAlignedRect().intersected(canvas_.toRect()));
}

void BrushStroke::flush() {
    if (!valid_) return;
    removeTail();
    const qsizetype count = samples_.size();
    if (count >= 2) {
        curve(samples_[count - 2], samples_[count - 1], samples_[std::max<qsizetype>(0, count - 3)], samples_[count - 1],
              pressures_[count - 2], pressures_[count - 1]);
        samples_ = {samples_[count - 1]};
        pressures_ = {pressures_[count - 1]};
    }
    publish();
}

// A centripetal Catmull–Rom piece from `start` to `end`, walked in short straight runs.
void BrushStroke::curve(QPointF start, QPointF end, QPointF before, QPointF after, double pressureA, double pressureB) {
    const auto knot = [](double t, QPointF a, QPointF b) { return t + std::max(0.0001, std::sqrt(std::hypot(b.x() - a.x(), b.y() - a.y()))); };
    const auto mix = [](QPointF a, QPointF b, double ta, double tb, double t) {
        const double wa = (tb - t) / (tb - ta), wb = (t - ta) / (tb - ta);
        return QPointF(a.x() * wa + b.x() * wb, a.y() * wa + b.y() * wb);
    };
    const double t0 = 0, t1 = knot(t0, before, start), t2 = knot(t1, start, end), t3 = knot(t2, end, after);
    const int pieces = std::max(1, int(std::ceil(std::hypot(end.x() - start.x(), end.y() - start.y()) / 2)));
    for (int index = 1; index <= pieces; ++index) {
        const double t = t1 + (t2 - t1) * index / pieces;
        const QPointF a1 = mix(before, start, t0, t1, t), a2 = mix(start, end, t1, t2, t), a3 = mix(end, after, t2, t3, t);
        const QPointF b1 = mix(a1, a2, t0, t2, t), b2 = mix(a2, a3, t1, t3, t);
        const double pressure = pressureA + (pressureB - pressureA) * index / pieces;
        walk(index == pieces ? end : mix(b1, b2, t1, t2, t), pressure);
    }
}

// Evenly spaced dabs along a straight run from the previous dab.
void BrushStroke::walk(QPointF point, double pressure) {
    const double spacing = settings_.dabSpacing();
    if (previous_) {
        const double dx = point.x() - previous_->x(), dy = point.y() - previous_->y();
        const double length = std::hypot(dx, dy);
        if (length > 0) {
            double distance = distanceToNext_;
            while (distance <= length) {
                const double along = distance / length;
                dab(QPointF(previous_->x() + dx * along, previous_->y() + dy * along),
                    previousPressure_ + (pressure - previousPressure_) * along);
                distance += spacing;
            }
            distanceToNext_ = distance - length;
        }
    } else {
        dab(point, pressure);
        distanceToNext_ = spacing;
    }
    previous_ = point;
    previousPressure_ = pressure;
}

void BrushStroke::drawTail(QPointF from, QPointF to, double pressure) {
    const double radius = settings_.tipDiameter() / 2 + 2;
    const QRectF reach = QRectF(from, to).normalized().adjusted(-radius, -radius, radius, radius);
    Tail tail;
    tail.rect = gridRect(reach);
    tail.previous = previous_;
    tail.previousPressure = previousPressure_;
    tail.distanceToNext = distanceToNext_;
    tail.coverage.reserve(size_t(tail.rect.width()) * size_t(std::max(0, tail.rect.height())));
    for (int y = tail.rect.top(); y <= tail.rect.bottom(); ++y) {
        const quint16* row = coverage_.data() + size_t(y) * size_t(gridSize_.width());
        tail.coverage.insert(tail.coverage.end(), row + tail.rect.left(), row + tail.rect.left() + tail.rect.width());
    }
    tail_ = std::move(tail);
    walk(to, pressure);
}

void BrushStroke::removeTail() {
    if (!tail_) return;
    const Tail& tail = *tail_;
    size_t offset = 0;
    for (int y = tail.rect.top(); y <= tail.rect.bottom(); ++y) {
        quint16* row = coverage_.data() + size_t(y) * size_t(gridSize_.width());
        std::copy_n(tail.coverage.data() + offset, size_t(tail.rect.width()), row + tail.rect.left());
        offset += size_t(tail.rect.width());
    }
    dirtyGrid_ = dirtyGrid_.united(tail.rect);
    previous_ = tail.previous;
    previousPressure_ = tail.previousPressure;
    distanceToNext_ = tail.distanceToNext;
    tail_.reset();
}

// MARK: - Dabs

void BrushStroke::dab(QPointF point, double pressure) {
    const auto [scale, strength] = settings_.dynamics(pressure);
    if (strength <= 0) return;
    const double radius = settings_.tipDiameter() / 2 * scale;
    const QRectF circle(point.x() - radius, point.y() - radius, radius * 2, radius * 2);
    if (!circle.intersects(canvas_)) return;
    // On the stroke's grid: an ellipse when the layer is scaled unevenly.
    const QPointF center = documentToPixel_.map(point);
    const double rx = std::max(0.5, radius / scaleX_), ry = std::max(0.5, radius / scaleY_);
    const QRect canvasGrid = gridRect(canvas_);
    const QRect affected = QRectF(center.x() - rx, center.y() - ry, rx * 2, ry * 2).toAlignedRect().intersected(canvasGrid);
    if (affected.isEmpty()) return;
    const double hardness = settings_.hardness;
    const bool hard = hardness >= 1;
    const double edge = std::min(rx, ry); // Pixels across the rim, for antialiasing a hard tip.
    const int width = gridSize_.width();
    for (int y = affected.top(); y <= affected.bottom(); ++y) {
        quint16* row = coverage_.data() + size_t(y) * size_t(width);
        const double dy = (y + 0.5 - center.y()) / ry;
        for (int x = affected.left(); x <= affected.right(); ++x) {
            const double dx = (x + 0.5 - center.x()) / rx;
            const double d = std::sqrt(dx * dx + dy * dy);
            double value;
            if (hard) {
                value = settings_.antialiased ? std::clamp((1 - d) * edge + 0.5, 0.0, 1.0) : (d <= 1 ? 1.0 : 0.0);
            } else {
                if (d >= 1) continue;
                value = d <= hardness ? 1.0 : brushFalloff((d - hardness) / (1 - hardness));
            }
            value *= strength;
            if (value <= 0) continue;
            const double current = row[x] / 65535.0;
            // Hard tips keep their silhouette (lighten); soft ones build up within the stroke (screen).
            const double next = hard ? std::max(current, value) : 1 - (1 - current) * (1 - value);
            row[x] = quint16(std::lround(std::clamp(next, 0.0, 1.0) * 65535));
        }
    }
    dirtyGrid_ = dirtyGrid_.united(affected);
}

// Rebuilds the touched part of the picture: the original pixels, then the color through the coverage.
void BrushStroke::publish() {
    const QRect dirty = dirtyGrid_.intersected(QRect(QPoint(0, 0), gridSize_));
    dirtyGrid_ = QRect();
    if (dirty.isEmpty()) return;
    const double opacity = healMode_ >= 0 ? 0.45 : settings_.opacity;
    // Spot Healing's wash: the area to heal, darkened while it's painted.
    const QColor color = healMode_ >= 0 ? QColor::fromRgbF(0.12f, 0.12f, 0.12f) : settings_.color.toRgb();
    const int width = gridSize_.width();
    if (!sample_.isNull()) {
        // A sample through the coverage: over the pixels, or (replacing) in their place.
        const auto mix = [&](double a, double paint, double paintAlpha, double own, double full) {
            const double keep = replaces_ ? 1 - a : 1 - a * paintAlpha / full;
            return std::clamp(paint * a + own * keep, 0.0, full);
        };
        for (int y = dirty.top(); y <= dirty.bottom(); ++y) {
            const quint16* cov = coverage_.data() + size_t(y) * size_t(width);
            if (mask_) {
                const uchar* src = base_.constScanLine(y);
                const uchar* smp = sample_.constScanLine(y);
                uchar* dst = image_.scanLine(y);
                for (int x = dirty.left(); x <= dirty.right(); ++x) {
                    const double a = cov[x] ? cov[x] / 65535.0 * opacity * selectionAt(x, y) : 0.0;
                    dst[x] = a <= 0 ? src[x] : uchar(std::lround(smp[x] * a + src[x] * (1 - a)));
                }
            } else if (image_.format() == QImage::Format_ARGB32_Premultiplied) {
                const QRgb* src = reinterpret_cast<const QRgb*>(base_.constScanLine(y));
                const QRgb* smp = reinterpret_cast<const QRgb*>(sample_.constScanLine(y));
                QRgb* dst = reinterpret_cast<QRgb*>(image_.scanLine(y));
                for (int x = dirty.left(); x <= dirty.right(); ++x) {
                    const double a = cov[x] ? cov[x] / 65535.0 * opacity * selectionAt(x, y) : 0.0;
                    const QRgb s = src[x], p = smp[x];
                    if (a <= 0) {
                        dst[x] = s;
                        continue;
                    }
                    const double pa = qAlpha(p);
                    dst[x] = qRgba(int(std::lround(mix(a, qRed(p), pa, qRed(s), 255))), int(std::lround(mix(a, qGreen(p), pa, qGreen(s), 255))),
                                   int(std::lround(mix(a, qBlue(p), pa, qBlue(s), 255))), int(std::lround(mix(a, pa, pa, qAlpha(s), 255))));
                }
            } else {
                const QRgba64* src = reinterpret_cast<const QRgba64*>(base_.constScanLine(y));
                const QRgba64* smp = reinterpret_cast<const QRgba64*>(sample_.constScanLine(y));
                QRgba64* dst = reinterpret_cast<QRgba64*>(image_.scanLine(y));
                for (int x = dirty.left(); x <= dirty.right(); ++x) {
                    const double a = cov[x] ? cov[x] / 65535.0 * opacity * selectionAt(x, y) : 0.0;
                    const QRgba64 s = src[x], p = smp[x];
                    if (a <= 0) {
                        dst[x] = s;
                        continue;
                    }
                    const double pa = p.alpha();
                    const auto c = [&](quint16 paint, quint16 own) { return quint16(std::lround(mix(a, paint, pa, own, 65535))); };
                    dst[x] = QRgba64::fromRgba64(c(p.red(), s.red()), c(p.green(), s.green()), c(p.blue(), s.blue()), c(p.alpha(), s.alpha()));
                }
            }
        }
    } else if (mask_) {
        // Gray toward the paint's own gray: white reveals, black hides.
        const double paint = qGray(color.rgb());
        for (int y = dirty.top(); y <= dirty.bottom(); ++y) {
            const uchar* src = base_.constScanLine(y);
            uchar* dst = image_.scanLine(y);
            const quint16* cov = coverage_.data() + size_t(y) * size_t(width);
            for (int x = dirty.left(); x <= dirty.right(); ++x) {
                const double a = cov[x] ? cov[x] / 65535.0 * opacity * selectionAt(x, y) : 0.0;
                dst[x] = a <= 0 ? src[x] : uchar(std::lround(paint * a + src[x] * (1 - a)));
            }
        }
    } else if (image_.format() == QImage::Format_ARGB32_Premultiplied) {
        const double cr = color.redF(), cg = color.greenF(), cb = color.blueF();
        for (int y = dirty.top(); y <= dirty.bottom(); ++y) {
            const QRgb* src = reinterpret_cast<const QRgb*>(base_.constScanLine(y));
            QRgb* dst = reinterpret_cast<QRgb*>(image_.scanLine(y));
            const quint16* cov = coverage_.data() + size_t(y) * size_t(width);
            for (int x = dirty.left(); x <= dirty.right(); ++x) {
                const double a = cov[x] ? cov[x] / 65535.0 * opacity * selectionAt(x, y) : 0.0;
                const QRgb s = src[x];
                if (a <= 0) {
                    dst[x] = s;
                    continue;
                }
                const double keep = 1 - a;
                if (settings_.erasing) {
                    dst[x] = qRgba(int(std::lround(qRed(s) * keep)), int(std::lround(qGreen(s) * keep)), int(std::lround(qBlue(s) * keep)),
                                   int(std::lround(qAlpha(s) * keep)));
                } else {
                    dst[x] = qRgba(int(std::lround(cr * a * 255 + qRed(s) * keep)), int(std::lround(cg * a * 255 + qGreen(s) * keep)),
                                   int(std::lround(cb * a * 255 + qBlue(s) * keep)), int(std::lround(a * 255 + qAlpha(s) * keep)));
                }
            }
        }
    } else {
        // A 16-bit layer keeps 16 bits a channel where it's painted.
        const QRgba64 paint = color.rgba64();
        for (int y = dirty.top(); y <= dirty.bottom(); ++y) {
            const QRgba64* src = reinterpret_cast<const QRgba64*>(base_.constScanLine(y));
            QRgba64* dst = reinterpret_cast<QRgba64*>(image_.scanLine(y));
            const quint16* cov = coverage_.data() + size_t(y) * size_t(width);
            for (int x = dirty.left(); x <= dirty.right(); ++x) {
                const double a = cov[x] ? cov[x] / 65535.0 * opacity * selectionAt(x, y) : 0.0;
                const QRgba64 s = src[x];
                if (a <= 0) {
                    dst[x] = s;
                    continue;
                }
                const double keep = 1 - a;
                const auto mixed = [&](quint16 own, quint16 colorValue) {
                    return quint16(std::lround(std::clamp((settings_.erasing ? 0.0 : colorValue * a) + own * keep, 0.0, 65535.0)));
                };
                dst[x] = QRgba64::fromRgba64(mixed(s.red(), paint.red()), mixed(s.green(), paint.green()), mixed(s.blue(), paint.blue()),
                                             mixed(s.alpha(), 65535));
            }
        }
    }
    dirtyCanvas_ = dirtyCanvas_.united(documentRect(dirty).toAlignedRect().intersected(canvas_.toRect()));
}

void BrushStroke::setSample(QImage sample, bool replaces) {
    if (!valid_ || sample.isNull()) return;
    if (sample.size() != gridSize_) return;
    sample_ = sample.format() == base_.format() ? std::move(sample) : sample.convertToFormat(base_.format());
    replaces_ = replaces;
}

QImage BrushStroke::shiftedSample(QPointF documentOffset) const {
    if (!valid_) return {};
    const QPointF delta = documentToPixel_.map(documentOffset) - documentToPixel_.map(QPointF(0, 0));
    QImage sample(gridSize_, base_.format());
    if (sample.isNull()) return sample;
    sample.fill(mask_ ? Qt::black : Qt::transparent);
    QPainter painter(&sample);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    // Whole pixels move exactly; a scaled layer's fractions are resampled.
    painter.drawImage(-delta, base_);
    return sample;
}

QImage BrushStroke::canvasSample(const QImage& canvasImage, QPointF documentOffset) const {
    if (!valid_ || canvasImage.isNull() || mask_) return {};
    QImage sample(gridSize_, base_.format());
    if (sample.isNull()) return sample;
    sample.fill(Qt::transparent);
    QPainter painter(&sample);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.setTransform(QTransform::fromTranslate(-documentOffset.x(), -documentOffset.y()) * documentToPixel_);
    painter.drawImage(QPointF(0, 0), canvasImage);
    return sample;
}

QImage BrushStroke::blurredSample(double radius, const QImage& canvasImage) const {
    if (!valid_) return {};
    const bool canvas = !canvasImage.isNull() && !mask_;
    const QImage source = canvas ? canvasSample(canvasImage, QPointF()) : base_;
    if (source.isNull()) return {};
    // The canvas's softening, carried into the layer's pixels: wider there when the layer is scaled down.
    const double perPixel = std::max(1e-6, std::sqrt(std::abs(pixelToDocument_.determinant())));
    const double sigma = std::min(std::clamp(radius, 0.5, 50.0) / perPixel, std::max(sourceRect_.width(), sourceRect_.height()) / 2.0);
    // Past the layer's pixels it's clear (a mask keeps its edge), so only they and the room they spread into are blurred;
    // an image of the canvas is softened all over.
    const int margin = int(std::ceil(3 * sigma)) + 1;
    const QRect region = mask_ || canvas ? QRect(QPoint(0, 0), gridSize_)
                                         : sourceRect_.adjusted(-margin, -margin, margin, margin).intersected(QRect(QPoint(0, 0), gridSize_));
    if (region.isEmpty()) return {};
    const Filters::Buffer soft = Filters::gaussianBlur(Filters::toBuffer(source.copy(region)), sigma, mask_ ? 15 : 0);
    QImage part = Filters::fromBuffer(soft, mask_ ? QImage::Format_RGBA8888_Premultiplied : base_.format());
    part = part.convertToFormat(mask_ ? QImage::Format_Grayscale8 : base_.format());
    if (region.size() == gridSize_) return part;
    QImage sample(gridSize_, base_.format());
    if (sample.isNull()) return sample;
    sample.fill(Qt::transparent);
    QPainter painter(&sample);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.drawImage(region.topLeft(), part);
    return sample;
}

void BrushStroke::setHealing(int mode, QImage source) {
    if (!valid_ || mask_) return;
    healMode_ = std::clamp(mode, 0, 2);
    healSource_ = source.size() == gridSize_ ? std::move(source) : QImage();
}

void BrushStroke::heal(quint32 seed) {
    if (!valid_ || healMode_ < 0) return;
    // What the stroke covered, as gray, within the selection.
    const int width = gridSize_.width(), height = gridSize_.height();
    QImage painted(gridSize_, QImage::Format_Grayscale8);
    if (painted.isNull()) return;
    for (int y = 0; y < height; ++y) {
        const quint16* cov = coverage_.data() + size_t(y) * size_t(width);
        uchar* row = painted.scanLine(y);
        for (int x = 0; x < width; ++x) row[x] = cov[x] ? uchar(std::lround(cov[x] / 257.0 * selectionAt(x, y))) : 0;
    }
    long edges[4] = {0, 0, 0, 0};
    heal_coverage_bounds(painted.constBits(), size_t(width), size_t(height), size_t(painted.bytesPerLine()), edges);
    if (edges[2] <= edges[0] || edges[3] <= edges[1]) {
        image_ = base_;
        image_.detach();
        return;
    }
    const QRect spot{QPoint(int(edges[0]), int(edges[1])), QPoint(int(edges[2]) - 1, int(edges[3]) - 1)};
    // Room for the patch search, which looks up to about three spot-widths away.
    const int reach = int(std::ceil((std::max(spot.width(), spot.height()) + 32) * 3.2));
    const QRect region = spot.adjusted(-reach, -reach, reach, reach).intersected(QRect(QPoint(0, 0), gridSize_));
    const bool sampled = !healSource_.isNull();
    QImage pixels = (sampled ? healSource_ : base_).copy(region).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const QImage before = sampled ? pixels.copy() : QImage();
    QImage coverage = painted.copy(region);
    if (pixels.isNull() || coverage.isNull()) return;
    // spot_heal reads the coverage as tightly packed rows.
    std::vector<uint8_t> packed(size_t(region.width()) * size_t(region.height()));
    for (int y = 0; y < region.height(); ++y) std::copy_n(coverage.constScanLine(y), region.width(), packed.data() + size_t(y) * size_t(region.width()));
    if (spot_heal(pixels.bits(), packed.data(), size_t(region.width()), size_t(region.height()), size_t(pixels.bytesPerLine()),
                  float(settings_.opacity), healMode_, seed) != 0)
        return;
    // Healing other layers' pixels: the result replaced them by k = coverage × opacity, healed = before·(1 − k) +
    // repair·k, so the layer takes the repair the same way, layer·(1 − k) + repair·k = healed + (layer − before)·(1 − k).
    if (sampled) {
        const QImage layer = base_.copy(region).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        if (layer.isNull() || before.isNull()) return;
        const float opacity = float(std::clamp(settings_.opacity, 0.0, 1.0));
        for (int y = 0; y < region.height(); ++y) {
            uchar* out = pixels.scanLine(y);
            const uchar* was = before.constScanLine(y);
            const uchar* own = layer.constScanLine(y);
            const uchar* cov = packed.data() + size_t(y) * size_t(region.width());
            for (int x = 0; x < region.width(); ++x) {
                uchar* p = out + 4 * x;
                const uchar* b = was + 4 * x;
                const uchar* l = own + 4 * x;
                if (cov[x] == 0) {
                    std::copy_n(l, 4, p);
                    continue;
                }
                const float keep = 1.0f - cov[x] / 255.0f * opacity;
                float value[4];
                for (int c = 0; c < 4; ++c) value[c] = std::clamp(p[c] + (float(l[c]) - float(b[c])) * keep, 0.0f, 255.0f);
                const float alpha = std::round(value[3]);
                p[3] = uchar(alpha);
                for (int c = 0; c < 3; ++c) p[c] = uchar(std::min(alpha, std::round(value[c])));
            }
        }
    }
    image_ = base_;
    image_.detach();
    QPainter painter(&image_);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.drawImage(region.topLeft(), pixels.convertToFormat(base_.format()));
    painter.end();
    dirtyCanvas_ = dirtyCanvas_.united(documentRect(region).toAlignedRect().intersected(canvas_.toRect()));
}

QRectF BrushStroke::takeDirtyDocumentRect() {
    const QRectF rect = dirtyCanvas_;
    dirtyCanvas_ = QRect();
    return rect;
}

BrushStroke::Result BrushStroke::result(const std::optional<LayerMask>& mask) const {
    Result result;
    if (!valid_) return result;
    if (mask_) {
        // A mask keeps its grid: the whole of it, painted.
        result.image = image_;
        result.transform = baseTransform_;
        return result;
    }
    // Half-open bounds of what has any alpha.
    int minX = gridSize_.width(), minY = gridSize_.height(), maxX = -1, maxY = -1;
    const bool deep = image_.format() != QImage::Format_ARGB32_Premultiplied;
    for (int y = 0; y < gridSize_.height(); ++y) {
        int first = -1, last = -1;
        if (deep) {
            const QRgba64* row = reinterpret_cast<const QRgba64*>(image_.constScanLine(y));
            for (int x = 0; x < gridSize_.width(); ++x)
                if (row[x].alpha() != 0) {
                    if (first < 0) first = x;
                    last = x;
                }
        } else {
            const QRgb* row = reinterpret_cast<const QRgb*>(image_.constScanLine(y));
            for (int x = 0; x < gridSize_.width(); ++x)
                if (qAlpha(row[x]) != 0) {
                    if (first < 0) first = x;
                    last = x;
                }
        }
        if (first < 0) continue;
        minX = std::min(minX, first);
        maxX = std::max(maxX, last);
        minY = std::min(minY, y);
        maxY = std::max(maxY, y);
    }
    if (maxX < 0) {
        // Nothing left: a blank layer over the canvas.
        result.transform = baseTransform_;
        result.transform.origin = QPointF(0, 0);
        result.transform.size = canvas_.size();
        result.transform.rotation = 0;
        result.transform.flipX = result.transform.flipY = false;
        return result;
    }
    const QRect bounds(QPoint(minX, minY), QPoint(maxX, maxY));
    result.image = image_.copy(bounds).convertToFormat(deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_RGBA8888_Premultiplied);
    result.transform = baseTransform_;
    const double sx = baseTransform_.size.width() / originalSize_.width(), sy = baseTransform_.size.height() / originalSize_.height();
    result.transform.size = QSizeF(bounds.width() * sx, bounds.height() * sy);
    const QPointF center = pixelToDocument_.map(QRectF(bounds).center());
    result.transform.origin = center - QPointF(result.transform.size.width() / 2, result.transform.size.height() / 2);
    // A mask covers its layer's pixels, so it grows with them; the new part takes the mask's background.
    // A mask placed apart from the layer stays where it is on the document.
    if (mask && !mask->placement && !mask->pixels.isNull() && bounds != sourceRect_ && mask->pixels.size() != QSize(1, 1)) {
        const QImage& pixels = mask->pixels;
        qint64 total = 0, count = 0;
        for (int y = 0; y < pixels.height(); ++y) {
            const uchar* row = pixels.constScanLine(y);
            const int step = (y == 0 || y == pixels.height() - 1) ? 1 : std::max(1, pixels.width() - 1);
            for (int x = 0; x < pixels.width(); x += step) {
                total += row[x];
                ++count;
            }
        }
        const int background = count ? int(total / count) >= 128 ? 255 : 0 : 255;
        QImage grown(bounds.size(), QImage::Format_Grayscale8);
        grown.fill(QColor(background, background, background));
        QPainter painter(&grown);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(QRectF(sourceRect_.translated(-bounds.topLeft())), pixels);
        painter.end();
        result.grownMask = grown;
    }
    return result;
}

} // namespace pe
