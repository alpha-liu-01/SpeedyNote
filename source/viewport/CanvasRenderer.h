#pragma once

// ============================================================================
// CanvasRenderer - draws a CanvasScene (R1 Q1.4)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// The seam between the viewport and what draws it: QPainterCanvasRenderer on the
// CPU, and the GPU renderers in gpu/ (R3).
//
// One frame is: beginFrame, then either drawCachedFrame (a snapshot path) or
// drawContainers, then drawLiveStroke and drawOverlays, then endFrame.
// renderScene() runs that sequence.
//
// drawContainers takes the whole scene, not one container at a time: in
// edgeless mode the z-order runs across tiles (layer 0 of every tile, then the
// objects tied to it, then layer 1, ...), because strokes and objects reach
// over tile edges. A per-container call could not keep that order.
// ============================================================================

#include "CanvasScene.h"
#include "RenderTarget.h"

class CanvasRenderer {
public:
    virtual ~CanvasRenderer() = default;

    virtual void beginFrame(const CanvasScene& scene, const RenderTarget& target) = 0;
    /// Background, every container and the document-space overlays.
    virtual void drawContainers(const CanvasScene& scene) = 0;
    virtual void drawLiveStroke(const LiveStroke& stroke) = 0;
    /// Viewport-space overlays, in list order.
    virtual void drawOverlays(const OverlayList& overlays) = 0;
    virtual void endFrame() = 0;

    /// Whether this renderer draws snapshot frames (gesture and drag paths).
    /// A renderer that redraws every frame may opt out; the viewport then
    /// renders those frames normally.
    virtual bool supportsSnapshots() const = 0;
    virtual void drawCachedFrame(const SnapshotFrame& frame) = 0;

    /// Whether overlays come as the pixmaps that cache them, or as what those
    /// show: a GPU would have to upload each one that changed.
    virtual bool wantsOverlayPixmaps() const { return true; }

    /// Layers and PDF pages in view that the last frame left out, because they
    /// are still being prepared. None on the CPU.
    virtual int pendingLayers() const { return 0; }

    /// Vertices of ink that the last frame drew, and how many are too much for a slow
    /// GPU: 200,000 take a Mali-T860 7 ms (R3 gate). None on the CPU.
    virtual qint64 inkVertices() const { return 0; }
    static constexpr qint64 kInkVertexBudget = 200'000;

    /// Bytes on the GPU for ink, patterns and images, for the benchmark. None on the CPU.
    virtual qint64 gpuBytes() const { return 0; }

    /// Drop everything made with the target's QRhi, which is going away. The
    /// next frame recreates it. Nothing to do on the CPU.
    virtual void releaseResources() {}

    /// The canvas was hidden: keep only what its last frame showed, so that it is
    /// there at once when the canvas comes back. Not to be called in a frame.
    virtual void trimToView() {}

    /// One complete frame.
    void renderScene(const CanvasScene& scene, const RenderTarget& target)
    {
        beginFrame(scene, target);
        if (scene.snapshot.active()) {
            drawCachedFrame(scene.snapshot);
        } else {
            drawContainers(scene);
        }
        if (scene.liveStroke.active()) {
            drawLiveStroke(scene.liveStroke);
        }
        drawOverlays(scene.viewportOverlays);
        endFrame();
    }
};
