#pragma once

#include "render/Renderer.h"

#include <QWidget>
#include <memory>

namespace pe {

// The canvas area. Draws through the GPU renderer into its own native window when one is available, and with Qt
// otherwise (no GPU renderer on this system, or Direct3D 12 failed to start).
class CanvasView : public QWidget {
    Q_OBJECT
public:
    explicit CanvasView(QWidget* parent = nullptr);
    ~CanvasView() override;

    QPaintEngine* paintEngine() const override;
    QString rendererDescription() const;

protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    QSize pixelSize() const;
    CanvasFrame frame() const;

    std::unique_ptr<Renderer> renderer_;
    bool native_ = false;
};

} // namespace pe
