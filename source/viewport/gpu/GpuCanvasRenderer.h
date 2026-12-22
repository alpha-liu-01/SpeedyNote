#pragma once

// ============================================================================
// GpuCanvasRenderer - CanvasRenderer on QRhi (R3)
// ============================================================================
// Draws paper, patterns, PDF tiles and ink; of the overlays only the lasso
// path. Objects and the other overlays come in R4.
//
// Ink is one static vertex buffer per layer, in container units, rebuilt when
// the layer's revision changes. Pan and zoom only change uniforms, except that a
// layer meshed for a smaller zoom gets a finer mesh once the zoom has settled.
//
// The draw calls below only record: QRhi wants every upload before the render
// pass begins, so endFrame() uploads, begins the pass, draws and ends it.
// ============================================================================

#include "../CanvasRenderer.h"
#include "FrameCache.h"
#include "SceneBackground.h"

#include <rhi/qrhi.h>

#include <memory>

class GpuCanvasRenderer final : public CanvasRenderer {
public:
    void beginFrame(const CanvasScene& scene, const RenderTarget& target) override;
    void drawContainers(const CanvasScene& scene) override;
    void drawLiveStroke(const LiveStroke&) override {}   // R4
    void drawOverlays(const OverlayList& overlays) override;
    void endFrame() override;

    bool supportsSnapshots() const override { return false; }
    void drawCachedFrame(const SnapshotFrame&) override {}

    void releaseResources() override;

    /// The last frame left something to improve: draw another.
    bool needsFrame() const { return m_needsFrame; }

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
        float unit[2];        ///< Clip space per container unit
        float origin[2];      ///< Clip space
        float pixel[2];       ///< Clip space per device pixel
        float pixelsPerUnit;
        float padding;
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
        qreal tolerance = 0.0;                 ///< Document units (InkRibbon)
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
        bool opaque;
    };
    struct Pipelines {
        std::unique_ptr<QRhiGraphicsPipeline> flat, solid, image, opaqueImage, ink, inkCore,
            inkEdge, stencilClear;
    };

    void ensureResources();
    QRhiShaderResourceBinding projectionBinding() const;
    bool ensurePipelines();
    void ensureDynamicBuffer(std::unique_ptr<QRhiBuffer>& buffer, QRhiBuffer::UsageFlags usage,
                             quint32 bytes);
    QRhiResourceUpdateBatch* updates();
    void addPaper(const QVector<SolidRect>& rects);
    void addSolids(const QVector<SolidRect>& rects);
    void addImage(const SceneImage& image, QVector<ImageDraw>& out);
    void addInk(const CanvasScene& scene, const SceneContainer& sc, int layerIndex, bool lassoLayer,
                int placement);
    LayerInk buildInk(const VectorLayer& layer, const QSet<QString>* excluded, qreal tolerance);

    // ----- This frame -----
    RenderTarget m_target;
    QMatrix4x4 m_projection;         ///< Device pixels to clip space
    QColor m_clearColor;
    QRhiResourceUpdateBatch* m_updates = nullptr;
    QVector<Instance> m_instances;
    int m_flatCount = 0;             ///< Instances [0, m_flatCount): opaque paper
    int m_paperCount = 0;            ///< Up to here: its edges and the patterns
    int m_borderFirst = 0, m_borderCount = 0;
    QVector<ImageDraw> m_images, m_overlayImages;
    QVector<Placement> m_placements;
    QVector<InkDraw> m_inkDraws;
    // Scratch, for their capacity
    QVector<SolidRect> m_rects, m_paper;
    QVector<PatternLine> m_lines;
    QVector<SceneImage> m_sceneImages;

    // ----- Ink detail -----
    qreal m_zoom = 0.0;              ///< The last frame's until ink is drawn
    bool m_zoomSettled = false;
    bool m_refined = false;          ///< One layer per frame gets a finer mesh
    bool m_needsFrame = false;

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
