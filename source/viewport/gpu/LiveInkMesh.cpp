// ============================================================================
// LiveInkMesh - Implementation
// ============================================================================

#include "LiveInkMesh.h"

#include <algorithm>

void LiveInkMesh::update(const VectorStroke& stroke, const QPointF& base, qreal tolerance)
{
    const int count = int(stroke.points.size());
    if (stroke.id != m_id || count < m_points || stroke.color != m_color
        || stroke.baseThickness != m_thickness || base != m_base
        || m_tolerance > tolerance * InkRibbon::kMaxExcess) {
        clear();
        m_id = stroke.id;
        m_color = stroke.color;
        m_thickness = stroke.baseThickness;
        m_base = base;
        m_tolerance = tolerance;
    }
    m_points = count;
    m_tail.clear();
    if (count == 0) {
        return;
    }

    // The part from the tail on. Its first curve point has a neighbour on the
    // curve before it, which takes two more points to be right.
    constexpr int kSteps = StrokeOutline::kSteps;
    const int skipped = std::max(0, m_from / kSteps - 2);
    VectorStroke part = stroke;
    part.points = stroke.points.mid(skipped);
    for (StrokePoint& p : part.points) {
        p.pos -= base;
    }
    QVector<InkPoint> ribbon;
    QVector<int> places;  // of its points on the curve
    StrokeOutline::centreline(part, m_tolerance, ribbon, m_from - skipped * kSteps, &places);

    // Final is what neither a point to come nor a new pressure at the last one
    // can change: the curve up to three points before the end. Whether a point
    // on it is kept depends on the one after it.
    int kept = 0;
    if (count - m_from / kSteps > kTailPoints) {
        const int final = kSteps * (count - 3 - skipped) - 1;
        kept = int(std::upper_bound(places.cbegin(), places.cend(), final) - places.cbegin()) - 1;
    }
    const auto append = [&](int begin, int end, bool finish, QVector<InkVertex>& out) {
        InkMesh::appendRibbon(ribbon.constData() + begin, end - begin, stroke.color,
                              m_from == 0, finish, out);
    };
    if (kept > 0) {
        const qsizetype before = m_settled.size();
        append(0, kept + 1, false, m_settled);
        if (m_from != 0) {
            m_settled.remove(before, 2);  // the pair at which the tail began is there already
        }
        m_from = skipped * kSteps + places.at(kept);
    }
    append(std::max(kept, 0), int(ribbon.size()), true, m_tail);
}
