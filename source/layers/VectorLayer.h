#pragma once

// ============================================================================
// VectorLayer - A single layer containing vector strokes
// ============================================================================
// Part of the new SpeedyNote document architecture (Phase 1.1.2)
// A layer is a data container for strokes with visibility/opacity control.
// No widget functionality - rendering is done by the Viewport.
// ============================================================================

#include "../core/DarkPaper.h"
#include "../core/NewId.h"
#include "../strokes/StrokeOutline.h"
#include "../strokes/VectorStroke.h"

#include <QString>
#include <QVector>
#include <QJsonObject>
#include <QJsonArray>
#include <QPainter>
#include <QPolygonF>
#include <QPixmap>
#include <QtMath>

#include <atomic>

/**
 * @brief A single vector layer containing strokes.
 * 
 * Layers allow organizing strokes into groups that can be independently
 * shown/hidden, locked, and have opacity applied. This is similar to
 * layer systems in applications like Photoshop or SAI.
 * 
 * VectorLayer is a pure data class - it does not handle input or caching.
 * The DocumentViewport handles rendering with caching optimizations.
 */
class VectorLayer {
public:
    // ===== Layer Properties =====
    QString id;                     ///< UUID for tracking
    QString name = "Layer 1";       ///< User-visible layer name
    bool visible = true;            ///< Whether layer is rendered
    qreal opacity = 1.0;            ///< Layer opacity (0.0 to 1.0)
    bool locked = false;            ///< If true, layer cannot be edited
    QJsonObject unknown;            ///< What a newer version stored with it
    
    /**
     * @brief Default constructor.
     * Creates a layer with a unique ID.
     */
    VectorLayer() {
        id = NewId::make();
    }
    
    /**
     * @brief Constructor with name.
     * @param layerName The display name for this layer.
     */
    explicit VectorLayer(const QString& layerName) : name(layerName) {
        id = NewId::make();
    }
    
    // ===== Stroke Management =====
    
    /**
     * @brief Add a stroke to this layer.
     * @param stroke The stroke to add.
     * 
     * If the stroke cache is valid, the new stroke is marked for incremental
     * rendering (painted on top of the existing cache) instead of triggering
     * a full cache rebuild. This makes pen-up O(1) instead of O(n) at any zoom.
     */
    void addStroke(const VectorStroke& stroke) {
        m_strokes.append(stroke);
        markStrokePending();
    }
    
    /**
     * @brief Add a stroke by moving it (more efficient for large strokes).
     * @param stroke The stroke to move into this layer.
     */
    void addStroke(VectorStroke&& stroke) {
        m_strokes.append(std::move(stroke));
        markStrokePending();
    }
    
    /**
     * @brief Remove a stroke by its ID.
     * @param strokeId The UUID of the stroke to remove.
     * @return True if stroke was found and removed.
     * 
     * If the stroke cache is valid, the removed stroke's region is patched
     * incrementally (clear + re-render overlapping strokes) instead of
     * rebuilding the entire cache. This makes eraser O(k) where k is the
     * number of strokes overlapping the erased one, instead of O(n) for all.
     */
    bool removeStroke(const QString& strokeId) {
        for (int i = static_cast<int>(m_strokes.size()) - 1; i >= 0; --i) {
            if (m_strokes[i].id == strokeId) {
                QRectF removedBounds = m_strokes[i].boundingBox;
                m_strokes.removeAt(i);
                patchCacheAfterRemoval(removedBounds);
                return true;
            }
        }
        return false;
    }
    
    /**
     * @brief Insert a stroke at a draw-order slot (clamped to the valid range).
     * @param index Position in the stroke list; 0 is the bottom of the layer.
     * @param stroke The stroke to insert.
     *
     * Undo/redo of the partial eraser uses this to put strokes back exactly
     * where they were. The cache is patched over the stroke's bounds, because
     * unlike addStroke() the stroke may sit underneath strokes already drawn.
     */
    void insertStroke(int index, const VectorStroke& stroke) {
        index = qBound(0, index, static_cast<int>(m_strokes.size()));
        if (index == m_strokes.size()) {
            addStroke(stroke);
            return;
        }
        m_strokes.insert(index, stroke);
        patchCacheAfterRemoval(stroke.boundingBox);
    }
    
    /**
     * @brief Replace a stroke with zero or more fragments, in place.
     * @param strokeId ID of the stroke to replace.
     * @param replacements Fragments that take its place (may be empty).
     * @param dirtyHint Optional region (layer coords) outside of which the
     *        replacement renders identically to the original. Pass
     *        VectorStroke's `changedBounds` from the cut; the cache patch is
     *        then limited to it instead of the whole stroke's bounds, which
     *        matters for long strokes where a small cut would otherwise
     *        repaint everything the stroke ever touched. A null hint means
     *        "unknown", and patches the full bounds.
     * @return True if the stroke was found and replaced.
     *
     * Used by the partial eraser. Inserting the fragments at the original index
     * keeps drawing order intact: appending them at the end would lift a cut
     * stroke above everything drawn after it, which shows up when strokes
     * overlap in different colours.
     */
    bool replaceStroke(const QString& strokeId, const QVector<VectorStroke>& replacements,
                       const QRectF& dirtyHint = QRectF()) {
        for (int i = 0; i < m_strokes.size(); ++i) {
            if (m_strokes[i].id != strokeId) {
                continue;
            }
            QRectF affected = m_strokes[i].boundingBox;
            m_strokes.removeAt(i);
            for (int j = 0; j < replacements.size(); ++j) {
                affected = affected.united(replacements[j].boundingBox);
                m_strokes.insert(i + j, replacements[j]);
            }
            if (!dirtyHint.isNull()) {
                // A hint that misses the stroke entirely is wrong; ignore it
                // rather than risk leaving a stale cache.
                const QRectF limited = affected.intersected(dirtyHint);
                if (!limited.isEmpty()) {
                    affected = limited;
                }
            }
            // Clears `affected` and re-renders every stroke overlapping it, so
            // both the fragments coming in and the ink cut away are handled.
            patchCacheAfterRemoval(affected);
            return true;
        }
        return false;
    }
    
    /**
     * @brief Get all strokes (const reference).
     * @return Vector of strokes in this layer.
     */
    const QVector<VectorStroke>& strokes() const { return m_strokes; }
    
    /**
     * @brief Get all strokes (mutable reference for modification).
     * @return Mutable vector of strokes.
     */
    QVector<VectorStroke>& strokes() { return m_strokes; }
    
    /**
     * @brief Get the number of strokes in this layer.
     */
    int strokeCount() const { return static_cast<int>(m_strokes.size()); }
    
    /**
     * @brief Check if layer has any strokes.
     */
    bool isEmpty() const { return m_strokes.isEmpty(); }

    /**
     * @brief Identifies the stroke content, for caches kept outside the layer.
     *
     * Never repeats in the process: two layers have the same revision only if
     * one is an unmodified copy of the other, so a cache entry with a matching
     * revision is current even if the layer's address was reused. It changes
     * wherever the pixmap caches below are told about a change, so code that
     * edits strokes() directly has to report it as it always had to.
     */
    quint64 revision() const { return m_revision; }

    /// Tells this layer from every other one there has been. Its address does
    /// not: a page that is loaded may get the memory of one that was let go.
    quint64 instance() const { return m_instance; }
    
    /**
     * @brief Clear all strokes from this layer.
     */
    void clear() { 
        m_strokes.clear(); 
        invalidateStrokeCache();  // Cache needs rebuild
    }
    
    // ===== Hit Testing =====
    
    /**
     * @brief Find all strokes that contain a given point (for eraser).
     * @param pt The point to test.
     * @param radius Eraser radius, measured to the stroke centre line.
     * @return List of stroke IDs that contain the point.
     */
    QVector<QString> strokesAtPoint(const QPointF& pt, qreal radius) const {
        QVector<QString> result;
        for (const auto& stroke : m_strokes) {
            if (stroke.containsPoint(pt, radius)) {
                result.append(stroke.id);
            }
        }
        return result;
    }
    
    /**
     * @brief Find all strokes an eraser disc swept from `a` to `b` touches.
     *
     * Covers the gap left by sampling: EraserController::eraseAt() only sees discrete pointer
     * positions, so a fast swipe would otherwise skip strokes it visibly
     * crossed. See VectorStroke::intersectsEraserSweep().
     *
     * @param a Start of the eraser motion path.
     * @param b End of the eraser motion path.
     * @param radius Eraser radius, measured to the stroke centre line.
     * @return List of stroke IDs touched by the swept disc.
     */
    QVector<QString> strokesInEraserSweep(const QPointF& a, const QPointF& b, qreal radius) const {
        QVector<QString> result;
        for (const auto& stroke : m_strokes) {
            if (stroke.intersectsEraserSweep(a, b, radius)) {
                result.append(stroke.id);
            }
        }
        return result;
    }
    
    /**
     * @brief Calculate bounding box of all strokes in this layer.
     * @return Bounding rectangle, or empty rect if layer is empty.
     */
    QRectF boundingBox() const {
        if (m_strokes.isEmpty()) {
            return QRectF();
        }
        QRectF bounds = m_strokes[0].boundingBox;
        for (int i = 1; i < m_strokes.size(); ++i) {
            bounds = bounds.united(m_strokes[i].boundingBox);
        }
        return bounds;
    }
    
    // ===== Rendering =====
    
    /**
     * @brief Render all strokes in this layer.
     * @param painter The QPainter to render to (should have antialiasing enabled).
     * 
     * Note: This does not apply layer opacity - the caller (Viewport) should
     * handle opacity by rendering to an intermediate pixmap if opacity < 1.0.
     */
    void render(QPainter& painter) const {
        if (!visible || m_strokes.isEmpty()) {
            return;
        }

        // renderStroke mutates pen/brush on the outer painter and never
        // restores them. Wrap the loop so callers (Page::render, thumbnail
        // and export paths in the window) see a clean painter state on return,
        // matching the contract of renderExcluding.
        painter.save();
        for (const auto& stroke : m_strokes) {
            renderStroke(painter, stroke);
        }
        painter.restore();
    }
    
    /**
     * @brief Render a single stroke (static helper for shared use).
     * @param painter The QPainter to render to.
     * @param stroke The stroke to render.
     * 
     * @param turned As on light paper that is shown dark (PaperLook::turned).
     *
     * One fill for the whole outline, so translucent ink is even where the
     * stroke crosses itself.
     */
    static void renderStroke(QPainter& painter, const VectorStroke& stroke, bool turned = false) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(turned ? DarkPaper::ink(stroke.color) : stroke.color);
        painter.drawPath(StrokeOutline::path(stroke));
    }
    
    // ===== Serialization =====
    
    /**
     * @brief Serialize layer to JSON.
     * @return JSON object containing layer data.
     */
    QJsonObject toJson() const {
        QJsonObject obj = propertiesToJson();
        obj["strokes"] = strokesToJson(m_strokes);
        return obj;
    }
    
    /// All but the strokes.
    QJsonObject propertiesToJson() const {
        QJsonObject obj = unknown;
        obj["id"] = id;
        obj["name"] = name;
        obj["visible"] = visible;
        obj["opacity"] = opacity;
        obj["locked"] = locked;
        return obj;
    }
    
    static QJsonArray strokesToJson(const QVector<VectorStroke>& strokes) {
        QJsonArray array;
        for (const auto& stroke : strokes) {
            array.append(stroke.toJson());
        }
        return array;
    }
    
    /**
     * @brief Deserialize layer from JSON.
     * @param obj JSON object containing layer data.
     * @param points Read before, see VectorStroke::fromJson().
     * @return VectorLayer with values from JSON.
     */
    static VectorLayer fromJson(const QJsonObject& obj,
                                QVector<QVector<StrokePoint>>* points = nullptr) {
        VectorLayer layer;
        layer.id = obj["id"].toString();
        layer.name = obj["name"].toString("Layer");
        layer.visible = obj["visible"].toBool(true);
        layer.opacity = obj["opacity"].toDouble(1.0);
        layer.locked = obj["locked"].toBool(false);
        static constexpr const char* kFields[] = {"id", "name", "visible", "opacity", "locked",
                                                  "strokes"};
        layer.unknown = UnknownFields::of(obj, kFields);
        
        // Generate UUID if missing (for backwards compatibility)
        if (layer.id.isEmpty()) {
            layer.id = NewId::make();
        }
        
        QJsonArray strokesArray = obj["strokes"].toArray();
        for (const auto& val : strokesArray) {
            layer.m_strokes.append(VectorStroke::fromJson(val.toObject(), points));
        }
        
        return layer;
    }
    
    // ===== Stroke Cache (Task 1.3.7 + Zoom-Aware Update) =====

    /// Long-side cap (physical pixels) for the per-page/per-tile stroke
    /// pixmap cache. When a page would exceed this at the current zoom,
    /// `computeCacheDivisor` returns >1 and the pixmap is downsampled - this
    /// is the source of the "blurry zoom-in" at extreme zooms. Exposed so
    /// `DocumentViewport::chooseRenderTier` can decide when to switch the
    /// focused page/tile to the viewport-clipped focus cache.
    static constexpr int MAX_STROKE_CACHE_DIM = 4096;

    /// Render-tier dispatch for `renderTiered` / `renderExcludingTiered`.
    /// Selected per-paint per-tile by `DocumentViewport::chooseRenderTier`.
    /// - Capped: legacy whole-page pixmap, capped via `computeCacheDivisor`.
    ///   Used on context (off-screen-ish) tiles, and on every tile when
    ///   effective scale doesn't exceed the cap.
    /// - Focus: viewport-clipped pixmap covering only `focusRect`. Used on
    ///   the focused tile at high zoom while pan/zoom is settled.
    /// - Direct: cache-free, painter clipped to `focusRect`, per-stroke
    ///   bbox cull. Used on the focused tile while pan/zoom is in flight
    ///   (avoids rebuilding the focus pixmap every frame).
    enum class RenderTier { Capped, Focus, Direct };

    /**
     * @brief Ensure stroke cache is valid for the given size, zoom, and DPI.
     * @param size The target size in logical pixels (page size).
     * @param zoom Current zoom level (1.0 = 100%).
     * @param dpr Device pixel ratio for high DPI support.
     * 
     * Cache is built at size * zoom * dpr for sharp rendering at current zoom,
     * capped to MAX_STROKE_CACHE_DIM per dimension using integer-divisor scaling
     * to prevent extreme memory usage at high zoom levels.
     * If the cache is valid but has pending strokes (from addStroke), those are
     * rendered incrementally without rebuilding the entire cache.
     * If cache is invalid, wrong size, or wrong zoom, rebuilds from scratch.
     */
    void ensureStrokeCacheValid(const QSizeF& size, qreal zoom, qreal dpr) {
        int divisor = computeCacheDivisor(size, zoom, dpr);
        QSize physicalSize = cappedPhysicalSize(size, zoom, dpr, divisor);
        
        // Fast path: cache is valid and has pending strokes to append
        if (m_pendingStrokeStart >= 0 && !m_strokeCacheDirty &&
            m_strokeCache.size() == physicalSize &&
            m_cacheDivisor == divisor &&
            qFuzzyCompare(m_cacheZoom, zoom) &&
            qFuzzyCompare(m_cacheDpr, dpr)) {
            appendPendingStrokes();
            return;
        }
        
        // Check if cache is fully valid (no pending, no dirty)
        if (!m_strokeCacheDirty && m_pendingStrokeStart < 0 &&
            m_strokeCache.size() == physicalSize &&
            m_cacheDivisor == divisor &&
            qFuzzyCompare(m_cacheZoom, zoom) &&
            qFuzzyCompare(m_cacheDpr, dpr)) {
            return;  // Cache is valid
        }
        
        // Full rebuild needed (dirty, size changed, or zoom changed)
        m_pendingStrokeStart = -1;
        rebuildStrokeCache(size, zoom, dpr);
    }
    
    // Backward-compatible overload (assumes zoom = 1.0)
    void ensureStrokeCacheValid(const QSizeF& size, qreal dpr) {
        ensureStrokeCacheValid(size, 1.0, dpr);
    }
    
    /**
     * @brief Check if stroke cache is valid.
     */
    bool isStrokeCacheValid() const { return !m_strokeCacheDirty && !m_strokeCache.isNull(); }
    
    /**
     * @brief Check if stroke cache matches the given zoom level.
     * @param zoom The zoom level to check against.
     * @return True if cache was built at this zoom level.
     */
    bool isCacheValidForZoom(qreal zoom) const { 
        return !m_strokeCacheDirty && !m_strokeCache.isNull() && qFuzzyCompare(m_cacheZoom, zoom);
    }
    
    /// Whether the cache of @p tier can be drawn without painting all of it again.
    bool hasCacheFor(RenderTier tier, qreal zoom, qreal dpr, const QRectF& focusRect) const
    {
        switch (tier) {
            case RenderTier::Capped:
                return isCacheValidForZoom(zoom) && qFuzzyCompare(m_cacheDpr, dpr);
            case RenderTier::Focus:
                return !m_focusCacheDirty && !m_focusCache.isNull() && m_focusRect == focusRect
                    && qFuzzyCompare(m_focusZoom, zoom) && qFuzzyCompare(m_focusDpr, dpr);
            case RenderTier::Direct: break;  // it has none
        }
        return false;
    }

    /// Whether the page's PaperLook::turned holds for the caches and all that draws from them,
    /// but not for render().
    void showTurned(bool turned) {
        if (m_turned != turned) {
            m_turned = turned;
            m_strokeCacheDirty = true;
            m_pendingStrokeStart = -1;
            invalidateFocusCache();
        }
    }

    /**
     * @brief Invalidate stroke cache (call when strokes change destructively).
     * Note: This only marks the cache dirty, it does NOT free memory.
     * Used by removeStroke() and clear(). addStroke() uses incremental updates instead.
     */
    void invalidateStrokeCache() {
        m_revision = nextRevision();
        m_strokeCacheDirty = true;
        m_pendingStrokeStart = -1;  // Incremental update no longer possible
        // The focus cache is sourced from the same stroke list, so any
        // destructive change invalidates it too.
        invalidateFocusCache();
    }
    
    /**
     * @brief Repair the caches after a bulk removal confined to one region.
     * @param removedBounds Region covering every removed stroke (page/tile coords).
     *
     * Bulk removals (lasso erase) strip strokes from the vector directly instead
     * of going through removeStroke(), so they have to repair the caches
     * themselves. Patching the region the removals were confined to costs only
     * the strokes overlapping it, where invalidateStrokeCache() would discard
     * both caches and force a full rebuild on the next paint.
     */
    void patchCacheAfterRemovals(const QRectF& removedBounds) {
        patchCacheAfterRemoval(removedBounds);
    }
    
    /**
     * @brief Release stroke cache memory completely.
     * Call this for pages that are far from the visible area to save memory.
     * The cache will be rebuilt lazily when the page becomes visible again.
     */
    void releaseStrokeCache() {
        m_strokeCache = QPixmap();  // Actually free the pixmap memory
        m_strokeCacheDirty = true;
        m_pendingStrokeStart = -1;
        m_cacheZoom = 0;
        m_cacheDpr = 0;
        m_cacheDivisor = 1;
    }

    /**
     * @brief Check if stroke cache is currently allocated (using memory).
     * @return True if cache pixmap is allocated.
     */
    bool hasStrokeCacheAllocated() const { return !m_strokeCache.isNull(); }

    // ===== Focus Cache (viewport-clipped, high-zoom path) =====

    /**
     * @brief Check if focus cache is currently allocated (using memory).
     */
    bool hasFocusCacheAllocated() const { return !m_focusCache.isNull(); }

    /**
     * @brief Mark the focus cache dirty without freeing the pixmap.
     */
    void invalidateFocusCache() {
        m_focusCacheDirty = true;
        m_focusPendingStrokeStart = -1;
    }

    /**
     * @brief Release focus cache memory completely.
     * Called by DocumentViewport when the focused tile changes or when zoom
     * drops below the divisor-one threshold and the focus cache is no longer
     * needed.
     *
     * Marked const because all focus-cache state is `mutable` (the cache is
     * a paint-time optimisation, not part of the layer's logical state); this
     * lets `ensureFocusCacheValid` (also const) bail out cleanly on degenerate
     * inputs.
     */
    void releaseFocusCache() const {
        m_focusCache = QPixmap();
        m_focusCacheDirty = true;
        m_focusPendingStrokeStart = -1;
        m_focusZoom = 0;
        m_focusDpr  = 0;
        m_focusRect = QRectF();
    }

    /**
     * @brief Ensure the focus cache covers focusRect at (zoom, dpr).
     * @param size Owning page/tile size in logical units (only used for the
     *             outer-bounds clamp; physical size is computed from focusRect).
     * @param zoom Current zoom level.
     * @param dpr  Current device pixel ratio.
     * @param focusRect Page/tile-local rectangle to cover (logical units).
     *
     * Cache pixmap physical size = focusRect.size() * zoom * dpr (no divisor).
     * Bounded by the viewport clip in `focusRect`, so it can never exceed
     * screen-pixel scale. Validity key is `(focusRect, zoom, dpr)`; any change
     * forces a full rebuild. Incremental append is used when only new strokes
     * have been pushed and the rect/zoom/dpr have not changed.
     */
    void ensureFocusCacheValid(const QSizeF& size, qreal zoom, qreal dpr,
                               const QRectF& focusRect) const {
        Q_UNUSED(size);
        if (focusRect.isEmpty() || zoom <= 0.0 || dpr <= 0.0) {
            releaseFocusCache();
            return;
        }

        const QSize physicalSize(qMax(1, qCeil(focusRect.width()  * zoom * dpr)),
                                 qMax(1, qCeil(focusRect.height() * zoom * dpr)));
        const bool sameKey =
            qFuzzyCompare(m_focusZoom, zoom) &&
            qFuzzyCompare(m_focusDpr,  dpr)  &&
            m_focusRect == focusRect &&
            !m_focusCache.isNull() &&
            m_focusCache.size() == physicalSize;

        // Fast path: same rect/zoom/dpr, only new strokes appended since
        // last build.
        if (sameKey && !m_focusCacheDirty && m_focusPendingStrokeStart >= 0) {
            appendPendingFocusStrokes();
            return;
        }
        if (sameKey && !m_focusCacheDirty && m_focusPendingStrokeStart < 0) {
            return;  // Cache is fully valid.
        }

        // Full rebuild.
        m_focusPendingStrokeStart = -1;
        rebuildFocusCache(zoom, dpr, focusRect, physicalSize);
    }

    /**
     * @brief Patch the focus cache after removing a stroke.
     * @param removedBounds Bounding box of the removed stroke (page/tile coords).
     *
     * Mirror of `patchCacheAfterRemoval` for the focus cache; only runs when
     * the removed stroke actually intersects `m_focusRect` (otherwise the
     * stroke was outside the cached region and the cache is already correct).
     */
    void patchFocusCacheAfterRemoval(const QRectF& removedBounds) {
        if (m_focusCacheDirty || m_focusCache.isNull() ||
            removedBounds.isEmpty() || m_focusPendingStrokeStart >= 0 ||
            !m_focusRect.intersects(removedBounds)) {
            invalidateFocusCache();
            return;
        }

        // Clear-and-repaint the affected region. The pixmap has its DPR set
        // to (zoom * dpr) by rebuildFocusCache, so the focus painter operates
        // in page/tile-local logical coordinates after a single
        // translate(-m_focusRect.topLeft()).
        //
        // The rect is grown by CACHE_PATCH_MARGIN: clearing an antialiased
        // rect bleeds past its edge, and the redraw clip stops at the edge, so
        // an exact-size patch leaves a background-coloured hairline at the
        // boundary. The margin is intentionally not intersected with
        // m_focusRect - the pixmap clips the overhang for us, and clipping
        // here would reintroduce the seam at the focus rect's own edge.
        const qreal margin = patchMargin(m_focusZoom * m_focusDpr);
        const QRectF patchRect =
            removedBounds.adjusted(-margin, -margin, margin, margin);
        QPainter p(&m_focusCache);
        beginFocusPainter(p);  // antialias + page-local coords
        clearAndRepaintPatch(p, patchRect);
    }
    
    // The functions below are for the canvas, which knows whether the layer is shown: a view may
    // show a layer that the notebook hides, and the other way round (DocumentViewport::showsLayer).

    /**
     * @brief Render using zoom-aware stroke cache.
     * @param painter The QPainter to render to.
     * @param size The page size in logical pixels.
     * @param zoom Current zoom level.
     * @param dpr Device pixel ratio.
     * 
     * The cache is built at size * zoom * dpr physical pixels with devicePixelRatio
     * set to zoom * dpr. This means Qt sees the cache as having logical size = size.
     * If the painter is pre-scaled by zoom, the result is that each cache pixel maps
     * to exactly one physical screen pixel, giving sharp rendering at any zoom level.
     * New strokes are rendered incrementally to the existing cache (no full rebuild).
     */
    void renderWithZoomCache(QPainter& painter, const QSizeF& size, qreal zoom, qreal dpr) {
        if (m_strokes.isEmpty()) {
            return;
        }
        
        ensureStrokeCacheValid(size, zoom, dpr);
        
        if (!m_strokeCache.isNull()) {
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
            // Qt5: cache DPR is clamped to max(1.0, rawScale). When the
            // cache DPR was NOT clamped (rawScale >= 1.0), the pixmap's
            // logical size matches the page/tile size and drawPixmap(0,0)
            // works correctly. We MUST use this point-draw path rather than
            // the QRectF overload because the rect-to-rect mapping path in
            // Qt5's raster engine composites at fractional sub-pixel
            // positions differently, breaking the sub-pixel snap correction
            // that aligns the live stroke cache with the layer cache.
            // Only fall back to the QRectF overload when DPR was clamped
            // (rawScale < 1.0, i.e. zoomed out) where the logical size
            // mismatch requires explicit rect mapping.
            int divisor = computeCacheDivisor(size, zoom, dpr);
            if (zoom * dpr / divisor >= 1.0) {
                painter.drawPixmap(0, 0, m_strokeCache);
            } else {
                painter.drawPixmap(QRectF(0, 0, size.width(), size.height()),
                                   m_strokeCache,
                                   QRectF(0, 0, m_strokeCache.width(), m_strokeCache.height()));
            }
#else
            painter.drawPixmap(0, 0, m_strokeCache);
#endif
        } else {
            // Fallback to direct rendering (shouldn't happen)
            painter.save();
            painter.scale(zoom, zoom);
            render(painter);
            painter.restore();
        }
    }
    
    // Legacy method for backward compatibility (1:1 cache, no zoom)
    void renderWithCache(QPainter& painter, const QSizeF& size, qreal dpr) {
        renderWithZoomCache(painter, size, 1.0, dpr);
    }
    
    /**
     * @brief Render layer strokes excluding specific stroke IDs.
     * @param painter The QPainter to render to (assumed already scaled by zoom).
     * @param excludeIds Set of stroke IDs to skip during rendering.
     * 
     * CR-2B-7: Used during lasso selection to hide original strokes while
     * rendering the transformed copies separately. This bypasses the cache
     * to allow per-stroke exclusion.
     */
    void renderExcluding(QPainter& painter, const QSet<QString>& excludeIds) {
        if (m_strokes.isEmpty() || excludeIds.isEmpty()) {
            // No exclusions needed, but caller expects direct render (no cache)
            render(painter);
            return;
        }

        // renderStroke mutates pen/brush on the outer painter and never
        // restores them. Without this save/restore, the last drawn stroke's
        // brush leaks out and any later drawRect (e.g. the per-page border in
        // QPainterCanvasRenderer::drawPage) fills its area with the leaked color.
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        for (const VectorStroke& stroke : m_strokes) {
            if (!excludeIds.contains(stroke.id)) {
                renderStroke(painter, stroke, m_turned);
            }
        }
        painter.restore();
    }

    // ===== Direct (cache-free) render with bbox cull =====

    /**
     * @brief Render only strokes whose boundingBox intersects clipRect.
     * @param painter Caller-supplied painter, already scaled by zoom.
     * @param clipRect Page/tile-local logical rect; only intersecting strokes
     *                 are drawn.
     *
     * Caller is responsible for `painter.setClipRect(clipRect)` if it wants
     * hard pixel clipping in addition to the bbox cull. Used by `renderTiered`
     * on the Direct tier.
     */
    void renderDirectClipped(QPainter& painter, const QRectF& clipRect) const {
        if (m_strokes.isEmpty()) return;
        painter.setRenderHint(QPainter::Antialiasing, true);
        for (const auto& s : m_strokes) {
            if (s.boundingBox.intersects(clipRect)) {
                renderStroke(painter, s, m_turned);
            }
        }
    }

    /**
     * @brief Render only strokes whose boundingBox intersects clipRect, with
     *        IDs in excludeIds skipped.
     *
     * Replaces the unbounded `renderExcluding` path on the lasso source layer
     * at high zoom. Same complexity class as `renderExcluding` (one bbox test
     * per stroke), but stroke rasterisation only fires for strokes inside the
     * focus rect.
     */
    void renderDirectExcludingClipped(QPainter& painter,
                                      const QSet<QString>& excludeIds,
                                      const QRectF& clipRect) const {
        if (m_strokes.isEmpty()) return;
        painter.setRenderHint(QPainter::Antialiasing, true);
        for (const auto& s : m_strokes) {
            if (excludeIds.contains(s.id)) continue;
            if (s.boundingBox.intersects(clipRect)) {
                renderStroke(painter, s, m_turned);
            }
        }
    }

    // ===== Tiered render dispatch =====

    /**
     * @brief Render this layer at one of three tiers chosen by the viewport.
     *
     * Capped: legacy whole-page pixmap (`renderWithZoomCache`).
     * Focus:  viewport-clipped pixmap covering only `focusRect`.
     * Direct: cache-free, painter clipped to `focusRect`, per-stroke bbox cull.
     *
     * Caller (DocumentViewport) is responsible for releasing the capped cache
     * (`releaseStrokeCache`) on tiles where `tier != Capped` to actually free
     * the memory; this dispatcher only chooses what to draw.
     */
    void renderTiered(QPainter& painter, const QSizeF& size,
                      qreal zoom, qreal dpr,
                      RenderTier tier,
                      const QRectF& focusRect = QRectF()) {
        if (m_strokes.isEmpty()) return;
        // Symmetric to DocumentViewport releasing the capped cache before
        // calling us with tier != Capped: when the dispatcher picks Capped,
        // any leftover focus pixmap (from when this tile was on-screen at
        // high zoom) is dead weight, so free it eagerly.
        if (tier == RenderTier::Capped && hasFocusCacheAllocated()) {
            releaseFocusCache();
        }
        switch (tier) {
        case RenderTier::Capped:
            // Delegate to the existing path; preserves the Qt5 rect-mapping
            // sub-pixel correction (see renderWithZoomCache).
            renderWithZoomCache(painter, size, zoom, dpr);
            break;
        case RenderTier::Focus: {
            ensureFocusCacheValid(size, zoom, dpr, focusRect);
            if (m_focusCache.isNull()) break;
            // The pixmap has DPR set to (zoom * dpr), so its logical size
            // matches m_focusRect.size() in page/tile-local units. The
            // point-draw overload routes through the same fast 1:1 blit
            // path used by the capped cache - no smooth-scale resampling.
            painter.drawPixmap(m_focusRect.topLeft(), m_focusCache);
            break;
        }
        case RenderTier::Direct:
            painter.save();
            // IntersectClip rather than replace: the outer painter may
            // already have a clip (e.g. paintEvent dirty-region), and we
            // only want to further constrain to the focus rect.
            painter.setClipRect(focusRect, Qt::IntersectClip);
            renderDirectClipped(painter, focusRect);
            painter.restore();
            break;
        }
    }

    /**
     * @brief Render this layer with excluded stroke IDs at the chosen tier.
     *
     * Lasso source-layer variant. Capped tier delegates to today's
     * `renderExcluding`. Focus and Direct tiers are identical to each other:
     * cache-free + bbox cull. (A per-tier excluded-IDs cache would have to be
     * invalidated on every selection change, which isn't worth the complexity
     * for the typical lasso interaction pattern.)
     */
    void renderExcludingTiered(QPainter& painter,
                               const QSet<QString>& excludeIds,
                               const QSizeF& size, qreal zoom, qreal dpr,
                               RenderTier tier, const QRectF& focusRect) {
        Q_UNUSED(size);
        Q_UNUSED(zoom);
        Q_UNUSED(dpr);
        if (m_strokes.isEmpty()) return;
        if (tier == RenderTier::Capped) {
            // Same symmetry as `renderTiered`: free the focus pixmap when
            // we're back on the capped path.
            if (hasFocusCacheAllocated()) releaseFocusCache();
            renderExcluding(painter, excludeIds);
            return;
        }
        painter.save();
        painter.setClipRect(focusRect, Qt::IntersectClip);
        renderDirectExcludingClipped(painter, excludeIds, focusRect);
        painter.restore();
    }

private:
    QVector<VectorStroke> m_strokes;  ///< All strokes in this layer
    bool m_turned = false;            ///< See showTurned()

    static quint64 nextRevision() {
        static std::atomic<quint64> last{0};  // layers also load on worker threads
        return ++last;
    }
    quint64 m_revision = nextRevision();  ///< See revision()
    quint64 m_instance = nextRevision();  ///< See instance()
    
    // Stroke cache for performance (Task 1.3.7 + Zoom-Aware + Incremental)
    mutable QPixmap m_strokeCache;          ///< Cached rendered strokes at current zoom
    mutable bool m_strokeCacheDirty = true; ///< Whether cache needs full rebuild
    mutable qreal m_cacheZoom = 1.0;        ///< Zoom level cache was built at
    mutable qreal m_cacheDpr = 1.0;         ///< DPI ratio cache was built at
    mutable int m_cacheDivisor = 1;         ///< Integer divisor applied for resolution cap

    // Viewport-clipped focus cache (high-zoom path). When the capped cache
    // would have to apply a divisor > 1 (effective scale * pageMaxDim >
    // MAX_STROKE_CACHE_DIM), DocumentViewport drops the whole-page pixmap
    // and asks for a focus cache instead, sized to the viewport-tile
    // intersection only. Memory is bounded by viewport pixels, not page size.
    mutable QPixmap m_focusCache;           ///< Crisp pixmap for focusRect
    mutable QRectF  m_focusRect;            ///< Page/tile-local logical bounds covered
    mutable qreal   m_focusZoom = 0.0;      ///< Zoom focus cache was built at
    mutable qreal   m_focusDpr  = 0.0;      ///< DPR focus cache was built at
    mutable bool    m_focusCacheDirty = true;
    /// Index of first stroke pending incremental render into the focus cache,
    /// or -1 if none. Mirrors m_pendingStrokeStart for the focus cache.
    mutable int     m_focusPendingStrokeStart = -1;
    
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    // Qt5: when zoom*dpr < 1.0 the cache DPR is clamped to 1.0, so the
    // painter's logical canvas is smaller than the page. Apply a manual
    // scale transform so strokes (in page coordinates) map correctly to
    // cache pixels and rasterize with proper anti-aliasing at the target
    // resolution. When rawScale >= 1.0 this is a no-op.
    static void applyCachePainterScale(QPainter& p, qreal rawScale) {
        if (rawScale < 1.0) {
            p.scale(rawScale, rawScale);
        }
    }
#else
    static void applyCachePainterScale(QPainter&, qreal) {}
#endif
    
    /// Index of first stroke pending incremental render, or -1 if none.
    /// When addStroke() is called and the cache is valid, the stroke index is
    /// recorded here. On next ensureStrokeCacheValid(), only these new strokes
    /// are painted to the existing cache — no allocation, no full re-render.
    mutable int m_pendingStrokeStart = -1;
    
    /**
     * @brief Mark the last added stroke for incremental cache rendering.
     * 
     * If the cache is currently valid, records the stroke index so it can be
     * painted incrementally. If the cache is already dirty (needs full rebuild),
     * stays dirty — the new stroke will be included in the next full rebuild.
     */
    void markStrokePending() {
        m_revision = nextRevision();
        if (!m_strokeCacheDirty && !m_strokeCache.isNull()) {
            // Cache is valid — mark for incremental update
            if (m_pendingStrokeStart < 0) {
                m_pendingStrokeStart = static_cast<int>(m_strokes.size()) - 1;
            }
            // If m_pendingStrokeStart is already set (multiple adds between paints),
            // keep the earlier index so all new strokes get rendered.
        } else {
            // Cache is dirty anyway — full rebuild will include this stroke
            m_strokeCacheDirty = true;
        }
        // Mirror the same logic on the focus cache. It is independent: the
        // user might be at high zoom (focus cache live, capped released) or
        // moderate zoom (capped live, focus released), and either may need
        // an incremental append for the same new stroke.
        markFocusStrokePending();
    }

    /**
     * @brief Mark the latest stroke for incremental focus-cache rendering.
     */
    void markFocusStrokePending() {
        if (!m_focusCacheDirty && !m_focusCache.isNull()) {
            if (m_focusPendingStrokeStart < 0) {
                m_focusPendingStrokeStart = static_cast<int>(m_strokes.size()) - 1;
            }
        } else {
            m_focusCacheDirty = true;
        }
    }
    
    /**
     * @brief How far the clear-and-redraw patch reaches past the changed
     *        bounds: the minimum margin, in logical units and in cache pixels
     *        (see patchMargin()).
     *
     * A patch clears a rectangle and then redraws the strokes inside a clip of
     * the same rectangle. Without this margin the two edges land on the same
     * fractional device pixel: the clear (antialiased in the focus path) bleeds
     * half a pixel outwards while the clip cuts the redraw at the exact edge,
     * leaving a 1-pixel line of background behind - the "thin white ring" seen
     * around the erased area. Growing both the clear and the clip keeps them
     * consistent: at the new boundary the cleared+redrawn pixels equal the
     * untouched originals, so the seam has nothing to show.
     */
    static constexpr qreal CACHE_PATCH_MARGIN = 2.0;

    /**
     * @brief The patch margin in logical units for a cache of the given scale.
     * @param pixelsPerUnit Cache pixels per logical unit (zoom * dpr / divisor).
     *
     * The seam is a cache-pixel effect, so the margin must cover at least
     * CACHE_PATCH_MARGIN cache pixels. A fixed 2-unit margin is 0.5 pixel at
     * 0.25x, where the seam comes back on zoomed-out pages, so the margin
     * grows as the cache gets coarser. It never drops below
     * CACHE_PATCH_MARGIN units, which is the margin the seam fix was
     * verified with at high zoom.
     */
    static qreal patchMargin(qreal pixelsPerUnit) {
        return qMax(CACHE_PATCH_MARGIN, CACHE_PATCH_MARGIN / qMax(pixelsPerUnit, 0.01));
    }

    /**
     * @brief Clear `rect` and redraw every stroke crossing it, without AA bleed.
     *
     * Shared by the capped and focus caches so the two cannot drift apart.
     */
    void clearAndRepaintPatch(QPainter& p, const QRectF& rect) const {
        // Clearing must be aliased: an antialiased fillRect covers partial
        // pixels just outside `rect`, and those are never redrawn because the
        // clip below stops at the edge.
        const bool hadAA = p.testRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setCompositionMode(QPainter::CompositionMode_Clear);
        p.fillRect(rect, Qt::transparent);
        p.setRenderHint(QPainter::Antialiasing, hadAA);

        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        p.setClipRect(rect);
        for (const auto& s : m_strokes) {
            if (s.boundingBox.intersects(rect)) renderStroke(p, s, m_turned);
        }
    }

    /**
     * @brief Render pending strokes incrementally to the existing cache.
     * 
     * Called by ensureStrokeCacheValid() when the cache is valid but has
     * new strokes to append. Renders only the new strokes (O(k) where k
     * is the number of new strokes, typically 1) instead of all n strokes.
     */
    void appendPendingStrokes() const {
        if (m_pendingStrokeStart < 0 || m_strokeCache.isNull()) return;
        
        QPainter cachePainter(&m_strokeCache);
        cachePainter.setRenderHint(QPainter::Antialiasing, true);
        applyCachePainterScale(cachePainter, m_cacheZoom * m_cacheDpr / m_cacheDivisor);
        
        for (int i = m_pendingStrokeStart; i < m_strokes.size(); ++i) {
            renderStroke(cachePainter, m_strokes[i], m_turned);
        }
        
        m_pendingStrokeStart = -1;
    }
    
    /**
     * @brief Patch the stroke cache after removing a stroke.
     * @param removedBounds Bounding box of the removed stroke (in page/tile coords).
     * 
     * If the cache is valid, clears the removed stroke's bounding box region
     * and re-renders only the strokes that overlap that region. This is O(k)
     * where k is the number of overlapping strokes, not O(n) for all strokes.
     * Falls back to full invalidation if the cache is already dirty.
     */
    void patchCacheAfterRemoval(const QRectF& removedBounds) {
        m_revision = nextRevision();
        // Patch (or invalidate) the focus cache regardless of capped-cache
        // state - the two caches are independent.
        patchFocusCacheAfterRemoval(removedBounds);

        // Cannot patch if cache is not in a usable state
        if (m_strokeCacheDirty || m_strokeCache.isNull() ||
            removedBounds.isEmpty() || m_pendingStrokeStart >= 0) {
            // invalidateStrokeCache() also invalidates the focus cache; the
            // patch above already handled that path, so call the direct
            // capped-only invalidation to avoid redundant work.
            m_strokeCacheDirty = true;
            m_pendingStrokeStart = -1;
            return;
        }
        
        QPainter cachePainter(&m_strokeCache);
        applyCachePainterScale(cachePainter, m_cacheZoom * m_cacheDpr / m_cacheDivisor);

        // Grow the patched rect for the same reason as the focus cache: a
        // clear that lands on a fractional device pixel and a redraw clipped to
        // the same edge cannot line up, and the mismatch shows as a hairline.
        cachePainter.setRenderHint(QPainter::Antialiasing, true);
        const qreal margin = patchMargin(m_cacheZoom * m_cacheDpr / m_cacheDivisor);
        const QRectF patchRect =
            removedBounds.adjusted(-margin, -margin, margin, margin);
        clearAndRepaintPatch(cachePainter, patchRect);
    }
    
    /**
     * @brief Rebuild stroke cache at given size and zoom.
     * @param size Target size in logical pixels (page size).
     * @param zoom Zoom level to render at.
     * @param dpr Device pixel ratio.
     * 
     * Creates a cache pixmap capped to MAX_STROKE_CACHE_DIM per dimension.
     * When the full-resolution size exceeds the cap, an integer divisor N is
     * applied so each cache pixel maps to exactly NxN sub-pixels, avoiding
     * fractional-pixel aliasing.
     */
    /**
     * @brief Set up the focus-cache painter in page/tile-local logical coords.
     *
     * Pre-condition: `m_focusCache` is allocated with
     * `setDevicePixelRatio(m_focusZoom * m_focusDpr)`, so the painter starts
     * in logical-pixel space (1 unit = 1 page/tile point inside `m_focusRect`).
     * After this call, drawing a stroke at its page/tile-local position
     * lands in the right pixel. Caller is responsible for any clip.
     */
    void beginFocusPainter(QPainter& p) const {
        p.setRenderHint(QPainter::Antialiasing, true);
        p.translate(-m_focusRect.topLeft());
    }

    /**
     * @brief Rebuild the focus cache from scratch.
     *
     * The pixmap is allocated at physical pixel size and tagged with
     * `setDevicePixelRatio(zoom * dpr)`, so its logical size matches
     * `focusRect.size()`. This lets `drawPixmap(focusRect.topLeft(), pixmap)`
     * blit at exactly 1 cache pixel = 1 screen pixel through Qt's fast path
     * (no QRectF rect-to-rect resample), matching the capped cache pattern.
     */
    void rebuildFocusCache(qreal zoom, qreal dpr,
                           const QRectF& focusRect,
                           const QSize& physicalSize) const {
        m_focusCache = QPixmap(physicalSize);
        m_focusCache.setDevicePixelRatio(zoom * dpr);
        m_focusCache.fill(Qt::transparent);

        m_focusZoom = zoom;
        m_focusDpr  = dpr;
        m_focusRect = focusRect;
        m_focusCacheDirty = false;

        if (m_strokes.isEmpty()) return;

        QPainter p(&m_focusCache);
        beginFocusPainter(p);
        // Cull to the visible rect so per-stroke renderStroke can early-exit.
        p.setClipRect(focusRect);
        for (const auto& stroke : m_strokes) {
            if (stroke.boundingBox.intersects(focusRect)) {
                renderStroke(p, stroke, m_turned);
            }
        }
    }

    /**
     * @brief Append pending strokes incrementally to the focus cache.
     */
    void appendPendingFocusStrokes() const {
        if (m_focusPendingStrokeStart < 0 || m_focusCache.isNull()) return;
        QPainter p(&m_focusCache);
        beginFocusPainter(p);
        p.setClipRect(m_focusRect);
        for (int i = m_focusPendingStrokeStart; i < m_strokes.size(); ++i) {
            if (m_strokes[i].boundingBox.intersects(m_focusRect)) {
                renderStroke(p, m_strokes[i], m_turned);
            }
        }
        m_focusPendingStrokeStart = -1;
    }

    void rebuildStrokeCache(const QSizeF& size, qreal zoom, qreal dpr) const {
        int divisor = computeCacheDivisor(size, zoom, dpr);
        QSize physicalSize = cappedPhysicalSize(size, zoom, dpr, divisor);
        qreal rawScale = zoom * dpr / divisor;
        
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        // Qt5: QPixmap::setDevicePixelRatio() breaks with values < 1.0.
        // Use DPR = max(1.0, rawScale) and compensate with a painter scale()
        // so strokes rasterize at the correct zoomed-out resolution with
        // proper anti-aliasing (instead of rendering at page resolution and
        // then downscaling the whole pixmap, which causes aliasing).
        qreal cacheDpr = qMax(1.0, rawScale);
#else
        qreal cacheDpr = rawScale;
#endif
        
        m_strokeCache = QPixmap(physicalSize);
        m_strokeCache.setDevicePixelRatio(cacheDpr);
        m_strokeCache.fill(Qt::transparent);
        
        if (m_strokes.isEmpty()) {
            m_strokeCacheDirty = false;
            m_cacheZoom = zoom;
            m_cacheDpr = dpr;
            m_cacheDivisor = divisor;
            return;
        }
        
        QPainter cachePainter(&m_strokeCache);
        cachePainter.setRenderHint(QPainter::Antialiasing, true);
        applyCachePainterScale(cachePainter, rawScale);
        
        for (const auto& stroke : m_strokes) {
            renderStroke(cachePainter, stroke, m_turned);
        }
        
        m_strokeCacheDirty = false;
        m_cacheZoom = zoom;
        m_cacheDpr = dpr;
        m_cacheDivisor = divisor;
    }
    
    static int computeCacheDivisor(const QSizeF& size, qreal zoom, qreal dpr) {
        int desiredMax = static_cast<int>(
            qMax(size.width(), size.height()) * zoom * dpr);
        if (desiredMax <= MAX_STROKE_CACHE_DIM) return 1;
        return (desiredMax + MAX_STROKE_CACHE_DIM - 1) / MAX_STROKE_CACHE_DIM;
    }
    
    static QSize cappedPhysicalSize(const QSizeF& size, qreal zoom, qreal dpr,
                                    int divisor) {
        return QSize(static_cast<int>(size.width()  * zoom * dpr / divisor),
                     static_cast<int>(size.height() * zoom * dpr / divisor));
    }
};
