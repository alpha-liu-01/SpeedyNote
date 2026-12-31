#pragma once

// ============================================================================
// OverlayCaches - CPU pixmap caches behind the tool overlays (R1 Phase 3)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// The tools keep these caches (until their controllers take them in Phases
// 4-6) and hand the pixmaps to the scene as overlay items; the QPainter work
// that fills them lives here, with the renderer, instead of in the viewport.
//
// R4 note: all of these are CPU-renderer caches. A GPU renderer replaces them
// (live stroke and lasso path as geometry, selection and drag as textures).
// ============================================================================

#include "../strokes/VectorStroke.h"

#include <QPixmap>
#include <QPointF>
#include <QPolygonF>
#include <QRect>
#include <QSize>
#include <QTransform>
#include <QVector>

#include <functional>

class InsertedObject;

/**
 * @brief The stroke being drawn, rasterized incrementally at viewport size.
 *
 * Rendered with VectorLayer::renderStroke(), the same path as finished
 * strokes, so it has the same Catmull-Rom curves. New points rewrite only the
 * tail of the cache; repaints that add no points reuse it as is.
 */
class LiveStrokeCache {
public:
    /// Trailing points whose rendered shape can still change as the stroke
    /// grows. Catmull-Rom reads a four-point window and the outline tangent at
    /// each vertex reads its neighbours, so appending a point disturbs the last
    /// four segments. Everything before that is final and stays untouched.
    static constexpr int TAIL_VOLATILE_POINTS = 6;

    /// Points prepended to a tail redraw purely to supply curve context, so
    /// the redrawn geometry comes out identical to a full-stroke render.
    static constexpr int TAIL_CONTEXT_POINTS = 4;

    /// Clear for a new stroke (or a changed view), reusing the pixmap when the
    /// size and ratio still match: at 4K a reallocation is ~33 MB, which slow
    /// devices feel at stroke start.
    void reset(QSize physicalSize, qreal dpr, qreal zoom, QPointF pan);
    /// Free the pixmap (memory pressure, hidden viewport).
    void release() { m_pixmap = QPixmap(); }
    /// The next update() redraws the whole stroke; the pixmap is kept.
    void restartStroke() { m_lastRenderedPointIndex = 0; }

    /// True if the cache cannot be updated in place for this view.
    bool needsReset(QSize physicalSize, qreal zoom, QPointF pan) const;

    /**
     * @brief Bring the cache up to date with @p stroke.
     * @param toCache Stroke coordinates to cache (viewport) logical pixels.
     * @param viewport The viewport rect in logical pixels.
     *
     * A translucent stroke is drawn opaque: its alpha is applied once at blit
     * time, so overlapping ranges, caps and joints cannot compound.
     */
    void update(const VectorStroke& stroke, const QTransform& toCache, const QRect& viewport);

    const QPixmap& pixmap() const { return m_pixmap; }
    bool isNull() const { return m_pixmap.isNull(); }

private:
    QRect tailRect(const VectorStroke& stroke, int fromIndex, const QTransform& toCache,
                   const QRect& viewport) const;
    QVector<QPair<int, int>> rangesTouching(const VectorStroke& stroke, const QRect& cacheRect,
                                            const QTransform& toCache) const;

    QPixmap m_pixmap;
    int m_lastRenderedPointIndex = 0;  ///< Points already in the cache
    qreal m_zoom = 1.0;                ///< View the cache was built for
    QPointF m_pan;
};

/**
 * @brief The lasso path being drawn, as dashed segments at viewport size.
 *
 * Only new segments are drawn each frame, and the dash offset carries the
 * path length so far, so the pattern runs on without restarting at each point.
 */
class LassoPathCache {
public:
    void reset(QSize physicalSize, qreal dpr, qreal zoom, QPointF pan);
    void release() { m_pixmap = QPixmap(); }
    /// A new path starts: nothing drawn yet, dash pattern from the start.
    void restartPath()
    {
        m_lastRenderedIndex = 0;
        m_pathLength = 0;
    }

    bool needsReset(qreal zoom, QPointF pan) const;

    /// Draw the segments of @p path not drawn yet; @p toViewport maps path
    /// points to viewport pixels.
    void update(const QPolygonF& path, const std::function<QPointF(const QPointF&)>& toViewport);

    const QPixmap& pixmap() const { return m_pixmap; }
    /// The line's pen, with the dash pattern at its start.
    static QPen pen();

private:
    QPixmap m_pixmap;
    int m_lastRenderedIndex = 0;  ///< Last path point drawn
    qreal m_zoom = 0;             ///< View the cache was built for
    QPointF m_pan;
    qreal m_pathLength = 0;       ///< Viewport length drawn so far, for the dash offset
};

namespace OverlayCaches {

/**
 * @brief Lasso-selected strokes, drawn at identity for the selection overlay.
 * @param bounds Document rect the pixmap covers (selection bounds + padding).
 * @return The cache, or a null pixmap when it would exceed 4096 px per side
 *         (the overlay then draws the strokes directly).
 *
 * A translucent stroke is drawn opaque into its own buffer and composited
 * with its alpha, so it does not compound where it crosses itself, while the
 * relative opacity between strokes is kept.
 */
QPixmap renderSelectionStrokes(const QVector<VectorStroke>& strokes, const QRectF& bounds,
                               qreal zoom, qreal dpr, bool turned = false);

/**
 * @brief One object, unrotated, at the current zoom, for the drag fast path.
 * @return Sized to the object only (plus 2 px); null if empty.
 *
 * Drawn at identity rotation like the selection cache; the drag overlay maps
 * it onto the rotated outline.
 */
QPixmap renderObjectAtIdentity(const InsertedObject* obj, qreal zoom, qreal dpr);

}  // namespace OverlayCaches
