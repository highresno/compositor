#include "render/CanvasView.h"
#include "render/Navigator.h"
#include "render/CanvasTextEditor.h"

#include "document/Artboard.h"
#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "document/SharpRender.h"
#include "document/Navigation.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"

#ifdef PE_HAS_RHI
#include "render/GpuCanvasSurface.h"
#endif

#include <QGuiApplication>
#include <QKeyEvent>
#include <QTabletEvent>
#include <QApplication>
#include <QPainter>
#include <QPainterPathStroker>
#include <QPainterPath>
#include <QWheelEvent>
#include <QPointingDevice>
#include <QDateTime>
#include <QLineF>
#include <QPolygonF>
#include <cmath>
#include <cstring>
#include <numbers>

namespace pe {

namespace {

double token(const char* key) { return Theme::size(QString::fromLatin1(key)); }

// `to` turned to the nearest 45° around `from`, as Shift does.
QPointF constrainedTo45(QPointF from, QPointF to) {
    const QPointF d = to - from;
    const double angle = std::round(std::atan2(d.y(), d.x()) / (std::numbers::pi / 4)) * (std::numbers::pi / 4);
    const double length = std::hypot(d.x(), d.y());
    return from + QPointF(std::cos(angle), std::sin(angle)) * length;
}

// Drawn over the canvas (and over the GPU surface): the Move tool's box and handles, snap lines and the drag's size
// label (TransformOverlay.swift). It never takes the mouse.
class CanvasOverlay : public QWidget {
public:
    explicit CanvasOverlay(CanvasView* canvas) : QWidget(canvas), canvas_(canvas) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
    }
    EditorSession* session = nullptr;

protected:
    void paintEvent(QPaintEvent*) override {
        if (!session || !session->document()) return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor accent = Theme::color(QStringLiteral("color.accent"));
        // Zoomed in: paths and text drawn sharp over the document's enlarged pixels.
        if (const QImage& sharp = canvas_->sharpImage(); !sharp.isNull()) {
            const QRectF region = canvas_->sharpRegion();
            painter.drawImage(QRectF(canvas_->viewPoint(region.topLeft()), canvas_->viewPoint(region.bottomRight())), sharp);
        }
        paintPixelGrid(painter);
        paintGrid(painter);
        paintGuides(painter);
        paintSelection(painter);
        paintLassoDraft(painter);
        paintCrop(painter);
        paintDistances(painter);
        paintFilterHandles(painter);
        paintGradientLine(painter);
        paintShapeDraft(painter);
        paintArtboards(painter);
        paintVectorOverlay(painter);
        if (const auto box = canvas_->typeBox()) {
            QPen pen(Theme::color(QStringLiteral("color.accent")), 1, Qt::DashLine);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(*box);
        }
        // The box text is typed in, while it's typed.
        if (session->textDraft() && canvas_->textEditor()) {
            const QRectF box = session->textDraftRect();
            QPen pen(Theme::color(QStringLiteral("color.accent")), 1);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(QRectF(canvas_->viewPoint(box.topLeft()), canvas_->viewPoint(box.bottomRight())));
            const double side = token("size.transform.handle");
            painter.setBrush(Theme::color(QStringLiteral("color.overlay.handleFill")));
            painter.setRenderHint(QPainter::Antialiasing, false);
            for (const QPointF& point : canvas_->textBoxHandles())
                painter.drawRect(QRectF(std::round(point.x() - side / 2), std::round(point.y() - side / 2), side, side));
            painter.setRenderHint(QPainter::Antialiasing);
        }
        paintSampleRing(painter);
        const QList<QPointF> handles = canvas_->transformHandles();
        if (handles.size() == 8) {
            // Just the accent line: a dark line behind it read as a grey halo around the box.
            QPolygonF box{handles[0], handles[2], handles[4], handles[6]};
            painter.setPen(QPen(accent, 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawPolygon(box);
            const double side = token("size.transform.handle");
            painter.setBrush(Theme::color(QStringLiteral("color.overlay.handleFill")));
            painter.setRenderHint(QPainter::Antialiasing, false);
            for (const QPointF& point : handles)
                painter.drawRect(QRectF(std::round(point.x() - side / 2), std::round(point.y() - side / 2), side, side));
            painter.setRenderHint(QPainter::Antialiasing);
        }
        // The brush circle: white under black, so it shows on any picture.
        if (const auto circle = canvas_->brushCircle()) {
            painter.setBrush(Qt::NoBrush);
            const auto ring = [&](const QRectF& rect, bool dashed) {
                QPen outer(Theme::color(QStringLiteral("color.brushCursor.outer")), token("size.brushCursor.outerWidth"));
                QPen inner(Theme::color(QStringLiteral("color.brushCursor.inner")), token("size.brushCursor.innerWidth"));
                if (dashed) {
                    outer.setDashPattern({4 / outer.widthF(), 3 / outer.widthF()});
                    inner.setDashPattern({4, 3});
                }
                painter.setPen(outer);
                painter.drawEllipse(rect);
                painter.setPen(inner);
                painter.drawEllipse(rect);
            };
            ring(*circle, false);
            if (const auto hardness = canvas_->brushHardnessShown(); hardness && *hardness > 0) {
                const double inset = circle->width() * (1 - *hardness) / 2;
                ring(circle->adjusted(inset, inset, -inset, -inset), true);
            }
        }
        // Clone Stamp's source: a crosshair where the brush copies from.
        if (const auto source = canvas_->cloneSourceMark()) {
            const double arm = token("size.cloneSource.arm");
            for (const auto& [color, width] : {std::pair{Theme::color(QStringLiteral("color.brushCursor.outer")), token("size.brushCursor.outerWidth")},
                                               std::pair{Theme::color(QStringLiteral("color.brushCursor.inner")), token("size.brushCursor.innerWidth")}}) {
                painter.setPen(QPen(color, width));
                painter.drawLine(*source - QPointF(arm, 0), *source + QPointF(arm, 0));
                painter.drawLine(*source - QPointF(0, arm), *source + QPointF(0, arm));
            }
        }
        // Snap lines across the canvas.
        const QSizeF size = QSizeF(session->document()->size());
        painter.setPen(QPen(accent, 1));
        for (double x : session->snapGuidesX())
            painter.drawLine(canvas_->viewPoint(QPointF(x, 0)), canvas_->viewPoint(QPointF(x, size.height())));
        for (double y : session->snapGuidesY())
            painter.drawLine(canvas_->viewPoint(QPointF(0, y)), canvas_->viewPoint(QPointF(size.width(), y)));
        // The size or angle beside the pointer, the other side of it near the view's edge.
        if (!canvas_->dragLabel().isEmpty()) {
            QFont font = Theme::font(FontRole::Small);
            font.setWeight(QFont::Medium);
            painter.setFont(font);
            const QSizeF text = painter.fontMetrics().size(Qt::TextSingleLine, canvas_->dragLabel());
            const double padX = token("size.transform.labelPaddingX"), padY = token("size.transform.labelPaddingY");
            const double offset = token("size.transform.labelOffset");
            const QPointF corner = canvas_->dragLabelPoint();
            QRectF label(corner.x() + offset, corner.y() - offset - (text.height() + padY * 2), text.width() + padX * 2, text.height() + padY * 2);
            if (label.right() > width() - 4) label.moveLeft(corner.x() - offset - label.width());
            if (label.top() < 4) label.moveTop(corner.y() + offset);
            painter.setPen(Qt::NoPen);
            painter.setBrush(Theme::color(QStringLiteral("color.overlay.labelBackground")));
            const double radius = token("size.transform.labelRadius");
            painter.drawRoundedRect(label, radius, radius);
            painter.setPen(Theme::color(QStringLiteral("color.overlay.labelText")));
            painter.drawText(label, Qt::AlignCenter, canvas_->dragLabel());
        }
    }

private:
    // The layout grid over the document: majors in the chosen style, dotted subdivisions, both in the chosen color.
    // One-screen-pixel lines on document pixel boundaries over the image, from 800%.
    void paintPixelGrid(QPainter& painter) {
        if (!canvas_->showsPixelGrid() || canvas_->viewport().zoom() < Theme::size(QStringLiteral("size.canvas.pixelGridZoom"))) return;
        const QTransform toView = canvas_->documentToView();
        const QRectF canvas = toView.mapRect(QRectF(QPointF(), QSizeF(session->document()->size())));
        const QRectF area = canvas.intersected(QRectF(rect()));
        if (area.isEmpty()) return;
        const QTransform toDocument = toView.inverted();
        const QPointF first = toDocument.map(area.topLeft()), last = toDocument.map(area.bottomRight());
        QList<QLineF> lines;
        for (int column = int(std::ceil(first.x())); column <= int(std::floor(last.x())); ++column) {
            const double x = toView.map(QPointF(column, 0)).x();
            lines.append(QLineF(x, area.top(), x, area.bottom()));
        }
        for (int row = int(std::ceil(first.y())); row <= int(std::floor(last.y())); ++row) {
            const double y = toView.map(QPointF(0, row)).y();
            lines.append(QLineF(area.left(), y, area.right(), y));
        }
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(Theme::color(QStringLiteral("color.canvas.pixelGrid")), 0));
        painter.drawLines(lines);
        painter.restore();
    }

    void paintGrid(QPainter& painter) {
        const auto grid = session->visibleGrid();
        if (!grid) return;
        const auto& [layout, appearance] = *grid;
        const QSizeF size(session->document()->size());
        const QTransform toView = canvas_->documentToView();
        const double scale = toView.m11();
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, false);
        QColor color = appearance.color();
        const auto lines = [&](bool majors) {
            QList<QLineF> result;
            for (double x : layout.lines(size.width()))
                if (layout.isMajor(x) == majors) result.append(toView.map(QLineF(x, 0, x, size.height())));
            for (double y : layout.lines(size.height()))
                if (layout.isMajor(y) == majors) result.append(toView.map(QLineF(0, y, size.width(), y)));
            return result;
        };
        if (layout.step() * scale >= 4) {
            color.setAlphaF(float(appearance.subdivisionAlpha()));
            QPen dotted(color, 0);
            dotted.setDashPattern({1, 2});
            painter.setPen(dotted);
            painter.drawLines(lines(false));
        }
        color.setAlphaF(float(appearance.majorAlpha()));
        QPen major(color, 0);
        if (const QList<double> dashes = appearance.dashes(); !dashes.isEmpty()) major.setDashPattern(QList<qreal>(dashes.begin(), dashes.end()));
        painter.setPen(major);
        painter.drawLines(lines(true));
        painter.restore();
    }

    // Guides span the whole view, past the canvas.
    void paintGuides(QPainter& painter) {
        if (!session->guidesShown()) return;
        const QList<Guide> guides = session->displayedGuides();
        if (guides.isEmpty()) return;
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(Theme::color(QStringLiteral("color.guide")), 0));
        for (const Guide& guide : guides) {
            const QPointF at = canvas_->viewPoint(QPointF(guide.position, guide.position));
            if (guide.axis == Qt::Vertical) painter.drawLine(QPointF(at.x(), 0), QPointF(at.x(), height()));
            else painter.drawLine(QPointF(0, at.y()), QPointF(width(), at.y()));
        }
        painter.restore();
    }

    // View › Show › Distances: pink lines with short bars at the ends and the length on a pink tag in the middle.
    void paintDistances(QPainter& painter) {
        const QList<DistanceLine>& lines = session->distanceLines();
        if (lines.isEmpty()) return;
        const QColor color = Theme::color(QStringLiteral("color.distance"));
        const double bar = token("size.distance.bar");
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(color, 1));
        QFont font = this->font();
        font.setPixelSize(int(token("size.distance.fontSize")));
        font.setWeight(QFont::Medium);
        painter.setFont(font);
        const QFontMetricsF metrics(font);
        const double padX = token("size.distance.labelPadX"), padY = token("size.distance.labelPadY");
        const double radius = token("size.distance.labelRadius");
        for (const DistanceLine& line : lines) {
            const QPointF start = canvas_->viewPoint(line.horizontal ? QPointF(line.from, line.across) : QPointF(line.across, line.from));
            const QPointF end = canvas_->viewPoint(line.horizontal ? QPointF(line.to, line.across) : QPointF(line.across, line.to));
            painter.drawLine(start, end);
            for (const QPointF& p : {start, end})
                painter.drawLine(line.horizontal ? QLineF(p.x(), p.y() - bar, p.x(), p.y() + bar) : QLineF(p.x() - bar, p.y(), p.x() + bar, p.y()));
        }
        painter.setRenderHint(QPainter::Antialiasing, true);
        for (const DistanceLine& line : lines) {
            const QPointF start = canvas_->viewPoint(line.horizontal ? QPointF(line.from, line.across) : QPointF(line.across, line.from));
            const QPointF end = canvas_->viewPoint(line.horizontal ? QPointF(line.to, line.across) : QPointF(line.across, line.to));
            const QString text = QStringLiteral("%1 px").arg(qRound(line.length()));
            const QSizeF size(metrics.horizontalAdvance(text), metrics.height());
            const QPointF mid = (start + end) / 2;
            const QRectF label(mid.x() - size.width() / 2 - padX, mid.y() - size.height() / 2 - padY, size.width() + 2 * padX, size.height() + 2 * padY);
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            painter.drawRoundedRect(label, radius, radius);
            painter.setPen(Theme::color(QStringLiteral("color.distance.text")));
            painter.drawText(label, Qt::AlignCenter, text);
        }
        painter.restore();
    }

    // The Eyedropper's ring: the sampled color over the color before it, on a gray band (SampleRingOverlay.swift).
    void paintSampleRing(QPainter& painter) {
        const auto ring = canvas_->sampleRing();
        if (!ring) return;
        painter.save();
        const QRectF box(ring->at - QPointF(43, 43), QSizeF(86, 86));
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.sampleBand")), 24));
        painter.drawEllipse(box);
        for (const auto& [color, top] : {std::pair{ring->sampled, true}, std::pair{ring->original, false}}) {
            painter.save();
            painter.setClipRect(QRectF(ring->at.x() - 60, top ? ring->at.y() - 60 : ring->at.y(), 120, 60));
            painter.setPen(QPen(color, 16));
            painter.drawEllipse(box);
            painter.restore();
        }
        painter.restore();
    }

    // Camera Raw's Guided Upright lines, stored as 0–1 image coordinates from the lower left of the layer, with the one
    // being drawn (CameraRawGeometryGuideOverlay).
    void paintCameraRawGuides(QPainter& painter, const EditorSession::AdjustmentEdit& edit) {
        const CameraRawGeometrySettings& geometry = edit.settings.filter.cameraRaw.geometry;
        const auto& draft = edit.cameraRaw.guideDraft;
        if (geometry.upright != CameraRawUpright::Guided && !draft) return;
        const QSizeF size = edit.original.size();
        const auto toView = [&](double x, double y) {
            return canvas_->viewPoint(edit.pixelToDocument.map(QPointF(x * size.width(), (1 - y) * size.height())));
        };
        std::vector<std::pair<QPointF, QPointF>> lines;
        for (const CameraRawGeometryGuide& g : geometry.guides) lines.emplace_back(toView(g.startX, g.startY), toView(g.endX, g.endY));
        if (draft) lines.emplace_back(toView(draft->first.x(), draft->first.y()), toView(draft->second.x(), draft->second.y()));
        painter.setBrush(Qt::NoBrush);
        for (const auto& [a, b] : lines) {
            painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.haloSoft")), 3));
            painter.drawLine(a, b);
            painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.guide")), 1.5));
            painter.drawLine(a, b);
            painter.setBrush(Theme::color(QStringLiteral("color.overlay.guide")));
            painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.haloSoft")), 1));
            painter.drawEllipse(a, 3.5, 3.5);
            painter.drawEllipse(b, 3.5, 3.5);
            painter.setBrush(Qt::NoBrush);
        }
    }

    // The crop frame: everything outside it shaded, a white edge, thirds, and square handles.
    // Progressive Blur's line, sharp end solid and blurred end a soft ring, with Radial's circle; RGB Split's Radial
    // center as a crosshair (TransformOverlay.swift drawProgressiveLine, drawRGBSplitCenter).
    // The shape being dragged out, in the color it will be made in, with its inside stroke.
    void paintShapeDraft(QPainter& painter) {
        const auto& draft = session->shapeDraft();
        if (!draft) return;
        const bool line = draft->style.kind == ShapeKind::Line;
        if (line ? (draft->rect.width() <= 0 && draft->rect.height() <= 0) : draft->rect.isEmpty()) return;
        const double scale = canvas_->viewport().pointsPerPixel();
        if (line) {
            const auto ends = session->shapeLineEnds();
            if (!ends) return;
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            strokeShapeLine(painter, canvas_->viewPoint(ends->first), canvas_->viewPoint(ends->second),
                            std::max(1.0, draft->style.lineWidth.value_or(4) * scale), draft->style.lineStyle, draft->style.lineCap, draft->style.color);
            painter.restore();
            return;
        }
        const QRectF rect(canvas_->viewPoint(draft->rect.topLeft()), canvas_->viewPoint(draft->rect.bottomRight()));
        paintShape(painter, draft->style, rect.normalized(), scale);
    }

    // The Pen's path as it's drawn, with the segment to the pointer; the Node tool's path with its points and the
    // selected points' handles (Affinity's look: hollow squares, filled when selected, round handle ends).
    // Each artboard's name above its frame and a faint line around it; the selected one's frame and handles with the
    // Artboard tool; the frame being dragged out.
    void paintArtboards(QPainter& painter) {
        const Document document = session->artboardDragging() ? session->displayDocument() : *session->document();
        const QList<const Layer*> boards = artboards(document);
        const QColor accent = Theme::color(QStringLiteral("color.accent"));
        const bool tool = canvas_->tool() == Tool::Artboard;
        const Layer* active = artboardOf(document, document.activeLayerID);
        painter.save();
        QFont font = Theme::font(FontRole::Small);
        painter.setFont(font);
        for (const Layer* layer : boards) {
            if (!layer->visible) continue;
            const QRectF rect = artboard(*layer)->rect;
            const QRectF view(canvas_->viewPoint(rect.topLeft()), canvas_->viewPoint(rect.bottomRight()));
            const bool picked = layer == active;
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(picked && tool ? accent : Theme::color(QStringLiteral("color.artboard.frame")), 1));
            painter.drawRect(view);
            painter.setPen(picked ? accent : Theme::color(QStringLiteral("color.artboard.label")));
            const QString name = painter.fontMetrics().elidedText(layer->name, Qt::ElideRight, int(std::max(40.0, view.width())));
            painter.drawText(QPointF(view.left(), view.top() - token("size.artboard.labelGap")), name);
            if (picked && tool) {
                const double side = token("size.vector.node");
                painter.setPen(QPen(accent, 1));
                painter.setBrush(Theme::color(QStringLiteral("color.overlay.handleFill")));
                for (const QPointF& unit : TransformMath::handles()) {
                    const QPointF p(view.left() + view.width() * unit.x(), view.top() + view.height() * unit.y());
                    painter.drawRect(QRectF(p.x() - side / 2, p.y() - side / 2, side, side));
                }
            }
        }
        if (const auto draft = canvas_->artboardDraft()) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(accent, 1, Qt::DashLine));
            painter.drawRect(QRectF(canvas_->viewPoint(draft->topLeft()), canvas_->viewPoint(draft->bottomRight())));
        }
        painter.restore();
    }

    void paintVectorOverlay(QPainter& painter) {
        const QColor accent = Theme::color(QStringLiteral("color.accent"));
        const QColor halo = Theme::color(QStringLiteral("color.overlay.haloSoft"));
        const QColor fillColor = Theme::color(QStringLiteral("color.overlay.handleFill"));
        const double side = token("size.vector.node");
        const QTransform toView = canvas_->documentToView();
        const auto outline = [&](const QPainterPath& path) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(halo, 3));
            painter.drawPath(path);
            painter.setPen(QPen(accent, 1.25));
            painter.drawPath(path);
        };
        const auto anchor = [&](QPointF p, bool selected) {
            const QPointF v = toView.map(p);
            painter.setPen(QPen(accent, 1.25));
            painter.setBrush(selected ? QBrush(accent) : QBrush(fillColor));
            painter.drawRect(QRectF(v.x() - side / 2, v.y() - side / 2, side, side));
        };
        const auto handle = [&](QPointF at, QPointF end) {
            const QPointF a = toView.map(at), e = toView.map(end);
            painter.setPen(QPen(accent, 1));
            painter.drawLine(a, e);
            painter.setBrush(fillColor);
            painter.drawEllipse(e, side / 2 - 0.5, side / 2 - 0.5);
        };
        if (canvas_->outlineView() && session->document()) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.outline")), 1));
            const Document& document = *session->document();
            for (const Layer& layer : document.layers)
                if (document.isEffectivelyVisible(layer) && liveVector(layer)) painter.drawPath(toView.map(documentPath(layer).painterPath()));
        }
        if (const auto& snap = session->vectorSnap(); snap && (canvas_->tool() == Tool::Pen || canvas_->tool() == Tool::Node)) {
            // Where the point snapped: a small cross in a ring.
            const QPointF v = toView.map(*snap);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.snap")), 1.25));
            painter.drawEllipse(v, side, side);
            painter.drawLine(v - QPointF(side * 1.6, 0), v + QPointF(side * 1.6, 0));
            painter.drawLine(v - QPointF(0, side * 1.6), v + QPointF(0, side * 1.6));
        }
        if (const auto& points = canvas_->pencilPoints(); points.size() > 1) {
            QPainterPath line;
            line.addPolygon(toView.map(QPolygonF(points)));
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(accent, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(line);
            return;
        }
        if (const auto& knife = canvas_->knifeLine()) {
            painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.halo")), 3));
            painter.drawLine(toView.map(knife->first), toView.map(knife->second));
            painter.setPen(QPen(accent, 1, Qt::DashLine));
            painter.drawLine(toView.map(knife->first), toView.map(knife->second));
        }
        if (const auto& pen = session->penDraft()) {
            outline(toView.map(pen->path.painterPath()));
            const VectorContour& last = pen->path.contours.last();
            if (!last.nodes.isEmpty() && !pen->dragging) {
                // The next segment, curving as the last point's handle says.
                const VectorNode& end = last.nodes.last();
                QPainterPath next;
                next.moveTo(end.point);
                if (end.hasOut()) next.cubicTo(end.out, pen->hover, pen->hover);
                else next.lineTo(pen->hover);
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(accent, 1, Qt::DashLine));
                painter.drawPath(toView.map(next));
            }
            for (const VectorNode& node : last.nodes) {
                if (&node == &last.nodes.last()) {
                    if (node.hasIn()) handle(node.point, node.in);
                    if (node.hasOut()) handle(node.point, node.out);
                }
                anchor(node.point, &node == &last.nodes.last());
            }
            return;
        }
        if (canvas_->tool() != Tool::Node && canvas_->tool() != Tool::Knife) return;
        const VectorPath path = session->nodePath();
        if (path.isEmpty()) return;
        outline(toView.map(path.painterPath()));
        using Part = EditorSession::NodeRef::Part;
        const auto& selected = session->selectedNodes();
        for (int c = 0; c < path.contours.size(); ++c)
            for (int i = 0; i < path.contours[c].nodes.size(); ++i) {
                const VectorNode& node = path.contours[c].nodes[i];
                const bool on = selected.contains(EditorSession::NodeRef{c, i, Part::Anchor});
                if (on && node.hasIn()) handle(node.point, node.in);
                if (on && node.hasOut()) handle(node.point, node.out);
            }
        for (int c = 0; c < path.contours.size(); ++c)
            for (int i = 0; i < path.contours[c].nodes.size(); ++i)
                anchor(path.contours[c].nodes[i].point, selected.contains(EditorSession::NodeRef{c, i, Part::Anchor}));
    }

    // The pending gradient's line, its ends filled with their colors over gray; radial, a faint rim where it ends.
    void paintGradientLine(QPainter& painter) {
        const auto& line = session->gradientEdit();
        if (!line || !line->hasLine()) return;
        const QPointF start = canvas_->viewPoint(line->start), end = canvas_->viewPoint(line->end);
        painter.save();
        painter.setBrush(Qt::NoBrush);
        if (session->gradientSettings().shape == GradientShape::Radial) {
            const double radius = std::hypot(end.x() - start.x(), end.y() - start.y());
            QPen pen(Theme::color(QStringLiteral("color.overlay.haloFaint")), 2);
            pen.setDashPattern({2, 2});
            painter.setPen(pen);
            painter.drawEllipse(start, radius, radius);
            pen = QPen(Theme::color(QStringLiteral("color.overlay.lineSoft")), 1);
            pen.setDashPattern({4, 4});
            painter.setPen(pen);
            painter.drawEllipse(start, radius, radius);
        }
        painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.halo")), 3));
        painter.drawLine(start, end);
        painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.line")), 1));
        painter.drawLine(start, end);
        // The palette's colors, not a mask's black and white.
        QColor first = session->foregroundColor(), last = first;
        if (session->gradientSettings().style == GradientStyle::ForegroundToBackground) last = session->backgroundColor();
        else last.setAlphaF(0);
        if (session->gradientSettings().reversed) std::swap(first, last);
        for (const auto& [point, color] : {std::pair{start, first}, std::pair{end, last}}) {
            painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.handleEdge")), 1));
            painter.setBrush(Theme::color(QStringLiteral("color.overlay.handleFill")));
            painter.drawEllipse(point, 6, 6);
            painter.setPen(Qt::NoPen);
            painter.setBrush(Theme::color(QStringLiteral("color.overlay.handleBack")));
            painter.drawEllipse(point, 3.5, 3.5);
            painter.setBrush(color);
            painter.drawEllipse(point, 3.5, 3.5);
        }
        painter.restore();
    }

    void paintFilterHandles(QPainter& painter) {
        const auto* edit = session->adjustmentEdit();
        if (!edit) return;
        const FilterSettings& f = edit->settings.filter;
        painter.save();
        if (edit->settings.kind == AdjustmentKind::ProgressiveBlur && f.progressiveStart && f.progressiveEnd) {
            const QPointF start = canvas_->viewPoint(*f.progressiveStart), end = canvas_->viewPoint(*f.progressiveEnd);
            painter.setBrush(Qt::NoBrush);
            if (f.progressiveRadial) {
                const double radius = std::hypot(end.x() - start.x(), end.y() - start.y());
                QPen pen(Theme::color(QStringLiteral("color.overlay.haloFaint")), 2);
                pen.setDashPattern({2, 2});
                painter.setPen(pen);
                painter.drawEllipse(start, radius, radius);
                pen = QPen(Theme::color(QStringLiteral("color.overlay.lineSoft")), 1);
                pen.setDashPattern({4, 4});
                painter.setPen(pen);
                painter.drawEllipse(start, radius, radius);
            }
            painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.halo")), 3));
            painter.drawLine(start, end);
            painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.line")), 1));
            painter.drawLine(start, end);
            painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.handleEdge")), 1));
            painter.setBrush(Theme::color(QStringLiteral("color.overlay.handleFill")));
            painter.drawEllipse(start, 6, 6);
            painter.setBrush(Theme::color(QStringLiteral("color.overlay.handleBlurred")));
            painter.drawEllipse(end, 6, 6);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.line")), 2));
            painter.drawEllipse(end, 5, 5);
        }
        const std::optional<QPointF> marked = edit->settings.kind == AdjustmentKind::RGBSplit && f.rgbSplitRadial ? f.rgbSplitCenter
                                              : edit->settings.kind == AdjustmentKind::VolumetricLight      ? f.volumetric.center
                                                                                                             : std::nullopt;
        if (edit->settings.kind == AdjustmentKind::CameraRaw) paintCameraRawGuides(painter, *edit);
        if (marked) {
            const QPointF c = canvas_->viewPoint(*marked);
            painter.setBrush(Qt::NoBrush);
            for (const auto& [width, color] : {std::pair{3.0, Theme::color(QStringLiteral("color.overlay.halo"))}, std::pair{1.0, Theme::color(QStringLiteral("color.overlay.line"))}}) {
                painter.setPen(QPen(color, width));
                painter.drawEllipse(c, 7, 7);
                painter.drawLine(QPointF(c.x() - 12, c.y()), QPointF(c.x() - 4, c.y()));
                painter.drawLine(QPointF(c.x() + 4, c.y()), QPointF(c.x() + 12, c.y()));
                painter.drawLine(QPointF(c.x(), c.y() - 12), QPointF(c.x(), c.y() - 4));
                painter.drawLine(QPointF(c.x(), c.y() + 4), QPointF(c.x(), c.y() + 12));
            }
        }
        painter.restore();
    }

    void paintCrop(QPainter& painter) {
        const auto frame = canvas_->cropViewRect();
        if (!frame) return;
        const QRectF rect = *frame;
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, false);
        QPainterPath shade;
        shade.setFillRule(Qt::OddEvenFill);
        shade.addRect(QRectF(this->rect()));
        shade.addRect(rect);
        painter.fillPath(shade, Theme::color(QStringLiteral("color.crop.shade")));
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::color(QStringLiteral("color.crop.frame")), 1));
        painter.drawRect(rect);
        painter.setPen(QPen(Theme::color(QStringLiteral("color.crop.thirds")), 1));
        for (int index = 1; index <= 2; ++index) {
            const double fraction = index / 3.0;
            painter.drawLine(QPointF(rect.left() + rect.width() * fraction, rect.top()), QPointF(rect.left() + rect.width() * fraction, rect.bottom()));
            painter.drawLine(QPointF(rect.left(), rect.top() + rect.height() * fraction), QPointF(rect.right(), rect.top() + rect.height() * fraction));
        }
        const double side = token("size.crop.handle");
        painter.setBrush(Theme::color(QStringLiteral("color.crop.handleFill")));
        painter.setPen(QPen(Theme::color(QStringLiteral("color.crop.handleStroke")), 1));
        for (const QPointF& point : canvas_->cropHandles())
            painter.drawRect(QRectF(std::round(point.x() - side / 2), std::round(point.y() - side / 2), side, side));
        painter.restore();
    }

    // Marching ants: a white line under an animated black dash.
    void paintSelection(QPainter& painter) {
        const auto selection = session->displayedSelection();
        if (!selection || selection->isEmpty() || !session->showsSelectionEdges()) return;
        const QPainterPath path = canvas_->documentToView().map(selection->path);
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::color(QStringLiteral("color.selection.antsLight")), 1));
        painter.drawPath(path);
        QPen dash(Theme::color(QStringLiteral("color.selection.antsDark")), 1);
        const double length = token("size.selection.antsDash");
        dash.setDashPattern({length, length});
        dash.setDashOffset(canvas_->antsPhase());
        painter.setPen(dash);
        painter.drawPath(path);
        painter.restore();
    }

    // The outline being drawn: a white line on a darker, wider one.
    void paintLassoDraft(QPainter& painter) {
        const auto& draft = session->lassoDraft();
        if (!draft || draft->points.isEmpty()) return;
        const QTransform toView = canvas_->documentToView();
        QList<QPointF> points;
        for (const QPointF& p : draft->points) points.append(toView.map(p));
        if (draft->kind == OutlineKind::Polygonal && draft->cursor) points.append(toView.map(*draft->cursor));
        QPainterPath path;
        if (draft->kind == OutlineKind::Ellipse && points.size() == 4) {
            QRectF box(points[0], points[0]);
            for (const QPointF& p : points) box = box.united(QRectF(p, p));
            path.addEllipse(box);
        } else {
            path.moveTo(points.first());
            for (qsizetype i = 1; i < points.size(); ++i) path.lineTo(points[i]);
            if (draft->kind == OutlineKind::Rectangle) path.closeSubpath();
        }
        painter.save();
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::color(QStringLiteral("color.selection.draftOuter")), token("size.selection.draftOuterWidth")));
        painter.drawPath(path);
        painter.setPen(QPen(Theme::color(QStringLiteral("color.selection.draftInner")), token("size.selection.draftInnerWidth")));
        painter.drawPath(path);
        if (draft->kind == OutlineKind::Polygonal) {
            // The first corner: click it to close the outline.
            const double side = token("size.selection.polygonHandle");
            const QPointF first = points.first();
            painter.setRenderHint(QPainter::Antialiasing, false);
            painter.setBrush(Theme::color(QStringLiteral("color.selection.antsLight")));
            painter.setPen(QPen(Theme::color(QStringLiteral("color.selection.antsDark")), 1));
            painter.drawRect(QRectF(std::round(first.x() - side / 2), std::round(first.y() - side / 2), side, side));
        }
        painter.restore();
    }

    CanvasView* canvas_;
};

} // namespace

CanvasView::CanvasView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("Canvas"));
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    connect(&Theme::instance(), &Theme::changed, this, &CanvasView::refreshView);
#ifdef PE_HAS_RHI
    // The GPU canvas on a real screen. The offscreen platform (screenshots in CI) and PE_SOFTWARE_CANVAS=1
    // keep the Qt-painted canvas, which draws the same picture.
    if (QGuiApplication::platformName() != QLatin1String("offscreen") && qEnvironmentVariableIntValue("PE_SOFTWARE_CANVAS") == 0) {
        auto* surface = new GpuCanvasSurface(this);
        connect(surface, &QRhiWidget::renderFailed, this, &CanvasView::dropGpuSurface);
        gpu_ = surface;
    }
#endif
    overlay_ = new CanvasOverlay(this);
    overlay_->raise();
    navigator_ = new NavigatorMinimap(this);
    sharpTimer_.setSingleShot(true);
    sharpTimer_.setInterval(90);
    connect(&sharpTimer_, &QTimer::timeout, this, &CanvasView::renderSharpView);
    antsTimer_.setInterval(int(Theme::size(QStringLiteral("size.selection.antsInterval"))));
    connect(&antsTimer_, &QTimer::timeout, this, [this] {
        antsPhase_ = (antsPhase_ + 1) % 8;
        overlay_->update();
    });
}

void CanvasView::setTool(Tool tool) {
    if (drag_) finishTransformDrag(true);
    distortDrag_.reset();
    if (session_ && !session_->distanceLines().isEmpty()) session_->setDistanceLines({});
    if (session_ && session_->transformEdit() && tool != Tool::Move) session_->commitTransform();
    if (painting_) finishBrush();
    tipDrag_.reset();
    if (guideDragging_ && session_) session_->cancelGuideDrag();
    guideDragging_ = false;
    if (session_) {
        if (selectionDragStart_ || pixelMoveStart_) finishSelectionDrag();
        session_->cancelLasso();
    }
    selectionDragging_ = false;
    cropDrag_.reset();
    cropSnap_.reset();
    if (session_ && tool_ == Tool::Crop && tool != Tool::Crop) session_->cancelCrop();
    if (session_ && tool != Tool::Pen) session_->finishPen();
    if (session_ && tool != Tool::Node) session_->endNodeDrag();
    pencilPoints_.clear();
    knifeLine_.reset();
    artboardDraft_.reset();
    if (session_) session_->endArtboardDrag();
    tool_ = tool;
    if (session_ && tool_ == Tool::Crop) session_->startCrop();
    updateCursor();
    overlay_->update();
}

QString CanvasView::rendererDescription() const {
#ifdef PE_HAS_RHI
    if (auto* surface = qobject_cast<GpuCanvasSurface*>(gpu_.data())) return surface->description();
#endif
    return QStringLiteral("Qt (software)");
}

void CanvasView::dropGpuSurface() {
    qWarning() << "The GPU canvas couldn't start; drawing the canvas with Qt instead";
    if (gpu_) gpu_->deleteLater();
    gpu_ = nullptr;
    update();
}

CanvasTextEditor* CanvasView::textEditor() const { return textEditor_; }

QList<QPointF> CanvasView::textBoxHandles() const {
    if (!session_ || !session_->textDraft() || !textEditor_) return {};
    const QRectF box(viewPoint(session_->textDraftRect().topLeft()), viewPoint(session_->textDraftRect().bottomRight()));
    QList<QPointF> points;
    for (const QPointF& unit : TransformMath::handles())
        points.append(QPointF(box.left() + unit.x() * box.width(), box.top() + unit.y() * box.height()));
    return points;
}

// A band along each edge of the box, as the Move tool's box has, rather than only the handle squares.
std::optional<int> CanvasView::textBoxHandleAt(QPointF point) const {
    if (!session_ || !session_->textDraft() || !textEditor_) return std::nullopt;
    const QRectF box(viewPoint(session_->textDraftRect().topLeft()), viewPoint(session_->textDraftRect().bottomRight()));
    const double reach = std::min(token("size.transform.edgeReach"), std::min(box.width(), box.height()) / 3);
    if (!box.adjusted(-reach, -reach, reach, reach).contains(point)) return std::nullopt;
    const bool left = point.x() <= box.left() + reach, right = point.x() >= box.right() - reach;
    const bool top = point.y() <= box.top() + reach, bottom = point.y() >= box.bottom() - reach;
    if (left && top) return 0;
    if (right && top) return 2;
    if (right && bottom) return 4;
    if (left && bottom) return 6;
    if (top) return 1;
    if (right) return 3;
    if (bottom) return 5;
    if (left) return 7;
    return std::nullopt;
}

std::optional<QRectF> CanvasView::typeBox() const {
    if (!typePress_ || std::hypot(typePointer_.x() - typePress_->x(), typePointer_.y() - typePress_->y()) <= 4) return std::nullopt;
    return QRectF(*typePress_, typePointer_).normalized();
}

// One editor while the session has text being typed.
void CanvasView::syncTextEditor() {
    const bool typing = session_ && session_->textDraft().has_value();
    if (!typing) {
        if (textEditor_) {
            textEditor_->deleteLater();
            textEditor_ = nullptr;
            setFocus(Qt::OtherFocusReason);
        }
        overlay_->update();
        return;
    }
    if (!textEditor_) textEditor_ = new CanvasTextEditor(this, session_);
    else textEditor_->rebuild();
    overlay_->update();
}

void CanvasView::refreshView() {
    // A sharp copy of the old view is stale once anything moves or changes; another follows when the view settles.
    sharp_ = {};
    sharpRegion_ = {};
    if (viewport_.zoom() > 1.05 && flattenedFrom_) sharpTimer_.start();
    else sharpTimer_.stop();
    overlay_->update();
    if (textEditor_) textEditor_->place();
#ifdef PE_HAS_RHI
    if (auto* surface = qobject_cast<GpuCanvasSurface*>(gpu_.data())) {
        GpuCanvasSurface::Frame frame;
        frame.documentRect = flattened_.isNull() ? QRectF() : viewport_.documentRect(documentSize());
        frame.squarePixels = viewport_.zoom() >= 1;
        frame.surround = surroundColor();
        surface->setFrame(frame);
        return;
    }
#endif
    update();
}

void CanvasView::renderSharpView() {
    if (!session_ || !flattenedFrom_ || !proofed_.isNull() || viewport_.zoom() <= 1.05) return;
    const QRectF visible = viewport_.visibleDocumentRect(documentSize()).intersected(QRectF(QPointF(0, 0), documentSize()));
    const QRectF region = QRectF(visible.toAlignedRect());
    if (region.isEmpty()) return;
    sharp_ = renderSharp(*flattenedFrom_, region, viewport_.zoom());
    sharpRegion_ = sharp_.isNull() ? QRectF() : region;
    overlay_->update();
}

void CanvasView::setSession(EditorSession* session) {
    if (session_) disconnect(session_, nullptr, this, nullptr);
    session_ = session;
    navigator_->setSession(session);
    if (session_) {
        connect(session_, &EditorSession::documentChanged, this, &CanvasView::documentChanged);
        connect(session_, &EditorSession::canvasPreviewChanged, this, &CanvasView::documentChanged);
        connect(session_, &EditorSession::overlayChanged, overlay_, qOverload<>(&QWidget::update));
        connect(session_, &EditorSession::adjustmentChanged, overlay_, qOverload<>(&QWidget::update));
        connect(session_, &EditorSession::activeLayerChanged, overlay_, qOverload<>(&QWidget::update));
        connect(session_, &EditorSession::brushPainted, this, &CanvasView::brushPainted);
        connect(session_, &EditorSession::selectionDraftChanged, overlay_, qOverload<>(&QWidget::update));
        connect(session_, &EditorSession::gradientChanged, overlay_, qOverload<>(&QWidget::update));
        connect(session_, &EditorSession::shapeChanged, overlay_, qOverload<>(&QWidget::update));
        connect(session_, &EditorSession::vectorChanged, overlay_, qOverload<>(&QWidget::update));
        connect(session_, &EditorSession::textChanged, this, &CanvasView::syncTextEditor);
        connect(session_, &EditorSession::textDraftEdited, overlay_, qOverload<>(&QWidget::update));
        connect(session_, &EditorSession::cropChanged, overlay_, qOverload<>(&QWidget::update));
        connect(session_, &EditorSession::viewOptionsChanged, overlay_, qOverload<>(&QWidget::update));
        connect(session_, &EditorSession::viewOptionsChanged, this, [this] { refreshProof(false); });
        connect(session_, &EditorSession::brushSettingsChanged, overlay_, qOverload<>(&QWidget::update));
        connect(session_, &EditorSession::colorPickerChanged, this, [this] {
            updateCursor();
            overlay_->update();
            // An effect's color in the picker previews on the layer as it moves.
            if ((session_->effectsEditing() || session_->pickerPreviewsLayer() || session_->pickerPreviewsVector()) && session_->colorPicker()) documentChanged();
        });
    }
    static_cast<CanvasOverlay*>(overlay_)->session = session;
    documentChanged();
}

QSizeF CanvasView::documentSize() const {
    return session_ && session_->document() ? QSizeF(session_->document()->size()) : QSizeF();
}

void CanvasView::documentChanged() {
    const auto& document = session_ ? session_->document() : std::optional<Document>();
    if (!document) {
        flattened_ = {};
        proofed_ = {};
        flattenedFrom_.reset();
        updateAntsTimer();
        lastDocumentID_ = {};
        lastDocumentSize_ = {};
        refreshView();
        overlay_->update();
        emit viewportChanged();
        return;
    }
    // A change to the selection alone leaves the picture as it was.
    Document shown = session_->displayDocument();
    shown.selection.reset();
    // Outline view: the paths are drawn by the overlay as lines instead.
    if (outlineView_)
        for (Layer& layer : shown.layers)
            if (liveVector(layer)) layer.visible = false;
    if (!flattenedFrom_ || flattened_.isNull() || !(*flattenedFrom_ == shown)) {
        flattened_ = flattenDocument(shown);
        flattenedFrom_ = std::move(shown);
        refreshProof(true);
    }
    updateAntsTimer();
    // A new document, or one whose canvas changed size, fits the window again (stopping at 100%).
    if (document->id != lastDocumentID_ || document->size() != lastDocumentSize_) {
        lastDocumentID_ = document->id;
        lastDocumentSize_ = document->size();
        viewport_.fit(documentSize(), false, Theme::size(QStringLiteral("size.canvas.fitMargin")));
        emit viewportChanged();
    }
    refreshView();
}

void CanvasView::fit(bool enlarging) {
    if (documentSize().isEmpty()) return;
    viewport_.fit(documentSize(), enlarging, Theme::size(QStringLiteral("size.canvas.fitMargin")));
    refreshView();
    emit viewportChanged();
}

void CanvasView::centerOn(QPointF point) {
    if (documentSize().isEmpty()) return;
    viewport_.centerOn(point, documentSize());
    refreshView();
    emit viewportChanged();
}

QColor CanvasView::surroundColor() const {
    return Theme::color(canvasOnly_ ? QStringLiteral("color.canvasOnly.surround") : QStringLiteral("color.surface.canvasSurround"));
}

void CanvasView::setCanvasOnly(bool on) {
    if (canvasOnly_ == on) return;
    canvasOnly_ = on;
    navigator_->refresh();
    refreshView();
}

void CanvasView::zoomToActualPixels() {
    if (documentSize().isEmpty()) return;
    viewport_.setZoom(1, viewport_.center(), documentSize());
    refreshView();
    emit viewportChanged();
}

void CanvasView::zoomByStep(int step) {
    if (documentSize().isEmpty()) return;
    const double target = viewport_.keyboardZoomTarget(step);
    if (target == viewport_.zoom()) return;
    viewport_.setZoom(target, viewport_.center(), documentSize());
    refreshView();
    emit viewportChanged();
}

void CanvasView::zoomTo(double value) {
    if (documentSize().isEmpty()) return;
    viewport_.setZoom(value, viewport_.center(), documentSize());
    refreshView();
    emit viewportChanged();
}

void CanvasView::frameSelected() {
    const QSizeF size = documentSize();
    if (size.isEmpty()) return;
    QRectF area;
    if (session_ && session_->selection() && !session_->selection()->isEmpty())
        area = session_->selection()->coverageBounds();
    else if (const Layer* layer = session_ ? session_->activeLayer() : nullptr; layer && !layer->isGroup && !layer->image.isNull())
        area = TransformMath::bounds(layer->transform);
    area = area.intersected(QRectF(QPointF(0, 0), size));
    if (area.isEmpty()) {
        fit(true);
        return;
    }
    viewport_.frame(area, size, Theme::size(QStringLiteral("size.canvas.fitMargin")));
    refreshView();
    emit viewportChanged();
}

void CanvasView::setOutlineView(bool on) {
    if (outlineView_ == on) return;
    outlineView_ = on;
    flattenedFrom_.reset();
    documentChanged();
    overlay_->update();
}

void CanvasView::setShowsPixelGrid(bool on) {
    showsPixelGrid_ = on;
    overlay_->update();
}

void CanvasView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (gpu_) gpu_->setGeometry(rect());
    overlay_->setGeometry(rect());
    overlay_->raise();
    updateViewportSize();
}

void CanvasView::updateViewportSize() {
    const QSizeF doc = documentSize();
    viewport_.resize(QSizeF(size()), devicePixelRatioF(), doc.isEmpty() ? nullptr : &doc,
                     Theme::size(QStringLiteral("size.canvas.fitMargin")));
    refreshView();
    emit viewportChanged();
}

bool CanvasView::event(QEvent* event) {
    const bool handled = QWidget::event(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    // Dragged to a screen with another Windows scale, the window may keep its size; the view still has to rescale,
    // or outlines drawn over the picture land beside the pointer.
    if (event->type() == QEvent::DevicePixelRatioChange && devicePixelRatioF() != viewport_.backingScale()) updateViewportSize();
#endif
    return handled;
}

void CanvasView::paintShadow(QPainter& painter, const QRectF& rect) const {
    // A soft drop shadow under the document, 3 points down with a 14-point blur, drawn as fading outlines.
    const QColor shadow = Theme::color(QStringLiteral("color.canvas.shadow"));
    const double blur = Theme::size(QStringLiteral("size.canvas.shadowBlur"));
    const QRectF base = rect.translated(0, Theme::size(QStringLiteral("size.canvas.shadowOffsetY")));
    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setRenderHint(QPainter::Antialiasing);
    const int steps = 7;
    for (int i = steps; i >= 1; --i) {
        const double spread = blur * i / steps;
        QColor c = shadow;
        c.setAlphaF(shadow.alphaF() / steps * 1.4);
        painter.setBrush(c);
        painter.drawRoundedRect(base.adjusted(-spread / 2, -spread / 2, spread / 2, spread / 2), spread / 2, spread / 2);
    }
    painter.restore();
}

void CanvasView::paintCheckerboard(QPainter& painter, const QRectF& rect) const {
    // 10-point squares from the document's top-left corner; only the visible part is drawn.
    painter.fillRect(rect, Theme::color(QStringLiteral("color.checker.base")));
    const double tile = Theme::size(QStringLiteral("size.checker.cell"));
    const QRectF visible = rect.intersected(QRectF(this->rect()));
    if (visible.isEmpty()) return;
    const QColor alternate = Theme::color(QStringLiteral("color.checker.alternate"));
    const int minX = int(std::floor((visible.left() - rect.left()) / tile));
    const int maxX = int(std::ceil((visible.right() - rect.left()) / tile));
    const int minY = int(std::floor((visible.top() - rect.top()) / tile));
    const int maxY = int(std::ceil((visible.bottom() - rect.top()) / tile));
    painter.save();
    painter.setClipRect(rect);
    for (int row = minY; row < maxY; ++row)
        for (int column = minX; column < maxX; ++column)
            if ((row + column) % 2 == 0)
                painter.fillRect(QRectF(rect.left() + column * tile, rect.top() + row * tile, tile, tile), alternate);
    painter.restore();
}

void CanvasView::paintEvent(QPaintEvent*) {
    if (gpu_) return; // The GPU surface covers this widget.
    QPainter painter(this);
    painter.fillRect(rect(), surroundColor());
    if (flattened_.isNull()) return;
    const QRectF rect = viewport_.documentRect(documentSize());
    paintShadow(painter, rect);
    paintCheckerboard(painter, rect);
    // Smooth when zoomed out, square pixels when zoomed in, as in the original.
    painter.setRenderHint(QPainter::SmoothPixmapTransform, viewport_.zoom() < 1);
    painter.drawImage(rect, shownImage());
}

// View › CMYK: the whole picture through the proof's lookup again, when it changed or the picture did.
void CanvasView::refreshProof(bool force) {
    const QByteArray lookup = session_ ? session_->proofLookup() : QByteArray();
    if (!force && lookup == proofLookup_) return;
    proofLookup_ = lookup;
    proofed_ = lookup.isEmpty() || flattened_.isNull() ? QImage() : Cmyk::applyLookup(flattened_, lookup);
#ifdef PE_HAS_RHI
    if (auto* surface = qobject_cast<GpuCanvasSurface*>(gpu_.data())) {
        if (!flattened_.isNull()) surface->setDocumentImage(shownImage());
        surface->update();
    }
#endif
    update();
}

void CanvasView::wheelEvent(QWheelEvent* event) {
    if (documentSize().isEmpty()) return;
    const bool touchpad = event->device() && event->device()->type() == QInputDevice::DeviceType::TouchPad;
    const Qt::KeyboardModifiers modifiers = event->modifiers();
    QPointF delta = event->pixelDelta().isNull() ? QPointF(event->angleDelta()) / 2.0 : QPointF(event->pixelDelta());
    switch (Navigation::wheel(Navigation::preset(), modifiers, touchpad)) {
    case Navigation::Wheel::Zoom: {
        // Smooth zoom about the pointer: one wheel notch is about 19%. Some systems turn Shift+wheel sideways.
        const QPoint angle = event->angleDelta();
        const double notches = (angle.y() != 0 ? angle.y() : angle.x()) / 120.0;
        viewport_.setZoom(viewport_.zoom() * std::pow(1.19, notches), event->position(), documentSize());
        break;
    }
    case Navigation::Wheel::Scroll:
        // Shift+wheel arrives turned sideways on some systems; scrolling down is what was asked.
        if (Navigation::preset() == NavigationPreset::Blender && (modifiers & Qt::ShiftModifier) && delta.y() == 0) delta = QPointF(0, delta.x());
        viewport_.translate(delta);
        break;
    case Navigation::Wheel::ScrollAcross:
        viewport_.translate(delta.y() != 0 ? QPointF(delta.y(), delta.x()) : delta);
        break;
    }
    refreshView();
    emit viewportChanged();
    event->accept();
}

void CanvasView::mousePressEvent(QMouseEvent* event) {
    setFocus(Qt::MouseFocusReason);
    if (documentSize().isEmpty()) return;
    const bool pan = event->button() == Qt::MiddleButton ||
                     (event->button() == Qt::LeftButton && (spaceHeld_ || tool_ == Tool::Hand));
    if (event->button() == Qt::MiddleButton &&
        Navigation::middleDrag(Navigation::preset(), event->modifiers()) == Navigation::MiddleDrag::Zoom) {
        zoomDrag_ = ZoomDrag{event->position(), viewport_.zoom()};
        lastPointer_ = event->position();
        updateCursor();
        return;
    }
    if (pan) {
        panning_ = true;
        lastPointer_ = event->position();
        updateCursor();
        return;
    }
    // Progressive Blur's line and RGB Split's center are dragged on the canvas, whatever the tool.
    if (event->button() == Qt::LeftButton && session_ && session_->adjustmentEdit()) {
        const AdjustmentSettings& settings = session_->adjustmentEdit()->settings;
        const QPointF at = documentPoint(event->position());
        if (settings.kind == AdjustmentKind::ProgressiveBlur) {
            // An end of the line under the pointer, or a new line from it, sharp there.
            const auto under = [&](const std::optional<QPointF>& point) {
                if (!point) return false;
                const QPointF view = viewPoint(*point);
                return std::hypot(view.x() - event->position().x(), view.y() - event->position().y()) <= 10;
            };
            if (under(settings.filter.progressiveEnd)) progressiveDrag_ = true;
            else if (under(settings.filter.progressiveStart)) progressiveDrag_ = false;
            else {
                session_->moveProgressiveBlur(at, at);
                progressiveDrag_ = true;
            }
            overlay_->update();
            return;
        }
        // Camera Raw's eyedroppers, targeted drags and guide drawing.
        if (settings.kind == AdjustmentKind::CameraRaw) {
            if (session_->cameraRawCanvasPress(at)) {
                cameraRawDrag_ = true;
                overlay_->update();
                return;
            }
        }
        if (settings.kind == AdjustmentKind::VolumetricLight) {
            session_->moveVolumetricLight(at);
            rgbSplitDrag_ = true;
            overlay_->update();
            return;
        }
        if (settings.kind == AdjustmentKind::RGBSplit && settings.filter.rgbSplitRadial) {
            session_->moveRGBSplitCenter(at);
            rgbSplitDrag_ = true;
            overlay_->update();
            return;
        }
    }
    // Select › Color Range open: a click picks a color, whatever the tool (Shift adds it, Alt takes it away).
    if (event->button() == Qt::LeftButton && session_ && session_->colorRange()) {
        const bool shift = event->modifiers() & Qt::ShiftModifier, alt = event->modifiers() & Qt::AltModifier;
        if (!session_->sampleColorRange(documentPoint(event->position()), shift, alt)) QApplication::beep();
        return;
    }
    // An adjustment's eyedropper or targeted drag takes the click, whatever the tool.
    if (event->button() == Qt::LeftButton && session_ && session_->adjustmentSamplerArmed()) {
        const auto* edit = session_->adjustmentEdit();
        const QPointF at = documentPoint(event->position());
        if (edit->levelsSample) {
            if (!session_->sampleLevelsAdjustment(at, *edit->levelsSample)) QApplication::beep();
        } else if (const auto color = shownColor(event->position())) {
            if (edit->hueSample) {
                if (!session_->sampleHueRange(*color, *edit->hueSample)) QApplication::beep();
            } else if (edit->hueTargeting) {
                if (session_->beginHueTargeting(*color)) hueTargetStart_ = event->position();
                else QApplication::beep();
            }
        } else {
            QApplication::beep();
        }
        return;
    }
    // With the Color Picker open, the canvas is a palette to sample from, whatever the tool; so it is with the
    // Eyedropper, and with Alt held on the Brush, Spot Healing and Gradient tools.
    if (event->button() == Qt::LeftButton && session_ && (session_->colorPicker() || palettePicking(event->modifiers()))) {
        sampling_ = true;
        samplingOriginal_ = session_->colorPicker() ? session_->colorPicker()->color() : session_->foregroundColor();
        sampleColor(event->position());
        return;
    }
    if (event->button() == Qt::LeftButton && tool_ == Tool::Zoom) {
        const int step = (event->modifiers() & Qt::AltModifier) ? -1 : 1;
        viewport_.setZoom(viewport_.keyboardZoomTarget(step), event->position(), documentSize());
        refreshView();
        emit viewportChanged();
        return;
    }
    // The Move tool picks up a guide under the pointer before the layer.
    if (event->button() == Qt::LeftButton && tool_ == Tool::Move && session_ && session_->canEditGuides())
        if (const auto guide = hitGuide(event->position())) {
            session_->beginGuideMove(*guide);
            guideDragging_ = true;
            setCursor(guide->axis == Qt::Vertical ? Qt::SizeHorCursor : Qt::SizeVerCursor);
            return;
        }
    if (event->button() == Qt::LeftButton && tool_ == Tool::Move) beginTransformDrag(event->position(), event->modifiers());
    // Clone Stamp: Alt-click sets the source.
    if (event->button() == Qt::LeftButton && tool_ == Tool::CloneStamp && (event->modifiers() & Qt::AltModifier) && session_) {
        session_->setCloneSource(documentPoint(event->position()));
        overlay_->update();
        return;
    }
    if (event->button() == Qt::LeftButton && isBrushTool() && !tipDrag_) beginBrush(event->position(), event->modifiers(), 1);
    if (event->button() == Qt::RightButton && isBrushTool() && !painting_) beginTipDrag(event->position(), event->modifiers());
    if (event->button() == Qt::LeftButton && isSelectionTool()) selectionMouseDown(event->position(), event->modifiers(), 1);
    if (event->button() == Qt::LeftButton && tool_ == Tool::Crop) beginCropDrag(event->position());
    if (event->button() == Qt::LeftButton && tool_ == Tool::Gradient && session_) beginGradientDrag(event->position());
    // The Type tool: a press outside the text being typed finishes it; then a click starts text, or a drag a box.
    if (event->button() == Qt::LeftButton && tool_ == Tool::Type && session_ && session_->canEditLayers()) {
        if (const auto handle = textBoxHandleAt(event->position())) {
            textResize_ = TextResize{*handle, session_->textDraftRect(), documentPoint(event->position())};
            return;
        }
        if (session_->textDraft() && !session_->finishText()) return;
        typePress_ = event->position();
        typePointer_ = event->position();
        return;
    }
    if (event->button() == Qt::LeftButton && tool_ == Tool::Shape && session_ && session_->canEditLayers()) {
        session_->beginShape(documentPoint(event->position()));
        shapeDragging_ = session_->shapeDraft().has_value();
    }
    if (event->button() == Qt::LeftButton && tool_ == Tool::Pen && session_ && session_->canEditLayers()) {
        QPointF point = documentPoint(event->position());
        const auto& draft = session_->penDraft();
        if ((event->modifiers() & Qt::ShiftModifier) && draft && !draft->path.contours.last().nodes.isEmpty())
            point = constrainedTo45(draft->path.contours.last().nodes.last().point, point);
        else point = session_->snappedVectorPoint(point, token("size.vector.snap") / viewport().pointsPerPixel());
        session_->penPress(point, token("size.vector.hit") / viewport().pointsPerPixel());
        penDragging_ = session_->penDraft().has_value();
        overlay_->update();
    }
    if (event->button() == Qt::LeftButton && tool_ == Tool::Pencil && session_ && session_->canEditLayers()) {
        pencilPoints_ = {documentPoint(event->position())};
        overlay_->update();
        return;
    }
    if (event->button() == Qt::LeftButton && tool_ == Tool::Artboard && session_ && session_->canEditLayers()) {
        const QPointF point = documentPoint(event->position());
        if (const auto [id, edges] = artboardHit(event->position()); !id.isNull()) session_->startArtboardDrag(id, point, edges);
        else artboardDraft_ = std::pair(point, point);
        overlay_->update();
        return;
    }
    if (event->button() == Qt::LeftButton && tool_ == Tool::Knife && session_) {
        const QPointF point = documentPoint(event->position());
        knifeLine_ = std::pair(point, point);
        overlay_->update();
        return;
    }
    if (event->button() == Qt::LeftButton && tool_ == Tool::Node && session_) {
        const QPointF point = documentPoint(event->position());
        const double tolerance = token("size.vector.hit") / viewport().pointsPerPixel();
        // Alt-click on a point turns a corner into a curve and back.
        if (event->modifiers() & Qt::AltModifier)
            if (const auto hit = session_->nodeAt(point, tolerance); hit && hit->part == EditorSession::NodeRef::Part::Anchor) {
                session_->toggleNodeKindAt(*hit);
                overlay_->update();
                return;
            }
        nodeDragging_ = session_->beginNodeDrag(point, tolerance, event->modifiers() & Qt::ShiftModifier);
        // A press on another layer's pixels picks that layer, as the Move tool would.
        if (!nodeDragging_)
            for (auto it = session_->document()->layers.crbegin(); it != session_->document()->layers.crend(); ++it) {
                if (!session_->document()->isEffectivelyVisible(*it) || !liveVector(*it)) continue;
                const QPainterPath path = documentPath(*it).painterPath();
                QPainterPathStroker near;
                near.setWidth(tolerance * 2);
                if (!path.contains(point) && !near.createStroke(path).contains(point)) continue;
                if (it->id != session_->document()->activeLayerID) {
                    session_->setActiveLayer(it->id);
                    nodeDragging_ = session_->beginNodeDrag(point, tolerance, false);
                }
                break;
            }
        overlay_->update();
    }
}

// Grabs an end of the pending line, or starts a new line at the pointer.
void CanvasView::beginGradientDrag(QPointF point) {
    if (const auto& line = session_->gradientEdit(); line && line->hasLine()) {
        const auto near = [&](QPointF end) {
            const QPointF view = viewPoint(end);
            return std::hypot(view.x() - point.x(), view.y() - point.y()) <= 10;
        };
        if (near(line->end)) {
            gradientDrag_ = true;
            return;
        }
        if (near(line->start)) {
            gradientDrag_ = false;
            return;
        }
    }
    if (session_->beginGradient(documentPoint(point))) gradientDrag_ = true;
}

void CanvasView::mouseDoubleClickEvent(QMouseEvent* event) {
    // The Node tool: a double-click on a segment adds a point there.
    if (event->button() == Qt::LeftButton && tool_ == Tool::Node && session_) {
        if (nodeDragging_) session_->endNodeDrag(), nodeDragging_ = false;
        if (session_->insertNodeAt(documentPoint(event->position()), token("size.vector.hit") / viewport().pointsPerPixel())) {
            overlay_->update();
            return;
        }
    }
    // A double-click closes the Polygonal Lasso's outline.
    if (event->button() == Qt::LeftButton && isSelectionTool() && session_ && session_->lassoDraft() &&
        session_->lassoDraft()->kind == OutlineKind::Polygonal) {
        selectionMouseDown(event->position(), event->modifiers(), 2);
        return;
    }
    mousePressEvent(event);
}

void CanvasView::mouseMoveEvent(QMouseEvent* event) {
    hoverPoint_ = event->position();
    if (textResize_ && session_) {
        const QPointF delta = documentPoint(event->position()) - textResize_->pressed;
        const QPointF unit = TransformMath::handles()[size_t(textResize_->handle)];
        const QRectF start = textResize_->start;
        const double least = 16 * session_->textDraftScale();
        double left = start.left(), top = start.top(), right = start.right(), bottom = start.bottom();
        if (unit.x() == 0) left = std::min(left + delta.x(), right - least);
        if (unit.x() == 1) right = std::max(left + least, right + delta.x());
        if (unit.y() == 0) top = std::min(top + delta.y(), bottom - least);
        if (unit.y() == 1) bottom = std::max(top + least, bottom + delta.y());
        session_->setTextBoxRect(QRectF(QPointF(left, top), QPointF(right, bottom)));
        return;
    }
    if (zoomDrag_) {
        const QPointF moved = event->position() - zoomDrag_->anchor;
        viewport_.setZoom(Navigation::dragZoom(zoomDrag_->zoom, moved.x(), moved.y()), zoomDrag_->anchor, documentSize());
        refreshView();
        emit viewportChanged();
        return;
    }
    if (panning_) {
        viewport_.translate(event->position() - lastPointer_);
        lastPointer_ = event->position();
        refreshView();
        emit viewportChanged();
        return;
    }
    // Camera Raw reads out the color under the pointer.
    if (session_ && session_->adjustmentEdit() && session_->adjustmentEdit()->settings.kind == AdjustmentKind::CameraRaw)
        session_->updateCameraRawReadout(documentPoint(event->position()));
    if (cameraRawDrag_ && session_) {
        session_->cameraRawCanvasDrag(documentPoint(event->position()));
        overlay_->update();
        return;
    }
    if (rgbSplitDrag_ && session_) {
        if (session_->adjustmentEdit() && session_->adjustmentEdit()->settings.kind == AdjustmentKind::VolumetricLight)
            session_->moveVolumetricLight(documentPoint(event->position()));
        else
            session_->moveRGBSplitCenter(documentPoint(event->position()));
        overlay_->update();
        return;
    }
    if (progressiveDrag_ && session_ && session_->adjustmentEdit()) {
        QPointF point = documentPoint(event->position());
        const FilterSettings& f = session_->adjustmentEdit()->settings.filter;
        // Shift keeps the line at a multiple of 45°.
        if (const auto anchor = *progressiveDrag_ ? f.progressiveStart : f.progressiveEnd; anchor && (event->modifiers() & Qt::ShiftModifier)) {
            const QPointF d = point - *anchor;
            const double length = std::hypot(d.x(), d.y());
            const double angle = std::round(std::atan2(d.y(), d.x()) / (std::numbers::pi / 4)) * (std::numbers::pi / 4);
            point = *anchor + QPointF(std::cos(angle), std::sin(angle)) * length;
        }
        if (*progressiveDrag_) session_->moveProgressiveBlur(std::nullopt, point);
        else session_->moveProgressiveBlur(point, std::nullopt);
        overlay_->update();
        return;
    }
    if (typePress_) {
        typePointer_ = event->position();
        overlay_->update();
        return;
    }
    if (tool_ == Tool::Pen && session_ && session_->penDraft()) {
        QPointF point = documentPoint(event->position());
        const auto& draft = session_->penDraft();
        if (penDragging_ && (event->buttons() & Qt::LeftButton)) {
            const QPointF anchor = draft->path.contours.last().nodes.last().point;
            if (event->modifiers() & Qt::ShiftModifier) point = constrainedTo45(anchor, point);
            session_->penDrag(point, event->modifiers() & Qt::AltModifier);
        } else {
            if ((event->modifiers() & Qt::ShiftModifier) && !draft->path.contours.last().nodes.isEmpty())
                point = constrainedTo45(draft->path.contours.last().nodes.last().point, point);
            else point = session_->snappedVectorPoint(point, token("size.vector.snap") / viewport().pointsPerPixel());
            session_->penHover(point);
        }
        overlay_->update();
        return;
    }
    if (!pencilPoints_.isEmpty() && (event->buttons() & Qt::LeftButton)) {
        pencilPoints_.append(documentPoint(event->position()));
        overlay_->update();
        return;
    }
    if (tool_ == Tool::Artboard && session_) {
        if (session_->artboardDragging() && (event->buttons() & Qt::LeftButton)) session_->dragArtboard(documentPoint(event->position()));
        else if (artboardDraft_ && (event->buttons() & Qt::LeftButton)) {
            QPointF point = documentPoint(event->position());
            if (event->modifiers() & Qt::ShiftModifier) {
                // Square.
                const QPointF d = point - artboardDraft_->first;
                const double side = std::max(std::abs(d.x()), std::abs(d.y()));
                point = artboardDraft_->first + QPointF(d.x() < 0 ? -side : side, d.y() < 0 ? -side : side);
            }
            artboardDraft_->second = point;
        } else updateCursor();
        overlay_->update();
        if (event->buttons() & Qt::LeftButton) return;
    }
    if (knifeLine_ && (event->buttons() & Qt::LeftButton)) {
        QPointF point = documentPoint(event->position());
        if (event->modifiers() & Qt::ShiftModifier) point = constrainedTo45(knifeLine_->first, point);
        knifeLine_->second = point;
        overlay_->update();
        return;
    }
    if (nodeDragging_ && session_ && (event->buttons() & Qt::LeftButton)) {
        session_->dragNodes(documentPoint(event->position()), event->modifiers() & Qt::AltModifier,
                            token("size.vector.snap") / viewport().pointsPerPixel());
        overlay_->update();
        return;
    }
    if (shapeDragging_ && session_ && session_->shapeDraft()) {
        // Unlike the Marquee, Alt has no other job here, so it draws from the center as in Photoshop.
        session_->dragShape(documentPoint(event->position()), event->modifiers() & Qt::ShiftModifier, event->modifiers() & Qt::AltModifier);
        const auto& draft = session_->shapeDraft();
        if (draft->style.kind == ShapeKind::Line && draft->end) {
            dragLabel_ = QStringLiteral("%1 px").arg(qRound(std::hypot(draft->end->x() - draft->anchor.x(), draft->end->y() - draft->anchor.y())));
            dragLabelPoint_ = viewPoint(*draft->end);
        } else {
            dragLabel_ = QStringLiteral("%1 × %2 px").arg(qRound(draft->rect.width())).arg(qRound(draft->rect.height()));
            dragLabelPoint_ = event->position();
        }
        overlay_->update();
        return;
    }
    if (gradientDrag_ && session_ && session_->gradientEdit()) {
        QPointF point = documentPoint(event->position());
        // Shift keeps the line at a multiple of 45°.
        if (event->modifiers() & Qt::ShiftModifier) {
            const QPointF anchor = *gradientDrag_ ? session_->gradientEdit()->start : session_->gradientEdit()->end;
            const QPointF d = point - anchor;
            const double length = std::hypot(d.x(), d.y());
            const double angle = std::round(std::atan2(d.y(), d.x()) / (std::numbers::pi / 4)) * (std::numbers::pi / 4);
            point = anchor + QPointF(std::cos(angle), std::sin(angle)) * length;
        }
        if (*gradientDrag_) session_->moveGradient(std::nullopt, point);
        else session_->moveGradient(point, std::nullopt);
        return;
    }
    if (hueTargetStart_ && session_) {
        // Right raises, left lowers; Ctrl drags the hue instead of the saturation.
        session_->dragHueTargeting(event->position().x() - hueTargetStart_->x(), event->modifiers() & Qt::ControlModifier);
        return;
    }
    if (guideDragging_ && session_ && session_->guideDrag()) {
        const QPointF pixel = documentPoint(event->position());
        session_->moveGuideDrag(session_->guideDrag()->axis == Qt::Vertical ? pixel.x() : pixel.y(), guideSnapTolerance());
        return;
    }
    if (distortDrag_ && session_) {
        // Shift keeps what's dragged on one axis.
        QPointF delta = documentPoint(event->position()) - distortDrag_->start;
        if (event->modifiers() & Qt::ShiftModifier) {
            if (std::abs(delta.x()) >= std::abs(delta.y())) delta.setY(0);
            else delta.setX(0);
        }
        DistortWarp::Corners corners = distortDrag_->original;
        const int handle = distortDrag_->handle;
        QList<int> moved;
        if (handle < 0) moved = {0, 1, 2, 3};
        else if (handle % 2 == 0) moved = {handle / 2};
        else moved = {handle / 2, (handle / 2 + 1) % 4};
        for (int corner : moved) corners[size_t(corner)] += delta;
        session_->previewCorners(corners);
        return;
    }
    if (drag_) {
        dragTransform(event->position(), event->modifiers());
        return;
    }
    updateHoverDistances(event->modifiers());
    if (sampling_) {
        sampleColor(event->position());
        return;
    }
    if (painting_) {
        continueBrush(event->position(), 1);
        return;
    }
    if (tipDrag_) {
        dragTip(event->position(), event->modifiers());
        return;
    }
    if (selectionDragStart_ || pixelMoveStart_) {
        dragSelection(event->position(), event->modifiers());
        updateAutoscroll(event->position(), event->modifiers());
        return;
    }
    if (cropDrag_) {
        dragCrop(event->position(), event->modifiers());
        return;
    }
    if (isSelectionTool() && session_ && session_->lassoDraft()) {
        const QPointF pixel = documentPoint(event->position());
        switch (session_->lassoDraft()->kind) {
        case OutlineKind::Freehand:
            if (selectionDragging_) session_->extendLasso(pixel);
            break;
        case OutlineKind::Polygonal: session_->moveLassoCursor(pixel); break;
        case OutlineKind::Rectangle:
        case OutlineKind::Ellipse:
            if (selectionDragging_) {
                dragMarqueeDraft(pixel, event->modifiers());
                updateAutoscroll(event->position(), event->modifiers());
            }
            break;
        }
    }
    if (isBrushTool()) overlay_->update();
    updateCursor();
}

QPointF CanvasView::autoscrollDelta(QPointF point) const {
    const QRectF visible = rect();
    const double margin = 12;
    const auto speed = [](double past) { return past <= 0 ? 0.0 : std::min(40.0, 2 + past * 0.4); };
    const double left = speed(visible.left() + margin - point.x()), right = speed(point.x() - (visible.right() - margin));
    const double top = speed(visible.top() + margin - point.y()), bottom = speed(point.y() - (visible.bottom() - margin));
    // Past the right edge: the document slides left, bringing what's beyond into view.
    return QPointF(left - right, top - bottom);
}

void CanvasView::updateAutoscroll(QPointF point, Qt::KeyboardModifiers modifiers) {
    autoscrollPoint_ = point;
    autoscrollModifiers_ = modifiers;
    if (autoscrollDelta(point).isNull()) {
        autoscroll_.stop();
        return;
    }
    if (!autoscroll_.isActive()) {
        autoscroll_.setInterval(16);
        autoscroll_.callOnTimeout(this, &CanvasView::stepAutoscroll, Qt::UniqueConnection);
        autoscroll_.start();
    }
}

void CanvasView::stepAutoscroll() {
    const bool marquee = session_ && session_->lassoDraft() && selectionDragging_ &&
                         (session_->lassoDraft()->kind == OutlineKind::Rectangle || session_->lassoDraft()->kind == OutlineKind::Ellipse);
    const bool moving = selectionDragStart_ || pixelMoveStart_;
    const QPointF delta = autoscrollDelta(autoscrollPoint_);
    if (!(marquee || moving) || delta.isNull()) {
        autoscroll_.stop();
        return;
    }
    viewport_.translate(delta);
    // The pointer stays put while the document moves under it: the box's corner, or the moved selection, follows.
    if (moving) dragSelection(autoscrollPoint_, autoscrollModifiers_);
    else dragMarqueeDraft(documentPoint(autoscrollPoint_), autoscrollModifiers_);
    refreshView();
    emit viewportChanged();
}

void CanvasView::mouseReleaseEvent(QMouseEvent* event) {
    autoscroll_.stop();
    if (textResize_ && event->button() == Qt::LeftButton) {
        textResize_.reset();
        if (textEditor_) textEditor_->setFocus(Qt::MouseFocusReason);
        return;
    }
    if (cameraRawDrag_ && event->button() == Qt::LeftButton) {
        cameraRawDrag_ = false;
        if (session_) session_->cameraRawCanvasRelease();
        overlay_->update();
        return;
    }
    if ((progressiveDrag_ || rgbSplitDrag_) && event->button() == Qt::LeftButton) {
        progressiveDrag_.reset();
        rgbSplitDrag_ = false;
        return;
    }
    if (typePress_ && event->button() == Qt::LeftButton) {
        const QPointF from = *typePress_;
        typePress_.reset();
        overlay_->update();
        if (!session_) return;
        if (std::hypot(event->position().x() - from.x(), event->position().y() - from.y()) > 4)
            session_->beginTextInRect(QRectF(documentPoint(from), documentPoint(event->position())).normalized());
        else
            session_->beginText(documentPoint(from));
        return;
    }
    if (session_) session_->clearVectorSnap();
    if (penDragging_ && event->button() == Qt::LeftButton) {
        penDragging_ = false;
        if (session_) session_->penRelease();
        overlay_->update();
        return;
    }
    if (!pencilPoints_.isEmpty() && event->button() == Qt::LeftButton) {
        const QList<QPointF> points = std::exchange(pencilPoints_, {});
        // Within a screen pixel or so of the line, whatever the zoom.
        if (session_) session_->addPencilPath(points, 1.5 / viewport().pointsPerPixel());
        overlay_->update();
        return;
    }
    if (tool_ == Tool::Artboard && event->button() == Qt::LeftButton && session_) {
        if (session_->artboardDragging()) session_->endArtboardDrag();
        if (const auto draft = artboardDraft()) {
            artboardDraft_.reset();
            if (draft->width() * viewport().pointsPerPixel() > 4 && draft->height() * viewport().pointsPerPixel() > 4) session_->addArtboard(*draft);
        }
        overlay_->update();
        return;
    }
    if (knifeLine_ && event->button() == Qt::LeftButton) {
        const auto line = *std::exchange(knifeLine_, std::nullopt);
        if (session_ && QLineF(line.first, line.second).length() * viewport().pointsPerPixel() > 3 && !session_->knifeCut(line.first, line.second))
            emit session_->paintRefused(tr("Drag the knife across the selected path."));
        overlay_->update();
        return;
    }
    if (nodeDragging_ && event->button() == Qt::LeftButton) {
        nodeDragging_ = false;
        if (session_) session_->endNodeDrag();
        overlay_->update();
        return;
    }
    if (shapeDragging_ && event->button() == Qt::LeftButton) {
        shapeDragging_ = false;
        dragLabel_.clear();
        if (session_) session_->finishShape();
        overlay_->update();
        return;
    }
    if (gradientDrag_ && event->button() == Qt::LeftButton) {
        gradientDrag_.reset();
        if (session_) session_->endGradientDrag();
        return;
    }
    if (hueTargetStart_ && event->button() == Qt::LeftButton) {
        hueTargetStart_.reset();
        if (session_) session_->endHueTargeting();
        return;
    }
    if (distortDrag_ && event->button() == Qt::LeftButton) {
        distortDrag_.reset(); // The distortion waits for Apply.
        updateCursor();
    }
    if (guideDragging_ && event->button() == Qt::LeftButton) {
        guideDragging_ = false;
        if (session_) session_->finishGuideDrag(isOverRuler(event->position()));
    }
    if (drag_ && event->button() == Qt::LeftButton) finishTransformDrag(true);
    if (painting_ && event->button() == Qt::LeftButton) finishBrush();
    if (event->button() == Qt::LeftButton && sampling_) {
        sampling_ = false;
        sampleRingAt_.reset();
        overlay_->update();
    }
    if (event->button() == Qt::LeftButton && (selectionDragStart_ || pixelMoveStart_)) finishSelectionDrag();
    if (event->button() == Qt::LeftButton && cropDrag_) {
        cropDrag_.reset();
        cropSnap_.reset();
    }
    if (event->button() == Qt::LeftButton && selectionDragging_) {
        selectionDragging_ = false;
        if (session_ && session_->lassoDraft() && session_->lassoDraft()->kind != OutlineKind::Polygonal) session_->finishLasso();
    }
    if (tipDrag_ && event->button() == Qt::RightButton) {
        tipDrag_.reset();
        hoverPoint_ = event->position();
        overlay_->update();
    }
    panning_ = false;
    zoomDrag_.reset();
    updateCursor();
}

bool CanvasView::focusNextPrevChild(bool next) {
    if (tool_ == Tool::Shape && session_) {
        session_->toggleShapeKind();
        return true;
    }
    if (isBrushTool() && tool_ != Tool::Brush && session_) {
        session_->cycleRetouchMode(paintTool());
        return true;
    }
    if (tool_ == Tool::Wand && session_) {
        session_->setWandMode(session_->wandMode() == WandMode::Wand ? WandMode::Object : WandMode::Wand);
        return true;
    }
    return QWidget::focusNextPrevChild(next);
}

void CanvasView::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Control) updateHoverDistances(event->modifiers() | Qt::ControlModifier);
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        spaceHeld_ = true;
        updateCursor();
        return;
    }
    if (event->key() == Qt::Key_Escape && drag_) {
        finishTransformDrag(false);
        return;
    }
    // A distortion waits: Enter applies it, Escape puts the layer back.
    if (session_ && session_->transformEdit() && session_->transformEdit()->persistent && !distortDrag_) {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            session_->commitTransform();
            return;
        }
        if (event->key() == Qt::Key_Escape) {
            session_->cancelTransform();
            return;
        }
    }
    if (event->key() == Qt::Key_Escape && distortDrag_) {
        distortDrag_.reset();
        if (session_) session_->cancelTransform();
        return;
    }
    if (event->key() == Qt::Key_Escape && guideDragging_) {
        guideDragging_ = false;
        if (session_) session_->cancelGuideDrag();
        updateCursor();
        return;
    }
    if (event->key() == Qt::Key_Escape && (!pencilPoints_.isEmpty() || knifeLine_ || artboardDraft_)) {
        pencilPoints_.clear();
        knifeLine_.reset();
        artboardDraft_.reset();
        overlay_->update();
        event->accept();
        return;
    }
    // The Pen: Enter keeps the path, Escape drops it.
    if (session_ && session_->penDraft()) {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            session_->finishPen();
            overlay_->update();
            return;
        }
        if (event->key() == Qt::Key_Escape) {
            penDragging_ = false;
            session_->cancelPen();
            overlay_->update();
            return;
        }
    }
    // The Node tool: Delete removes the selected points, Escape deselects them.
    if (tool_ == Tool::Node && session_ && !session_->selectedNodes().isEmpty()) {
        if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
            session_->deleteSelectedNodes();
            overlay_->update();
            return;
        }
        if (event->key() == Qt::Key_Escape) {
            session_->setSelectedNodes({});
            overlay_->update();
            return;
        }
    }
    if (event->key() == Qt::Key_Escape && shapeDragging_) {
        shapeDragging_ = false;
        dragLabel_.clear();
        if (session_) session_->cancelShape();
        overlay_->update();
        return;
    }
    // A pending gradient: Enter applies it, Escape drops it.
    if (session_ && session_->gradientEdit() && !gradientDrag_) {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            session_->commitGradient();
            return;
        }
        if (event->key() == Qt::Key_Escape) {
            session_->cancelGradient();
            return;
        }
    }
    if (event->key() == Qt::Key_Escape && painting_) {
        painting_ = false;
        if (session_) session_->cancelBrushStroke();
        return;
    }
    // The Blender preset's view keys: Home, numpad . and + -, numpad 1 2 4 8.
    if (!event->isAutoRepeat() || event->key() == Qt::Key_Plus || event->key() == Qt::Key_Equal || event->key() == Qt::Key_Minus) {
        const Navigation::Key view = Navigation::key(Navigation::preset(), event->key(), event->modifiers());
        switch (view.action) {
        case Navigation::Key::Action::None: break;
        case Navigation::Key::Action::ZoomIn: zoomByStep(1); return;
        case Navigation::Key::Action::ZoomOut: zoomByStep(-1); return;
        case Navigation::Key::Action::FrameAll: fit(true); return;
        case Navigation::Key::Action::FrameSelected: frameSelected(); return;
        case Navigation::Key::Action::ZoomTo: zoomTo(view.zoom); return;
        }
    }
    const Qt::KeyboardModifiers modifiers = event->modifiers() & ~Qt::KeypadModifier;
    if (handleSelectionKey(event->key(), modifiers)) return;
    if (handleCropKey(event->key())) return;
    // Alt (symmetric) and Ctrl (no snapping) change a crop drag as they're pressed.
    if (cropDrag_ && (event->key() == Qt::Key_Alt || event->key() == Qt::Key_Control)) {
        dragCrop(hoverPoint_, modifiers);
        return;
    }
    // Arrow keys nudge the layer a pixel, ten with Shift; Alt moves a copy, leaving the layer where it was.
    const int key = event->key();
    if (session_ && tool_ == Tool::Move && !drag_ && (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down) &&
        !(modifiers & Qt::ControlModifier)) {
        const double step = (modifiers & Qt::ShiftModifier) ? 10 : 1;
        const double dx = key == Qt::Key_Left ? -step : key == Qt::Key_Right ? step : 0;
        const double dy = key == Qt::Key_Up ? -step : key == Qt::Key_Down ? step : 0;
        if (modifiers & Qt::AltModifier) session_->duplicateAndNudgeLayer(dx, dy);
        else session_->nudgeLayer(dx, dy);
        return;
    }
    // [ and ] size the brush, { and } (Shift) its hardness.
    if (session_ && isBrushTool() && !(modifiers & (Qt::ControlModifier | Qt::AltModifier))) {
        if (key == Qt::Key_BracketLeft || key == Qt::Key_BracketRight) {
            if (modifiers & Qt::ShiftModifier) session_->changeBrushHardness(key == Qt::Key_BracketRight);
            else session_->changeBrushSize(key == Qt::Key_BracketRight);
            return;
        }
        if (key == Qt::Key_BraceLeft || key == Qt::Key_BraceRight) {
            session_->changeBrushHardness(key == Qt::Key_BraceRight);
            return;
        }
    }
    // Digits set the selected layers' opacity: 5 is 50%, 0 is 100%, 4 then 5 quickly is 45%.
    if (session_ && key >= Qt::Key_0 && key <= Qt::Key_9 && !(modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier))) {
        session_->typeOpacityDigit(key - Qt::Key_0, QDateTime::currentMSecsSinceEpoch(),
                                   isBrushTool()             ? EditorSession::OpacityKeys::Brush
                                   : tool_ == Tool::Gradient ? EditorSession::OpacityKeys::Gradient
                                                             : EditorSession::OpacityKeys::Layers);
        return;
    }
    QWidget::keyPressEvent(event);
}

void CanvasView::keyReleaseEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Control) updateHoverDistances(event->modifiers() & ~Qt::ControlModifier); // Some platforms still report it.
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        spaceHeld_ = false;
        updateCursor();
        return;
    }
    if (cropDrag_ && (event->key() == Qt::Key_Alt || event->key() == Qt::Key_Control)) {
        dragCrop(hoverPoint_, event->modifiers());
        return;
    }
    QWidget::keyReleaseEvent(event);
}

void CanvasView::focusOutEvent(QFocusEvent* event) {
    spaceHeld_ = false;
    panning_ = false;
    zoomDrag_.reset();
    if (drag_) finishTransformDrag(true);
    if (painting_) finishBrush();
    tipDrag_.reset();
    if (session_) {
        if (selectionDragStart_ || pixelMoveStart_) finishSelectionDrag();
        if (session_->lassoDraft() && session_->lassoDraft()->kind != OutlineKind::Polygonal) session_->cancelLasso();
    }
    selectionDragging_ = false;
    updateCursor();
    QWidget::focusOutEvent(event);
}

void CanvasView::leaveEvent(QEvent* event) {
    hoverPoint_ = QPointF(-1e9, -1e9);
    if (session_ && !drag_) session_->setDistanceLines({});
    if (session_) session_->updateCameraRawReadout(std::nullopt);
    overlay_->update();
    QWidget::leaveEvent(event);
}

// MARK: - Move tool

QPointF CanvasView::documentPoint(QPointF point) const { return viewport_.documentPoint(point, documentSize()); }
QPointF CanvasView::viewPoint(QPointF point) const { return viewport_.viewPoint(point, documentSize()); }

QList<QPointF> CanvasView::transformHandles() const {
    if (!session_ || tool_ != Tool::Move || documentSize().isEmpty()) return {};
    // A distortion: its corners and the middles of its edges.
    if (session_->transformEdit() && session_->transformEdit()->corners) {
        const auto& c = *session_->transformEdit()->corners;
        QList<QPointF> view;
        for (const QPointF& corner : c) view.append(viewPoint(corner));
        const auto middle = [](QPointF a, QPointF b) { return (a + b) / 2; };
        return {view[0], middle(view[0], view[1]), view[1], middle(view[1], view[2]),
                view[2], middle(view[2], view[3]), view[3], middle(view[3], view[0])};
    }
    const auto transform = session_->editedTransform();
    if (!transform) return {};
    // Show Controls off: no box, and a drag anywhere moves the layer.
    if (!session_->viewOption(EditorSession::ViewOption::TransformControls) &&
        !(session_->transformEdit() && session_->transformEdit()->persistent))
        return {};
    QList<QPointF> points;
    for (const QPointF& unit : TransformMath::handles()) points.append(viewPoint(TransformMath::point(*transform, unit)));
    return points;
}

std::optional<CanvasView::Hit> CanvasView::hitTransform(QPointF point) const {
    const QList<QPointF> handles = transformHandles();
    if (handles.size() != 8) return std::nullopt;
    const double reach = token("size.transform.hitRadius");
    const auto distance = [](QPointF a, QPointF b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); };
    for (int i = 0; i < 8; ++i)
        if (distance(point, handles[i]) <= reach) return Hit{TransformMath::Drag::Mode::Resize, i};
    // Whole edges resize too.
    const int edges[4][3] = {{0, 2, 1}, {2, 4, 3}, {4, 6, 5}, {6, 0, 7}};
    for (const auto& edge : edges) {
        const QPointF a = handles[edge[0]], b = handles[edge[1]];
        const double dx = b.x() - a.x(), dy = b.y() - a.y();
        const double lengthSquared = dx * dx + dy * dy;
        if (lengthSquared <= 0) continue;
        const double t = ((point.x() - a.x()) * dx + (point.y() - a.y()) * dy) / lengthSquared;
        if (t >= 0 && t <= 1 && std::hypot(point.x() - a.x() - t * dx, point.y() - a.y() - t * dy) <= reach)
            return Hit{TransformMath::Drag::Mode::Resize, edge[2]};
    }
    // Just outside the box, around a corner: rotates (not while distorting).
    const QPolygonF box{handles[0], handles[2], handles[4], handles[6]};
    if (!(session_->transformEdit() && session_->transformEdit()->corners) && !box.containsPoint(point, Qt::OddEvenFill))
        for (int corner : {0, 2, 4, 6})
            if (distance(point, handles[corner]) <= token("size.transform.rotationReach")) return Hit{TransformMath::Drag::Mode::Rotate, corner};
    return std::nullopt;
}

// Which layer a press drags: the active one, or with Auto Select (Ctrl flips it) the topmost one under the pointer
// (EditorCanvas.transformPressLayer).
std::optional<QUuid> CanvasView::pressLayer(QPointF pixel, Qt::KeyboardModifiers modifiers, bool& picked) const {
    picked = false;
    const auto& document = session_->document();
    if (!document) return std::nullopt;
    QUuid underPointer;
    int underIndex = -1;
    for (qsizetype i = document->layers.size() - 1; i >= 0; --i) {
        const Layer& layer = document->layers[i];
        if (layer.isGroup || layer.image.isNull() || !document->isEffectivelyVisible(layer)) continue;
        if (TransformMath::contains(layer.transform, pixel)) {
            underPointer = layer.id;
            underIndex = int(i);
            break;
        }
    }
    const bool ctrl = modifiers & Qt::ControlModifier;
    const bool autoSelect = session_->transformAutoSelect != ctrl;
    if (ctrl && ((modifiers & Qt::ShiftModifier) || !session_->transformAutoSelect) && !underPointer.isNull()) {
        picked = true;
        return underPointer;
    }
    if (session_->transformsAsGroup()) {
        const auto box = session_->groupTransformBox();
        if ((box && TransformMath::contains(*box, pixel)) || !autoSelect || underPointer.isNull()) return document->activeLayerID;
    }
    const Layer* active = session_->activeLayer();
    const bool activeMovable = active && !active->isGroup && !active->image.isNull() && document->isEffectivelyVisible(*active);
    if (activeMovable && TransformMath::contains(active->transform, pixel)) {
        // A full-canvas background contains every press; a layer above it under the pointer wins with Auto Select.
        if (autoSelect && !underPointer.isNull() && underPointer != active->id && underIndex > document->indexOf(active->id)) {
            picked = true;
            return underPointer;
        }
        return active->id;
    }
    if (autoSelect && !underPointer.isNull()) {
        picked = true;
        return underPointer;
    }
    if (activeMovable) return active->id;
    return std::nullopt;
}

void CanvasView::beginTransformDrag(QPointF point, Qt::KeyboardModifiers modifiers) {
    if (!session_ || !session_->document()) return;
    const QPointF pixel = documentPoint(point);
    std::optional<Hit> hit = hitTransform(point);
    // A value the bar's fields were still changing is applied first: this drag is an edit of its own.
    if (session_->transformEdit() && session_->transformEdit()->fromFields) session_->commitTransform();
    // Distorting: handles move corners, a press inside moves the shape, and nothing else applies it.
    if (session_->transformEdit() && session_->transformEdit()->corners) {
        const auto& corners = *session_->transformEdit()->corners;
        const QPolygonF shape{corners[0], corners[1], corners[2], corners[3]};
        if (hit && hit->mode == TransformMath::Drag::Mode::Resize) distortDrag_ = DistortDrag{pixel, corners, hit->handle};
        else if (shape.containsPoint(pixel, Qt::OddEvenFill)) distortDrag_ = DistortDrag{pixel, corners, -1};
        if (distortDrag_) setCursor(distortDrag_->handle < 0 ? Qt::SizeAllCursor : Qt::CrossCursor);
        return;
    }
    // Ctrl-dragging a handle distorts, as in Photoshop.
    if (hit && hit->mode == TransformMath::Drag::Mode::Resize && (modifiers & Qt::ControlModifier)) {
        session_->beginTransform();
        session_->beginDistort();
        if (session_->transformEdit() && session_->transformEdit()->corners) {
            distortDrag_ = DistortDrag{pixel, *session_->transformEdit()->corners, hit->handle};
            setCursor(Qt::CrossCursor);
        }
        return;
    }
    // The floating pixels of Transform Selection stay the target wherever the press is.
    if (!hit && session_->transformEdit() && session_->transformEdit()->floating) hit = Hit{TransformMath::Drag::Mode::Move, 0};
    if (!hit) {
        bool picked = false;
        const auto target = pressLayer(pixel, modifiers, picked);
        if (!target) return;
        if (picked && (modifiers & Qt::ControlModifier) && (modifiers & Qt::ShiftModifier)) session_->toggleLayerSelection(*target);
        else if (picked) session_->selectLayers({*target}, *target);
        hit = Hit{TransformMath::Drag::Mode::Move, 0};
    }
    duplicateOnDrag_ = hit->mode == TransformMath::Drag::Mode::Move && (modifiers & Qt::AltModifier) &&
                      !(session_->transformEdit() && session_->transformEdit()->floating);
    session_->beginTransform();
    if (!session_->transformEdit()) return;
    drag_ = TransformMath::Drag{session_->transformEdit()->draft, pixel, hit->mode, hit->handle};
    if (hit->mode == TransformMath::Drag::Mode::Resize) setCursor(resizeCursor(hit->handle));
    else if (hit->mode == TransformMath::Drag::Mode::Rotate) setCursor(transformCursor(point));
    else setCursor(duplicateOnDrag_ ? Qt::DragCopyCursor : Qt::SizeAllCursor);
}

void CanvasView::dragTransform(QPointF point, Qt::KeyboardModifiers modifiers) {
    using Mode = TransformMath::Drag::Mode;
    if (!drag_ || !session_) return;
    if (duplicateOnDrag_) {
        duplicateOnDrag_ = false;
        session_->beginDuplicateTransform();
        if (!session_->transformEdit()) {
            drag_.reset();
            return;
        }
    }
    const QPointF pixel = documentPoint(point);
    const bool shift = modifiers & Qt::ShiftModifier, alt = modifiers & Qt::AltModifier;
    // Ctrl while dragging lets go of snapping.
    const bool snap = !(modifiers & Qt::ControlModifier);
    const double tolerance = token("size.transform.snapDistance") / std::max(viewport_.pointsPerPixel(), 0.0001);
    const bool lockRatio = session_->locksTransformRatio;
    const TransformMath::Drag drag = *drag_;
    QPointF target = pixel;
    if (drag.mode == Mode::Resize && snap)
        target = session_->snappedResizePoint(pixel, drag, lockRatio != shift, tolerance,
                                              [&](QPointF p) { return drag.updated(p, lockRatio, shift, alt); });
    // Dragging, scaling and rotating land on whole pixels and whole degrees.
    LayerTransform draft = TransformMath::rounded(drag.updated(target, lockRatio, shift, alt));
    if (drag.mode == Mode::Move && snap) draft = session_->snappedMove(draft, tolerance);
    if (!snap || drag.mode == Mode::Rotate) session_->clearSnapGuides();
    if (drag.mode == Mode::Resize) {
        dragLabel_ = QStringLiteral("%1 × %2 px").arg(qRound(std::abs(draft.size.width()))).arg(qRound(std::abs(draft.size.height())));
    } else if (drag.mode == Mode::Rotate) {
        const int degrees = qRound(draft.rotation);
        dragLabel_ = QStringLiteral("%1°").arg(((degrees + 180) % 360 + 360) % 360 - 180);
    } else {
        dragLabel_.clear();
    }
    dragLabelPoint_ = point;
    session_->previewTransform(draft);
    if (drag.mode == Mode::Move) session_->showMovingDistances(draft);
    else session_->setDistanceLines({});
    overlay_->update();
}

// With Ctrl held over the canvas, the Move tool measures from the selected layers to the layer under the pointer.
void CanvasView::updateHoverDistances(Qt::KeyboardModifiers modifiers) {
    if (!session_ || drag_ || distortDrag_) return;
    if (tool_ == Tool::Move && (modifiers & Qt::ControlModifier) && rect().contains(hoverPoint_.toPoint()))
        session_->showHoverDistances(documentPoint(hoverPoint_));
    else if (!session_->distanceLines().isEmpty())
        session_->setDistanceLines({});
}

void CanvasView::finishTransformDrag(bool commit) {
    // Transforming a selection waits for Apply (Enter); a drag only moves the draft, and Escape takes back the drag.
    if (session_ && session_->transformEdit() && session_->transformEdit()->floating) {
        if (!commit && drag_) session_->previewTransform(drag_->original);
        drag_.reset();
        duplicateOnDrag_ = false;
        dragLabel_.clear();
        session_->setDistanceLines({});
        overlay_->update();
        updateCursor();
        return;
    }
    drag_.reset();
    duplicateOnDrag_ = false;
    dragLabel_.clear();
    if (session_) {
        session_->setDistanceLines({});
        if (commit) session_->commitTransform();
        else session_->cancelTransform();
    }
    overlay_->update();
    updateCursor();
}

// The Eyedropper's cursor: the icon in white with a dark outline, its tip at the bottom left as the hot spot.
QCursor CanvasView::eyedropperCursor() {
    static const QCursor cursor = [] {
        constexpr int side = 24;
        const QPixmap icon = Icons::get(Icon::ToolEyedropper).pixmap(side - 2, side - 2);
        const auto tinted = [&](QColor color) {
            QPixmap out(icon.size());
            out.fill(Qt::transparent);
            QPainter painter(&out);
            painter.drawPixmap(0, 0, icon);
            painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
            painter.fillRect(out.rect(), color);
            return out;
        };
        const QPixmap dark = tinted(Theme::color(QStringLiteral("color.overlay.cursorShadow"))), light = tinted(Theme::color(QStringLiteral("color.overlay.cursor")));
        QPixmap pixmap(side, side);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        for (const QPoint offset : {QPoint(0, 1), QPoint(2, 1), QPoint(1, 0), QPoint(1, 2)}) painter.drawPixmap(offset, dark);
        painter.drawPixmap(1, 1, light);
        painter.end();
        return QCursor(pixmap, 3, side - 4);
    }();
    return cursor;
}

QCursor CanvasView::resizeCursor(int handle) const {
    const QList<QPointF> handles = transformHandles();
    if (handles.size() != 8) return Qt::SizeAllCursor;
    const double angle = std::atan2(handles[2].y() - handles[0].y(), handles[2].x() - handles[0].x());
    const double pi = std::numbers::pi;
    const double offsets[8] = {pi / 4, pi / 2, 3 * pi / 4, 0, pi / 4, pi / 2, 3 * pi / 4, 0};
    const int direction = (int(std::lround((angle + offsets[handle]) / (pi / 4))) % 4 + 4) % 4;
    const Qt::CursorShape shapes[4] = {Qt::SizeHorCursor, Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor};
    return shapes[direction];
}

// A curved double arrow turned to face out from the box through its nearest corner, as Photoshop's rotate pointer.
QCursor CanvasView::rotationCursor(double angle) {
    const int side = 24;
    QPixmap pixmap(side * 2, side * 2);
    pixmap.setDevicePixelRatio(2);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(side / 2.0, side / 2.0);
    painter.rotate(-angle * 180 / std::numbers::pi + 45);
    QPainterPath arc;
    arc.arcMoveTo(QRectF(-7, -7, 14, 14), 200);
    arc.arcTo(QRectF(-7, -7, 14, 14), 200, -130);
    const auto arrowHead = [](QPainterPath& path, QPointF tip, double direction) {
        const QPointF a = tip + QPointF(std::cos(direction + 2.5) * 4, -std::sin(direction + 2.5) * 4);
        const QPointF b = tip + QPointF(std::cos(direction - 2.5) * 4, -std::sin(direction - 2.5) * 4);
        path.moveTo(a);
        path.lineTo(tip);
        path.lineTo(b);
    };
    QPainterPath heads;
    const double pi = std::numbers::pi;
    arrowHead(heads, QPointF(std::cos(200 * pi / 180) * 7, -std::sin(200 * pi / 180) * 7), 290 * pi / 180);
    arrowHead(heads, QPointF(std::cos(70 * pi / 180) * 7, -std::sin(70 * pi / 180) * 7), -20 * pi / 180);
    for (const auto& [color, width] : {std::pair{Theme::color(QStringLiteral("color.overlay.cursor")), 3.5}, std::pair{Theme::color(QStringLiteral("color.overlay.cursorEdge")), 1.5}}) {
        painter.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(arc);
        painter.drawPath(heads);
    }
    painter.end();
    return QCursor(pixmap, side / 2, side / 2);
}

QCursor CanvasView::transformCursor(QPointF point) const {
    const auto hit = hitTransform(point);
    if (!hit) return Qt::ArrowCursor;
    if (hit->mode == TransformMath::Drag::Mode::Resize)
        return session_->transformEdit() && session_->transformEdit()->corners ? QCursor(Qt::CrossCursor) : resizeCursor(hit->handle);
    const QList<QPointF> handles = transformHandles();
    QPointF middle;
    for (int corner : {0, 2, 4, 6}) middle += handles[corner] / 4;
    QPointF nearest = handles[0];
    for (int corner : {2, 4, 6})
        if (QLineF(point, handles[corner]).length() < QLineF(point, nearest).length()) nearest = handles[corner];
    return rotationCursor(std::atan2(-(nearest.y() - middle.y()), nearest.x() - middle.x()));
}

bool CanvasView::cameraRawToolArmed() const {
    const auto* edit = session_ ? session_->adjustmentEdit() : nullptr;
    if (!edit || edit->settings.kind != AdjustmentKind::CameraRaw) return false;
    const CameraRawView& v = edit->cameraRaw;
    return v.samplesWhiteBalance || v.samplesDefringe || v.samplesPointColor || v.targetsCurve || v.targetsMixer || v.drawingGuide;
}

std::optional<QRectF> CanvasView::artboardDraft() const {
    if (!artboardDraft_) return std::nullopt;
    return QRectF(artboardDraft_->first, artboardDraft_->second).normalized();
}

std::pair<QUuid, Qt::Edges> CanvasView::artboardHit(QPointF viewPoint) const {
    if (!session_ || !session_->document()) return {};
    const Document& document = *session_->document();
    const double reach = token("size.artboard.edgeHit");
    const QList<const Layer*> boards = artboards(document);
    // The selected artboard's edges first, then any artboard's edges or inside, top to bottom.
    QList<const Layer*> order(boards.rbegin(), boards.rend());
    if (const Layer* active = artboardOf(document, document.activeLayerID)) {
        order.removeAll(active);
        order.prepend(active);
    }
    for (const Layer* layer : order) {
        if (!layer->visible) continue;
        const QRectF rect = artboard(*layer)->rect;
        const QRectF view(this->viewPoint(rect.topLeft()), this->viewPoint(rect.bottomRight()));
        if (!view.adjusted(-reach, -reach, reach, reach).contains(viewPoint)) continue;
        Qt::Edges edges;
        if (std::abs(viewPoint.x() - view.left()) <= reach) edges |= Qt::LeftEdge;
        else if (std::abs(viewPoint.x() - view.right()) <= reach) edges |= Qt::RightEdge;
        if (std::abs(viewPoint.y() - view.top()) <= reach) edges |= Qt::TopEdge;
        else if (std::abs(viewPoint.y() - view.bottom()) <= reach) edges |= Qt::BottomEdge;
        if (edges || view.contains(viewPoint)) return {layer->id, edges};
    }
    return {};
}

void CanvasView::updateCursor() {
    if (zoomDrag_) setCursor(Qt::SizeVerCursor);
    else if (panning_) setCursor(Qt::ClosedHandCursor);
    else if (spaceHeld_ || tool_ == Tool::Hand) setCursor(Qt::OpenHandCursor);
    else if (session_ && session_->colorPicker()) setCursor(Qt::CrossCursor);
    else if (cameraRawToolArmed()) setCursor(Qt::CrossCursor);
    else if (tool_ == Tool::Eyedropper) setCursor(eyedropperCursor());
    else if (tool_ == Tool::Zoom) setCursor(Qt::CrossCursor);
    else if (isBrushTool() || tool_ == Tool::Gradient || tool_ == Tool::Shape || tool_ == Tool::Pen || tool_ == Tool::Pencil || tool_ == Tool::Knife)
        setCursor(Qt::CrossCursor);
    else if (tool_ == Tool::Artboard) {
        if (session_ && session_->artboardDragging()) return; // Held for the whole drag.
        const auto [id, edges] = artboardHit(hoverPoint_);
        const bool horizontal = edges & (Qt::LeftEdge | Qt::RightEdge), vertical = edges & (Qt::TopEdge | Qt::BottomEdge);
        if (id.isNull()) setCursor(Qt::CrossCursor);
        else if (horizontal && vertical)
            setCursor(bool(edges & Qt::LeftEdge) == bool(edges & Qt::TopEdge) ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor);
        else if (horizontal) setCursor(Qt::SizeHorCursor);
        else if (vertical) setCursor(Qt::SizeVerCursor);
        else setCursor(Qt::SizeAllCursor);
    }
    else if (tool_ == Tool::Type) {
        const auto handle = textResize_ ? std::optional<int>(textResize_->handle) : textBoxHandleAt(hoverPoint_);
        if (handle) {
            const Qt::CursorShape shapes[8] = {Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor,
                                               Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor};
            setCursor(shapes[*handle]);
        } else {
            setCursor(Qt::IBeamCursor);
        }
    }
    else if (isSelectionTool()) {
        // Inside the selection in New mode, a drag moves the outline.
        const Qt::KeyboardModifiers held = QGuiApplication::queryKeyboardModifiers();
        const bool moves = selectionDragStart_ || pixelMoveStart_ || ((held & Qt::ControlModifier) && session_ && session_->canMovePixels()) ||
                           (session_ && !session_->lassoDraft() &&
                            session_->selectionMode(held & Qt::ShiftModifier, held & Qt::AltModifier) == SelectionMode::Replace &&
                            session_->canMoveSelection(documentPoint(hoverPoint_)));
        setCursor(moves ? Qt::SizeAllCursor : Qt::CrossCursor);
    } else if (tool_ == Tool::Crop) {
        if (cropDrag_) return; // Held for the whole drag.
        static constexpr Qt::CursorShape shapes[8] = {Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor,
                                                      Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor};
        const auto regions = cropResizeRegions();
        const auto hit = std::find_if(regions.begin(), regions.end(), [&](const auto& region) { return region.second.contains(hoverPoint_); });
        setCursor(hit != regions.end() ? shapes[hit->first] : Qt::CrossCursor);
    } else if (guideDragging_) {
        return;
    } else if (tool_ == Tool::Move && !drag_ && session_ && session_->canEditGuides() && hitGuide(hoverPoint_)) {
        setCursor(hitGuide(hoverPoint_)->axis == Qt::Vertical ? Qt::SizeHorCursor : Qt::SizeVerCursor);
    } else if (distortDrag_) {
        return;
    } else if (tool_ == Tool::Move && !drag_ && rect().contains(hoverPoint_.toPoint())) setCursor(transformCursor(hoverPoint_));
    else if (!drag_) unsetCursor();
}

// MARK: - Marquee and Lasso (EditorCanvas.swift, lasso parts)

QTransform CanvasView::documentToView() const {
    return viewport_.documentToView(documentSize());
}

void CanvasView::updateAntsTimer() {
    const bool active = session_ && session_->selection() && !session_->selection()->isEmpty();
    if (active && !antsTimer_.isActive()) antsTimer_.start();
    else if (!active) antsTimer_.stop();
    overlay_->update();
}

// Freehand and the Marquee start an outline to drag; Polygonal adds a corner a click and closes on a click near the
// first corner or a double-click. The modifiers at the first press pick the mode: Shift adds, Alt subtracts.
void CanvasView::selectionMouseDown(QPointF point, Qt::KeyboardModifiers modifiers, int clickCount) {
    if (!session_ || !session_->document()) return;
    // A Shift held at the press means Add; for the Marquee it squares only once pressed afresh.
    marqueeConstrainArmed_ = !(modifiers & Qt::ShiftModifier);
    marqueeDragPixel_.reset();
    marqueeMoveStart_.reset();
    const QPointF pixel = documentPoint(point);
    const auto& draft = session_->lassoDraft();
    if (draft && draft->kind == OutlineKind::Polygonal) {
        const QPointF first = viewPoint(draft->points.first());
        if (clickCount >= 2 || (draft->points.size() >= 3 && QLineF(point, first).length() <= token("size.selection.closeDistance")))
            session_->finishLasso();
        else
            session_->extendLasso(pixel);
        return;
    }
    // Ctrl-drag moves the selected pixels; with Alt, a copy of them.
    if ((modifiers & Qt::ControlModifier) && session_->beginPixelMove(modifiers & Qt::AltModifier)) {
        pixelMoveStart_ = pixel;
        updateCursor();
        return;
    }
    const SelectionMode mode = session_->selectionMode(modifiers & Qt::ShiftModifier, modifiers & Qt::AltModifier);
    // In New mode, dragging inside the selection moves its outline instead of drawing.
    if (mode == SelectionMode::Replace && session_->canMoveSelection(pixel) && session_->beginSelectionMove()) {
        selectionDragStart_ = pixel;
        updateCursor();
        return;
    }
    // The Magic tool selects at the click, with no outline to draw.
    if (tool_ == Tool::Wand) {
        if (session_->wandMode() == WandMode::Object) session_->selectObject(pixel, mode);
        else session_->magicWand(pixel, mode);
        return;
    }
    const OutlineKind kind = tool_ == Tool::Marquee ? session_->marqueeKind : session_->lassoKind;
    session_->beginLasso(pixel, mode, kind);
    selectionDragging_ = kind != OutlineKind::Polygonal;
}

// Reshapes the Marquee. Alt subtracts (chosen at the press), so it never draws from the center. Shift squares the box,
// except a Shift already held when the drag began, which chose Add, until it has been let go and pressed again.
void CanvasView::dragMarqueeDraft(QPointF pixel, Qt::KeyboardModifiers modifiers) {
    if (!(modifiers & Qt::ShiftModifier)) marqueeConstrainArmed_ = true;
    const auto& draft = session_->lassoDraft();
    const QPointF previous = marqueeDragPixel_.value_or(pixel);
    marqueeDragPixel_ = pixel;
    if (!spaceHeld_ || !draft || !draft->anchor || draft->points.isEmpty()) {
        marqueeMoveStart_.reset();
        session_->dragMarquee(pixel, marqueeConstrainArmed_ && (modifiers & Qt::ShiftModifier), false);
        return;
    }
    // Space held: the box keeps its size and follows the pointer, its corners on whole pixels.
    if (!marqueeMoveStart_) {
        QRectF box(draft->points.first(), draft->points.first());
        for (const QPointF& p : draft->points) box = box.united(QRectF(p, p));
        const QPointF anchor = *draft->anchor;
        const QPointF far(anchor.x() == box.left() ? box.right() : box.left(), anchor.y() == box.top() ? box.bottom() : box.top());
        marqueeMoveStart_ = MarqueeMove{previous, anchor, QSizeF(far.x() - anchor.x(), far.y() - anchor.y())};
    }
    const QPointF moved(std::round(marqueeMoveStart_->anchor.x() + pixel.x() - marqueeMoveStart_->pixel.x()),
                        std::round(marqueeMoveStart_->anchor.y() + pixel.y() - marqueeMoveStart_->pixel.y()));
    session_->moveMarqueeAnchor(moved);
    session_->dragMarquee(moved + QPointF(marqueeMoveStart_->size.width(), marqueeMoveStart_->size.height()), false, false);
}

// Moves a dragged selection so the pixel grabbed sits under the pointer. Shift keeps the move on one axis: whichever
// way the drag has gone further.
void CanvasView::dragSelection(QPointF point, Qt::KeyboardModifiers modifiers) {
    if (pixelMoveStart_ && session_) {
        QPointF offset = documentPoint(point) - *pixelMoveStart_;
        if (modifiers & Qt::ShiftModifier) {
            if (std::abs(offset.x()) >= std::abs(offset.y())) offset.setY(0);
            else offset.setX(0);
        }
        session_->movePixels(offset);
        return;
    }
    if (!selectionDragStart_ || !session_) return;
    QPointF offset = documentPoint(point) - *selectionDragStart_;
    if (modifiers & Qt::ShiftModifier) {
        if (std::abs(offset.x()) >= std::abs(offset.y())) offset.setY(0);
        else offset.setX(0);
    }
    session_->moveSelection(offset);
}

void CanvasView::finishSelectionDrag() {
    if (pixelMoveStart_ && session_) {
        pixelMoveStart_.reset();
        session_->finishPixelMove();
        updateCursor();
        return;
    }
    if (!selectionDragStart_ || !session_) return;
    const QPointF start = *selectionDragStart_;
    selectionDragStart_.reset();
    const bool moved = session_->selection() != session_->selectionMoveOrigin();
    session_->endSelectionMove();
    // A click without a drag deselects, as anywhere else with the selection tools; the Magic tool's click inside the
    // selection selects afresh from that pixel.
    if (!moved && tool_ == Tool::Wand && session_->wandMode() == WandMode::Object) session_->selectObject(start, SelectionMode::Replace);
    else if (!moved && tool_ == Tool::Wand) session_->magicWand(start, SelectionMode::Replace);
    else if (!moved) session_->deselect();
    updateCursor();
}

bool CanvasView::handleSelectionKey(int key, Qt::KeyboardModifiers modifiers) {
    if (!session_) return false;
    if (session_->lassoDraft()) {
        // Esc drops the outline, Enter closes it, Backspace takes back the last corner.
        if (key == Qt::Key_Escape) {
            session_->cancelLasso();
            selectionDragging_ = false;
            return true;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            session_->finishLasso();
            selectionDragging_ = false;
            return true;
        }
        if (key == Qt::Key_Backspace || key == Qt::Key_Delete) {
            if (session_->lassoDraft()->kind == OutlineKind::Polygonal) session_->removeLastLassoPoint();
            return true;
        }
        return false;
    }
    // Delete: clears the selection when there is one; otherwise deletes the targeted mask, or the selected layers.
    if ((key == Qt::Key_Delete || key == Qt::Key_Backspace) && !(modifiers & (Qt::ControlModifier | Qt::AltModifier))) {
        if (session_->selection()) session_->clearSelectedPixels();
        else if (session_->isMaskSelected()) session_->deleteLayerMask();
        else session_->deleteSelectedLayers();
        return true;
    }
    // Escape drops a pixel move under way.
    if (key == Qt::Key_Escape && pixelMoveStart_) {
        pixelMoveStart_.reset();
        session_->cancelPixelMove();
        return true;
    }
    // Ctrl-arrows nudge the selected pixels a pixel, ten with Shift.
    const bool pixelArrow = key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down;
    if (pixelArrow && isSelectionTool() && (modifiers & Qt::ControlModifier) && !(modifiers & Qt::AltModifier) && session_->canMovePixels()) {
        const double step = (modifiers & Qt::ShiftModifier) ? 10 : 1;
        session_->nudgePixels(key == Qt::Key_Left ? -step : key == Qt::Key_Right ? step : 0,
                              key == Qt::Key_Up ? -step : key == Qt::Key_Down ? step : 0);
        return true;
    }
    // Arrow keys nudge the outline a pixel, ten with Shift.
    const bool arrow = key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down;
    if (arrow && isSelectionTool() && !selectionDragStart_ && session_->selection() && !session_->selection()->isEmpty() &&
        !(modifiers & (Qt::ControlModifier | Qt::AltModifier))) {
        const double step = (modifiers & Qt::ShiftModifier) ? 10 : 1;
        session_->nudgeSelection(key == Qt::Key_Left ? -step : key == Qt::Key_Right ? step : 0,
                                 key == Qt::Key_Up ? -step : key == Qt::Key_Down ? step : 0);
        return true;
    }
    return false;
}

// MARK: - Brush

std::optional<QColor> CanvasView::shownColor(QPointF point) const {
    if (flattened_.isNull()) return std::nullopt;
    const QPointF at = documentPoint(point);
    const QPoint pixel(int(std::floor(at.x())), int(std::floor(at.y())));
    if (!flattened_.rect().contains(pixel)) return std::nullopt;
    const QColor color = QColor::fromRgba(qUnpremultiply(flattened_.pixel(pixel)));
    if (color.alpha() == 0) return std::nullopt;
    return QColor(color.red(), color.green(), color.blue());
}

// The color shown on the canvas under the pointer; nothing over a fully transparent pixel or off the canvas.
void CanvasView::sampleColor(QPointF point) {
    if (!session_ || flattened_.isNull()) return;
    const QPointF at = documentPoint(point);
    const QPoint pixel(int(std::floor(at.x())), int(std::floor(at.y())));
    if (!flattened_.rect().contains(pixel)) return;
    QColor color;
    // All Layers reads what the canvas shows; the others read the layers themselves.
    if (session_->eyedropperSample() == SampleLayers::All) {
        color = QColor::fromRgba(qUnpremultiply(flattened_.pixel(pixel)));
    } else if (const auto sampled = session_->sampledColor(pixel, session_->eyedropperSample())) {
        color = *sampled;
    }
    if (!color.isValid() || color.alpha() == 0) return;
    session_->sampleForeground(QColor(color.red(), color.green(), color.blue()));
    sampleRingAt_ = point;
    overlay_->update();
}

bool CanvasView::palettePicking(Qt::KeyboardModifiers modifiers) const {
    if (tool_ == Tool::Eyedropper) return true;
    return (modifiers & Qt::AltModifier) && !painting_ && (tool_ == Tool::Brush || tool_ == Tool::SpotHealing || tool_ == Tool::Gradient);
}

std::optional<CanvasView::SampleRing> CanvasView::sampleRing() const {
    if (!sampleRingAt_ || !session_ || !session_->showsSampleRing()) return std::nullopt;
    const QColor sampled = session_->colorPicker() ? session_->colorPicker()->color() : session_->foregroundColor();
    return SampleRing{*sampleRingAt_, sampled, samplingOriginal_};
}

std::optional<QRectF> CanvasView::brushCircle() const {
    if (!session_ || session_->colorPicker() || !isBrushTool() || documentSize().isEmpty() || spaceHeld_ || panning_) return std::nullopt;
    const QPointF center = tipDrag_ ? tipDrag_->start : hoverPoint_;
    if (!tipDrag_ && !rect().contains(center.toPoint())) return std::nullopt;
    const double diameter = std::max(1.0, session_->brushSettings().diameter * viewport_.pointsPerPixel());
    return QRectF(center.x() - diameter / 2, center.y() - diameter / 2, diameter, diameter);
}

std::optional<QPointF> CanvasView::cloneSourceMark() const {
    if (!session_ || tool_ != Tool::CloneStamp || !brushCircle()) return std::nullopt;
    const auto point = session_->cloneSamplePoint(documentPoint(hoverPoint_));
    if (!point) return std::nullopt;
    return viewPoint(*point);
}

std::optional<double> CanvasView::brushHardnessShown() const {
    if (!session_ || !tipDrag_ || !tipDrag_->hardnessShown) return std::nullopt;
    return session_->brushSettings().hardness;
}

void CanvasView::beginBrush(QPointF point, Qt::KeyboardModifiers modifiers, double pressure) {
    if (!session_) return;
    const QPointF at = documentPoint(point);
    // Shift-click paints a straight line from where the last stroke ended.
    const auto from = (modifiers & Qt::ShiftModifier) ? session_->shiftLineStart() : std::nullopt;
    painting_ = session_->beginBrushStroke(from ? *from : at, pressure, viewport_.pointsPerPixel(), paintTool());
    if (painting_ && from) session_->continueBrushStroke(at, pressure, viewport_.pointsPerPixel());
    hoverPoint_ = point;
    overlay_->update();
}

void CanvasView::continueBrush(QPointF point, double pressure) {
    hoverPoint_ = point;
    if (session_) session_->continueBrushStroke(documentPoint(point), pressure, viewport_.pointsPerPixel());
    overlay_->update();
}

void CanvasView::finishBrush() {
    painting_ = false;
    if (session_) session_->endBrushStroke();
}

// Only the part of the canvas the latest dabs touched is flattened again and sent to the screen.
void CanvasView::brushPainted(const QRectF& documentRect) {
    if (!session_ || flattened_.isNull()) return;
    const QRect region = documentRect.toAlignedRect().adjusted(-1, -1, 1, 1).intersected(flattened_.rect());
    if (region.isEmpty()) return;
    QImage patch = flattenDocument(session_->displayDocument(), region);
    if (patch.isNull()) return;
    if (flattened_.format() != patch.format()) flattened_ = flattened_.convertToFormat(patch.format());
    for (int y = 0; y < patch.height(); ++y)
        memcpy(flattened_.scanLine(region.top() + y) + size_t(region.left()) * 4, patch.constScanLine(y), size_t(region.width()) * 4);
    if (!proofed_.isNull()) {
        // Proofing: the new dabs through the lookup too.
        patch = Cmyk::applyLookup(patch, proofLookup_);
        if (proofed_.format() != patch.format()) proofed_ = proofed_.convertToFormat(patch.format());
        for (int y = 0; y < patch.height(); ++y)
            memcpy(proofed_.scanLine(region.top() + y) + size_t(region.left()) * 4, patch.constScanLine(y), size_t(region.width()) * 4);
    }
#ifdef PE_HAS_RHI
    if (auto* surface = qobject_cast<GpuCanvasSurface*>(gpu_.data())) {
        surface->patchDocumentImage(patch, region.topLeft());
        return;
    }
#endif
    const QRectF shown = QRectF(viewPoint(region.topLeft()), viewPoint(region.bottomRight() + QPoint(1, 1))).normalized();
    update(shown.toAlignedRect().adjusted(-2, -2, 2, 2));
}

// Right-drag: sideways resizes the brush from its size at the press, or with Shift changes its hardness; the circle
// stays where the press was.
void CanvasView::beginTipDrag(QPointF point, Qt::KeyboardModifiers modifiers) {
    if (!session_) return;
    const BrushSettings& settings = session_->brushSettings();
    tipDrag_ = TipDrag{point, settings.diameter, settings.hardness, bool(modifiers & Qt::ShiftModifier)};
    overlay_->update();
}

void CanvasView::dragTip(QPointF point, Qt::KeyboardModifiers modifiers) {
    if (!session_ || !tipDrag_) return;
    tipDrag_->hardnessShown = modifiers & Qt::ShiftModifier;
    const double dx = point.x() - tipDrag_->start.x();
    BrushSettings settings = session_->brushSettings();
    if (tipDrag_->hardnessShown) {
        // The full range across 200 points.
        settings.hardness = std::clamp(tipDrag_->hardness + dx / 200, 0.0, 1.0);
        settings.diameter = tipDrag_->diameter;
    } else {
        // The circle's edge follows the pointer.
        settings.diameter = std::clamp(std::round(tipDrag_->diameter + 2 * dx / std::max(0.0001, viewport_.pointsPerPixel())), 1.0, 2000.0);
        settings.hardness = tipDrag_->hardness;
    }
    session_->setBrushSettings(settings);
    overlay_->update();
}

// A pen: its pressure goes to the stroke. Accepting the event keeps Qt from sending the same touch again as a mouse.
void CanvasView::tabletEvent(QTabletEvent* event) {
    if (!penSeen_) {
        penSeen_ = true;
        emit penSeen();
    }
    const double pressure = std::clamp(double(event->pressure()), 0.0, 1.0);
    // The Pencil with a pen: its pressure becomes the line's varying width (a vector brush).
    if (tool_ == Tool::Pencil && session_ && !spaceHeld_ && !documentSize().isEmpty()) {
        if (event->type() == QEvent::TabletPress && event->button() == Qt::LeftButton && session_->canEditLayers()) {
            setFocus(Qt::MouseFocusReason);
            pencilPoints_ = {documentPoint(event->position())};
            pencilPressures_ = {pressure};
        } else if (event->type() == QEvent::TabletMove && !pencilPoints_.isEmpty()) {
            pencilPoints_.append(documentPoint(event->position()));
            pencilPressures_.append(pressure);
        } else if (event->type() == QEvent::TabletRelease && !pencilPoints_.isEmpty()) {
            const QList<QPointF> points = std::exchange(pencilPoints_, {});
            const QList<double> pressures = std::exchange(pencilPressures_, {});
            session_->addPencilPath(points, 1.5 / viewport().zoom(), pressures);
        } else {
            event->ignore();
            return;
        }
        overlay_->update();
        event->accept();
        return;
    }
    if (!isBrushTool() || !session_ || spaceHeld_ || documentSize().isEmpty()) {
        event->ignore();
        return;
    }
    switch (event->type()) {
    case QEvent::TabletPress:
        if (event->button() != Qt::LeftButton) {
            event->ignore();
            return;
        }
        setFocus(Qt::MouseFocusReason);
        beginBrush(event->position(), event->modifiers(), pressure);
        break;
    case QEvent::TabletMove:
        if (painting_) continueBrush(event->position(), pressure);
        else {
            hoverPoint_ = event->position();
            overlay_->update();
        }
        break;
    case QEvent::TabletRelease:
        if (painting_) finishBrush();
        break;
    default:
        event->ignore();
        return;
    }
    event->accept();
}

} // namespace pe

// MARK: - Crop (EditorCanvas.swift crop parts, TransformOverlay.swift)

namespace pe {

std::optional<Guide> CanvasView::hitGuide(QPointF point) const {
    if (!session_ || !session_->document() || !session_->guidesShown() ||
        session_->viewOption(EditorSession::ViewOption::LockGuides))
        return std::nullopt;
    const double tolerance = Theme::size(QStringLiteral("size.guide.hitDistance"));
    std::optional<Guide> best;
    double bestDistance = 0;
    for (const Guide& guide : session_->displayedGuides()) {
        const QPointF at = viewPoint(QPointF(guide.position, guide.position));
        const double distance = guide.axis == Qt::Vertical ? std::abs(point.x() - at.x()) : std::abs(point.y() - at.y());
        if (distance <= tolerance && (!best || distance < bestDistance)) {
            best = guide;
            bestDistance = distance;
        }
    }
    return best;
}

double CanvasView::guideSnapTolerance() const {
    return Theme::size(QStringLiteral("size.transform.snapDistance")) / std::max(viewport_.pointsPerPixel(), 0.0001);
}

bool CanvasView::isOverRuler(QPointF point) const {
    return session_ && session_->viewOption(EditorSession::ViewOption::Rulers) && (point.x() < 0 || point.y() < 0);
}

std::optional<QRectF> CanvasView::cropViewRect() const {
    if (tool_ != Tool::Crop || !session_ || !session_->document()) return std::nullopt;
    const QRectF rect = session_->visibleCropRect();
    return QRectF(viewPoint(rect.topLeft()), rect.size() * viewport_.pointsPerPixel());
}

QList<QPointF> CanvasView::cropHandles() const {
    const auto rect = cropViewRect();
    if (!rect) return {};
    QList<QPointF> points;
    for (const QPointF& unit : TransformMath::handles())
        points.append(QPointF(rect->left() + unit.x() * rect->width(), rect->top() + unit.y() * rect->height()));
    return points;
}

QList<std::pair<int, QRectF>> CanvasView::cropResizeRegions() const {
    const auto frame = cropViewRect();
    if (!frame) return {};
    const QRectF rect = *frame;
    const QList<QPointF> handles = cropHandles();
    const double radius = Theme::size(QStringLiteral("size.crop.grabRadius"));
    QList<std::pair<int, QRectF>> regions;
    for (int index : {0, 2, 4, 6})
        regions.append({index, QRectF(handles[index].x() - radius, handles[index].y() - radius, radius * 2, radius * 2)});
    // Entire edges are draggable, not just the small midpoint squares.
    for (int index : {1, 5})
        regions.append({index, QRectF(rect.left() + radius, handles[index].y() - radius, std::max(0.0, rect.width() - radius * 2), radius * 2)});
    for (int index : {3, 7})
        regions.append({index, QRectF(handles[index].x() - radius, rect.top() + radius, radius * 2, std::max(0.0, rect.height() - radius * 2))});
    return regions;
}

// A grabbed handle or edge resizes; inside a frame smaller than the canvas, a drag moves it; anywhere else it draws a
// new one.
void CanvasView::beginCropDrag(QPointF point) {
    if (!session_ || !session_->document()) return;
    const QPointF pixel = documentPoint(point);
    const QRectF rect = session_->visibleCropRect();
    CropMath::Drag drag{pixel, rect, CropMath::Drag::Mode::Create, 0};
    const auto regions = cropResizeRegions();
    const auto hit = std::find_if(regions.begin(), regions.end(), [&](const auto& region) { return region.second.contains(point); });
    const QRectF canvas(QPointF(0, 0), documentSize());
    if (hit != regions.end()) {
        drag.mode = CropMath::Drag::Mode::Resize;
        drag.handle = hit->first;
    } else if (session_->cropRect() && session_->cropRect()->contains(pixel) && rect != canvas) {
        drag.mode = CropMath::Drag::Mode::Move;
    } else {
        session_->cancelCrop();
    }
    cropDrag_ = drag;
    CropMath::Snap snap;
    session_->cropSnapTargets(snap.xs, snap.ys);
    snap.tolerance = Theme::size(QStringLiteral("size.crop.snapDistance")) / std::max(viewport_.pointsPerPixel(), 0.0001);
    cropSnap_ = snap;
    if (drag.mode == CropMath::Drag::Mode::Move) setCursor(Qt::ClosedHandCursor);
}

// Alt keeps the frame's center fixed; edges snap to nearby layer and canvas edges unless Ctrl is held.
void CanvasView::dragCrop(QPointF point, Qt::KeyboardModifiers modifiers) {
    if (!cropDrag_ || !session_ || !session_->document()) return;
    const QPointF pixel = documentPoint(point);
    const bool symmetric = modifiers & Qt::AltModifier;
    const auto ratio = session_->cropRatio();
    QRectF next = cropDrag_->updated(pixel, ratio, symmetric);
    if (cropSnap_ && session_->snappingEnabled && !(modifiers & Qt::ControlModifier))
        next = cropSnap_->apply(next, *cropDrag_, pixel, ratio, symmetric);
    session_->setCropRect(next);
}

// Escape cancels the frame and Enter crops to it.
bool CanvasView::handleCropKey(int key) {
    if (tool_ != Tool::Crop || !session_) return false;
    if (key == Qt::Key_Escape) {
        // With no frame left, Escape goes on (out of fullscreen).
        if (!session_->cropRect() && !cropDrag_) return false;
        cropDrag_.reset();
        session_->cancelCrop();
        return true;
    }
    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        cropDrag_.reset();
        session_->commitCrop();
        return true;
    }
    return false;
}

} // namespace pe
