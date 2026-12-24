// ============================================================================
// InkRibbon - Implementation
// ============================================================================

#include "InkRibbon.h"

#include "../../layers/VectorLayer.h"

#include <cmath>

namespace {

/// Whether the points between @p a and @p b lie on the straight, evenly
/// tapering ribbon from one to the other.
bool isStraight(const QVector<InkPoint>& points, int a, int b, qreal tolerance)
{
    const QPointF from = points[a].pos;
    QPointF along = points[b].pos - from;
    const qreal length = std::sqrt(QPointF::dotProduct(along, along));
    if (length <= 0.0) {
        return false;
    }
    along /= length;
    const qreal startWidth = points[a].halfWidth;
    const qreal taper = (points[b].halfWidth - startWidth) / length;
    for (int i = a + 1; i < b; ++i) {
        const QPointF d = points[i].pos - from;
        const qreal t = QPointF::dotProduct(d, along);
        if (t < 0.0 || t > length) {
            return false;  // doubles back
        }
        const qreal off = d.x() * along.y() - d.y() * along.x();
        const qreal width = startWidth + taper * t;
        if (std::abs(off) + std::abs(points[i].halfWidth - width) > tolerance) {
            return false;
        }
    }
    return true;
}

} // namespace

void InkRibbon::build(const VectorStroke& stroke, qreal tolerance, QVector<InkPoint>& out,
                      int first, QVector<int>* places)
{
    out.clear();
    if (places) {
        places->clear();
    }
    const VectorLayer::StrokePolygonResult shape = VectorLayer::buildStrokePolygon(stroke);
    if (shape.isSinglePoint) {
        out.append({shape.startCapCenter, QPointF(0, 1), shape.startCapRadius});
        if (places) {
            places->append(0);
        }
        return;
    }

    // The polygon is the left edge forwards, then the right edge backwards.
    const QPolygonF& polygon = shape.polygon;
    const int count = int(polygon.size() / 2);
    QVector<InkPoint> all;
    all.reserve(count);
    for (int i = 0; i < count; ++i) {
        const QPointF left = polygon[i];
        const QPointF right = polygon[2 * count - 1 - i];
        const QPointF half = (left - right) / 2.0;
        const qreal width = std::hypot(half.x(), half.y());
        all.append({(left + right) / 2.0, width > 0 ? half / width : QPointF(0, 1), width});
    }

    // Greedy: keep a point only where a straight piece can't go on. The look-back
    // is bounded, so this is O(points).
    constexpr int kMaxSkip = 16;
    int kept = first;
    for (int i = first; i < count; ++i) {
        if (i == first || i == count - 1 || i + 1 - kept > kMaxSkip
            || !isStraight(all, kept, i + 1, tolerance)) {
            out.append(all[i]);
            if (places) {
                places->append(i);
            }
            kept = i;
        }
    }
}

QRectF InkRibbon::bounds(const VectorStroke& stroke)
{
    const qreal reach = stroke.maxHalfWidth();
    return stroke.boundingBox.adjusted(-reach, -reach, reach, reach);
}

size_t InkRibbon::exclusionKey(const QSet<QString>& ids)
{
    size_t key = 0;
    for (const QString& id : ids) {
        key += qHash(id, size_t(0x9e3779b9)) | 1u;  // order-independent
    }
    return key;
}
