// ============================================================================
// LegacyToolController - Implementation
// ============================================================================
// Every call forwards to the viewport's legacy* member, which holds the tool
// branch exactly as it was before R1 Phase 4.
// ============================================================================

#include "LegacyToolController.h"

#include "../../core/DocumentViewport.h"

LegacyToolController::LegacyToolController(DocumentViewport& host)
    : ToolController(host.services())
    , m_host(host)
{
}

void LegacyToolController::deactivate(ToolType from, ToolType to) { m_host.legacyDeactivate(from, to); }

void LegacyToolController::press(const PointerEvent& pe) { m_host.legacyPointerPress(pe); }
void LegacyToolController::move(const PointerEvent& pe) { m_host.legacyPointerMove(pe); }
void LegacyToolController::release(const PointerEvent& pe) { m_host.legacyPointerRelease(pe); }

bool LegacyToolController::escapeGesture() { return m_host.legacyEscapeGesture(); }
bool LegacyToolController::escapeSelection() { return m_host.legacyEscapeSelection(); }
void LegacyToolController::copy() { m_host.legacyCopy(); }
void LegacyToolController::cut() { m_host.legacyCut(); }
void LegacyToolController::paste() { m_host.legacyPaste(); }
void LegacyToolController::deleteSelection() { m_host.legacyDelete(); }

bool LegacyToolController::claimsOffPagePress(const PointerEvent& pe) const
{
    return m_host.legacyClaimsOffPagePress(pe);
}

void LegacyToolController::offPageTap(Qt::KeyboardModifiers modifiers)
{
    m_host.legacyOffPageTap(modifiers);
}

void LegacyToolController::contributeOverlays(OverlayList& out, OverlaySlot slot)
{
    m_host.legacyContributeOverlays(out, slot);
}

void LegacyToolController::updateCursor() { m_host.legacyUpdateCursor(); }
