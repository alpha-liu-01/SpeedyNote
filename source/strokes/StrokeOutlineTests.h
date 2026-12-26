#pragma once

// ============================================================================
// StrokeOutlineTests - the shape of strokes
// ============================================================================
// Run with: speedynote --test-stroke-outline (debug-output builds)
//
// What a stroke should look like is known: a round brush stamped so often along
// the curve that the steps can't be seen. Each shape is compared with that.
// ============================================================================

#include "StrokeOutline.h"
#include "../layers/VectorLayer.h"

#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <functional>

class StrokeOutlineTests {
public:
    static bool runAllTests()
    {
        s_failures = 0;
        testShapes();
        testEven();
        testJointsAreRare();
        testContinues();
        testOddities();
        qDebug().noquote() << (s_failures ? QStringLiteral("=== %1 FAILED ===").arg(s_failures)
                                          : QStringLiteral("=== All stroke outline tests passed ==="));
        return s_failures == 0;
    }

private:
    static inline int s_failures = 0;

    static void check(bool ok, const QString& what)
    {
        s_failures += ok ? 0 : 1;
        qDebug().noquote() << (ok ? "  PASS" : "  FAIL") << what;
    }

    struct P { qreal x, y, pressure; };
    static VectorStroke stroke(const QVector<P>& points, qreal thickness, const QColor& color = Qt::black)
    {
        VectorStroke s;
        s.color = color;
        s.baseThickness = thickness;
        for (const P& p : points) {
            StrokePoint sp;
            sp.pos = QPointF(p.x, p.y);
            sp.pressure = p.pressure;
            s.points.append(sp);
        }
        s.updateBoundingBox();
        return s;
    }

    static constexpr int kScale = 8;
    static constexpr int kSize = 100;  ///< Units

    static QImage picture(const std::function<void(QPainter&)>& draw, const QColor& paper = Qt::white)
    {
        QImage image(kSize * kScale, kSize * kScale, QImage::Format_RGB32);
        image.fill(paper);
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(kScale, kScale);
        p.setPen(Qt::NoPen);
        draw(p);
        return image;
    }

    /// The brush, stamped every fiftieth of a unit along the smoothed curve.
    static QImage stamped(const VectorStroke& s)
    {
        QVector<InkPoint> line;
        StrokeOutline::centreline(s, 1e-9, line);  // every point of the curve
        return picture([&](QPainter& p) {
            p.setRenderHint(QPainter::Antialiasing, false);
            p.setBrush(Qt::black);
            for (qsizetype i = 0; i < line.size(); ++i) {
                const InkPoint& a = line[qMax<qsizetype>(i - 1, 0)];
                const InkPoint& b = line[i];
                const int steps = 1 + int(std::hypot(b.pos.x() - a.pos.x(), b.pos.y() - a.pos.y()) * 50);
                for (int k = 0; k <= steps; ++k) {
                    const qreal t = qreal(k) / steps;
                    const qreal r = a.halfWidth + (b.halfWidth - a.halfWidth) * t;
                    p.drawEllipse(a.pos + (b.pos - a.pos) * t, r, r);
                }
            }
        });
    }

    /// The furthest that @p got is off from @p wanted, in units: how often a border
    /// of one pixel has to be taken away until nothing is left of the difference.
    static qreal furthest(const QImage& wanted, const QImage& got)
    {
        const int w = wanted.width(), h = wanted.height();
        QVector<bool> off(w * h);
        bool any = false;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                off[y * w + x] = (qGray(wanted.pixel(x, y)) < 128) != (qGray(got.pixel(x, y)) < 128);
                any |= off[y * w + x];
            }
        }
        int rounds = 0;
        while (any) {
            ++rounds;
            any = false;
            const QVector<bool> before = off;
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    off[y * w + x] = before[y * w + x] && x > 0 && y > 0 && x < w - 1 && y < h - 1
                        && before[y * w + x - 1] && before[y * w + x + 1] && before[(y - 1) * w + x]
                        && before[(y + 1) * w + x];
                    any |= off[y * w + x];
                }
            }
        }
        return qreal(2 * rounds) / kScale;  // rounds from both sides
    }

    static QVector<QPair<QString, VectorStroke>> shapes()
    {
        QVector<QPair<QString, VectorStroke>> all;
        const auto add = [&](const char* name, const QVector<P>& points, qreal thickness) {
            all.append({QString::fromLatin1(name), stroke(points, thickness)});
        };
        add("dot", {{50, 50, 0.7}}, 20);
        add("line", {{10, 20, 1}, {90, 70, 1}}, 8);
        add("tapered line", {{15, 50, 1}, {85, 50, 0.1}}, 24);
        add("hairpin", {{10, 50, 1}, {80, 50, 1}, {12, 52, 1}}, 10);
        add("right angles", {{15, 20, 1}, {80, 20, 1}, {80, 80, 1}, {20, 80, 1}}, 12);
        add("zigzag", {{10, 20, 1}, {25, 80, 1}, {40, 20, 1}, {55, 80, 1}, {70, 20, 1}, {85, 80, 1}}, 9);
        // As in #349: the pen comes down hard and gets lighter within a millimetre
        add("hard landing", {{20, 50, 1}, {21, 50, 0.9}, {23, 50, 0.4}, {30, 50, 0.3}, {60, 52, 0.3}, {90, 50, 0.3}}, 20);
        // ... and the diamond at the end that PR #397 is about
        add("lifted while turning back", {{10, 40, 0.65}, {60, 42, 0.65}, {67, 43, 0.55}, {64, 42.6, 0.3}, {61, 42, 0.15}}, 18);
        add("abrupt end", {{10, 60, 0.8}, {70, 60, 0.8}, {72, 60, 0.4}, {73, 60, 0.1}}, 24);
        QVector<P> loop, dense, spiral;
        for (int i = 0; i <= 40; ++i) {
            const qreal a = i * 2 * M_PI / 20;
            loop.append({30 + i + 7 * std::sin(a), 50 - 7 * std::cos(a), 0.8});  // tighter than the pen is wide
        }
        QRandomGenerator random(3);
        for (int i = 0; i <= 160; ++i) {
            dense.append({10 + i * 0.5 + random.bounded(0.6), 50 + 10 * std::sin(i * 0.05) + random.bounded(0.6), 1});
        }
        for (int i = 0; i <= 60; ++i) {
            const qreal a = i * 0.35, r = 2 + i * 0.6;
            spiral.append({50 + r * std::cos(a), 50 + r * std::sin(a), 0.3 + 0.7 * i / 60});
        }
        add("tight loops", loop, 18);
        add("thick, slow and shaky", dense, 22);
        add("spiral", spiral, 6);
        return all;
    }

    static void testShapes()
    {
        const QString dir = qEnvironmentVariable("SN_OUTLINE_SHOTS");
        for (const auto& [name, s] : shapes()) {
            const QImage wanted = stamped(s);
            const QImage got = picture([&](QPainter& p) { VectorLayer::renderStroke(p, s); });
            const qreal off = furthest(wanted, got);
            if (!dir.isEmpty()) {
                QImage both(2 * got.width() + 8, got.height(), QImage::Format_RGB32);
                both.fill(Qt::red);
                QPainter p(&both);
                p.drawImage(0, 0, wanted);
                p.drawImage(got.width() + 8, 0, got);
                p.end();
                both.save(dir + '/' + QString(name).replace(QRegularExpression(QStringLiteral("[^a-z]+")), QStringLiteral("_")) + QStringLiteral(".png"));
            }
            // A twentieth of the width, or what a pixel and its rounding make
            const qreal allowed = qMax(0.5, s.maxHalfWidth() * 0.1);
            check(off <= allowed, QStringLiteral("%1: at most %2 of %3 units off").arg(name).arg(off).arg(allowed));
        }
    }

    /// Translucent ink is the same everywhere, also where the stroke crosses itself.
    static void testEven()
    {
        for (auto [name, s] : shapes()) {
            s.color = QColor(0, 0, 0, 100);
            const QImage got = picture([&](QPainter& p) { VectorLayer::renderStroke(p, s); });
            const QImage wanted = stamped(s);
            int uneven = 0, holes = 0;
            const int full = 255 - 100;
            for (int y = 2; y < got.height() - 2; ++y) {
                for (int x = 2; x < got.width() - 2; ++x) {
                    const int grey = qGray(got.pixel(x, y));
                    uneven += grey < full - 2;
                    // Well inside
                    const bool inside = qGray(wanted.pixel(x, y)) < 9 && qGray(wanted.pixel(x - 2, y)) < 9
                        && qGray(wanted.pixel(x + 2, y)) < 9 && qGray(wanted.pixel(x, y - 2)) < 9
                        && qGray(wanted.pixel(x, y + 2)) < 9;
                    holes += inside && grey > full + 2;
                }
            }
            check(uneven == 0 && holes < 12, QStringLiteral("%1, translucent: %2 pixels darker, %3 lighter").arg(name).arg(uneven).arg(holes));
        }
    }

    /// Joints cost time and space, so ordinary writing must not be full of them.
    static void testJointsAreRare()
    {
        QVector<P> writing;
        for (int i = 0; i < 400; ++i) {
            const qreal a = i * 0.25;
            writing.append({10 + i * 0.5 + 4 * std::sin(a), 50 + 8 * std::cos(a * 0.9), 0.5 + 0.3 * std::sin(i * 0.1)});
        }
        QVector<InkPoint> line;
        StrokeOutline::centreline(stroke(writing, 3), StrokeOutline::kTolerance, line);
        const auto joints = std::count_if(line.cbegin(), line.cend(), [](const InkPoint& p) { return p.joint != InkPoint::Joint::None; });
        check(joints < 8 && line.size() < 1200, QStringLiteral("400 points of writing: %1 on the line, %2 joints").arg(line.size()).arg(joints));
    }

    /// Longer strokes keep what was there, and a part is the same as in the whole.
    static void testContinues()
    {
        int wrong = 0;
        for (const auto& [name, s] : shapes()) {
            for (qsizetype n = 5; n < s.points.size(); ++n) {
                VectorStroke shorter = s;
                shorter.points.resize(n);
                QVector<InkPoint> a, b;
                QVector<int> placesA, placesB;
                StrokeOutline::centreline(shorter, 0.05, a, 0, &placesA);
                StrokeOutline::centreline(s, 0.05, b, 0, &placesB);
                const int final = StrokeOutline::kSteps * int(n - 3) - 1;
                for (qsizetype i = 0; i < a.size() && i < b.size() && placesA[i] < final - 1; ++i) {
                    if (i + 1 < a.size() && placesA[i + 1] > final) {
                        break;
                    }
                    wrong += placesA[i] != placesB[i] || a[i].pos != b[i].pos || a[i].normal != b[i].normal
                        || a[i].joint != b[i].joint || a[i].nextNormal != b[i].nextNormal;
                }
            }
        }
        check(wrong == 0, QStringLiteral("points added at the end change nothing before (%1)").arg(wrong));
    }

    static void testOddities()
    {
        check(StrokeOutline::path(VectorStroke()).isEmpty(), QStringLiteral("no points: nothing"));
        const QPainterPath still = StrokeOutline::path(stroke({{50, 50, 0.2}, {50, 50, 0.8}, {50, 50, 0.5}}, 20));
        const QRectF r = still.boundingRect();
        check(std::abs(r.width() - 16) < 0.1 && std::abs(r.height() - 16) < 0.1,
              QStringLiteral("a pen that doesn't move: a dot of the largest pressure (%1 x %2)").arg(r.width()).arg(r.height()));
        const QPainterPath late = StrokeOutline::path(stroke({{50, 20, 1}, {50, 20, 1}, {50, 80, 1}}, 10));
        const QRectF l = late.boundingRect();
        check(l.width() < 10.1 && l.width() > 9.9, QStringLiteral("two points in one place at the start: %1 wide").arg(l.width()));
        QElapsedTimer timer;
        timer.start();
        QVector<P> longOne;
        for (int i = 0; i < 20000; ++i) {
            longOne.append({i * 0.7, 50 + 20 * std::sin(i * 0.1), 0.5});
        }
        StrokeOutline::path(stroke(longOne, 4));
        check(timer.elapsed() < 500, QStringLiteral("20,000 points: %1 ms").arg(timer.elapsed()));
    }
};
