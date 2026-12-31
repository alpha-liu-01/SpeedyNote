// ============================================================================
// GpuCanvasRenderer - Implementation
// ============================================================================

#include "GpuCanvasRenderer.h"

#include "InkRibbon.h"
#include "../CanvasWorkers.h"

#include <QElapsedTimer>
#include <QFile>
#include <QMatrix4x4>
#include <QVector2D>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

using Srb = QRhiShaderResourceBinding;

// As GpuCanvasRenderer::m_inkBudget
constexpr qint64 kImageBudget = 64ll << 20;
/// Paper templates: a page of 5 mm dots takes 0.4 MB.
constexpr qint64 kPatternBudget = 8ll << 20;

/// Ink in buffers, per frame: more of what jobs finished waits for the next one.
constexpr qint64 kUploadPerFrame = 2ll << 20;
/// The same for PDF images: half a tile. A Mali-T860 takes ~7 ms per MB.
constexpr qint64 kPdfUploadPerFrame = 512ll << 10;
/// And for objects in view while it stands still: more would hold up the pen.
constexpr qint64 kPicturesPerFrame = 2ll << 20;
/// New layers this small are meshed at once, as long as a frame has spent less
/// than this on them. A first stroke must not disappear when the pen lifts.
constexpr int kSmallLayer = InkMesh::kRunStrokes;
constexpr qint64 kMeshingPerFrameNs = 3'000'000;
/// After this many edits a layer is meshed as a whole again, in the background:
/// by then it is in many small pieces.
constexpr int kMaxEdits = 32;

/// Room for the settled part of a stroke being drawn, 160 KB: some 1,000 points.
/// It rarely has to move to a larger buffer.
constexpr int kLiveVertices = 8192;

/// Frames a texture for a translucent layer is kept without being used: such a
/// layer may come and go while pages scroll by.
constexpr quint64 kKeepApart = 120;

QShader loadShader(const char* name)
{
    QFile file(QStringLiteral(":/gpu/%1.qsb").arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
}

} // namespace

// ============================================================================
// Resources
// ============================================================================

namespace {
/// All there are, on the GUI thread like everything they do outside of jobs
std::vector<const GpuCanvasRenderer*>& allRenderers()
{
    static std::vector<const GpuCanvasRenderer*> all;
    return all;
}
} // namespace

GpuCanvasRenderer::GpuCanvasRenderer() { allRenderers().push_back(this); }

GpuCanvasRenderer::~GpuCanvasRenderer()
{
    stopJobs();
    auto& all = allRenderers();
    all.erase(std::remove(all.begin(), all.end(), this), all.end());
}

qint64 GpuCanvasRenderer::roomIn(qint64 limit, qint64 (GpuCanvasRenderer::*held)() const) const
{
    qint64 others = 0;
    for (const GpuCanvasRenderer* renderer : allRenderers()) {
        others += renderer != this ? (renderer->*held)() : 0;
    }
    return std::max(limit - others, limit / 2);
}

void GpuCanvasRenderer::releaseResources()
{
    stopJobs();
    m_pipelines = Pipelines();
    m_apart.clear();
    m_apartSize = QSize();
    m_apartStencil.reset();
    m_apartPass.reset();
    m_ink.clear();
    m_live = LiveInk();
    m_growingLine = LiveInk();
    m_liveTail.reset();
    m_lineTail.reset();
    m_uploads.clear();
    m_patterns.clear();
    m_textures.clear();
    m_pdf.clear();
    m_pictures.clear();
    m_retired.clear();
    m_solidBindings.reset();
    m_inkBindings.reset();
    m_imageLayout.reset();
    m_layoutTexture.reset();
    m_sampler.reset();
    m_uniforms.reset();
    m_placementBuffer.reset();
    m_instanceBuffer.reset();
    m_corners.reset();
    m_cornerIndices.reset();
    m_cornersFor = 0;
    m_failed = false;
    m_passFormat.clear();
    m_rhi = nullptr;
}

/// Every tab has a renderer, and only the one in front draws frames, which is when
/// caches are held to their budgets.
void GpuCanvasRenderer::trimToView()
{
    m_apart.clear();
    m_apartStencil.reset();
    m_apartSize = QSize();
    m_live = LiveInk();
    m_growingLine = LiveInk();
    m_uploads.clear();
    m_retired.clear();
    m_ink.trim(0, [](LayerInk&) {});
    m_patterns.trim(0, [](Pattern&) {});
    m_textures.trim(0, [](Texture&) {});
    m_labels.trim(0, [](QPixmap&) {});
    m_pictures.trim(0, [](Picture&) {});
    m_pdf.removeUnused([](qint64) { return true; });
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
        // Without them Qt reports no error: the ink just would not show
        m_floatInk = m_forceFloatInk || !m_rhi->isFeatureSupported(QRhi::HalfAttributes);
    }
    if (m_uniforms) {
        return;
    }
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

/// The corners 0..1 of so many rectangles, and two triangles for each.
void GpuCanvasRenderer::ensureCorners(int rects)
{
    rects = std::min(rects, kMostCorners);
    if (rects <= m_cornersFor) {
        return;
    }
    m_cornersFor = std::min(std::max({rects, 2 * m_cornersFor, 64}), kMostCorners);
    QVector<float> corners;
    QVector<quint16> indices;
    corners.reserve(8 * m_cornersFor);
    indices.reserve(6 * m_cornersFor);
    for (int i = 0; i < m_cornersFor; ++i) {
        for (const float c : {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f}) {
            corners.append(c);
        }
        for (const int k : {0, 1, 2, 2, 1, 3}) {
            indices.append(quint16(4 * i + k));
        }
    }
    m_corners.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                     quint32(corners.size() * sizeof(float))));
    m_corners->create();
    m_cornerIndices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer,
                                           quint32(indices.size() * sizeof(quint16))));
    m_cornerIndices->create();
    updates()->uploadStaticBuffer(m_corners.get(), corners.constData());
    updates()->uploadStaticBuffer(m_cornerIndices.get(), indices.constData());
}

/// Every instance four times, one for each corner. Those that belong together
/// follow each other within a corner, so number i always begins at 4 i.
void GpuCanvasRenderer::expandInstances()
{
    m_expanded.resize(4 * m_instances.size());
    const Instance* from = m_instances.constData();
    Instance* to = m_expanded.data();
    for (qsizetype i = 0; i < m_instances.size(); ++i) {
        std::fill_n(to + 4 * i, 4, from[i]);
    }
    const auto pair = [&](int i) {
        for (int corner = 0; corner < 4; ++corner) {
            std::copy_n(from + i, 2, to + 4 * i + 2 * corner);
        }
    };
    for (const Step& step : std::as_const(m_steps)) {
        for (int i = 0; step.kind == Step::Kind::Shapes && i < step.count; i += 2) {
            pair(step.first + i);
        }
    }
    for (const ImageDraw& image : std::as_const(m_images)) {
        if (image.kind == ImageDraw::Kind::Turned) {
            pair(image.instance);
        }
    }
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
    const bool apart = m_apartPass && !m_pipelines.apart.opaque;
    if ((m_pipelines.solid && !apart) || m_failed) {
        return !m_failed;
    }

    QRhiVertexInputLayout rects;
    rects.setBindings({{2 * sizeof(float)}, {sizeof(Instance)}});
    rects.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0},
                         {1, 1, QRhiVertexInputAttribute::Float4, offsetof(Instance, rect)},
                         {1, 2, QRhiVertexInputAttribute::Float4, offsetof(Instance, color)}});
    QRhiVertexInputLayout turned;  // an image or a shape is two instances
    turned.setBindings({{2 * sizeof(float)}, {2 * sizeof(Instance)}});
    turned.setAttributes(
        {{0, 0, QRhiVertexInputAttribute::Float2, 0},
         {1, 1, QRhiVertexInputAttribute::Float4, offsetof(Instance, rect)},
         {1, 2, QRhiVertexInputAttribute::Float4, offsetof(Instance, color)},
         {1, 3, QRhiVertexInputAttribute::Float4, sizeof(Instance) + offsetof(Instance, rect)},
         {1, 4, QRhiVertexInputAttribute::Float4, sizeof(Instance) + offsetof(Instance, color)}});
    QRhiVertexInputLayout ink;
    ink.setBindings({{inkSize(1)}});
    if (m_floatInk) {
        ink.setAttributes(
            {{0, 0, QRhiVertexInputAttribute::Float2, offsetof(FloatInkVertex, centre)},
             {0, 1, QRhiVertexInputAttribute::Float4, offsetof(FloatInkVertex, shape)},
             {0, 2, QRhiVertexInputAttribute::UNormByte4, offsetof(FloatInkVertex, color)}});
    } else {
        ink.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, offsetof(InkVertex, centre)},
                           {0, 1, QRhiVertexInputAttribute::Half4, offsetof(InkVertex, shape)},
                           {0, 2, QRhiVertexInputAttribute::UNormByte4, offsetof(InkVertex, color)}});
    }

    enum class Blend { Over, Off };
    enum class Stencil { Off, OncePerStroke, Clear };
    int samples = m_passSamples;
    QRhiGraphicsPipeline::Flags flags;
    const auto make = [&](const char* vertex, const char* fragment,
                          const QRhiVertexInputLayout& layout, QRhiShaderResourceBindings* bindings,
                          Stencil stencil, Blend mode = Blend::Over) {
        std::unique_ptr<QRhiGraphicsPipeline> p(m_rhi->newGraphicsPipeline());
        p->setShaderStages({{QRhiShaderStage::Vertex, loadShader(vertex)},
                            {QRhiShaderStage::Fragment, loadShader(fragment)}});
        p->setVertexInputLayout(layout);
        p->setTopology(&layout == &ink ? QRhiGraphicsPipeline::TriangleStrip
                                       : QRhiGraphicsPipeline::Triangles);
        p->setFlags(flags);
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
                p->setFlags(flags | QRhiGraphicsPipeline::UsesStencilRef);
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
        p->setSampleCount(samples);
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
    const auto makeInk = [&](const char* vertex) {
        InkPipelines p;
        p.stencilClear = make("solid.vert", "solid.frag", rects, solidSrb, Stencil::Clear);
        flags = QRhiGraphicsPipeline::UsesScissor;
        p.opaque = make(vertex, "ink.frag", ink, inkSrb, Stencil::Off);
        p.core = make(vertex, "inkcore.frag", ink, inkSrb, Stencil::OncePerStroke);
        p.edge = make(vertex, "ink.frag", ink, inkSrb, Stencil::OncePerStroke);
        flags = {};
        return p;
    };
    if (apart) {
        pass = m_apartPass.get();
        samples = 1;
        m_pipelines.apart = makeInk("ink.vert");
        pass = m_target.rt->renderPassDescriptor();
        samples = m_passSamples;
    }
    if (m_pipelines.solid) {
        return !m_failed;
    }
    m_pipelines.flat = make("flat.vert", "flat.frag", rects, solidSrb, Stencil::Off, Blend::Off);
    m_pipelines.solid = make("solid.vert", "solid.frag", rects, solidSrb, Stencil::Off);
    m_pipelines.image = make("image.vert", "image.frag", rects, m_imageLayout.get(), Stencil::Off);
    m_pipelines.opaqueImage =
        make("image.vert", "image.frag", rects, m_imageLayout.get(), Stencil::Off, Blend::Off);
    m_pipelines.turnedImage =
        make("picture.vert", "picture.frag", turned, m_imageLayout.get(), Stencil::Off);
    m_pipelines.layer = make("layer.vert", "layer.frag", rects, m_imageLayout.get(), Stencil::Off);
    m_pipelines.shape = make("shape.vert", "shape.frag", turned, solidSrb, Stencil::Off);
    m_pipelines.ink = makeInk("ink.vert");
    m_pipelines.turnedInk = makeInk("inkturned.vert");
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
    m_uploads.clear();  // the last frame was submitted
    m_retired.clear();
    m_clearColor = scene.backgroundColor;
    m_instances.clear();
    m_picturesAheadOf = nullptr;
    m_flatCount = 0;
    m_steps.clear();
    m_images.clear();
    m_placements.clear();
    m_containerPx.clear();
    m_inkDraws.clear();
    for (ApartLayer& layer : m_apart) {
        layer.draws.clear();
    }
    m_refined = m_needsFrame = false;
    ++m_frame;
    m_uploaded = m_liveUploaded = m_meshingNs = m_pdfUploaded = m_picturesUploaded = 0;
    m_uploadRoom = kPdfUploadPerFrame;
    m_pictureRoom = kPicturesPerFrame;
    m_picturesWaited = m_picturesWait;
    m_picturesWait = false;
    m_pendingLayers = 0;
    ensureResources();
    m_ink.nextFrame();
    m_patterns.nextFrame();
    m_textures.nextFrame();
    m_labels.nextFrame();
    m_pdf.nextFrame();
    m_pictures.nextFrame();
    const QSize pixels = viewPixels();
    m_projection = m_rhi->clipSpaceCorrMatrix();
    m_projection.ortho(0, pixels.width(), pixels.height(), 0, -1, 1);
    if (m_target.inPass && m_target.clearedTo != m_clearColor.rgb()) {
        m_instances.append(Instance{{0, 0, float(pixels.width()), float(pixels.height())},
                                    {m_clearColor.redF(), m_clearColor.greenF(),
                                     m_clearColor.blueF(), 1.0f}});
        m_flatCount = 1;
    }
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

void GpuCanvasRenderer::addStep(Step::Kind kind, int first, int count)
{
    if (count <= 0) {
        return;
    }
    if (!m_steps.isEmpty() && m_steps.last().kind == kind
        && m_steps.last().first + m_steps.last().count == first) {
        m_steps.last().count += count;
    } else {
        m_steps.append({kind, first, count});
    }
}

/// Draws what is in m_rects, and empties it.
void GpuCanvasRenderer::addSolidStep()
{
    addStep(Step::Kind::Solids, int(m_instances.size()), int(m_rects.size()));
    addSolids(m_rects);
    m_rects.clear();
}

void GpuCanvasRenderer::addImage(const SceneImage& image, QVector<ImageDraw>& out)
{
    const QSize size = image.pixmap.size();
    if (size.isEmpty()) {
        return;
    }
    Texture* entry = m_textures.find(image.pixmap.cacheKey());
    if (!entry) {
        entry = &m_textures.insert(image.pixmap.cacheKey(), newTexture(size),
                                   4ll * size.width() * size.height());
        uploadRows(*entry, image.pixmap.toImage(), size.height());
    }
    drawImage(*entry, image, out);
}

/// Pixmaps are BGRA in memory; most GPUs take that as it is.
bool GpuCanvasRenderer::usesBgra() const
{
    return QSysInfo::ByteOrder == QSysInfo::LittleEndian
        && m_rhi->isTextureFormatSupported(QRhiTexture::BGRA8);
}

GpuCanvasRenderer::Texture GpuCanvasRenderer::newTexture(const QSize& size)
{
    Texture texture;
    texture.texture.reset(m_rhi->newTexture(
        usesBgra() ? QRhiTexture::BGRA8 : QRhiTexture::RGBA8, size));
    texture.texture->create();
    texture.bindings.reset(m_rhi->newShaderResourceBindings());
    texture.bindings->setBindings(
        {projectionBinding(),
         Srb::sampledTexture(1, Srb::FragmentStage, texture.texture.get(),
                             m_sampler.get())});
    texture.bindings->create();
    return texture;
}

/// The next @p rows of @p pixels, which are shared if the GPU takes them as they
/// are.
void GpuCanvasRenderer::uploadRows(Texture& texture, QImage pixels, int rows)
{
    QRhiTextureSubresourceUploadDescription part;
    part.setDestinationTopLeft(QPoint(0, texture.rows));
    if (!usesBgra() && rows < pixels.height()
        && pixels.format() != QImage::Format_RGBA8888_Premultiplied) {
        pixels = pixels.copy(0, texture.rows, pixels.width(), rows);  // converts only these
    } else {
        part.setSourceTopLeft(QPoint(0, texture.rows));
        part.setSourceSize(QSize(pixels.width(), rows));
    }
    if (!usesBgra()) {
        pixels = std::move(pixels).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    } else if (pixels.format() != QImage::Format_RGB32) {
        pixels = std::move(pixels).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }
    part.setImage(pixels);
    updates()->uploadTexture(texture.texture.get(), QRhiTextureUploadEntry(0, 0, part));
    texture.rows += rows;
}

void GpuCanvasRenderer::drawImage(const Texture& texture, const SceneImage& image,
                                  QVector<ImageDraw>& out)
{
    const QRectF& t = image.target;
    const QRectF& s = image.source;
    out.append({image.pixmap.hasAlphaChannel() ? ImageDraw::Kind::Plain : ImageDraw::Kind::Opaque,
                texture.bindings.get(), int(m_instances.size())});
    m_instances.append(Instance{
        {float(t.left()), float(t.top()), float(t.right()), float(t.bottom())},
        {float(s.left()), float(s.top()), float(s.right()), float(s.bottom())}});
}

// ----- PDF images -----

qint64 GpuCanvasRenderer::pdfPiece() { return kPdfUploadPerFrame; }

/// Uploads @p pixmap, or with @p inPieces as much of it as this frame has room
/// for. True once it can be drawn.
bool GpuCanvasRenderer::preparePdfImage(const QPixmap& pixmap, bool inPieces)
{
    const QSize size = pixmap.size();
    const qint64 rowBytes = 4ll * size.width();
    Texture* texture = m_pdf.find(pixmap.cacheKey());
    int rows = size.height() - (texture ? texture->rows : 0);
    if (rows <= 0) {
        return true;
    }
    if (inPieces && m_uploadRoom < rowBytes) {
        m_needsFrame = true;
        return false;
    }
    if (!texture) {
        const qint64 bytes = rowBytes * size.height();
        texture = &m_pdf.insert(pixmap.cacheKey(), newTexture(size), bytes);
        m_uploadRoom -= bytes / 4;  // about what making it costs, next to filling it
    }
    const int room = int(std::max<qint64>(0, m_uploadRoom) / rowBytes);
    const bool all = !inPieces || rows <= room;
    if (!all) {
        m_needsFrame = true;
        rows = room;
    }
    if (rows > 0) {
        uploadRows(*texture, pixmap.toImage(), rows);
        m_pdfUploaded += rows * rowBytes;
        m_uploadRoom -= rows * rowBytes;
    }
    return all;
}

/// Uploads the PDF images that @p scene shows. While the view moves, some may
/// have to wait: then returns a scene that does without them, as if they were
/// still being rendered.
const CanvasScene& GpuCanvasRenderer::preparePdf(const CanvasScene& scene)
{
    const bool inPieces = m_moving && m_wake;
    bool changed = false;
    for (int i = 0; i < scene.containers.size(); ++i) {
        const SceneContainer& sc = scene.containers.at(i);
        if (!sc.hasPdfPlan) {
            continue;
        }
        const auto shownPlan = [&]() -> PdfTileCache::DrawPlan& {
            if (!changed) {
                m_shown = scene;
                changed = true;
            }
            return m_shown.containers[i].pdfPlan;
        };
        const PdfTileCache::DrawPlan& plan = sc.pdfPlan;
        const bool showsBase = !plan.base.isNull()
            && (plan.baseIsFinal || plan.exact.isEmpty() || !plan.missing.isEmpty());
        if (showsBase && !preparePdfImage(plan.base, inPieces)) {
            shownPlan().base = QPixmap();
            ++m_pendingLayers;
        }
        // Tiles, sharp or standing in for those, can wait if the page's image is
        // there to show instead
        const Texture* base = plan.base.isNull() ? nullptr : m_pdf.find(plan.base.cacheKey());
        const bool canWait = inPieces && base && base->rows == plan.base.height();
        for (const auto& tile : plan.placeholders) {
            if (!preparePdfImage(tile.second, canWait)) {
                shownPlan().placeholders.removeIf([&](const auto& t) {
                    return t.second.cacheKey() == tile.second.cacheKey();
                });
            }
        }
        for (const auto& tile : plan.exact) {
            if (!preparePdfImage(tile.second, canWait)) {
                PdfTileCache::DrawPlan& shown = shownPlan();
                shown.exact.removeIf([&](const auto& t) { return t.first == tile.first; });
                shown.missing.append(tile.first);
            }
        }
    }
    return changed ? m_shown : scene;
}

/// A canvas from far away, or tiles that are being read. Each picture ends where the next one begins, on whole pixels.
void GpuCanvasRenderer::addMap(const CanvasScene& scene)
{
    const qreal scale = scene.zoom * scene.devicePixelRatio;
    const auto toPixels = [&](const QPointF& p) { return QPointF(((p - scene.pan) * scale).toPoint()); };
    for (const MapScene::Piece& piece : scene.map.pieces) {
        const auto draw = [&](const MapScene::Piece& p) {
            const Texture* texture = m_pdf.find(p.picture.cacheKey());
            const bool ready = texture && texture->rows >= p.picture.height();
            if (ready) {
                drawImage(*texture, {p.picture, QRectF(toPixels(p.area.topLeft()), toPixels(p.area.bottomRight())), p.part}, m_images);
            }
            return ready;
        };
        preparePdfImage(piece.picture, m_moving && m_wake);  // the rest comes with the next frame
        if (draw(piece)) {
            continue;
        }
        bool hole = m_afterTiles || scene.mode == CanvasScene::Mode::Edgeless;
        for (const MapScene::Piece& other : piece.instead) {
            hole |= !draw(other);
        }
        // Rather a longer frame than one without what the last one had. Where that had
        // nothing, it can wait.
        if (hole) {
            preparePdfImage(piece.picture, false);
            draw(piece);
        }
    }
}

/// What a pan may show next, with what this frame has left.
void GpuCanvasRenderer::preparePdfAhead(const CanvasScene& scene)
{
    if (!m_wake) {
        return;
    }
    for (const QPixmap& pixmap : scene.upcomingPdf) {
        preparePdfImage(pixmap, true);  // or keeps it, if it is there
    }
}

// ----- Paper templates -----

/// In their order, page by page. What can be a rectangle is one, and those that
/// follow each other are a single draw call, also across pages.
void GpuCanvasRenderer::addTemplates(const CanvasScene& scene)
{
    // m_rects has the edges of the paper to begin with
    using Kind = PageBackground::Item::Kind;
    for (int i = 0; i < scene.containers.size(); ++i) {
        const SceneContainer& sc = scene.containers.at(i);
        const auto background = SceneBackground::templateOf(scene, sc);
        if (!background) {
            continue;
        }
        const Pattern* pattern = nullptr;
        for (int k = 0; k < background->items().size(); ++k) {
            const PageBackground::Item& item = background->items().at(k);
            if (SceneBackground::isSolid(item)) {
                SceneBackground::appendSolids(scene, sc, item, m_rects);
                continue;
            }
            addSolidStep();
            if (SceneBackground::isPainted(item)) {
                addPainted(scene, i, background, k);
                continue;
            }
            if (item.kind == Kind::Image) {
                m_sceneImages.clear();
                SceneBackground::appendPictures(scene, sc, item, m_sceneImages);
                const int first = int(m_images.size());
                for (const SceneImage& image : std::as_const(m_sceneImages)) {
                    addImage(image, m_images);
                }
                addStep(Step::Kind::Images, first, int(m_images.size()) - first);
                continue;
            }
            if (!pattern) {
                pattern = m_patterns.find(background->id());
            }
            if (!pattern) {
                Pattern made;
                made.made = PatternMesh::of(*background);
                made.vertices = uploadVertices(made.made.mesh.vertices);
                const qint64 bytes = made.vertices ? made.vertices->size() : 0;
                made.made.mesh.vertices = {};
                pattern = &m_patterns.insert(background->id(), std::move(made), bytes);
            }
            const int first = int(m_inkDraws.size());
            addPattern(scene, i, *pattern, k);
            addStep(Step::Kind::Ink, first, int(m_inkDraws.size()) - first);
        }
    }
    addSolidStep();
}

void GpuCanvasRenderer::addPattern(const CanvasScene& scene, int container, const Pattern& pattern,
                                   int item)
{
    const PatternMesh::Part& part = pattern.made.parts.at(item);
    int placement = container;
    if (part.hairline) {
        // Widths in logical pixels, positions as ever
        Placement p = m_placements.at(container);
        p.pixelsPerUnit = float(scene.devicePixelRatio);
        placement = int(m_placements.size());
        m_placements.append(p);
    }
    const QRect clip =
        m_containerPx.at(container) & QRect(QPoint(0, 0), viewPixels());
    const QRectF view = SceneBackground::visiblePart(scene, scene.containers.at(container));
    for (int r = part.firstRun; r < part.firstRun + part.runs; ++r) {
        const InkMesh::Run& run = pattern.made.mesh.runs.at(r);
        if (clip.isEmpty() || !run.bounds.intersects(view)) {
            continue;
        }
        InkDraw* last = m_inkDraws.isEmpty() ? nullptr : &m_inkDraws.last();
        if (last && !run.translucent && !last->translucent && last->placement == placement
            && last->vertices == pattern.vertices.get()
            && last->first + last->count == run.first && r > part.firstRun) {
            last->count += run.count;
        } else {
            m_inkDraws.append({pattern.vertices.get(), run.first, run.count, placement,
                                   run.translucent, clip});
        }
    }
}

// ----- Ink -----

/// @p vertices into @p buffer, from vertex @p at on.
void GpuCanvasRenderer::writeInk(QRhiBuffer* buffer, qsizetype at, const InkVertex* vertices,
                                 qsizetype count)
{
    const void* data = vertices;
    QVector<FloatInkVertex> converted;
    if (m_floatInk) {
        converted.resize(count);
        for (qsizetype i = 0; i < count; ++i) {
            const InkVertex& from = vertices[i];
            FloatInkVertex& to = converted[i];
            std::copy_n(from.centre, 2, to.centre);
            qFloatFromFloat16(to.shape, from.shape, 4);
            std::copy_n(from.color, 4, to.color);
        }
        data = converted.constData();
    }
    if (buffer->type() == QRhiBuffer::Dynamic) {
        updates()->updateDynamicBuffer(buffer, inkSize(at), inkSize(count), data);
    } else {
        updates()->uploadStaticBuffer(buffer, inkSize(at), inkSize(count), data);
    }
}

std::shared_ptr<QRhiBuffer> GpuCanvasRenderer::uploadVertices(const QVector<InkVertex>& vertices)
{
    if (vertices.isEmpty()) {
        return nullptr;
    }
    std::shared_ptr<QRhiBuffer> buffer(
        m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                         inkSize(vertices.size())));
    buffer->create();
    writeInk(buffer.get(), 0, vertices.constData(), vertices.size());
    m_uploads.append(buffer);
    return buffer;
}

GpuCanvasRenderer::LayerInk GpuCanvasRenderer::uploadInk(const InkJob& job)
{
    const InkMesh& mesh = job.result->mesh;
    const std::shared_ptr<QRhiBuffer> buffer = uploadVertices(mesh.vertices);
    LayerInk ink;
    ink.revision = job.revision;
    ink.exclusion = job.exclusion;
    ink.tolerance = job.tolerance;
    ink.strokes = job.strokes;
    ink.darkened = job.darkened;
    ink.bytes = buffer ? buffer->size() : 0;
    ink.runs.reserve(mesh.runs.size());
    for (const InkMesh::Run& run : mesh.runs) {
        ink.runs.append(InkRun{run, buffer});
    }
    return ink;
}

/// Makes @p ink show @p strokes, meshing only what it does not have yet.
void GpuCanvasRenderer::updateInk(LayerInk& ink, QVector<VectorStroke> strokes, qreal tolerance)
{
    const QVector<int> kept = InkMesh::keptRuns(ink.runs, ink.strokes, strokes);
    if (std::all_of(kept.cbegin(), kept.cend(), [](int run) { return run < 0; })) {
        ink.tolerance = tolerance;  // nothing coarser is left
    }
    tolerance = std::min(tolerance, ink.tolerance);
    InkMesh added;
    QVector<InkRun> runs;
    QVector<int> fresh;  // which of runs are in added
    const auto mesh = [&](int begin, int end) {
        const qsizetype before = added.runs.size();
        added.append(strokes, begin, end, tolerance, ink.darkened);
        for (qsizetype i = before; i < added.runs.size(); ++i) {
            fresh.append(int(runs.size()));
            runs.append(InkRun{added.runs.at(i), nullptr});
        }
        m_strokesMeshed += end - begin;
    };
    int pending = 0;  // first stroke not covered yet
    for (int i = 0; i < strokes.size();) {
        if (kept.at(i) < 0) {
            ++i;
            continue;
        }
        if (pending < i) {
            mesh(pending, i);
        }
        InkRun run = ink.runs.at(kept.at(i));
        run.stroke = i;
        runs.append(run);
        i += run.strokes;
        pending = i;
    }
    if (pending < strokes.size()) {
        mesh(pending, int(strokes.size()));
    }
    if (const std::shared_ptr<QRhiBuffer> buffer = uploadVertices(added.vertices)) {
        for (const int i : std::as_const(fresh)) {
            runs[i].vertices = buffer;
        }
    }
    ink.runs = std::move(runs);
    // A buffer lives as long as one of its runs
    QSet<const QRhiBuffer*> buffers;
    ink.bytes = 0;
    for (const InkRun& run : std::as_const(ink.runs)) {
        if (run.vertices && !buffers.contains(run.vertices.get())) {
            buffers.insert(run.vertices.get());
            ink.bytes += run.vertices->size();
        }
    }
    ink.strokes = std::move(strokes);
    ++ink.edits;
}

GpuCanvasRenderer::LayerInk* GpuCanvasRenderer::storeInk(const VectorLayer& layer, LayerInk ink)
{
    const qint64 bytes = ink.bytes;
    return &m_ink.insert(layer.instance(), std::move(ink), bytes);
}

void GpuCanvasRenderer::startJob(const VectorLayer& layer, const QSet<QString>* excluded,
                                 qreal tolerance, bool darkened)
{
    startJob(layer.instance(), layer.revision(), excluded ? m_exclusion : 0,
             InkMesh::strokesOf(layer, excluded), tolerance, darkened);
}

void GpuCanvasRenderer::startJob(quint64 key, quint64 revision, size_t exclusion,
                                 QVector<VectorStroke> strokes, qreal tolerance, bool darkened)
{
    InkJob job;
    job.revision = revision;
    job.exclusion = exclusion;
    job.tolerance = tolerance;
    job.strokes = std::move(strokes);
    job.darkened = darkened;
    job.frame = m_frame;
    job.result = std::make_shared<InkJob::Result>();
    const auto work = [strokes = job.strokes, tolerance, darkened, result = job.result, wake = m_wake] {
        result->mesh.append(strokes, 0, int(strokes.size()), tolerance, darkened);
        result->done = true;
        if (wake) {
            wake();
        }
    };
    if (m_wake) {
        job.future = QtConcurrent::run(&canvasWorkers(), work);
    } else {
        work();
    }
    m_jobs.insert(key, std::move(job));
}

void GpuCanvasRenderer::stopJobs()
{
    for (InkJob& job : m_jobs) {
        job.future.cancel();  // if it has not started
    }
    for (InkJob& job : m_jobs) {
        job.future.waitForFinished();
    }
    m_jobs.clear();
    for (RunningPictures& running : m_pictureJobs) {
        running.future.cancel();
    }
    for (RunningPictures& running : m_pictureJobs) {
        running.future.waitForFinished();
    }
    m_pictureJobs.clear();
}

/// How exact ink has to be that is drawn at so many pixels per unit.
qreal GpuCanvasRenderer::inkTolerance(qreal pixelsPerUnit) const
{
    const qreal pixels = InkRibbon::kPixelTolerance * std::clamp(m_target.dpr, 1.0, 2.0);
    return std::max(pixels / pixelsPerUnit, InkRibbon::kMinTolerance);
}

/// The layer's ink, up to date, or null if there is none to draw yet.
GpuCanvasRenderer::LayerInk* GpuCanvasRenderer::inkOf(const VectorLayer& layer,
                                                      const QSet<QString>* excluded, bool inView,
                                                      bool darkened)
{
    const size_t exclusion = excluded ? m_exclusion : 0;
    const qreal tolerance = inkTolerance(m_zoom * m_target.dpr);

    LayerInk* ink = m_ink.find(layer.instance());
    if (ink && ink->darkened != darkened) {
        m_ink.remove(layer.instance());  // as if it had just been opened
        ink = nullptr;
    }
    if (const auto job = m_jobs.find(layer.instance()); job != m_jobs.end() && job->darkened != darkened) {
        job->future.cancel();
        m_jobs.erase(job);  // what it works with is its own
    }
    if (const auto job = m_jobs.find(layer.instance()); job != m_jobs.end()) {
        job->frame = m_frame;
        // Edited while its first mesh is still in the making: wait for that,
        // or the edit would not show.
        const bool edited = job->revision != layer.revision() || job->exclusion != exclusion;
        const bool wait = !ink && edited && inView;
        const bool room = m_uploaded == 0
            || m_uploaded + qint64(inkSize(job->result->done ? job->result->mesh.vertices.size()
                                                             : 0)) <= kUploadPerFrame;
        if (wait || (job->result->done && room)) {
            job->future.waitForFinished();
            ink = storeInk(layer, uploadInk(*job));
            m_uploaded += ink->bytes;
            m_jobs.erase(job);
        } else {
            m_needsFrame |= job->result->done;
            if (!ink) {
                return nullptr;
            }
        }
    }
    const bool working = m_jobs.contains(layer.instance());

    if (!ink) {
        const bool atOnce = !m_wake || (inView && layer.strokeCount() <= kSmallLayer
                                        && m_meshingNs < kMeshingPerFrameNs);
        if (!atOnce) {
            startJob(layer, excluded, tolerance, darkened);
            return nullptr;
        }
        QElapsedTimer timer;
        timer.start();
        LayerInk made;
        made.darkened = darkened;
        updateInk(made, InkMesh::strokesOf(layer, excluded), tolerance);
        made.edits = 0;
        made.revision = layer.revision();
        made.exclusion = exclusion;
        m_meshingNs += timer.nsecsElapsed();
        return storeInk(layer, std::move(made));
    }

    if (!inView) {
        return ink;  // brought up to date when it comes into view
    }
    if (ink->revision != layer.revision() || ink->exclusion != exclusion) {
        updateInk(*ink, InkMesh::strokesOf(layer, excluded), tolerance);
        ink->revision = layer.revision();
        ink->exclusion = exclusion;
        m_ink.resize(layer.instance(), ink->bytes);
    }

    // Angular after zooming in, or in pieces after many edits: mesh it anew.
    // The old mesh is drawn until then.
    const bool coarse = ink->tolerance > tolerance * InkRibbon::kMaxExcess;
    if (working || (!coarse && ink->edits < kMaxEdits)) {
        return ink;
    }
    if (coarse && !m_zoomSettled) {
        m_needsFrame = true;  // it may have settled by the next frame
    } else if (m_wake) {
        startJob(layer, excluded, tolerance, darkened);
    } else if (m_refined) {
        m_needsFrame = true;  // one per frame
    } else {
        m_refined = true;
        startJob(layer, excluded, tolerance, darkened);
        ink = storeInk(layer, uploadInk(*m_jobs.constFind(layer.instance())));
        m_jobs.remove(layer.instance());
    }
    return ink;
}

/// Meshes what a pan may show next, while there is little else to do and the
/// budget has room: what is on screen comes first.
void GpuCanvasRenderer::prepareInk(const CanvasScene& scene)
{
    if (!m_wake || !m_zoomSettled) {
        return;
    }
    // Finding an entry keeps it; what is neither in view nor near makes room, or
    // a full cache would leave none for new layers.
    for (const Page* page : scene.upcoming) {
        for (int i = 0; i < page->layerCount(); ++i) {
            m_ink.find(page->layer(i)->instance());
        }
    }
    const qint64 budget = roomIn(m_inkBudget, &GpuCanvasRenderer::inkBytes) * 3 / 4;
    m_ink.trim(budget, [](LayerInk&) {});
    const auto busy = [this] {
        return std::count_if(m_jobs.cbegin(), m_jobs.cend(),
                             [](const InkJob& job) { return !job.result->done; });
    };
    for (const Page* page : scene.upcoming) {
        const bool darkened = PaperLook::of(*page, scene.darkMode).turned;
        for (int i = 0; i < page->layerCount(); ++i) {
            const VectorLayer* layer = page->layer(i);
            if (!scene.shows(*layer) || layer->isEmpty()) {
                continue;
            }
            if (!m_ink.find(layer->instance()) && !m_jobs.contains(layer->instance())
                && (busy() >= canvasWorkers().maxThreadCount() || m_ink.bytes() > budget)) {
                continue;  // one after it may be done
            }
            inkOf(*layer, nullptr, false, darkened);
        }
    }
}

/// The texture for the @p index-th layer to be blended in, or null if there is
/// no memory for it.
GpuCanvasRenderer::ApartLayer* GpuCanvasRenderer::apartLayer(int index)
{
    const QSize size = viewPixels();
    if (m_apartSize != size) {
        m_apart.clear();
        m_apartSize = size;
        m_apartStencil.reset(m_rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, size));
        if (!m_apartStencil->create()) {
            m_apartSize = QSize();
            return nullptr;
        }
    }
    if (index == int(m_apart.size())) {
        ApartLayer layer;
        layer.texture.reset(m_rhi->newTexture(QRhiTexture::RGBA8, size, 1,
                                              QRhiTexture::RenderTarget));
        if (!layer.texture->create()) {
            return nullptr;
        }
        QRhiTextureRenderTargetDescription description{QRhiColorAttachment(layer.texture.get())};
        description.setDepthStencilBuffer(m_apartStencil.get());
        layer.target.reset(m_rhi->newTextureRenderTarget(description));
        if (!m_apartPass) {
            m_apartPass.reset(layer.target->newCompatibleRenderPassDescriptor());
        }
        layer.target->setRenderPassDescriptor(m_apartPass.get());
        layer.bindings.reset(m_rhi->newShaderResourceBindings());
        layer.bindings->setBindings(
            {projectionBinding(),
             Srb::sampledTexture(1, Srb::FragmentStage, layer.texture.get(), m_sampler.get())});
        if (!layer.target->create() || !layer.bindings->create()) {
            return nullptr;
        }
        m_apart.push_back(std::move(layer));
    }
    ApartLayer& layer = m_apart.at(size_t(index));
    layer.frame = m_frame;
    return &layer;
}

/// One layer's ink of containers [@p begin, @p end), as a whole if it is
/// translucent: then into texture number @p apart, which is counted up.
void GpuCanvasRenderer::addLayer(const CanvasScene& scene, int layerIndex, int begin, int end,
                                 int& apart)
{
    // The tiles of an edgeless canvas share their layers' settings
    qreal opacity = -1.0;
    for (int i = begin; i < end && opacity < 0.0; ++i) {
        const Page* page = scene.containers.at(i).container.content;
        const VectorLayer* layer = page ? page->layer(layerIndex) : nullptr;
        if (layer && scene.shows(*layer) && !layer->isEmpty()) {
            opacity = std::clamp(layer->opacity, 0.0, 1.0);
        }
    }
    if (opacity <= 0.0) {
        return;
    }
    ApartLayer* whole = opacity < 1.0 ? apartLayer(apart) : nullptr;
    const int first = int(m_inkDraws.size());
    QRect touched;
    for (int i = begin; i < end; ++i) {
        touched |= addInk(scene, i, layerIndex, whole ? whole->draws : m_inkDraws);
    }
    if (!whole || touched.isEmpty()) {
        addStep(Step::Kind::Ink, first, int(m_inkDraws.size()) - first);
        return;
    }
    m_inkDraws.append({nullptr, quint32(m_instances.size()), 1, apart, false, QRect()});
    addStep(Step::Kind::Ink, first, 1);
    ++apart;
    m_instances.append(Instance{
        {float(touched.left()), float(touched.top()), float(touched.right() + 1),
         float(touched.bottom() + 1)},
        {1.0f / float(m_apartSize.width()), 1.0f / float(m_apartSize.height()), float(opacity),
         m_rhi->isYUpInFramebuffer() ? 1.0f : 0.0f}});
}

/// Records one layer of one container in @p out. Returns the pixels it may
/// touch.
QRect GpuCanvasRenderer::addInk(const CanvasScene& scene, int container, int layerIndex,
                                QVector<InkDraw>& out)
{
    const SceneContainer& sc = scene.containers.at(container);
    const bool paged = scene.mode == CanvasScene::Mode::Paged;
    const VectorLayer* layer =
        sc.container.content ? sc.container.content->layer(layerIndex) : nullptr;
    if (!layer || !scene.shows(*layer) || layer->isEmpty()) {
        return QRect();
    }
    const bool lasso = layerIndex == (paged ? sc.lassoLayer : scene.edgeless.lassoLayer);
    const QSet<QString>* excluded =
        lasso && !scene.lassoExcludedIds.isEmpty() ? &scene.lassoExcludedIds : nullptr;
    const LayerInk* ink = inkOf(*layer, excluded, true, sc.look.turned);
    if (!ink) {
        // Tiles beyond the edge are only there for strokes that reach in
        if (paged || sc.drawBackground) {
            ++m_pendingLayers;
        }
        return QRect();
    }

    // A page ends the ink on it. Tiles don't, or a thick stroke along an edge
    // would be cut; but a translucent stroke that crosses an edge is in both
    // tiles, with the piece across it twice, and must not be blended twice.
    const QRect whole(QPoint(0, 0), viewPixels());
    const QRect own = m_containerPx.at(container);
    const QSizeF tile = sc.container.content->size;
    const qreal scale = scene.zoom * scene.devicePixelRatio;
    const QPointF origin = SceneBackground::originPx(scene, sc);
    QRect touched;
    for (const InkRun& run : ink->runs) {
        if (run.count == 0) {
            continue;
        }
        QRect clip = paged ? own & whole : whole;
        if (!paged && run.translucent) {
            // Only on the sides it crosses: the others would cut it
            clip.setCoords(run.points.left() < 0 ? std::max(clip.left(), own.left()) : clip.left(),
                           run.points.top() < 0 ? std::max(clip.top(), own.top()) : clip.top(),
                           run.points.right() >= tile.width() ? std::min(clip.right(), own.right())
                                                              : clip.right(),
                           run.points.bottom() >= tile.height()
                               ? std::min(clip.bottom(), own.bottom()) : clip.bottom());
        }
        const QRect pixels = QRectF(origin + run.bounds.topLeft() * scale, run.bounds.size() * scale)
                                 .adjusted(-1, -1, 1, 1)
                                 .toAlignedRect()
            & clip;
        if (pixels.isEmpty()) {
            continue;
        }
        touched |= pixels;
        InkDraw* last = out.isEmpty() ? nullptr : &out.last();
        if (last && !run.translucent && !last->translucent
            && last->vertices == run.vertices.get() && last->first + last->count == run.first) {
            last->count += run.count;  // the same layer, so the same clip
        } else {
            out.append({run.vertices.get(), run.first, run.count, container, run.translucent, clip});
        }
    }
    return touched;
}

GpuCanvasRenderer::Placement GpuCanvasRenderer::placementAt(const QPointF& originPx,
                                                            qreal pixelsPerUnit) const
{
    // The projection only scales and moves
    const QVector2D perPixel(m_projection(0, 0), m_projection(1, 1));
    const float scale = float(pixelsPerUnit);
    return {{perPixel.x() * scale, perPixel.y() * scale},
            {float(originPx.x()) * perPixel.x() + m_projection(0, 3),
             float(originPx.y()) * perPixel.y() + m_projection(1, 3)},
            {perPixel.x(), perPixel.y()},
            scale,
            0.0f};
}

void GpuCanvasRenderer::addPlacements(const CanvasScene& scene)
{
    for (const SceneContainer& sc : scene.containers) {
        m_placements.append(placementAt(SceneBackground::originPx(scene, sc),
                                        scene.zoom * scene.devicePixelRatio));
        m_containerPx.append(SceneBackground::contentPx(scene, sc));
    }
}

/// On top of everything, and not cut off at the edge of its page: that shows only
/// when it is finished, as on the CPU.
void GpuCanvasRenderer::drawLiveStroke(const LiveStroke& live)
{
    if (!live.stroke || live.stroke->points.isEmpty()) {
        return;
    }
    // Where the page or tile has it afterwards: see SceneBackground::originPx()
    const qreal scale = live.toViewport.m11() * m_target.dpr;
    const QPointF at(std::floor(live.toViewport.dx() * m_target.dpr + 0.5),
                     std::floor(live.toViewport.dy() * m_target.dpr + 0.5));

    const int placement = int(m_placements.size());
    m_placements.append(placementAt(at + live.base * scale, scale));
    VectorStroke shown = *live.stroke;  // shares the points
    shown.color = live.turned ? DarkPaper::ink(shown.color) : shown.color;
    addGrowingInk(m_live, m_liveTail, shown, live.base, inkTolerance(scale), placement);
}

/// A stroke that gets longer, and what of it is on the GPU already.
void GpuCanvasRenderer::addGrowingInk(LiveInk& ink, std::unique_ptr<QRhiBuffer>& tailBuffer,
                                      const VectorStroke& stroke, const QPointF& base,
                                      qreal tolerance, int placement)
{
    LiveInkMesh& mesh = ink.mesh;
    mesh.update(stroke, base, tolerance);
    ink.frame = m_frame;
    if (ink.starts != mesh.starts()) {
        ink.starts = mesh.starts();
        ink.uploaded = 0;
        ink.settled.reset();
    }
    // Appended to where no frame has read yet, so no driver has to wait or copy
    const QVector<InkVertex>& settled = mesh.settled();
    if (ink.uploaded < settled.size()) {
        if (!ink.settled || ink.settled->size() < inkSize(settled.size())) {
            ink.settled.reset(m_rhi->newBuffer(
                QRhiBuffer::Static, QRhiBuffer::VertexBuffer,
                std::max(inkSize(kLiveVertices), 2 * inkSize(settled.size()))));
            ink.settled->create();
            ink.uploaded = 0;
        }
        const qsizetype added = settled.size() - ink.uploaded;
        writeInk(ink.settled.get(), ink.uploaded, settled.constData() + ink.uploaded, added);
        m_uploads.append(ink.settled);
        ink.uploaded = int(settled.size());
        m_liveUploaded += inkSize(added);
    }
    const QVector<InkVertex>& tail = mesh.tail();
    ensureDynamicBuffer(tailBuffer, QRhiBuffer::VertexBuffer, inkSize(tail.size()));
    writeInk(tailBuffer.get(), 0, tail.constData(), tail.size());
    m_liveUploaded += inkSize(tail.size());

    const QRect clip(QPoint(0, 0), viewPixels());
    const bool translucent = stroke.color.alpha() < 255;
    const int first = int(m_inkDraws.size());
    if (!settled.isEmpty()) {
        m_inkDraws.append({ink.settled.get(), 0, quint32(settled.size()), placement,
                           translucent, clip, false, true});
    }
    m_inkDraws.append({tailBuffer.get(), 0, quint32(tail.size()), placement, translucent, clip});
    addStep(Step::Kind::Ink, first, int(m_inkDraws.size()) - first);
}

void GpuCanvasRenderer::drawContainers(const CanvasScene& asked)
{
    // Frames also come between two input events, and show the same view again
    const bool moved = asked.pan != m_pan || asked.zoom != m_zoom;
    const bool lately = m_lastMove.isValid() && m_lastMove.elapsed() < m_restMs;
    m_moving = lately && (moved || m_moving);
    if (moved) {
        m_lastMove.start();
    }
    m_pan = asked.pan;
    m_afterTiles = m_edgeless && asked.mode == CanvasScene::Mode::Map;
    m_edgeless = asked.mode == CanvasScene::Mode::Edgeless;
    const CanvasScene& scene = preparePdf(asked);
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
        addStep(Step::Kind::Images, 0, int(m_images.size()));
        return;
    }

    m_zoomSettled = scene.zoom == m_zoom;
    const bool zoomedLately = m_lastZoom.isValid() && m_lastZoom.elapsed() < m_restMs;
    m_zooming = m_wake && zoomedLately && (!m_zoomSettled || m_zooming);
    if (!m_zoomSettled) {
        m_lastZoom.start();
    }
    m_zoom = scene.zoom;

    m_exclusion = InkRibbon::exclusionKey(scene.lassoExcludedIds);
    addPlacements(scene);
    m_paper.clear();
    if (scene.mode == CanvasScene::Mode::Map || scene.map.withTiles) {
        m_paper.append({QRectF(scene.viewportRect), scene.map.paper});
    }
    SceneBackground::appendPaper(scene, m_paper);
    addPaper(m_paper);
    addTemplates(scene);

    const int firstPdf = int(m_images.size());
    m_sceneImages.clear();
    SceneBackground::appendPdf(scene, m_sceneImages);
    for (const SceneImage& image : std::as_const(m_sceneImages)) {
        if (const Texture* texture = m_pdf.find(image.pixmap.cacheKey())) {
            drawImage(*texture, image, m_images);
        }
    }
    m_sceneImages.clear();
    addMap(scene);
    addStep(Step::Kind::Images, firstPdf, int(m_images.size()) - firstPdf);

    // Ink and objects, those with affinity K after layer K. Pages one after the
    // other; edgeless layer by layer across all tiles, because strokes and
    // objects reach over tile edges.
    int maxLayers = 0;
    for (const SceneContainer& sc : scene.containers) {
        if (sc.container.content) {
            maxLayers = std::max(maxLayers, int(sc.container.content->layerCount()));
        }
    }
    const int count = int(scene.containers.size());
    const qreal scale = scene.zoom * scene.devicePixelRatio;
    int apart = 0;
    if (scene.mode == CanvasScene::Mode::Edgeless) {
        addObjects(scene, -1, 0, count);
        for (int layer = 0; layer < maxLayers; ++layer) {
            addLayer(scene, layer, 0, count, apart);
            addObjects(scene, layer, 0, count);
        }
        const QPointF origin = SceneBackground::originPx(scene, SceneContainer());
        addOverlays(scene.documentOverlays, 0, int(scene.documentOverlays.size()),
                    QTransform(scale, 0, 0, scale, origin.x(), origin.y()));
    } else if (scene.mode == CanvasScene::Mode::Map) {
        const QPointF origin = SceneBackground::originPx(scene, SceneContainer());
        addOverlays(scene.documentOverlays, 0, int(scene.documentOverlays.size()),
                    QTransform(scale, 0, 0, scale, origin.x(), origin.y()));
    } else {
        for (int i = 0; i < count; ++i) {
            const Page* page = scene.containers.at(i).container.content;
            apart = 0;  // pages don't overlap, so they can share the textures
            addObjects(scene, -1, i, i + 1);
            for (int layer = 0; page && layer < page->layerCount(); ++layer) {
                addLayer(scene, layer, i, i + 1, apart);
                addObjects(scene, layer, i, i + 1);
            }
            const SceneContainer& sc = scene.containers.at(i);
            if (sc.overlayEnd > sc.overlayBegin) {
                const QPointF origin = SceneBackground::originPx(scene, sc);
                addOverlays(scene.containerOverlays, sc.overlayBegin, sc.overlayEnd,
                            QTransform(scale, 0, 0, scale, origin.x(), origin.y()));
            }
        }
    }
    SceneBackground::appendBorders(scene, m_rects);
    addSolidStep();

    keepSelectedInk(!scene.lassoExcludedIds.isEmpty());
    prepareInk(scene);
    preparePdfAhead(scene);
    m_picturesAheadOf = &scene;
}

// ============================================================================
// Drawing
// ============================================================================

void GpuCanvasRenderer::endFrame()
{
    if (m_picturesAheadOf) {
        // Not before the overlays: a dragged object is one, and comes first
        preparePicturesAhead(*m_picturesAheadOf);
        m_picturesAheadOf = nullptr;
    }
    const QSize pixels = viewPixels();

    // Covers everything, for the stencil clear
    const int fullRect = int(m_instances.size());
    m_instances.append(Instance{{0, 0, float(pixels.width()), float(pixels.height())}, {0, 0, 0, 0}});

    expandInstances();
    ensureCorners(int(m_instances.size()));
    ensureDynamicBuffer(m_instanceBuffer, QRhiBuffer::VertexBuffer,
                        quint32(m_expanded.size() * sizeof(Instance)));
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
    batch->updateDynamicBuffer(m_uniforms.get(), 0, 64, m_projection.constData());
    batch->updateDynamicBuffer(m_instanceBuffer.get(), 0,
                               quint32(m_expanded.size() * sizeof(Instance)),
                               m_expanded.constData());
    for (int i = 0; i < m_placements.size(); ++i) {
        batch->updateDynamicBuffer(m_placementBuffer.get(), i * stride, sizeof(Placement),
                                   &m_placements.at(i));
    }

    m_updates = nullptr;
    m_inkVertices = 0;
    m_ready = ready;
    m_fullRect = fullRect;
    if (m_target.inPass) {
        record(batch, true, false);
        *m_target.inPass = [this] {
            if (m_target.rhi) {  // not released since
                record(nullptr, false, true);
                afterFrame();
            }
        };
        return;
    }
    record(batch, true, true);
    afterFrame();
}

void GpuCanvasRenderer::record(QRhiResourceUpdateBatch* batch, bool apart, bool frame)
{
    QRhiCommandBuffer* cb = m_target.cb;
    const QSize pixels = viewPixels();
    const quint32 stride = m_rhi->ubufAligned(sizeof(Placement));
    const bool ready = m_ready;
    const int fullRect = m_fullRect;
    const bool passIsOpen = m_target.inPass != nullptr;
    // Where the canvas begins in what is drawn on, QRhi counts from the bottom
    QPoint corner;

    const QRhiGraphicsPipeline* bound = nullptr;
    QRect clip;
    int stencilRef = 0;
    const auto beginPass = [&](QRhiRenderTarget* target, const QColor& clear) {
        cb->beginPass(target, clear, {1.0f, 0}, batch);
        batch = nullptr;  // the first pass takes it
        bound = nullptr;
        stencilRef = 0;  // each pass begins with a clear stencil
    };
    const auto bind = [&](const std::unique_ptr<QRhiGraphicsPipeline>& pipeline) {
        if (bound != pipeline.get()) {
            cb->setGraphicsPipeline(pipeline.get());
            cb->setViewport({float(corner.x()), float(corner.y()), float(pixels.width()),
                             float(pixels.height())});
            bound = pipeline.get();
            clip = QRect();
        }
    };
    // @p instances: what each rectangle takes
    const auto drawRects = [&](QRhiShaderResourceBindings* bindings, int first, int count,
                               int instances = 1) {
        const QRhiCommandBuffer::DynamicOffset offset(0, 0);
        cb->setShaderResources(bindings, 1, &offset);
        while (count > 0) {
            const int part = std::min(count, m_cornersFor);
            const QRhiCommandBuffer::VertexInput inputs[] = {
                {m_corners.get(), 0},
                {m_instanceBuffer.get(), quint32(4 * first * sizeof(Instance))}};
            cb->setVertexInput(0, 2, inputs, m_cornerIndices.get(), 0,
                               QRhiCommandBuffer::IndexUInt16);
            cb->drawIndexed(quint32(6 * part));
            first += part * instances;
            count -= part;
        }
    };
    const auto drawImages = [&](const QVector<ImageDraw>& images, int first, int count) {
        for (int i = first; i < first + count; ++i) {
            const ImageDraw& image = images.at(i);
            const int instances = image.kind == ImageDraw::Kind::Turned ? 2 : 1;
            int pieces = 1;  // of one image, after each other
            while (i + 1 < first + count && images.at(i + 1).bindings == image.bindings
                   && images.at(i + 1).kind == image.kind
                   && images.at(i + 1).instance == image.instance + pieces * instances) {
                ++pieces;
                ++i;
            }
            switch (image.kind) {
            case ImageDraw::Kind::Plain: bind(m_pipelines.image); break;
            case ImageDraw::Kind::Opaque: bind(m_pipelines.opaqueImage); break;
            case ImageDraw::Kind::Turned: bind(m_pipelines.turnedImage); break;
            }
            drawRects(image.bindings, image.instance, pieces, instances);
        }
    };

    const auto drawInk = [&](const QVector<InkDraw>& draws, int first, int count,
                             const InkPipelines& pipelines) {
        for (int i = first; i < first + count; ++i) {
            const InkDraw& draw = draws.at(i);
            if (!draw.vertices) {
                bind(m_pipelines.layer);
                drawRects(m_apart.at(size_t(draw.placement)).bindings.get(), int(draw.first), 1);
                continue;
            }
            const InkPipelines& use = draw.turned ? m_pipelines.turnedInk : pipelines;
            const auto drawWith = [&](const std::unique_ptr<QRhiGraphicsPipeline>& pipeline,
                                      const InkDraw& draw) {
                bind(pipeline);
                if (clip != draw.clip) {
                    clip = draw.clip;
                    cb->setScissor({corner.x() + clip.x(),
                                    corner.y() + pixels.height() - clip.y() - clip.height(),
                                    clip.width(), clip.height()});
                }
                if (draw.translucent) {
                    cb->setStencilRef(quint32(stencilRef));
                }
                const QRhiCommandBuffer::DynamicOffset offset(0, quint32(draw.placement) * stride);
                cb->setShaderResources(m_inkBindings.get(), 1, &offset);
                const QRhiCommandBuffer::VertexInput input(draw.vertices, 0);
                cb->setVertexInput(0, 1, &input);
                cb->draw(draw.count, 1, draw.first);
                m_inkVertices += draw.count;
            };
            if (!draw.translucent) {
                drawWith(use.opaque, draw);
                continue;
            }
            int last = i;  // of this stroke
            while (draws.at(last).goesOn) {
                ++last;
            }
            // Each stroke marks its pixels with its own reference value, so it
            // blends once per pixel however often it crosses itself.
            if (++stencilRef > 255) {
                bind(pipelines.stencilClear);
                drawRects(m_solidBindings.get(), fullRect, 1);
                stencilRef = 1;
            }
            for (const auto* pipeline : {&use.core, &use.edge}) {
                for (int k = i; k <= last; ++k) {
                    drawWith(*pipeline, draws.at(k));
                }
            }
            i = last;
        }
    };

    for (const ApartLayer& layer : m_apart) {
        if (apart && ready && !layer.draws.isEmpty()) {
            beginPass(layer.target.get(), Qt::transparent);
            drawInk(layer.draws, 0, int(layer.draws.size()), m_pipelines.apart);
            cb->endPass();
        }
    }

    if (!frame) {
        if (batch) {
            cb->resourceUpdate(batch);
        }
        return;
    }
    if (const QRect& part = m_target.part; !part.isEmpty()) {
        corner = QPoint(part.x(), m_target.rt->pixelSize().height() - part.y() - part.height());
    }
    if (!passIsOpen) {
        beginPass(m_target.rt, m_clearColor);
    }
    if (ready) {
        if (m_flatCount > 0) {
            bind(m_pipelines.flat);
            drawRects(m_solidBindings.get(), 0, m_flatCount);
        }
        for (const Step& step : std::as_const(m_steps)) {
            switch (step.kind) {
            case Step::Kind::Solids:
                bind(m_pipelines.solid);
                drawRects(m_solidBindings.get(), step.first, step.count);
                break;
            case Step::Kind::Shapes:
                bind(m_pipelines.shape);
                drawRects(m_solidBindings.get(), step.first, step.count / 2, 2);
                break;
            case Step::Kind::Images: drawImages(m_images, step.first, step.count); break;
            case Step::Kind::Ink:
                drawInk(m_inkDraws, step.first, step.count, m_pipelines.ink);
                break;
            }
        }
    }
    if (!passIsOpen) {
        cb->endPass();
    } else if (stencilRef > 0 && ready) {
        bind(m_pipelines.ink.stencilClear);  // whoever is next expects a clear one
        drawRects(m_solidBindings.get(), fullRect, 1);
    }
}

void GpuCanvasRenderer::afterFrame()
{
    while (!m_apart.empty() && m_frame - m_apart.back().frame > kKeepApart) {
        m_apart.pop_back();
    }
    if (m_apart.empty()) {
        m_apartStencil.reset();
        m_apartSize = QSize();
    }
    m_ink.trim(roomIn(m_inkBudget, &GpuCanvasRenderer::inkBytes), [](LayerInk&) {});
    if (m_live.frame != m_frame) {
        m_live = LiveInk();  // put down, or given up
    }
    if (m_growingLine.frame != m_frame) {
        m_growingLine = LiveInk();
    }
    // Finished, but nothing asked for it: scrolled past. Not when it only is done, or
    // stopJobs() would not wait for it to have called m_wake.
    for (auto job = m_jobs.begin(); job != m_jobs.end();) {
        job = job->frame != m_frame && job->future.isFinished() ? m_jobs.erase(job)
                                                                : std::next(job);
    }
    m_patterns.trim(kPatternBudget, [](Pattern&) {});
    m_textures.trim(roomIn(kImageBudget, &GpuCanvasRenderer::textureBytes), [](Texture&) {});
    m_pictures.trim(roomIn(m_pictureBudget, &GpuCanvasRenderer::pictureBytes), [](Picture&) {});
    m_pictureJobs.removeIf([](const RunningPictures& r) { return r.future.isFinished(); });
    // What the tile cache let go, for its budget or because the PDF changed
    if (const PdfTileCache* cache = PdfTileCache::existingInstance();
        cache && cache->removals() != m_pdfRemovals) {
        m_pdfRemovals = cache->removals();
        m_pdf.removeUnused([cache](qint64 key) { return !cache->holds(key); });
    }
    m_shown.reset();
    m_target = RenderTarget();
}
