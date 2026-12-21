#pragma once

// ============================================================================
// SelectionHandles - sizes of the transform handles on selections
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// Shared by the lasso selection (LassoController) and the object selection
// (still in DocumentViewport), so both draw and hit-test the same handles.
// ============================================================================

#include <QtGlobal>

namespace SelectionHandles {

/// Drawn size of a handle, in viewport pixels.
constexpr qreal kVisualSize = 8.0;
/// Hit area of a handle, in viewport pixels (touch-friendly).
constexpr qreal kHitSize = 20.0;
/// Distance of the rotation handle above the top edge, in viewport pixels.
constexpr qreal kRotateOffset = 25.0;

}  // namespace SelectionHandles
