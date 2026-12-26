#pragma once

// ============================================================================
// LiveInkMesh - the stroke being drawn, as triangles (R4 Task 4.7)
// ============================================================================
// A new point only changes the end of a stroke: the smoothed curve looks two
// points ahead. So the mesh has two parts, both strips for ink.vert:
//
// - settled(), which only gets longer, and never changes otherwise;
// - tail(), the last points, made again on every update.
//
// They meet in the same pair of vertices, and together they are the triangles
// that InkMesh makes of the finished stroke: nothing moves when the pen is
// lifted. An update costs the same however long the stroke is.
// ============================================================================

#include "InkMesh.h"

class LiveInkMesh {
public:
    /// The tail is settled in one go, when it has grown to so many points.
    static constexpr int kTailPoints = 64;

    /**
     * @brief Bring the mesh up to date with @p stroke, which has got more points
     *        or a new pressure at its last one; anything else starts it anew.
     * @param base Subtracted from the points, to keep the vertices near 0.
     * @param tolerance See StrokeOutline::centreline(). A mesh that is fine enough for it
     *        stays as it is.
     */
    void update(const VectorStroke& stroke, const QPointF& base, qreal tolerance);
    void clear() { *this = LiveInkMesh(m_starts + 1); }

    LiveInkMesh() = default;

    const QVector<InkVertex>& settled() const { return m_settled; }
    const QVector<InkVertex>& tail() const { return m_tail; }
    /// Another number: settled() is not a longer version of what it was.
    int starts() const { return m_starts; }

private:
    explicit LiveInkMesh(int starts) : m_starts(starts) {}

    QVector<InkVertex> m_settled, m_tail;
    int m_starts = 0;
    int m_from = 0;     ///< Where the tail begins, counted along the smoothed curve
    int m_points = 0;   ///< The stroke's, when last seen
    QString m_id;
    QColor m_color;
    qreal m_thickness = 0.0;
    QPointF m_base;
    qreal m_tolerance = 0.0;
};
