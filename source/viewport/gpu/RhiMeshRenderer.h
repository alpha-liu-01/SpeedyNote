#pragma once

// ============================================================================
// RhiMeshRenderer - CanvasRenderer on raw QRhi (R3)
// ============================================================================
// One of the two GPU candidates of the R3 bake-off. Draws paper, patterns, PDF
// tiles and ink; of the overlays only the lasso path. Objects and the other
// overlays come in R4.
//
// Ink is one static vertex buffer per layer, in container units, rebuilt when
// the layer's revision changes. Pan and zoom only change uniforms.
//
// The draw calls below only record: QRhi wants every upload before the render
// pass begins, so endFrame() uploads, begins the pass, draws and ends it.
// ============================================================================

#include "../CanvasRenderer.h"
#include "FrameCache.h"
#include "SceneBackground.h"

#include <rhi/qrhi.h>

#include <memory>

class RhiMeshRenderer final : public CanvasRenderer {
public:
    void beginFrame(const CanvasScene& scene, const RenderTarget& target) override;
    void drawContainers(const CanvasScene& scene) override;
    void drawLiveStroke(const LiveStroke&) override {}   // R4
    void drawOverlays(const OverlayList& overlays) override;
    void endFrame() override;

    bool supportsSnapshots() const override { return false; }
    void drawCachedFrame(const SnapshotFrame&) override {}

    void releaseResources() override;

    /// Memory held for ink and images, for the benchmark.
    qint64 inkBytes() const { return m_ink.bytes(); }
    qint64 imageBytes() const { return m_textures.bytes(); }

private:
    /// Per-instance data of rectangles and images, in device pixels. For
    /// images, color holds the source rect.
    struct Instance {
        float rect[4];
        float color[4];
    };
    /// Where one container's ink goes (std140, see ink.vert).
    struct Placement {
        float mvp[16];
        float place[4];
    };
    /// Part of a layer that is drawn or culled as one.
    struct InkRun {
        quint32 first = 0;
        quint32 count = 0;
        QRectF bounds;             ///< Container units
        bool translucent = false;  ///< A single stroke
    };
    struct LayerInk {
        quint64 revision = 0;
        size_t exclusion = 0;
        std::unique_ptr<QRhiBuffer> vertices;  ///< Null: nothing to draw
        QVector<InkRun> runs;
    };
    struct InkDraw {
        QRhiBuffer* vertices;
        quint32 first;
        quint32 count;
        int placement;
        bool translucent;
    };
    struct Texture {
        std::unique_ptr<QRhiTexture> texture;
        std::unique_ptr<QRhiShaderResourceBindings> bindings;
    };
    struct ImageDraw {
        QRhiShaderResourceBindings* bindings;
        int instance;
    };
    struct Pipelines {
        std::unique_ptr<QRhiGraphicsPipeline> solid, image, ink, inkCore, inkEdge, stencilClear;
    };

    void ensureResources();
    bool ensurePipelines();
    void ensureDynamicBuffer(std::unique_ptr<QRhiBuffer>& buffer, QRhiBuffer::UsageFlags usage,
                             quint32 bytes);
    QRhiResourceUpdateBatch* updates();
    void addSolids(const QVector<SolidRect>& rects);
    void addImage(const SceneImage& image, QVector<ImageDraw>& out);
    void addInk(const CanvasScene& scene, const SceneContainer& sc, int layerIndex, bool lassoLayer,
                int placement);
    LayerInk buildInk(const VectorLayer& layer, const QSet<QString>* excluded);

    // ----- This frame -----
    RenderTarget m_target;
    QMatrix4x4 m_projection;         ///< Device pixels to clip space
    QColor m_clearColor;
    QRhiResourceUpdateBatch* m_updates = nullptr;
    QVector<Instance> m_instances;
    int m_paperCount = 0;            ///< Instances [0, m_paperCount): paper and patterns
    int m_borderFirst = 0, m_borderCount = 0;
    QVector<ImageDraw> m_images, m_overlayImages;
    QVector<Placement> m_placements;
    QVector<InkDraw> m_inkDraws;
    // Scratch, for their capacity
    QVector<SolidRect> m_rects;
    QVector<PatternLine> m_lines;
    QVector<SceneImage> m_sceneImages;

    // ----- Content caches -----
    FrameCache<const VectorLayer*, LayerInk> m_ink;
    FrameCache<qint64, Texture> m_textures;  ///< By QPixmap::cacheKey()
    QPixmap m_emptyImage;                    ///< The Mode::Empty message
    QRectF m_emptyTarget;
    QRect m_emptyViewport;                   ///< What m_emptyImage was made for

    // ----- GPU resources, all from m_rhi -----
    QRhi* m_rhi = nullptr;
    QVector<quint32> m_passFormat;   ///< The render pass the pipelines fit
    int m_passSamples = 0;
    bool m_cornersUploaded = false;
    bool m_failed = false;           ///< A pipeline could not be created
    std::unique_ptr<QRhiBuffer> m_corners, m_instanceBuffer, m_uniforms, m_placementBuffer;
    std::unique_ptr<QRhiSampler> m_sampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_solidBindings, m_inkBindings;
    std::unique_ptr<QRhiShaderResourceBindings> m_imageLayout;  ///< Never drawn with
    std::unique_ptr<QRhiTexture> m_layoutTexture;
    Pipelines m_pipelines;
};
