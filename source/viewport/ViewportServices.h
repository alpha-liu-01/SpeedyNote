#pragma once

// ============================================================================
// ViewportServices - what tool controllers may ask of the viewport (R1 Q2.2)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// DocumentViewport implements this (privately); controllers get nothing else
// from it. The camera is read-only here (Q3.2): view changes go through the
// gesture calls. Child widgets stay owned by the viewport (Q2.3).
// ============================================================================

#include "../core/Document.h"  // Document::TileCoord
#include "../core/ToolType.h"

#include <QPointF>
#include <QRect>

class InputRouter;
class QCursor;
class QRegion;
class UndoSink;
class ViewportCamera;

/// Changes a controller reports; the viewport turns them into its signals.
enum class ViewportEvent {
    DocumentModified,  ///< documentModified()
    StrokesChanged,    ///< strokesChanged()
    PageModified,      ///< pageModified(pageIndex)
};

class ViewportServices {
public:
    virtual ~ViewportServices() = default;

    // ----- Document and view -----
    virtual Document* document() const = 0;
    virtual const ViewportCamera& camera() const = 0;
    /// The pointer sequence (active, source, position, eraser end).
    virtual InputRouter& input() = 0;
    virtual ToolType currentTool() const = 0;
    /// Logical viewport rect, (0, 0, width, height).
    virtual QRect viewportRect() const = 0;
    virtual qreal viewportDpr() const = 0;
    /// The pointer is over the viewport (mouse inside, or the pen in range).
    virtual bool pointerInViewport() const = 0;
    /// Page the current pointer sequence draws on (-1 = none; 0 in edgeless).
    virtual int activeDrawingPage() const = 0;
    virtual void setActiveDrawingPage(int pageIndex) = 0;
    /// Layer new edgeless strokes go to and the edgeless eraser works on.
    virtual int edgelessActiveLayer() const = 0;

    // ----- Changes -----
    virtual UndoSink& undoSink() = 0;
    virtual void notify(ViewportEvent event, int pageIndex = -1) = 0;
    /// Content changed under the OCR engine: re-run it for this page or tile.
    virtual void markOcrDirtyPage(int pageIndex) = 0;
    virtual void markOcrDirtyTile(Document::TileCoord tile) = 0;

    // ----- Feedback -----
    virtual void requestRepaint() = 0;
    virtual void requestRepaint(const QRect& viewportRect) = 0;
    virtual void requestRepaint(const QRegion& viewportRegion) = 0;
    virtual void setToolCursor(const QCursor& cursor) = 0;
    /// Set the current tool's cursor again (its state changed).
    virtual void refreshCursor() = 0;

    // ----- View gestures (the Pan tool drives them) -----
    virtual void beginPanGesture() = 0;
    virtual void updatePanGesture(QPointF documentDelta) = 0;
    virtual void endPanGesture() = 0;

    // ----- Sequence end -----
    /// The common tail of a pointer release: end the sequence, preload the
    /// nearby stroke caches, repaint.
    virtual void finishPointerSequence() = 0;
    /// Pre-load stroke caches around the view (after a stroke or erase).
    virtual void preloadStrokeCaches() = 0;
};
