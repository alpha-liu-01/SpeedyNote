#pragma once

// ============================================================================
// LegacyToolController - the tools not yet moved into their own controllers
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md,
// Task 4.1). A strangler adapter: it wraps the viewport's remaining tool
// branches (pointer handling, command switches, overlays, cursor), so every
// tool goes through the router -> controller path while tools move out of it
// one at a time (Lasso left in Phase 5). ObjectSelect, text boxes, links and the
// Highlighter in Phase 6, after which this class is deleted.
// ============================================================================

#include "ToolController.h"

class DocumentViewport;

class LegacyToolController final : public ToolController {
public:
    explicit LegacyToolController(DocumentViewport& host);

    void deactivate(ToolType from, ToolType to) override;

    void press(const PointerEvent& pe) override;
    void move(const PointerEvent& pe) override;
    void release(const PointerEvent& pe) override;

    bool escapeGesture() override;
    bool escapeSelection() override;
    void copy() override;
    void cut() override;
    void paste() override;
    void deleteSelection() override;
    bool claimsOffPagePress(const PointerEvent& pe) const override;
    void offPageTap(Qt::KeyboardModifiers modifiers) override;

    void contributeOverlays(OverlayList& out, OverlaySlot slot) override;

    void updateCursor() override;

private:
    DocumentViewport& m_host;
};
