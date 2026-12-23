// ============================================================================
// GpuCanvasSurface - Implementation
// ============================================================================

#include "GpuCanvasSurface.h"

#include "FramePacer.h"

#ifdef Q_OS_WIN
#include <QSurfaceFormat>

#include <memory>
#include <rhi/qrhi.h>
#endif

#ifdef Q_OS_WIN
namespace {

/// SPEEDYNOTE_GPU_API=d3d11 or d3d12; otherwise Direct3D 12 where there is a real
/// device for it. Qt itself would go on with a software one.
bool useDirect3D12()
{
    const QString asked = qEnvironmentVariable("SPEEDYNOTE_GPU_API").trimmed().toLower();
    if (asked == QLatin1String("d3d11")) {
        return false;
    }
    QRhiD3D12InitParams params;
    const std::unique_ptr<QRhi> rhi(QRhi::create(QRhi::D3D12, &params));
    return rhi && rhi->driverInfo().deviceType != QRhiDriverInfo::CpuDevice;
}

} // namespace
#endif

GpuCanvasSurface::GpuCanvasSurface(QWidget* parent)
    : QRhiWidget(parent)
{
#ifdef Q_OS_WIN
    // Before the window is made: Qt reads all of this when it makes it.
    static const bool d3d12 = useDirect3D12();
    if (d3d12) {
        setApi(Api::Direct3D12);
        // A frame then replaces the one waiting for the screen instead of queueing
        // behind it. Qt's Direct3D 11 can't do that: it has two buffers, not three.
        QSurfaceFormat format = QSurfaceFormat::defaultFormat();
        format.setSwapInterval(0);
        QSurfaceFormat::setDefaultFormat(format);
    } else if (!qEnvironmentVariableIsSet("QT_D3D_MAX_FRAME_LATENCY")) {
        qputenv("QT_D3D_MAX_FRAME_LATENCY", "1");  // two by default, a refresh more lag
    }
#endif
    // It covers the host, so the host need not paint underneath.
    setAttribute(Qt::WA_OpaquePaintEvent);
    connect(this, &QRhiWidget::renderFailed, this, [this] {
        if (onFailed) {
            onFailed();
        }
    });
    // From a worker thread. The renderer waits for its workers when it goes,
    // and it goes before the QObject part of this does.
    m_renderer.setBackground([this] {
        QMetaObject::invokeMethod(this, [this] { requestFrame(); }, Qt::QueuedConnection);
    });
}

QString GpuCanvasSurface::backendName() const
{
    return m_device.isEmpty() ? QStringLiteral("GPU")
                              : QStringLiteral("GPU / %1").arg(m_device);
}

void GpuCanvasSurface::initialize(QRhiCommandBuffer*)
{
    m_device = QStringLiteral("%1 / %2").arg(QLatin1String(rhi()->backendName()),
                                             QString::fromUtf8(rhi()->driverInfo().deviceName));
}

void GpuCanvasSurface::render(QRhiCommandBuffer* cb)
{
    if (!onFrame) {
        return;
    }
    RenderTarget target;
    target.rhi = rhi();
    target.cb = cb;
    target.rt = renderTarget();
    target.dpr = devicePixelRatioF();
    onFrame(target);
    if (m_renderer.failed()) {
        if (onFailed) {
            onFailed();
        }
    } else if (m_renderer.needsFrame()) {
        requestFrame();
    }
}

void GpuCanvasSurface::requestFrame()
{
    if (!isVisible()) {
        return;  // showing it renders it
    }
    if (FramePacer* pacer = FramePacer::of(window())) {
        pacer->requestFrame(this);
    } else {
        update();
    }
}

void GpuCanvasSurface::releaseResources()
{
    m_renderer.releaseResources();
}
