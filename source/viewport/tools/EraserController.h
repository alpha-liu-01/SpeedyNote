#pragma once

// ============================================================================
// EraserController - the Eraser tool and the stylus eraser end (R1 Task 4.4)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// Four modes: whole-stroke and partial (cut) disc erasers, and whole-stroke
// and partial lasso erasers. Disc erasing tests the capsule swept since the
// previous sample, so fast swipes cannot skip strokes, and a press-to-release
// pass is one undo entry. The stylus eraser end selects this controller
// whatever tool is current (InputRouter::effectiveTool()).
// ============================================================================

#include "StrokeTiles.h"
#include "ToolController.h"
#include "../OverlayCaches.h"  // LassoPathCache
#include "../../core/DocumentViewport.h"  // EraserMode, EraserUndoGrouping

#include <QPolygonF>
#include <QRegion>

#include <functional>

class EraserController final : public ToolController {
public:
    using EraserMode = DocumentViewport::EraserMode;
    using EraserUndoGrouping = DocumentViewport::EraserUndoGrouping;

    using ToolController::ToolController;

    void deactivate(ToolType from, ToolType to) override;

    void press(const PointerEvent& pe) override;
    void move(const PointerEvent& pe) override;
    void release(const PointerEvent& pe) override;

    /// What it has erased so far stays erased, and can be undone.
    void abandon() override { deactivate(ToolType::Eraser, ToolType::Eraser); }

    void contributeOverlays(OverlayList& out, OverlaySlot slot) override;

    // ----- Settings -----
    EraserMode mode() const { return m_mode; }
    /// Switch modes; a gesture of the old mode is committed as its own entry
    /// and an eraser lasso in progress is dropped.
    void setMode(EraserMode mode);
    qreal size() const { return m_size; }
    /// Already clamped by the caller. Repaints the cursor if it is showing.
    void setSize(qreal size);
    /// Undo granularity for whole-stroke erasing (global).
    static EraserUndoGrouping undoGrouping() { return s_undoGrouping; }
    static void setUndoGrouping(EraserUndoGrouping grouping) { s_undoGrouping = grouping; }

    // ----- Radius and cursor -----
    /**
     * @brief Eraser radius in document units - the single source of truth.
     *
     * Hit testing, the on-screen cursor circle and every dirty-rect estimate
     * derive from this, so the circle the user aims with is the disc the hit
     * tests use. Multiplying by the zoom yields the radius in viewport pixels.
     */
    qreal radiusDocUnits() const { return m_size; }
    qreal radiusViewportPixels() const;
    /// The repaint region of the cursor circle at @p viewportPos (with its
    /// outline and anti-aliasing padding).
    QRegion cursorRegion(QPointF viewportPos) const;
    /// Pixel padding around the cursor circle for the repaint region: the 1px
    /// dashed outline plus anti-aliasing, so a moved cursor is fully cleaned
    /// up without repainting an oversized rect.
    static constexpr qreal kCursorRepaintPad = 5.0;

    // ----- Cursor tracking (the disc follows the pointer while hovering) -----
    /// Mouse hover moved from @p from to @p to: repaint the cursor if the
    /// Eraser tool is selected.
    void hoverMoved(QPointF from, QPointF to);
    /// Stylus hover at @p pos: with the Eraser tool or the pen's eraser end,
    /// the cursor follows the pen (the pointer position is tracked) and repaints.
    void stylusHover(QPointF pos, bool eraserEnd);
    /// The pointer left the viewport or the pen left proximity: clear the
    /// cursor if the eraser is in effect.
    void pointerLeft();

    // ----- Gesture -----
    bool isDrawingLasso() const { return m_isDrawingLasso; }
    /**
     * @brief Close the pass: everything it removed becomes one undo entry
     *        (PerGesture), one per stroke (PerStroke), or for a partial erase
     *        a diff against the layers before the first cut.
     */
    void commitGesture();
    /// Drop the sweep and close the pass (@p commit) or discard its buffered
    /// undo (the document it refers to is going away).
    void cancelGesture(bool commit = true);
    /// The next sample starts a fresh sweep (separate contacts never bridge).
    void invalidateSweep() { m_sweepValid = false; }

private:
    Document* document() const { return m_services.document(); }
    const ViewportCamera& camera() const { return m_services.camera(); }

    /// A container (page or tile) and layer the eraser acts on.
    struct Target {
        Page* container = nullptr;
        QPointF localToDoc;
        Document::TileCoord tile = {0, 0};
        int pageIndex = -1;       ///< -1 for edgeless tiles
        int layerIndex = 0;       ///< Layer the eraser acts on in this container
        bool edgeless = false;
    };
    /// Layer contents captured before the gesture first modified them, used to
    /// rebuild a chained partial erase as one correct remove/add pair.
    ///
    /// Identified by coordinates, never by Page*: an edgeless tile is freed by
    /// Document::removeTileIfEmpty() the moment a cut leaves it empty, which
    /// can happen in the middle of a gesture.
    struct LayerSnapshot {
        int layerIndex = 0;
        int pageIndex = -1;
        Document::TileCoord tile = {0, 0};
        bool edgeless = false;
        QVector<VectorStroke> before;
    };
    /// Cuts one stroke: returns its fragments and, via the pointer, the
    /// container-local region whose rendering changed (see VectorStroke).
    using StrokeCutFn = std::function<QVector<VectorStroke>(const VectorStroke&, QRectF*)>;

    /// Erase along the segment travelled since the last sample (disc modes).
    void eraseAt(const PointerEvent& pe);
    void erasePartialAt(const PointerEvent& pe);
    void eraseAtEdgeless(QPointF viewportPos);
    /// The containers and layers a document region reaches. Paged: that page.
    /// Edgeless: every existing tile within the region grown by the stroke
    /// margin, since a stroke bulges past its own tile.
    QVector<Target> resolveTargets(const QRectF& docRegion, int pageIndex) const;
    bool resolveTile(Document::TileCoord coord, Target* target) const;
    /// Partial erasing: the tiles that share a line with one of @p candidates have
    /// to be cut as well, however far they are from the eraser.
    void addSharingTargets(QVector<Target>& targets, const Target& target,
                           const QVector<QString>& candidates) const;
    int cutStrokesInTarget(const Target& target, const QVector<QString>& candidates,
                           const StrokeCutFn& cutStroke, QVector<QRectF>* dirtyDocRects);
    /// Mark cut containers dirty (document and OCR); free emptied tiles.
    void finishCuts(const QVector<Target>& cutTargets);
    /// Delete (or, partial, cut) the strokes the closed lasso path reaches.
    void finalizeLasso();
    void finalizeLassoPartial();

    /// Edgeless: removes whole strokes, given the pieces that were hit. During a
    /// pass, only the parts in loaded tiles; commitGesture() gets the rest.
    /// Returns what was removed.
    QVector<StrokeTiles::StrokePiece> eraseWholeStrokes(
        const QVector<QPair<Document::TileCoord, QString>>& hits, int layerIndex);
    /// Removes the parts of erased strokes that were in tiles not loaded then.
    void finishOpenStrokes(QVector<UndoAction>& actions);

    /// Record an undo action, folded into the open pass (one entry per pass).
    void recordUndo(const UndoAction& action);
    void recordRemoval(int pageIndex, const QVector<VectorStroke>& strokes, int layerIndex);
    void beginGesture();
    void snapshotLayer(Page* container, int layerIndex, int pageIndex,
                       Document::TileCoord tile, bool edgeless);
    UndoAction buildPartialUndo(const QVector<LayerSnapshot>& snapshots) const;

    /// Viewport rect covering a document rect, padded, clamped to the widget.
    QRectF docRectToViewportRect(const QRectF& docRect, qreal padPx = 0.0) const;
    QRectF removedStrokeViewportRect(const VectorStroke& stroke, int pageIndex) const;

    void resetLassoPathCache();
    void addCursorOverlay(OverlayList& out) const;

    // ----- Settings -----
    /// Radius in document units; the single source of truth for both hit
    /// testing and the on-screen cursor circle.
    qreal m_size = 20.0;
    EraserMode m_mode = EraserMode::Normal;
    static inline EraserUndoGrouping s_undoGrouping = EraserUndoGrouping::PerGesture;

    // ----- Disc sweep -----
    /// Previous sample, start of the swept-capsule test. Document coordinates,
    /// not viewport: a pan, scroll or zoom between two samples must not turn
    /// them into a path across unrelated content.
    QPointF m_sweepFrom;
    bool m_sweepValid = false;

    // ----- Pass (undo batching) -----
    /// Undo actions recorded during the pass, in order. Whole-stroke erasing
    /// only ever removes strokes, so these per-event segments stay valid and
    /// carry the erase order (PerStroke grouping).
    QVector<UndoAction> m_gestureActions;
    bool m_gestureActive = false;
    /// Strokes erased in this pass that go on in a tile that isn't loaded.
    struct OpenStroke {
        qsizetype action = 0;  ///< Its entry in m_gestureActions
        StrokeTiles::WholeStroke stroke;
    };
    QVector<OpenStroke> m_openStrokes;
    QVector<LayerSnapshot> m_gestureSnapshots;
    /// True when the pass cut a stroke (as opposed to deleting it whole).
    bool m_gesturePartial = false;

    // ----- Lasso modes -----
    bool m_isDrawingLasso = false;
    int m_lassoPageIndex = -1;     ///< Paged: the lasso's page
    QPolygonF m_lassoPath;         ///< Page coords (paged) or document coords (edgeless)
    LassoPathCache m_lassoPathCache;

    friend class DocumentViewportTests;
    friend class ToolControllerTests;
    friend class EdgelessBorderTests;
};
