#pragma once

// ============================================================================
// CanvasPainterRenderer - CanvasRenderer on Qt Canvas Painter (R3)
// ============================================================================
// The other GPU candidate of the R3 bake-off, with the same scope as
// RhiMeshRenderer. The caller begins and ends the paint (QCanvasPainterWidget,
// or the test harness); this draws in logical pixels.
// ============================================================================

#include "../CanvasRenderer.h"
#include "PaperRects.h"

#include <QCanvasImage>

class CanvasPainterRenderer final : public CanvasRenderer {
public:
    void beginFrame(const CanvasScene& scene, const RenderTarget& target) override;
    void drawContainers(const CanvasScene& scene) override;
    void drawLiveStroke(const LiveStroke&) override {}   // R3.5 / R4
    void drawOverlays(const OverlayList&) override {}    // R4
    void endFrame() override;

    bool supportsSnapshots() const override { return false; }
    void drawCachedFrame(const SnapshotFrame&) override {}

    void releaseResources() override;

    /// The colour the caller clears to. When it is not the scene's background,
    /// the frame starts with a fill.
    void setClearColor(const QColor& color) { m_clearColor = color; }

private:
    QCanvasPainter* m_painter = nullptr;  ///< Valid between beginFrame and endFrame
    QColor m_clearColor;
    QVector<SolidRect> m_rects;
    QCanvasImage m_emptyImage;
    QRectF m_emptyTarget;
    QRect m_emptyViewport;                ///< What m_emptyImage was made for
};
