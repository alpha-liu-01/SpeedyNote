#pragma once

// ============================================================================
// InkRibbon - a stroke's centreline and half-widths, ready to mesh (R3 Q3.2)
// ============================================================================
// Both GPU renderers build their geometry from this. It comes out of the same
// VectorLayer::buildStrokePolygon() the CPU renderer fills, minus the points
// that make no visible difference at any zoom.
// ============================================================================

#include "../../strokes/VectorStroke.h"

#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QVector>

struct InkPoint {
    QPointF pos;
    QPointF normal;   ///< Unit length, towards the outline's left edge
    qreal halfWidth = 0.0;
};

namespace InkRibbon {

/// Strokes per separately drawn (and culled) part of a layer.
constexpr int kChunkStrokes = 64;

/// How far the simplified ribbon may be off, in document units: a third of a
/// pixel at the largest zoom.
constexpr qreal kTolerance = 0.03;

/// The ribbon of @p stroke, round caps implied at both ends. A dot is a single
/// point; empty for a stroke without points.
void build(const VectorStroke& stroke, QVector<InkPoint>& out);

/// Everything the drawn stroke can touch.
QRectF bounds(const VectorStroke& stroke);

/// Identifies a set of left-out strokes; 0 for the empty set.
size_t exclusionKey(const QSet<QString>& ids);

} // namespace InkRibbon
