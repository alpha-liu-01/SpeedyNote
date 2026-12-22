#pragma once

// ============================================================================
// InkRibbon - a stroke's centreline and half-widths, ready to mesh (R3 Q3.2)
// ============================================================================
// GpuCanvasRenderer builds its geometry from this. It comes out of the same
// VectorLayer::buildStrokePolygon() the CPU renderer fills, minus the points
// that make no visible difference.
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

/// How far a simplified ribbon may be off when it is built, in device pixels at
/// device pixel ratio 1. In proportion more on dense screens, whose pixels are
/// smaller, up to twice that. Vertices are most of what ink costs a slow GPU,
/// but more than this flattens thin curves.
constexpr qreal kPixelTolerance = 0.07;
/// At this many times the tolerance, after zooming in, it is built again.
constexpr qreal kMaxExcess = 1.5;
/// Never finer than this, in document units, however far one zooms in.
constexpr qreal kMinTolerance = 0.03;

/// The ribbon of @p stroke, round caps implied at both ends. A dot is a single
/// point; empty for a stroke without points.
void build(const VectorStroke& stroke, qreal tolerance, QVector<InkPoint>& out);

/// Everything the drawn stroke can touch.
QRectF bounds(const VectorStroke& stroke);

/// Identifies a set of left-out strokes; 0 for the empty set.
size_t exclusionKey(const QSet<QString>& ids);

} // namespace InkRibbon
