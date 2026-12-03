#include "render/Navigator.h"

#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "render/CanvasView.h"
#include "theme/Theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <cmath>

namespace pe {

namespace {
double token(const char* key) { return Theme::size(QString::fromLatin1(key)); }
} // namespace

QRectF NavigatorGeometry::imageRect() const {
    if (documentSize.isEmpty() || box.isEmpty()) return {};
    const double scale = std::min(box.width() / documentSize.width(), box.height() / documentSize.height());
    const QSizeF size = documentSize * scale;
    return QRectF((box.width() - size.width()) / 2, (box.height() - size.height()) / 2, size.width(), size.height());
}

QRectF NavigatorGeometry::thumbnailRect(const QRectF& documentRect) const {
    const QRectF image = imageRect();
    const double scale = documentSize.width() > 0 ? image.width() / documentSize.width() : 0;
    return QRectF(image.left() + documentRect.left() * scale, image.top() + documentRect.top() * scale,
                  documentRect.width() * scale, documentRect.height() * scale);
}

QPointF NavigatorGeometry::documentPoint(QPointF point) const {
    const QRectF image = imageRect();
    const double scale = documentSize.width() > 0 ? image.width() / documentSize.width() : 0;
    if (scale <= 0) return {};
    return QPointF(std::clamp((point.x() - image.left()) / scale, 0.0, documentSize.width()),
                   std::clamp((point.y() - image.top()) / scale, 0.0, documentSize.height()));
}

NavigatorMinimap::NavigatorMinimap(CanvasView* canvas) : QWidget(canvas), canvas_(canvas) {
    setObjectName(QStringLiteral("Navigator"));
    setAccessibleName(tr("Navigator"));
    setToolTip(tr("Click or drag to move the view"));
    setCursor(Qt::ArrowCursor);
    hide();
    settle_.setSingleShot(true);
    settle_.setInterval(250);
    connect(&settle_, &QTimer::timeout, this, &NavigatorMinimap::redrawPicture);
    connect(canvas_, &CanvasView::viewportChanged, this, &NavigatorMinimap::refresh);
}

void NavigatorMinimap::setSession(EditorSession* session) {
    if (session_) disconnect(session_, nullptr, this, nullptr);
    session_ = session;
    if (session_)
        connect(session_, &EditorSession::documentChanged, this, [this] {
            // Edits settle first, so a stroke or a drag redraws the picture once, afterwards.
            if (isVisible()) settle_.start();
            else picture_ = QImage();
            refresh();
        });
    picture_ = QImage();
    refresh();
}

void NavigatorMinimap::setEnabledByMenu(bool on) {
    menuOn_ = on;
    refresh();
}

QSize NavigatorMinimap::sizeFor(QSizeF document) {
    if (document.isEmpty()) return {};
    const QSizeF largest(token("size.navigator.width"), token("size.navigator.height"));
    const double scale = std::min(largest.width() / document.width(), largest.height() / document.height());
    return QSize(int(std::round(document.width() * scale)), int(std::round(document.height() * scale)));
}

void NavigatorMinimap::refresh() {
    const bool shown = menuOn_ && session_ && session_->document() && !canvas_->isCanvasOnly() &&
                       canvas_->viewport().zoom() >= zoomShown - 1e-9;
    if (!shown) {
        hide();
        return;
    }
    const QSize size = sizeFor(QSizeF(session_->document()->size()));
    const int margin = int(token("size.navigator.margin"));
    setFixedSize(size);
    move(canvas_->width() - margin - size.width(), margin);
    show();
    raise();
    if (picture_.isNull()) redrawPicture();
    update();
}

// The whole document, no more than a few hundred pixels on its longer side, never enlarged.
void NavigatorMinimap::redrawPicture() {
    if (!session_ || !session_->document()) return;
    const Document& document = *session_->document();
    const int maxSide = int(token("size.navigator.picturePixels"));
    QImage full = flattenDocument(document);
    if (std::max(full.width(), full.height()) > maxSide)
        full = full.scaled(maxSide, maxSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    picture_ = full;
    update();
}

void NavigatorMinimap::paintEvent(QPaintEvent*) {
    if (!session_ || !session_->document()) return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const double radius = token("size.navigator.radius");
    QPainterPath clip;
    clip.addRoundedRect(QRectF(rect()), radius, radius);
    painter.setClipPath(clip);
    painter.fillRect(rect(), Theme::color(QStringLiteral("color.navigator.background")));
    const NavigatorGeometry geometry{QSizeF(session_->document()->size()), QSizeF(size())};
    if (!picture_.isNull()) {
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(geometry.imageRect(), picture_);
    }
    const QRectF shown = geometry.thumbnailRect(canvas_->viewport().visibleDocumentRect(QSizeF(session_->document()->size())))
                             .intersected(geometry.imageRect());
    if (!shown.isEmpty()) {
        const double line = token("size.navigator.boxWidth");
        QRectF box(shown.topLeft(), QSizeF(std::max(3.0, shown.width()), std::max(3.0, shown.height())));
        painter.setPen(QPen(Theme::color(QStringLiteral("color.accent")), line));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(box.adjusted(line / 2, line / 2, -line / 2, -line / 2));
    }
    painter.setClipping(false);
    painter.setPen(QPen(Theme::color(QStringLiteral("color.navigator.border")), 1));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
}

void NavigatorMinimap::moveView(QPointF point) {
    if (!session_ || !session_->document()) return;
    const NavigatorGeometry geometry{QSizeF(session_->document()->size()), QSizeF(size())};
    canvas_->centerOn(geometry.documentPoint(point));
}

void NavigatorMinimap::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) moveView(event->position());
}

void NavigatorMinimap::mouseMoveEvent(QMouseEvent* event) {
    if (event->buttons() & Qt::LeftButton) moveView(event->position());
}

} // namespace pe
