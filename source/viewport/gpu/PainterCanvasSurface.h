#pragma once

// ============================================================================
// PainterCanvasSurface - CanvasSurface on QCanvasPainterWidget (R3)
// ============================================================================

#include "../CanvasSurface.h"
#include "CanvasPainterRenderer.h"

#include <QCanvasPainterWidget>

class PainterCanvasSurface final : public QCanvasPainterWidget, public CanvasSurface {
public:
    explicit PainterCanvasSurface(QWidget* parent);

    QWidget* widget() override { return this; }
    CanvasRenderer& renderer() override { return m_renderer; }
    void requestFrame() override { update(); }
    void setClearColor(const QColor& color) override;
    QString backendName() const override;

protected:
    void initializeResources(QCanvasPainter* painter) override;
    void paint(QCanvasPainter* painter) override;
    void graphicsResourcesInvalidated() override;

private:
    CanvasPainterRenderer m_renderer;
    QString m_device;
};
