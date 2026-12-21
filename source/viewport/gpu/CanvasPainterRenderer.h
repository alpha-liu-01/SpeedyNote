#pragma once

// ============================================================================
// CanvasPainterRenderer - CanvasRenderer on Qt Canvas Painter (R3)
// ============================================================================
// The other GPU candidate of the R3 bake-off, with the same scope as
// RhiMeshRenderer. The caller begins and ends the paint (QCanvasPainterWidget,
// or the test harness); this draws in logical pixels.
//
// Ink is one path per run of strokes, in container units, cached in one path
// group per layer. The cached geometry includes the antialiased edge, which
// scales with the zoom, so it is rebuilt when the zoom has moved too far from
// the one it was made for. SPEEDYNOTE_PAINTER_NOCACHE=1 draws without the
// cache (Q3.2 B): tessellated again every frame, always at the right zoom.
//
// Everything is drawn with small custom brush shaders. The built-in fragment
// shader handles every brush type in one program, and one full-screen fill
// with it already misses 60 fps on a Mali-T860.
// SPEEDYNOTE_PAINTER_STOCK_SHADERS=1 goes back to it, for comparison.
// ============================================================================

#include "../CanvasRenderer.h"
#include "FrameCache.h"
#include "SceneBackground.h"

#include <QCanvasCustomBrush>
#include <QCanvasImage>
#include <QCanvasPath>

#include <vector>

class CanvasPainterRenderer final : public CanvasRenderer {
public:
    CanvasPainterRenderer();

    void beginFrame(const CanvasScene& scene, const RenderTarget& target) override;
    void drawContainers(const CanvasScene& scene) override;
    void drawLiveStroke(const LiveStroke&) override {}   // R4
    void drawOverlays(const OverlayList& overlays) override;
    void endFrame() override;

    bool supportsSnapshots() const override { return false; }
    void drawCachedFrame(const SnapshotFrame&) override {}

    void releaseResources() override;

    /// The colour the caller clears to. When it is not the scene's background,
    /// the frame starts with a fill.
    void setClearColor(const QColor& color) { m_clearColor = color; }

    /// Draw ink from cached geometry, or tessellate it every frame.
    void setInkCached(bool cached) { m_cached = cached; }

    qint64 imageBytes() const { return m_images.bytes(); }

private:
    struct InkRun {
        QCanvasPath path;    ///< Container units; one closed outline per stroke
        QRectF bounds;
        QColor color;
        qreal thickness = 0;     ///< Of the first stroke, before pressure
        qreal widthSum = 0;      ///< Mean drawn width = widthSum / widthCount
        int widthCount = 0;
    };
    struct LayerInk {
        quint64 revision = 0;
        size_t exclusion = 0;
        int group = -1;      ///< Path group of all runs
        qreal edgeZoom = 0;  ///< The zoom the cached edges were made for
        std::vector<InkRun> runs;
    };

    void setFill(const QColor& color);
    void setStroke(const QColor& color);
    void drawImage(const SceneImage& image);
    void drawInk(const CanvasScene& scene, const SceneContainer& sc, int layerIndex,
                 bool lassoLayer);

    QCanvasPainter* m_painter = nullptr;  ///< Valid between beginFrame and endFrame
    qreal m_dpr = 1.0;
    QColor m_clearColor;
    bool m_cached = true;
    bool m_stockShaders = false;
    QCanvasCustomBrush m_fillBrush;   ///< Members: Qt 6.11 keeps a pointer to the set brush
    QCanvasCustomBrush m_strokeBrush;
    QCanvasCustomBrush m_imageBrush;

    FrameCache<const VectorLayer*, LayerInk> m_ink;
    FrameCache<qint64, QCanvasImage> m_images;  ///< By QPixmap::cacheKey()
    QPixmap m_emptyImage;                       ///< The Mode::Empty message
    QRectF m_emptyTarget;
    QRect m_emptyViewport;                      ///< What m_emptyImage was made for
    // Scratch, for their capacity
    QVector<SolidRect> m_rects;
    QVector<PatternLine> m_lines;
    QVector<SceneImage> m_sceneImages;
};
