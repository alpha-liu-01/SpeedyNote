#pragma once

// ============================================================================
// QPainterCanvasRenderer - the CPU CanvasRenderer (R1 Phase 3)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// DocumentViewport's drawing code, moved here unchanged: pages (paper,
// background, PDF plan, layers by tier, objects by affinity), the edgeless tile
// passes, snapshot frames and overlay items.
// ============================================================================

#include "CanvasRenderer.h"

#include <QPainter>

class QPainterCanvasRenderer final : public CanvasRenderer {
public:
    void beginFrame(const CanvasScene& scene, const RenderTarget& target) override;
    void drawContainers(const CanvasScene& scene) override;
    void drawLiveStroke(const LiveStroke& stroke) override;
    void drawOverlays(const OverlayList& overlays) override;
    void endFrame() override;

    bool supportsSnapshots() const override { return true; }
    void drawCachedFrame(const SnapshotFrame& frame) override;

    /// Draw one overlay item onto @p painter in its current space. Also used
    /// for the container and document overlay lists.
    static void drawItem(QPainter& painter, const OverlayItem& item);

private:
    void drawPage(const CanvasScene& scene, const SceneContainer& sc);
    void drawPdfPlan(const SceneContainer& sc);
    void drawMap(const CanvasScene& scene);
    void drawEdgeless(const CanvasScene& scene);
    void drawEdgelessObjects(const CanvasScene& scene, int affinity);
    void drawTileLayer(const CanvasScene& scene, const SceneContainer& sc, int layerIdx);
    void drawStrokes(const CanvasScene& scene, const SceneContainer& sc, VectorLayer* layer, bool isLassoSource);
    void fillBackgroundAround(const QRectF& coveredLogical);

    QPainter m_painter;
    const CanvasScene* m_scene = nullptr;  ///< Valid between beginFrame and endFrame
};
