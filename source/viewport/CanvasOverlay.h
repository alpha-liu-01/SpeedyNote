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
// R4 note: Pixmap items carry CPU caches (live stroke, lasso path, selection
// and drag caches, snapshots). A GPU renderer has to replace those with its
// own representation; see the tracked list in R1_PHASE3_RESULTS.md.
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
        Strokes,      ///< strokes, drawn like a vector layer's strokes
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
    /// Pixmap items that cache a line being drawn (the lasso path): the same
    /// line as geometry, with its pen in `pen`, for renderers that draw it
    /// themselves. Not owned; alive for the frame.
    const QPolygonF* path = nullptr;
    QTransform pathTransform;         ///< path to viewport pixels
    QVector<VectorStroke> strokes;
    const InsertedObject* object = nullptr;  ///< Not owned; alive for the frame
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
