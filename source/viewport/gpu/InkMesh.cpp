// ============================================================================
// InkMesh - Implementation
// ============================================================================

#include "InkMesh.h"

#include "../../core/DarkPaper.h"
#include "../../layers/VectorLayer.h"

#include <algorithm>
#include <cmath>

/// The first and last vertex are doubled, so strokes that follow each other in the
/// buffer make one strip.
void InkMesh::appendRibbon(const InkPoint* ribbon, int count, const QColor& color, bool starts,
                           bool ends, QVector<InkVertex>& out)
{
    if (count <= 0) {
        return;
    }
    const float alpha = color.alphaF();
    const auto byte = [alpha](float c) { return quint8(std::lround(c * alpha * 255.0f)); };
    InkVertex v;
    v.color[0] = byte(color.redF());
    v.color[1] = byte(color.greenF());
    v.color[2] = byte(color.blueF());
    v.color[3] = quint8(color.alpha());

    const auto pair = [&](const InkPoint& p, const QPointF& normal, const QPointF& along, float code) {
        v.centre[0] = float(p.pos.x());
        v.centre[1] = float(p.pos.y());
        v.shape[2] = qfloat16(float(p.halfWidth));
        for (const float side : {1.0f, -1.0f}) {
            const QPointF direction = normal * side + along;
            v.shape[0] = qfloat16(float(direction.x()));
            v.shape[1] = qfloat16(float(direction.y()));
            v.shape[3] = qfloat16(side * code);
            out.append(v);
        }
    };
    const auto line = [&](const InkPoint& p, const QPointF& normal) { pair(p, normal, QPointF(), 1.0f); };
    const auto tangent = [](const QPointF& normal) { return QPointF(normal.y(), -normal.x()); };
    const auto startCap = [&](const InkPoint& p, const QPointF& normal) {
        const qsizetype start = out.size();
        out.append(v);  // the doubled first vertex, filled in below
        pair(p, normal, -tangent(normal), 3.0f);
        out[start] = out[start + 1];
    };
    const auto endCap = [&](const InkPoint& p, const QPointF& normal) {
        pair(p, normal, tangent(normal), 3.0f);
        out.append(InkVertex(out.last()));
    };
    const auto brush = [&](const InkPoint& p) {
        if (p.joint == InkPoint::Joint::Brush) {
            startCap(p, p.normal);
            line(p, p.normal);
            endCap(p, p.normal);
        }
    };

    for (int i = 0; i < count; ++i) {
        const InkPoint& p = ribbon[i];
        const bool isJoint = p.joint != InkPoint::Joint::None;
        const QPointF& onwards = isJoint ? p.nextNormal : p.normal;
        if (i == 0) {
            // Without a start, what comes before it is there already
            if (starts) {
                brush(p);
                startCap(p, onwards);
            }
            line(p, onwards);
            if (count == 1 && ends) {
                endCap(p, onwards);
            }
            continue;
        }
        line(p, p.normal);
        const bool isEnd = ends && i == count - 1;
        if (isJoint || isEnd) {
            endCap(p, p.normal);
            brush(p);
        }
        if (isJoint && !isEnd) {
            startCap(p, p.nextNormal);
            line(p, p.nextNormal);
        }
    }
}

void InkMesh::append(const QVector<VectorStroke>& strokes, int begin, int end, qreal tolerance, bool turned)
{
    QVector<InkPoint> ribbon;
    const qsizetype firstRun = runs.size();
    for (int i = begin; i < end; ++i) {
        const VectorStroke& stroke = strokes.at(i);
        const bool translucent = stroke.color.alpha() < 255;
        if (runs.size() == firstRun || translucent || runs.last().translucent
            || runs.last().strokes >= kRunStrokes) {
            Run run;
            run.stroke = i;
            run.first = quint32(vertices.size());
            run.translucent = translucent;
            if (translucent && !stroke.points.isEmpty()) {
                QPointF low = stroke.points.first().pos, high = low;
                for (const StrokePoint& p : stroke.points) {
                    low = {std::min(low.x(), p.pos.x()), std::min(low.y(), p.pos.y())};
                    high = {std::max(high.x(), p.pos.x()), std::max(high.y(), p.pos.y())};
                }
                run.points = QRectF(low, high);
            }
            runs.append(run);
        }
        Run& run = runs.last();
        ++run.strokes;
        StrokeOutline::centreline(stroke, tolerance, ribbon);
        if (!ribbon.isEmpty()) {
            appendRibbon(ribbon.constData(), int(ribbon.size()), turned ? DarkPaper::ink(stroke.color) : stroke.color,
                         true, true, vertices);
            run.count = quint32(vertices.size()) - run.first;
            run.bounds |= InkRibbon::bounds(stroke);
        }
    }
}

void InkMesh::appendRibbon(const QVector<InkPoint>& ribbon, const QColor& color, bool newRun,
                           bool translucent)
{
    if (ribbon.isEmpty()) {
        return;
    }
    if (runs.isEmpty() || newRun || (!translucent && runs.last().strokes >= kRunStrokes)) {
        Run run;
        run.first = quint32(vertices.size());
        run.translucent = translucent;
        runs.append(run);
    }
    Run& run = runs.last();
    ++run.strokes;
    appendRibbon(ribbon.constData(), int(ribbon.size()), color, true, true, vertices);
    run.count = quint32(vertices.size()) - run.first;
    for (const InkPoint& p : ribbon) {
        const qreal w = p.halfWidth;
        run.bounds |= QRectF(p.pos.x() - w, p.pos.y() - w, 2 * w, 2 * w);
    }
}

QVector<VectorStroke> InkMesh::strokesOf(const VectorLayer& layer, const QSet<QString>* excluded)
{
    if (!excluded) {
        return layer.strokes();
    }
    QVector<VectorStroke> out;
    out.reserve(layer.strokeCount());
    for (const VectorStroke& stroke : layer.strokes()) {
        if (!excluded->contains(stroke.id)) {
            out.append(stroke);
        }
    }
    return out;
}
