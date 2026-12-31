// ============================================================================
// StrokeOutline - Implementation
// ============================================================================

#include "StrokeOutline.h"

#include <QVarLengthArray>

#include <algorithm>
#include <cmath>

namespace {

using Joint = InkPoint::Joint;

/// Where the line turns by more than this (45 degrees), it needs a joint.
constexpr qreal kSharpCosine = 0.707;
/// Up to that, the edges meet in a corner, unless that sticks out this much.
constexpr qreal kCorner = 0.2;
/// If the width changes by more than this for each unit of the way, the brush
/// sticks out of the straight edges.
constexpr qreal kSteep = 0.35;
/// Joints of a line that is thinner than this many times the tolerance can't be seen.
constexpr qreal kThin = 4.0;
/// The edges run straight from one kept point to the next. So a point has to stay
/// where the line starts to turn (18 degrees), or it gets thinner all the way to a corner.
constexpr qreal kTurnCosine = 0.95;

QPointF leftOf(const QPointF& direction)
{
    return QPointF(-direction.y(), direction.x());
}

/// std::hypot() takes care of numbers that no page has, which costs a lot here.
qreal lengthOf(const QPointF& v)
{
    return std::sqrt(v.x() * v.x() + v.y() * v.y());
}

qreal cross(const QPointF& a, const QPointF& b)
{
    return a.x() * b.y() - a.y() * b.x();
}

/**
 * @brief The stroke's points with more of them in between, on a smooth curve.
 *
 * Uniform Catmull-Rom for place and pressure; it goes through the stored points.
 */
QVector<StrokePoint> smoothed(const QVector<StrokePoint>& points)
{
    constexpr int kSteps = StrokeOutline::kSteps;
    const int n = int(points.size());
    if (n < 3) {
        return points;
    }
    QVector<StrokePoint> result;
    result.reserve((n - 1) * kSteps + 1);
    result.append(points.first());
    for (int i = 0; i < n - 1; ++i) {
        const StrokePoint& p0 = points[std::max(0, i - 1)];
        const StrokePoint& p1 = points[i];
        const StrokePoint& p2 = points[i + 1];
        const StrokePoint& p3 = points[std::min(n - 1, i + 2)];
        for (int s = 1; s <= kSteps; ++s) {
            const qreal t = qreal(s) / kSteps;
            const qreal t2 = t * t;
            const qreal t3 = t2 * t;
            // q(t) = 0.5 * [ 2 P1 + (P2 - P0) t + (2 P0 - 5 P1 + 4 P2 - P3) t^2
            //                + (-P0 + 3 P1 - 3 P2 + P3) t^3 ]
            const auto at = [&](qreal a, qreal b, qreal c, qreal d) {
                return 0.5 * (2.0 * b + (c - a) * t + (2.0 * a - 5.0 * b + 4.0 * c - d) * t2
                              + (-a + 3.0 * b - 3.0 * c + d) * t3);
            };
            StrokePoint p;
            p.pos = QPointF(at(p0.pos.x(), p1.pos.x(), p2.pos.x(), p3.pos.x()),
                            at(p0.pos.y(), p1.pos.y(), p2.pos.y(), p3.pos.y()));
            p.pressure = qBound(0.1, at(p0.pressure, p1.pressure, p2.pressure, p3.pressure), 1.0);
            result.append(p);
        }
    }
    return result;
}

/// Whether the points between @p a and @p b lie on the straight, evenly
/// tapering ribbon from one to the other.
bool isStraight(const InkPoint* points, int a, int b, qreal tolerance)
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

void StrokeOutline::centreline(const VectorStroke& stroke, qreal tolerance, QVector<InkPoint>& out,
                               int first, QVector<int>* places)
{
    out.clear();
    out.reserve(stroke.points.size() * 2);
    if (places) {
        places->clear();
    }
    const auto keep = [&](const InkPoint& point, int place) {
        out.append(point);
        if (places) {
            places->append(place);
        }
    };
    const QVector<StrokePoint> curve = smoothed(stroke.points);
    const int count = int(curve.size());
    if (count == 0) {
        return;
    }
    if (count == 1) {
        keep({curve[0].pos, QPointF(0, 1), stroke.baseThickness * curve[0].pressure / 2.0}, 0);
        return;
    }

    // Which way it goes from each point to the next. If it stays where it is, that
    // is no turn.
    QVarLengthArray<QPointF, 512> ways(count - 1);
    QVarLengthArray<qreal, 512> lengths(count - 1);
    QPointF way(1, 0);
    for (int i = 0; i < count - 1; ++i) {
        const QPointF d = curve[i + 1].pos - curve[i].pos;
        lengths[i] = lengthOf(d);
        if (lengths[i] > 1e-4) {
            const bool isFirst = i > 0 && lengths[i - 1] <= 1e-4 && way == QPointF(1, 0);
            way = d / lengths[i];
            if (isFirst) {
                std::fill(ways.begin(), ways.begin() + i, way);
            }
        }
        ways[i] = way;
    }

    QVarLengthArray<InkPoint, 256> points(count);
    InkPoint* const all = points.data();
    const auto isSteep = [&](int from) {
        const qreal change = std::abs(all[from + 1].halfWidth - all[from].halfWidth);
        return change > kSteep * lengths[from] && change > tolerance;
    };
    for (int i = 0; i < count; ++i) {
        all[i].pos = curve[i].pos;
        all[i].halfWidth = stroke.baseThickness * curve[i].pressure / 2.0;
    }
    for (int i = 0; i < count; ++i) {
        InkPoint& p = all[i];
        const QPointF& before = ways[std::max(0, i - 1)];
        const QPointF& after = ways[std::min(i, count - 2)];
        const qreal turn = QPointF::dotProduct(before, after);  // the cosine
        // How much longer than halfWidth a corner is: at most 1.09 up to 45 degrees
        const bool isSharp = turn < kSharpCosine
            || (p.halfWidth > 2.0 && p.halfWidth * (std::sqrt(2.0 / (1.0 + turn)) - 1.0) > kCorner);
        if (p.halfWidth <= kThin * tolerance) {
            const QPointF both = before + after;
            const qreal length = lengthOf(both);
            p.normal = leftOf(length > 0.1 ? both / length : before);
        } else if ((i > 0 && isSteep(i - 1)) || (i < count - 1 && isSteep(i))) {
            p.joint = Joint::Brush;
        } else if (isSharp) {
            p.joint = Joint::Turn;
        } else {
            // Between the two, and longer: the edges are parallel to the line
            p.normal = leftOf(before + after) / (1.0 + turn);
        }
        if (p.joint != Joint::None) {
            p.normal = leftOf(before);
            p.nextNormal = leftOf(after);
        }
    }

    // Greedy: keep a point only where a straight piece can't go on. The look-back
    // is bounded, so this is O(points).
    constexpr int kMaxSkip = 16;
    int kept = first;
    const auto turns = [&](int next) {
        return QPointF::dotProduct(ways[std::max(0, kept - 1)], ways[std::min(next, count - 2)]) < kTurnCosine;
    };
    for (int i = first; i < count; ++i) {
        if (i == first || i == count - 1 || all[i].joint != Joint::None || i + 1 - kept > kMaxSkip
            || turns(i) || !isStraight(all, kept, i + 1, tolerance)) {
            keep(all[i], i);
            kept = i;
        }
    }
}

QPainterPath StrokeOutline::path(const VectorStroke& stroke, qreal tolerance)
{
    QVector<InkPoint> line;
    centreline(stroke, tolerance, line);
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    if (line.isEmpty()) {
        return path;
    }
    path.reserve(int(line.size()) * 2 + 32);

    // Everything goes around the way the brush does, or it would cut a hole
    const auto brush = [&](const InkPoint& p) {
        const qreal r = p.halfWidth;
        if (!(r > 0.0)) {
            return;
        }
        constexpr qreal kappa = 0.5522847498;  // a quarter of a circle as a cubic curve
        const qreal k = r * kappa;
        const qreal x = p.pos.x(), y = p.pos.y();
        path.moveTo(x + r, y);
        path.cubicTo(x + r, y + k, x + k, y + r, x, y + r);
        path.cubicTo(x - k, y + r, x - r, y + k, x - r, y);
        path.cubicTo(x - r, y - k, x - k, y - r, x, y - r);
        path.cubicTo(x + k, y - r, x + r, y - k, x + r, y);
        path.closeSubpath();
    };
    const auto triangle = [&](const QPointF& a, QPointF b, QPointF c) {
        const qreal area = cross(b - a, c - a);
        if (area == 0.0) {
            return;
        }
        if (area < 0.0) {
            std::swap(b, c);
        }
        path.moveTo(a);
        path.lineTo(b);
        path.lineTo(c);
        path.closeSubpath();
    };

    if (line.size() == 1) {
        brush(line.first());
        return path;
    }
    // The edges of the part that isn't in the path yet. The right one is there
    // already. The left one goes back, so it is kept: with a corner that has to be
    // round, as the end of a curve, its two control points and its start.
    struct Edge { QPointF pos; bool curved = false; QPointF c1, c2; };
    QVarLengthArray<Edge, 256> left;
    QPointF lastLeft, lastRight;
    bool isOpen = false;
    const InkPoint* roundStart = nullptr;  // of what is open: it has the stroke's round end
    const auto start = [&](const InkPoint& p) {
        const QPointF side = (p.joint == Joint::None ? p.normal : p.nextNormal) * p.halfWidth;
        lastLeft = p.pos + side;
        lastRight = p.pos - side;
        isOpen = false;
    };
    const auto open = [&]() {
        if (!isOpen) {
            path.moveTo(lastRight);
            left.clear();
            left.append({lastLeft});
            isOpen = true;
        }
    };
    /// Half around the brush at @p p, from one side to the other
    const auto halfTurn = [&](const InkPoint& p, const QPointF& from) {
        constexpr qreal kappa = 0.5522847498;
        const QPointF side = from * p.halfWidth, ahead = leftOf(side);
        path.cubicTo(p.pos + side + ahead * kappa, p.pos + ahead + side * kappa, p.pos + ahead);
        path.cubicTo(p.pos + ahead - side * kappa, p.pos - side + ahead * kappa, p.pos - side);
    };
    const auto finish = [&](const InkPoint* roundEnd = nullptr) {
        if (!isOpen) {
            return;
        }
        if (roundEnd) {
            halfTurn(*roundEnd, -roundEnd->normal);
        } else {
            path.lineTo(left.last().pos);
        }
        for (qsizetype i = left.size() - 1; i > 0; --i) {
            if (left[i].curved) {
                path.cubicTo(left[i].c2, left[i].c1, left[i - 1].pos);
            } else {
                path.lineTo(left[i - 1].pos);
            }
        }
        if (roundStart) {
            halfTurn(*roundStart, roundStart->normal);
            roundStart = nullptr;
        }
        path.closeSubpath();
        isOpen = false;
    };
    // Around the outer side of a turn, in arcs that a cubic curve can follow
    const auto corner = [&](const InkPoint& p) {
        const bool toLeft = cross(p.normal, p.nextNormal) > 0;  // then the right side is outside
        const qreal sign = toLeft ? -1.0 : 1.0;
        const qreal angle = std::acos(qBound(-1.0, QPointF::dotProduct(p.normal, p.nextNormal), 1.0));
        const int arcs = angle > M_PI_2 + 0.01 ? 2 : 1;
        const qreal turn = (toLeft ? angle : -angle) / arcs;
        const qreal k = std::tan(std::abs(turn) / 4.0) * 4.0 / 3.0 * p.halfWidth;
        QPointF from = p.normal * sign;
        for (int i = 1; i <= arcs; ++i) {
            const qreal c = std::cos(turn), sn = std::sin(turn);
            const QPointF to = i == arcs ? p.nextNormal * sign
                                         : QPointF(from.x() * c - from.y() * sn, from.x() * sn + from.y() * c);
            const qreal way = toLeft ? k : -k;
            const QPointF c1 = p.pos + from * p.halfWidth + leftOf(from) * way;
            const QPointF c2 = p.pos + to * p.halfWidth - leftOf(to) * way;
            const QPointF end = p.pos + to * p.halfWidth;
            if (toLeft) {
                path.cubicTo(c1, c2, end);
            } else {
                left.append({end, true, c1, c2});
            }
            from = to;
        }
        // The other side goes through the middle: then no part goes backwards
        const QPointF side = p.nextNormal * p.halfWidth;
        if (toLeft) {
            left.append({p.pos});
            left.append({p.pos + side});
        } else {
            path.lineTo(p.pos);
            path.lineTo(p.pos - side);
        }
        lastLeft = p.pos + side;
        lastRight = p.pos - side;
    };

    start(line.first());
    if (line.first().joint == Joint::None) {
        roundStart = &line.first();
    } else {
        brush(line.first());
    }
    for (qsizetype i = 1; i < line.size(); ++i) {
        const InkPoint& p = line[i];
        const QPointF l = p.pos + p.normal * p.halfWidth, r = p.pos - p.normal * p.halfWidth;
        const QPointF a = r - lastRight, b = l - r, c = lastLeft - l, d = lastRight - lastLeft;
        if (cross(a, b) >= 0 && cross(b, c) >= 0 && cross(c, d) >= 0 && cross(d, a) >= 0) {
            open();
            path.lineTo(r);
            left.append({l});
        } else {
            // In a turn that is tighter than the brush is wide, the inner edge goes
            // backwards
            if (!isOpen && roundStart) {
                brush(*roundStart);
                roundStart = nullptr;
            }
            finish();
            triangle(lastLeft, lastRight, l);
            triangle(lastRight, l, r);
        }
        lastLeft = l;
        lastRight = r;
        if (i == line.size() - 1 && p.joint == Joint::None && isOpen) {
            finish(&p);
        } else if (i == line.size() - 1 || p.joint == Joint::Brush) {
            finish();
            brush(p);
            start(p);
        } else if (p.joint == Joint::Turn) {
            open();
            corner(p);
        }
    }
    return path;
}
