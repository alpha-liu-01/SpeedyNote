// ============================================================================
// OverlayCaches - Implementation
// ============================================================================
// R1 Phase 3. Moved out of DocumentViewport (renderCurrentStrokeIncremental,
// currentStrokeTailRect, currentStrokeRangesTouching, resetCurrentStrokeCache,
// renderLassoPathIncremental, resetLassoPathCache, rebuildSelectionCache,
// cacheSelectedObjectsForDrag) with the drawing unchanged.
// ============================================================================

#include "OverlayCaches.h"

#include "../layers/VectorLayer.h"
#include "../objects/InsertedObject.h"

#include <QLineF>
#include <QPainter>
#include <QtMath>

// ============================================================================
// LiveStrokeCache
// ============================================================================

void LiveStrokeCache::reset(QSize physicalSize, qreal dpr, qreal zoom, QPointF pan)
{
    if (m_pixmap.isNull()
        || m_pixmap.size() != physicalSize
        || !qFuzzyCompare(m_pixmap.devicePixelRatio(), dpr)) {
        m_pixmap = QPixmap(physicalSize);
        m_pixmap.setDevicePixelRatio(dpr);
    }
    m_pixmap.fill(Qt::transparent);
    m_lastRenderedPointIndex = 0;
    m_zoom = zoom;
    m_pan = pan;
}

bool LiveStrokeCache::needsReset(QSize physicalSize, qreal zoom, QPointF pan) const
{
    return m_pixmap.isNull() || m_pixmap.size() != physicalSize
        || !qFuzzyCompare(m_zoom, zoom) || m_pan != pan;
}

QRect LiveStrokeCache::tailRect(const VectorStroke& stroke, int fromIndex,
                                const QTransform& toCache, const QRect& viewport) const
{
    const int n = static_cast<int>(stroke.points.size());
    if (fromIndex < 0 || fromIndex >= n) {
        return QRect();
    }

    qreal minX = stroke.points[fromIndex].pos.x();
    qreal maxX = minX;
    qreal minY = stroke.points[fromIndex].pos.y();
    qreal maxY = minY;
    for (int i = fromIndex + 1; i < n; ++i) {
        const QPointF& pos = stroke.points[i].pos;
        minX = qMin(minX, pos.x());
        maxX = qMax(maxX, pos.x());
        minY = qMin(minY, pos.y());
        maxY = qMax(maxY, pos.y());
    }

    // A full thickness of padding: half covers the outline's own half-width at
    // maximum pressure, the rest absorbs the Catmull-Rom curve bowing outside the
    // control points it was built from.
    const qreal pad = stroke.baseThickness + 2.0;
    const QRectF bounds(minX - pad, minY - pad,
                        (maxX - minX) + pad * 2.0, (maxY - minY) + pad * 2.0);

    // Two more pixels after mapping for the antialiased fringe.
    return toCache.mapRect(bounds).toAlignedRect().adjusted(-2, -2, 2, 2)
        .intersected(viewport);
}

QVector<QPair<int, int>> LiveStrokeCache::rangesTouching(const VectorStroke& stroke,
                                                         const QRect& cacheRect,
                                                         const QTransform& toCache) const
{
    QVector<QPair<int, int>> runs;
    const int n = static_cast<int>(stroke.points.size());
    if (n < 2) {
        return runs;
    }

    // Same padding the target region was built with, so a segment is only
    // discarded when its outline cannot reach the region.
    const qreal pad = stroke.baseThickness + 2.0;
    const QRectF target(cacheRect);

    // Testing segments rather than points keeps a long segment that merely
    // passes through the region from being missed.
    int runStart = -1;
    for (int i = 0; i + 1 < n; ++i) {
        const QPointF& a = stroke.points[i].pos;
        const QPointF& b = stroke.points[i + 1].pos;
        const QRectF box(QPointF(qMin(a.x(), b.x()) - pad, qMin(a.y(), b.y()) - pad),
                         QPointF(qMax(a.x(), b.x()) + pad, qMax(a.y(), b.y()) + pad));

        if (toCache.mapRect(box).intersects(target)) {
            if (runStart < 0) {
                runStart = i;
            }
        } else if (runStart >= 0) {
            runs.append({runStart, i});
            runStart = -1;
        }
    }
    if (runStart >= 0) {
        runs.append({runStart, n - 1});
    }

    // Widen each run with curve context and merge the runs that meet, so every
    // repainted segment sees the neighbours a full-stroke render would give it.
    QVector<QPair<int, int>> merged;
    merged.reserve(runs.size());
    for (const QPair<int, int>& run : runs) {
        const int first = qMax(0, run.first - TAIL_CONTEXT_POINTS);
        const int last = qMin(n - 1, run.second + TAIL_CONTEXT_POINTS);
        if (!merged.isEmpty() && first <= merged.last().second + 1) {
            merged.last().second = qMax(merged.last().second, last);
        } else {
            merged.append({first, last});
        }
    }
    return merged;
}

void LiveStrokeCache::update(const VectorStroke& stroke, const QTransform& toCache,
                             const QRect& viewport)
{
    // Rewrite only the tail whose shape can still change, leaving the settled
    // prefix in place. Redrawing the whole stroke per point costs O(n) each
    // frame and O(n^2) across the stroke, which is what drags a long stroke
    // below 1 fps on slower tablets.
    const int n = static_cast<int>(stroke.points.size());
    if (n <= m_lastRenderedPointIndex || n < 2) {
        return;
    }

    const bool hasSemiTransparency = stroke.color.alpha() < 255;

    // Everything drawn into the cache is fully opaque; the stroke's own alpha
    // is applied once at blit time, so overlapping ranges, caps and joints
    // cannot compound and repainting a region twice is harmless.
    auto renderRange = [&](QPainter& cachePainter, int first, int last) {
        // Copying the stroke shares its point vector, so slicing a range out
        // of the copy costs only that range.
        VectorStroke segment = stroke;
        segment.points = stroke.points.mid(first, last - first + 1);
        if (hasSemiTransparency) {
            segment.color.setAlpha(255);
        }
        VectorLayer::renderStroke(cachePainter, segment);
    };

    // A reset cache holds nothing, so there is no settled content to preserve.
    if (m_lastRenderedPointIndex <= 0) {
        m_pixmap.fill(Qt::transparent);

        QPainter cachePainter(&m_pixmap);
        cachePainter.setRenderHint(QPainter::Antialiasing, true);
        cachePainter.setWorldTransform(toCache);
        renderRange(cachePainter, 0, n - 1);
    } else {
        // Whatever the previous render left volatile has to be redone, along
        // with every point added since.
        const int redrawFrom =
            qBound(0, m_lastRenderedPointIndex - 1 - TAIL_VOLATILE_POINTS, n - 1);
        const QRect tail = tailRect(stroke, redrawFrom, toCache, viewport);

        // An empty rect means the new points are off-screen; the cache only
        // spans the viewport, so there is nothing to repaint.
        if (!tail.isEmpty()) {
            // Clearing the region also removes any older part of the stroke
            // that crosses it, so the repaint covers every range reaching in,
            // not just the tail.
            const QVector<QPair<int, int>> ranges = rangesTouching(stroke, tail, toCache);

            QPainter cachePainter(&m_pixmap);
            cachePainter.setCompositionMode(QPainter::CompositionMode_Clear);
            cachePainter.fillRect(tail, Qt::transparent);
            cachePainter.setCompositionMode(QPainter::CompositionMode_SourceOver);

            // A hard-edged clip keeps settled pixels outside the region
            // untouched, and the context points make the geometry inside it
            // identical to a full render, so the two meet without a seam.
            cachePainter.setClipRect(tail);
            cachePainter.setRenderHint(QPainter::Antialiasing, true);
            cachePainter.setWorldTransform(toCache);

            for (const QPair<int, int>& range : ranges) {
                renderRange(cachePainter, range.first, range.second);
            }
        }
    }

    m_lastRenderedPointIndex = n;
}

// ============================================================================
// LassoPathCache
// ============================================================================

void LassoPathCache::reset(QSize physicalSize, qreal dpr, qreal zoom, QPointF pan)
{
    m_pixmap = QPixmap(physicalSize);
    m_pixmap.setDevicePixelRatio(dpr);
    m_pixmap.fill(Qt::transparent);

    m_lastRenderedIndex = 0;
    m_zoom = zoom;
    m_pan = pan;
    m_pathLength = 0;
}

bool LassoPathCache::needsReset(qreal zoom, QPointF pan) const
{
    return m_pixmap.isNull() || !qFuzzyCompare(m_zoom, zoom) || m_pan != pan;
}

QPen LassoPathCache::pen()
{
    QPen pen(QColor(0, 120, 215), 1.5, Qt::DashLine);
    pen.setCosmetic(true);  // Constant width regardless of transform
    return pen;
}

void LassoPathCache::update(const QPolygonF& path,
                            const std::function<QPointF(const QPointF&)>& toViewport)
{
    if (m_lastRenderedIndex >= path.size() - 1) {
        return;
    }

    QPainter cachePainter(&m_pixmap);
    cachePainter.setRenderHint(QPainter::Antialiasing, true);

    for (int i = m_lastRenderedIndex; i < path.size() - 1; ++i) {
        const QPointF vp1 = toViewport(path.at(i));
        const QPointF vp2 = toViewport(path.at(i + 1));

        const qreal segLen = QLineF(vp1, vp2).length();

        // Qt's DashLine is [4, 2] in pen-width units, so a 1.5 px pen gives a
        // [6, 3] px pattern; the offset (also in pen widths) continues it.
        QPen lassoPen = pen();
        lassoPen.setDashOffset(m_pathLength / 1.5);
        cachePainter.setPen(lassoPen);

        cachePainter.drawLine(vp1, vp2);

        m_pathLength += segLen;
    }

    m_lastRenderedIndex = static_cast<int>(path.size()) - 1;
}

// ============================================================================
// Selection and drag caches
// ============================================================================

QPixmap OverlayCaches::renderSelectionStrokes(const QVector<VectorStroke>& strokes,
                                              const QRectF& bounds, qreal zoom, qreal dpr, bool turned)
{
    const int cacheW = qCeil(bounds.width() * zoom * dpr);
    const int cacheH = qCeil(bounds.height() * zoom * dpr);

    // Safety check: prevent excessively large caches
    constexpr int MAX_CACHE_DIM = 4096;
    if (cacheW > MAX_CACHE_DIM || cacheH > MAX_CACHE_DIM || cacheW <= 0 || cacheH <= 0) {
        return QPixmap();
    }

    QPixmap cache(cacheW, cacheH);
    cache.setDevicePixelRatio(dpr);
    cache.fill(Qt::transparent);

    QPainter cachePainter(&cache);
    cachePainter.setRenderHint(QPainter::Antialiasing, true);

    // Scale to current zoom and offset to cache origin
    cachePainter.scale(zoom, zoom);
    cachePainter.translate(-bounds.topLeft());

    for (const VectorStroke& stored : strokes) {
        VectorStroke stroke = stored;
        stroke.color = turned ? DarkPaper::ink(stroke.color) : stroke.color;
        const int strokeAlpha = stroke.color.alpha();

        if (strokeAlpha < 255) {
            // Semi-transparent stroke: render opaque to temp buffer, then composite
            // This prevents alpha compounding within the stroke's self-intersections
            QRectF strokeBounds = stroke.boundingBox;
            strokeBounds.adjust(-stroke.baseThickness, -stroke.baseThickness,
                                stroke.baseThickness, stroke.baseThickness);

            const int tempW = qCeil(strokeBounds.width() * zoom * dpr) + 4;
            const int tempH = qCeil(strokeBounds.height() * zoom * dpr) + 4;

            if (tempW > 0 && tempH > 0 && tempW <= 4096 && tempH <= 4096) {
                QPixmap tempBuffer(tempW, tempH);
                tempBuffer.setDevicePixelRatio(dpr);
                tempBuffer.fill(Qt::transparent);

                QPainter tempPainter(&tempBuffer);
                tempPainter.setRenderHint(QPainter::Antialiasing, true);
                tempPainter.scale(zoom, zoom);
                tempPainter.translate(-strokeBounds.topLeft());

                VectorStroke opaqueStroke = stroke;
                opaqueStroke.color.setAlpha(255);
                VectorLayer::renderStroke(tempPainter, opaqueStroke);
                tempPainter.end();

                // Composite temp buffer to cache with stroke's alpha
                cachePainter.save();
                cachePainter.resetTransform();  // Work in cache pixel coords
                cachePainter.setOpacity(strokeAlpha / 255.0);

                const QPointF cachePos = (strokeBounds.topLeft() - bounds.topLeft()) * zoom;
                cachePainter.drawPixmap(cachePos, tempBuffer);

                cachePainter.setOpacity(1.0);
                cachePainter.restore();
            } else {
                // Fallback: render directly (may have alpha compounding)
                VectorLayer::renderStroke(cachePainter, stroke);
            }
        } else {
            VectorLayer::renderStroke(cachePainter, stroke);
        }
    }

    cachePainter.end();
    return cache;
}

QPixmap OverlayCaches::renderObjectAtIdentity(const InsertedObject* obj, qreal zoom, qreal dpr)
{
    // Sized to the object itself, not position + size
    const QSizeF objectSize = obj->size * zoom;
    const QSize cacheSize(qCeil(objectSize.width() * dpr) + 2,
                          qCeil(objectSize.height() * dpr) + 2);
    if (cacheSize.width() <= 0 || cacheSize.height() <= 0) {
        return QPixmap();
    }

    QPixmap cache(cacheSize);
    cache.setDevicePixelRatio(dpr);
    cache.fill(Qt::transparent);

    // Identity rotation: the drag overlay applies the rotation (quadToQuad)
    // Translate by -position so the object lands at (0, 0): render() draws
    // at (position * zoom) itself.
    QPainter cachePainter(&cache);
    cachePainter.setRenderHint(QPainter::Antialiasing, true);
    cachePainter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    cachePainter.scale(zoom, zoom);
    cachePainter.translate(-obj->position);
    obj->renderUpright(cachePainter);
    cachePainter.end();
    return cache;
}
