// ============================================================================
// OffscreenCanvas - Implementation
// ============================================================================

#include "OffscreenCanvas.h"

#include <QOffscreenSurface>
#include <QVersionNumber>
#include <rhi/qrhi.h>
// As in qrhi_platform.h: Qt may have Vulkan while the SDK headers are missing.
#if QT_CONFIG(vulkan) && __has_include(<vulkan/vulkan.h>)
#define SN_TEST_VULKAN
#include <QVulkanInstance>
#endif

#ifdef SPEEDYNOTE_CANVAS_PAINTER
#include <QCanvasPainter>
#include <QCanvasPainterFactory>
#include <QCanvasRhiPaintDriver>
#endif

#include <cmath>
#include <cstdio>

struct OffscreenCanvas::Private {
    // Order matters: the QRhi goes before what it was created from, and
    // everything made with it goes first.
#ifdef SN_TEST_VULKAN
    std::unique_ptr<QVulkanInstance> vulkan;
#endif
    std::unique_ptr<QOffscreenSurface> fallbackSurface;
    std::unique_ptr<QRhi> rhi;
    std::unique_ptr<QRhiTexture> texture;
    std::unique_ptr<QRhiRenderBuffer> depthStencil;
    std::unique_ptr<QRhiTextureRenderTarget> target;
    std::unique_ptr<QRhiRenderPassDescriptor> pass;
#ifdef SPEEDYNOTE_CANVAS_PAINTER
    std::unique_ptr<QCanvasPainterFactory> painterFactory;
#endif

    bool createRhi(const QString& api);
    bool resize(QSize pixels);
};

bool OffscreenCanvas::Private::createRhi(const QString& api)
{
    const QRhi::Flags flags;
#if QT_CONFIG(opengl)
    if (api == QLatin1String("gl")) {
        QRhiGles2InitParams params;
        fallbackSurface.reset(QRhiGles2InitParams::newFallbackSurface());
        params.fallbackSurface = fallbackSurface.get();
        rhi.reset(QRhi::create(QRhi::OpenGLES2, &params, flags));
    }
#endif
#ifdef SN_TEST_VULKAN
    if (api == QLatin1String("vulkan")) {
        vulkan = std::make_unique<QVulkanInstance>();
        vulkan->setApiVersion(QVersionNumber(1, 1));
        vulkan->setExtensions(QRhiVulkanInitParams::preferredInstanceExtensions());
        if (qEnvironmentVariableIntValue("SPEEDYNOTE_GPU_TEST_VALIDATE") != 0) {
            vulkan->setLayers({"VK_LAYER_KHRONOS_validation"});
        }
        if (vulkan->create()) {
            QRhiVulkanInitParams params;
            params.inst = vulkan.get();
            rhi.reset(QRhi::create(QRhi::Vulkan, &params, flags));
        }
    }
#endif
#ifdef Q_OS_WIN
    if (api == QLatin1String("d3d11")) {
        QRhiD3D11InitParams params;
        params.enableDebugLayer = qEnvironmentVariableIntValue("SPEEDYNOTE_GPU_TEST_VALIDATE") != 0;
        rhi.reset(QRhi::create(QRhi::D3D11, &params, flags));
    }
#endif
#if QT_CONFIG(metal)
    if (api == QLatin1String("metal")) {
        QRhiMetalInitParams params;
        rhi.reset(QRhi::create(QRhi::Metal, &params, flags));
    }
#endif
    return rhi != nullptr;
}

bool OffscreenCanvas::Private::resize(QSize pixels)
{
    if (texture && texture->pixelSize() == pixels) {
        return true;
    }
    target.reset();
    pass.reset();
    texture.reset(rhi->newTexture(QRhiTexture::RGBA8, pixels, 1,
                                  QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    // Canvas Painter fills through the stencil buffer, as QRhiWidget provides.
    depthStencil.reset(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, pixels));
    if (!texture->create() || !depthStencil->create()) {
        return false;
    }
    QRhiTextureRenderTargetDescription description{QRhiColorAttachment(texture.get())};
    description.setDepthStencilBuffer(depthStencil.get());
    target.reset(rhi->newTextureRenderTarget(description));
    pass.reset(target->newCompatibleRenderPassDescriptor());
    target->setRenderPassDescriptor(pass.get());
    return target->create();
}

OffscreenCanvas::OffscreenCanvas()
    : d(std::make_unique<Private>())
{
}

OffscreenCanvas::~OffscreenCanvas() = default;

std::unique_ptr<OffscreenCanvas> OffscreenCanvas::create()
{
    QStringList apis;
    const QString asked = qEnvironmentVariable("SPEEDYNOTE_GPU_TEST_API").toLower();
    if (!asked.isEmpty()) {
        apis << asked;
    } else {
#if defined(Q_OS_WIN)
        apis << QStringLiteral("d3d11");
#elif defined(Q_OS_DARWIN)
        apis << QStringLiteral("metal");
#else
        apis << QStringLiteral("gl") << QStringLiteral("vulkan");
#endif
    }
    for (const QString& api : std::as_const(apis)) {
        std::unique_ptr<OffscreenCanvas> canvas(new OffscreenCanvas);
        if (canvas->d->createRhi(api)) {
            return canvas;
        }
        printf("  no %s here\n", qPrintable(api));
    }
    return nullptr;
}

QString OffscreenCanvas::deviceName() const
{
    return QStringLiteral("%1 / %2").arg(QLatin1String(d->rhi->backendName()),
                                         QString::fromUtf8(d->rhi->driverInfo().deviceName));
}

QImage OffscreenCanvas::render(CanvasBackend backend, QSize pixels, qreal dpr,
                               const QColor& clearColor,
                               const std::function<void(const RenderTarget&)>& draw)
{
    return renderFrame(backend, pixels, dpr, clearColor, draw, QRect(QPoint(0, 0), pixels));
}

bool OffscreenCanvas::renderOnly(CanvasBackend backend, QSize pixels, qreal dpr,
                                 const QColor& clearColor,
                                 const std::function<void(const RenderTarget&)>& draw)
{
    // Reading back a single pixel waits for the frame on every API.
    return !renderFrame(backend, pixels, dpr, clearColor, draw, QRect(0, 0, 1, 1)).isNull();
}

QImage OffscreenCanvas::renderFrame(CanvasBackend backend, QSize pixels, qreal dpr,
                                    const QColor& clearColor,
                                    const std::function<void(const RenderTarget&)>& draw,
                                    QRect readBack)
{
    if (!d->resize(pixels)) {
        printf("  could not create the offscreen target\n");
        return QImage();
    }
    RenderTarget target;
    target.rhi = d->rhi.get();
    target.rt = d->target.get();
    target.dpr = dpr;

    QRhiCommandBuffer* cb = nullptr;
    if (d->rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess) {
        printf("  could not begin an offscreen frame\n");
        return QImage();
    }
    bool drawn = false;
    if (backend == CanvasBackend::Rhi) {
        target.cb = cb;
        draw(target);
        drawn = true;
    }
#ifdef SPEEDYNOTE_CANVAS_PAINTER
    if (backend == CanvasBackend::Painter) {
        if (!d->painterFactory) {
            d->painterFactory = std::make_unique<QCanvasPainterFactory>();
        }
        if (!d->painterFactory->isValid()) {
            d->painterFactory->create(d->rhi.get());
        }
        if (d->painterFactory->isValid()) {
            QCanvasRhiPaintDriver* driver = d->painterFactory->paintDriver();
            driver->resetForNewFrame();
            const QSize logical(qRound(pixels.width() / dpr), qRound(pixels.height() / dpr));
            driver->beginPaint(cb, d->target.get(), clearColor, logical, dpr);
            target.painter = d->painterFactory->painter();
            draw(target);
            driver->endPaint();
            drawn = true;
        }
    }
#else
    Q_UNUSED(clearColor)
#endif

    QRhiReadbackResult readback;
    if (drawn) {
        QRhiResourceUpdateBatch* updates = d->rhi->nextResourceUpdateBatch();
        QRhiReadbackDescription what(d->texture.get());
        what.setRect(readBack);
        updates->readBackTexture(what, &readback);
        cb->resourceUpdate(updates);
    }
    d->rhi->endOffscreenFrame();  // waits, so the readback is complete
    if (readback.data.isEmpty()) {
        return QImage();
    }
    const QImage wrapped(reinterpret_cast<const uchar*>(readback.data.constData()),
                         readback.pixelSize.width(), readback.pixelSize.height(),
                         QImage::Format_RGBA8888_Premultiplied);
    // OpenGL framebuffers start at the bottom.
    QImage image = d->rhi->isYUpInFramebuffer() ? wrapped.flipped(Qt::Vertical) : wrapped.copy();
    image.setDevicePixelRatio(dpr);
    return image;
}
