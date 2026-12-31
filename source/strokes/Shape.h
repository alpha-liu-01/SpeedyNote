#pragma once

// ============================================================================
// Shape - a stroke that is a line, an arrow, a rectangle or the like
// ============================================================================
// A shape is a stroke with a note of what it is: the field "shape", with its kind
// and which points of the stroke are its corners. So everything that can draw,
// store, erase, select, copy or export strokes can do it with shapes, also older
// versions of SpeedyNote, and a thousand of them cost what a thousand strokes do.
//
// The corners are read from the points each time. A stroke that was cut is no
// longer a shape, one that was moved or turned still is, whoever did it. A stroke
// keeps its field when it isn't one any more; only of() says whether it is.
//
// Strokes are drawn as smooth curves through their points (StrokeOutline). For
// straight sides and sharp corners the points stand close together at a corner, and
// further and further apart from there.
// ============================================================================

#include "VectorStroke.h"

#include <QPointF>
#include <QString>
#include <QTransform>
#include <QVector>

struct Shape {
    enum class Kind { None, Line, Arrow, Rectangle, Ellipse, Triangle, Polygon };

    Kind kind = Kind::None;
    /// Line, arrow: from and to. Rectangle: its four, in turn. Ellipse: the four ends of its
    /// axes, in turn. It may be slanted, if the stroke was.
    QVector<QPointF> corners;

    bool isValid() const { return kind != Kind::None; }

    // ----- Strokes -----

    /// What @p stroke is. Not valid if it is none, or no longer.
    static Shape of(const VectorStroke& stroke);
    /// Quick: false for nearly all strokes that aren't one.
    static bool mayBe(const VectorStroke& stroke) { return !stroke.unknown.isEmpty() && stroke.unknown.contains(QLatin1String("shape")); }
    /// Gives @p stroke the points of this shape. Its id, colour and thickness stay.
    /// @p longest: no part between two points is longer. 0: as few points as it takes.
    void applyTo(VectorStroke& stroke, qreal pressure = 1.0, qreal longest = 0.0) const;

    // ----- Making one -----

    /// Pulled open from @p from to @p to. @p regular: a square, a circle, or a line in steps of 15 degrees.
    /// A polygon isn't pulled open but drawn, see recognized().
    static Shape pulled(Kind kind, QPointF from, QPointF to, bool regular = false);

    /**
     * @brief What somebody has drawn by hand.
     * @param unit A pixel on the screen, in the units of @p points.
     * @param wanted Polygon: it is one, however it looks. None: whatever fits, or nothing.
     */
    static Shape recognized(const QVector<StrokePoint>& points, qreal unit, Kind wanted = Kind::None);

    // ----- Changing one -----

    /// With the corner @p index there. Rectangles stay what they are, and so do ellipses:
    /// what is opposite stays in its place.
    Shape withCorner(int index, QPointF at, bool regular = false) const;
    Shape mapped(const QTransform& transform) const;

    static QString nameOf(Kind kind);
    static Kind kindOf(const QString& name);
};
