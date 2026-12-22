#pragma once

// ============================================================================
// ContentResidency - which pages and tiles stay loaded and cached (R1 3.6)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// A service of the scene: it keeps the stroke caches and loaded content of a
// window around the visible set, and lets go of everything else.
//
// The page-count rule (Q0.2): nothing here walks the document. Every loop is
// over a set bounded by the keep window:
//   - lazy documents (bundles): the loaded pages or tiles. Each update evicts
//     whatever is outside the window, so the set never grows beyond the window
//     plus what other features loaded since the last update;
//   - documents not yet saved (everything resident): the pages that may hold a
//     cache, i.e. the keep windows and the pages the scene displayed since the
//     last update, which this class tracks by uuid.
// ============================================================================

#include "../core/Document.h"

#include <QRectF>
#include <QSet>
#include <QString>
#include <QVector>

#include <functional>

class Page;

class ContentResidency {
public:
    /**
     * @brief Pages (paged) or tiles (edgeless) kept on each side of the view.
     *
     * At high zoom x DPR each cache is large (up to MAX_STROKE_CACHE_DIM
     * squared) while the view covers a fraction of a page, so the window
     * shrinks: 2 up to an effective scale of 2, 1 up to 4, then 0.
     */
    static int keepMargin(qreal effectiveScale);

    /**
     * @brief Whether layers keep the CPU renderer's stroke caches (default).
     *
     * Without them the window is always the widest one: what it keeps does not
     * grow with the zoom, and the next pages are loaded ahead of a pan
     * (ContentLoader), which would be in vain if they were let go again.
     */
    void setUsesStrokeCaches(bool on) { m_usesStrokeCaches = on; }

    /**
     * @brief Tiles an edgeless canvas shows along one side of the view at most:
     *        what limits zooming out. Not a whole number of tiles in view, so it
     *        touches one more.
     *
     * With stroke caches each tile costs a pixmap. Without, it is what has to be
     * loaded that counts (R3 gate).
     */
    int tilesAcross() const { return m_usesStrokeCaches ? 2 : 5; }
    /// The most tiles evictDistantTiles() leaves, wherever the view is, without
    /// stroke caches: those in view and the widest window around them.
    static constexpr int kMostTiles = (5 + 1 + 2 * 2) * (5 + 1 + 2 * 2);

    /// Pages around those in view that may be loaded before a pan that goes on
    /// lets go of some: more than what updatePaged() keeps, so it isn't at it all
    /// the time.
    static constexpr int kMostPagesAround = 12;

    struct PageHooks {
        /// A page that must stay loaded (the inline editor's).
        std::function<bool(int pageIndex)> isPinned;
        /// About to evict this page: drop every reference to its objects.
        std::function<void(Page* page)> willEvict;
    };

    /**
     * @brief Paged documents: let go of what is outside the keep window, then
     *        build the caches of the visible pages +-1 inside it (with
     *        stroke caches in use).
     *
     * Lazy documents evict whole pages (saving dirty ones); resident documents
     * free the pages' stroke caches.
     */
    void updatePaged(Document* doc, int firstVisible, int lastVisible,
                     qreal zoom, qreal dpr, const PageHooks& hooks);

    /// A page the scene is about to draw. Only resident documents need this:
    /// drawing builds caches outside updatePaged().
    void noteDisplayed(const QString& pageUuid) { m_mayHoldCaches.insert(pageUuid); }

    struct TileHooks {
        /// A tile that must stay loaded (the inline editor's).
        std::function<bool(Document::TileCoord coord)> isPinned;
        /// About to evict this tile: drop every reference to its objects.
        /// @return true if the object selection changed.
        std::function<bool(Page* tile)> willEvict;
    };

    /**
     * @brief Edgeless lazy documents: evict the loaded tiles outside the view
     *        plus the keep margin.
     * @param reach How far from the view the frames use tiles, in document units.
     *        Those stay in any case, or they would be loaded again at once.
     * @return true if any willEvict hook reported a selection change.
     */
    bool evictDistantTiles(Document* doc, const QRectF& viewRect, qreal zoom, qreal dpr,
                           const TileHooks& hooks, qreal reach = 0.0);

    /**
     * @brief Free focus caches no tile or page would pick at this zoom.
     *
     * Same predicate as the tier choice: below the cap, the capped pixmap is
     * sharp and the Focus tier is never chosen. Paged: the visible pages (the
     * eviction sweep cleared the rest); edgeless: the loaded tiles.
     */
    static void releaseFocusCaches(Document* doc, const QVector<int>& visiblePages,
                                   qreal zoom, qreal dpr);

    /// Forget tracked pages (a different document is shown).
    void clear() { m_mayHoldCaches.clear(); }

private:
    int keepMarginInUse(qreal effectiveScale) const
    {
        return m_usesStrokeCaches ? keepMargin(effectiveScale) : keepMargin(1.0);
    }

    bool m_usesStrokeCaches = true;
    /// Resident documents: uuids of pages that may hold a stroke cache.
    QSet<QString> m_mayHoldCaches;

    friend class CanvasSceneTests;
};
