#pragma once

// ============================================================================
// RhiMeshRenderer - CanvasRenderer on raw QRhi (R3)
// ============================================================================
// One of the two GPU candidates of the R3 bake-off. R3.4 draws paper and the
// empty-scene message; PDF tiles, patterns and ink come in R3.5, objects and
// overlays in R4.
//
// The draw calls below only record: QRhi wants every upload before the render
// pass begins, so endFrame() uploads, begins the pass, draws and ends it.
// ============================================================================

#include "../CanvasRenderer.h"
#include "PaperRects.h"

#include <rhi/qrhi.h>

#include <memory>

class RhiMeshRenderer final : public CanvasRenderer {
public:
    void beginFrame(const CanvasScene& scene, const RenderTarget& target) override;
    void drawContainers(const CanvasScene& scene) override;
    void drawLiveStroke(const LiveStroke&) override {}   // R3.5 / R4
    void drawOverlays(const OverlayList&) override {}    // R4
    void endFrame() override;

    bool supportsSnapshots() const override { return false; }
    void drawCachedFrame(const SnapshotFrame&) override {}

    void releaseResources() override;

private:
    /// Per-instance data of both pipelines: device pixels, premultiplied.
    struct Instance {
        float rect[4];
        float color[4];
    };

    void ensureResources();
    void addInstance(const QRectF& logicalRect, const QColor& color);
    std::unique_ptr<QRhiGraphicsPipeline> makePipeline(const QString& shader,
                                                       QRhiShaderResourceBindings* srb);

    // ----- This frame -----
    RenderTarget m_target;
    QColor m_clearColor;
    QVector<SolidRect> m_rects;
    QVector<Instance> m_instances;   ///< Solids, then the image if any
    int m_solidCount = 0;
    QImage m_image;                  ///< To upload this frame

    // ----- GPU resources, all from m_rhi -----
    QRhi* m_rhi = nullptr;
    QVector<quint32> m_passFormat;   ///< The render pass the pipelines fit
    bool m_cornersUploaded = false;
    std::unique_ptr<QRhiBuffer> m_corners, m_instanceBuffer, m_uniforms;
    std::unique_ptr<QRhiSampler> m_sampler;
    std::unique_ptr<QRhiTexture> m_texture;
    std::unique_ptr<QRhiShaderResourceBindings> m_solidBindings, m_imageBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_solidPipeline, m_imagePipeline;
};
