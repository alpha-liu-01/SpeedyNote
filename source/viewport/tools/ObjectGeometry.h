#pragma once

// ============================================================================
// ObjectGeometry - small geometry helpers shared by the object code
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// Used by the viewport (link bar) and TextBoxController (editor, format bar).
// ============================================================================

#include <QPolygonF>
#include <QRectF>
#include <QtMath>

namespace ObjectGeometry {

/**
 * @brief Axis-aligned bounds of @p rect after rotating it about @p center.
 *
 * Object bounds are stored unrotated, so anything that positions a widget
 * beside a rotated object has to expand to the rotated hull first or it will
 * anchor to an edge the user cannot see.
 */
inline QRectF rotatedViewportBounds(const QRectF& rect, const QPointF& center,
                                    qreal degrees)
{
    if (qFuzzyIsNull(degrees))
        return rect;

    const qreal radians = qDegreesToRadians(degrees);
    const qreal cosine = qCos(radians);
    const qreal sine = qSin(radians);
    auto rotate = [&](const QPointF& point) {
        const QPointF delta = point - center;
        return center + QPointF(delta.x() * cosine - delta.y() * sine,
                                delta.x() * sine + delta.y() * cosine);
    };

    QPolygonF corners;
    corners << rotate(rect.topLeft()) << rotate(rect.topRight())
            << rotate(rect.bottomRight()) << rotate(rect.bottomLeft());
    return corners.boundingRect();
}

}  // namespace ObjectGeometry
