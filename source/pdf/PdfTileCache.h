#pragma once

// ============================================================================
// PdfTileCache - app-wide tiled PDF rendering cache (2.0 sub-phase R2)
// ============================================================================
// Design: docs/private/R2_PDF_TILES_QA.md, docs/private/R2_PDF_TILES_SUBPLAN.md
//
//  - Detail tiles: 512x512 device-pixel squares rendered at the exact on-screen
//    scale and blitted 1:1. Tiles of an older scale or style are kept as
//    placeholders until replaced.
//  - Base level: one small whole-page image (long side 1024 px) per page, so a
//    visible page is never blank.
//  - One cache for the whole app with byte budgets; keys contain the resolved
//    PDF path, so split views of the same notebook share tiles.
//  - Rendering happens only on PdfTileWorker threads. Everything in this class
//    runs on the GUI thread, so the draw path takes no locks.
// ============================================================================

#include <QHash>
#include <QImage>
#include <QObject>
#include <QPixmap>
#include <QRect>
#include <QRectF>
#include <QSet>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>

class PdfTileWorker;
struct PdfTileResult;

// ----------------------------------------------------------------------------
// Keys and references
// ----------------------------------------------------------------------------

/// A page of a resolved PDF file (not a notebook page): the cache never sees
/// notebook page order, so inserting/deleting notebook pages never invalidates
/// tiles, and two PDF sources in one notebook can never collide.
struct PdfPageRef {
    QString pdfPath;     ///< Resolved file path.
    int pdfPage = -1;    ///< 0-based page index in that file.
    QSizeF pageSizePt;   ///< Page size in PDF points.
    /// Path and page are known, the size is still being read by a tile worker
    /// (PdfTileCache::pageSizePt). Not valid yet, but not "no PDF" either.
    bool pending = false;

    bool isValid() const { return !pdfPath.isEmpty() && pdfPage >= 0 && !pageSizePt.isEmpty(); }
};

/// What a tile looks like: light, or dark with/without image masking.
/// Tiles of another style are only used as placeholders.
namespace PdfTileStyle {
constexpr quint8 Light = 0;
constexpr quint8 DarkInvertAll = 1;   ///< dark mode, images inverted too
constexpr quint8 DarkKeepImages = 2;  ///< dark mode, raster images left as-is
inline quint8 from(bool darkMode, bool keepImages)
{
    return !darkMode ? Light : (keepImages ? DarkKeepImages : DarkInvertAll);
}
} // namespace PdfTileStyle

struct PdfTileKey {
    QString path;
    int page = -1;
    qint64 scaleKey = 0;  ///< PdfTileCache::scaleKeyFor(scale); 0 for base images
    int tx = -1;          ///< tile column; -1 for the base image
    int ty = -1;          ///< tile row;    -1 for the base image
    quint8 style = PdfTileStyle::Light;

    /// tx of a page-size job (PdfTileCache::pageSizePt): `page` is the first
    /// page of a block. Never stored as an image.
    static constexpr int kPageInfoTx = -2;

    bool isBase() const { return tx == -1; }
    bool isPageInfo() const { return tx == kPageInfoTx; }
    bool operator==(const PdfTileKey& o) const
    {
        return page == o.page && scaleKey == o.scaleKey && tx == o.tx && ty == o.ty
            && style == o.style && path == o.path;
    }
    bool operator!=(const PdfTileKey& o) const { return !(*this == o); }
};

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
using PdfTileHashT = uint;
#else
using PdfTileHashT = size_t;
#endif

inline PdfTileHashT qHash(const PdfTileKey& k, PdfTileHashT seed = 0)
{
    PdfTileHashT h = qHash(k.path, seed);
    const auto mix = [&h](PdfTileHashT v) { h ^= v + 0x9e3779b9u + (h << 6) + (h >> 2); };
    mix(qHash(k.page));
    mix(qHash(k.scaleKey));
    mix(qHash(k.tx));
    mix(qHash(k.ty));
    mix(qHash(k.style));
    return h;
}

// ----------------------------------------------------------------------------
// PdfTileStore - resident images, byte budgets, eviction (GUI thread only)
// ----------------------------------------------------------------------------

/**
 * @brief The resident tile images and their memory accounting.
 *
 * Detail tiles and base images have separate byte budgets. Eviction order:
 *   1. images of a style other than their page's current style,
 *   2. detail tiles of a scale other than their page's current scale, and
 *      images of pages not shown recently,
 *   3. everything else, least recently used first.
 * Images used within the last kPinMs are never evicted (the budget is allowed
 * to overshoot rather than evict what is on screen).
 */
class PdfTileStore {
public:
    /// "On screen": drawn this recently. Short on purpose: anything drawn
    /// longer ago is off screen or still repainted (and re-pinned) every
    /// frame. A 1 s pin kept several recent views resident at once and the
    /// soak test overshot the budget by 1.6x.
    static constexpr qint64 kPinMs = 250;
    /// A page counts as "shown recently" for this long after its last plan.
    static constexpr qint64 kRecentPageMs = 5000;

    PdfTileStore();

    void setBudgets(qint64 detailBytes, qint64 baseBytes);
    qint64 detailBudget() const { return m_budget[0]; }
    qint64 baseBudget() const { return m_budget[1]; }

    /// Replace the clock (milliseconds, monotonic). For tests.
    void setClock(std::function<qint64()> clock) { m_clock = std::move(clock); }
    qint64 now() const { return m_clock(); }

    /// Record what a page is currently shown at (drives eviction classes).
    void markPageCurrent(const QString& path, int page, qint64 scaleKey, quint8 style);

    /// Look up an image; @p touch marks it used (LRU order), and @p pin also
    /// marks it on screen (not evictable for kPinMs). Images that are only
    /// kept warm, such as neighbour pages' bases, are touched without a pin.
    const QPixmap* find(const PdfTileKey& key, bool touch, bool pin = true);
    bool contains(const PdfTileKey& key) const { return m_entries.contains(key); }
    /// Whether the image with this QPixmap::cacheKey() is resident.
    bool holds(qint64 imageKey) const { return m_images.contains(imageKey); }
    /// Images let go so far, for whatever reason.
    quint64 removals() const { return m_removals; }

    /// @p pin: the image is about to be drawn (a visible request), so it is
    /// pinned like a just-used one. Prefetched images are inserted unpinned:
    /// pinning them let a zoomed-around page overshoot the budget ~2x.
    void insert(const PdfTileKey& key, const QPixmap& pixmap, bool pin = true);
    /// Bytes of images used within the last kPinMs (not evictable).
    qint64 pinnedBytes(bool base) const;

    /// All resident keys of one PDF page (detail and base, any scale/style).
    QVector<PdfTileKey> keysForPage(const QString& path, int page) const;

    void dropPdf(const QString& path);
    /// Drop everything that is not pinned.
    void trim();
    void clear();

    int count(bool base) const { return m_count[base ? 1 : 0]; }
    qint64 bytes(bool base) const { return m_bytes[base ? 1 : 0]; }

private:
    struct Entry {
        QPixmap pixmap;
        qint64 bytes = 0;
        qint64 lastUsedMs = 0;
        quint64 useTick = 0;
    };
    struct PageState {
        qint64 scaleKey = 0;
        quint8 style = 0;
        qint64 shownMs = 0;
    };
    using PageId = QPair<QString, int>;

    int evictionClass(const PdfTileKey& key, qint64 nowMs) const;
    void evictFor(bool base);
    void remove(const PdfTileKey& key);

    QHash<PdfTileKey, Entry> m_entries;
    QHash<PageId, QVector<PdfTileKey>> m_byPage;
    QSet<qint64> m_images;  ///< The entries' QPixmap::cacheKey()
    quint64 m_removals = 0;
    QHash<PageId, PageState> m_pages;
    qint64 m_budget[2] = {32LL << 20, 24LL << 20};
    qint64 m_bytes[2] = {0, 0};
    int m_count[2] = {0, 0};
    quint64 m_tick = 0;
    std::function<qint64()> m_clock;
};

// ----------------------------------------------------------------------------
// PdfTileCache
// ----------------------------------------------------------------------------

class PdfTileCache : public QObject {
    Q_OBJECT

public:
    static constexpr int kTileSize = 512;
    static constexpr int kBaseLongSide = 1024;

    /// What to queue for rendering while planning a page.
    enum class RequestPolicy {
        None,      ///< lookup only (gesture snapshots)
        BaseOnly,  ///< scrolling: only the cheap base image
        Full,      ///< settled: base + exact tiles + prefetch ring
    };

    struct DrawPlan {
        QPixmap base;               ///< whole-page image to stretch to the page rect; may be null
        bool baseIsPlaceholder = false;  ///< base is of another style
        /// Exact tiles: rect in page device pixels at the requested scale (1:1 blit).
        QVector<QPair<QRect, QPixmap>> exact;
        /// Older-scale or other-style tiles, already mapped to the requested
        /// scale (page device pixels). Draw in order: later entries are better.
        QVector<QPair<QRectF, QPixmap>> placeholders;
        /// Visible tile cells (page device pixels) with no exact tile yet:
        /// where the base image and placeholders are needed. Empty when
        /// complete or when the base is final.
        QVector<QRect> missing;
        /// True when nothing better is pending: either every visible exact
        /// tile is present, or the base image is the final image.
        bool complete = false;
        /// True when the base image is the final image at this scale (page no
        /// larger on screen than the base), so no exact tiles exist.
        bool baseIsFinal = false;
    };

    struct Stats {
        int detailTiles = 0;
        qint64 detailBytes = 0;
        qint64 detailBudget = 0;
        int baseImages = 0;
        qint64 baseBytes = 0;
        qint64 baseBudget = 0;
        int queued = 0;
        int inFlight = 0;
        quint64 rendered = 0;
        quint64 staleDrops = 0;
        quint64 aborts = 0;
        double meanRenderMs = 0.0;
        int guiThreadRenders = 0;  ///< must stay 0 (acceptance criterion 1)
        int workerThreads = 0;
    };

    /// The app-wide instance (parented to the QCoreApplication).
    static PdfTileCache& instance();

    explicit PdfTileCache(QObject* parent = nullptr);
    ~PdfTileCache() override;

    // ----- Geometry helpers (pure) -----
    static qint64 scaleKeyFor(qreal scale);
    static qreal scaleForKey(qint64 key);
    /// Device size of a page at @p scale (MuPDF rounding for a page at 0,0).
    static QSize pageDeviceSize(const QSizeF& pageSizePt, qreal scale);
    /// Tile rect (page device pixels), clipped to the page.
    static QRect tileDeviceRect(int tx, int ty, const QSize& pageDevice);
    /// Tile columns/rows covering @p visible: QRect(txMin, tyMin, cols, rows).
    static QRect tileRangeFor(const QRectF& visible, const QSize& pageDevice);
    static qreal baseScaleFor(const QSizeF& pageSizePt);
    /// A missing visible base renders before its page's exact tiles when the
    /// page is shown at >= this x the base's scale (see kPrioBaseVisibleFirst).
    static constexpr qreal kBaseFirstRatio = 2.0;

    // ----- Planning (GUI thread) -----
    /**
     * @brief Everything available to draw one page, and queue what is missing.
     * @param requester Identifies the viewport (for generations and budgets).
     * @param scale Device pixels per PDF point the page is shown at.
     * @param visibleDeviceRect Visible part of the page, in page device pixels at @p scale.
     * @param pageDistance Distance of this page from the viewport's current page
     *        (0 = visible/centre); orders requests across pages.
     * @param drawDpr devicePixelRatio to stamp on newly rendered exact tiles
     *        (the viewport's zoom x screen DPR), see PdfTileJob::drawDpr.
     */
    DrawPlan planPage(quintptr requester, const PdfPageRef& page, qreal scale, quint8 style,
                      const QRectF& visibleDeviceRect, RequestPolicy policy, int pageDistance = 0,
                      qreal drawDpr = 1.0);

    /// Like instance(), but never creates the cache (safe during shutdown).
    static PdfTileCache* existingInstance();

    /**
     * @brief Queue the base image of a neighbouring page (Q1.4 residency).
     * @param alongside Bytes of other neighbours' images that must fit too. Who
     *        asks again in every frame needs this: images that push each other
     *        out would be rendered over and over.
     * @return Its bytes, or 0 if there is no room for it.
     */
    qint64 requestBase(quintptr requester, const PdfPageRef& page, quint8 style, int pageDistance,
                       qint64 alongside = 0);

    // ----- For a canvas that keeps copies of the images (GPU textures) -----
    /**
     * @brief Append the resident images that a pan may show next.
     *
     * The exact tiles around the visible part of a page shown as in planPage(),
     * those towards @p heading first. Queues nothing, keeps them warm.
     */
    void residentAround(const PdfPageRef& page, qreal scale, quint8 style,
                        const QRectF& visibleDeviceRect, const QPointF& heading,
                        QVector<QPixmap>& out);
    /// The page's base image if it is resident, else null. Keeps it warm.
    QPixmap residentBase(const PdfPageRef& page, quint8 style);
    /// Whether an image it handed out is still resident, by QPixmap::cacheKey():
    /// a copy should go when the image does. Changes only with removals().
    bool holds(qint64 imageKey) const { return m_store.holds(imageKey); }
    quint64 removals() const { return m_store.removals(); }

    /// Report a viewport's size in device pixels (drives the detail budget).
    /// @p shown: right now, and not in a tab behind others
    void setViewportSize(quintptr requester, const QSize& devicePixels, bool shown = true);
    void removeViewport(quintptr requester);

    /// Zoom settled / style changed: drop this viewport's queued requests and
    /// abort its in-flight renders. Resident tiles stay (as placeholders).
    void bumpGeneration(quintptr requester);

    /// The PDF file changed or was relinked: forget everything about it.
    void dropPdf(const QString& pdfPath);

    /// Free memory (app backgrounded, low memory): drops all non-pinned images.
    void trim();

    /**
     * @brief Open @p pdfPath on every worker thread ahead of the first tile.
     *
     * A worker opens its own copy of a PDF the first time it renders from it.
     * For a large file that cold open dominates the first tile (R2 Task 4.9:
     * ~120 ms of 152 ms for a 163 MB / 3651-page PDF on a Celeron N4000).
     * Document calls this when it opens a PDF, so the workers open theirs
     * while the GUI thread is still setting up the notebook.
     */
    void warmUp(const QString& pdfPath);

    /// Pages per page-size job: one lookup covers its neighbours too. Cheap on
    /// a worker once its page map is built (a few microseconds per page).
    static constexpr int kPageInfoBlock = 256;

    enum class PageSize {
        Pending,      ///< Being read; tilesReady(pdfPath, page) announces it
        Known,        ///< *sizePt holds it
        Unavailable,  ///< Out of range, or the file cannot be opened
    };

    /**
     * @brief Size in points of page @p pdfPage of @p pdfPath, read by a tile worker.
     *
     * The first lookup of a PDF builds MuPDF's page map, walking every page
     * object (R1: 140 ms for 5,000 pages on a Celeron N4000). The workers build
     * theirs anyway to render tiles, so the size comes from them and the GUI
     * thread never pays for it. Pending queues the page's block (if not queued
     * already) and announces the result with tilesReady() for each of its pages.
     */
    PageSize pageSizePt(const QString& pdfPath, int pdfPage, QSizeF* sizePt);

    Stats stats() const;

signals:
    /// A tile or base image of this PDF page arrived (GUI thread).
    void tilesReady(const QString& pdfPath, int pdfPage);

private:
    void enqueue(quintptr requester, const PdfTileKey& key, qreal scale, const QRect& deviceRect,
                 int priority, qreal drawDpr = 1.0, bool prefetch = false);
    void onRendered(PdfTileResult result);
    void updateBudgets();
    /// The exact tiles one step around those covering @p visible, row by row.
    static QVector<QPair<PdfTileKey, QRect>> ringAround(const PdfPageRef& page, qint64 scaleKey,
                                                        quint8 style, const QRect& visible);
    static bool baseIsFinal(const PdfPageRef& page, const QSize& pageDevice);

    PdfTileStore m_store;
    std::unique_ptr<PdfTileWorker> m_worker;
    struct Viewport {
        QSize size;
        bool shown = true;
    };
    QHash<quintptr, Viewport> m_viewports;
    QHash<QString, quint32> m_pdfEpochs;  ///< bumped by dropPdf(); stale results are discarded
    /// Page sizes read by the workers, per PDF path: block index -> sizes
    /// (an empty size marks an unreadable page), and the page count (-1 until
    /// a worker reported it; 0 when the file could not be opened).
    struct PageSizes {
        int pageCount = -1;
        QHash<int, QVector<QSizeF>> blocks;
    };
    QHash<QString, PageSizes> m_pageSizes;
    quint64 m_rendered = 0;
    double m_renderMsTotal = 0.0;
};
