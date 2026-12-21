#pragma once

// ============================================================================
// DashPath - splits a polyline into dashes (R3 Q3.3)
// ============================================================================
// Canvas Painter strokes solid lines only; this gives it QPen's dash patterns.
// ============================================================================

#include <QPen>
#include <QPolygonF>
#include <QVector>

/// The dashes of @p line drawn with @p pen, whose pattern is in pen widths as
/// in QPen. The pattern runs on through the corners.
QVector<QPolygonF> dashPath(const QPolygonF& line, const QPen& pen);
