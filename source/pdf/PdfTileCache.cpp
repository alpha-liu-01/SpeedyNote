// ============================================================================
// PdfTileCache - app-wide tiled PDF rendering cache (2.0 sub-phase R2)
// ============================================================================

#include "PdfTileCache.h"

#include <QRegion>
#include <QtMath>

#include "PdfTileWorker.h"
#include "ThreadPdfProviders.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QLineF>
#include <QPointer>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace {

qint64 monotonicMs()
{
    static QElapsedTimer timer = [] {
        QElapsedTimer t;
        t.start();
        return t;
    }();
    return timer.elapsed();
}

// Request priorities: lower runs sooner. Categories are far apart so the
// distance term never moves a request into another category.
// A visible page's missing base goes before its exact tiles when the page is
// shown at >= kBaseFirstRatio x the base's scale: one render then shows the
// whole page (acceptance criterion 3, "never blank") where its tiles would
// fill it slowly (Phase 5 soak, N4000: longest blank 1.36 s -> 0.30 s).
// Closer to the base's scale the visible tiles cost about the same as the
// base and already finish the page, so they go first (base-first made
// opening a PDF ~65 ms slower to its final image).
constexpr int kPrioWarmUp = -1;                // open the PDF before anything else
constexpr int kPrioBaseVisibleFirst = 0;       // + page distance (< 5M for any visible page)
constexpr int kPrioExact = 5'000'000;          // + page distance + distance from the view centre
constexpr int kPrioBaseVisible = 10'000'000;   // + page distance
constexpr int kPrioBaseNeighbour = 20'000'000;
constexpr int kPrioPrefetch = 30'000'000;
constexpr int kPagePenalty = 100'000;         // per page away from the current one

constexpr qint64 kMinDetailBudget = 32LL << 20;
constexpr qint64 kMaxDetailBudget = 256LL << 20;
// Base images: ~3.3 MB each (Letter at 1024 px long side); visible pages ±2
// (±4 in two-column) is ~6-12 pages.
constexpr qint64 kBaseBudget = 48LL << 20;

bool lowMemoryPlatform()
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || (QT_POINTER_SIZE == 4)
    return true;
#else
    return false;
#endif
}

} // namespace

// ============================================================================
// PdfTileStore
// ============================================================================

PdfTileStore::PdfTileStore()
    : m_clock(&monotonicMs)
{
}

void PdfTileStore::setBudgets(qint64 detailBytes, qint64 baseBytes)
{
    m_budget[0] = detailBytes;
    m_budget[1] = baseBytes;
    evictFor(false);
    evictFor(true);
}

void PdfTileStore::markPageCurrent(const QString& path, int page, qint64 scaleKey, quint8 style)
{
    const qint64 nowMs = now();
    // Bound the map: a page not shown for kRecentPageMs ranks exactly like an
    // absent one (evictionClass), so old entries can go.
    if (m_pages.size() > 512) {
        for (auto it = m_pages.begin(); it != m_pages.end();) {
            it = nowMs - it->shownMs > kRecentPageMs ? m_pages.erase(it) : std::next(it);
        }
    }
    PageState& state = m_pages[PageId(path, page)];
    state.scaleKey = scaleKey;
    state.style = style;
    state.shownMs = nowMs;
}

const QPixmap* PdfTileStore::find(const PdfTileKey& key, bool touch, bool pin)
{
    auto it = m_entries.find(key);
    if (it == m_entries.end()) {
        return nullptr;
    }
    if (touch) {
        if (pin) {
            it->lastUsedMs = now();
        }
        it->useTick = ++m_tick;
    }
    return &it->pixmap;
}

void PdfTileStore::insert(const PdfTileKey& key, const QPixmap& pixmap, bool pin)
{
    if (m_entries.contains(key)) {
        remove(key);
    }
    Entry entry;
    entry.pixmap = pixmap;
    entry.bytes = qint64(pixmap.width()) * pixmap.height() * 4;
    entry.lastUsedMs = pin ? now() : now() - kPinMs;
    entry.useTick = ++m_tick;
    m_entries.insert(key, entry);
    m_images.insert(pixmap.cacheKey());
    m_byPage[PageId(key.path, key.page)].append(key);

    const int idx = key.isBase() ? 1 : 0;
    m_bytes[idx] += entry.bytes;
    ++m_count[idx];
    evictFor(key.isBase());
}

QVector<PdfTileKey> PdfTileStore::keysForPage(const QString& path, int page) const
{
    return m_byPage.value(PageId(path, page));
}

int PdfTileStore::evictionClass(const PdfTileKey& key, qint64 nowMs) const
{
    auto it = m_pages.constFind(PageId(key.path, key.page));
    if (it == m_pages.constEnd() || nowMs - it->shownMs > kRecentPageMs) {
        return 1;  // page not shown recently
    }
    if (key.style != it->style) {
        return 0;  // wrong style: only ever a placeholder
    }
    if (!key.isBase() && key.scaleKey != it->scaleKey) {
        return 1;  // stale scale: only ever a placeholder
    }
    return 2;
}

void PdfTileStore::evictFor(bool base)
{
    const int idx = base ? 1 : 0;
    const qint64 nowMs = now();
    while (m_bytes[idx] > m_budget[idx]) {
        const PdfTileKey* victim = nullptr;
        int victimClass = 0;
        quint64 victimTick = 0;
        for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
            if (it.key().isBase() != base || nowMs - it->lastUsedMs < kPinMs) {
                continue;  // other store, or pinned (on screen)
            }
            const int cls = evictionClass(it.key(), nowMs);
            if (!victim || cls < victimClass || (cls == victimClass && it->useTick < victimTick)) {
                victim = &it.key();
                victimClass = cls;
                victimTick = it->useTick;
            }
        }
        if (!victim) {
            break;  // everything left is pinned: overshoot rather than evict what is shown
        }
        remove(PdfTileKey(*victim));
    }
}

qint64 PdfTileStore::pinnedBytes(bool base) const
{
    const qint64 nowMs = now();
    qint64 total = 0;
    for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
        if (it.key().isBase() == base && nowMs - it->lastUsedMs < kPinMs) {
            total += it->bytes;
        }
    }
    return total;
}

void PdfTileStore::remove(const PdfTileKey& key)
{
    auto it = m_entries.find(key);
    if (it == m_entries.end()) {
        return;
    }
    const int idx = key.isBase() ? 1 : 0;
    m_bytes[idx] -= it->bytes;
    --m_count[idx];
    m_images.remove(it->pixmap.cacheKey());
    ++m_removals;
    m_entries.erase(it);

    const PageId page(key.path, key.page);
    auto pit = m_byPage.find(page);
    if (pit != m_byPage.end()) {
        pit->removeOne(key);
        if (pit->isEmpty()) {
            m_byPage.erase(pit);
        }
    }
}

void PdfTileStore::dropPdf(const QString& path)
{
    QVector<PdfTileKey> doomed;
    for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
        if (it.key().path == path) {
            doomed.append(it.key());
        }
    }
    for (const PdfTileKey& key : doomed) {
        remove(key);
    }
    for (auto it = m_pages.begin(); it != m_pages.end();) {
        it = it.key().first == path ? m_pages.erase(it) : std::next(it);
    }
}

void PdfTileStore::trim()
{
    const qint64 nowMs = now();
    QVector<PdfTileKey> doomed;
    for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
        if (nowMs - it->lastUsedMs >= kPinMs) {
            doomed.append(it.key());
        }
    }
    for (const PdfTileKey& key : doomed) {
        remove(key);
    }
}

void PdfTileStore::clear()
{
    m_removals += quint64(m_entries.size());
    m_images.clear();
    m_entries.clear();
    m_byPage.clear();
    m_pages.clear();
    m_bytes[0] = m_bytes[1] = 0;
    m_count[0] = m_count[1] = 0;
}

// ============================================================================
// PdfTileCache: geometry
// ============================================================================

qint64 PdfTileCache::scaleKeyFor(qreal scale)
{
    // 2^20 steps per unit: the rendered scale differs from the requested one
    // by < 1e-6 relative, i.e. < 0.01 px even on a 10000 px page -- tiles stay
    // aligned with ink drawn at the exact scale.
    return qRound64(scale * 1048576.0);
}

qreal PdfTileCache::scaleForKey(qint64 key)
{
    return static_cast<qreal>(key) / 1048576.0;
}

QSize PdfTileCache::pageDeviceSize(const QSizeF& pageSizePt, qreal scale)
{
    if (pageSizePt.isEmpty() || scale <= 0.0) {
        return QSize();
    }
    // Float math as MuPDF does it (fz_transform_rect + fz_round_rect) for a
    // page whose bounds start at 0,0.
    const float s = static_cast<float>(scale);
    const float w = static_cast<float>(pageSizePt.width()) * s;
    const float h = static_cast<float>(pageSizePt.height()) * s;
    return QSize(static_cast<int>(std::ceil(w - 0.001f)), static_cast<int>(std::ceil(h - 0.001f)));
}

QRect PdfTileCache::tileDeviceRect(int tx, int ty, const QSize& pageDevice)
{
    return QRect(tx * kTileSize, ty * kTileSize, kTileSize, kTileSize)
        .intersected(QRect(QPoint(0, 0), pageDevice));
}

QRect PdfTileCache::tileRangeFor(const QRectF& visible, const QSize& pageDevice)
{
    const QRect v = visible.toAlignedRect().intersected(QRect(QPoint(0, 0), pageDevice));
    if (v.isEmpty()) {
        return QRect();
    }
    const int tx0 = v.left() / kTileSize;
    const int ty0 = v.top() / kTileSize;
    const int tx1 = v.right() / kTileSize;
    const int ty1 = v.bottom() / kTileSize;
    return QRect(tx0, ty0, tx1 - tx0 + 1, ty1 - ty0 + 1);
}

qreal PdfTileCache::baseScaleFor(const QSizeF& pageSizePt)
{
    const qreal longSide = std::max(pageSizePt.width(), pageSizePt.height());
    return longSide > 0 ? kBaseLongSide / longSide : 0.0;
}

// ============================================================================
// PdfTileCache
// ============================================================================

namespace {
QPointer<PdfTileCache>& instancePointer()
{
    static QPointer<PdfTileCache> s_instance;
    return s_instance;
}
} // namespace

PdfTileCache& PdfTileCache::instance()
{
    QPointer<PdfTileCache>& s_instance = instancePointer();
    if (!s_instance) {
        // main() deletes it right after the event loop, while the GUI platform
        // still exists (stops the workers, frees the pixmaps). The application
        // parent is only a fallback for paths that skip that (tests, early exits).
        s_instance = new PdfTileCache(QCoreApplication::instance());
    }
    return *s_instance;
}

PdfTileCache* PdfTileCache::existingInstance()
{
    return instancePointer().data();
}

PdfTileCache::PdfTileCache(QObject* parent)
    : QObject(parent)
{
    m_worker = std::make_unique<PdfTileWorker>([this](PdfTileResult result) {
        // Worker thread -> GUI thread. Queued functors addressed to a
        // destroyed context object are discarded by Qt.
        QMetaObject::invokeMethod(this, [this, result = std::move(result)]() mutable {
            onRendered(std::move(result));
        }, Qt::QueuedConnection);
    });
    updateBudgets();

#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    // Task 4.5: a backgrounded mobile app should hold as little memory as
    // possible (Android kills large background processes first). Everything
    // is dropped, including what was on screen; it re-renders on resume.
    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
                    if (state == Qt::ApplicationSuspended || state == Qt::ApplicationHidden) {
                        m_store.clear();
                    }
                });
    }
#endif
}

PdfTileCache::~PdfTileCache()
{
    m_worker.reset();  // stop and join the threads before the store goes away
}

void PdfTileCache::enqueue(quintptr requester, const PdfTileKey& key, qreal scale,
                           const QRect& deviceRect, int priority, qreal drawDpr, bool prefetch)
{
    PdfTileJob job;
    job.key = key;
    job.scale = scale;
    job.deviceRect = deviceRect;
    job.requester = requester;
    job.pdfEpoch = m_pdfEpochs.value(key.path, 0);
    job.priority = priority;
    job.drawDpr = drawDpr;
    job.prefetch = prefetch;
    m_worker->scheduler().enqueue(job);
}

PdfTileCache::DrawPlan PdfTileCache::planPage(quintptr requester, const PdfPageRef& page,
                                              qreal scale, quint8 style,
                                              const QRectF& visibleDeviceRect,
                                              RequestPolicy policy, int pageDistance,
                                              qreal drawDpr)
{
    DrawPlan plan;
    if (!page.isValid() || scale <= 0.0) {
        return plan;
    }

    const qint64 sk = scaleKeyFor(scale);
    const qreal tileScale = scaleForKey(sk);
    m_store.markPageCurrent(page.pdfPath, page.pdfPage, sk, style);
    const int pagePenalty = std::abs(pageDistance) * kPagePenalty;
    bool queuedAny = false;

    // ----- Base image -----
    PdfTileKey baseKey;
    baseKey.path = page.pdfPath;
    baseKey.page = page.pdfPage;
    baseKey.style = style;
    if (const QPixmap* pm = m_store.find(baseKey, true)) {
        plan.base = *pm;
    } else {
        if (policy != RequestPolicy::None) {
            const qreal baseScale = baseScaleFor(page.pageSizePt);
            const int prio = tileScale >= PdfTileCache::kBaseFirstRatio * baseScale ? kPrioBaseVisibleFirst
                                                                      : kPrioBaseVisible;
            enqueue(requester, baseKey, baseScale,
                    QRect(QPoint(0, 0), pageDeviceSize(page.pageSizePt, baseScale)),
                    prio + pagePenalty);
            queuedAny = true;
        }
        // Another style's base is better than nothing.
        for (const PdfTileKey& key : m_store.keysForPage(page.pdfPath, page.pdfPage)) {
            if (key.isBase()) {
                if (const QPixmap* pm = m_store.find(key, true)) {
                    plan.base = *pm;
                    plan.baseIsPlaceholder = true;
                    break;
                }
            }
        }
    }

    const QSize pageDevice = pageDeviceSize(page.pageSizePt, tileScale);
    const QRect visible = visibleDeviceRect.toAlignedRect().intersected(QRect(QPoint(0, 0), pageDevice));

    // ----- Base is the final image (Q1.3): page no larger than the base -----
    if (baseIsFinal(page, pageDevice)) {
        plan.baseIsFinal = true;
        plan.complete = !plan.base.isNull() && !plan.baseIsPlaceholder;
        if (queuedAny) {
            m_worker->kick();
        }
        return plan;
    }

    // ----- Exact tiles -----
    const QRect range = tileRangeFor(visible, pageDevice);
    const QPointF centre = QRectF(visible).center();
    bool missing = false;
    for (int ty = range.top(); range.isValid() && ty <= range.bottom(); ++ty) {
        for (int tx = range.left(); tx <= range.right(); ++tx) {
            PdfTileKey key;
            key.path = page.pdfPath;
            key.page = page.pdfPage;
            key.scaleKey = sk;
            key.tx = tx;
            key.ty = ty;
            key.style = style;
            const QRect rect = tileDeviceRect(tx, ty, pageDevice);
            if (const QPixmap* pm = m_store.find(key, true)) {
                plan.exact.append({rect, *pm});
                continue;
            }
            missing = true;
            plan.missing.append(rect);
            if (policy == RequestPolicy::Full) {
                const int distance = qRound(QLineF(QRectF(rect).center(), centre).length());
                enqueue(requester, key, tileScale, rect, kPrioExact + pagePenalty + distance, drawDpr);
                queuedAny = true;
            }
        }
    }

    // ----- Prefetch ring (Q3.3): one tile around the visible range -----
    // Only when the budget has room for it next to everything pinned (on
    // screen) and the visible tiles still to arrive. Otherwise the ring
    // would evict, or be evicted, before use and be rendered again and again.
    if (policy == RequestPolicy::Full && range.isValid()) {
        QVector<QPair<PdfTileKey, QRect>> wanted = ringAround(page, sk, style, visible);
        wanted.erase(std::remove_if(wanted.begin(), wanted.end(),
                                    [this](const auto& w) { return m_store.contains(w.first); }),
                     wanted.end());
        qint64 ringBytes = 0;
        for (const auto& w : std::as_const(wanted)) {
            ringBytes += qint64(w.second.width()) * w.second.height() * 4;
        }
        qint64 incoming = 0;
        for (const QRect& cell : plan.missing) {
            incoming += qint64(cell.width()) * cell.height() * 4;
        }
        if (!wanted.isEmpty()
            && m_store.pinnedBytes(false) + incoming + ringBytes <= m_store.detailBudget()) {
            for (const auto& w : wanted) {
                const int distance = qRound(QLineF(QRectF(w.second).center(), centre).length());
                enqueue(requester, w.first, tileScale, w.second,
                        kPrioPrefetch + pagePenalty + distance, drawDpr, true);
                queuedAny = true;
            }
        }
    }

    // ----- Placeholders: older scales/styles covering missing tiles -----
    // Only placeholders that will actually be drawn are returned and touched:
    // a touch pins a tile for kPinMs, and touching every stale tile of the
    // page on every frame kept a zoomed-around page's whole history pinned
    // (2x over budget in the soak test). Best candidates first; a worse one
    // is kept only if it still covers part of a missing cell that better ones
    // leave uncovered.
    if (missing) {
        struct Candidate {
            PdfTileKey key;
            QRectF rect;
            QPixmap pixmap;
            double rank;  // higher is better
        };
        QVector<Candidate> candidates;
        const QRectF visibleF(visible);
        for (const PdfTileKey& key : m_store.keysForPage(page.pdfPath, page.pdfPage)) {
            if (key.isBase() || (key.scaleKey == sk && key.style == style)) {
                continue;
            }
            const qreal ks = scaleForKey(key.scaleKey);
            const QRect r = tileDeviceRect(key.tx, key.ty, pageDeviceSize(page.pageSizePt, ks));
            const qreal f = tileScale / ks;
            const QRectF mapped(r.x() * f, r.y() * f, r.width() * f, r.height() * f);
            if (!mapped.intersects(visibleF)) {
                continue;
            }
            if (const QPixmap* pm = m_store.find(key, false)) {
                const double closeness = -std::abs(std::log2(ks / tileScale));
                candidates.append({key, mapped, *pm, (key.style == style ? 1000.0 : 0.0) + closeness});
            }
        }
        std::sort(candidates.begin(), candidates.end(),
                  [](const Candidate& a, const Candidate& b) { return a.rank > b.rank; });

        QRegion uncovered;
        for (const QRect& cell : plan.missing) {
            uncovered += cell.intersected(visible);
        }
        QVector<const Candidate*> kept;
        for (const Candidate& c : candidates) {
            if (uncovered.isEmpty()) {
                break;
            }
            if (!uncovered.intersects(c.rect.toAlignedRect())) {
                continue;
            }
            kept.append(&c);
            // Pixels whose centres it covers, i.e. what an unsmoothed draw
            // fills. Neighbouring tiles of one scale round to the same edge,
            // so no sliver is left for a worse placeholder to fill.
            const QRect drawn(QPoint(qRound(c.rect.left()), qRound(c.rect.top())),
                              QPoint(qRound(c.rect.right()) - 1, qRound(c.rect.bottom()) - 1));
            if (drawn.isValid()) {
                uncovered -= drawn;
            }
        }
        // Draw order: worse first, better on top.
        plan.placeholders.reserve(kept.size());
        for (auto it = kept.crbegin(); it != kept.crend(); ++it) {
            m_store.find((*it)->key, true);
            plan.placeholders.append({(*it)->rect, (*it)->pixmap});
        }
    }

    plan.complete = !missing;
    if (queuedAny) {
        m_worker->kick();
    }
    return plan;
}

bool PdfTileCache::baseIsFinal(const PdfPageRef& page, const QSize& pageDevice)
{
    const QSize base = pageDeviceSize(page.pageSizePt, baseScaleFor(page.pageSizePt));
    return pageDevice.width() <= base.width() && pageDevice.height() <= base.height();
}

QVector<QPair<PdfTileKey, QRect>> PdfTileCache::ringAround(const PdfPageRef& page, qint64 scaleKey,
                                                           quint8 style, const QRect& visible)
{
    const QSize pageDevice = pageDeviceSize(page.pageSizePt, scaleForKey(scaleKey));
    const QRect range = tileRangeFor(visible, pageDevice);
    QVector<QPair<PdfTileKey, QRect>> tiles;
    if (!range.isValid()) {
        return tiles;
    }
    const QRect all(0, 0, (pageDevice.width() + kTileSize - 1) / kTileSize,
                    (pageDevice.height() + kTileSize - 1) / kTileSize);
    const QRect ring = range.adjusted(-1, -1, 1, 1).intersected(all);
    for (int ty = ring.top(); ty <= ring.bottom(); ++ty) {
        for (int tx = ring.left(); tx <= ring.right(); ++tx) {
            if (range.contains(tx, ty)) {
                continue;
            }
            PdfTileKey key;
            key.path = page.pdfPath;
            key.page = page.pdfPage;
            key.scaleKey = scaleKey;
            key.tx = tx;
            key.ty = ty;
            key.style = style;
            tiles.append({key, tileDeviceRect(tx, ty, pageDevice)});
        }
    }
    return tiles;
}

void PdfTileCache::residentAround(const PdfPageRef& page, qreal scale, quint8 style,
                                  const QRectF& visibleDeviceRect, const QPointF& heading,
                                  QVector<QPixmap>& out)
{
    if (!page.isValid() || scale <= 0.0) {
        return;
    }
    const qint64 sk = scaleKeyFor(scale);
    if (baseIsFinal(page, pageDeviceSize(page.pageSizePt, scaleForKey(sk)))) {
        return;  // shown without exact tiles
    }
    std::vector<std::pair<qreal, QPixmap>> found;
    for (const auto& [key, rect] : ringAround(page, sk, style, visibleDeviceRect.toAlignedRect())) {
        if (const QPixmap* pm = m_store.find(key, true, false)) {
            found.emplace_back(-QPointF::dotProduct(QRectF(rect).center(), heading), *pm);
        }
    }
    std::stable_sort(found.begin(), found.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& tile : found) {
        out.append(tile.second);
    }
}

QPixmap PdfTileCache::residentBase(const PdfPageRef& page, quint8 style)
{
    PdfTileKey key;
    key.path = page.pdfPath;
    key.page = page.pdfPage;
    key.style = style;
    const QPixmap* pm = m_store.find(key, true, false);
    return pm ? *pm : QPixmap();
}

qint64 PdfTileCache::requestBase(quintptr requester, const PdfPageRef& page, quint8 style,
                                 int pageDistance, qint64 alongside)
{
    if (!page.isValid()) {
        return 0;
    }
    PdfTileKey key;
    key.path = page.pdfPath;
    key.page = page.pdfPage;
    key.style = style;
    const qreal baseScale = baseScaleFor(page.pageSizePt);
    const QSize size = pageDeviceSize(page.pageSizePt, baseScale);
    const qint64 bytes = qint64(size.width()) * size.height() * 4;
    if (m_store.find(key, true, false)) {  // keep warm, but it is not on screen
        return bytes;
    }
    // Only with room beside the on-screen bases (many pages are visible when
    // zoomed far out): otherwise it would be evicted on arrival and asked for
    // again on the next paint.
    if (m_store.pinnedBytes(true) + alongside + bytes > m_store.baseBudget()) {
        return 0;
    }
    // Arrives unpinned (prefetch): it is not on screen.
    enqueue(requester, key, baseScale, QRect(QPoint(0, 0), size),
            kPrioBaseNeighbour + std::abs(pageDistance) * kPagePenalty, 1.0, true);
    m_worker->kick();
    return bytes;
}

void PdfTileCache::setViewportSize(quintptr requester, const QSize& devicePixels, bool shown)
{
    m_viewports.insert(requester, {devicePixels, shown});
    updateBudgets();
}

void PdfTileCache::removeViewport(quintptr requester)
{
    m_viewports.remove(requester);
    m_worker->scheduler().bumpGeneration(requester);
    updateBudgets();
}

void PdfTileCache::bumpGeneration(quintptr requester)
{
    m_worker->scheduler().bumpGeneration(requester);
}

void PdfTileCache::dropPdf(const QString& pdfPath)
{
    ++m_pdfEpochs[pdfPath];
    m_pageSizes.remove(pdfPath);
    m_worker->scheduler().dropPdf(pdfPath);
    m_store.dropPdf(pdfPath);
    PdfTileWorker::forgetPdf(pdfPath);
    ThreadPdfProviders::closePdfFiles(pdfPath);
}

void PdfTileCache::trim()
{
    m_store.trim();
}

void PdfTileCache::warmUp(const QString& pdfPath)
{
    if (pdfPath.isEmpty()) {
        return;
    }
    // One job per worker thread: providers are per thread. Distinct negative
    // page numbers mark warm-up jobs (see PdfTileWorker::render) and keep
    // de-duplication and page affinity from folding them into one.
    for (int i = 0; i < m_worker->maxThreads(); ++i) {
        PdfTileKey key;
        key.path = pdfPath;
        key.page = -2 - i;
        enqueue(0, key, 0.0, QRect(), kPrioWarmUp);
    }
    m_worker->kick();
}

PdfTileCache::PageSize PdfTileCache::pageSizePt(const QString& pdfPath, int pdfPage,
                                                QSizeF* sizePt)
{
    if (pdfPath.isEmpty() || pdfPage < 0) {
        return PageSize::Unavailable;
    }
    const int block = pdfPage / kPageInfoBlock;
    auto it = m_pageSizes.constFind(pdfPath);
    if (it != m_pageSizes.constEnd()) {
        if (it->pageCount >= 0 && pdfPage >= it->pageCount) {
            return PageSize::Unavailable;  // out of range, or unopenable (count 0)
        }
        auto b = it->blocks.constFind(block);
        if (b != it->blocks.constEnd()) {
            const int offset = pdfPage - block * kPageInfoBlock;
            if (offset < b->size() && !b->at(offset).isEmpty()) {
                *sizePt = b->at(offset);
                return PageSize::Known;
            }
            return PageSize::Unavailable;
        }
    }

    // Queue the block (or refresh its request, which keeps it from going
    // stale). Requester 0 like warmUp(): no viewport's generation cancels it.
    PdfTileKey key;
    key.path = pdfPath;
    key.page = block * kPageInfoBlock;
    key.tx = PdfTileKey::kPageInfoTx;
    key.ty = PdfTileKey::kPageInfoTx;
    enqueue(0, key, 0.0, QRect(), kPrioWarmUp);
    m_worker->kick();
    return PageSize::Pending;
}

void PdfTileCache::updateBudgets()
{
    // Two panes are as much as one view of both
    qint64 largest = 0, seen = 0;
    for (const Viewport& view : std::as_const(m_viewports)) {
        const qint64 bytes = qint64(view.size.width()) * view.size.height() * 4;
        largest = std::max(largest, bytes);
        seen += view.shown ? bytes : 0;
    }
    qint64 detail = std::clamp(3 * std::max(largest, seen), kMinDetailBudget, kMaxDetailBudget);
    qint64 base = kBaseBudget;
    if (lowMemoryPlatform()) {
        detail /= 2;
        base /= 2;
    }
    m_store.setBudgets(detail, base);
}

void PdfTileCache::onRendered(PdfTileResult result)
{
    if (result.job.pdfEpoch != m_pdfEpochs.value(result.job.key.path, 0)) {
        return;  // the PDF was dropped/relinked while this rendered
    }
    if (result.job.key.isPageInfo()) {
        if (result.aborted) {
            return;  // still pending: the next lookup queues it again
        }
        const QString& path = result.job.key.path;
        const int first = result.job.key.page;
        PageSizes& sizes = m_pageSizes[path];
        sizes.pageCount = result.pageCount;
        if (first < result.pageCount) {
            sizes.blocks.insert(first / kPageInfoBlock, result.pageSizes);
        }
        // Viewports waiting on any page of the block re-plan it, including
        // pages that turned out unavailable (they stop waiting)
        for (int page = first; page < first + kPageInfoBlock; ++page) {
            emit tilesReady(path, page);
        }
        return;
    }
    if (result.aborted) {
        // Another viewport may still want this tile: its request was a no-op
        // while the job was in flight. Let viewports showing the page re-plan
        // (the job is already finished, so a re-request queues it afresh).
        emit tilesReady(result.job.key.path, result.job.key.page);
        return;
    }
    if (result.image.isNull()) {
        return;
    }
    ++m_rendered;
    m_renderMsTotal += result.renderMs;
    m_store.insert(result.job.key, QPixmap::fromImage(std::move(result.image)),
                   !result.job.prefetch);
    emit tilesReady(result.job.key.path, result.job.key.page);
}

PdfTileCache::Stats PdfTileCache::stats() const
{
    Stats s;
    s.detailTiles = m_store.count(false);
    s.detailBytes = m_store.bytes(false);
    s.detailBudget = m_store.detailBudget();
    s.baseImages = m_store.count(true);
    s.baseBytes = m_store.bytes(true);
    s.baseBudget = m_store.baseBudget();
    s.queued = m_worker->scheduler().queued();
    s.inFlight = m_worker->scheduler().inFlight();
    s.rendered = m_rendered;
    s.staleDrops = m_worker->scheduler().staleDrops();
    s.aborts = m_worker->scheduler().aborts();
    s.meanRenderMs = m_rendered ? m_renderMsTotal / m_rendered : 0.0;
    s.guiThreadRenders = PdfTileWorker::guiThreadRenders();
    s.workerThreads = m_worker->maxThreads();
    return s;
}
