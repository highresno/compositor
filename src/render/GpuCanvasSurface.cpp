#include "render/GpuCanvasSurface.h"

#include "theme/Theme.h"

#include <QFile>
#include <rhi/qrhi.h>

#include <algorithm>
#include <cstring>

namespace pe {

namespace {

QShader loadShader(const QString& name) {
    QFile file(name);
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "Missing shader" << name;
        return {};
    }
    return QShader::fromSerialized(file.readAll());
}

void putColor(float* out, const QColor& color) {
    // Premultiplied, as the shader blends with them.
    const float a = float(color.alphaF());
    out[0] = float(color.redF()) * a;
    out[1] = float(color.greenF()) * a;
    out[2] = float(color.blueF()) * a;
    out[3] = a;
}

struct Uniforms {
    float docRect[4];
    float surround[4];
    float checkerBase[4];
    float checkerAlternate[4];
    float shadowColor[4];
    float params[4];
    float frame[4];
};

} // namespace

GpuCanvasSurface::GpuCanvasSurface(QWidget* parent) : QRhiWidget(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
#if defined(Q_OS_WIN)
    setApi(QRhiWidget::Api::Direct3D12);
#endif
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

GpuCanvasSurface::~GpuCanvasSurface() = default;

void GpuCanvasSurface::setDocumentImage(const QImage& image) {
    image_ = image;
    imageDirty_ = true;
    dirtyRegion_ = QRect();
    update();
}

void GpuCanvasSurface::patchDocumentImage(const QImage& patch, QPoint topLeft) {
    if (image_.isNull() || patch.isNull()) return;
    const QRect rect = QRect(topLeft, patch.size()).intersected(image_.rect());
    if (rect.isEmpty()) return;
    if (image_.format() != QImage::Format_RGBA8888_Premultiplied) image_ = image_.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const QImage source = patch.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    for (int y = rect.top(); y <= rect.bottom(); ++y)
        memcpy(image_.scanLine(y) + size_t(rect.left()) * 4, source.constScanLine(y - topLeft.y()) + size_t(rect.left() - topLeft.x()) * 4,
               size_t(rect.width()) * 4);
    dirtyRegion_ = dirtyRegion_.united(rect);
    update();
}

void GpuCanvasSurface::setFrame(const Frame& frame) {
    frame_ = frame;
    update();
}

QString GpuCanvasSurface::description() const {
    return description_.isEmpty() ? QStringLiteral("GPU (starting)") : description_;
}

void GpuCanvasSurface::initialize(QRhiCommandBuffer*) {
    QRhi* r = rhi();
    description_ = QStringLiteral("%1 · %2").arg(QString::fromLatin1(r->backendName()), QString::fromUtf8(r->driverInfo().deviceName));

    uniforms_.reset(r->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(Uniforms)));
    uniforms_->create();
    // Mipmaps give a clean picture when zoomed out (the original's "sharp high-quality downsampling").
    smooth_.reset(r->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear,
                                QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    smooth_->create();
    square_.reset(r->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    square_->create();

    texture_.reset();
    imageDirty_ = true;
    QImage placeholder(1, 1, QImage::Format_RGBA8888_Premultiplied);
    placeholder.fill(Qt::transparent);
    if (image_.isNull()) image_ = placeholder;

    pipeline_.reset(r->newGraphicsPipeline());
    pipeline_->setShaderStages({
        {QRhiShaderStage::Vertex, loadShader(QStringLiteral(":/shaders/canvas.vert.qsb"))},
        {QRhiShaderStage::Fragment, loadShader(QStringLiteral(":/shaders/canvas.frag.qsb"))},
    });
    pipeline_->setVertexInputLayout({});
    pipeline_->setSampleCount(sampleCount());
    pipeline_->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    // Bindings are laid out once from a placeholder texture; real ones replace them with the same layout.
    texture_.reset(r->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
    texture_->create();
    rebuildBindings();
    pipeline_->setShaderResourceBindings(smoothBindings_.get());
    pipeline_->create();
}

void GpuCanvasSurface::rebuildBindings() {
    QRhi* r = rhi();
    const auto make = [&](QRhiSampler* sampler) {
        std::unique_ptr<QRhiShaderResourceBindings> srb(r->newShaderResourceBindings());
        srb->setBindings({
            QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::FragmentStage, uniforms_.get()),
            QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, texture_.get(), sampler),
        });
        srb->create();
        return srb;
    };
    smoothBindings_ = make(smooth_.get());
    squareBindings_ = make(square_.get());
}

void GpuCanvasSurface::render(QRhiCommandBuffer* cb) {
    QRhi* r = rhi();
    QRhiResourceUpdateBatch* updates = r->nextResourceUpdateBatch();

    if (imageDirty_ && !image_.isNull()) {
        imageDirty_ = false;
        // Until tiles arrive, a document larger than the GPU's textures is shown scaled down to fit.
        const int maxSide = r->resourceLimit(QRhi::TextureSizeMax);
        QImage upload = image_.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        if (upload.width() > maxSide || upload.height() > maxSide)
            upload = upload.scaled(maxSide, maxSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        if (!texture_ || texture_->pixelSize() != upload.size() || texture_->flags() == QRhiTexture::Flags()) {
            texture_.reset(r->newTexture(QRhiTexture::RGBA8, upload.size(), 1,
                                         QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips));
            texture_->create();
            rebuildBindings();
        }
        updates->uploadTexture(texture_.get(), upload);
        updates->generateMips(texture_.get());
        dirtyRegion_ = QRect();
    } else if (!dirtyRegion_.isEmpty() && texture_ && texture_->pixelSize() == image_.size()) {
        QRhiTextureSubresourceUploadDescription part(image_.copy(dirtyRegion_));
        part.setDestinationTopLeft(dirtyRegion_.topLeft());
        updates->uploadTexture(texture_.get(), QRhiTextureUploadDescription({0, 0, part}));
        updates->generateMips(texture_.get());
        dirtyRegion_ = QRect();
    } else if (!dirtyRegion_.isEmpty()) {
        // Shown scaled down (larger than the GPU allows): the whole picture goes up again.
        dirtyRegion_ = QRect();
        imageDirty_ = true;
        update();
    }

    const QSize size = renderTarget()->pixelSize();
    const double dpr = double(size.width()) / std::max(1, width());
    Uniforms u{};
    const QRectF rect = frame_.documentRect;
    u.docRect[0] = float(rect.x() * dpr);
    u.docRect[1] = float(rect.y() * dpr);
    u.docRect[2] = float(rect.width() * dpr);
    u.docRect[3] = float(rect.height() * dpr);
    putColor(u.surround, Theme::color(QStringLiteral("color.surface.canvasSurround")));
    putColor(u.checkerBase, Theme::color(QStringLiteral("color.checker.base")));
    putColor(u.checkerAlternate, Theme::color(QStringLiteral("color.checker.alternate")));
    const QColor shadow = Theme::color(QStringLiteral("color.canvas.shadow"));
    u.shadowColor[0] = float(shadow.redF());
    u.shadowColor[1] = float(shadow.greenF());
    u.shadowColor[2] = float(shadow.blueF());
    u.shadowColor[3] = rect.isEmpty() ? 0.0f : float(shadow.alphaF());
    u.params[0] = float(Theme::size(QStringLiteral("size.checker.cell")) * dpr);
    u.params[1] = float(Theme::size(QStringLiteral("size.canvas.shadowOffsetY")) * dpr);
    u.params[2] = float(Theme::size(QStringLiteral("size.canvas.shadowBlur")) * dpr);
    u.params[3] = frame_.squarePixels ? 1.0f : 0.0f;
    u.frame[0] = float(size.width());
    u.frame[1] = float(size.height());
    u.frame[2] = r->isYUpInFramebuffer() ? 1.0f : 0.0f;
    updates->updateDynamicBuffer(uniforms_.get(), 0, sizeof(Uniforms), &u);

    const QColor clear = Theme::color(QStringLiteral("color.surface.canvasSurround"));
    cb->beginPass(renderTarget(), clear, {1.0f, 0}, updates);
    cb->setGraphicsPipeline(pipeline_.get());
    cb->setViewport(QRhiViewport(0, 0, float(size.width()), float(size.height())));
    cb->setShaderResources(frame_.squarePixels ? squareBindings_.get() : smoothBindings_.get());
    cb->draw(3);
    cb->endPass();
}

void GpuCanvasSurface::releaseResources() {
    pipeline_.reset();
    smoothBindings_.reset();
    squareBindings_.reset();
    texture_.reset();
    smooth_.reset();
    square_.reset();
    uniforms_.reset();
    imageDirty_ = true;
}

} // namespace pe
