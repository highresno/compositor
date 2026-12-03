#pragma once

#include <QColor>

#include <QImage>
#include <QRect>
#include <QRectF>
#include <QRhiWidget>
#include <memory>

class QRhiBuffer;
class QRhiGraphicsPipeline;
class QRhiSampler;
class QRhiShaderResourceBindings;
class QRhiTexture;

namespace pe {

// Draws the canvas on the GPU through Qt RHI: Direct3D 12 on Windows, OpenGL or Vulkan on Linux, from one set of
// shaders (shaders/canvas.*). It only draws; CanvasView owns the viewport and handles input, and puts this on top
// of itself, transparent to the mouse.
class GpuCanvasSurface : public QRhiWidget {
    Q_OBJECT
public:
    struct Frame {
        QRectF documentRect; // In the widget's logical pixels.
        bool squarePixels = false;
        QColor surround;
    };

    explicit GpuCanvasSurface(QWidget* parent = nullptr);
    ~GpuCanvasSurface() override;

    void setDocumentImage(const QImage& image);
    // Replaces part of the picture (a brush stroke's latest dabs): only that part goes up to the GPU.
    void patchDocumentImage(const QImage& patch, QPoint topLeft);
    void setFrame(const Frame& frame);
    QString description() const;

protected:
    void initialize(QRhiCommandBuffer* cb) override;
    void render(QRhiCommandBuffer* cb) override;
    void releaseResources() override;

private:
    void rebuildBindings();

    QImage image_;
    bool imageDirty_ = true;
    QRect dirtyRegion_;
    Frame frame_;
    std::unique_ptr<QRhiBuffer> uniforms_;
    std::unique_ptr<QRhiTexture> texture_;
    std::unique_ptr<QRhiSampler> smooth_;
    std::unique_ptr<QRhiSampler> square_;
    std::unique_ptr<QRhiShaderResourceBindings> smoothBindings_;
    std::unique_ptr<QRhiShaderResourceBindings> squareBindings_;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline_;
    QString description_;
};

} // namespace pe
