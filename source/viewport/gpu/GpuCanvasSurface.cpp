// ============================================================================
// GpuCanvasSurface - Implementation
// ============================================================================

#include "GpuCanvasSurface.h"

#include "FramePacer.h"

GpuCanvasSurface::GpuCanvasSurface(QWidget* parent)
    : QRhiWidget(parent)
{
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
