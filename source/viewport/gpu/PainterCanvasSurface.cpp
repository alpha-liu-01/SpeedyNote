// ============================================================================
// PainterCanvasSurface - Implementation
// ============================================================================

#include "PainterCanvasSurface.h"

#include <rhi/qrhi.h>

PainterCanvasSurface::PainterCanvasSurface(QWidget* parent)
    : QCanvasPainterWidget(parent)
{
    // Viewports in one window share images and cached paths.
    setSharedPainter(true);
    connect(this, &QRhiWidget::renderFailed, this, [this] {
        if (onFailed) {
            onFailed();
        }
    });
}

void PainterCanvasSurface::setClearColor(const QColor& color)
{
    setFillColor(color);
    m_renderer.setClearColor(color);
}

QString PainterCanvasSurface::backendName() const
{
    return m_device.isEmpty() ? QStringLiteral("Canvas Painter")
                              : QStringLiteral("Canvas Painter / %1").arg(m_device);
}

void PainterCanvasSurface::initializeResources(QCanvasPainter*)
{
    m_device = QStringLiteral("%1 / %2").arg(QLatin1String(rhi()->backendName()),
                                             QString::fromUtf8(rhi()->driverInfo().deviceName));
}

void PainterCanvasSurface::paint(QCanvasPainter* painter)
{
    if (!onFrame) {
        return;
    }
    RenderTarget target;
    target.rhi = rhi();
    target.painter = painter;
    target.dpr = devicePixelRatioF();
    onFrame(target);
}

void PainterCanvasSurface::graphicsResourcesInvalidated()
{
    m_renderer.releaseResources();
}
