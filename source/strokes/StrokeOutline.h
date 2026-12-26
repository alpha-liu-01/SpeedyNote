#pragma once

// ============================================================================
// StrokeOutline - the shape of a stroke
// ============================================================================
// A stroke is what a round brush covers whose size follows the pressure. All
// that draw strokes get the shape from here: the CPU canvas and the PDF export
// fill path(), and the GPU canvas makes triangles from centreline().
//
// Where the line is smooth, its two edges are enough. Where it turns sharply or
// its width changes faster than the line goes on, it has a joint: there the
// brush itself is drawn as well. Both ends of a stroke are round.
// ============================================================================

#include "VectorStroke.h"

#include <QPainterPath>
#include <QPointF>
#include <QVector>

/// A point of a stroke's smoothed centreline.
struct InkPoint {
    enum class Joint : quint8 {
        None,
        Turn,   ///< The edges end here and begin anew in another direction
        Brush   ///< The same, and the brush sticks out on all sides
    };

    QPointF pos;
    QPointF normal;       ///< To the outline's left edge, times halfWidth. A little longer than 1 in a turn
    qreal halfWidth = 0.0;
    Joint joint = Joint::None;
    QPointF nextNormal;   ///< At a joint: that of the edges that begin there
};

namespace StrokeOutline {

/// Curve points for each part between two points of a stroke.
constexpr int kSteps = 4;

/// How far path() may be off, in document units.
constexpr qreal kTolerance = 0.03;

/**
 * @brief The centreline of @p stroke, without the points that make no difference.
 * @param tolerance How far the drawn shape may be off, in document units.
 * @param first Begin at this point of the smoothed curve.
 * @param places Which points of the curve @p out has.
 *
 * A dot is a single point; empty for a stroke without points. From a point that
 * was kept it goes on as it did before, also if points were added at the end
 * (LiveInkMesh).
 */
void centreline(const VectorStroke& stroke, qreal tolerance, QVector<InkPoint>& out, int first = 0,
                QVector<int>* places = nullptr);

/// What to fill, at once and with Qt::WindingFill. Its parts overlap, but all go
/// around in the same direction: no holes, and translucent ink is even.
QPainterPath path(const VectorStroke& stroke, qreal tolerance = kTolerance);

} // namespace StrokeOutline
