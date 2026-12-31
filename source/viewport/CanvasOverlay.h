#pragma once

// ============================================================================
// CanvasOverlay - typed overlay items drawn above the canvas content (R1 3.4)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// Tools describe what they want on screen (selection outlines, handles, the
// eraser cursor, text highlights, cached pixmaps) as a list of these items;
// a CanvasRenderer draws them in list order. Nothing here paints.
//
// Every item carries its full painter state, so a renderer can draw it without
// knowing what was drawn before it. The QPainter renderer replays the exact
// calls the viewport used to make, which keeps frames byte-identical.
//
// Items are in one of three spaces, decided by the list they are put in:
// container-local (a page or tile, drawn with that container), document, or
// viewport pixels. The item's own transform is applied on top of that space.
//
// Pixmap items carry the caches that let the CPU draw less per frame. A GPU
// renderer gets what they show instead, as Path and Strokes items: the producers
// ask ViewportServices::overlaysAsGeometry(). Object items are objects being
// dragged, on top of everything until they are put down.
// ============================================================================

#include "../strokes/VectorStroke.h"

#include <QBrush>
#include <QFont>
#include <QLineF>
#include <QPen>
#include <QPixmap>
#include <QPolygonF>
#include <QRectF>
#include <QString>
#include <QTransform>
#include <QVector>

class InsertedObject;

struct OverlayItem {
    enum class Kind {
        Line,         ///< line
        Rect,         ///< rect
        RoundedRect,  ///< rect, radiusX/radiusY (absolute)
        Polygon,      ///< polygon
        Ellipse,      ///< centre, radiusX/radiusY
        Text,         ///< rect, textFlags, text, font
        Pixmap,       ///< pixmap at point, or into rect from source (null = whole)
        Path,         ///< path through pathTransform, an open line
        Strokes,      ///< strokes through strokesTransform, like a layer's strokes
        Lines,        ///< strokes through strokesTransform, all lineWidth wide
        Object,       ///< object, drawn like on its page (zoom 1)
    };

    Kind kind = Kind::Rect;

    // ----- Painter state (each item sets all of it) -----
    QPen pen = QPen(Qt::NoPen);
    QBrush brush = QBrush(Qt::NoBrush);
    bool antialias = true;
    bool smoothPixmaps = false;
    qreal opacity = 1.0;
    QTransform transform;  ///< On top of the item's space

    // ----- Geometry, by kind -----
    QLineF line;
    QRectF rect;
    QPointF centre;        ///< Ellipse
    QPointF point;         ///< Pixmap top-left when rect is null
    qreal radiusX = 0.0;
    qreal radiusY = 0.0;
    QPolygonF polygon;
    QString text;
    QFont font;
    int textFlags = 0;
    const QPixmap* pixmap = nullptr;  ///< Not owned; alive for the frame
    QRectF source;                    ///< Pixmap source rect, null = whole pixmap
    const QPolygonF* path = nullptr;  ///< Not owned; alive for the frame
    QTransform pathTransform;         ///< Moves the points, not the pen
    QVector<VectorStroke> strokes;
    /// Moves the strokes' points before the item's transform; they keep their
    /// thickness, as when a transformed selection is put down.
    QTransform strokesTransform;
    qreal lineWidth = 0.0;  ///< Lines: in the item's space, whatever strokesTransform does
    bool growing = false;   ///< Lines: the last one is still being drawn
    const InsertedObject* object = nullptr;  ///< Not owned; alive for the frame
    bool turned = false;    ///< Strokes, Object: in the colours of a light page shown dark
};

using OverlayList = QVector<OverlayItem>;

/// Builders for the common items, so producers read like the drawing they
/// describe.
namespace Overlay {

inline OverlayItem line(const QLineF& l, const QPen& pen, bool antialias = true)
{
    OverlayItem it;
    it.kind = OverlayItem::Kind::Line;
    it.line = l;
    it.pen = pen;
    it.antialias = antialias;
    return it;
}

inline OverlayItem rect(const QRectF& r, const QPen& pen, const QBrush& brush,
                        bool antialias = true)
{
    OverlayItem it;
    it.kind = OverlayItem::Kind::Rect;
    it.rect = r;
    it.pen = pen;
    it.brush = brush;
    it.antialias = antialias;
    return it;
}

inline OverlayItem roundedRect(const QRectF& r, qreal rx, qreal ry, const QPen& pen,
                               const QBrush& brush)
{
    OverlayItem it = rect(r, pen, brush);
    it.kind = OverlayItem::Kind::RoundedRect;
    it.radiusX = rx;
    it.radiusY = ry;
    return it;
}

inline OverlayItem polygon(const QPolygonF& p, const QPen& pen, const QBrush& brush,
                           bool antialias = true)
{
    OverlayItem it;
    it.kind = OverlayItem::Kind::Polygon;
    it.polygon = p;
    it.pen = pen;
    it.brush = brush;
    it.antialias = antialias;
    return it;
}

inline OverlayItem ellipse(const QPointF& centre, qreal rx, qreal ry, const QPen& pen,
                           const QBrush& brush, bool antialias = true)
{
    OverlayItem it;
    it.kind = OverlayItem::Kind::Ellipse;
    it.centre = centre;
    it.radiusX = rx;
    it.radiusY = ry;
    it.pen = pen;
    it.brush = brush;
    it.antialias = antialias;
    return it;
}

/// A line through the points of @p p, mapped by @p toSpace.
inline OverlayItem path(const QPolygonF* p, const QTransform& toSpace, const QPen& pen)
{
    OverlayItem it;
    it.kind = OverlayItem::Kind::Path;
    it.path = p;
    it.pathTransform = toSpace;
    it.pen = pen;
    return it;
}

/// Lines with the shape of pen strokes, but as wide at any zoom. They have the same
/// baseThickness and no pressure.
inline OverlayItem lines(const QVector<VectorStroke>& strokes, const QTransform& toSpace,
                         qreal width, bool growing)
{
    OverlayItem it;
    it.kind = OverlayItem::Kind::Lines;
    it.strokes = strokes;
    it.strokesTransform = toSpace;
    it.lineWidth = width;
    it.growing = growing;
    return it;
}

/// Pixmap at @p topLeft, 1:1 in logical pixels.
inline OverlayItem pixmapAt(const QPixmap* pm, const QPointF& topLeft, bool antialias,
                            bool smooth, qreal opacity = 1.0)
{
    OverlayItem it;
    it.kind = OverlayItem::Kind::Pixmap;
    it.pixmap = pm;
    it.point = topLeft;
    it.antialias = antialias;
    it.smoothPixmaps = smooth;
    it.opacity = opacity;
    return it;
}

}  // namespace Overlay
