// ============================================================================
// PdfTileWorker - background rendering for PdfTileCache (2.0 sub-phase R2)
// ============================================================================

#include "PdfTileWorker.h"

#include "PdfProvider.h"
#include "../core/DarkModeUtils.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QSet>
#include <QMutexLocker>
#include <QPair>
#include <QThread>

#include <algorithm>
#include <cstdio>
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

std::atomic<int> s_guiThreadRenders{0};
/// The GUI thread, captured when the worker is created (on that thread), so
/// render() never reads QCoreApplication::instance() while it may be dying.
std::atomic<QThread*> s_guiThread{nullptr};

// ---------------------------------------------------------------------------
// Per-thread providers. MuPDF contexts are not thread-safe, so every pool
// thread opens its own provider per PDF (cheap: MuPDF opens lazily). The epoch
// makes a relinked/replaced file reopen instead of serving stale content.
//
// Every set is registered so closePdfFiles() can release a PDF's file
// handles as soon as nobody uses it (Windows cannot delete, move or overwrite
// an open file). A thread owns its set while busy (rendering); otherwise the
// closer may drop entries under s_threadsMutex. Destroying a provider from
// another thread is fine: a MuPDF context only must not be used concurrently.
// ---------------------------------------------------------------------------
struct ThreadProviders;
QMutex s_threadsMutex;
std::vector<ThreadProviders*> s_threads;  // guarded by s_threadsMutex

struct ThreadProviders {
    struct Item {
        QString path;
        quint32 epoch = 0;
        std::unique_ptr<PdfProvider> provider;
    };
    static constexpr size_t kMaxOpen = 3;
    std::vector<Item> items;  // most recently used first
    bool busy = false;              ///< guarded by s_threadsMutex
    QSet<QString> pendingClose;     ///< guarded by s_threadsMutex

    ThreadProviders()
    {
        QMutexLocker locker(&s_threadsMutex);
        s_threads.push_back(this);
    }
    ~ThreadProviders()
    {
        // Unregister first; the items are then destroyed on this thread.
        QMutexLocker locker(&s_threadsMutex);
        s_threads.erase(std::remove(s_threads.begin(), s_threads.end(), this), s_threads.end());
    }

    /// s_threadsMutex held.
    void closeLocked(const QString& path)
    {
        items.erase(std::remove_if(items.begin(), items.end(),
                                   [&path](const Item& item) { return item.path == path; }),
                    items.end());
    }
    /// s_threadsMutex held.
    void applyPendingLocked()
    {
        for (const QString& path : std::as_const(pendingClose)) {
            closeLocked(path);
        }
        pendingClose.clear();
    }

    /// Start using the set (renders on this thread). Pair with release().
    void acquire()
    {
        QMutexLocker locker(&s_threadsMutex);
        busy = true;
        applyPendingLocked();
    }
    void release()
    {
        QMutexLocker locker(&s_threadsMutex);
        busy = false;
        applyPendingLocked();
    }

    /// Only between acquire() and release().
    PdfProvider* get(const QString& path, quint32 epoch)
    {
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].path == path) {
                if (items[i].epoch != epoch) {
                    items.erase(items.begin() + static_cast<std::ptrdiff_t>(i));
                    break;
                }
                if (i != 0) {
                    std::rotate(items.begin(), items.begin() + static_cast<std::ptrdiff_t>(i),
                                items.begin() + static_cast<std::ptrdiff_t>(i) + 1);
                }
                return items.front().provider.get();
            }
        }
        Item item;
        item.path = path;
        item.epoch = epoch;
        item.provider = PdfProvider::create(path);
        items.insert(items.begin(), std::move(item));
        while (items.size() > kMaxOpen) {
            items.pop_back();
        }
        return items.front().provider.get();
    }
};

thread_local ThreadProviders t_providers;

/// Holds this thread's provider set for the duration of one render.
struct ProvidersInUse {
    ProvidersInUse() { t_providers.acquire(); }
    ~ProvidersInUse() { t_providers.release(); }
    ProvidersInUse(const ProvidersInUse&) = delete;
    ProvidersInUse& operator=(const ProvidersInUse&) = delete;
};

// ---------------------------------------------------------------------------
// Image regions (dark mode masking), once per PDF page, shared by threads.
// ---------------------------------------------------------------------------
QMutex s_regionsMutex;
QHash<QPair<QString, int>, QVector<QRectF>> s_regions;
constexpr int kMaxRegionEntries = 512;

QVector<QRectF> imageRegionsFor(PdfProvider* provider, const QString& path, int page)
{
    const QPair<QString, int> id(path, page);
    {
        QMutexLocker locker(&s_regionsMutex);
        auto it = s_regions.constFind(id);
        if (it != s_regions.constEnd()) {
            return it.value();
        }
    }
    const QVector<QRectF> regions = provider->imageRegionsPt(page);
    QMutexLocker locker(&s_regionsMutex);
    if (s_regions.size() >= kMaxRegionEntries) {
        s_regions.clear();
    }
    s_regions.insert(id, regions);
    return regions;
}

} // namespace

// ============================================================================
// PdfTileScheduler
// ============================================================================

PdfTileScheduler::PdfTileScheduler()
    : m_clock(&monotonicMs)
{
}

bool PdfTileScheduler::enqueue(PdfTileJob job)
{
    QMutexLocker locker(&m_mutex);
    const qint64 now = m_clock();
    if (m_inFlight.contains(job.key)) {
        return false;
    }
    const quint64 generation = m_generations.value(job.requester, 0);
    auto it = m_index.constFind(job.key);
    if (it != m_index.constEnd()) {
        // Refresh: the latest request reflects the current view, and the
        // latest requester owns the job (so another viewport's generation
        // bump cannot drop a tile this one still wants).
        PdfTileJob& queued = m_queue[it.value()];
        queued.priority = job.priority;
        queued.prefetch = job.prefetch;  // a visible request wins over prefetch
        queued.requestedMs = now;
        queued.requester = job.requester;
        queued.generation = generation;
        return false;
    }
    job.requestedMs = now;
    job.generation = generation;
    m_index.insert(job.key, m_queue.size());
    m_queue.append(job);
    return true;
}

void PdfTileScheduler::removeQueuedAt(int index)
{
    m_index.remove(m_queue[index].key);
    const int last = m_queue.size() - 1;
    if (index != last) {
        m_queue[index] = m_queue[last];
        m_index[m_queue[index].key] = index;
    }
    m_queue.removeLast();
}

bool PdfTileScheduler::popNext(PdfTileJob* job, std::shared_ptr<PdfRenderCancel>* cancel,
                               const void* owner)
{
    QMutexLocker locker(&m_mutex);
    const qint64 now = m_clock();

    for (int i = m_queue.size() - 1; i >= 0; --i) {
        const PdfTileJob& j = m_queue[i];
        const bool oldGeneration = j.generation < m_generations.value(j.requester, 0);
        const bool abandoned = now - j.requestedMs > kStaleRequestMs;
        if (oldGeneration || abandoned) {
            removeQueuedAt(i);  // swaps in an already-checked element
            ++m_staleDrops;
        }
    }

    // Pages being rendered by other threads right now (page affinity).
    QSet<QPair<QString, int>> busyElsewhere;
    if (m_pageAffinity && owner) {
        for (auto it = m_inFlight.cbegin(); it != m_inFlight.cend(); ++it) {
            if (it->owner && it->owner != owner) {
                busyElsewhere.insert(qMakePair(it.key().path, it.key().page));
            }
        }
    }

    int best = -1;
    for (int i = 0; i < m_queue.size(); ++i) {
        const PdfTileJob& j = m_queue[i];
        if (!busyElsewhere.isEmpty()
            && busyElsewhere.contains(qMakePair(j.key.path, j.key.page))) {
            continue;
        }
        if (best < 0 || j.priority < m_queue[best].priority) {
            best = i;
        }
    }
    if (best < 0) {
        return false;
    }

    *job = m_queue[best];
    removeQueuedAt(best);

    InFlight flight;
    flight.requester = job->requester;
    flight.generation = job->generation;
    flight.cancel = std::make_shared<PdfRenderCancel>();
    flight.owner = owner;
    m_inFlight.insert(job->key, flight);
    *cancel = flight.cancel;
    return true;
}

void PdfTileScheduler::finished(const PdfTileKey& key)
{
    QMutexLocker locker(&m_mutex);
    m_inFlight.remove(key);
}

void PdfTileScheduler::bumpGeneration(quintptr requester)
{
    QMutexLocker locker(&m_mutex);
    const quint64 generation = ++m_generations[requester];
    for (int i = m_queue.size() - 1; i >= 0; --i) {
        if (m_queue[i].requester == requester) {
            removeQueuedAt(i);
            ++m_staleDrops;
        }
    }
    for (auto it = m_inFlight.begin(); it != m_inFlight.end(); ++it) {
        if (it->requester == requester && it->generation < generation) {
            it->cancel->cancel();
        }
    }
}

void PdfTileScheduler::dropPdf(const QString& path)
{
    QMutexLocker locker(&m_mutex);
    for (int i = m_queue.size() - 1; i >= 0; --i) {
        if (m_queue[i].key.path == path) {
            removeQueuedAt(i);
        }
    }
    for (auto it = m_inFlight.begin(); it != m_inFlight.end(); ++it) {
        if (it.key().path == path) {
            it->cancel->cancel();
        }
    }
}

void PdfTileScheduler::cancelAll()
{
    QMutexLocker locker(&m_mutex);
    m_queue.clear();
    m_index.clear();
    for (auto it = m_inFlight.begin(); it != m_inFlight.end(); ++it) {
        it->cancel->cancel();
    }
}

bool PdfTileScheduler::isPending(const PdfTileKey& key) const
{
    QMutexLocker locker(&m_mutex);
    return m_index.contains(key) || m_inFlight.contains(key);
}

int PdfTileScheduler::queued() const
{
    QMutexLocker locker(&m_mutex);
    return m_queue.size();
}

int PdfTileScheduler::inFlight() const
{
    QMutexLocker locker(&m_mutex);
    return m_inFlight.size();
}

// ============================================================================
// PdfTileWorker
// ============================================================================

PdfTileWorker::PdfTileWorker(std::function<void(PdfTileResult)> deliver)
    : m_deliver(std::move(deliver))
{
    s_guiThread.store(QThread::currentThread());
    // Q2.3: leave one core for the GUI; at most 2 threads, because each owns a
    // MuPDF context with its own 32 MiB store. Measured on a 2-core Celeron
    // N4000 (R2 Phase 5): a second worker there made everything worse -- GUI
    // stalls after input doubled (to ~30 ms), sharp images arrived later (open
    // of a 3651-page PDF 447 -> 547 ms), worst blank page 344 -> 473 ms, and
    // RSS +100 MB in the soak -- because both threads compete with the GUI
    // thread for the two cores and share MuPDF's process-wide locks.
    m_maxThreads = std::clamp(QThread::idealThreadCount() - 1, 1, 2);
    // SPEEDYNOTE_TILE_THREADS=n (1..4) overrides the count (A/B measurements).
    if (const int forced = qEnvironmentVariableIntValue("SPEEDYNOTE_TILE_THREADS"); forced > 0) {
        m_maxThreads = std::min(forced, 4);
    }
    m_pool.setMaxThreadCount(m_maxThreads);
    // Idle threads exit after a minute, releasing their providers; reopening
    // is cheap because MuPDF opens documents lazily.
    m_pool.setExpiryTimeout(60000);
    // Page affinity is on by default; SPEEDYNOTE_TILE_AFFINITY=0 turns it off
    // (A/B measurements, R2 Task 4.9).
    m_scheduler.setPageAffinity(qEnvironmentVariable("SPEEDYNOTE_TILE_AFFINITY") != QLatin1String("0"));
}

PdfTileWorker::~PdfTileWorker()
{
    m_shuttingDown = true;
    m_scheduler.cancelAll();
    m_pool.waitForDone();
}

void PdfTileWorker::kick()
{
    if (m_shuttingDown) {
        return;
    }
    int queued = m_scheduler.queued();
    while (queued > 0) {
        int running = m_running.load();
        if (running >= m_maxThreads) {
            return;
        }
        if (m_running.compare_exchange_weak(running, running + 1)) {
            m_pool.start([this] { runLoop(); });
            --queued;
        }
    }
}

void PdfTileWorker::runLoop()
{
    while (!m_shuttingDown) {
        PdfTileJob job;
        std::shared_ptr<PdfRenderCancel> cancel;
        if (!m_scheduler.popNext(&job, &cancel, QThread::currentThread())) {
            break;
        }

        QElapsedTimer timer;
        timer.start();
        QImage image = render(job, cancel.get());
        if (!image.isNull() && !job.key.isBase() && job.drawDpr > 0.0) {
            // Fresh image (refcount 1): only metadata changes, no pixel copy.
            image.setDevicePixelRatio(job.drawDpr);
        }
        const bool aborted = cancel->isCancelled();
        if (aborted) {
            m_scheduler.noteAbort();
            image = QImage();
        }
        m_scheduler.finished(job.key);

        // SPEEDYNOTE_TILE_TRACE=1: one line per job on stderr (diagnostics).
        static const bool s_trace = qEnvironmentVariableIntValue("SPEEDYNOTE_TILE_TRACE") != 0;
        if (s_trace) {
            fprintf(stderr, "tile %s p%d %s %dx%d %.1f ms%s thread=%p\n",
                    qPrintable(QFileInfo(job.key.path).fileName().left(12)), job.key.page,
                    job.key.isBase() ? "base" : qPrintable(QStringLiteral("t%1,%2").arg(job.key.tx).arg(job.key.ty)),
                    job.deviceRect.width(), job.deviceRect.height(), timer.nsecsElapsed() / 1.0e6,
                    aborted ? " ABORTED" : "", static_cast<void*>(QThread::currentThread()));
        }

        if (m_deliver && !m_shuttingDown) {
            PdfTileResult result;
            result.job = job;
            result.image = std::move(image);
            result.aborted = aborted;
            result.renderMs = timer.nsecsElapsed() / 1.0e6;
            m_deliver(std::move(result));
        }
    }
    m_running.fetch_sub(1);
    // A job enqueued between our last popNext() and the decrement would
    // otherwise wait for the next kick().
    if (!m_shuttingDown && m_scheduler.queued() > 0) {
        kick();
    }
}

void PdfTileWorker::closePdfFiles(const QString& path)
{
    if (path.isEmpty()) {
        return;
    }
    QMutexLocker locker(&s_threadsMutex);
    for (ThreadProviders* set : s_threads) {
        if (set->busy) {
            set->pendingClose.insert(path);  // closed right after its current render
        } else {
            set->closeLocked(path);
        }
    }
}

void PdfTileWorker::forgetPdf(const QString& path)
{
    QMutexLocker locker(&s_regionsMutex);
    for (auto it = s_regions.begin(); it != s_regions.end();) {
        it = it.key().first == path ? s_regions.erase(it) : std::next(it);
    }
}

int PdfTileWorker::guiThreadRenders()
{
    return s_guiThreadRenders.load();
}

QImage PdfTileWorker::render(const PdfTileJob& job, PdfRenderCancel* cancel)
{
    if (QThread::currentThread() == s_guiThread.load()) {
        ++s_guiThreadRenders;  // acceptance criterion 1: must never happen
    }

    const ProvidersInUse inUse;  // closePdfFiles() waits until this render ends
    PdfProvider* provider = t_providers.get(job.key.path, job.pdfEpoch);
    if (!provider || !provider->isValid()) {
        return QImage();
    }
    if (job.key.page < 0) {
        // Warm-up job (PdfTileCache::warmUp): open the file (done above) and
        // build the page-tree index; nothing to render or deliver.
        provider->warmUp();
        return QImage();
    }

    PdfTileRequest request;
    request.pageIndex = job.key.page;
    request.scale = job.scale;
    request.deviceRect = job.deviceRect;
    QImage image = provider->renderTile(request, cancel);
    if (image.isNull() || job.key.style == PdfTileStyle::Light) {
        return image;
    }

    // Dark mode (Q3.6): image regions are computed once per page in points,
    // then scaled and clipped to this tile.
    QVector<QRect> keep;
    if (job.key.style == PdfTileStyle::DarkKeepImages) {
        const QRect tileBounds(QPoint(0, 0), image.size());
        for (const QRectF& r : imageRegionsFor(provider, job.key.path, job.key.page)) {
            const QRect inTile = QRectF(r.x() * job.scale - job.deviceRect.x(),
                                        r.y() * job.scale - job.deviceRect.y(),
                                        r.width() * job.scale, r.height() * job.scale)
                                     .toAlignedRect()
                                     .intersected(tileBounds);
            if (!inTile.isEmpty()) {
                keep.append(inTile);
            }
        }
    }
    DarkModeUtils::invertImageLightness(image, keep);  // keeps Format_RGB32
    return image;
}
