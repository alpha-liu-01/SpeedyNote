#pragma once

// ============================================================================
// InkRibbon - how exact the ink of the GPU canvas is, and where (R3 Q3.2)
// ============================================================================
// InkMesh builds its geometry from StrokeOutline::centreline(), which is also
// what the CPU canvas and the PDF export draw.
// ============================================================================

#include "../../strokes/StrokeOutline.h"

#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QVector>

namespace InkRibbon {

/// How far a simplified ribbon may be off when it is built, in device pixels at
/// device pixel ratio 1. In proportion more on dense screens, whose pixels are
/// smaller, up to twice that. Vertices are most of what ink costs a slow GPU,
/// but more than this flattens thin curves.
constexpr qreal kPixelTolerance = 0.07;
/// At this many times the tolerance, after zooming in, it is built again.
constexpr qreal kMaxExcess = 1.5;
/// Never finer than this, in document units, however far one zooms in.
constexpr qreal kMinTolerance = 0.03;

/// Everything the drawn stroke can touch.
QRectF bounds(const VectorStroke& stroke);

/// Identifies a set of left-out strokes; 0 for the empty set.
size_t exclusionKey(const QSet<QString>& ids);

} // namespace InkRibbon
