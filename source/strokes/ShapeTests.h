#pragma once

// ============================================================================
// ShapeTests - speedynote --test-shapes
// ============================================================================

#include "Shape.h"
#include "StrokeOutline.h"

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QRandomGenerator>

#include <cmath>
#include <cstdio>

class ShapeTests {
public:
    using Kind = Shape::Kind;

    static bool runAllTests()
    {
        printf("=== Shapes ===\n");
        s_failed = 0;
        strokes();
        straight();
        corners();
        drawn();
        notDrawn();
        speed();
        printf(s_failed ? "%d FAILED\n" : "all shape tests passed\n", s_failed);
        return s_failed == 0;
    }

private:
    static inline int s_failed = 0;
    static void check(bool ok, const char* what)
    {
        printf("  %s %s\n", ok ? "PASS" : "FAIL", what);
        s_failed += !ok;
    }
    static bool close(QPointF a, QPointF b, qreal off = 0.01) { return QLineF(a, b).length() <= off; }
    static bool same(const Shape& a, const Shape& b, qreal off = 0.01)
    {
        if (a.kind != b.kind || a.corners.size() != b.corners.size()) {
            return false;
        }
        for (int i = 0; i < a.corners.size(); ++i) {
            if (!close(a.corners[i], b.corners[i], off)) return false;
        }
        return true;
    }
    static QVector<Shape> each()
    {
        return {Shape::pulled(Kind::Line, {10, 20}, {210, 120}), Shape::pulled(Kind::Arrow, {10, 20}, {210, 120}),
                Shape::pulled(Kind::Rectangle, {10, 20}, {210, 120}), Shape::pulled(Kind::Ellipse, {10, 20}, {210, 120}),
                Shape::pulled(Kind::Triangle, {10, 20}, {210, 120}),
                {Kind::Polygon, {{0, 0}, {100, 10}, {120, 80}, {60, 140}, {-20, 60}}}};
    }
    static VectorStroke strokeOf(const Shape& shape)
    {
        VectorStroke stroke;
        stroke.id = NewId::make();
        stroke.color = Qt::black;
        stroke.baseThickness = 3.0;
        shape.applyTo(stroke, 0.8);
        return stroke;
    }

    static void strokes()
    {
        bool reads = true, saves = true, turns = true, cuts = true, few = true;
        for (const Shape& shape : each()) {
            const VectorStroke stroke = strokeOf(shape);
            reads &= same(Shape::of(stroke), shape);
            const QByteArray text = QJsonDocument(stroke.toJson()).toJson();
            saves &= same(Shape::of(VectorStroke::fromJson(QJsonDocument::fromJson(text).object())), shape, 0.05);
            // Somebody who knows nothing of shapes moves it
            QTransform t;
            t.translate(300, -40); t.rotate(33); t.scale(1.5, 0.7);
            VectorStroke moved = stroke;
            for (StrokePoint& p : moved.points) p.pos = t.map(p.pos);
            turns &= same(Shape::of(moved), shape.mapped(t), 0.05);
            VectorStroke cut = stroke;
            cut.points.removeLast();
            cuts &= !Shape::of(cut).isValid();
            const QVector<VectorStroke> parts = stroke.subtractEraserSweep(shape.corners[1] - QPointF(5, 5), shape.corners[1] + QPointF(5, 5), 4);
            cuts &= !parts.isEmpty() && parts.first().id != stroke.id;
            for (const VectorStroke& part : parts) cuts &= !Shape::of(part).isValid();
            few &= stroke.points.size() <= 130;
        }
        check(reads, "each kind is read from its stroke");
        check(saves, "also from a file");
        check(turns, "and after something else has moved, turned and stretched it");
        check(cuts, "but what an eraser leaves of it is no shape");
        check(few, "and none has many points");
        VectorStroke plain;
        plain.points = {{}, {}};
        check(!Shape::of(plain).isValid() && !Shape::mayBe(plain), "a stroke is no shape");
        VectorStroke later = strokeOf(each().first());
        later.unknown.insert(QStringLiteral("shape"), QJsonObject{{QStringLiteral("kind"), QStringLiteral("star")}, {QStringLiteral("at"), QJsonArray{0, 1}}});
        check(!Shape::of(later).isValid() && later.toJson().contains(QLatin1String("shape")), "one of a later version is a stroke here, and keeps what it was");
    }

    static qreal toLine(QPointF p, const Shape& shape)
    {
        qreal least = 1e9;
        for (int i = 0; i < shape.corners.size(); ++i) {
            const QLineF side(shape.corners[i], shape.corners[(i + 1) % shape.corners.size()]);
            const QPointF way = side.p2() - side.p1();
            const qreal t = qBound(0.0, QPointF::dotProduct(p - side.p1(), way) / QPointF::dotProduct(way, way), 1.0);
            least = qMin(least, QLineF(p, side.p1() + way * t).length());
        }
        return least;
    }

    /// As it is drawn, by this version and by older ones
    static void straight()
    {
        qreal most = 0.0, round = 0.0;
        bool reaches = true;
        for (const qreal size : {6.0, 25.0, 90.0, 400.0, 1500.0}) {
            for (const Kind kind : {Kind::Rectangle, Kind::Triangle}) {
                const Shape shape = Shape::pulled(kind, {0, 0}, {size, size * 0.7});
                QVector<InkPoint> line;
                StrokeOutline::centreline(strokeOf(shape), 0.001, line);
                for (const InkPoint& p : line) most = qMax(most, toLine(p.pos, shape));
                for (const QPointF& corner : shape.corners) {
                    reaches &= std::any_of(line.cbegin(), line.cend(), [&](const InkPoint& p) { return close(p.pos, corner, 0.02); });
                }
            }
            QVector<InkPoint> line;
            StrokeOutline::centreline(strokeOf(Shape::pulled(Kind::Ellipse, {0, 0}, {size, size})), 0.001, line);
            for (const InkPoint& p : line) {
                round = qMax(round, std::abs(QLineF(p.pos, {size / 2, size / 2}).length() - size / 2));
            }
        }
        printf("       off the sides %.3f, off the circle %.3f\n", most, round);
        check(most < 0.1 && reaches, "sides are straight, and corners sharp");
        check(round < 0.15, "a circle is round, also where it begins");

        // As wide up to the corner as everywhere else, however few points are kept
        bool wide = true;
        for (const qreal width : {1.0, 2.0, 5.0, 15.0}) {
            for (const Kind kind : {Kind::Rectangle, Kind::Triangle}) {
                const Shape shape = Shape::pulled(kind, {0, 0}, {100, 90});
                VectorStroke stroke;
                stroke.baseThickness = width;
                shape.applyTo(stroke);
                const QPainterPath path = StrokeOutline::path(stroke, 0.035);
                for (int i = 0; i < shape.corners.size(); ++i) {
                    const QPointF corner = shape.corners[i];
                    const QPointF next = shape.corners[(i + 1) % shape.corners.size()] - corner;
                    const QPointF along = next / std::hypot(next.x(), next.y());
                    const QPointF side(-along.y() * width * 0.45, along.x() * width * 0.45);
                    for (const qreal way : {1.0, 3.0, 10.0}) {
                        wide &= path.contains(corner + along * way + side) && path.contains(corner + along * way - side);
                    }
                }
            }
        }
        check(wide, "and a side is as wide at a corner as in the middle");
    }

    static void corners()
    {
        const Shape box = Shape::pulled(Kind::Rectangle, {0, 0}, {100, 50});
        check(same(box.withCorner(2, {140, 90}), Shape::pulled(Kind::Rectangle, {0, 0}, {140, 90})), "a rectangle stays one");
        QTransform turn;
        turn.rotate(30);
        check(same(box.mapped(turn).withCorner(2, turn.map(QPointF(140, 90))), Shape::pulled(Kind::Rectangle, {0, 0}, {140, 90}).mapped(turn)), "also a turned one");
        const Shape back = box.withCorner(2, {0, 0}).withCorner(2, {60, 60});
        check(same(back, Shape::pulled(Kind::Rectangle, {0, 0}, {60, 60}), 1.5), "one that was pushed flat can be pulled open again");
        check(same(box.withCorner(2, {80, 20}, true), Shape::pulled(Kind::Rectangle, {0, 0}, {80, 80})), "or a square");
        const Shape round = Shape::pulled(Kind::Ellipse, {0, 0}, {100, 50});
        check(same(round.withCorner(0, {160, 99}), Shape::pulled(Kind::Ellipse, {0, 0}, {160, 50})), "an ellipse gets wider");
        const Shape line = Shape::pulled(Kind::Arrow, {0, 0}, {100, 0});
        check(same(line.withCorner(1, {50, 50}), {Kind::Arrow, {{0, 0}, {50, 50}}}), "an arrow points elsewhere");
        check(close(line.withCorner(1, {100, 4}, true).corners[1], {QLineF({0, 0}, {100, 4}).length(), 0}, 0.01), "or straight ahead");
        const Shape three = Shape::pulled(Kind::Triangle, {0, 0}, {100, 50});
        check(three.withCorner(0, {5, 5}).corners[0] == QPointF(5, 5), "a triangle has any corners");
    }

    // ----- By hand -----
    /// Along @p way, as somebody would draw it: not quite straight, corners a bit round, not quite closed
    static QVector<StrokePoint> byHand(const QVector<QPointF>& way, qreal wobble, int seed)
    {
        QRandomGenerator random(static_cast<quint32>(seed));
        const auto some = [&] { return (random.generateDouble() - 0.5) * 2 * wobble; };
        QVector<QPointF> line;
        for (int i = 1; i < way.size(); ++i) {
            const qreal length = QLineF(way[i - 1], way[i]).length();
            const QPointF bow = QPointF(some(), some());
            const int steps = qMax(1, int(length / 3));
            for (int k = 0; k < steps; ++k) {
                const qreal t = qreal(k) / steps;
                line.append(way[i - 1] + (way[i] - way[i - 1]) * t + bow * std::sin(M_PI * t));
            }
        }
        line.append(way.last());
        for (int pass = 0; pass < 2; ++pass) {
            const QVector<QPointF> was = line;
            for (int i = 1; i + 1 < line.size(); ++i) line[i] = (was[i - 1] + was[i] + was[i + 1]) / 3;
        }
        QVector<StrokePoint> out;
        for (const QPointF& p : line) {
            StrokePoint point;
            point.pos = p + QPointF(some(), some()) * 0.1;
            point.pressure = 0.5;
            out.append(point);
        }
        return out;
    }
    static QVector<QPointF> loop(QPointF centre, qreal rx, qreal ry, qreal turn, qreal around, int seed, bool back)
    {
        QVector<QPointF> way;
        const qreal start = seed * 0.9;
        for (int i = 0; i <= 60; ++i) {
            const qreal a = start + (back ? -1 : 1) * around * 2 * M_PI * i / 60;
            const QPointF p(rx * std::cos(a), ry * std::sin(a));
            way.append(centre + QPointF(p.x() * std::cos(turn) - p.y() * std::sin(turn), p.x() * std::sin(turn) + p.y() * std::cos(turn)));
        }
        return way;
    }

    static void drawn()
    {
        struct Try { Kind kind; int right = 0, all = 0; };
        Try line{Kind::Line}, arrow{Kind::Arrow}, box{Kind::Rectangle}, round{Kind::Ellipse}, three{Kind::Triangle}, five{Kind::Polygon};
        bool level = true, near1 = true, square = true;
        const auto one = [](Try& t, const QVector<StrokePoint>& points, int seed) {
            const Shape shape = Shape::recognized(points, 1.0);
            ++t.all;
            t.right += shape.kind == t.kind;
            if (shape.kind != t.kind) printf("       %s %d: %s with %d corners\n", qPrintable(Shape::nameOf(t.kind)), seed, qPrintable(Shape::nameOf(shape.kind)), int(shape.corners.size()));
            return shape;
        };
        for (int seed = 0; seed < 24; ++seed) {
            const qreal size = 60 + 20 * seed, wobble = size * 0.02;
            const QPointF at(100, 200);
            Shape s = one(line, byHand({at, at + QPointF(size, size * 0.03)}, wobble, seed), seed);
            level &= !s.isValid() || std::abs(s.corners[0].y() - s.corners[1].y()) < 1e-6;
            const qreal a = seed * 0.7;
            const QPointF to = QPointF(std::cos(a), std::sin(a)) * size, side(-to.y() * 0.2, to.x() * 0.2);
            const QPointF tip = at + to;
            s = one(arrow, byHand(seed % 2 ? QVector<QPointF>{at, tip, tip - to * 0.25 + side, tip, tip - to * 0.25 - side}
                                           : QVector<QPointF>{at, tip, tip - to * 0.22 - side, tip, tip - to * 0.27 + side}, wobble, seed), seed);
            near1 &= !s.isValid() || (close(s.corners[0], at, size * 0.08) && close(s.corners[1], tip, size * 0.08));
            // Begun at a corner or in the middle of a side, turned a bit, ended a bit too early or late
            const qreal w = size, h = size * (seed % 3 == 0 ? 1.03 : 0.6), tilt = (seed % 5 - 2) * 0.05;
            const auto turned = [&](qreal x, qreal y) { return at + QPointF(x * std::cos(tilt) - y * std::sin(tilt), x * std::sin(tilt) + y * std::cos(tilt)); };
            QVector<QPointF> way{turned(0, 0), turned(w, 0), turned(w, h), turned(0, h), turned(0, h * (seed % 4 == 0 ? 0.12 : -0.06))};
            if (seed % 2) way = {turned(w * 0.4, 0), turned(w, 0), turned(w, h), turned(0, h), turned(0, 0), turned(w * 0.45, h * 0.02)};
            s = one(box, byHand(way, wobble, seed), seed);
            level &= !s.isValid() || std::abs(tilt) > 0.09 || std::abs(s.corners[0].y() - s.corners[1].y()) < 1e-6 || std::abs(s.corners[0].x() - s.corners[1].x()) < 1e-6;
            if (seed % 3 == 0 && s.kind == Kind::Rectangle) square &= std::abs(QLineF(s.corners[0], s.corners[1]).length() - QLineF(s.corners[1], s.corners[2]).length()) < 1e-6;
            one(round, byHand(loop(at, w / 2, seed % 3 == 0 ? w * 0.48 : w * 0.3, seed % 4 == 1 ? 0.6 : 0.0, seed % 2 ? 1.06 : 0.96, seed, seed % 5 == 0), wobble, seed), seed);
            one(three, byHand({at, at + QPointF(w * 0.5, h), at + QPointF(-w * 0.5, h * 0.97), at + QPointF(w * 0.02, h * 0.04)}, wobble, seed), seed);
            QVector<QPointF> corners;
            for (int i = 0; i <= 5; ++i) corners.append(at + QPointF(std::sin(i * 2 * M_PI / 5), -std::cos(i * 2 * M_PI / 5)) * w * 0.6);
            const Shape asked = Shape::recognized(byHand(corners, wobble, seed), 1.0, Kind::Polygon);
            ++five.all;
            five.right += asked.kind == Kind::Polygon && asked.corners.size() == 5;
        }
        for (const Try& t : {line, arrow, box, round, three, five}) {
            check(t.right >= t.all - 1, qPrintable(QStringLiteral("%1 by hand: %2 of %3").arg(Shape::nameOf(t.kind)).arg(t.right).arg(t.all)));
        }
        check(level, "what is nearly level becomes level");
        check(near1, "an arrow stays where it was drawn");
        check(square, "and nearly a square a square");
    }

    static void notDrawn()
    {
        const auto none = [](const QVector<QPointF>& way) {
            const Shape s = Shape::recognized(byHand(way, 1.0, 5), 1.0);
            if (s.isValid()) printf("       it is a %s\n", qPrintable(Shape::nameOf(s.kind)));
            return !s.isValid();
        };
        check(none({{0, 0}, {30, 80}, {60, 0}, {90, 80}, {120, 0}}), "a W is no shape");
        check(none({{0, 0}, {0, 100}, {60, 100}}), "nor an L");
        check(none({{0, 0}, {5, 3}, {8, 0}}), "nor something tiny");
        QVector<QPointF> s;
        for (int i = 0; i <= 40; ++i) s.append({40 * std::cos(i * 0.16), i * 4.0});
        check(none(s), "nor an S");
        QVector<QPointF> spiral;
        for (int i = 0; i <= 90; ++i) spiral.append(QPointF(std::cos(i * 0.2), std::sin(i * 0.2)) * (i + 5));
        check(none(spiral), "nor a spiral");
        check(!Shape::recognized({}, 1.0).isValid() && !Shape::recognized({{}, {}}, 1.0).isValid(), "nor nothing");
    }

    static void speed()
    {
        const QVector<StrokePoint> points = byHand(loop({0, 0}, 300, 200, 0, 1, 1, false), 4, 1);
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 200; ++i) Shape::recognized(points, 1.0);
        const double ms = timer.nsecsElapsed() / 200e6;
        printf("       %.3f ms for %d points\n", ms, int(points.size()));
        check(ms < 5.0, "recognizing takes no time");
    }
};
