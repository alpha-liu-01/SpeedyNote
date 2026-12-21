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
    /// True if this tool has something to grab at an off-page press, so the
    /// press must not start an off-page pan.
    virtual bool claimsOffPagePress(const PointerEvent& pe) const { Q_UNUSED(pe); return false; }
    /// A press on empty space that never moved (off-page pan on): the tap
    /// that drops a selection.
    virtual void offPageTap(Qt::KeyboardModifiers modifiers) { Q_UNUSED(modifiers); }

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
