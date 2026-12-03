#include "render/CanvasRulers.h"

#include "document/EditorSession.h"
#include "render/CanvasView.h"
#include "theme/Theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <cmath>

namespace pe {

namespace {
double token(const char* key) { return Theme::size(QString::fromLatin1(key)); }
} // namespace

CanvasRuler::CanvasRuler(Qt::Orientation orientation, CanvasView* canvas, QWidget* parent)
    : QWidget(parent), orientation_(orientation), canvas_(canvas) {
    setObjectName(orientation == Qt::Horizontal ? QStringLiteral("HorizontalRuler") : QStringLiteral("VerticalRuler"));
    setAccessibleName(orientation == Qt::Horizontal ? tr("Horizontal ruler") : tr("Vertical ruler"));
    setAttribute(Qt::WA_OpaquePaintEvent);
    const int thickness = int(token("size.ruler.thickness"));
    if (orientation == Qt::Horizontal) setFixedHeight(thickness);
    else setFixedWidth(thickness);
    setCursor(orientation == Qt::Horizontal ? Qt::SizeVerCursor : Qt::SizeHorCursor);
    connect(canvas_, &CanvasView::viewportChanged, this, qOverload<>(&QWidget::update));
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

void CanvasRuler::setSession(EditorSession* session) {
    if (session_) disconnect(session_, nullptr, this, nullptr);
    session_ = session;
    if (session_) connect(session_, &EditorSession::documentChanged, this, qOverload<>(&QWidget::update));
    update();
}

double CanvasRuler::majorStep(double pointsPerPixel) {
    const double target = token("size.ruler.majorSpacing") / std::max(pointsPerPixel, 0.0001);
    static constexpr double nice[] = {1, 2, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000, 2000, 2500, 5000, 10000, 20000, 25000};
    for (double step : nice)
        if (step >= target) return step;
    return 50000;
}

QString CanvasRuler::label(double value) {
    const double rounded = std::round(value);
    return rounded == 0 ? QStringLiteral("0") : QString::number(qint64(rounded));
}

void CanvasRuler::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), Theme::color(QStringLiteral("color.ruler.background")));
    const bool horizontal = orientation_ == Qt::Horizontal;
    if (session_ && session_->document()) {
        // Ruler positions line up with the canvas's own coordinates along its axis.
        const QPoint offset = canvas_->mapTo(window(), QPoint(0, 0)) - mapTo(window(), QPoint(0, 0));
        const auto toRuler = [&](double value) {
            const QPointF view = canvas_->viewPoint(QPointF(value, value));
            return horizontal ? view.x() + offset.x() : view.y() + offset.y();
        };
        const auto fromRuler = [&](double along) {
            const QPointF view(along - offset.x(), along - offset.y());
            const QPointF document = canvas_->documentPoint(view);
            return horizontal ? document.x() : document.y();
        };
        const double step = majorStep(canvas_->viewport().pointsPerPixel());
        const double minor = step / 10;
        const double length = horizontal ? width() : height();
        const double start = fromRuler(0), end = fromRuler(length);
        const double first = std::floor(std::min(start, end) / minor) * minor;
        const double last = std::ceil(std::max(start, end) / minor) * minor;
        if (minor > 0 && std::isfinite(first) && std::isfinite(last)) {
            QFont font = Theme::font(FontRole::Small);
            font.setPixelSize(int(token("size.ruler.labelSize")));
            font.setStyleHint(QFont::Monospace);
            painter.setFont(font);
            const QColor tick = Theme::color(QStringLiteral("color.ruler.tick"));
            const QColor labels = Theme::color(QStringLiteral("color.ruler.label"));
            const double thickness = horizontal ? height() : width();
            const int count = int(std::round((last - first) / minor));
            for (int i = 0; i <= count; ++i) {
                const double value = first + i * minor;
                const double at = std::round(toRuler(value));
                const double remainder = std::abs(std::remainder(value, step));
                const bool major = remainder < 0.001;
                const bool mid = !major && std::abs(std::remainder(value, step / 2)) < 0.001;
                const double tickLength = major ? token("size.ruler.majorTick") : mid ? token("size.ruler.midTick") : token("size.ruler.minorTick");
                if (horizontal) painter.fillRect(QRectF(at, thickness - tickLength, 1, tickLength), tick);
                else painter.fillRect(QRectF(thickness - tickLength, at, tickLength, 1), tick);
                if (!major) continue;
                painter.setPen(labels);
                const QString text = label(value);
                if (horizontal) {
                    painter.drawText(QPointF(at + 2, painter.fontMetrics().ascent()), text);
                } else {
                    // Vertical labels run along the tick, turned to read upward.
                    painter.save();
                    painter.translate(1 + painter.fontMetrics().ascent(), at + 2);
                    painter.rotate(-90);
                    painter.drawText(QPointF(-painter.fontMetrics().horizontalAdvance(text), 0), text);
                    painter.restore();
                }
            }
        }
    }
    const QColor edge = Theme::color(QStringLiteral("color.ruler.edge"));
    if (horizontal) painter.fillRect(QRect(0, height() - 1, width(), 1), edge);
    else painter.fillRect(QRect(width() - 1, 0, 1, height()), edge);
}

double CanvasRuler::documentPosition(QPointF globalPoint) const {
    const QPointF document = canvas_->documentPoint(canvas_->mapFromGlobal(globalPoint));
    return orientation_ == Qt::Horizontal ? document.y() : document.x();
}

void CanvasRuler::mousePressEvent(QMouseEvent* event) {
    canvas_->setFocus(Qt::MouseFocusReason);
    if (event->button() != Qt::LeftButton || !session_ || !session_->canEditGuides()) return;
    session_->beginGuideCreation(orientation_, documentPosition(event->globalPosition()), canvas_->guideSnapTolerance());
}

void CanvasRuler::mouseMoveEvent(QMouseEvent* event) {
    if (!session_ || !session_->guideDrag()) return;
    session_->moveGuideDrag(documentPosition(event->globalPosition()), canvas_->guideSnapTolerance());
}

void CanvasRuler::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !session_ || !session_->guideDrag()) return;
    session_->finishGuideDrag(canvas_->isOverRuler(canvas_->mapFromGlobal(event->globalPosition())));
}

CanvasRulerCorner::CanvasRulerCorner(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("RulerCorner"));
    const int thickness = int(token("size.ruler.thickness"));
    setFixedSize(thickness, thickness);
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

void CanvasRulerCorner::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), Theme::color(QStringLiteral("color.ruler.background")));
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(Theme::color(QStringLiteral("color.ruler.cornerLine")), 1));
    const double side = width();
    painter.drawLine(QPointF(5, side - 4), QPointF(side - 4, 5));
}

} // namespace pe
