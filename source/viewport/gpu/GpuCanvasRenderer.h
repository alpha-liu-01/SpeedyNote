#pragma once

// ============================================================================
// GpuCanvasRenderer - CanvasRenderer on QRhi (R3)
// ============================================================================
// Draws paper, patterns, PDF tiles, ink, objects and overlays.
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
// The stroke being drawn is meshed as it grows (LiveInkMesh). Its settled part is
// in a buffer that is only appended to; each frame writes the last few points.
//
// PDF images come from the PdfTileCache and are kept as long as it keeps them.
// Uploading one takes a slow GPU several milliseconds, so what a pan may show
// next goes up ahead, a piece per frame. While the view moves, that goes for
// what is in view too; standing still, all of it is there in the first frame.
//
// Text boxes are drawn by QPainter into textures, images are uploaded
// (GpuCanvasPictures.cpp); both follow the same rules: new ones come from the
// background, an edited one is there at once.
//
// Overlays are in GpuCanvasOverlays.cpp.
//
// The draw calls below only record: QRhi wants every upload before the render
// pass begins, so endFrame() uploads, begins the pass, draws and ends it.
// ============================================================================

#include "../CanvasRenderer.h"
#include "FrameCache.h"
#include "InkMesh.h"
#include "LiveInkMesh.h"
#include "PatternMesh.h"
#include "PictureSource.h"
#include "SceneBackground.h"

#include <rhi/qrhi.h>

#include <QElapsedTimer>
#include <QFuture>
#include <QHash>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <utility>
#include <vector>

class InsertedObject;
class LinkObject;

class GpuCanvasRenderer final : public CanvasRenderer {
public:
    GpuCanvasRenderer();
    ~GpuCanvasRenderer() override;

    /// Allow work in the background. @p wake is called when some is done and a
    /// frame would show it, from another thread, until this is destroyed or
    /// its resources are released.
    void setBackground(std::function<void()> wake) { m_wake = std::move(wake); }

    void beginFrame(const CanvasScene& scene, const RenderTarget& target) override;
    void drawContainers(const CanvasScene& scene) override;
    void drawLiveStroke(const LiveStroke& stroke) override;
    void drawOverlays(const OverlayList& overlays) override;
    void endFrame() override;
    /// What is around the pages.
    QColor clearColor() const { return m_clearColor; }

    bool supportsSnapshots() const override { return false; }
    bool wantsOverlayPixmaps() const override { return false; }
    void drawCachedFrame(const SnapshotFrame&) override {}

    void releaseResources() override;
    void trimToView() override;
    /// The GPU does not take the shaders: nothing would show.
    bool failed() const { return m_failed; }
    void setFailed() { m_failed = true; }  // for tests

    /// The last frame left something to improve: draw another.
    bool needsFrame() const { return m_needsFrame; }

    int pendingLayers() const override { return m_pendingLayers; }
    qint64 inkVertices() const override { return m_inkVertices; }
    /// Ink is being meshed, for this view or ahead of the next.
    bool isMeshing() const { return !m_jobs.isEmpty(); }
    /// Strokes meshed while a frame waited for them, ever.
    qint64 strokesMeshedInFrames() const { return m_strokesMeshed; }

    /// Bytes of the stroke being drawn that the last frame uploaded.
    qint64 liveUploaded() const { return m_liveUploaded; }

    void setInkBudget(qint64 bytes) { m_inkBudget = bytes; }  // for tests
    void setFloatInk() { m_forceFloatInk = true; }  // for tests, before the first frame
    void setRestMs(qint64 ms) { m_restMs = ms; }              // for tests
    static qint64 pdfPiece();  ///< Bytes a frame may upload while the view moves
    /// PDF image bytes uploaded by the last frame.
    qint64 pdfUploaded() const { return m_pdfUploaded; }
    /// The same for objects.
    qint64 picturesUploaded() const { return m_picturesUploaded; }
    /// Pieces of objects drawn by QPainter, or images scaled, while a frame
    /// waited, ever.
    qint64 picturesMadeInFrames() const { return m_picturesMade; }
    /// Objects are being drawn, for this view or ahead of the next.
    bool isPainting() const { return !m_pictureJobs.isEmpty(); }
    void setPictureBudget(qint64 bytes) { m_pictureBudget = bytes; }  // for tests
    void setEditNs(qint64 ns) { m_editNs = ns; }                      // for tests

    /// Memory held for ink and images, for the benchmark.
    qint64 inkBytes() const { return m_ink.bytes(); }
    qint64 patternBytes() const { return m_patterns.bytes(); }
    qint64 pdfBytes() const { return m_pdf.bytes(); }
    qint64 pictureBytes() const { return m_pictures.bytes(); }
    qint64 textureBytes() const { return m_textures.bytes(); }
    qint64 imageBytes() const
    {
        return m_textures.bytes() + m_pdf.bytes() + m_pictures.bytes()
            + 4ll * m_apartSize.width() * m_apartSize.height() * qint64(m_apart.size());
    }
    qint64 gpuBytes() const override { return inkBytes() + patternBytes() + imageBytes(); }

private:
    /// Rectangles and images, in device pixels. For images, color holds the
    /// source rect. Uploaded once for each corner: with instanced draws a
    /// Mali-T860 takes 15 us per rectangle, however small.
    struct Instance {
        float rect[4];
        float color[4];
    };
    /// A box in any direction, its outline or a dashed line, in device pixels:
    /// takes the place of two instances (see shape.vert).
    struct Shape {
        float centre[2];
        float along[2];       ///< Direction of its length
        float half[2];        ///< Its length and width
        float radius;         ///< Of its corners
        float outline;        ///< Half the width of the line around it; 0: filled
        float color[4];
        float dash[3];        ///< Period, length and where it starts in that; 0: solid
        float hardEnds;       ///< 1: the start, 2: the end, 3: both
    };
    /// Where one container's ink goes (std140, see ink.vert).
    struct Placement {
        float unit[2];        ///< Clip space per container unit; turned: see inkturned.vert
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
        bool darkened = false;                 ///< In the colours of PaperLook::turned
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
        bool darkened = false;
        quint64 frame = 0;                     ///< Last one that wanted it
    };
    struct InkDraw {
        QRhiBuffer* vertices;      ///< Null: blend in what m_apart[placement] holds
        quint32 first;             ///< Vertex, or then the instance
        quint32 count;
        int placement;
        bool translucent;
        QRect clip;                ///< Device pixels
        bool turned = false;       ///< Its placement is for inkturned.vert
        bool goesOn = false;       ///< The next one is more of the same stroke
    };
    /// The stroke being drawn.
    struct LiveInk {
        LiveInkMesh mesh;
        std::shared_ptr<QRhiBuffer> settled;  ///< Room for more than there is
        int uploaded = 0;                     ///< Vertices in it
        int starts = -1;                      ///< The mesh's, that they are from
        quint64 frame = 0;                    ///< Last one that had it
    };
    /// Selected strokes with their points changed, where the shader can't do it.
    struct SelectedPoints {
        QVector<VectorStroke> from, strokes;
        QTransform points;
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
        int rows = 0;              ///< Uploaded so far, from the top
    };
    /// A paper template's curves and dots, or the dotted lines of a highlight.
    struct Pattern {
        PatternMesh made;                       ///< Without the vertices
        std::shared_ptr<QRhiBuffer> vertices;
        size_t content = 0;                     ///< Highlights: pictureKey()
    };
    /// One step in drawing the frame: @p count of what @p first is the index
    /// of, in m_instances (shapes: two each), m_inkDraws or m_images.
    struct Step {
        enum class Kind { Solids, Shapes, Ink, Images } kind;
        int first;
        int count;
    };
    struct ImageDraw {
        enum class Kind { Plain, Opaque, Turned } kind;
        QRhiShaderResourceBindings* bindings;
        int instance;              ///< Turned: two each, see picture.vert
    };

    // ----- Pictures (GpuCanvasPictures.cpp) -----
    struct PictureCell {
        Texture texture;
        QImage pixels;             ///< Null once the texture has them all
        quint64 frame = 0;         ///< Last one that showed it

        bool ready() const { return texture.texture && pixels.isNull(); }
    };
    struct PictureCells {
        PictureLevel level;
        std::map<std::pair<int, int>, PictureCell> cells;  ///< By row and column

        const PictureCell* ready(QPoint at) const
        {
            const auto it = cells.find({at.y(), at.x()});
            return it != cells.end() && it->second.ready() ? &it->second : nullptr;
        }
        bool has(QPoint at) const { return cells.count({at.y(), at.x()}) > 0; }
    };
    /// Pieces of a picture being drawn in the background.
    struct PictureJob {
        struct Piece {
            PictureLevel level;
            QPoint at;
            QImage pixels;
        };
        QVector<Piece> pieces;
        bool outgrown = false;     ///< Nothing drawn: its layout needs another size
        std::atomic<bool> done{false};
    };
    struct RunningPictures {
        std::shared_ptr<PictureJob> job;
        QFuture<void> future;
    };
    struct Picture {
        size_t content = 0;        ///< What it shows, as InsertedObject::pictureKey()
        /// Shown. The cells lie over the whole, which fills in for missing ones.
        PictureCells whole, cells;
        /// The same at the scale of the current zoom, until it can take over.
        PictureCells nextWhole, nextCells;
        std::shared_ptr<PictureJob> job;
        quint64 seen = 0;          ///< Last frame that had it in view
        /// Images: the sharpest cells wanted in this frame and the one before.
        /// Several objects can show the same image, each at its own size.
        qreal wanted = 0.0, wantedBefore = 0.0;
        /// Painted ones that change with every frame: see editScale().
        QElapsedTimer edited;
        qreal editScale = 0.0, nsPerPixel = 0.0;
    };
    struct PictureRequest {
        quint64 key = 0;
        size_t content = 0;
        PictureLevels levels;      ///< At @p scale; preparePicture() may settle for others
        qreal scale = 0.0;         ///< Pixels per unit on the screen
        QRectF seen;               ///< In the picture's units; null: only prepared
        bool image = false;        ///< Then the key is that of its size, too
        const InsertedObject* object = nullptr;
        bool suppressText = false;
        bool lifted = false;       ///< It is dragged or resized
        std::shared_ptr<const PageBackground> paper;  ///< Or this one's item:
        int item = 0;
    };
    /// Where a picture goes, in device pixels.
    struct PicturePlace {
        QPointF topLeft;           ///< Where its units begin, before it is turned
        QSizeF perUnit;
        qreal rotation = 0.0;      ///< Degrees, around
        QPointF centre;
        bool opaque = false;
        QRectF clip;               ///< Units, null: none
    };
    struct InkPipelines {
        std::unique_ptr<QRhiGraphicsPipeline> opaque, core, edge, stencilClear;
    };
    struct Pipelines {
        std::unique_ptr<QRhiGraphicsPipeline> flat, solid, shape, image, opaqueImage, turnedImage,
            layer;
        InkPipelines ink, turnedInk;
        InkPipelines apart;        ///< For the passes of m_apart
    };

    void ensureResources();
    QRhiShaderResourceBinding projectionBinding() const;
    bool ensurePipelines();
    void ensureCorners(int rects);
    void expandInstances();
    void ensureDynamicBuffer(std::unique_ptr<QRhiBuffer>& buffer, QRhiBuffer::UsageFlags usage,
                             quint32 bytes);
    QRhiResourceUpdateBatch* updates();
    void addPaper(const QVector<SolidRect>& rects);
    void addSolids(const QVector<SolidRect>& rects);
    void addImage(const SceneImage& image, QVector<ImageDraw>& out);
    void drawImage(const Texture& texture, const SceneImage& image, QVector<ImageDraw>& out);
    bool usesBgra() const;
    Texture newTexture(const QSize& size);
    void uploadRows(Texture& texture, QImage pixels, int rows);
    void addStep(Step::Kind kind, int first, int count);
    void addSolidStep();
    bool preparePdfImage(const QPixmap& pixmap, bool inPieces);
    void addMap(const CanvasScene& scene);
    const CanvasScene& preparePdf(const CanvasScene& scene);
    void preparePdfAhead(const CanvasScene& scene);
    void addPlacements(const CanvasScene& scene);
    void addTemplates(const CanvasScene& scene);
    void addPattern(const CanvasScene& scene, int container, const Pattern& pattern, int item);
    void addLayer(const CanvasScene& scene, int layerIndex, int begin, int end, int& apart);
    QRect addInk(const CanvasScene& scene, int container, int layerIndex, QVector<InkDraw>& out);
    ApartLayer* apartLayer(int index);
    void addObjects(const CanvasScene& scene, int affinity, int begin, int end);
    void addObject(const InsertedObject& stored, bool darkened, const QPointF& origin, qreal scale,
                   bool suppressText, bool lifted);
    void addLiftedObject(const OverlayItem& item, const QTransform& toPixels);
    void addLink(const LinkObject& link, const QPointF& origin, qreal scale);
    void addPainted(const CanvasScene& scene, int container,
                    const std::shared_ptr<const PageBackground>& paper, int item);
    void showPicture(PictureRequest& request, PicturePlace place, qreal scale);
    PictureRequest requestFor(const InsertedObject& object, qreal scale,
                              const QPointF& origin) const;
    static PictureSource sourceOf(const PictureRequest& request, const InsertedObject* object);
    const Picture* preparePicture(PictureRequest& request);
    qreal editScale(const Picture& picture, const PictureRequest& request) const;
    void takePieces(Picture& picture, PictureJob& job);
    void startPictureJob(Picture& picture, const PictureRequest& request,
                         QVector<PictureJob::Piece> pieces);
    bool uploadPicture(PictureCell& cell, bool ahead);
    void retire(PictureCells& cells);
    const PictureCells* standIn(const PictureRequest& request);
    void drawPicture(const PictureCells& whole, const PictureCells& cells,
                     const PictureRequest& request, const PicturePlace& place);
    void preparePicturesAhead(const CanvasScene& scene);

    // ----- Overlays (GpuCanvasOverlays.cpp) -----
    /// The key of selected strokes in m_ink and m_jobs, where the others are
    /// VectorLayer::instance().
    static constexpr quint64 kSelectionKey = ~quint64(0);
    static constexpr quint64 kLinesKey = kSelectionKey - 1;
    void keepSelectedInk(bool selected);
    void addShape(const Shape& shape);
    static Shape shapeOf(const QPointF& centre, const QPointF& along, qreal halfLength,
                         qreal halfWidth, const QColor& color, qreal opacity);
    void addLine(const QPolygonF& points, bool closed, const QPen& pen, qreal scale, qreal opacity);
    void addBox(const QRectF& box, const QTransform& t, qreal radius, const QColor& color,
                qreal opacity);
    void addOverlays(const OverlayList& items, int begin, int end, const QTransform& toPixels);
    bool addShapes(const OverlayItem& item, const QTransform& t);
    void addLabel(const OverlayItem& item, const QTransform& t);
    const LayerInk* overlayInk(quint64 key, const QVector<VectorStroke>& strokes, qreal tolerance, bool darkened);
    void addSelectedStrokes(const OverlayItem& item, const QTransform& toPixels);
    void addLines(const OverlayItem& item, const QTransform& toPixels);
    void addGrowingInk(LiveInk& ink, std::unique_ptr<QRhiBuffer>& tailBuffer,
                       const VectorStroke& stroke, const QPointF& base, qreal tolerance,
                       int placement);

    qreal inkTolerance(qreal pixelsPerUnit) const;
    Placement placementAt(const QPointF& originPx, qreal pixelsPerUnit) const;
    LayerInk* inkOf(const VectorLayer& layer, const QSet<QString>* excluded, bool inView, bool darkened);
    void prepareInk(const CanvasScene& scene);
    LayerInk* storeInk(const VectorLayer& layer, LayerInk ink);
    LayerInk uploadInk(const InkJob& job);
    void updateInk(LayerInk& ink, QVector<VectorStroke> strokes, qreal tolerance);
    std::shared_ptr<QRhiBuffer> uploadVertices(const QVector<InkVertex>& vertices);
    /// Bytes that @p vertices of ink take on the GPU.
    quint32 inkSize(qsizetype vertices) const
    {
        return quint32(vertices * (m_floatInk ? sizeof(FloatInkVertex) : sizeof(InkVertex)));
    }
    void writeInk(QRhiBuffer* buffer, qsizetype at, const InkVertex* vertices, qsizetype count);
    void startJob(const VectorLayer& layer, const QSet<QString>* excluded, qreal tolerance, bool darkened);
    void startJob(quint64 key, quint64 revision, size_t exclusion, QVector<VectorStroke> strokes,
                  qreal tolerance, bool darkened);
    void stopJobs();

    /// Bind, set and draw what endFrame() has uploaded: the layers of their own
    /// (@p apart) and the frame.
    void record(QRhiResourceUpdateBatch* batch, bool apart, bool frame);
    void afterFrame();
    /// The canvas, in device pixels: all of the target, or its part of it.
    QSize viewPixels() const
    {
        return m_target.part.isEmpty() ? m_target.rt->pixelSize() : m_target.part.size();
    }

    // ----- This frame -----
    RenderTarget m_target;
    bool m_ready = false;            ///< There are pipelines
    int m_fullRect = 0;              ///< An instance that covers everything
    QMatrix4x4 m_projection;         ///< Device pixels to clip space
    QColor m_clearColor;
    QRhiResourceUpdateBatch* m_updates = nullptr;
    QVector<Instance> m_instances;
    int m_flatCount = 0;             ///< Instances [0, m_flatCount): opaque paper
    QVector<Step> m_steps;           ///< Everything on it, in order
    QVector<ImageDraw> m_images;
    QVector<Placement> m_placements;       ///< One per container, as m_containerPx, then others
    QVector<QRect> m_containerPx;          ///< Whole device pixels
    QVector<InkDraw> m_inkDraws;
    /// Kept until the next frame, even if replaced in this one: Direct3D 11
    /// uploads when the frame is submitted, and would use a freed buffer.
    QVector<std::shared_ptr<QRhiBuffer>> m_uploads;
    std::vector<Texture> m_retired;  ///< The same for textures of pictures
    // Scratch, for their capacity
    QVector<SolidRect> m_rects, m_paper;
    QVector<SceneImage> m_sceneImages;
    QVector<QPointF> m_linePoints;
    QVector<Instance> m_expanded;    ///< m_instances, as they are uploaded
    size_t m_exclusion = 0;          ///< Of the strokes the scene leaves out: a key for them
    CanvasScene m_shown;             ///< The scene less the PDF images still to upload

    // ----- Motion -----
    QPointF m_pan;                   ///< The last frame's
    bool m_edgeless = false;
    bool m_afterTiles = false;       ///< The first frame of a map, after one of its tiles
    /// Until the end of the frame, for preparePicturesAhead().
    const CanvasScene* m_picturesAheadOf = nullptr;
    QElapsedTimer m_lastMove;        ///< When a frame last showed another view than the one before
    bool m_moving = false;           ///< They keep doing so: not just a jump
    qint64 m_restMs = 100;           ///< Without that for so long, it stands still
    qint64 m_editNs = 4'000'000;     ///< For painting a text box that is resized, per frame
    qint64 m_pdfUploaded = 0;        ///< Bytes, this frame
    bool m_picturesWait = false;     ///< There are some with nothing to show that wait for room,
    bool m_picturesWaited = false;   ///< and in the frame before
    qint64 m_uploadRoom = 0;         ///< And how many more it may, while the view moves
    qint64 m_picturesUploaded = 0;
    qint64 m_pictureRoom = 0;        ///< For objects in view, standing still

    // ----- Ink detail -----
    qreal m_zoom = 0.0;              ///< The last frame's until ink is drawn
    bool m_zoomSettled = false;
    QElapsedTimer m_lastZoom;        ///< As m_lastMove
    bool m_zooming = false;          ///< As m_moving; never without a background
    bool m_refined = false;          ///< One layer per frame gets a finer mesh
    bool m_needsFrame = false;

    // ----- Work in the background -----
    std::function<void()> m_wake;    ///< Null: everything at once
    QHash<quint64, InkJob> m_jobs;   ///< By VectorLayer::instance()
    quint64 m_frame = 0;
    qint64 m_uploaded = 0;           ///< Ink bytes this frame took from jobs
    qint64 m_meshingNs = 0;          ///< Spent on small new layers and objects this frame
    QVector<RunningPictures> m_pictureJobs;
    qint64 m_picturesMade = 0;
    int m_pendingLayers = 0;
    qint64 m_strokesMeshed = 0;
    qint64 m_liveUploaded = 0;
    qint64 m_inkVertices = 0;

    // ----- Content caches -----
    /// The limits are for all canvases of the app together: what this one may have of @p limit
    /// now. With two panes, each can count on half of it, and has more while the other needs less.
    qint64 roomIn(qint64 limit, qint64 (GpuCanvasRenderer::*held)() const) const;
    /// Two or three screens of content; what is on screen is never evicted.
    qint64 m_inkBudget = 64ll << 20;
    FrameCache<quint64, LayerInk> m_ink;     ///< By VectorLayer::instance()
    FrameCache<quint64, Pattern> m_patterns; ///< By PageBackground::id()
    FrameCache<qint64, Texture> m_textures;  ///< By QPixmap::cacheKey()
    FrameCache<qint64, Texture> m_pdf;       ///< The same, for images of the PdfTileCache
    qint64 m_pictureBudget = 96ll << 20;
    FrameCache<quint64, Picture> m_pictures; ///< See requestFor()
    FrameCache<size_t, QPixmap> m_labels;    ///< Text over the canvas, in m_textures too
    SelectedPoints m_selectedPoints;
    LiveInk m_live;
    LiveInk m_growingLine;                   ///< The same, of an overlay's lines
    quint64 m_linesFrame = 0;                ///< Last one that had any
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
    /// Rectangles that m_corners and m_cornerIndices are for. More than fit
    /// 16-bit indices take several draws.
    int m_cornersFor = 0;
    /// One less than fit, as the largest index means something else to OpenGL.
    static constexpr int kMostCorners = 16383;
    bool m_failed = false;           ///< A pipeline could not be created
    bool m_floatInk = false;         ///< Ink is uploaded as FloatInkVertex
    bool m_forceFloatInk = false;
    std::unique_ptr<QRhiBuffer> m_corners, m_cornerIndices, m_instanceBuffer, m_uniforms, m_placementBuffer,
        m_liveTail, m_lineTail;
    std::unique_ptr<QRhiSampler> m_sampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_solidBindings, m_inkBindings;
    std::unique_ptr<QRhiShaderResourceBindings> m_imageLayout;  ///< Never drawn with
    std::unique_ptr<QRhiTexture> m_layoutTexture;
    Pipelines m_pipelines;
};
