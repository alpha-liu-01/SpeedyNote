// ============================================================================
// RhiMeshRenderer - Implementation
// ============================================================================

#include "RhiMeshRenderer.h"

#include <QFile>
#include <QMatrix4x4>

#include <algorithm>

namespace {

QShader loadShader(const QString& name)
{
    QFile file(QStringLiteral(":/gpu/%1.qsb").arg(name));
    return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
}

} // namespace

void RhiMeshRenderer::releaseResources()
{
    m_solidPipeline.reset();
    m_imagePipeline.reset();
    m_solidBindings.reset();
    m_imageBindings.reset();
    m_texture.reset();
    m_sampler.reset();
    m_uniforms.reset();
    m_instanceBuffer.reset();
    m_corners.reset();
    m_cornersUploaded = false;
    m_passFormat.clear();
    m_rhi = nullptr;
}

std::unique_ptr<QRhiGraphicsPipeline> RhiMeshRenderer::makePipeline(
    const QString& shader, QRhiShaderResourceBindings* srb)
{
    std::unique_ptr<QRhiGraphicsPipeline> pipeline(m_rhi->newGraphicsPipeline());
    pipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(shader + QStringLiteral(".vert"))},
                               {QRhiShaderStage::Fragment, loadShader(shader + QStringLiteral(".frag"))}});
    QRhiVertexInputLayout layout;
    layout.setBindings({{2 * sizeof(float)},
                        {sizeof(Instance), QRhiVertexInputBinding::PerInstance}});
    layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0},
                          {1, 1, QRhiVertexInputAttribute::Float4, offsetof(Instance, rect)},
                          {1, 2, QRhiVertexInputAttribute::Float4, offsetof(Instance, color)}});
    pipeline->setVertexInputLayout(layout);
    pipeline->setTopology(QRhiGraphicsPipeline::TriangleStrip);
    QRhiGraphicsPipeline::TargetBlend blend;  // premultiplied source-over
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    pipeline->setTargetBlends({blend});
    pipeline->setSampleCount(m_target.rt->sampleCount());
    pipeline->setShaderResourceBindings(srb);
    pipeline->setRenderPassDescriptor(m_target.rt->renderPassDescriptor());
    if (!pipeline->create()) {
        qWarning() << "RhiMeshRenderer: could not create the" << shader << "pipeline";
        return nullptr;
    }
    return pipeline;
}

void RhiMeshRenderer::ensureResources()
{
    if (m_rhi != m_target.rhi) {
        releaseResources();
        m_rhi = m_target.rhi;
    }

    using Srb = QRhiShaderResourceBinding;
    if (!m_corners) {
        m_corners.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                         8 * sizeof(float)));
        m_corners->create();
        m_uniforms.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 64));
        m_uniforms->create();
        m_sampler.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear,
                                          QRhiSampler::None, QRhiSampler::ClampToEdge,
                                          QRhiSampler::ClampToEdge));
        m_sampler->create();
        m_solidBindings.reset(m_rhi->newShaderResourceBindings());
        m_solidBindings->setBindings(
            {Srb::uniformBuffer(0, Srb::VertexStage, m_uniforms.get())});
        m_solidBindings->create();
    }

    const quint32 bytes = quint32(m_instances.size() * sizeof(Instance));
    if (bytes > 0 && (!m_instanceBuffer || m_instanceBuffer->size() < bytes)) {
        // Grows by doubling; bounded by the containers in view.
        const quint32 size = std::max<quint32>(bytes, m_instanceBuffer
                                                          ? 2 * m_instanceBuffer->size()
                                                          : 64 * sizeof(Instance));
        m_instanceBuffer.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, size));
        m_instanceBuffer->create();
    }

    if (!m_image.isNull() && (!m_texture || m_texture->pixelSize() != m_image.size())) {
        m_texture.reset(m_rhi->newTexture(QRhiTexture::RGBA8, m_image.size()));
        m_texture->create();
        m_imageBindings.reset(m_rhi->newShaderResourceBindings());
        m_imageBindings->setBindings(
            {Srb::uniformBuffer(0, Srb::VertexStage, m_uniforms.get()),
             Srb::sampledTexture(1, Srb::FragmentStage, m_texture.get(), m_sampler.get())});
        m_imageBindings->create();
    }

    // Pipelines depend on the render pass format, which can change with the
    // window (another screen, another target).
    const QVector<quint32> format = m_target.rt->renderPassDescriptor()->serializedFormat();
    if (format != m_passFormat) {
        m_solidPipeline.reset();
        m_imagePipeline.reset();
        m_passFormat = format;
    }
    if (!m_solidPipeline) {
        m_solidPipeline = makePipeline(QStringLiteral("solid"), m_solidBindings.get());
    }
    if (!m_image.isNull() && !m_imagePipeline) {
        m_imagePipeline = makePipeline(QStringLiteral("image"), m_imageBindings.get());
    }
}

void RhiMeshRenderer::beginFrame(const CanvasScene& scene, const RenderTarget& target)
{
    m_target = target;
    m_clearColor = scene.backgroundColor;
    m_rects.clear();
    m_instances.clear();
    m_solidCount = 0;
    m_image = QImage();
}

void RhiMeshRenderer::addInstance(const QRectF& r, const QColor& color)
{
    const qreal dpr = m_target.dpr;
    const float a = color.alphaF();
    m_instances.append(Instance{{float(r.left() * dpr), float(r.top() * dpr),
                         float(r.right() * dpr), float(r.bottom() * dpr)},
                        {color.redF() * a, color.greenF() * a, color.blueF() * a, a}});
}

void RhiMeshRenderer::drawContainers(const CanvasScene& scene)
{
    if (scene.mode == CanvasScene::Mode::Empty) {
        QRectF where;
        const QImage text = emptySceneImage(scene, &where);
        if (!text.isNull()) {
            m_image = text.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
            addInstance(where, Qt::white);
        }
        return;
    }
    appendPaperRects(scene, m_rects);
    for (const SolidRect& r : std::as_const(m_rects)) {
        addInstance(r.rect, r.color);
    }
    m_solidCount = m_instances.size();
}

void RhiMeshRenderer::endFrame()
{
    ensureResources();

    const QSize pixels = m_target.rt->pixelSize();
    QMatrix4x4 mvp = m_rhi->clipSpaceCorrMatrix();
    mvp.ortho(0, pixels.width(), pixels.height(), 0, -1, 1);

    QRhiResourceUpdateBatch* updates = m_rhi->nextResourceUpdateBatch();
    if (!m_cornersUploaded) {
        static const float corners[] = {0, 0, 1, 0, 0, 1, 1, 1};
        updates->uploadStaticBuffer(m_corners.get(), corners);
        m_cornersUploaded = true;
    }
    updates->updateDynamicBuffer(m_uniforms.get(), 0, 64, mvp.constData());
    if (!m_instances.isEmpty()) {
        updates->updateDynamicBuffer(m_instanceBuffer.get(), 0,
                                     quint32(m_instances.size() * sizeof(Instance)),
                                     m_instances.constData());
    }
    if (!m_image.isNull()) {
        updates->uploadTexture(m_texture.get(), m_image);
    }

    QRhiCommandBuffer* cb = m_target.cb;
    cb->beginPass(m_target.rt, m_clearColor, {1.0f, 0}, updates);
    const auto draw = [&](QRhiGraphicsPipeline* pipeline, QRhiShaderResourceBindings* srb,
                          int first, int count) {
        if (!pipeline || count <= 0) {
            return;
        }
        cb->setGraphicsPipeline(pipeline);
        cb->setViewport({0, 0, float(pixels.width()), float(pixels.height())});
        cb->setShaderResources(srb);
        // The first instance goes in as a buffer offset: OpenGL ES has no
        // base-instance draws.
        const QRhiCommandBuffer::VertexInput inputs[] = {
            {m_corners.get(), 0},
            {m_instanceBuffer.get(), quint32(first * sizeof(Instance))}};
        cb->setVertexInput(0, 2, inputs);
        cb->draw(4, count);
    };
    draw(m_solidPipeline.get(), m_solidBindings.get(), 0, m_solidCount);
    if (!m_image.isNull()) {
        draw(m_imagePipeline.get(), m_imageBindings.get(), m_solidCount, 1);
    }
    cb->endPass();

    m_image = QImage();
    m_target = RenderTarget();
}
