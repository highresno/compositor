#include "document/VectorExport.h"
#include "document/Artboard.h"

#include "document/Flatten.h"
#include "document/Text.h"
#include "document/LayerEffects.h"

#include <QBuffer>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QSet>
#include <QXmlStreamWriter>

#include <cmath>

namespace pe {

namespace {

bool clippedTo(const Document& document, const QUuid& id) {
    for (const Layer& layer : document.layers)
        if (layer.maskSourceID == id) return true;
    return false;
}

bool keepsPath(const Document& document, const Layer& layer) {
    return layer.visible && !layer.isGroup && (liveVector(layer) || liveText(layer)) && layer.blendMode == BlendMode::Normal &&
           layerEffects(layer).kinds().isEmpty() && (!layer.mask || !layer.mask->enabled) && layer.maskSourceID.isNull() &&
           !clippedTo(document, layer.id);
}

bool passesThrough(const Document& document, const Layer& folder) {
    return folder.visible && folder.isGroup && folder.blendMode == BlendMode::Normal && folder.opacity >= 1 &&
           layerEffects(folder).kinds().isEmpty() && !folder.mask && folder.maskSourceID.isNull() && !clippedTo(document, folder.id) &&
           !folder.extra.contains(QStringLiteral("vectorMask"));
}

bool holdsPaths(const Document& document, const Layer& folder) {
    for (const QUuid& id : document.descendantIDs(folder.id))
        if (const Layer* layer = document.layer(id); layer && keepsPath(document, *layer)) return true;
    return false;
}

// The document with only `ids` (and what's inside those that are folders) showing.
Document showingOnly(const Document& document, const QList<QUuid>& ids) {
    QSet<QUuid> shown(ids.begin(), ids.end());
    for (const QUuid& id : ids) shown.unite(document.descendantIDs(id));
    QSet<QUuid> ancestors;
    for (const QUuid& id : ids)
        for (const Layer* layer = document.layer(id); layer && !layer->parentID.isNull(); layer = document.layer(layer->parentID))
            ancestors.insert(layer->parentID);
    Document result = document;
    result.selection.reset();
    for (Layer& layer : result.layers) {
        if (!shown.contains(layer.id) && !ancestors.contains(layer.id)) layer.visible = false;
        // An artboard around the run clips it, but its background is drawn as a path of its own.
        if (ancestors.contains(layer.id))
            if (auto board = artboard(layer); board && board->background) {
                board->background.reset();
                setArtboard(layer, board);
            }
    }
    return result;
}

void flushRaster(const Document& document, QList<QUuid>& run, QList<SceneItem>& items) {
    if (run.isEmpty()) return;
    const QImage flat = flattenDocument(showingOnly(document, run)).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    run.clear();
    // Trimmed to its pixels.
    int left = flat.width(), top = flat.height(), right = -1, bottom = -1;
    for (int y = 0; y < flat.height(); ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(flat.constScanLine(y));
        for (int x = 0; x < flat.width(); ++x)
            if (qAlpha(line[x])) {
                left = std::min(left, x), right = std::max(right, x);
                top = std::min(top, y), bottom = std::max(bottom, y);
            }
    }
    if (right < 0) return;
    SceneItem item;
    item.kind = SceneItem::Raster;
    item.name = QStringLiteral("Pixels");
    item.offset = QPoint(left, top);
    item.image = flat.copy(left, top, right - left + 1, bottom - top + 1);
    items.append(item);
}

// Both clips at once (a vector mask inside an artboard's frame).
std::optional<VectorPath> bothClips(const std::optional<VectorPath>& a, const std::optional<VectorPath>& b) {
    if (!a) return b;
    if (!b) return a;
    return VectorPath::fromPainterPath(a->painterPath().intersected(b->painterPath()));
}

void collect(const Document& document, const QUuid& parent, QList<SceneItem>& items, const std::optional<VectorPath>& clip = std::nullopt) {
    QList<QUuid> run;
    for (int index : document.childIndexes(parent)) {
        const Layer& layer = document.layers[index];
        if (!layer.visible) continue;
        if (keepsPath(document, layer) && liveText(layer)) {
            // Text as its letters' outlines, one path for each color, so it looks the same anywhere.
            flushRaster(document, run, items);
            const auto style = liveText(layer);
            const QSize base = textImageSize(*style);
            const QTransform toDocument = layerToDocument(layer.transform, base);
            const auto outlines = textOutlines(*style);
            if (outlines.size() > 1) items.append(SceneItem{SceneItem::BeginGroup, layer.name});
            for (const auto& [color, outline] : outlines) {
                SceneItem item;
                item.kind = SceneItem::Path;
                item.name = layer.name;
                item.object.path = VectorPath::fromPainterPath(outline);
                item.object.path.fillRule = Qt::WindingFill;
                item.object.style = VectorStyle::filled(color);
                item.object.frame = QSizeF(base);
                item.toDocument = toDocument;
                item.opacity = layer.opacity;
                item.clip = bothClips(vectorMaskEnabled(layer) ? vectorMask(layer) : std::nullopt, clip);
                items.append(item);
            }
            if (outlines.size() > 1) items.append(SceneItem{SceneItem::EndGroup, layer.name});
        } else if (keepsPath(document, layer)) {
            flushRaster(document, run, items);
            SceneItem item;
            item.kind = SceneItem::Path;
            item.name = layer.name;
            item.object = *liveVector(layer);
            item.toDocument = frameToDocument(item.object, layer.transform);
            item.opacity = layer.opacity;
            item.clip = bothClips(vectorMaskEnabled(layer) ? vectorMask(layer) : std::nullopt, clip);
            // Varying strokes go out as filled outlines over the rest (every format draws those the same).
            QList<VectorStroke> varying;
            QList<VectorStroke> even;
            for (const VectorStroke& stroke : item.object.style.strokes) (stroke.profile.isEmpty() ? even : varying).append(stroke);
            if (varying.isEmpty()) {
                items.append(item);
            } else {
                const QPainterPath shape = item.object.path.painterPath();
                // The even strokes stay on the path; the varying ones follow it.
                item.object.style.strokes = even;
                if (!item.object.style.fills.isEmpty() || !even.isEmpty()) items.append(item);
                for (const VectorStroke& stroke : varying) {
                    if (!stroke.paint.isVisible() || stroke.width <= 0) continue;
                    SceneItem outline = item;
                    outline.name = layer.name + QStringLiteral(" Stroke");
                    outline.object.path = VectorPath::fromPainterPath(variableStrokeOutline(shape, stroke));
                    outline.object.path.fillRule = Qt::WindingFill;
                    outline.object.style = VectorStyle();
                    outline.object.style.fills.append(stroke.paint);
                    items.append(outline);
                }
            }
        } else if (passesThrough(document, layer) && holdsPaths(document, layer)) {
            flushRaster(document, run, items);
            items.append(SceneItem{SceneItem::BeginGroup, layer.name});
            std::optional<VectorPath> inner = clip;
            if (const auto board = artboard(layer)) {
                QPainterPath frame;
                frame.addRect(board->rect);
                const VectorPath framePath = VectorPath::fromPainterPath(frame);
                if (board->background && board->background->alpha() > 0) {
                    SceneItem background;
                    background.kind = SceneItem::Path;
                    background.name = layer.name + QStringLiteral(" Background");
                    background.object.path = framePath;
                    background.object.style = VectorStyle::filled(*board->background);
                    background.object.frame = board->rect.size();
                    background.clip = clip;
                    items.append(background);
                }
                inner = bothClips(clip, framePath);
            }
            collect(document, layer.id, items, inner);
            items.append(SceneItem{SceneItem::EndGroup, layer.name});
        } else {
            run.append(layer.id);
        }
    }
    flushRaster(document, run, items);
}

QString number(double value) {
    if (std::abs(value) < 1e-9) return QStringLiteral("0");
    QString text = QString::number(value, 'f', 3);
    while (text.endsWith(QLatin1Char('0'))) text.chop(1);
    if (text.endsWith(QLatin1Char('.'))) text.chop(1);
    return text;
}

QString pathData(const VectorPath& path) {
    QStringList parts;
    const auto point = [](QPointF p) { return number(p.x()) + QLatin1Char(' ') + number(p.y()); };
    for (const VectorContour& contour : path.contours) {
        if (contour.nodes.isEmpty()) continue;
        parts << QStringLiteral("M") + point(contour.nodes.first().point);
        const int n = int(contour.nodes.size());
        const int segments = contour.closed ? n : n - 1;
        for (int i = 0; i < segments; ++i) {
            const VectorNode& a = contour.nodes[i];
            const VectorNode& b = contour.nodes[(i + 1) % n];
            if (!a.hasOut() && !b.hasIn()) parts << QStringLiteral("L") + point(b.point);
            else parts << QStringLiteral("C") + point(a.out) + QLatin1Char(' ') + point(b.in) + QLatin1Char(' ') + point(b.point);
        }
        if (contour.closed) parts << QStringLiteral("Z");
    }
    return parts.join(QLatin1Char(' '));
}

bool allClosed(const VectorPath& path) {
    bool closed = !path.contours.isEmpty();
    for (const VectorContour& c : path.contours) closed = closed && c.closed;
    return closed;
}

QString hex(const QColor& color) { return color.name(QColor::HexRgb); }

// SVG

class SvgWriter {
public:
    explicit SvgWriter(QXmlStreamWriter& xml) : xml_(xml) {}

    void write(const Document& document, const QList<SceneItem>& items, QSize size) {
        xml_.writeStartElement(QStringLiteral("svg"));
        xml_.writeDefaultNamespace(QStringLiteral("http://www.w3.org/2000/svg"));
        xml_.writeNamespace(QStringLiteral("http://www.w3.org/1999/xlink"), QStringLiteral("xlink"));
        xml_.writeAttribute(QStringLiteral("version"), QStringLiteral("1.1"));
        xml_.writeAttribute(QStringLiteral("width"), number(size.width()));
        xml_.writeAttribute(QStringLiteral("height"), number(size.height()));
        xml_.writeAttribute(QStringLiteral("viewBox"), QStringLiteral("0 0 %1 %2").arg(document.width).arg(document.height));
        for (const SceneItem& item : items) {
            switch (item.kind) {
            case SceneItem::BeginGroup:
                xml_.writeStartElement(QStringLiteral("g"));
                xml_.writeAttribute(QStringLiteral("id"), uniqueId(item.name));
                break;
            case SceneItem::EndGroup: xml_.writeEndElement(); break;
            case SceneItem::Raster: writeImage(item); break;
            case SceneItem::Path: writePath(item); break;
            }
        }
        xml_.writeEndElement();
    }

private:
    QString uniqueId(const QString& name) {
        QString base;
        for (QChar c : name) base += c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_') ? c : QLatin1Char('_');
        if (base.isEmpty() || !base.front().isLetter()) base.prepend(QStringLiteral("layer_"));
        QString id = base;
        for (int n = 2; used_.contains(id); ++n) id = base + QLatin1Char('_') + QString::number(n);
        used_.insert(id);
        return id;
    }
    QString nextId(const QString& prefix) { return uniqueId(prefix + QString::number(++counter_)); }

    void writeImage(const SceneItem& item) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        item.image.save(&buffer, "PNG");
        const QString data = QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
        xml_.writeStartElement(QStringLiteral("image"));
        xml_.writeAttribute(QStringLiteral("id"), uniqueId(item.name));
        xml_.writeAttribute(QStringLiteral("x"), number(item.offset.x()));
        xml_.writeAttribute(QStringLiteral("y"), number(item.offset.y()));
        xml_.writeAttribute(QStringLiteral("width"), number(item.image.width()));
        xml_.writeAttribute(QStringLiteral("height"), number(item.image.height()));
        xml_.writeAttribute(QStringLiteral("href"), data);
        xml_.writeAttribute(QStringLiteral("http://www.w3.org/1999/xlink"), QStringLiteral("href"), data);
        xml_.writeEndElement();
    }

    // A gradient's id, defined in user space over the path's box; or the plain color.
    QString paintRef(const VectorPaint& paint, const QRectF& box, double* alpha) {
        *alpha = paint.opacity;
        if (paint.kind == PaintKind::Solid) {
            *alpha *= paint.color.alphaF();
            return hex(paint.color);
        }
        const auto at = [&](QPointF unit) { return QPointF(box.left() + unit.x() * box.width(), box.top() + unit.y() * box.height()); };
        const QString id = nextId(QStringLiteral("gradient"));
        xml_.writeStartElement(QStringLiteral("defs"));
        const bool radial = paint.kind == PaintKind::Radial;
        xml_.writeStartElement(radial ? QStringLiteral("radialGradient") : QStringLiteral("linearGradient"));
        xml_.writeAttribute(QStringLiteral("id"), id);
        xml_.writeAttribute(QStringLiteral("gradientUnits"), QStringLiteral("userSpaceOnUse"));
        const QPointF from = at(paint.from), to = at(paint.to);
        if (radial) {
            xml_.writeAttribute(QStringLiteral("cx"), number(from.x()));
            xml_.writeAttribute(QStringLiteral("cy"), number(from.y()));
            xml_.writeAttribute(QStringLiteral("r"), number(std::max(0.5, QLineF(from, to).length())));
        } else {
            xml_.writeAttribute(QStringLiteral("x1"), number(from.x()));
            xml_.writeAttribute(QStringLiteral("y1"), number(from.y()));
            xml_.writeAttribute(QStringLiteral("x2"), number(to.x()));
            xml_.writeAttribute(QStringLiteral("y2"), number(to.y()));
        }
        QList<std::pair<double, QColor>> stops = paint.stops;
        if (stops.isEmpty()) stops = {{0, paint.color}, {1, QColor(paint.color.red(), paint.color.green(), paint.color.blue(), 0)}};
        for (const auto& [position, color] : stops) {
            xml_.writeStartElement(QStringLiteral("stop"));
            xml_.writeAttribute(QStringLiteral("offset"), number(std::clamp(position, 0.0, 1.0)));
            xml_.writeAttribute(QStringLiteral("stop-color"), hex(color));
            if (color.alpha() < 255) xml_.writeAttribute(QStringLiteral("stop-opacity"), number(color.alphaF()));
            xml_.writeEndElement();
        }
        xml_.writeEndElement();
        xml_.writeEndElement();
        return QStringLiteral("url(#%1)").arg(id);
    }

    void writePath(const SceneItem& item) {
        const VectorPath& path = item.object.path;
        const QString d = pathData(path);
        const QRectF box = path.painterPath().boundingRect();
        const QTransform& m = item.toDocument;
        // The vector mask, in document space, around the layer.
        // The clip goes before the group: an element's attributes can't follow its children.
        QString clip;
        if (item.clip) {
            clip = nextId(QStringLiteral("mask"));
            xml_.writeStartElement(QStringLiteral("defs"));
            xml_.writeStartElement(QStringLiteral("clipPath"));
            xml_.writeAttribute(QStringLiteral("id"), clip);
            xml_.writeStartElement(QStringLiteral("path"));
            xml_.writeAttribute(QStringLiteral("d"), pathData(*item.clip));
            xml_.writeEndElement();
            xml_.writeEndElement();
            xml_.writeEndElement();
        }
        xml_.writeStartElement(QStringLiteral("g"));
        xml_.writeAttribute(QStringLiteral("id"), uniqueId(item.name));
        if (item.opacity < 1) xml_.writeAttribute(QStringLiteral("opacity"), number(item.opacity));
        if (!clip.isEmpty()) xml_.writeAttribute(QStringLiteral("clip-path"), QStringLiteral("url(#%1)").arg(clip));
        xml_.writeStartElement(QStringLiteral("g"));
        xml_.writeAttribute(QStringLiteral("transform"), QStringLiteral("matrix(%1 %2 %3 %4 %5 %6)")
                                                             .arg(number(m.m11()), number(m.m12()), number(m.m21()), number(m.m22()),
                                                                  number(m.dx()), number(m.dy())));
        const QString rule = path.fillRule == Qt::OddEvenFill ? QStringLiteral("evenodd") : QStringLiteral("nonzero");
        const bool closed = allClosed(path);
        // One fill under one centered stroke: a single element, as other apps write it (and read it back as one).
        QList<VectorPaint> fills;
        for (const VectorPaint& fill : item.object.style.fills)
            if (fill.isVisible()) fills.append(fill);
        QList<VectorStroke> strokes;
        for (const VectorStroke& stroke : item.object.style.strokes)
            if (stroke.paint.isVisible() && stroke.width > 0) strokes.append(stroke);
        if (fills.size() <= 1 && strokes.size() == 1 && (!closed || strokes.first().align == StrokeAlign::Center)) {
            double fillAlpha = 1, strokeAlpha = 1;
            const QString fillRef = fills.isEmpty() ? QStringLiteral("none") : paintRef(fills.first(), box, &fillAlpha);
            const QString strokeRef = paintRef(strokes.first().paint, box, &strokeAlpha);
            xml_.writeStartElement(QStringLiteral("path"));
            xml_.writeAttribute(QStringLiteral("d"), d);
            xml_.writeAttribute(QStringLiteral("fill"), fillRef);
            if (!fills.isEmpty()) xml_.writeAttribute(QStringLiteral("fill-rule"), rule);
            if (fillAlpha < 1) xml_.writeAttribute(QStringLiteral("fill-opacity"), number(fillAlpha));
            writeStrokeAttributes(strokes.first(), strokes.first().width, strokeRef, strokeAlpha);
            xml_.writeEndElement();
            xml_.writeEndElement();
            xml_.writeEndElement();
            return;
        }
        for (const VectorPaint& fill : item.object.style.fills) {
            if (!fill.isVisible()) continue;
            double alpha = 1;
            const QString ref = paintRef(fill, box, &alpha);
            xml_.writeStartElement(QStringLiteral("path"));
            xml_.writeAttribute(QStringLiteral("d"), d);
            xml_.writeAttribute(QStringLiteral("fill"), ref);
            xml_.writeAttribute(QStringLiteral("fill-rule"), rule);
            if (alpha < 1) xml_.writeAttribute(QStringLiteral("fill-opacity"), number(alpha));
            xml_.writeEndElement();
        }
        for (const VectorStroke& stroke : item.object.style.strokes) {
            if (!stroke.paint.isVisible() || stroke.width <= 0) continue;
            const StrokeAlign align = closed ? stroke.align : StrokeAlign::Center;
            const double width = stroke.width * (align == StrokeAlign::Center ? 1 : 2);
            double alpha = 1;
            const QString ref = paintRef(stroke.paint, box, &alpha);
            bool wrapped = false;
            if (align != StrokeAlign::Center) {
                // Inside: clipped to the shape; outside: the shape masked away.
                const QString id = nextId(align == StrokeAlign::Inside ? QStringLiteral("inside") : QStringLiteral("outside"));
                xml_.writeStartElement(QStringLiteral("defs"));
                if (align == StrokeAlign::Inside) {
                    xml_.writeStartElement(QStringLiteral("clipPath"));
                    xml_.writeAttribute(QStringLiteral("id"), id);
                    xml_.writeStartElement(QStringLiteral("path"));
                    xml_.writeAttribute(QStringLiteral("d"), d);
                    xml_.writeAttribute(QStringLiteral("clip-rule"), rule);
                    xml_.writeEndElement();
                    xml_.writeEndElement();
                } else {
                    const QRectF around = box.adjusted(-width * 2, -width * 2, width * 2, width * 2);
                    xml_.writeStartElement(QStringLiteral("mask"));
                    xml_.writeAttribute(QStringLiteral("id"), id);
                    xml_.writeAttribute(QStringLiteral("maskUnits"), QStringLiteral("userSpaceOnUse"));
                    xml_.writeAttribute(QStringLiteral("x"), number(around.x()));
                    xml_.writeAttribute(QStringLiteral("y"), number(around.y()));
                    xml_.writeAttribute(QStringLiteral("width"), number(around.width()));
                    xml_.writeAttribute(QStringLiteral("height"), number(around.height()));
                    xml_.writeStartElement(QStringLiteral("rect"));
                    xml_.writeAttribute(QStringLiteral("x"), number(around.x()));
                    xml_.writeAttribute(QStringLiteral("y"), number(around.y()));
                    xml_.writeAttribute(QStringLiteral("width"), number(around.width()));
                    xml_.writeAttribute(QStringLiteral("height"), number(around.height()));
                    xml_.writeAttribute(QStringLiteral("fill"), QStringLiteral("white"));
                    xml_.writeEndElement();
                    xml_.writeStartElement(QStringLiteral("path"));
                    xml_.writeAttribute(QStringLiteral("d"), d);
                    xml_.writeAttribute(QStringLiteral("fill"), QStringLiteral("black"));
                    xml_.writeAttribute(QStringLiteral("fill-rule"), rule);
                    xml_.writeEndElement();
                    xml_.writeEndElement();
                }
                xml_.writeEndElement();
                xml_.writeStartElement(QStringLiteral("g"));
                xml_.writeAttribute(align == StrokeAlign::Inside ? QStringLiteral("clip-path") : QStringLiteral("mask"),
                                    QStringLiteral("url(#%1)").arg(id));
                wrapped = true;
            }
            xml_.writeStartElement(QStringLiteral("path"));
            xml_.writeAttribute(QStringLiteral("d"), d);
            xml_.writeAttribute(QStringLiteral("fill"), QStringLiteral("none"));
            writeStrokeAttributes(stroke, width, ref, alpha);
            xml_.writeEndElement();
            if (wrapped) xml_.writeEndElement();
        }
        xml_.writeEndElement();
        xml_.writeEndElement();
    }

    void writeStrokeAttributes(const VectorStroke& stroke, double width, const QString& ref, double alpha) {
        xml_.writeAttribute(QStringLiteral("stroke"), ref);
        xml_.writeAttribute(QStringLiteral("stroke-width"), number(width));
        if (alpha < 1) xml_.writeAttribute(QStringLiteral("stroke-opacity"), number(alpha));
        xml_.writeAttribute(QStringLiteral("stroke-linecap"), stroke.cap == Qt::RoundCap    ? QStringLiteral("round")
                                                              : stroke.cap == Qt::SquareCap ? QStringLiteral("square")
                                                                                            : QStringLiteral("butt"));
        xml_.writeAttribute(QStringLiteral("stroke-linejoin"), stroke.join == Qt::RoundJoin   ? QStringLiteral("round")
                                                               : stroke.join == Qt::BevelJoin ? QStringLiteral("bevel")
                                                                                              : QStringLiteral("miter"));
        if (stroke.join == Qt::MiterJoin) xml_.writeAttribute(QStringLiteral("stroke-miterlimit"), number(stroke.miterLimit));
        if (!stroke.dashes.isEmpty()) {
            QStringList dashes;
            for (double dash : stroke.dashes) dashes << number(std::max(0.01, dash) * width);
            xml_.writeAttribute(QStringLiteral("stroke-dasharray"), dashes.join(QLatin1Char(' ')));
        }
    }

    QXmlStreamWriter& xml_;
    QSet<QString> used_;
    int counter_ = 0;
};

} // namespace

QList<SceneItem> VectorExport::scene(const Document& document) {
    QList<SceneItem> items;
    collect(document, QUuid(), items);
    return items;
}

bool VectorExport::hasPaths(const Document& document) {
    for (const Layer& layer : document.layers)
        if (keepsPath(document, layer) && document.isEffectivelyVisible(layer)) return true;
    return false;
}

QByteArray VectorExport::svg(const Document& document, QSize size) {
    if (size.isEmpty()) size = document.size();
    QByteArray data;
    QXmlStreamWriter xml(&data);
    xml.setAutoFormatting(true);
    xml.setAutoFormattingIndent(1);
    xml.writeStartDocument();
    SvgWriter(xml).write(document, scene(document), size);
    xml.writeEndDocument();
    return data;
}

void VectorExport::paint(QPainter& painter, const Document& document) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    for (const SceneItem& item : scene(document)) {
        if (item.kind == SceneItem::Raster) {
            painter.drawImage(item.offset, item.image);
        } else if (item.kind == SceneItem::Path) {
            painter.save();
            if (item.clip) painter.setClipPath(item.clip->painterPath(), Qt::IntersectClip);
            painter.setOpacity(painter.opacity() * item.opacity);
            painter.setTransform(item.toDocument, true);
            paintVector(painter, item.object.path, item.object.style, 1);
            painter.restore();
        }
    }
    painter.restore();
}

QByteArray VectorExport::pdf(const Document& document, QSize size, const std::optional<QColor>& background) {
    if (size.isEmpty()) size = document.size();
    const double resolution = document.resolution > 0 ? document.resolution : 72;
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    QPdfWriter writer(&buffer);
    writer.setCreator(QStringLiteral("PhotoEditor"));
    writer.setResolution(int(std::lround(resolution)));
    const QSizeF points(size.width() * 72.0 / resolution, size.height() * 72.0 / resolution);
    writer.setPageSize(QPageSize(points, QPageSize::Point, {}, QPageSize::ExactMatch));
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));
    QPainter painter(&writer);
    if (background) {
        QColor fill = *background;
        fill.setAlpha(255);
        painter.fillRect(QRect(QPoint(0, 0), size), fill);
    }
    painter.scale(double(size.width()) / document.width, double(size.height()) / document.height);
    paint(painter, document);
    painter.end();
    return data;
}

// MARK: EPS

namespace {

class EpsWriter {
public:
    EpsWriter(const Document& document) : height_(document.height) {}
    QByteArray out;

    void line(const QString& text) { out += text.toLatin1() + '\n'; }
    QString p(QPointF point) const { return number(point.x()) + QLatin1Char(' ') + number(height_ - point.y()); }

    void path(const VectorPath& path, const QTransform& map) {
        line(QStringLiteral("newpath"));
        for (const VectorContour& contour : path.contours) {
            if (contour.nodes.isEmpty()) continue;
            line(p(map.map(contour.nodes.first().point)) + QStringLiteral(" moveto"));
            const int n = int(contour.nodes.size());
            const int segments = contour.closed ? n : n - 1;
            for (int i = 0; i < segments; ++i) {
                const VectorNode& a = contour.nodes[i];
                const VectorNode& b = contour.nodes[(i + 1) % n];
                if (!a.hasOut() && !b.hasIn()) line(p(map.map(b.point)) + QStringLiteral(" lineto"));
                else line(p(map.map(a.out)) + QLatin1Char(' ') + p(map.map(b.in)) + QLatin1Char(' ') + p(map.map(b.point)) + QStringLiteral(" curveto"));
            }
            if (contour.closed) line(QStringLiteral("closepath"));
        }
    }

    QString rgb(const QColor& color) const {
        return QStringLiteral("%1 %2 %3").arg(number(color.redF()), number(color.greenF()), number(color.blueF()));
    }

    // A gradient as a level 3 shading over the current clip; the box in document space through `map`.
    void shade(const VectorPaint& paint, const QRectF& box, const QTransform& map) {
        const auto at = [&](QPointF unit) { return map.map(QPointF(box.left() + unit.x() * box.width(), box.top() + unit.y() * box.height())); };
        QList<std::pair<double, QColor>> stops = paint.stops;
        if (stops.size() < 2) stops = {{0, paint.color}, {1, paint.color}};
        // Stitched two-color functions between the stops.
        QStringList functions, bounds, encode;
        for (int i = 0; i + 1 < stops.size(); ++i) {
            functions << QStringLiteral("<< /FunctionType 2 /Domain [0 1] /C0 [%1] /C1 [%2] /N 1 >>").arg(rgb(stops[i].second), rgb(stops[i + 1].second));
            if (i > 0) bounds << number(stops[i].first);
            encode << QStringLiteral("0 1");
        }
        const QPointF from = at(paint.from), to = at(paint.to);
        QString coords;
        if (paint.kind == PaintKind::Radial) {
            const double r = std::max(0.5, QLineF(from, to).length());
            coords = QStringLiteral("/ShadingType 3 /Coords [%1 %2 0 %1 %2 %3]").arg(number(from.x()), number(height_ - from.y()), number(r));
        } else {
            coords = QStringLiteral("/ShadingType 2 /Coords [%1 %2]").arg(p(from), p(to));
        }
        line(QStringLiteral("<< %1 /ColorSpace /DeviceRGB /Extend [true true] /Function << /FunctionType 3 /Domain [%4 %5] /Functions [%2] /Bounds [%3] /Encode [%6] >> >> shfill")
                 .arg(coords, functions.join(QLatin1Char(' ')), bounds.join(QLatin1Char(' ')), number(stops.first().first),
                      number(stops.last().first), encode.join(QLatin1Char(' '))));
    }

    void image(const SceneItem& item) {
        const QImage rgba = item.image.convertToFormat(QImage::Format_RGBA8888);
        const int w = rgba.width(), h = rgba.height();
        line(QStringLiteral("gsave"));
        line(QStringLiteral("%1 %2 translate %3 %4 scale").arg(number(item.offset.x()), number(height_ - item.offset.y() - h), number(w), number(h)));
        line(QStringLiteral("/DeviceRGB setcolorspace"));
        // The pixels with their alpha as a mask, interleaved: mask, red, green, blue.
        line(QStringLiteral("<< /ImageType 3 /InterleaveType 1"));
        line(QStringLiteral(" /DataDict << /ImageType 1 /Width %1 /Height %2 /BitsPerComponent 8 /Decode [0 1 0 1 0 1] /ImageMatrix [%1 0 0 -%2 0 %2] /DataSource currentfile /ASCIIHexDecode filter >>").arg(w).arg(h));
        line(QStringLiteral(" /MaskDict << /ImageType 1 /Width %1 /Height %2 /BitsPerComponent 8 /Decode [1 0] /ImageMatrix [%1 0 0 -%2 0 %2] >>").arg(w).arg(h));
        line(QStringLiteral(">> image"));
        QByteArray hexLine;
        for (int y = 0; y < h; ++y) {
            const uchar* row = rgba.constScanLine(y);
            for (int x = 0; x < w; ++x) {
                const uchar* px = row + x * 4;
                const int a = px[3];
                // Unpremultiplied colors, the mask on or off at half.
                const uchar sample[4] = {uchar(a >= 128 ? 255 : 0), px[0], px[1], px[2]};
                for (uchar s : sample) {
                    static const char digits[] = "0123456789abcdef";
                    hexLine += digits[s >> 4];
                    hexLine += digits[s & 15];
                }
                if (hexLine.size() >= 120) {
                    out += hexLine + '\n';
                    hexLine.clear();
                }
            }
        }
        out += hexLine + ">\n";
        line(QStringLiteral("grestore"));
    }

    void vector(const SceneItem& item) {
        const VectorPath& path = item.object.path;
        const QRectF box = path.painterPath().boundingRect();
        const QTransform& map = item.toDocument;
        const bool evenOdd = path.fillRule == Qt::OddEvenFill;
        line(QStringLiteral("gsave"));
        if (item.clip) {
            this->path(*item.clip, QTransform());
            line(QStringLiteral("clip newpath"));
        }
        for (const VectorPaint& fill : item.object.style.fills) {
            if (!fill.isVisible()) continue;
            line(QStringLiteral("gsave"));
            this->path(path, map);
            if (fill.kind == PaintKind::Solid) line(rgb(fill.color) + (evenOdd ? QStringLiteral(" setrgbcolor eofill") : QStringLiteral(" setrgbcolor fill")));
            else {
                line(evenOdd ? QStringLiteral("eoclip") : QStringLiteral("clip"));
                shade(fill, box, map);
            }
            line(QStringLiteral("grestore"));
        }
        // Strokes in the object's own space, so they scale with it as on the canvas.
        const double scale = std::sqrt(std::abs(map.determinant()));
        const bool closed = allClosed(path);
        for (const VectorStroke& stroke : item.object.style.strokes) {
            if (!stroke.paint.isVisible() || stroke.width <= 0) continue;
            const StrokeAlign align = closed ? stroke.align : StrokeAlign::Center;
            const double width = stroke.width * scale * (align == StrokeAlign::Center ? 1 : 2);
            line(QStringLiteral("gsave"));
            if (align == StrokeAlign::Inside) {
                this->path(path, map);
                line(evenOdd ? QStringLiteral("eoclip") : QStringLiteral("clip"));
            } else if (align == StrokeAlign::Outside) {
                // Everything but the shape: a big box with the path cut out.
                const QRectF around = map.mapRect(box).adjusted(-width * 2, -width * 2, width * 2, width * 2);
                this->path(path, map);
                line(QStringLiteral("%1 moveto %2 lineto %3 lineto %4 lineto closepath eoclip")
                         .arg(p(around.topLeft()), p(around.topRight()), p(around.bottomRight()), p(around.bottomLeft())));
            }
            this->path(path, map);
            line(QStringLiteral("%1 setlinewidth %2 setlinecap %3 setlinejoin %4 setmiterlimit")
                     .arg(number(width))
                     .arg(stroke.cap == Qt::RoundCap ? 1 : stroke.cap == Qt::SquareCap ? 2 : 0)
                     .arg(stroke.join == Qt::RoundJoin ? 1 : stroke.join == Qt::BevelJoin ? 2 : 0)
                     .arg(number(std::max(1.0, stroke.miterLimit))));
            if (!stroke.dashes.isEmpty()) {
                QStringList dashes;
                for (double dash : stroke.dashes) dashes << number(std::max(0.01, dash) * width);
                line(QStringLiteral("[%1] 0 setdash").arg(dashes.join(QLatin1Char(' '))));
            }
            if (stroke.paint.kind == PaintKind::Solid) line(rgb(stroke.paint.color) + QStringLiteral(" setrgbcolor stroke"));
            else {
                line(QStringLiteral("strokepath clip"));
                shade(stroke.paint, box, map);
            }
            line(QStringLiteral("grestore"));
        }
        line(QStringLiteral("grestore"));
    }

private:
    double height_;
};

} // namespace

QByteArray VectorExport::eps(const Document& document) {
    EpsWriter writer(document);
    const double resolution = document.resolution > 0 ? document.resolution : 72;
    const double toPoints = 72.0 / resolution;
    writer.line(QStringLiteral("%!PS-Adobe-3.0 EPSF-3.0"));
    writer.line(QStringLiteral("%%BoundingBox: 0 0 %1 %2").arg(int(std::ceil(document.width * toPoints))).arg(int(std::ceil(document.height * toPoints))));
    writer.line(QStringLiteral("%%HiResBoundingBox: 0 0 %1 %2").arg(number(document.width * toPoints), number(document.height * toPoints)));
    writer.line(QStringLiteral("%%Creator: PhotoEditor"));
    writer.line(QStringLiteral("%%LanguageLevel: 3"));
    writer.line(QStringLiteral("%%Pages: 1"));
    writer.line(QStringLiteral("%%EndComments"));
    writer.line(QStringLiteral("%%Page: 1 1"));
    writer.line(QStringLiteral("gsave"));
    writer.line(QStringLiteral("%1 %1 scale").arg(number(toPoints)));
    for (const SceneItem& item : VectorExport::scene(document)) {
        if (item.kind == SceneItem::Raster) writer.image(item);
        else if (item.kind == SceneItem::Path) writer.vector(item);
    }
    writer.line(QStringLiteral("grestore"));
    writer.line(QStringLiteral("showpage"));
    writer.line(QStringLiteral("%%EOF"));
    return writer.out;
}

} // namespace pe
