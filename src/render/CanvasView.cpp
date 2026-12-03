#include "render/CanvasView.h"

#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "theme/Theme.h"

#ifdef PE_HAS_RHI
#include "render/GpuCanvasSurface.h"
#endif

#include <QGuiApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <cmath>

namespace pe {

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

void CanvasView::refreshView() {
#ifdef PE_HAS_RHI
    if (auto* surface = qobject_cast<GpuCanvasSurface*>(gpu_.data())) {
        GpuCanvasSurface::Frame frame;
        frame.documentRect = flattened_.isNull() ? QRectF() : viewport_.documentRect(documentSize());
        frame.squarePixels = viewport_.zoom() >= 1;
        surface->setFrame(frame);
        return;
    }
#endif
    update();
}

void CanvasView::setSession(EditorSession* session) {
    if (session_) disconnect(session_, nullptr, this, nullptr);
    session_ = session;
    if (session_) connect(session_, &EditorSession::documentChanged, this, &CanvasView::documentChanged);
    documentChanged();
}

QSizeF CanvasView::documentSize() const {
    return session_ && session_->document() ? QSizeF(session_->document()->size()) : QSizeF();
}

void CanvasView::documentChanged() {
    const auto& document = session_ ? session_->document() : std::optional<Document>();
    if (!document) {
        flattened_ = {};
        lastDocumentID_ = {};
        lastDocumentSize_ = {};
        refreshView();
        emit viewportChanged();
        return;
    }
    flattened_ = flattenDocument(session_->displayDocument());
#ifdef PE_HAS_RHI
    if (auto* surface = qobject_cast<GpuCanvasSurface*>(gpu_.data())) surface->setDocumentImage(flattened_);
#endif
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

void CanvasView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (gpu_) gpu_->setGeometry(rect());
    const QSizeF doc = documentSize();
    viewport_.resize(QSizeF(size()), devicePixelRatioF(), doc.isEmpty() ? nullptr : &doc,
                     Theme::size(QStringLiteral("size.canvas.fitMargin")));
    refreshView();
    emit viewportChanged();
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
    painter.fillRect(rect(), Theme::color(QStringLiteral("color.surface.canvasSurround")));
    if (flattened_.isNull()) return;
    const QRectF rect = viewport_.documentRect(documentSize());
    paintShadow(painter, rect);
    paintCheckerboard(painter, rect);
    // Smooth when zoomed out, square pixels when zoomed in, as in the original.
    painter.setRenderHint(QPainter::SmoothPixmapTransform, viewport_.zoom() < 1);
    painter.drawImage(rect, flattened_);
}

void CanvasView::wheelEvent(QWheelEvent* event) {
    if (documentSize().isEmpty()) return;
    if (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) {
        // Smooth zoom about the pointer: one wheel notch is about 19%.
        const double notches = event->angleDelta().y() / 120.0;
        viewport_.setZoom(viewport_.zoom() * std::pow(1.19, notches), event->position(), documentSize());
    } else {
        QPointF delta = event->pixelDelta().isNull() ? QPointF(event->angleDelta()) / 2.0 : QPointF(event->pixelDelta());
        if (event->modifiers() & Qt::ShiftModifier) delta = QPointF(delta.y(), delta.x());
        viewport_.translate(delta);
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
    if (pan) {
        panning_ = true;
        lastPointer_ = event->position();
        updateCursor();
        return;
    }
    if (event->button() == Qt::LeftButton && tool_ == Tool::Zoom) {
        const int step = (event->modifiers() & Qt::AltModifier) ? -1 : 1;
        viewport_.setZoom(viewport_.keyboardZoomTarget(step), event->position(), documentSize());
        refreshView();
        emit viewportChanged();
    }
}

void CanvasView::mouseMoveEvent(QMouseEvent* event) {
    if (!panning_) return;
    viewport_.translate(event->position() - lastPointer_);
    lastPointer_ = event->position();
    refreshView();
    emit viewportChanged();
}

void CanvasView::mouseReleaseEvent(QMouseEvent*) {
    panning_ = false;
    updateCursor();
}

void CanvasView::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        spaceHeld_ = true;
        updateCursor();
        return;
    }
    QWidget::keyPressEvent(event);
}

void CanvasView::keyReleaseEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        spaceHeld_ = false;
        updateCursor();
        return;
    }
    QWidget::keyReleaseEvent(event);
}

void CanvasView::focusOutEvent(QFocusEvent* event) {
    spaceHeld_ = false;
    panning_ = false;
    updateCursor();
    QWidget::focusOutEvent(event);
}

void CanvasView::updateCursor() {
    if (panning_) setCursor(Qt::ClosedHandCursor);
    else if (spaceHeld_ || tool_ == Tool::Hand) setCursor(Qt::OpenHandCursor);
    else if (tool_ == Tool::Zoom) setCursor(Qt::CrossCursor);
    else unsetCursor();
}

} // namespace pe
