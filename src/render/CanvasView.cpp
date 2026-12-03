#include "render/CanvasView.h"

#include "theme/Theme.h"

#include <QGuiApplication>
#include <QPainter>
#include <QResizeEvent>
#include <QtDebug>

namespace pe {

CanvasView::CanvasView(QWidget* parent) : QWidget(parent) {
    // Only on a real Windows desktop: the offscreen platform used for screenshots in CI has no window to draw into.
    if (QGuiApplication::platformName() == QStringLiteral("windows")) renderer_ = createNativeRenderer();
    setObjectName(QStringLiteral("Canvas"));
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    if (renderer_) {
        // The GPU owns this widget's pixels: Qt must neither paint nor clear it.
        setAttribute(Qt::WA_NativeWindow);
        setAttribute(Qt::WA_PaintOnScreen);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_OpaquePaintEvent);
    }
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

CanvasView::~CanvasView() = default;

QPaintEngine* CanvasView::paintEngine() const {
    return native_ ? nullptr : QWidget::paintEngine();
}

QString CanvasView::rendererDescription() const {
    return native_ && renderer_ ? renderer_->description() : QStringLiteral("Qt (software)");
}

QSize CanvasView::pixelSize() const {
    return size() * devicePixelRatioF();
}

CanvasFrame CanvasView::frame() const {
    return CanvasFrame{Theme::color(QStringLiteral("color.surface.canvasSurround"))};
}

void CanvasView::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (renderer_ && !native_) {
        native_ = renderer_->initialize(winId(), pixelSize());
        if (!native_) {
            qWarning() << "GPU renderer unavailable; painting the canvas with Qt";
            renderer_.reset();
            setAttribute(Qt::WA_PaintOnScreen, false);
        }
        update();
    }
}

void CanvasView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (native_) renderer_->resize(pixelSize());
}

void CanvasView::paintEvent(QPaintEvent*) {
    if (native_) {
        renderer_->render(frame());
        return;
    }
    QPainter painter(this);
    painter.fillRect(rect(), frame().surround);
}

} // namespace pe
