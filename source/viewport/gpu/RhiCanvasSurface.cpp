// ============================================================================
// RhiCanvasSurface - Implementation
// ============================================================================

#include "RhiCanvasSurface.h"

RhiCanvasSurface::RhiCanvasSurface(QWidget* parent)
    : QRhiWidget(parent)
{
    connect(this, &QRhiWidget::renderFailed, this, [this] {
        if (onFailed) {
            onFailed();
        }
    });
}

QString RhiCanvasSurface::backendName() const
{
    return m_device.isEmpty() ? QStringLiteral("raw QRhi")
                              : QStringLiteral("raw QRhi / %1").arg(m_device);
}

void RhiCanvasSurface::initialize(QRhiCommandBuffer*)
{
    m_device = QStringLiteral("%1 / %2").arg(QLatin1String(rhi()->backendName()),
                                             QString::fromUtf8(rhi()->driverInfo().deviceName));
}

void RhiCanvasSurface::render(QRhiCommandBuffer* cb)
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
}

void RhiCanvasSurface::releaseResources()
{
    m_renderer.releaseResources();
}
