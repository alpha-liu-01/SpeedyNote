// ============================================================================
// PdfTileCache - app-wide tiled PDF rendering cache (2.0 sub-phase R2)
// ============================================================================

#include "PdfTileCache.h"

#include "PdfTileWorker.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QLineF>
#include <QPointer>

#include <algorithm>
#include <cmath>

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
constexpr int kPrioExact = 0;                 // + distance from the view centre
constexpr int kPrioBaseVisible = 10'000'000;  // + page distance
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
    PageState& state = m_pages[PageId(path, page)];
    state.scaleKey = scaleKey;
    state.style = style;
    state.shownMs = now();
}

const QPixmap* PdfTileStore::find(const PdfTileKey& key, bool touch)
{
    auto it = m_entries.find(key);
    if (it == m_entries.end()) {
        return nullptr;
    }
    if (touch) {
        it->lastUsedMs = now();
        it->useTick = ++m_tick;
    }
    return &it->pixmap;
}

void PdfTileStore::insert(const PdfTileKey& key, const QPixmap& pixmap)
{
    if (m_entries.contains(key)) {
        remove(key);
    }
    Entry entry;
    entry.pixmap = pixmap;
    entry.bytes = qint64(pixmap.width()) * pixmap.height() * 4;
    entry.lastUsedMs = now();
    entry.useTick = ++m_tick;
    m_entries.insert(key, entry);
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

void PdfTileStore::remove(const PdfTileKey& key)
{
    auto it = m_entries.find(key);
    if (it == m_entries.end()) {
        return;
    }
    const int idx = key.isBase() ? 1 : 0;
    m_bytes[idx] -= it->bytes;
    --m_count[idx];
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
        // Parented to the application so the pixmaps die before QGuiApplication.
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
}

PdfTileCache::~PdfTileCache()
{
    m_worker.reset();  // stop and join the threads before the store goes away
}

void PdfTileCache::enqueue(quintptr requester, const PdfTileKey& key, qreal scale,
                           const QRect& deviceRect, int priority, qreal drawDpr)
{
    PdfTileJob job;
    job.key = key;
    job.scale = scale;
    job.deviceRect = deviceRect;
    job.requester = requester;
    job.pdfEpoch = m_pdfEpochs.value(key.path, 0);
    job.priority = priority;
    job.drawDpr = drawDpr;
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
            enqueue(requester, baseKey, baseScale,
                    QRect(QPoint(0, 0), pageDeviceSize(page.pageSizePt, baseScale)),
                    kPrioBaseVisible + pagePenalty);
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
    const QSize baseDevice = pageDeviceSize(page.pageSizePt, baseScaleFor(page.pageSizePt));
    const QRect visible = visibleDeviceRect.toAlignedRect().intersected(QRect(QPoint(0, 0), pageDevice));

    // ----- Base is the final image (Q1.3): page no larger than the base -----
    if (pageDevice.width() <= baseDevice.width() && pageDevice.height() <= baseDevice.height()) {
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
    if (policy == RequestPolicy::Full && range.isValid()) {
        const QRect cols(0, 0, (pageDevice.width() + kTileSize - 1) / kTileSize,
                         (pageDevice.height() + kTileSize - 1) / kTileSize);
        const QRect ring = range.adjusted(-1, -1, 1, 1).intersected(cols);
        for (int ty = ring.top(); ty <= ring.bottom(); ++ty) {
            for (int tx = ring.left(); tx <= ring.right(); ++tx) {
                if (range.contains(tx, ty)) {
                    continue;
                }
                PdfTileKey key;
                key.path = page.pdfPath;
                key.page = page.pdfPage;
                key.scaleKey = sk;
                key.tx = tx;
                key.ty = ty;
                key.style = style;
                if (!m_store.contains(key)) {
                    const QRect rect = tileDeviceRect(tx, ty, pageDevice);
                    const int distance = qRound(QLineF(QRectF(rect).center(), centre).length());
                    enqueue(requester, key, tileScale, rect, kPrioPrefetch + pagePenalty + distance,
                            drawDpr);
                    queuedAny = true;
                }
            }
        }
    }

    // ----- Placeholders: older scales/styles covering missing tiles -----
    if (missing) {
        struct Candidate {
            QRectF rect;
            QPixmap pixmap;
            double rank;  // ascending draw order: worse first, better on top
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
            if (const QPixmap* pm = m_store.find(key, true)) {
                const double closeness = -std::abs(std::log2(ks / tileScale));
                candidates.append({mapped, *pm, (key.style == style ? 1000.0 : 0.0) + closeness});
            }
        }
        std::sort(candidates.begin(), candidates.end(),
                  [](const Candidate& a, const Candidate& b) { return a.rank < b.rank; });
        plan.placeholders.reserve(candidates.size());
        for (const Candidate& c : candidates) {
            plan.placeholders.append({c.rect, c.pixmap});
        }
    }

    plan.complete = !missing;
    if (queuedAny) {
        m_worker->kick();
    }
    return plan;
}

void PdfTileCache::requestBase(quintptr requester, const PdfPageRef& page, quint8 style,
                               int pageDistance)
{
    if (!page.isValid()) {
        return;
    }
    PdfTileKey key;
    key.path = page.pdfPath;
    key.page = page.pdfPage;
    key.style = style;
    if (m_store.find(key, true)) {
        return;
    }
    const qreal baseScale = baseScaleFor(page.pageSizePt);
    enqueue(requester, key, baseScale, QRect(QPoint(0, 0), pageDeviceSize(page.pageSizePt, baseScale)),
            kPrioBaseNeighbour + std::abs(pageDistance) * kPagePenalty);
    m_worker->kick();
}

void PdfTileCache::setViewportSize(quintptr requester, const QSize& devicePixels)
{
    m_viewports.insert(requester, devicePixels);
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
    m_worker->scheduler().dropPdf(pdfPath);
    m_store.dropPdf(pdfPath);
    PdfTileWorker::forgetPdf(pdfPath);
}

void PdfTileCache::trim()
{
    m_store.trim();
}

void PdfTileCache::updateBudgets()
{
    qint64 largest = 0;
    for (const QSize& size : std::as_const(m_viewports)) {
        largest = std::max(largest, qint64(size.width()) * size.height() * 4);
    }
    qint64 detail = std::clamp(3 * largest, kMinDetailBudget, kMaxDetailBudget);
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
    if (result.aborted || result.image.isNull()) {
        return;
    }
    ++m_rendered;
    m_renderMsTotal += result.renderMs;
    m_store.insert(result.job.key, QPixmap::fromImage(std::move(result.image)));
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
