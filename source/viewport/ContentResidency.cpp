// ============================================================================
// ContentResidency - Implementation
// ============================================================================
// R1 Phase 3. Moved out of DocumentViewport (preloadStrokeCaches,
// evictDistantTiles, releaseFocusCachesBelowThreshold). The resident-document
// sweep is new: it used to visit every page on each call.
// ============================================================================

#include "ContentResidency.h"

#include "../core/Page.h"
#include "../layers/VectorLayer.h"

#ifdef SPEEDYNOTE_DEBUG
#include <QDebug>
#endif

int ContentResidency::keepMargin(qreal effectiveScale)
{
    if (effectiveScale <= 2.0)
        return 2;
    if (effectiveScale <= 4.0)
        return 1;
    return 0;
}

void ContentResidency::updatePaged(Document* doc, int firstVisible, int lastVisible,
                                   qreal zoom, qreal dpr)
{
    const int pageCount = doc->pageCount();
    const qreal effScale = zoom * dpr;

    // Keep visible +- the margin; preload visible +- 1 within that, so the
    // next update does not evict what this one loaded (and re-decode every
    // image asset on the following stroke). At high zoom the margin is 0 and
    // only the visible pages are preloaded.
    const int pageBuffer = keepMarginInUse(effScale);
    const int keepStart = qMax(0, firstVisible - pageBuffer);
    const int keepEnd = qMin(pageCount - 1, lastVisible + pageBuffer);
    m_hasWindow = true;
    m_firstKept = keepStart;
    m_lastKept = keepEnd;
    const int preloadStart = qMax(qMax(0, firstVisible - 1), keepStart);
    const int preloadEnd = qMin(qMin(pageCount - 1, lastVisible + 1), keepEnd);

    if (doc->isLazyLoadEnabled()) {
        // O(loaded): evict loaded pages outside the window (O1.7.5)
        const QVector<int> loadedIndices = doc->loadedPageIndices();
        for (int i : loadedIndices) {
            if (i >= keepStart && i <= keepEnd) {
                continue;
            }
            doc->evictPage(i);  // Saves if dirty, unless another view needs it
        }
    } else {
        // Resident document: free the caches of tracked pages that left the
        // window. O(tracked), bounded by the windows and displayed pages since
        // the last update.
        for (auto it = m_mayHoldCaches.begin(); it != m_mayHoldCaches.end();) {
            const int i = doc->pageIndexByUuid(*it);
            if (i < 0) {
                it = m_mayHoldCaches.erase(it);  // Page deleted
                continue;
            }
            if (i >= keepStart && i <= keepEnd) {
                ++it;
                continue;
            }
            if (doc->isPageLoaded(i)) {
                Page* page = doc->page(i);
                if (page->hasLayerCachesAllocated()) {
                    page->releaseLayerCaches();
                }
                // Of a PDF, with nothing on it: it is made again when it is needed
                if (page->isPlainPdfPage() && !doc->isPageDirty(i)) {
                    doc->evictPage(i);
                }
            }
            it = m_mayHoldCaches.erase(it);
        }
        // Pages in the window may build caches: preloaded here, or drawn
        for (int i = keepStart; i <= keepEnd; ++i) {
            m_mayHoldCaches.insert(doc->pageUuidAt(i));
        }
    }

    if (!m_usesStrokeCaches) {
        return;
    }

    // Preload nearby pages (page() loads lazily if needed)
    for (int i = preloadStart; i <= preloadEnd; ++i) {
        Page* page = doc->page(i);
        if (!page) continue;

        // A visible page that the next paint draws at the Focus tier would
        // allocate the capped pixmap (~67 MB at high zoom) only for the paint
        // to release it. Off-screen neighbours keep Capped (the tier choice
        // returns Capped for anything outside the view), so they still get
        // the smooth-pan benefit.
        const qreal pageMaxDim = qMax(page->size.width(), page->size.height());
        const bool wouldBeBlurred = effScale * pageMaxDim > VectorLayer::MAX_STROKE_CACHE_DIM;
        if (wouldBeBlurred && i >= firstVisible && i <= lastVisible) {
            continue;
        }

        for (int layerIdx = 0; layerIdx < page->layerCount(); ++layerIdx) {
            VectorLayer* layer = page->layer(layerIdx);
            if (layer && layer->visible && !layer->isEmpty()) {
                layer->ensureStrokeCacheValid(page->size, zoom, dpr);
            }
        }
    }
}

void ContentResidency::clear()
{
    m_mayHoldCaches.clear();
    m_hasWindow = false;
    m_firstKept = 0;
    m_lastKept = -1;
    m_keptRect = QRectF();
    m_keptAround.clear();
}

bool ContentResidency::keepsTile(Document::TileCoord coord) const
{
    const int size = Document::EDGELESS_TILE_SIZE;
    return m_keptRect.intersects(QRectF(coord.first * size, coord.second * size, size, size))
        || m_keptAround.contains(coord);
}

void ContentResidency::evictDistantTiles(Document* doc, const QRectF& viewRect, qreal zoom,
                                         qreal dpr, qreal reach)
{
    const int tileSize = Document::EDGELESS_TILE_SIZE;
    const qreal keep = qMax<qreal>(keepMarginInUse(zoom * dpr) * tileSize, reach);
    m_hasWindow = true;
    m_keptRect = viewRect.adjusted(-keep, -keep, keep, keep);
    const auto around = doc->tilesReachingInto(viewRect);
    m_keptAround = QSet<Document::TileCoord>(around.cbegin(), around.cend());

    // O(loaded tiles), bounded the same way as the paged loaded set
    int evictedCount = 0;
    for (const Document::TileCoord& coord : doc->allLoadedTileCoords()) {
        if (!keepsTile(coord)) {
            doc->evictTile(coord);  // unless another view needs it
            ++evictedCount;
        }
    }

    // The document's index covers every tile on disk, so its links are the same.
#ifdef SPEEDYNOTE_DEBUG
    if (evictedCount > 0) {
        qDebug() << "Evicted" << evictedCount << "tiles, remaining:" << doc->tileCount();
    }
#else
    Q_UNUSED(evictedCount);
#endif
}

void ContentResidency::releaseFocusCaches(Document* doc, const QVector<int>& visiblePages,
                                          qreal zoom, qreal dpr)
{
    const qreal effScale = zoom * dpr;

    auto maybeRelease = [effScale](Page* page) {
        if (!page) return;
        const qreal pageMaxDim = qMax(page->size.width(), page->size.height());
        // Same predicate as the tier choice: when this holds, no tile on this
        // page would pick the Focus tier on the next paint.
        if (effScale * pageMaxDim <= VectorLayer::MAX_STROKE_CACHE_DIM) {
            for (int i = 0; i < page->layerCount(); ++i) {
                if (auto* layer = page->layer(i)) {
                    if (layer->hasFocusCacheAllocated()) {
                        layer->releaseFocusCache();
                    }
                }
            }
        }
    };

    if (doc->isEdgeless()) {
        // Tiles all share EDGELESS_TILE_SIZE: check once, then sweep the
        // loaded tiles
        if (effScale * Document::EDGELESS_TILE_SIZE > VectorLayer::MAX_STROKE_CACHE_DIM) {
            return;  // Tiles still pick the Focus tier; nothing to release
        }
        for (const auto& coord : doc->allLoadedTileCoords()) {
            maybeRelease(doc->getTile(coord.first, coord.second));
        }
    } else {
        for (int idx : visiblePages) {
            maybeRelease(doc->page(idx));
        }
    }
}
