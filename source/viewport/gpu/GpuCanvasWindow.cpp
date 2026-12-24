// ============================================================================
// GpuCanvasWindow - Implementation
// ============================================================================

#include "GpuCanvasWindow.h"

#include "GpuDevice.h"

#include <QCoreApplication>
#include <QDebug>
#include <QEvent>
#include <QGuiApplication>
#include <QOffscreenSurface>
#include <QPlatformSurfaceEvent>
#include <QScreen>
#include <QSurfaceFormat>
#include <QWindow>

#include <rhi/qrhi.h>

#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif

namespace {

QSurfaceFormat canvasFormat()
{
    QSurfaceFormat format = QSurfaceFormat::defaultFormat();
    format.setAlphaBufferSize(0);     // opaque, so nothing behind it has to be drawn
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);   // for translucent strokes
    if (qEnvironmentVariable("SPEEDYNOTE_FRAME_PACING") != QLatin1String("0")) {
        format.setSwapInterval(0);    // CanvasPacer keeps the time, so the swap need not wait
    }
    return format;
}

} // namespace

// ============================================================================
// The device
// ============================================================================

struct GpuCanvasWindow::Device {
    std::unique_ptr<QOffscreenSurface> fallback;  ///< Outlives the QRhi
    std::unique_ptr<QRhi> rhi;
};

std::shared_ptr<GpuCanvasWindow::Device> GpuCanvasWindow::makeDevice()
{
#if QT_CONFIG(opengl)
    if (gpuFault("create")) {
        return nullptr;
    }
    auto device = std::make_shared<Device>();
    QRhiGles2InitParams params;
    params.format = canvasFormat();
    device->fallback.reset(QRhiGles2InitParams::newFallbackSurface(params.format));
    params.fallbackSurface = device->fallback.get();
    device->rhi.reset(QRhi::create(QRhi::OpenGLES2, &params));
    if (device->rhi) {
        return device;
    }
#endif
    return nullptr;
}

/// Kept until the program ends: making one takes a while, and the next tab
/// finds its shaders ready.
std::shared_ptr<GpuCanvasWindow::Device>& GpuCanvasWindow::sharedDevice()
{
    static std::shared_ptr<Device> device;
    if (!device || device->rhi->isDeviceLost()) {
        static bool cleansUp = false;
        if (!cleansUp) {
            cleansUp = true;
            qAddPostRoutine([] { device.reset(); });
        }
        device = makeDevice();
    }
    return device;
}

QRhi* GpuCanvasWindow::sharedRhi()
{
    const std::shared_ptr<Device>& device = sharedDevice();
    return device ? device->rhi.get() : nullptr;
}

bool GpuCanvasWindow::available()
{
    static const bool usable = [] {
        const QString asked = qEnvironmentVariable("SPEEDYNOTE_CANVAS_WINDOW").trimmed();
        if (asked == QLatin1String("0")
            || (asked != QLatin1String("1")
                && !QGuiApplication::platformName().startsWith(QLatin1String("wayland"))
                && QGuiApplication::platformName() != QLatin1String("android"))) {
            return false;
        }
        if (!sharedDevice()) {
            qWarning() << "GpuCanvasWindow: no OpenGL; the canvas gets no surface of its own";
            return false;
        }
        return true;
    }();
    return usable;
}

// ============================================================================
// The window
// ============================================================================

class GpuCanvasWindow::Window final : public QWindow {
public:
    explicit Window(GpuCanvasWindow* canvas)
        : m_canvas(canvas)
    {
        setSurfaceType(QSurface::OpenGLSurface);
        setFormat(canvasFormat());
        setFlags(Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus);
    }

    /// The canvas is going; what it is made of may live a little longer.
    void letGo() { m_canvas = nullptr; }

protected:
    bool event(QEvent* event) override
    {
        if (!m_canvas) {
            return QWindow::event(event);
        }
        switch (event->type()) {
        case QEvent::UpdateRequest:
            m_canvas->m_pacer->asked(m_canvas);
            return true;
        case QEvent::Expose:
            m_canvas->exposed();
            break;
        case QEvent::Resize:
        case QEvent::DevicePixelRatioChange:
            // Later than the widget around it hears of it. A frame painted in
            // between has the old size and is shown stretched.
            m_canvas->requestFrame();
            break;
        case QEvent::PlatformSurface:
            if (static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType()
                == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed) {
                m_canvas->dropSwapChain();
            } else {
                passInputOn();
            }
            break;
        default:
            break;
        }
        return QWindow::event(event);
    }

private:
    /// Qt on Android does not look at WindowTransparentForInput (6.12).
    void passInputOn()
    {
#ifdef Q_OS_ANDROID
        if (const WId view = winId()) {
            QJniObject::callStaticMethod<void>(
                "org/speedynote/app/CanvasInput", "passOn",
                "(Landroid/app/Activity;Landroid/view/View;)V",
                QNativeInterface::QAndroidApplication::context().object(),
                reinterpret_cast<jobject>(view));
        }
#endif
    }

    GpuCanvasWindow* m_canvas;
};

GpuCanvasWindow::GpuCanvasWindow(QWidget* parent)
    : QWidget(parent)
    , m_window(new Window(this))
    , m_container(QWidget::createWindowContainer(m_window, this))
    , m_widgets(parent, this, [this] { requestFrame(); })
    , m_device(sharedDevice())
{
    m_container->setFocusPolicy(Qt::NoFocus);
    m_container->setAttribute(Qt::WA_TransparentForMouseEvents);
    joinPacer();
    // From a worker thread, see GpuCanvasSurface
    m_renderer.setBackground([this] {
        QMetaObject::invokeMethod(this, [this] { requestFrame(); }, Qt::QueuedConnection);
    });
}

GpuCanvasWindow::~GpuCanvasWindow()
{
    m_window->letGo();
    m_pacer->remove(this);
    m_renderer.releaseResources();
    m_swapChain.reset();
    m_renderPass.reset();
    m_depthStencil.reset();
}

/// Tabs can move to another window.
void GpuCanvasWindow::joinPacer()
{
    const std::shared_ptr<CanvasPacer> pacer = CanvasPacer::of(window());
    if (pacer != m_pacer) {
        if (m_pacer) {
            m_pacer->remove(this);
        }
        m_pacer = pacer;
        m_pacer->add(this);
        m_pacer->giveUp(this);
    }
}

bool GpuCanvasWindow::event(QEvent* event)
{
    if (event->type() == QEvent::ParentChange || event->type() == QEvent::Show) {
        joinPacer();
    }
    return QWidget::event(event);
}

void GpuCanvasWindow::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    m_container->setGeometry(rect());
    requestFrame();
}

void GpuCanvasWindow::hideEvent(QHideEvent* event)
{
    QWidget::hideEvent(event);
    m_widgets.canvasHidden();
}

void GpuCanvasWindow::exposed()
{
    m_pacer->giveUp(this);
    if (m_window->isExposed()) {
        requestFrame();
    }
}

QWindow* GpuCanvasWindow::frameWindow()
{
    return m_window;
}

double GpuCanvasWindow::refreshMs() const
{
    const QScreen* screen = m_window->screen();
    const double hz = screen ? screen->refreshRate() : 0.0;
    return 1000.0 / (hz < 1.0 ? 60.0 : hz);
}

void GpuCanvasWindow::waitForCompositor()
{
    m_window->requestUpdate();
}

QString GpuCanvasWindow::backendName() const
{
    if (!m_device) {
        return QStringLiteral("GPU");
    }
    return QStringLiteral("GPU / %1, own surface / %2")
        .arg(QLatin1String(m_device->rhi->backendName()),
             QString::fromUtf8(m_device->rhi->driverInfo().deviceName));
}

// ============================================================================
// Frames
// ============================================================================

void GpuCanvasWindow::requestFrame()
{
    if (isVisible() && !m_failed) {  // otherwise showing it renders it
        m_pacer->request(this);
    }
}

void GpuCanvasWindow::fail(const QString& what)
{
    if (!m_failed) {
        m_failed = true;
        if (onFailed) {
            onFailed(what);
        }
    }
}

bool GpuCanvasWindow::ensureSwapChain()
{
    QRhi* rhi = m_device->rhi.get();
    if (!m_swapChain) {
        m_swapChain.reset(rhi->newSwapChain());
        m_depthStencil.reset(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, QSize(), 1,
                                                  QRhiRenderBuffer::UsedWithSwapChainOnly));
        m_swapChain->setWindow(m_window);
        m_swapChain->setDepthStencil(m_depthStencil.get());
        m_swapChain->setFlags(QRhiSwapChain::UsedAsTransferSource);  // grabFrame()
        m_renderPass.reset(m_swapChain->newCompatibleRenderPassDescriptor());
        m_swapChain->setRenderPassDescriptor(m_renderPass.get());
    }
    if (!m_built || m_swapChain->currentPixelSize() != m_swapChain->surfacePixelSize()) {
        m_resized = m_built;
        m_built = m_swapChain->createOrResize();
    }
    return m_built;
}

void GpuCanvasWindow::dropSwapChain()
{
    if (m_swapChain && m_built) {
        m_swapChain->destroy();
    }
    m_built = false;
}

bool GpuCanvasWindow::paintFrame()
{
    m_resized = false;
    if (!drawFrame(nullptr)) {
        return false;
    }
    if (m_resized && !m_failed) {
        // With several canvases, making this one current already gives it a buffer
        // of the old size, and only then does Qt on Wayland apply the new one. So
        // that frame is stretched. The next is right, and follows before the
        // compositor looks.
        drawFrame(nullptr);
    }
    return true;
}

bool GpuCanvasWindow::drawFrame(QRhiReadbackResult* readback)
{
    if (m_failed || !onFrame || !m_window->isExposed() || m_window->size().isEmpty()) {
        return false;
    }
    if (!m_device || m_device->rhi->isDeviceLost()) {
        fail(QStringLiteral("the GPU device is lost"));
        return false;
    }
    if (!ensureSwapChain()) {
        fail(QStringLiteral("no swap chain"));
        return false;
    }
    QRhi* rhi = m_device->rhi.get();
    QRhi::FrameOpResult begun = rhi->beginFrame(m_swapChain.get());
    if (begun == QRhi::FrameOpSwapChainOutOfDate) {
        m_built = false;
        if (ensureSwapChain()) {
            begun = rhi->beginFrame(m_swapChain.get());
        }
    }
    if (begun == QRhi::FrameOpSwapChainOutOfDate) {
        return false;  // the window is changing, and tells when it is done
    }
    if (begun != QRhi::FrameOpSuccess) {
        fail(QStringLiteral("a frame could not be begun"));
        return false;
    }

    RenderTarget target;
    target.rhi = rhi;
    target.cb = m_swapChain->currentFrameCommandBuffer();
    target.rt = m_swapChain->currentFrameRenderTarget();
    target.dpr = m_window->devicePixelRatio();
    m_renderer.setWidgets(m_widgets.layers(target.dpr));
    onFrame(target);
    if (readback) {
        QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();
        batch->readBackTexture({}, readback);
        target.cb->resourceUpdate(batch);
    }
    const QRhi::FrameOpResult ended = rhi->endFrame(m_swapChain.get());
    if (ended == QRhi::FrameOpError || ended == QRhi::FrameOpDeviceLost) {
        fail(QStringLiteral("a frame could not be shown"));
    } else if (m_renderer.failed()) {
        fail(QStringLiteral("the GPU does not take the shaders"));
    } else if (m_renderer.needsFrame()) {
        requestFrame();
    }
    return true;
}

QImage GpuCanvasWindow::grabFrame()
{
    QRhiReadbackResult result;
    if (!drawFrame(&result)) {
        return QImage();
    }
    m_device->rhi->finish();
    if (result.data.isEmpty()) {
        return QImage();
    }
    const QImage::Format format = result.format == QRhiTexture::BGRA8
        ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGBA8888_Premultiplied;
    const QImage frame(reinterpret_cast<const uchar*>(result.data.constData()),
                       result.pixelSize.width(), result.pixelSize.height(), format);
    return m_device->rhi->isYUpInFramebuffer() ? frame.flipped(Qt::Vertical) : frame.copy();
}
