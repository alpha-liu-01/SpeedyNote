// ============================================================================
// Shape - Implementation
// ============================================================================

#include "Shape.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QLineF>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>

namespace {

using Kind = Shape::Kind;

constexpr const char* kNames[] = {"", "line", "arrow", "rectangle", "ellipse", "triangle", "polygon"};

/// The first point after a corner is so far from it, in document units.
constexpr qreal kAtCorner = 0.3;
/// And each part is so much longer than the one before. A smooth curve overshoots from five on.
constexpr qreal kLonger = 4.0;

qreal dot(QPointF a, QPointF b) { return a.x() * b.x() + a.y() * b.y(); }
qreal cross(QPointF a, QPointF b) { return a.x() * b.y() - a.y() * b.x(); }
qreal lengthOf(QPointF v) { return std::hypot(v.x(), v.y()); }
qreal apart(QPointF a, QPointF b) { return lengthOf(a - b); }

qreal fromSegment(QPointF p, QPointF a, QPointF b)
{
    const QPointF way = b - a;
    const qreal square = dot(way, way);
    const qreal t = square > 0.0 ? qBound(0.0, dot(p - a, way) / square, 1.0) : 0.0;
    return apart(p, a + way * t);
}

/// The points of a line from the last of @p out to @p to.
void lineTo(QVector<QPointF>& out, QPointF to, qreal longest)
{
    const QPointF from = out.last();
    const qreal length = apart(from, to);
    QVector<qreal> places;
    // From both ends, until what is left in the middle is short enough
    qreal at = 0.0, left = length, part = kAtCorner / kLonger;
    const qreal most = longest > 0.0 ? qMax(longest, kAtCorner) : length;
    while (left > (places.isEmpty() ? 0.0 : qMin(most, kLonger * part))) {
        part = std::min({kLonger * part, left / 4, most});
        at += part;
        left -= 2 * part;
        places.append(at);
    }
    for (const qreal place : std::as_const(places)) {
        out.append(from + (to - from) * (place / length));
    }
    for (auto it = places.crbegin(); it != places.crend(); ++it) {
        out.append(to - (to - from) * (*it / length));
    }
    out.append(to);
}

/// How many points an ellipse has. Even a large one must look round, also close up.
int stepsOf(const QVector<QPointF>& ends, qreal longest)
{
    const qreal radius = qMax(apart(ends[0], ends[2]), apart(ends[1], ends[3])) / 2.0;
    const int steps = 4 * qBound(6, int(std::ceil(std::sqrt(radius) * 1.2)), 30);
    return longest > 0.0 ? qMax(steps, 4 * int(std::ceil(radius * M_PI / 2 / longest))) : steps;
}

QPointF onEllipse(const QVector<QPointF>& ends, qreal angle)
{
    const QPointF centre = (ends[0] + ends[2]) / 2.0;
    return centre + (ends[0] - ends[2]) / 2.0 * std::cos(angle) + (ends[1] - ends[3]) / 2.0 * std::sin(angle);
}

/// So many points of an ellipse come again at its end, or one would see where it begins.
constexpr int kOver = 2;

/// The two barbs of an arrow.
QPair<QPointF, QPointF> barbs(QPointF from, QPointF tip, qreal thickness)
{
    const qreal length = apart(from, tip);
    if (length <= 0.0) {
        return {tip, tip};
    }
    const QPointF back = (from - tip) / length;
    const QPointF side(-back.y(), back.x());
    const qreal size = qMin(12.0 + 4.0 * thickness, length * 0.6);
    constexpr qreal kAngle = 0.5;  // 29 degrees
    const QPointF along = back * size * std::cos(kAngle), off = side * size * std::sin(kAngle);
    return {tip + along + off, tip + along - off};
}

// ----- Recognizing -----

QVector<QPointF> resampled(const QVector<QPointF>& points, int count)
{
    QVector<qreal> way{0.0};
    for (int i = 1; i < points.size(); ++i) {
        way.append(way.last() + apart(points[i - 1], points[i]));
    }
    QVector<QPointF> out;
    int i = 1;
    for (int k = 0; k < count; ++k) {
        const qreal at = way.last() * k / (count - 1);
        while (i < points.size() - 1 && way[i] < at) {
            ++i;
        }
        const qreal part = way[i] - way[i - 1];
        out.append(points[i - 1] + (points[i] - points[i - 1]) * (part > 0.0 ? (at - way[i - 1]) / part : 0.0));
    }
    return out;
}

/// Which points it takes to stay within @p off of all of them (Douglas and Peucker).
void needed(const QVector<QPointF>& points, int from, int to, qreal off, QVector<int>& out)
{
    int furthest = -1;
    qreal most = off;
    for (int i = from + 1; i < to; ++i) {
        if (const qreal d = fromSegment(points[i], points[from], points[to]); d > most) {
            most = d;
            furthest = i;
        }
    }
    if (furthest >= 0) {
        needed(points, from, furthest, off, out);
        needed(points, furthest, to, off, out);
    } else {
        out.append(to);
    }
}

/// The corners of what goes around in @p ring (closed: the last is next to the first).
QVector<QPointF> cornersOf(const QVector<QPointF>& ring, qreal size)
{
    const int n = int(ring.size());
    QPointF centre;
    for (const QPointF& p : ring) {
        centre += p / n;
    }
    // Begin at what is certainly a corner
    const auto start1 = std::max_element(ring.cbegin(), ring.cend(), [&](QPointF a, QPointF b) { return apart(a, centre) < apart(b, centre); });
    QVector<QPointF> all;
    for (int i = 0; i <= n; ++i) {
        all.append(ring[(int(start1 - ring.cbegin()) + i) % n]);
    }
    int half = 0;
    for (int i = 1; i < n; ++i) {
        half = apart(all[i], all[0]) > apart(all[half], all[0]) ? i : half;
    }
    QVector<int> at{0};
    needed(all, 0, half, 0.055 * size, at);
    needed(all, half, n, 0.055 * size, at);
    at.removeLast();  // the first one again

    // Those that are hardly corners, or right next to another
    for (bool again = true; again && at.size() > 3;) {
        again = false;
        for (int i = 0; i < at.size() && at.size() > 3; ++i) {
            const QPointF before = all[at[(i + at.size() - 1) % at.size()]], here = all[at[i]], after = all[at[(i + 1) % at.size()]];
            const qreal turn = std::abs(std::atan2(cross(here - before, after - here), dot(here - before, after - here)));
            if (turn < 0.42 || apart(here, after) < 0.11 * size) {  // 24 degrees
                at.removeAt(i);
                again = true;
                break;
            }
        }
    }

    // Corners are drawn round: the sides say better where they would meet
    const int k = int(at.size());
    struct Side { QPointF at, way; bool good; };
    QVector<Side> sides;
    for (int i = 0; i < k; ++i) {
        const int a = at[i], b = i + 1 < k ? at[i + 1] : n;
        const int from = a + (b - a) / 5, to = b - (b - a) / 5;
        QPointF middle;
        for (int j = from; j <= to; ++j) {
            middle += all[j] / (to - from + 1);
        }
        qreal xx = 0, xy = 0, yy = 0;
        for (int j = from; j <= to; ++j) {
            const QPointF d = all[j] - middle;
            xx += d.x() * d.x(); xy += d.x() * d.y(); yy += d.y() * d.y();
        }
        const qreal angle = 0.5 * std::atan2(2 * xy, xx - yy);
        sides.append({middle, QPointF(std::cos(angle), std::sin(angle)), to - from >= 2});
    }
    QVector<QPointF> corners;
    for (int i = 0; i < k; ++i) {
        const Side &a = sides[(i + k - 1) % k], &b = sides[i];
        QPointF corner = all[at[i]];
        if (const qreal c = cross(a.way, b.way); a.good && b.good && std::abs(c) > 0.2) {
            const QPointF meet = a.at + a.way * (cross(b.at - a.at, b.way) / c);
            corner = apart(meet, corner) < 0.15 * size ? meet : corner;
        }
        corners.append(corner);
    }
    return corners;
}

/// How far @p ring is from the sides, on average.
qreal offPolygon(const QVector<QPointF>& ring, const QVector<QPointF>& corners)
{
    qreal sum = 0.0;
    for (const QPointF& p : ring) {
        qreal least = std::numeric_limits<qreal>::max();
        for (int i = 0; i < corners.size(); ++i) {
            least = qMin(least, fromSegment(p, corners[i], corners[(i + 1) % corners.size()]));
        }
        sum += least;
    }
    return sum / ring.size();
}

/// An ellipse around @p ring whose first axis has the angle @p angle, and how far it is off.
QVector<QPointF> ellipseAround(const QVector<QPointF>& ring, qreal angle, qreal& off)
{
    const QPointF x(std::cos(angle), std::sin(angle)), y(-x.y(), x.x());
    qreal left = 1e30, right = -1e30, top = 1e30, bottom = -1e30;
    for (const QPointF& p : ring) {
        left = qMin(left, dot(p, x)); right = qMax(right, dot(p, x));
        top = qMin(top, dot(p, y)); bottom = qMax(bottom, dot(p, y));
    }
    const qreal rx = qMax(1e-6, (right - left) / 2), ry = qMax(1e-6, (bottom - top) / 2);
    const QPointF centre = x * (left + right) / 2 + y * (top + bottom) / 2;
    off = 0.0;
    for (const QPointF& p : ring) {
        const QPointF d = p - centre;
        const qreal r = std::hypot(dot(d, x) / rx, dot(d, y) / ry);
        off += r > 0.0 ? lengthOf(d) * std::abs(1.0 - 1.0 / r) / ring.size() : qMin(rx, ry) / ring.size();
    }
    return {centre + x * rx, centre + y * ry, centre - x * rx, centre - y * ry};
}

/// @p angle, or the next multiple of @p step if that is within @p slack (radians).
qreal upright(qreal angle, qreal step, qreal slack)
{
    const qreal next = std::round(angle / step) * step;
    return std::abs(angle - next) < slack ? next : angle;
}

Shape rectangleOf(const QVector<QPointF>& c)
{
    // The way of the longer sides counts more
    const QPointF one = (c[1] - c[0]) + (c[2] - c[3]), two = (c[2] - c[1]) + (c[3] - c[0]);
    const QPointF across(two.y(), -two.x());
    const QPointF both = one + (dot(across, one) < 0 ? -across : across);
    const qreal angle = upright(std::atan2(both.y(), both.x()), M_PI / 2, 0.16);  // 9 degrees
    const QPointF x(std::cos(angle), std::sin(angle)), y(-x.y(), x.x());
    qreal w = std::abs(dot(one, x)) / 2, h = std::abs(dot(two, y)) / 2;
    if (std::abs(w - h) < 0.1 * qMax(w, h)) {
        w = h = (w + h) / 2;
    }
    const QPointF centre = (c[0] + c[1] + c[2] + c[3]) / 4, a = x * w / 2, b = y * h / 2;
    return {Kind::Rectangle, {centre - a - b, centre + a - b, centre + a + b, centre - a + b}};
}

} // namespace

// ============================================================================
// Strokes
// ============================================================================

QString Shape::nameOf(Kind kind) { return QLatin1String(kNames[int(kind)]); }

Shape::Kind Shape::kindOf(const QString& name)
{
    for (int i = 1; i < int(std::size(kNames)); ++i) {
        if (name == QLatin1String(kNames[i])) {
            return Kind(i);
        }
    }
    return Kind::None;
}

void Shape::applyTo(VectorStroke& stroke, qreal pressure, qreal longest) const
{
    if (!isValid() || corners.size() < 2) {
        return;
    }
    QVector<QPointF> line;
    QJsonArray at;
    if (kind == Kind::Ellipse) {
        const int steps = stepsOf(corners, longest);
        for (int i = 0; i <= steps + kOver; ++i) {
            line.append(onEllipse(corners, 2 * M_PI * i / steps));
        }
        at = {0, steps / 4, steps / 2, steps * 3 / 4};
    } else {
        line.append(corners.first());
        at.append(0);
        const auto to = [&](QPointF corner) {
            lineTo(line, corner, longest);
            at.append(line.size() - 1);
        };
        if (kind == Kind::Line) {
            // Nothing to smooth
            const int parts = longest > 0.0 ? qMax(1, int(std::ceil(apart(corners[0], corners[1]) / longest))) : 1;
            for (int i = 1; i <= parts; ++i) {
                line.append(corners[0] + (corners[1] - corners[0]) * i / parts);
            }
            at.append(parts);
        } else if (kind == Kind::Arrow) {
            const auto [left, right] = barbs(corners[0], corners[1], stroke.baseThickness * pressure);
            for (const QPointF& corner : {corners[1], left, corners[1], right}) {
                to(corner);
            }
        } else {
            for (int i = 1; i <= corners.size(); ++i) {
                to(corners[i % corners.size()]);
            }
        }
    }
    stroke.points.clear();
    stroke.points.reserve(line.size());
    for (const QPointF& p : std::as_const(line)) {
        StrokePoint point;
        point.pos = p;
        point.pressure = pressure;
        stroke.points.append(point);
    }
    stroke.unknown.insert(QStringLiteral("shape"), QJsonObject{{QStringLiteral("kind"), nameOf(kind)}, {QStringLiteral("at"), at}});
    stroke.part = {};
    stroke.updateBoundingBox();
}

Shape Shape::of(const VectorStroke& stroke)
{
    if (!mayBe(stroke)) {
        return {};
    }
    const QJsonObject field = stroke.unknown.value(QLatin1String("shape")).toObject();
    Shape shape;
    shape.kind = kindOf(field.value(QLatin1String("kind")).toString());
    const QJsonArray at = field.value(QLatin1String("at")).toArray();
    const int points = int(stroke.points.size());
    int before = -1;
    for (const QJsonValue& value : at) {
        const int i = value.toInt(-1);
        if (i <= before || i >= points) {
            return {};
        }
        shape.corners.append(stroke.points[i].pos);
        before = i;
    }
    const int count = int(at.size());
    if (shape.kind == Kind::Ellipse) {
        const int steps = count == 4 ? at[1].toInt() * 4 : 0;
        if (steps < 4 || points != steps + kOver + 1) {
            return {};
        }
        const qreal slack = 0.2 + 0.01 * (apart(shape.corners[0], shape.corners[2]) + apart(shape.corners[1], shape.corners[3]));
        for (int i = 0; i < points; ++i) {
            if (apart(stroke.points[i].pos, onEllipse(shape.corners, 2 * M_PI * i / steps)) > slack) {
                return {};
            }
        }
        return shape;
    }
    const bool fits = shape.kind == Kind::Line ? count == 2
                    : shape.kind == Kind::Arrow ? count == 5
                    : shape.kind == Kind::Rectangle ? count == 5
                    : shape.kind == Kind::Triangle ? count == 4
                    : shape.kind == Kind::Polygon ? count >= 4 : false;
    if (!fits || at[0].toInt() != 0 || before != points - 1) {
        return {};
    }
    // All others lie between them
    for (int c = 1; c < count; ++c) {
        const QPointF a = shape.corners[c - 1], b = shape.corners[c];
        for (int i = at[c - 1].toInt() + 1; i < at[c].toInt(); ++i) {
            if (fromSegment(stroke.points[i].pos, a, b) > 0.1 + 0.002 * apart(a, b)) {
                return {};
            }
        }
    }
    if (shape.kind == Kind::Arrow) {
        shape.corners.resize(2);
    } else if (shape.kind != Kind::Line) {
        if (apart(shape.corners.first(), shape.corners.last()) > 0.1) {
            return {};
        }
        shape.corners.removeLast();
    }
    return shape;
}

// ============================================================================
// Making and changing one
// ============================================================================

Shape Shape::pulled(Kind kind, QPointF from, QPointF to, bool regular)
{
    if (kind == Kind::Line || kind == Kind::Arrow) {
        if (regular) {
            const QPointF way = to - from;
            const qreal angle = std::round(std::atan2(way.y(), way.x()) / (M_PI / 12)) * (M_PI / 12);
            to = from + QPointF(std::cos(angle), std::sin(angle)) * lengthOf(way);
        }
        return {kind, {from, to}};
    }
    if (regular) {
        const QPointF way = to - from;
        const qreal size = qMax(std::abs(way.x()), std::abs(way.y()));
        to = from + QPointF(way.x() < 0 ? -size : size, way.y() < 0 ? -size : size);
    }
    const QRectF box = QRectF(from, to).normalized();
    const QPointF c = box.center();
    switch (kind) {
    case Kind::Rectangle:
        return {kind, {box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft()}};
    case Kind::Ellipse:
        return {kind, {{box.right(), c.y()}, {c.x(), box.bottom()}, {box.left(), c.y()}, {c.x(), box.top()}}};
    case Kind::Triangle:
        // Its tip is where one began, so it can also point down
        return {kind, {{c.x(), from.y()}, {box.right(), to.y()}, {box.left(), to.y()}}};
    default:
        return {};
    }
}

Shape Shape::recognized(const QVector<StrokePoint>& drawn, qreal unit, Kind wanted)
{
    QVector<QPointF> points;
    for (const StrokePoint& p : drawn) {
        if (points.isEmpty() || apart(points.last(), p.pos) > 1e-6) {
            points.append(p.pos);
        }
    }
    if (points.size() < 3) {
        return points.size() == 2 && wanted == Kind::None && apart(points[0], points[1]) > 16 * unit ? Shape{Kind::Line, points} : Shape{};
    }
    const auto [l, r] = std::minmax_element(points.cbegin(), points.cend(), [](QPointF a, QPointF b) { return a.x() < b.x(); });
    const auto [t, b] = std::minmax_element(points.cbegin(), points.cend(), [](QPointF a, QPointF b) { return a.y() < b.y(); });
    const qreal size = std::hypot(r->x() - l->x(), b->y() - t->y());
    if (size < 16 * unit) {
        return {};
    }
    QVector<QPointF> even = resampled(points, 96);
    qreal length = 0.0;
    for (int i = 1; i < points.size(); ++i) {
        length += apart(points[i - 1], points[i]);
    }
    const QPointF first = points.first(), last = points.last();
    const qreal gap = apart(first, last);

    // ----- A line -----
    if (wanted == Kind::None && gap > 0.88 * length) {
        qreal most = 0.0;
        for (const QPointF& p : std::as_const(even)) {
            most = qMax(most, fromSegment(p, first, last));
        }
        if (most < 0.06 * gap) {
            const qreal angle = std::atan2(last.y() - first.y(), last.x() - first.x());
            const qreal better = upright(angle, M_PI / 2, 0.05);  // 3 degrees
            const QPointF middle = (first + last) / 2, half = QPointF(std::cos(better), std::sin(better)) * gap / 2;
            return better == angle ? Shape{Kind::Line, {first, last}} : Shape{Kind::Line, {middle - half, middle + half}};
        }
    }

    const bool closed = wanted == Kind::Polygon || (gap < 0.25 * size && length > 1.6 * size);
    if (!closed) {
        // ----- An arrow: a long line, and what comes then stays near its end, on both sides -----
        QVector<int> at{0};
        needed(even, 0, int(even.size()) - 1, 0.045 * size, at);
        if (at.size() < 4 || at.size() > 6) {
            return {};
        }
        const QPointF from = even[at[0]], tip = even[at[1]];
        const qreal shaft = apart(from, tip);
        if (shaft < 0.4 * length) {
            return {};
        }
        const QPointF way = (tip - from) / shaft;
        qreal left = 0.0, right = 0.0;
        for (int i = at[1]; i < even.size(); ++i) {
            const QPointF d = even[i] - tip;
            if (lengthOf(d) > 0.6 * shaft || dot(d, way) > 0.12 * shaft) {
                return {};
            }
            left = qMin(left, cross(way, d));
            right = qMax(right, cross(way, d));
        }
        if (left > -0.06 * shaft || right < 0.06 * shaft) {
            return {};
        }
        const qreal angle = std::atan2(way.y(), way.x());
        const qreal better = upright(angle, M_PI / 2, 0.05);
        return {Kind::Arrow, {from, from + QPointF(std::cos(better), std::sin(better)) * shaft}};
    }

    // ----- Something that goes around -----
    // What overlaps at the end, or sticks out, isn't part of it
    int start = 0, end = int(even.size()) - 1;
    qreal least = apart(even[start], even[end]);
    for (int i = 0; i < int(even.size()) / 6; ++i) {
        for (int j = int(even.size()) - 1; j >= int(even.size()) * 5 / 6; --j) {
            if (const qreal d = apart(even[i], even[j]); d < least * 0.5) {
                least = d;
                start = i;
                end = j;
            }
        }
    }
    QVector<QPointF> around = even.mid(start, end - start + 1);
    around.append(around.first());
    QVector<QPointF> ring = resampled(around, 97);
    ring.removeLast();

    QVector<QPointF> corners = cornersOf(ring, size);
    const qreal offCorners = corners.size() >= 3 ? offPolygon(ring, corners) : size;
    if (wanted == Kind::None) {
        // Which way it lies
        QPointF centre;
        for (const QPointF& p : std::as_const(ring)) {
            centre += p / ring.size();
        }
        qreal xx = 0, xy = 0, yy = 0;
        for (const QPointF& p : std::as_const(ring)) {
            const QPointF d = p - centre;
            xx += d.x() * d.x(); xy += d.x() * d.y(); yy += d.y() * d.y();
        }
        const qreal angle = 0.5 * std::atan2(2 * xy, xx - yy);
        qreal offUpright = 0.0, offTurned = 0.0;
        QVector<QPointF> ellipse = ellipseAround(ring, 0.0, offUpright);
        const QVector<QPointF> slanted = ellipseAround(ring, angle, offTurned);
        qreal off = offUpright;
        if (offTurned < 0.6 * offUpright && std::abs(std::remainder(angle, M_PI / 2)) > 0.14) {
            ellipse = slanted;
            off = offTurned;
        }
        // With many corners it is rather round
        const qreal fair = corners.size() <= 4 ? 1.0 : 0.6;
        if (qMin(off, offCorners) > 0.05 * size) {
            return {};
        }
        if (off <= offCorners * fair || corners.size() > 8 || (corners.size() > 4 && off < 0.02 * size)) {
            const qreal rx = apart(ellipse[0], ellipse[2]) / 2, ry = apart(ellipse[1], ellipse[3]) / 2;
            if (std::abs(rx - ry) < 0.13 * qMax(rx, ry)) {
                const QPointF c = (ellipse[0] + ellipse[2]) / 2;
                const qreal radius = (rx + ry) / 2;
                ellipse = {c + QPointF(radius, 0), c + QPointF(0, radius), c - QPointF(radius, 0), c - QPointF(0, radius)};
            }
            return {Kind::Ellipse, ellipse};
        }
    }
    if (corners.size() < 3) {
        return {};
    }
    if (corners.size() == 3) {
        // One side level, if it nearly is
        for (int i = 0; i < 3; ++i) {
            QPointF &a = corners[i], &c = corners[(i + 1) % 3];
            if (std::abs(a.y() - c.y()) < 0.09 * std::abs(a.x() - c.x())) {
                a.setY((a.y() + c.y()) / 2);
                c.setY(a.y());
                break;
            }
        }
        return {Kind::Triangle, corners};
    }
    if (corners.size() == 4) {
        bool square = true;
        for (int i = 0; i < 4; ++i) {
            const QPointF a = corners[(i + 3) % 4] - corners[i], c = corners[(i + 1) % 4] - corners[i];
            square = square && std::abs(dot(a, c)) < 0.31 * lengthOf(a) * lengthOf(c);  // 18 degrees off
        }
        if (square) {
            return rectangleOf(corners);
        }
    }
    return {Kind::Polygon, corners};
}

Shape Shape::withCorner(int index, QPointF at, bool regular) const
{
    Shape shape = *this;
    if (index < 0 || index >= corners.size()) {
        return shape;
    }
    if (kind == Kind::Line || kind == Kind::Arrow) {
        const Shape line = pulled(kind, corners[1 - index], at, regular);
        shape.corners[index] = line.corners[1];
    } else if (kind == Kind::Rectangle) {
        // In the directions of its own sides
        const QPointF fixed = corners[(index + 2) % 4];
        const QPointF a = corners[(index + 1) % 4] - fixed, b = corners[(index + 3) % 4] - fixed;
        const qreal area = cross(a, b);
        if (std::abs(area) < 1e-6) {
            return shape;
        }
        const qreal la = lengthOf(a), lb = lengthOf(b);
        qreal u = cross(at - fixed, b) / area, v = cross(a, at - fixed) / area;
        if (regular) {
            const qreal side = qMax(std::abs(u) * la, std::abs(v) * lb);
            u = (u < 0 ? -side : side) / la;
            v = (v < 0 ? -side : side) / lb;
        }
        // Never quite flat, or it would forget which way its sides go
        const auto some = [](qreal part, qreal length) { return std::abs(part * length) < 1.0 ? (part < 0 ? -1.0 : 1.0) / length : part; };
        const QPointF side = a * some(u, la), other = b * some(v, lb);
        shape.corners[(index + 1) % 4] = fixed + side;
        shape.corners[(index + 3) % 4] = fixed + other;
        shape.corners[index] = fixed + side + other;
    } else if (kind == Kind::Ellipse) {
        const QPointF fixed = corners[(index + 2) % 4], axis = corners[index] - fixed;
        const qreal length = lengthOf(axis);
        if (length < 1e-6) {
            return shape;
        }
        qreal now = dot(at - fixed, axis) / length;
        now = std::abs(now) < 1.0 ? (now < 0 ? -1.0 : 1.0) : now;
        const QPointF centre = fixed + axis / length * now / 2, was = (corners[index] + fixed) / 2;
        const QPointF one = corners[(index + 1) % 4] - was, other = corners[(index + 3) % 4] - was;
        const qreal grows = regular && lengthOf(one) > 0.0 ? std::abs(now) / 2 / lengthOf(one) : 1.0;
        shape.corners[index] = fixed + axis / length * now;
        shape.corners[(index + 1) % 4] = centre + one * grows;
        shape.corners[(index + 3) % 4] = centre + other * grows;
    } else {
        shape.corners[index] = at;
    }
    return shape;
}

Shape Shape::mapped(const QTransform& transform) const
{
    Shape shape = *this;
    for (QPointF& corner : shape.corners) {
        corner = transform.map(corner);
    }
    return shape;
}
