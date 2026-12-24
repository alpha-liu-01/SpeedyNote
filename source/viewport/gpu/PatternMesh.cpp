// ============================================================================
// PatternMesh - Implementation
// ============================================================================

#include "PatternMesh.h"

#include "SceneBackground.h"

#include <QTransform>

#include <cmath>

namespace {

/// @p polygon as ribbons. Where it turns sharply a new one begins: the round
/// ends make the corner.
QVector<QVector<InkPoint>> ribbonsOf(const QPolygonF& polygon, qreal halfWidth)
{
    constexpr qreal kStraightEnough = 0.9;  // cosine, about 25 degrees
    QVector<QPointF> points;
    for (const QPointF& p : polygon) {
        if (points.isEmpty() || p != points.last()) {
            points.append(p);
        }
    }
    QVector<QVector<InkPoint>> out;
    if (points.size() == 1) {
        out.append({{points.first(), QPointF(0, 1), halfWidth}});
    }
    QVector<InkPoint> ribbon;
    QPointF before;  // direction of the piece that ends at the point
    for (int i = 0; i + 1 < points.size(); ++i) {
        const QPointF d = points.at(i + 1) - points.at(i);
        const QPointF along = d / std::hypot(d.x(), d.y());
        const QPointF normal(-along.y(), along.x());
        if (i > 0) {
            if (QPointF::dotProduct(before, along) >= kStraightEnough) {
                const QPointF sum = QPointF(-before.y(), before.x()) + normal;
                ribbon.append({points.at(i), sum / std::hypot(sum.x(), sum.y()), halfWidth});
            } else {
                ribbon.append({points.at(i), QPointF(-before.y(), before.x()), halfWidth});
                out.append(ribbon);
                ribbon.clear();
            }
        }
        if (ribbon.isEmpty()) {
            ribbon.append({points.at(i), normal, halfWidth});
        }
        before = along;
    }
    if (!ribbon.isEmpty()) {
        ribbon.append({points.last(), QPointF(-before.y(), before.x()), halfWidth});
        out.append(ribbon);
    }
    return out;
}

} // namespace

PatternMesh PatternMesh::of(const PageBackground& background)
{
    using Kind = PageBackground::Item::Kind;
    PatternMesh out;
    for (const PageBackground::Item& item : background.items()) {
        Part part;
        part.firstRun = int(out.mesh.runs.size());
        if (item.kind != Kind::Image && !SceneBackground::isSolid(item)
            && !SceneBackground::isPainted(item)) {
            part.hairline = item.kind != Kind::Dot && item.width <= 0.0;
            const qreal half = part.hairline ? 0.5 : item.width / 2.0;
            QVector<QVector<InkPoint>> ribbons;
            if (item.kind == Kind::Dot) {
                ribbons.append({{item.p1, QPointF(0, 1), item.radius}});
            } else if (item.kind == Kind::Line) {
                ribbons = ribbonsOf(QPolygonF({item.p1, item.p2}), half);
            } else {
                // Curves fine enough for the closest zoom
                constexpr qreal kDetail = 16.0;
                for (const QPolygonF& polygon :
                     item.path.toSubpathPolygons(QTransform::fromScale(kDetail, kDetail))) {
                    ribbons += ribbonsOf(
                        QTransform::fromScale(1 / kDetail, 1 / kDetail).map(polygon), half);
                }
            }
            const bool translucent = item.kind == Kind::Path && item.color.alpha() < 255;
            bool newRun = true;
            item.forEach(QRectF(), [&](const QPointF& offset) {
                newRun |= translucent;
                for (QVector<InkPoint> ribbon : std::as_const(ribbons)) {
                    for (InkPoint& p : ribbon) {
                        p.pos += offset;
                    }
                    out.mesh.appendRibbon(ribbon, item.color, newRun, translucent);
                    newRun = false;
                }
            });
        }
        part.runs = int(out.mesh.runs.size()) - part.firstRun;
        out.parts.append(part);
    }
    return out;
}
