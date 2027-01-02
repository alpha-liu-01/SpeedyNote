#pragma once

// ============================================================================
// InkTidy - the same handwriting, tidier
// ============================================================================
// Only says where the points of each stroke go. There are as many as before, and their
// pressure, time, colour and thickness stay, so the ink can go back (StrokeWas).
//
// Which strokes are a line and a word comes from InkLineFinder. Nothing is read, so it is
// the same for every language. Each strength does what the one before it does, and more:
//
//   Straight   Lines are level, and their words stand on them
//   Even       Lines are equally far apart and begin at the same edge, on paper with lines
//              they stand on those; words are of one size, with the same room between them
//   Smooth     Strokes without trembling
//
// Formulas only move as a whole. Drawings, tables and frames stay where they are; what
// belongs to a line, like an underline or a marker, goes with it.
//
// Without a document, and for any thread.
// ============================================================================

#include "../strokes/VectorStroke.h"

#include <QPointF>
#include <QRectF>
#include <QVector>

class InkLineFinder;

namespace InkTidy {

enum Strength { AsWritten, Straight, Even, Smooth };

struct Paper {
    double line = 0;       ///< How far its lines are apart. 0: it has none
    QRectF page;           ///< Writing that is inside stays inside. Null: a canvas
};

/// Where the points of each stroke go. Empty for those that stay as they are.
/// @p strokes: in the order in which they were written
QVector<QVector<QPointF>> tidied(const QVector<VectorStroke>& strokes, const Paper& paper, Strength strength, InkLineFinder& finder);

/// The same line without trembling, its corners and ends where they were. @p reach: how far
/// a point looks along the line
QVector<QPointF> smoothed(const QVector<QPointF>& points, double reach);

/// Where a line of writing stands
struct Stands {
    QPointF from, to;      ///< Its beginning and end, where the letters stand
    double core = 0;       ///< How high small letters are
    double slope = 0;      ///< 0 unless it is slanted on purpose
};
/// @p words: of the line, numbers of strokes. Not empty
Stands standsOf(const QVector<VectorStroke>& strokes, const QVector<QVector<int>>& words, double slope, bool math);

} // namespace InkTidy
