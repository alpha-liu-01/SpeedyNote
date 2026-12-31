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
    if (api == QLatin1String("d3d12")) {
        QRhiD3D12InitParams params;
        params.enableDebugLayer = qEnvironmentVariableIntValue("SPEEDYNOTE_GPU_TEST_VALIDATE") != 0;
        rhi.reset(QRhi::create(QRhi::D3D12, &params, flags));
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
    // For translucent strokes; QRhiWidget has one too.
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
        apis << QStringLiteral("d3d12") << QStringLiteral("d3d11");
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

QImage OffscreenCanvas::render(QSize pixels, qreal dpr,
                               const std::function<void(const RenderTarget&)>& draw)
{
    return renderFrame(pixels, dpr, draw, QRect(QPoint(0, 0), pixels));
}

bool OffscreenCanvas::renderOnly(QSize pixels, qreal dpr,
                                 const std::function<void(const RenderTarget&)>& draw)
{
    // Reading back a single pixel waits for the frame on every API.
    return !renderFrame(pixels, dpr, draw, QRect(0, 0, 1, 1)).isNull();
}

QImage OffscreenCanvas::renderFrame(QSize pixels, qreal dpr,
                                    const std::function<void(const RenderTarget&)>& draw,
                                    QRect readBack)
{
    // As in Qt Quick: a part of something larger, in a pass that the host opens
    static const bool inPart = qEnvironmentVariableIntValue("SPEEDYNOTE_GPU_TEST_PART") != 0;
    const QPoint corner = inPart ? QPoint(57, 24) : QPoint();
    const QSize all = inPart ? pixels + QSize(90, 61) : pixels;
    const QColor around(255, 0, 255);
    if (!d->resize(all)) {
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
    target.cb = cb;
    std::function<void()> inPass;
    if (inPart) {
        target.part = QRect(corner, pixels);
        target.inPass = &inPass;
        target.clearedTo = around.rgb();
    }
    draw(target);
    if (inPass) {
        cb->beginPass(d->target.get(), around, {1.0f, 0});
        inPass();
        cb->endPass();
    }

    QRhiReadbackResult readback;
    QRhiResourceUpdateBatch* updates = d->rhi->nextResourceUpdateBatch();
    QRhiReadbackDescription what(d->texture.get());
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    what.setRect(inPart ? QRect(QPoint(), all) : readBack);
#else
    Q_UNUSED(readBack);  // the whole picture then, which only takes longer
#endif
    updates->readBackTexture(what, &readback);
    cb->resourceUpdate(updates);
    d->rhi->endOffscreenFrame();  // waits, so the readback is complete
    if (readback.data.isEmpty()) {
        return QImage();
    }
    const QImage wrapped(reinterpret_cast<const uchar*>(readback.data.constData()),
                         readback.pixelSize.width(), readback.pixelSize.height(),
                         QImage::Format_RGBA8888_Premultiplied);
    // OpenGL framebuffers start at the bottom.
    QImage image = d->rhi->isYUpInFramebuffer() ? wrapped.flipped(Qt::Vertical) : wrapped.copy();
    if (inPart) {
        const QRect part(corner, pixels);
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                if (!part.contains(x, y) && image.pixelColor(x, y) != around) {
                    printf("  something was drawn beside the canvas, at %d, %d\n", x, y);
                    return QImage();
                }
                x += part.contains(x, y) ? part.width() - 1 : 0;
            }
        }
        image = image.copy(part);
    }
    image.setDevicePixelRatio(dpr);
    return image;
}
