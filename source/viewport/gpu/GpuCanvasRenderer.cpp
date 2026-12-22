// ============================================================================
// GpuCanvasRenderer - Implementation
// ============================================================================

#include "GpuCanvasRenderer.h"

#include "InkRibbon.h"

#include <QFile>
#include <QMatrix4x4>
#include <QVector2D>
#include <qfloat16.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

using Srb = QRhiShaderResourceBinding;

// Two or three screens of content; what is on screen is never evicted.
constexpr qint64 kInkBudget = 64ll << 20;
constexpr qint64 kImageBudget = 64ll << 20;

struct InkVertex {
    float centre[2];
    qfloat16 shape[4];   ///< Outward direction, half-width, side (see ink.vert)
    quint8 color[4];     ///< Premultiplied
};
static_assert(sizeof(InkVertex) == 20);

QShader loadShader(const char* name)
{
    QFile file(QStringLiteral(":/gpu/%1.qsb").arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
}

/// One stroke as a triangle strip. The first and last vertex are doubled, so
/// strokes that follow each other in the buffer make one strip.
void appendStroke(const QVector<InkPoint>& ribbon, const QColor& color, QVector<InkVertex>& out)
{
    const float alpha = color.alphaF();
    const auto byte = [alpha](float c) { return quint8(std::lround(c * alpha * 255.0f)); };
    InkVertex v;
    v.color[0] = byte(color.redF());
    v.color[1] = byte(color.greenF());
    v.color[2] = byte(color.blueF());
    v.color[3] = quint8(color.alpha());

    const auto pair = [&](const InkPoint& p, const QPointF& along, float code) {
        v.centre[0] = float(p.pos.x());
        v.centre[1] = float(p.pos.y());
        v.shape[2] = qfloat16(float(p.halfWidth));
        for (const float side : {1.0f, -1.0f}) {
            const QPointF direction = p.normal * side + along;
            v.shape[0] = qfloat16(float(direction.x()));
            v.shape[1] = qfloat16(float(direction.y()));
            v.shape[3] = qfloat16(side * code);
            out.append(v);
        }
    };
    const auto tangent = [](const InkPoint& p) { return QPointF(p.normal.y(), -p.normal.x()); };

    const qsizetype start = out.size();
    out.append(v);  // the doubled first vertex, filled in below
    pair(ribbon.first(), -tangent(ribbon.first()), 3.0f);
    for (const InkPoint& p : ribbon) {
        pair(p, QPointF(), 1.0f);
    }
    pair(ribbon.last(), tangent(ribbon.last()), 3.0f);
    out[start] = out[start + 1];
    out.append(InkVertex(out.last()));
}

} // namespace

// ============================================================================
// Resources
// ============================================================================

void GpuCanvasRenderer::releaseResources()
{
    m_pipelines = Pipelines();
    m_ink.clear();
    m_textures.clear();
    m_solidBindings.reset();
    m_inkBindings.reset();
    m_imageLayout.reset();
    m_layoutTexture.reset();
    m_sampler.reset();
    m_uniforms.reset();
    m_placementBuffer.reset();
    m_instanceBuffer.reset();
    m_corners.reset();
    m_cornersUploaded = false;
    m_failed = false;
    m_passFormat.clear();
    m_rhi = nullptr;
}

QRhiShaderResourceBinding GpuCanvasRenderer::projectionBinding() const
{
    return Srb::uniformBufferWithDynamicOffset(0, Srb::VertexStage, m_uniforms.get(), 64);
}

void GpuCanvasRenderer::ensureResources()
{
    if (m_rhi != m_target.rhi) {
        releaseResources();
        m_rhi = m_target.rhi;
    }
    if (m_corners) {
        return;
    }
    m_corners.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                     8 * sizeof(float)));
    m_corners->create();
    m_uniforms.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 64));
    m_uniforms->create();
    m_sampler.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                      QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    m_sampler->create();
    m_solidBindings.reset(m_rhi->newShaderResourceBindings());
    // With a dynamic offset, always 0, because Qt then sets the uniforms on every
    // use. Its OpenGL backend otherwise leaves a second pipeline with the matrix
    // of an earlier offscreen frame (QRhi::beginOffscreenFrame, Qt 6.11 and 6.12).
    m_solidBindings->setBindings({projectionBinding()});
    m_solidBindings->create();
    m_layoutTexture.reset(m_rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
    m_layoutTexture->create();
    m_imageLayout.reset(m_rhi->newShaderResourceBindings());
    m_imageLayout->setBindings(
        {projectionBinding(),
         Srb::sampledTexture(1, Srb::FragmentStage, m_layoutTexture.get(), m_sampler.get())});
    m_imageLayout->create();
}

void GpuCanvasRenderer::ensureDynamicBuffer(std::unique_ptr<QRhiBuffer>& buffer,
                                          QRhiBuffer::UsageFlags usage, quint32 bytes)
{
    if (bytes == 0 || (buffer && buffer->size() >= bytes)) {
        return;
    }
    // Grows by doubling; bounded by the containers in view.
    const quint32 size = std::max<quint32>({bytes, buffer ? 2 * buffer->size() : 0, 4096});
    buffer.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, usage, size));
    buffer->create();
}

bool GpuCanvasRenderer::ensurePipelines()
{
    // Pipelines depend on the render pass format, which can change with the
    // window (another screen, another target).
    QRhiRenderPassDescriptor* pass = m_target.rt->renderPassDescriptor();
    const QVector<quint32> format = pass->serializedFormat();
    if (format != m_passFormat || m_passSamples != m_target.rt->sampleCount()) {
        m_pipelines = Pipelines();
        m_passFormat = format;
        m_passSamples = m_target.rt->sampleCount();
        m_failed = false;
    }
    if (m_pipelines.solid || m_failed) {
        return !m_failed;
    }

    QRhiVertexInputLayout rects;
    rects.setBindings({{2 * sizeof(float)},
                       {sizeof(Instance), QRhiVertexInputBinding::PerInstance}});
    rects.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0},
                         {1, 1, QRhiVertexInputAttribute::Float4, offsetof(Instance, rect)},
                         {1, 2, QRhiVertexInputAttribute::Float4, offsetof(Instance, color)}});
    QRhiVertexInputLayout ink;
    ink.setBindings({{sizeof(InkVertex)}});
    ink.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, offsetof(InkVertex, centre)},
                       {0, 1, QRhiVertexInputAttribute::Half4, offsetof(InkVertex, shape)},
                       {0, 2, QRhiVertexInputAttribute::UNormByte4, offsetof(InkVertex, color)}});

    enum class Blend { Over, Off };
    enum class Stencil { Off, OncePerStroke, Clear };
    const auto make = [&](const char* vertex, const char* fragment,
                          const QRhiVertexInputLayout& layout, QRhiShaderResourceBindings* bindings,
                          Stencil stencil, Blend mode = Blend::Over) {
        std::unique_ptr<QRhiGraphicsPipeline> p(m_rhi->newGraphicsPipeline());
        p->setShaderStages({{QRhiShaderStage::Vertex, loadShader(vertex)},
                            {QRhiShaderStage::Fragment, loadShader(fragment)}});
        p->setVertexInputLayout(layout);
        p->setTopology(QRhiGraphicsPipeline::TriangleStrip);
        QRhiGraphicsPipeline::TargetBlend blend;  // premultiplied source-over
        blend.enable = mode == Blend::Over;
        blend.srcColor = QRhiGraphicsPipeline::One;
        blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        blend.srcAlpha = QRhiGraphicsPipeline::One;
        blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        if (stencil != Stencil::Off) {
            QRhiGraphicsPipeline::StencilOpState op;
            if (stencil == Stencil::OncePerStroke) {
                // A pixel already marked with this stroke's reference is done.
                op.compareOp = QRhiGraphicsPipeline::NotEqual;
                op.passOp = QRhiGraphicsPipeline::Replace;
                p->setFlags(QRhiGraphicsPipeline::UsesStencilRef);
            } else {
                op.compareOp = QRhiGraphicsPipeline::Always;
                op.passOp = QRhiGraphicsPipeline::StencilZero;
                blend.colorWrite = {};
            }
            p->setStencilTest(true);
            p->setStencilFront(op);
            p->setStencilBack(op);
        }
        p->setTargetBlends({blend});
        p->setSampleCount(m_passSamples);
        p->setShaderResourceBindings(bindings);
        p->setRenderPassDescriptor(pass);
        if (!p->create()) {
            qWarning() << "GpuCanvasRenderer: could not create the" << fragment << "pipeline";
            m_failed = true;
        }
        return p;
    };
    QRhiShaderResourceBindings* solidSrb = m_solidBindings.get();
    QRhiShaderResourceBindings* inkSrb = m_inkBindings.get();
    m_pipelines.flat = make("flat.vert", "flat.frag", rects, solidSrb, Stencil::Off, Blend::Off);
    m_pipelines.solid = make("solid.vert", "solid.frag", rects, solidSrb, Stencil::Off);
    m_pipelines.stencilClear = make("solid.vert", "solid.frag", rects, solidSrb, Stencil::Clear);
    m_pipelines.image = make("image.vert", "image.frag", rects, m_imageLayout.get(), Stencil::Off);
    m_pipelines.opaqueImage =
        make("image.vert", "image.frag", rects, m_imageLayout.get(), Stencil::Off, Blend::Off);
    m_pipelines.ink = make("ink.vert", "ink.frag", ink, inkSrb, Stencil::Off);
    m_pipelines.inkCore = make("ink.vert", "inkcore.frag", ink, inkSrb, Stencil::OncePerStroke);
    m_pipelines.inkEdge = make("ink.vert", "ink.frag", ink, inkSrb, Stencil::OncePerStroke);
    return !m_failed;
}

QRhiResourceUpdateBatch* GpuCanvasRenderer::updates()
{
    if (!m_updates) {
        m_updates = m_rhi->nextResourceUpdateBatch();
    }
    return m_updates;
}

// ============================================================================
// Recording
// ============================================================================

void GpuCanvasRenderer::beginFrame(const CanvasScene& scene, const RenderTarget& target)
{
    m_target = target;
    m_clearColor = scene.backgroundColor;
    m_instances.clear();
    m_flatCount = m_paperCount = m_borderFirst = m_borderCount = 0;
    m_images.clear();
    m_overlayImages.clear();
    m_placements.clear();
    m_inkDraws.clear();
    m_refined = m_needsFrame = false;
    ensureResources();
    m_ink.nextFrame();
    m_textures.nextFrame();
    const QSize pixels = target.rt->pixelSize();
    m_projection = m_rhi->clipSpaceCorrMatrix();
    m_projection.ortho(0, pixels.width(), pixels.height(), 0, -1, 1);
}

/// The whole pixels of the paper as flat rectangles, then its edges, which may
/// cover pixels in part, as solids. A full-screen layer with the solid shader
/// is more than the slowest GPUs can afford (Mali-T860).
void GpuCanvasRenderer::addPaper(const QVector<SolidRect>& rects)
{
    const qreal dpr = m_target.dpr;
    m_rects.clear();
    for (const SolidRect& r : rects) {
        const QRectF px(r.rect.topLeft() * dpr, r.rect.size() * dpr);
        QRectF inner(QPointF(std::ceil(px.left()), std::ceil(px.top())),
                     QPointF(std::floor(px.right()), std::floor(px.bottom())));
        if (r.hidden) {
            inner.adjust(2, 2, -2, -2);
        }
        if (r.color.alpha() < 255 || inner.width() <= 0 || inner.height() <= 0) {
            m_rects.append(r);
            continue;
        }
        if (!r.hidden) {
            m_instances.append(Instance{
                {float(inner.left()), float(inner.top()), float(inner.right()),
                 float(inner.bottom())},
                {r.color.redF(), r.color.greenF(), r.color.blueF(), 1.0f}});
        }
        const auto edge = [&](qreal left, qreal top, qreal right, qreal bottom) {
            if (right > left && bottom > top) {
                m_rects.append({QRectF(QPointF(left, top) / dpr, QPointF(right, bottom) / dpr),
                                r.color});
            }
        };
        edge(px.left(), px.top(), px.right(), inner.top());
        edge(px.left(), inner.bottom(), px.right(), px.bottom());
        edge(px.left(), inner.top(), inner.left(), inner.bottom());
        edge(inner.right(), inner.top(), px.right(), inner.bottom());
    }
    m_flatCount = int(m_instances.size());
}

void GpuCanvasRenderer::addSolids(const QVector<SolidRect>& rects)
{
    const qreal dpr = m_target.dpr;
    for (const SolidRect& r : rects) {
        const float a = r.color.alphaF();
        m_instances.append(Instance{
            {float(r.rect.left() * dpr), float(r.rect.top() * dpr), float(r.rect.right() * dpr),
             float(r.rect.bottom() * dpr)},
            {r.color.redF() * a, r.color.greenF() * a, r.color.blueF() * a, a}});
    }
}

void GpuCanvasRenderer::addImage(const SceneImage& image, QVector<ImageDraw>& out)
{
    const QSize size = image.pixmap.size();
    if (size.isEmpty()) {
        return;
    }
    Texture* entry = m_textures.find(image.pixmap.cacheKey());
    if (!entry) {
        QImage pixels = image.pixmap.toImage();
        // Pixmaps are BGRA in memory; most GPUs take that as it is.
        const bool bgra = QSysInfo::ByteOrder == QSysInfo::LittleEndian
            && m_rhi->isTextureFormatSupported(QRhiTexture::BGRA8);
        if (!bgra) {
            pixels = std::move(pixels).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        } else if (pixels.format() != QImage::Format_RGB32) {
            pixels = std::move(pixels).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        }
        Texture texture;
        texture.texture.reset(
            m_rhi->newTexture(bgra ? QRhiTexture::BGRA8 : QRhiTexture::RGBA8, size));
        texture.texture->create();
        texture.bindings.reset(m_rhi->newShaderResourceBindings());
        texture.bindings->setBindings(
            {projectionBinding(),
             Srb::sampledTexture(1, Srb::FragmentStage, texture.texture.get(), m_sampler.get())});
        texture.bindings->create();
        updates()->uploadTexture(texture.texture.get(), pixels);
        entry = &m_textures.insert(image.pixmap.cacheKey(), std::move(texture),
                                   4ll * size.width() * size.height());
    }
    const QRectF& t = image.target;
    const QRectF& s = image.source;
    out.append({entry->bindings.get(), int(m_instances.size()), !image.pixmap.hasAlphaChannel()});
    m_instances.append(Instance{
        {float(t.left()), float(t.top()), float(t.right()), float(t.bottom())},
        {float(s.left()), float(s.top()), float(s.right()), float(s.bottom())}});
}

GpuCanvasRenderer::LayerInk GpuCanvasRenderer::buildInk(const VectorLayer& layer,
                                                    const QSet<QString>* excluded, qreal tolerance)
{
    LayerInk ink;
    QVector<InkVertex> vertices;
    QVector<InkPoint> ribbon;
    int strokesInRun = 0;
    for (const VectorStroke& stroke : layer.strokes()) {
        if (excluded && excluded->contains(stroke.id)) {
            continue;
        }
        InkRibbon::build(stroke, tolerance, ribbon);
        if (ribbon.isEmpty()) {
            continue;
        }
        const bool translucent = stroke.color.alpha() < 255;
        if (ink.runs.isEmpty() || translucent || ink.runs.last().translucent
            || strokesInRun >= InkRibbon::kChunkStrokes) {
            ink.runs.append(InkRun{quint32(vertices.size()), 0, QRectF(), translucent});
            strokesInRun = 0;
        }
        appendStroke(ribbon, stroke.color, vertices);
        InkRun& run = ink.runs.last();
        run.count = quint32(vertices.size()) - run.first;
        run.bounds |= InkRibbon::bounds(stroke);
        ++strokesInRun;
    }
    if (!vertices.isEmpty()) {
        const quint32 bytes = quint32(vertices.size() * sizeof(InkVertex));
        ink.vertices.reset(
            m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, bytes));
        ink.vertices->create();
        updates()->uploadStaticBuffer(ink.vertices.get(), vertices.constData());
    }
    return ink;
}

void GpuCanvasRenderer::addInk(const CanvasScene& scene, const SceneContainer& sc, int layerIndex,
                             bool lassoLayer, int placement)
{
    const VectorLayer* layer = sc.container.content->layer(layerIndex);
    if (!layer || !layer->visible || layer->isEmpty()) {
        return;
    }
    const QSet<QString>* excluded =
        lassoLayer && !scene.lassoExcludedIds.isEmpty() ? &scene.lassoExcludedIds : nullptr;
    const size_t exclusion = excluded ? InkRibbon::exclusionKey(*excluded) : 0;

    LayerInk* ink = m_ink.find(layer);
    const qreal pixels = InkRibbon::kPixelTolerance * std::clamp(m_target.dpr, 1.0, 2.0);
    const qreal tolerance =
        std::max(pixels / (m_zoom * m_target.dpr), InkRibbon::kMinTolerance);
    bool stale = !ink || ink->revision != layer->revision() || ink->exclusion != exclusion;
    if (!stale && ink->tolerance > tolerance * InkRibbon::kMaxExcess) {
        // Slightly angular for now: not worth a hitch in the middle of a zoom.
        if (m_zoomSettled && !m_refined) {
            m_refined = stale = true;
        } else {
            m_needsFrame = true;
        }
    }
    if (stale) {
        LayerInk built = buildInk(*layer, excluded, tolerance);
        built.revision = layer->revision();
        built.exclusion = exclusion;
        built.tolerance = tolerance;
        const qint64 bytes = built.vertices ? built.vertices->size() : 0;
        ink = &m_ink.insert(layer, std::move(built), bytes);
    }

    const qreal margin = 2.0 / scene.zoom;
    const QRectF view = QRectF(scene.pan - sc.container.originDoc,
                               QSizeF(scene.viewportRect.size()) / scene.zoom)
                            .adjusted(-margin, -margin, margin, margin);
    for (const InkRun& run : std::as_const(ink->runs)) {
        if (!run.bounds.intersects(view)) {
            continue;
        }
        InkDraw* last = m_inkDraws.isEmpty() ? nullptr : &m_inkDraws.last();
        if (last && !run.translucent && !last->translucent
            && last->vertices == ink->vertices.get() && last->first + last->count == run.first) {
            last->count += run.count;
        } else {
            m_inkDraws.append({ink->vertices.get(), run.first, run.count, placement,
                               run.translucent});
        }
    }
}

void GpuCanvasRenderer::drawContainers(const CanvasScene& scene)
{
    if (scene.mode == CanvasScene::Mode::Empty) {
        if (m_emptyImage.isNull() || m_emptyViewport != scene.viewportRect
            || m_emptyImage.devicePixelRatio() != scene.devicePixelRatio) {
            m_emptyImage = QPixmap::fromImage(
                SceneBackground::emptySceneImage(scene, &m_emptyTarget));
            m_emptyViewport = scene.viewportRect;
        }
        const qreal dpr = m_target.dpr;
        addImage({m_emptyImage, QRectF(m_emptyTarget.topLeft() * dpr, m_emptyTarget.size() * dpr),
                  QRectF(0, 0, 1, 1)}, m_images);
        return;
    }

    m_paper.clear();
    m_lines.clear();
    SceneBackground::appendPaper(scene, m_paper);
    addPaper(m_paper);
    SceneBackground::appendPattern(scene, m_lines);
    for (const PatternLine& l : std::as_const(m_lines)) {
        const bool vertical = l.line.x1() == l.line.x2();
        m_rects.append({QRectF(l.line.p1(), l.line.p2())
                            .adjusted(vertical ? -0.5 : 0, vertical ? 0 : -0.5,
                                      vertical ? 0.5 : 0, vertical ? 0 : 0.5), l.color});
    }
    addSolids(m_rects);
    m_paperCount = int(m_instances.size());

    m_sceneImages.clear();
    SceneBackground::appendImages(scene, m_sceneImages);
    for (const SceneImage& image : std::as_const(m_sceneImages)) {
        addImage(image, m_images);
    }
    m_sceneImages.clear();

    // Ink. Pages one after the other; edgeless layer by layer across all
    // tiles, because strokes reach over tile edges.
    const qreal scale = scene.zoom * scene.devicePixelRatio;
    m_zoomSettled = scene.zoom == m_zoom;
    m_zoom = scene.zoom;
    // The projection only scales and moves
    const QVector2D perPixel(m_projection(0, 0), m_projection(1, 1));
    int maxLayers = 0;
    for (const SceneContainer& sc : scene.containers) {
        const QPointF origin = SceneBackground::originPx(scene, sc);
        Placement p;
        p.unit[0] = perPixel.x() * float(scale);
        p.unit[1] = perPixel.y() * float(scale);
        p.origin[0] = float(origin.x()) * perPixel.x() + m_projection(0, 3);
        p.origin[1] = float(origin.y()) * perPixel.y() + m_projection(1, 3);
        p.pixel[0] = perPixel.x();
        p.pixel[1] = perPixel.y();
        p.pixelsPerUnit = float(scale);
        p.padding = 0.0f;
        m_placements.append(p);
        if (sc.container.content) {
            maxLayers = std::max(maxLayers, int(sc.container.content->layerCount()));
        }
    }
    if (scene.mode == CanvasScene::Mode::Edgeless) {
        for (int layer = 0; layer < maxLayers; ++layer) {
            for (int i = 0; i < scene.containers.size(); ++i) {
                const SceneContainer& sc = scene.containers.at(i);
                if (sc.container.content && layer < sc.container.content->layerCount()) {
                    addInk(scene, sc, layer, layer == scene.edgeless.lassoLayer, i);
                }
            }
        }
    } else {
        for (int i = 0; i < scene.containers.size(); ++i) {
            const SceneContainer& sc = scene.containers.at(i);
            for (int layer = 0; sc.container.content && layer < sc.container.content->layerCount();
                 ++layer) {
                addInk(scene, sc, layer, layer == sc.lassoLayer, i);
            }
        }
    }

    m_rects.clear();
    SceneBackground::appendBorders(scene, m_rects);
    m_borderFirst = int(m_instances.size());
    addSolids(m_rects);
    m_borderCount = int(m_instances.size()) - m_borderFirst;
}

void GpuCanvasRenderer::drawOverlays(const OverlayList& overlays)
{
    // R3.5: only the lasso path, as the texture QPainter keeps of it.
    for (const OverlayItem& item : overlays) {
        if (item.kind != OverlayItem::Kind::Pixmap || !item.path || !item.pixmap) {
            continue;
        }
        const QPixmap& pixmap = *item.pixmap;
        addImage({pixmap, QRectF(item.point * m_target.dpr, QSizeF(pixmap.size())),
                  QRectF(0, 0, 1, 1)}, m_overlayImages);
    }
}

// ============================================================================
// Drawing
// ============================================================================

void GpuCanvasRenderer::endFrame()
{
    const QSize pixels = m_target.rt->pixelSize();

    // Covers everything, for the stencil clear
    const int fullRect = int(m_instances.size());
    m_instances.append(Instance{{0, 0, float(pixels.width()), float(pixels.height())}, {0, 0, 0, 0}});

    ensureDynamicBuffer(m_instanceBuffer, QRhiBuffer::VertexBuffer,
                        quint32(m_instances.size() * sizeof(Instance)));
    const quint32 stride = m_rhi->ubufAligned(sizeof(Placement));
    const quint32 placementBytes = stride * quint32(std::max<qsizetype>(1, m_placements.size()));
    if (!m_placementBuffer || m_placementBuffer->size() < placementBytes) {
        ensureDynamicBuffer(m_placementBuffer, QRhiBuffer::UniformBuffer, placementBytes);
        m_inkBindings.reset(m_rhi->newShaderResourceBindings());
        m_inkBindings->setBindings({Srb::uniformBufferWithDynamicOffset(
            0, Srb::VertexStage, m_placementBuffer.get(), sizeof(Placement))});
        m_inkBindings->create();
    }
    const bool ready = ensurePipelines();

    QRhiResourceUpdateBatch* batch = updates();
    if (!m_cornersUploaded) {
        static const float corners[] = {0, 0, 1, 0, 0, 1, 1, 1};
        batch->uploadStaticBuffer(m_corners.get(), corners);
        m_cornersUploaded = true;
    }
    batch->updateDynamicBuffer(m_uniforms.get(), 0, 64, m_projection.constData());
    batch->updateDynamicBuffer(m_instanceBuffer.get(), 0,
                               quint32(m_instances.size() * sizeof(Instance)),
                               m_instances.constData());
    for (int i = 0; i < m_placements.size(); ++i) {
        batch->updateDynamicBuffer(m_placementBuffer.get(), i * stride, sizeof(Placement),
                                   &m_placements.at(i));
    }

    QRhiCommandBuffer* cb = m_target.cb;
    cb->beginPass(m_target.rt, m_clearColor, {1.0f, 0}, batch);
    m_updates = nullptr;

    const QRhiGraphicsPipeline* bound = nullptr;
    const auto bind = [&](const std::unique_ptr<QRhiGraphicsPipeline>& pipeline) {
        if (bound != pipeline.get()) {
            cb->setGraphicsPipeline(pipeline.get());
            cb->setViewport({0, 0, float(pixels.width()), float(pixels.height())});
            bound = pipeline.get();
        }
    };
    const auto drawRects = [&](QRhiShaderResourceBindings* bindings, int first, int count) {
        const QRhiCommandBuffer::DynamicOffset offset(0, 0);
        cb->setShaderResources(bindings, 1, &offset);
        // The first instance goes in as a buffer offset: OpenGL ES has no
        // base-instance draws.
        const QRhiCommandBuffer::VertexInput inputs[] = {
            {m_corners.get(), 0},
            {m_instanceBuffer.get(), quint32(first * sizeof(Instance))}};
        cb->setVertexInput(0, 2, inputs);
        cb->draw(4, count);
    };
    const auto drawSolids = [&](int first, int count) {
        if (count > 0) {
            bind(m_pipelines.solid);
            drawRects(m_solidBindings.get(), first, count);
        }
    };
    const auto drawImages = [&](const QVector<ImageDraw>& images) {
        for (const ImageDraw& image : images) {
            bind(image.opaque ? m_pipelines.opaqueImage : m_pipelines.image);
            drawRects(image.bindings, image.instance, 1);
        }
    };

    if (ready) {
        if (m_flatCount > 0) {
            bind(m_pipelines.flat);
            drawRects(m_solidBindings.get(), 0, m_flatCount);
        }
        drawSolids(m_flatCount, m_paperCount - m_flatCount);
        drawImages(m_images);

        int stencilRef = 0;
        for (const InkDraw& draw : std::as_const(m_inkDraws)) {
            const auto drawInk = [&](const std::unique_ptr<QRhiGraphicsPipeline>& pipeline) {
                bind(pipeline);
                if (draw.translucent) {
                    cb->setStencilRef(quint32(stencilRef));
                }
                const QRhiCommandBuffer::DynamicOffset offset(0, quint32(draw.placement) * stride);
                cb->setShaderResources(m_inkBindings.get(), 1, &offset);
                const QRhiCommandBuffer::VertexInput input(draw.vertices, 0);
                cb->setVertexInput(0, 1, &input);
                cb->draw(draw.count, 1, draw.first);
            };
            if (!draw.translucent) {
                drawInk(m_pipelines.ink);
                continue;
            }
            // Each stroke marks its pixels with its own reference value, so it
            // blends once per pixel however often it crosses itself.
            if (++stencilRef > 255) {
                bind(m_pipelines.stencilClear);
                drawRects(m_solidBindings.get(), fullRect, 1);
                stencilRef = 1;
            }
            drawInk(m_pipelines.inkCore);
            drawInk(m_pipelines.inkEdge);
        }

        drawSolids(m_borderFirst, m_borderCount);
        drawImages(m_overlayImages);
    }
    cb->endPass();

    m_ink.trim(kInkBudget, [](LayerInk&) {});
    m_textures.trim(kImageBudget, [](Texture&) {});
    m_target = RenderTarget();
}
