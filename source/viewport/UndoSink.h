#pragma once

// ============================================================================
// UndoSink - the tool controllers' route to the undo stack (R1 Q1.5)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// Undo/redo stays behind the viewport in R1 (the facade's push*Undo helpers);
// controllers reach it only through this interface, so moving the stack to a
// document-level command stack later (S2) does not touch them.
// ============================================================================

#include "../core/UndoAction.h"

class UndoSink {
public:
    virtual ~UndoSink() = default;

    /// Push @p action, trim the stack, clear redo, notify undo availability.
    virtual void push(const UndoAction& action) = 0;

    /// One stroke on one page: push it, and report the page as modified (its
    /// OCR is dirty and its strokes changed).
    virtual void pushPageStroke(int pageIndex, UndoAction::Type type,
                                const VectorStroke& stroke, int layerIndex) = 0;
};
