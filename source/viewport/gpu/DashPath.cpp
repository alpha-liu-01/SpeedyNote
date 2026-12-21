// ============================================================================
// DashPath - Implementation
// ============================================================================

#include "DashPath.h"

#include <QLineF>

#include <cmath>

QVector<QPolygonF> dashPath(const QPolygonF& line, const QPen& pen)
{
    QVector<qreal> pattern = pen.dashPattern();
    qreal period = 0.0;
    for (qreal& length : pattern) {
        length *= pen.widthF();
        period += length;
    }
    if (pattern.isEmpty() || period <= 0.0) {
        return {line};
    }

    // Where in the pattern the line starts
    int index = 0;
    qreal left = std::fmod(pen.dashOffset() * pen.widthF(), period);
    while (left >= pattern[index]) {
        left -= pattern[index];
        index = (index + 1) % int(pattern.size());
    }
    left = pattern[index] - left;

    QVector<QPolygonF> dashes;
    QPolygonF dash;
    for (int i = 0; i + 1 < line.size(); ++i) {
        const QLineF segment(line[i], line[i + 1]);
        const qreal length = segment.length();
        qreal at = 0.0;
        while (at < length) {
            const bool on = index % 2 == 0;
            const qreal step = std::min(left, length - at);
            if (on) {
                if (dash.isEmpty()) {
                    dash << segment.pointAt(at / length);
                }
                dash << segment.pointAt((at + step) / length);
            }
            at += step;
            left -= step;
            if (left <= 0.0) {
                if (on) {
                    dashes.append(dash);
                    dash.clear();
                }
                index = (index + 1) % int(pattern.size());
                left = pattern[index];
            }
        }
    }
    if (dash.size() > 1) {
        dashes.append(dash);
    }
    return dashes;
}
