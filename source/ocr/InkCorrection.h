#pragma once

// ============================================================================
// InkCorrection - a person types what a line of handwriting says
// ============================================================================
// The whole line has been looked at then, so all of its words are kept in their strokes
// (Says), also those that were read right. Words that stay the same keep their ink. The
// others get what is at their place, by their length and the gaps of the ink.
// ============================================================================

#include "../core/UndoAction.h"
#include "InkOnCanvas.h"

#include <optional>

namespace InkCorrection {

/// Writes @p text into the strokes of @p line, and shows it in InkText until the page is
/// read again. @p page: -1 on a canvas. Without any text, the ink isn't writing.
/// Nothing if it says that already or some of the ink is gone. Else the step, which is
/// still to be recorded.
std::optional<UndoAction> correct(Document& document, int page, const InkOnCanvas::Line& line, const QString& text);

} // namespace InkCorrection
