#pragma once

// ============================================================================
// PanController - the Pan tool (R1 Phase 4, Task 4.3)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// A drag pans the view through the deferred pan gesture. The off-page pan
// (InputRouter: a press in the empty space around the pages) drives the same
// drag, whatever tool is selected.
// ============================================================================

#include "ToolController.h"

class PanController final : public ToolController {
public:
    using ToolController::ToolController;

    void deactivate(ToolType from, ToolType to) override;

    void press(const PointerEvent& pe) override;
    void move(const PointerEvent& pe) override;
    void release(const PointerEvent& pe) override;

    void updateCursor() override;

    // ----- The drag (also the off-page pan's) -----
    void beginDrag(const PointerEvent& pe);
    void drag(const PointerEvent& pe);
    /// End the pan gesture, restore the current tool's cursor, and end the
    /// pointer sequence.
    void endDrag();
    bool isDragging() const { return m_dragging; }
    /// Forget a drag whose gesture was already ended elsewhere (focus loss,
    /// hidden viewport).
    void forgetDrag() { m_dragging = false; }

private:
    bool m_dragging = false;
    QPointF m_lastPos;  ///< Viewport position of the previous drag sample
};
