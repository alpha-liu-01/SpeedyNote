#pragma once

// ============================================================================
// GpuCanvasSurface - CanvasSurface on QRhiWidget, drawn by GpuCanvasRenderer (R3)
// ============================================================================

#include "../CanvasSurface.h"
#include "GpuCanvasRenderer.h"

#include <QRhiWidget>

class GpuCanvasSurface final : public QRhiWidget, public CanvasSurface {
public:
    explicit GpuCanvasSurface(QWidget* parent);

    QWidget* widget() override { return this; }
    CanvasRenderer& renderer() override { return m_renderer; }
    void requestFrame() override;
    QString backendName() const override;
    QImage grabFrame() override { return grabFramebuffer(); }
    QWindow* frameWindow() override { return window()->windowHandle(); }

protected:
    void initialize(QRhiCommandBuffer* cb) override;
    void render(QRhiCommandBuffer* cb) override;
    void releaseResources() override;

private:
    GpuCanvasRenderer m_renderer;
    QString m_device;
};
