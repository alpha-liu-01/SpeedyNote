#pragma once

// ============================================================================
// InkRemake - ink in a notebook is tidied, becomes text, or is as it was written
// ============================================================================
// Takes the ink of a page, of some tiles or of a selection out of a notebook, and says what
// is to be done to the notebook so that it has the result: a step that DocumentSession does
// and can undo. Nothing is changed here.
//
// Whoever writes is never left without the ink: a tidied stroke knows where its points were
// (StrokeWas), and a text box has the strokes it was made of in its field `ink`. So it can go
// back at any time, on any device (docs/FORMAT_V4.md, "Ink that was made into something else").
// ============================================================================

#include "../core/UndoAction.h"
#include "InkOnCanvas.h"
#include "InkTidy.h"

#include <QHash>
#include <QSet>
#include <QVector>

#include <optional>

namespace InkRemake {

struct Where {
    int page = -1;                           ///< -1: a canvas
    QVector<Document::TileCoord> tiles;      ///< Of a canvas
    QSet<QString> only;                      ///< Strokes and objects. Empty: all
};

/// A piece as it is stored
struct Piece {
    Document::TileCoord tile{0, 0};
    int layer = 0;
    int place = 0;                           ///< In its layer
    VectorStroke stroke;
};

struct Ink {
    Where where;
    /// As they were written, in that order. Whole ones: on the page, or in the document
    QVector<VectorStroke> strokes;
    QVector<QVector<Piece>> pieces;          ///< What each of them is now
    QVector<StrokeWas::Pieces> ids;                ///< Of their pieces as they were written
    InkTidy::Paper paper;
    QVector<InkLine> lines;                 ///< What was read there. The page forgets it once the ink is gone
};

/// All that is shown there and may be changed. @p without: strokes to leave alone
Ink inkAt(Document& document, const Where& where, const QSet<QString>& without = {});

/// @p to: from InkTidy. Nothing if all stays where it is
std::optional<UndoAction> tidied(const Document& document, const Ink& ink, const QVector<QVector<QPointF>>& to);

/// With what was read there. @p font, @p formulas: see InkToText. Nothing if none of it was read
std::optional<UndoAction> asText(const Document& document, const Ink& ink, const QString& font, int* formulas = nullptr);

/// Back to the ink: tidied strokes, and text that was made of ink. Nothing if there are none
std::optional<UndoAction> asWritten(Document& document, const Where& where, const QSet<QString>& without = {});
/// Is there anything that could go back?
bool isRemade(const Document& document, const Where& where);

} // namespace InkRemake
