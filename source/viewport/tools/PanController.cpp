// ============================================================================
// PanController - Implementation
// ============================================================================
// R1 Phase 4. Moved out of DocumentViewport (handlePointer*_Pan and the Pan
// branches of the pointer dispatch, setCurrentTool and the cursor) unchanged.
// ============================================================================

#include "PanController.h"

#include "../InputRouter.h"
#include "../ViewportCamera.h"

void PanController::deactivate(ToolType from, ToolType to)
{
    Q_UNUSED(from);
    Q_UNUSED(to);
    if (m_dragging) {
        m_services.endPanGesture();
        m_dragging = false;
    }
}

void PanController::press(const PointerEvent& pe)
{
    beginDrag(pe);
}

void PanController::move(const PointerEvent& pe)
{
    if (m_dragging) {
        drag(pe);
    }
}

void PanController::release(const PointerEvent& pe)
{
    Q_UNUSED(pe);
    if (m_dragging) {
        endDrag();
        return;
    }
    // A drag the tool switch or focus loss already ended
    m_services.finishPointerSequence();
}

void PanController::updateCursor()
{
    m_services.setToolCursor(m_dragging ? Qt::ClosedHandCursor : Qt::OpenHandCursor);
}

void PanController::beginDrag(const PointerEvent& pe)
{
    m_services.beginPanGesture();
    m_lastPos = pe.viewportPos;
    m_dragging = true;
    m_services.setToolCursor(Qt::ClosedHandCursor);
}

void PanController::drag(const PointerEvent& pe)
{
    const QPointF delta = pe.viewportPos - m_lastPos;
    const qreal zoom = m_services.camera().zoom();
    m_services.updatePanGesture(QPointF(-delta.x() / zoom, -delta.y() / zoom));
    m_lastPos = pe.viewportPos;
}

void PanController::endDrag()
{
    m_services.endPanGesture();
    m_dragging = false;
    // Not hard-coded to the open hand: an off-page pan runs under whatever tool
    // the user actually selected, and its cursor has to come back afterwards.
    m_services.refreshCursor();
    m_services.input().releasePointer();
}
