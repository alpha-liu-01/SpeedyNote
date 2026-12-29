#pragma once

// ============================================================================
// ToolController - one tool's pointer handling, commands, overlays and cursor
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md,
// Q2.2). The viewport sends each pointer sequence to the controller of the
// tool it started with, asks the current tool's controller for commands and
// the cursor, and every controller for its part of the frame.
// ============================================================================

#include "../CanvasScene.h"     // OverlayList, LiveStroke
#include "../PointerEvent.h"
#include "../ViewportServices.h"

#include <QCursor>
#include <QPoint>

class ToolController {
public:
    /// Where in the frame an overlay goes. Slots are drawn in this order, and
    /// within a slot the controllers in a fixed order, which reproduces the
    /// order the viewport always drew in.
    enum class OverlaySlot {
        BelowSelection,  ///< In-progress shapes: straight line, lasso paths
        Selection,       ///< Lasso and object selections
        Cursor,          ///< Cursors drawn on the canvas (the eraser disc)
    };

    explicit ToolController(ViewportServices& services) : m_services(services) {}
    virtual ~ToolController() = default;

    ToolController(const ToolController&) = delete;
    ToolController& operator=(const ToolController&) = delete;

    // ----- Lifecycle -----
    /// The tool changed from @p from (this controller's) to @p to.
    virtual void deactivate(ToolType from, ToolType to) { Q_UNUSED(from); Q_UNUSED(to); }

    // ----- Pointer -----
    virtual void press(const PointerEvent& pe) = 0;
    virtual void move(const PointerEvent& pe) = 0;
    virtual void release(const PointerEvent& pe) = 0;

    /// One finger uses the tool instead of moving the page.
    virtual bool takesFinger() const { return false; }
    /// One finger at @p viewportPos moves or changes what is selected, instead of the page.
    virtual bool fingerGrabs(QPointF viewportPos) const { Q_UNUSED(viewportPos); return false; }
    /// The sequence is over without a release: a second finger has landed, or the pen,
    /// or the system took the finger away.
    virtual void abandon() {}

    // ----- Commands (false / no-op = not handled) -----
    /// Escape, first round: abandon a gesture in progress. Runs before the
    /// viewport's position-link pairing is cancelled.
    virtual bool escapeGesture() { return false; }
    /// Escape, second round: drop a selection. Runs after it.
    virtual bool escapeSelection() { return false; }
    virtual void copy() {}
    virtual void cut() {}
    virtual void paste() {}
    virtual void deleteSelection() {}
    /// Selects everything on the page the view is on; on a canvas, what can be seen.
    /// False if there is nothing, or this tool selects nothing.
    virtual bool selectAll() { return false; }
    /// True if this tool has something to grab at an off-page press, so the
    /// press must not start an off-page pan.
    virtual bool claimsOffPagePress(const PointerEvent& pe) const { Q_UNUSED(pe); return false; }
    /// A press on empty space that never moved (off-page pan on): the tap
    /// that drops a selection.
    virtual void offPageTap(Qt::KeyboardModifiers modifiers) { Q_UNUSED(modifiers); }

    // ----- Mouse right button -----
    /// The tool gives a mouse press of @p button (the right button) a meaning,
    /// so it reaches press() instead of being left to the context menu.
    virtual bool takesAlternateButton(Qt::MouseButton button) const { Q_UNUSED(button); return false; }
    /// Moves with @p buttons held continue an alternate-button gesture.
    virtual bool tracksAlternateDrag(Qt::MouseButtons buttons) const { Q_UNUSED(buttons); return false; }
    /// A mouse gesture of this tool holds its button: the mouse belongs to it.
    virtual bool ownsMouseGesture() const { return false; }

    // ----- Hover, page change, context menu -----
    /// The mouse moved with no button down (not over the empty space around
    /// the pages, which shows the pan cursor).
    virtual void hover(QPointF viewportPos) { Q_UNUSED(viewportPos); }
    /// The view's current page changed.
    virtual void pageChanged() {}
    /// A context menu was asked for at @p viewportPos. True if the tool dealt
    /// with it (the event is accepted).
    virtual bool contextMenu(const QPoint& viewportPos, const QPoint& globalPos)
    {
        Q_UNUSED(viewportPos); Q_UNUSED(globalPos); return false;
    }

    // ----- Frame -----
    virtual void contributeOverlays(OverlayList& out, OverlaySlot slot) { Q_UNUSED(out); Q_UNUSED(slot); }
    /// The stroke being drawn, if this controller is drawing one.
    virtual bool contributeLiveStroke(LiveStroke& out) { Q_UNUSED(out); return false; }

    // ----- Cursor -----
    /// Set the viewport's cursor for this tool.
    virtual void updateCursor() { m_services.setToolCursor(Qt::ArrowCursor); }

protected:
    ViewportServices& m_services;
};
