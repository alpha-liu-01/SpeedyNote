#pragma once

// ============================================================================
// LassoController - the Lasso tool: select, transform, recolour and move ink
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md,
// Phase 5). A freeform path selects the strokes it reaches on the active layer
// (one page, or the edgeless canvas). The selection keeps copies of those
// strokes plus a pending transform (move, rotate, scale) that is drawn live and
// written to the document in one undo entry when the selection is released.
// While a handle is dragged the frame is a snapshot of the canvas without the
// selection, with the transformed selection drawn over it.
// ============================================================================

#include "StrokeTiles.h"
#include "../../strokes/Shape.h"
#include <QTransform>
#include "ToolController.h"
#include "../OverlayCaches.h"             // LassoPathCache
#include "../../core/DocumentViewport.h"  // HandleHit
#include "../../ocr/InkOnCanvas.h"

#include <QPixmap>
#include <QPolygonF>
#include <QSet>
#include <QTransform>

#include <functional>

class LassoController final : public ToolController {
public:
    using HandleHit = DocumentViewport::HandleHit;

    /// The selected strokes and the transform not yet written to them.
    struct LassoSelection {
        /// Copies of the selected strokes. Edgeless: whole ones, put together from
        /// their pieces (StrokeTiles::WholeStroke::joined)
        QVector<VectorStroke> selectedStrokes;
        int sourcePageIndex = -1;                ///< Source page (paged mode)
        /// Edgeless mode: what they are stored as. Those tiles may be unloaded by the
        /// time the selection is put down.
        QVector<StrokeTiles::StrokePiece> pieces;
        int sourceLayerIndex = 0;

        QRectF boundingBox;                      ///< Selection bounding box
        QPointF transformOrigin;                 ///< Center for rotate/scale
        qreal rotation = 0;                      ///< Current rotation angle
        qreal scaleX = 1.0, scaleY = 1.0;        ///< Current scale factors
        QPointF offset;                          ///< Move offset
        /// If it is a single one. Its corners are the handles then, instead of those of a box.
        Shape shape;
        /// Its points, or its width, are others than in the layer.
        bool reshaped = false;

        mutable QSet<QString> m_cachedIds;       ///< Cached stroke IDs for CR-2B-7 exclusion

        bool isValid() const { return !selectedStrokes.isEmpty(); }
        bool hasTransform() const {
            return reshaped || !qFuzzyIsNull(rotation) ||
                   !qFuzzyCompare(scaleX, 1.0) ||
                   !qFuzzyCompare(scaleY, 1.0) ||
                   !qFuzzyIsNull(offset.x()) ||
                   !qFuzzyIsNull(offset.y());
        }
        /// CR-2B-7: Get set of selected stroke IDs for exclusion during layer render
        /// Uses cached set for performance (rebuilt when selection changes)
        const QSet<QString>& getSelectedIds() const {
            if (m_cachedIds.isEmpty() && !selectedStrokes.isEmpty()) {
                for (const VectorStroke& s : selectedStrokes) {
                    m_cachedIds.insert(s.id);
                }
                for (const StrokeTiles::StrokePiece& piece : pieces) {
                    m_cachedIds.insert(piece.stroke.id);
                }
            }
            return m_cachedIds;
        }
        void clear() {
            m_cachedIds.clear();
            selectedStrokes.clear();
            sourcePageIndex = -1;
            pieces.clear();
            sourceLayerIndex = 0;
            boundingBox = QRectF();
            transformOrigin = QPointF();
            rotation = 0;
            scaleX = 1.0;
            scaleY = 1.0;
            offset = QPointF();
            shape = Shape();
            reshaped = false;
        }
    };

    /// Copied strokes, shared by every viewport (copy in one tab, paste in another).
    struct StrokeClipboard {
        QVector<VectorStroke> strokes;        ///< Copied strokes (pre-transformed)
        bool hasContent = false;              ///< Whether clipboard has content
        bool turned = false;                  ///< PaperLook::turned where they come from

        void clear() {
            strokes.clear();
            hasContent = false;
        }
    };

    using ToolController::ToolController;

    /// Leaving the Lasso tool writes a pending transform, else drops the selection.
    void deactivate(ToolType from, ToolType to) override;

    void press(const PointerEvent& pe) override;
    void move(const PointerEvent& pe) override;
    void release(const PointerEvent& pe) override;

    /// Escape drops the selection (its pending transform is discarded) or the
    /// path being drawn.
    bool escapeGesture() override;
    /// Copy the selection, with its transform, to the stroke clipboard.
    void copy() override;
    void cut() override;
    /// Paste the clipboard centred in the view: on the current page (paged) or
    /// the active layer (edgeless).
    void paste() override;
    void deleteSelection() override;
    /// All strokes of the active layer.
    bool selectAll() override;
    /// The ink of some lines, as far as it is in this layer. Like after a lasso around it
    bool selectLines(const QVector<InkOnCanvas::Line>& lines, int page);
    bool claimsOffPagePress(const PointerEvent& pe) const override;
    void offPageTap(Qt::KeyboardModifiers modifiers) override;

    bool fingerGrabs(QPointF viewportPos) const override;
    /// Ends the drag as if it had never begun. The selection stays, with what was done to it before.
    void abandon() override;
    /// Larger handles
    void setForFingers(bool on) { m_forFingers = on; }

    void contributeOverlays(OverlayList& out, OverlaySlot slot) override;

    // ----- Selection -----
    bool hasSelection() const { return m_lassoSelection.isValid(); }
    /// Its strokes are where they were. Undo may have taken them away.
    bool isSelectionThere() const;
    const LassoSelection& selection() const { return m_lassoSelection; }
    /// A path is being drawn or a handle dragged.
    bool gestureInFlight() const { return m_isDrawingLasso || m_isTransformingSelection; }
    /// Bounds of the transformed selection, in viewport coordinates.
    QRectF getSelectionVisualBounds() const;
    /// Drop the selection and any path, without writing a pending transform.
    void clearSelection();
    /// The selection ends, and what was done to it is written.
    void putDown();
    /// Every selected stroke is seen as @p seen from now on (alpha kept), one undo entry.
    void recolorSelection(const QColor& seen);
    /// Its corners can be dragged. A tap on it selects it.
    const Shape& selectedShape() const { return m_lassoSelection.shape; }
    qreal selectedShapeWidth() const;
    void setSelectedShapeWidth(qreal width);
    /// The strokes go to that layer, above what is on it, with what was done to them
    /// since. One undo entry. They aren't selected any more then.
    void moveSelectionToLayer(int layer);
    /// Undo or redo changed the colour of strokes in the layer: apply @p patch
    /// to the selection's copies too (it returns true if it changed a stroke),
    /// so the overlay paints what the layer now holds.
    void patchSelectedStrokes(const std::function<bool(VectorStroke&)>& patch);

    /// In document coordinates, right after it has selected nothing. A tap is a path, too.
    QPolygonF lastPath() const { return m_lastPath; }
    /// The clipboard's strokes, in the middle of the view. They are selected then.
    void pasteAndSelect();

    static bool clipboardHasContent() { return s_clipboard.hasContent; }

    // ----- Frame -----
    /// While a handle is dragged: the canvas snapshot without the selection,
    /// and the transformed selection over it. False otherwise.
    bool contributeSnapshotFrame(SnapshotFrame& snapshot, OverlayList& overlays);
    /// Free the pixmap caches (the viewport is going away).
    void releaseCaches();

private:
    Document* document() const { return m_services.document(); }
    const ViewportCamera& camera() const { return m_services.camera(); }

    void resetLassoPathCache();
    /// Select the strokes on the active layer that the closed path reaches.
    void finalizeLassoSelection();
    QRectF calculateSelectionBoundingBox() const;
    /// Offset, rotation and scale around the selection centre.
    QTransform buildSelectionTransform() const;

    // ----- Handles and transform -----
    /// Which handle (or the inside, for a move) is at @p viewportPos.
    HandleHit hitTestSelectionHandles(const QPointF& viewportPos, bool finger = false) const;
    /// The 8 scale handles and the rotation handle, untransformed.
    QVector<QPointF> getHandlePositions() const;
    /// Such a one has only its corners, as nothing is to be turned that they can't.
    bool turnsByCorners() const;
    /// The points of the selected shape follow its corners.
    void reshape(const Shape& shape);
    /// What was done to it is in its points from now on, not in the transform.
    void settleShape();
    /// The topmost shape whose line is there (page or document coordinates).
    bool selectShapeAt(const QPointF& pos, qreal slack);
    mutable int m_corner = -1;         ///< Which one is dragged
    bool m_regular = false;            ///< With Shift: a square, a circle
    LassoSelection m_beforeDrag;       ///< For abandon()
    QTransform m_beforeDragBy;         ///< The transform it had then
    QVector<VectorStroke> m_reshaped;  ///< What the overlay draws, with an id of its own each time
    void startSelectionTransform(HandleHit handle, const QPointF& viewportPos);
    void updateSelectionTransform(const QPointF& viewportPos);
    void updateScaleFromHandle(HandleHit handle, const QPointF& viewportPos);
    void finalizeSelectionTransform();
    /// Write the transform into the layers (strokes may change page) and drop
    /// the selection. @p toLayer: onto that one. -1: the one they are on.
    void applySelectionTransform(int toLayer = -1);
    void cancelSelectionTransform();
    static void transformStrokePoints(VectorStroke& stroke, const QTransform& transform);

    // ----- Caches -----
    void invalidateSelectionCache();
    /// Render the selected strokes, untransformed, at the current zoom.
    void rebuildSelectionCache();
    /// Of the page it is on
    PaperLook selectionLook() const;
    /// Grab the canvas without the selection, for the transform frames.
    void captureSelectionBackground();

    // ----- Overlays -----
    void addLassoPathOverlay(OverlayList& out);
    /// Selected strokes (cached pixmap through the selection transform), box
    /// and handles.
    void addLassoSelectionOverlays(OverlayList& out);

    // ----- Path -----
    LassoSelection m_lassoSelection;
    void pasteStrokes(bool select);
    void selectionIsMade();
    QPolygonF m_lastPath;
    QPolygonF m_lassoPath;               ///< Page coords (paged) or document coords (edgeless)
    bool m_isDrawingLasso = false;
    /// P1: the path, drawn incrementally at viewport resolution
    LassoPathCache m_lassoPathCache;

    /// The selected strokes before startSelectionTransform() moved their points,
    /// and since: a GPU has triangles of the first and only needs to move them.
    /// Any other change to them leaves @p after behind, and this has no use then.
    struct MovedStrokes {
        QVector<VectorStroke> before, after;
        QPointF by;
    };
    MovedStrokes m_movedStrokes;

    // ----- P3: the selected strokes, rendered once per zoom -----
    QPixmap m_selectionStrokeCache;      ///< Strokes rendered at identity transform
    bool m_selectionCacheDirty = true;
    bool m_selectionCacheTurned = false;  ///< PaperLook::turned of the cache
    qreal m_selectionCacheZoom = 0;      ///< Zoom level when cache was created
    QRectF m_selectionCacheBounds;       ///< Document-space bounds of cached strokes

    // ----- P5: canvas without the selection, for transform frames -----
    QPixmap m_selectionBackgroundSnapshot;
    QPointF m_snapshotPan;       ///< Where the page was when it was made
    qreal m_snapshotZoom = 0.0;
    qreal m_backgroundSnapshotDpr = 1.0;
    bool m_skipSelectionRendering = false;   ///< Set while the snapshot is grabbed

    // ----- Handle drag -----
    bool m_isTransformingSelection = false;
    bool m_forFingers = false;
    HandleHit m_transformHandle = HandleHit::None;
    QPointF m_transformStartPos;              ///< Viewport position where drag started
    QPointF m_transformStartDocPos;           ///< Document position where drag started
    QRectF m_transformStartBounds;            ///< Original bounding box when drag started
    qreal m_transformStartRotation = 0;
    qreal m_transformStartScaleX = 1.0;
    qreal m_transformStartScaleY = 1.0;
    QPointF m_transformStartOffset;

    static StrokeClipboard s_clipboard;

    friend class DocumentViewportTests;
    friend class ViewportGoldenTests;
    friend class GpuGoldenTests;
    friend class GpuHostTests;
    friend class ToolControllerTests;
    friend class DocumentSessionTests;
    friend class EdgelessBorderTests;
};
