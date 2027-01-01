#pragma once

// ============================================================================
// InkOnCanvas - the lines of writing of several tiles, as one
// ============================================================================
// A line is kept in the tile it begins in, and may go on in others. For selecting, and for
// everything else that looks at a part of a canvas, they are in one list here, with places
// in the document. Of a page, InkText::linesOn() gives the same.
// ============================================================================

#include "../core/Document.h"
#include "InkText.h"

namespace InkOnCanvas {

struct Line {
    InkLine line;               ///< In the document
    Document::TileCoord tile;   ///< Which one has it
};

/// Lines in these tiles, and in those they share writing with, as far as they are loaded.
/// Lines that have lost some of their ink are left out. In the order of reading.
QVector<Line> linesOf(const Document& document, const QVector<Document::TileCoord>& tiles);

} // namespace InkOnCanvas
