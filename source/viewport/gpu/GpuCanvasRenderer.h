#pragma once

// ============================================================================
// GpuCanvasRenderer - CanvasRenderer on QRhi (R3)
// ============================================================================
// Draws paper, patterns, PDF tiles and ink; of the overlays only the lasso
// path. Objects and the other overlays come in R4.
//
// Ink is static vertex buffers per layer, in container units. Pan and zoom only
// change uniforms, except that a layer meshed for a smaller zoom gets a finer
// mesh once the zoom has settled.
//
// A layer with an opacity below 1 is drawn into a texture of its own first, in
// a pass before the main one, so that its strokes don't show through each other.
//
// A layer seen for the first time is meshed in the background and shows its
// paper until then; what a pan may show next is meshed ahead. An edit shows in
// the next frame, always: only the runs it touched are meshed again, at once.
// Without setBackground() everything happens at once.
//
// PDF images come from the PdfTileCache and are kept as long as it keeps them.
// Uploading one takes a slow GPU several milliseconds, so what a pan may show
// next goes up ahead, a piece per frame. While the view moves, that goes for
// what is in view too; standing still, all of it is there in the first frame.
//
// The draw calls below only record: QRhi wants every upload before the render
// pass begins, so endFrame() uploads, begins the pass, draws and ends it.
// ============================================================================

#include "../CanvasRenderer.h"
#include "FrameCache.h"
#include "InkMesh.h"
#include "PatternMesh.h"
#include "SceneBackground.h"

#include <rhi/qrhi.h>

#include <QElapsedTimer>
#include <QFuture>
#include <QHash>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

class GpuCanvasRenderer final : public CanvasRenderer {
public:
    ~GpuCanvasRenderer() override { stopJobs(); }

    /// Allow work in the background. @p wake is called when some is done and a
    /// frame would show it, from another thread, until this is destroyed or
    /// its resources are released.
    void setBackground(std::function<void()> wake) { m_wake = std::move(wake); }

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

    int pendingLayers() const override { return m_pendingLayers; }
    /// Ink is being meshed, for this view or ahead of the next.
    bool isMeshing() const { return !m_jobs.isEmpty(); }
    /// Strokes meshed while a frame waited for them, ever.
    qint64 strokesMeshedInFrames() const { return m_strokesMeshed; }

    void setInkBudget(qint64 bytes) { m_inkBudget = bytes; }  // for tests
    void setRestMs(qint64 ms) { m_restMs = ms; }              // for tests
    static qint64 pdfPiece();  ///< Bytes a frame may upload while the view moves
    /// PDF image bytes uploaded by the last frame.
    qint64 pdfUploaded() const { return m_pdfUploaded; }

    /// Memory held for ink and images, for the benchmark.
    qint64 inkBytes() const { return m_ink.bytes(); }
    qint64 patternBytes() const { return m_patterns.bytes(); }
    qint64 pdfBytes() const { return m_pdf.bytes(); }
    qint64 imageBytes() const
    {
        return m_textures.bytes() + m_pdf.bytes()
            + 4ll * m_apartSize.width() * m_apartSize.height() * qint64(m_apart.size());
    }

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
    /// Runs keep the buffer they were uploaded in: a new layer has one for all,
    /// and each edit adds a small one for the runs it replaced.
    struct InkRun : InkMesh::Run {
        std::shared_ptr<QRhiBuffer> vertices;  ///< Null: nothing to draw
    };
    struct LayerInk {
        quint64 revision = 0;
        size_t exclusion = 0;
        qreal tolerance = 0.0;                 ///< Document units (InkRibbon)
        QVector<VectorStroke> strokes;         ///< What it shows; shares the page's points
        QVector<InkRun> runs;
        int edits = 0;                         ///< Since all of it was meshed
        qint64 bytes = 0;
    };
    /// A whole layer being meshed in the background.
    struct InkJob {
        struct Result {
            InkMesh mesh;
            std::atomic<bool> done{false};
        };
        std::shared_ptr<Result> result;
        QFuture<void> future;
        quint64 revision = 0;
        size_t exclusion = 0;
        qreal tolerance = 0.0;
        QVector<VectorStroke> strokes;
        quint64 frame = 0;                     ///< Last one that wanted it
    };
    struct InkDraw {
        QRhiBuffer* vertices;      ///< Null: blend in what m_apart[placement] holds
        quint32 first;             ///< Vertex, or then the instance
        quint32 count;
        int placement;
        bool translucent;
        QRect clip;                ///< Device pixels
    };
    /// A texture as large as the view, for a layer to be blended in as a whole.
    struct ApartLayer {
        std::unique_ptr<QRhiTexture> texture;
        std::unique_ptr<QRhiTextureRenderTarget> target;
        std::unique_ptr<QRhiShaderResourceBindings> bindings;
        QVector<InkDraw> draws;    ///< This frame's
        quint64 frame = 0;         ///< Last one that used it
    };
    struct Texture {
        std::unique_ptr<QRhiTexture> texture;
        std::unique_ptr<QRhiShaderResourceBindings> bindings;
        int rows = 0;              ///< Uploaded, from the top
    };
    /// A paper template's curves and dots.
    struct Pattern {
        PatternMesh made;                       ///< Without the vertices
        std::shared_ptr<QRhiBuffer> vertices;
    };
    /// One step in drawing the paper templates: @p count of what @p first is
    /// the index of, in m_instances, m_patternDraws or m_images.
    struct PaperStep {
        enum class Kind { Solids, Pattern, Images } kind;
        int first;
        int count;
    };
    struct ImageDraw {
        QRhiShaderResourceBindings* bindings;
        int instance;
        bool opaque;
    };
    struct InkPipelines {
        std::unique_ptr<QRhiGraphicsPipeline> opaque, core, edge, stencilClear;
    };
    struct Pipelines {
        std::unique_ptr<QRhiGraphicsPipeline> flat, solid, image, opaqueImage, layer;
        InkPipelines ink;
        InkPipelines apart;        ///< For the passes of m_apart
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
    void drawImage(const Texture& texture, const SceneImage& image, QVector<ImageDraw>& out);
    bool usesBgra() const;
    Texture newTexture(const QSize& size);
    void uploadRows(Texture& texture, const QPixmap& pixmap, int rows);
    bool preparePdfImage(const QPixmap& pixmap, bool inPieces);
    const CanvasScene& preparePdf(const CanvasScene& scene);
    void preparePdfAhead(const CanvasScene& scene);
    void addPlacements(const CanvasScene& scene);
    void addTemplates(const CanvasScene& scene);
    void addPattern(const CanvasScene& scene, int container, const Pattern& pattern, int item);
    void addLayer(const CanvasScene& scene, int layerIndex, int begin, int end, int& apart);
    QRect addInk(const CanvasScene& scene, int container, int layerIndex, QVector<InkDraw>& out);
    ApartLayer* apartLayer(int index);
    LayerInk* inkOf(const VectorLayer& layer, const QSet<QString>* excluded, bool inView);
    void prepareInk(const CanvasScene& scene);
    LayerInk* storeInk(const VectorLayer& layer, LayerInk ink);
    LayerInk uploadInk(const InkJob& job);
    void updateInk(LayerInk& ink, QVector<VectorStroke> strokes, qreal tolerance);
    std::shared_ptr<QRhiBuffer> uploadVertices(const QVector<InkVertex>& vertices);
    void startJob(const VectorLayer& layer, const QSet<QString>* excluded, qreal tolerance);
    void stopJobs();

    // ----- This frame -----
    RenderTarget m_target;
    QMatrix4x4 m_projection;         ///< Device pixels to clip space
    QColor m_clearColor;
    QRhiResourceUpdateBatch* m_updates = nullptr;
    QVector<Instance> m_instances;
    int m_flatCount = 0;             ///< Instances [0, m_flatCount): opaque paper
    QVector<PaperStep> m_paperSteps; ///< On it: its edges, then the templates
    QVector<InkDraw> m_patternDraws;
    int m_pdfFirst = 0;              ///< In m_images: after those of templates
    int m_borderFirst = 0, m_borderCount = 0;
    QVector<ImageDraw> m_images, m_overlayImages;
    QVector<Placement> m_placements;       ///< One per container, as m_containerPx, then others
    QVector<QRect> m_containerPx;          ///< Whole device pixels
    QVector<InkDraw> m_inkDraws;
    /// Kept until the next frame, even if replaced in this one: Direct3D 11
    /// uploads when the frame is submitted, and would use a freed buffer.
    QVector<std::shared_ptr<QRhiBuffer>> m_uploads;
    // Scratch, for their capacity
    QVector<SolidRect> m_rects, m_paper;
    QVector<SceneImage> m_sceneImages;
    CanvasScene m_shown;             ///< The scene less the PDF images still to upload

    // ----- Motion -----
    QPointF m_pan;                   ///< The last frame's
    QElapsedTimer m_lastMove;        ///< When a frame last showed another view than the one before
    bool m_moving = false;           ///< They keep doing so: not just a jump
    qint64 m_restMs = 100;           ///< Without that for so long, it stands still
    qint64 m_pdfUploaded = 0;        ///< Bytes, this frame
    qint64 m_pdfRoom = 0;            ///< And how many more it may, while the view moves

    // ----- Ink detail -----
    qreal m_zoom = 0.0;              ///< The last frame's until ink is drawn
    bool m_zoomSettled = false;
    bool m_refined = false;          ///< One layer per frame gets a finer mesh
    bool m_needsFrame = false;

    // ----- Work in the background -----
    std::function<void()> m_wake;    ///< Null: everything at once
    QHash<quint64, InkJob> m_jobs;   ///< By VectorLayer::instance()
    quint64 m_frame = 0;
    qint64 m_uploaded = 0;           ///< Ink bytes this frame took from jobs
    qint64 m_meshingNs = 0;          ///< Spent on small new layers this frame
    int m_pendingLayers = 0;
    qint64 m_strokesMeshed = 0;

    // ----- Content caches -----
    /// Two or three screens of content; what is on screen is never evicted.
    qint64 m_inkBudget = 64ll << 20;
    FrameCache<quint64, LayerInk> m_ink;     ///< By VectorLayer::instance()
    FrameCache<quint64, Pattern> m_patterns; ///< By PageBackground::id()
    FrameCache<qint64, Texture> m_textures;  ///< By QPixmap::cacheKey()
    FrameCache<qint64, Texture> m_pdf;       ///< The same, for images of the PdfTileCache
    quint64 m_pdfRemovals = 0;               ///< PdfTileCache::removals() m_pdf is up to date with
    QPixmap m_emptyImage;                    ///< The Mode::Empty message
    QRectF m_emptyTarget;
    QRect m_emptyViewport;                   ///< What m_emptyImage was made for

    // ----- GPU resources, all from m_rhi -----
    QRhi* m_rhi = nullptr;
    std::vector<ApartLayer> m_apart; ///< In use, or lately: one per layer to blend
    QSize m_apartSize;
    std::unique_ptr<QRhiRenderBuffer> m_apartStencil;
    std::unique_ptr<QRhiRenderPassDescriptor> m_apartPass;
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
