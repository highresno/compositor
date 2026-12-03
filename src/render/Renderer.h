#pragma once

#include <QColor>
#include <QSize>
#include <QString>
#include <QWidget>
#include <memory>

namespace pe {

// What one frame of the canvas needs. Grows with the document model (layers, viewport, overlays).
struct CanvasFrame {
    QColor surround;
};

// Draws the canvas straight into a native window on the GPU. On Windows this is Direct3D 12; elsewhere there is
// none and the canvas paints with Qt, which keeps the shell runnable for checks on other systems.
class Renderer {
public:
    virtual ~Renderer() = default;
    virtual bool initialize(WId window, QSize pixelSize) = 0;
    virtual void resize(QSize pixelSize) = 0;
    virtual void render(const CanvasFrame& frame) = 0;
    // The adapter in use, for the About box and bug reports.
    virtual QString description() const = 0;
};

std::unique_ptr<Renderer> createNativeRenderer();

} // namespace pe
