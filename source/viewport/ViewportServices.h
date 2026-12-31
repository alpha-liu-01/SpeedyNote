#pragma once

// ============================================================================
// ViewportServices - what tool controllers may ask of the viewport (R1 Q2.2)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// DocumentViewport implements this (privately); controllers get nothing else
// from it. The camera is read-only here (Q3.2): view changes go through the
// gesture calls. What lies on top of the canvas is the host's (CanvasHost).
// ============================================================================

#include "../core/Document.h"  // Document::TileCoord
#include "../core/ToolType.h"
#include "../core/UndoAction.h"

#include <QPixmap>
#include <QPointF>
#include <QRect>

class CanvasHost;
class InputRouter;
class ObjectLocator;
class QCursor;
class QObject;
class QRegion;
class UndoSink;
class ViewportCamera;

/// Changes a controller reports; the viewport turns them into its signals.
enum class ViewportEvent {
    DocumentModified,  ///< documentModified()
    StrokesChanged,    ///< strokesChanged()
    PageModified,      ///< pageModified(pageIndex)
    LassoSelectionChanged,   ///< lassoSelectionChanged(the lasso has a selection)
    LassoFoundNoStrokes,     ///< There may be objects where its path was (LassoController::lastPath())
    StrokeClipboardChanged,  ///< strokeClipboardChanged(the stroke clipboard has content)
    ObjectSelectionChanged,       ///< objectSelectionChanged()
    ObjectInsertModeChanged,      ///< objectInsertModeChanged(the current mode)
    ObjectActionModeChanged,      ///< objectActionModeChanged(the current mode)
    ObjectClipboardChanged,       ///< objectClipboardChanged(the object clipboard has content)
    TextBoxLayoutCommitted,       ///< textBoxLayoutCommitted()
    LinkObjectListMayHaveChanged, ///< linkObjectListMayHaveChanged()
    LinkSlotsChanged,             ///< linkSlotsChanged()
    TextSelectionChanged,         ///< textSelectionChanged(a text selection exists)
    AutoHighlightStyleChanged,    ///< autoHighlightStyleChanged(the current style)
    HighlightOnReleaseChanged,    ///< highlightOnReleaseChanged(the current setting)
    HighlighterModeChanged,       ///< highlighterModeChanged(the current mode)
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
    /// Switch tools (Adjust enters the Highlighter). The current tool's
    /// controller is deactivated first, as for any tool change.
    virtual void selectTool(ToolType tool) = 0;
    /// The page the view is on (paged mode; paste targets it).
    virtual int currentPage() const = 0;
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
    /// Which loaded page or tile holds an object (never loads one).
    virtual const ObjectLocator& objectLocator() const = 0;
    /// Where the canvas is shown: positions on the screen, the font, and what is
    /// shown on top of it. Not for painting, cursor and focus.
    virtual CanvasHost& canvasHost() = 0;
    /// For timers: lives as long as the controllers do.
    virtual QObject* context() = 0;

    // ----- Colours -----
    /// How a page (or the tile at a place, on a canvas) is shown, and so how its ink is stored.
    /// Never loads it.
    virtual PaperLook lookOf(int pageIndex, Document::TileCoord tile) const = 0;
    /// Of the page in use, or the canvas
    virtual PaperLook look() const = 0;

    // ----- Changes -----
    virtual UndoSink& undoSink() = 0;
    virtual void notify(ViewportEvent event, int pageIndex = -1) = 0;
    /// Content changed under the OCR engine: re-run it for this page or tile.
    virtual void markOcrDirtyPage(int pageIndex) = 0;
    virtual void markOcrDirtyTile(Document::TileCoord tile) = 0;
    /// Remove an object from a page or tile and free it, after other views of the
    /// document let go of it. The caller sees to its own view, and marks the change.
    virtual void removeObject(Page* container, const QString& objectId) = 0;
    /// Every edgeless tile an undo action touches (no-op for paged documents).
    void markOcrDirtyTiles(const UndoAction& action)
    {
        Document* doc = document();
        if (!doc || !doc->isEdgeless()) return;
        for (const auto& seg : action.segments)
            markOcrDirtyTile(seg.tileCoord);
        for (const auto& seg : action.removedSegments)
            markOcrDirtyTile(seg.tileCoord);
        for (const auto& seg : action.addedSegments)
            markOcrDirtyTile(seg.tileCoord);
    }

    // ----- Feedback -----
    virtual void requestRepaint() = 0;
    virtual void requestRepaint(const QRect& viewportRect) = 0;
    virtual void requestRepaint(const QRegion& viewportRegion) = 0;
    virtual void setToolCursor(const QCursor& cursor) = 0;
    /// Set the current tool's cursor again (its state changed).
    virtual void refreshCursor() = 0;
    /// Whether overlays are wanted as geometry (Path and Strokes items) rather
    /// than as the pixmaps that cache it: the frame being built, or the next,
    /// goes to a GPU renderer.
    virtual bool overlaysAsGeometry() const = 0;
    /// The canvas as it would paint now, opaque and without child widgets: the
    /// background of a snapshot frame. Paints synchronously, so overlays the
    /// caller wants left out must be off before the call.
    virtual QPixmap grabViewport() = 0;

    // ----- Navigation (links follow their targets) -----
    virtual void navigateToPosition(QString pageUuid, QPointF position) = 0;
    virtual void navigateToEdgelessPosition(int tileX, int tileY, QPointF docPosition) = 0;
    virtual void scrollToPage(int pageIndex) = 0;
    /// Remember the current position, so going back returns here.
    virtual void pushPositionHistory() = 0;

    // ----- View gestures (the Pan tool drives them) -----
    virtual void beginPanGesture() = 0;
    virtual void updatePanGesture(QPointF documentDelta) = 0;
    virtual void endPanGesture() = 0;

    // ----- Sequence end -----
    /// The common tail of a pointer release: end the sequence, preload the
    /// nearby stroke caches, repaint.
    virtual void finishPointerSequence() = 0;
    /// Drop the pointer sequence without finishing it: end it, and abandon an
    /// eraser pass it carried (it will never see its release).
    virtual void abortPointerSequence() = 0;
    /// Pre-load stroke caches around the view (after a stroke or erase).
    virtual void preloadStrokeCaches() = 0;
};
