#pragma once

// ============================================================================
// SyntheticInk - handwriting-like strokes for the canvas benchmarks (R3)
// ============================================================================

#include "../core/Page.h"
#include "../layers/VectorLayer.h"
#include "../strokes/Shape.h"

#include <QRandomGenerator>

#include <cmath>

namespace SyntheticInk {

/// One handwritten "word": a wavy, pressure-tapered polyline.
inline VectorStroke word(QRandomGenerator& rng, QPointF origin, qreal width)
{
    VectorStroke s;
    s.color = QColor(20, 30, 70);
    s.baseThickness = 2.2;
    const int n = 24 + rng.bounded(24);
    const qreal amp = 5.0 + rng.bounded(7.0);
    const qreal freq = 0.25 + rng.bounded(0.2);
    for (int i = 0; i < n; ++i) {
        StrokePoint pt;
        pt.pos = QPointF(origin.x() + width * i / (n - 1),
                         origin.y() + amp * std::sin(i * freq * M_PI) + rng.bounded(2.0) - 1.0);
        pt.pressure = 0.55 + 0.45 * std::sin(i * M_PI / (n - 1));
        s.points.append(pt);
    }
    s.updateBoundingBox();
    return s;
}

/// A translucent highlighter-style stroke (exercises the translucent path).
inline VectorStroke marker(QRandomGenerator& rng, QPointF origin)
{
    VectorStroke s;
    s.color = QColor(255, 220, 0, 110);
    s.baseThickness = 18.0;
    for (int i = 0; i < 20; ++i) {
        StrokePoint pt;
        pt.pos = origin + QPointF(i * 16.0, rng.bounded(3.0));
        pt.pressure = 1.0;
        s.points.append(pt);
    }
    s.updateBoundingBox();
    return s;
}

/// Lines of words over @p area, plus three marker strokes.
inline void fill(Page* page, QRandomGenerator& rng, QSizeF area)
{
    for (qreal y = 90; y < area.height() - 40; y += 32) {
        qreal x = 60;
        for (;;) {
            const qreal w = 36 + rng.bounded(60.0);
            if (x + w > area.width() - 50) {
                break;
            }
            page->activeLayer()->addStroke(word(rng, QPointF(x, y), w));
            x += w + 14 + rng.bounded(10.0);
        }
    }
    for (int k = 0; k < 3; ++k) {
        page->activeLayer()->addStroke(
            marker(rng, QPointF(70, 120 + rng.bounded(area.height() - 240))));
    }
}

/// A thousand on one page: shapes of all kinds, or as many words in the same places.
inline void thousand(Page* page, QRandomGenerator& rng, QSizeF area, bool shapes)
{
    using Kind = Shape::Kind;
    constexpr Kind kinds[] = {Kind::Line, Kind::Arrow, Kind::Rectangle, Kind::Ellipse, Kind::Triangle};
    for (int i = 0; i < 1000; ++i) {
        const QPointF at(20 + (area.width() - 90) * (i % 25) / 24, 20 + (area.height() - 80) * (i / 25) / 39);
        const qreal width = 40 + rng.bounded(50.0);
        VectorStroke stroke = word(rng, at, width);
        if (shapes) {
            stroke.points.clear();
            Shape::pulled(kinds[i % 5], at, at + QPointF(width, 20 + rng.bounded(40.0))).applyTo(stroke, 0.8);
        }
        page->activeLayer()->addStroke(stroke);
    }
}

} // namespace SyntheticInk
