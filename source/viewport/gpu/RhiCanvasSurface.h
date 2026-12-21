#pragma once

// ============================================================================
// RhiCanvasSurface - CanvasSurface on QRhiWidget, drawn by RhiMeshRenderer (R3)
// ============================================================================

#include "../CanvasSurface.h"
#include "RhiMeshRenderer.h"

#include <QRhiWidget>

class RhiCanvasSurface final : public QRhiWidget, public CanvasSurface {
public:
    explicit RhiCanvasSurface(QWidget* parent);

    QWidget* widget() override { return this; }
    CanvasRenderer& renderer() override { return m_renderer; }
    void requestFrame() override { update(); }
    void setClearColor(const QColor&) override {}  // the scene carries it
    QString backendName() const override;

protected:
    void initialize(QRhiCommandBuffer* cb) override;
    void render(QRhiCommandBuffer* cb) override;
    void releaseResources() override;

private:
    RhiMeshRenderer m_renderer;
    QString m_device;
};
