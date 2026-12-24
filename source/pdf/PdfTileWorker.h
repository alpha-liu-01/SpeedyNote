#pragma once

// ============================================================================
// PdfTileWorker - background rendering for PdfTileCache (2.0 sub-phase R2)
// ============================================================================
//  - PdfTileScheduler: thread-safe priority queue with de-duplication,
//    per-viewport generations, stale-request dropping and cancellation of
//    in-flight renders. Pure logic, testable without threads.
//  - PdfTileWorker: a dedicated QThreadPool. Each pool thread owns its own
//    PdfProvider per PDF file (MuPDF contexts are not thread-safe), renders
//    tiles, applies dark mode, and hands results back to the cache.
// ============================================================================

#include "PdfTileCache.h"

#include <QHash>
#include <QImage>
#include <QMutex>
#include <QThreadPool>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>

class PdfRenderCancel;

struct PdfTileJob {
    PdfTileKey key;
    qreal scale = 1.0;       ///< exact render scale (device px per PDF point)
    QRect deviceRect;        ///< tile rect in page device pixels at `scale`
    quintptr requester = 0;
    quint64 generation = 0;  ///< requester's generation at enqueue time
    quint32 pdfEpoch = 0;    ///< PdfTileCache epoch of the PDF path at enqueue time
    int priority = 0;        ///< lower runs sooner
    /// devicePixelRatio stamped on exact tiles: the requester's page-local
    /// device pixels per logical pixel (zoom x screen DPR), so the viewport can
    /// draw a tile with drawPixmap(point) exactly like its stroke caches.
    qreal drawDpr = 1.0;
    qint64 requestedMs = 0;  ///< last time any viewport asked for it
    bool prefetch = false;   ///< prefetch ring: not pinned on arrival
};

struct PdfTileResult {
    PdfTileJob job;
    QImage image;           ///< null if the render failed or was aborted
    bool aborted = false;
    double renderMs = 0.0;
    // Page-size jobs (PdfTileKey::isPageInfo) only:
    QVector<QSizeF> pageSizes;  ///< pages job.key.page onward; empty size = unreadable
    int pageCount = -1;         ///< the file's page count; 0 if it cannot be opened
};

class PdfTileScheduler {
public:
    /// Jobs not re-requested for this long are dropped instead of rendered:
    /// a visible page re-requests its missing tiles on every repaint (and
    /// every arriving tile repaints it), so only abandoned requests age out.
    static constexpr qint64 kStaleRequestMs = 1500;

    PdfTileScheduler();

    void setClock(std::function<qint64()> clock) { m_clock = std::move(clock); }

    /// Queue a job, or refresh an existing one (priority = min, timestamp =
    /// now). Returns false if the key is already queued or in flight.
    bool enqueue(PdfTileJob job);

    /// Take the most urgent live job and mark it in flight. Stale jobs (older
    /// generation, or not re-requested lately) are dropped on the way.
    ///
    /// With page affinity, @p owner (the calling thread) never starts a job for
    /// a PDF page another owner is rendering right now: each thread has its
    /// own MuPDF context, so two threads on one page would each interpret it
    /// (display list) and decode its images. Returns false when only such
    /// jobs remain; the busy owner works through them in turn.
    bool popNext(PdfTileJob* job, std::shared_ptr<PdfRenderCancel>* cancel,
                 const void* owner = nullptr);

    void setPageAffinity(bool enabled) { m_pageAffinity = enabled; }

    /// The job for @p key finished (rendered, failed or aborted).
    void finished(const PdfTileKey& key);

    /// Drop the requester's queued jobs and abort its in-flight ones.
    void bumpGeneration(quintptr requester);
    void dropPdf(const QString& path);
    /// Drop everything queued and abort everything in flight.
    void cancelAll();

    bool isPending(const PdfTileKey& key) const;
    int queued() const;
    int inFlight() const;
    quint64 staleDrops() const { return m_staleDrops.load(); }
    quint64 aborts() const { return m_aborts.load(); }
    void noteAbort() { ++m_aborts; }

private:
    void removeQueuedAt(int index);  // m_mutex held

    mutable QMutex m_mutex;
    QVector<PdfTileJob> m_queue;     // unordered; popNext scans (small N)
    QHash<PdfTileKey, int> m_index;  // key -> index in m_queue
    struct InFlight {
        quintptr requester = 0;
        quint64 generation = 0;
        std::shared_ptr<PdfRenderCancel> cancel;
        const void* owner = nullptr;  ///< rendering thread (page affinity)
    };
    bool m_pageAffinity = true;
    QHash<PdfTileKey, InFlight> m_inFlight;
    QHash<quintptr, quint64> m_generations;
    std::atomic<quint64> m_staleDrops{0};
    std::atomic<quint64> m_aborts{0};
    std::function<qint64()> m_clock;
};

class PdfTileWorker {
public:
    /// @p deliver is called on a worker thread for every finished job.
    explicit PdfTileWorker(std::function<void(PdfTileResult)> deliver);
    ~PdfTileWorker();  // cancels everything and waits for the threads

    PdfTileScheduler& scheduler() { return m_scheduler; }

    /// Start pool threads for queued work (up to maxThreads()).
    void kick();
    int maxThreads() const { return m_maxThreads; }

    /// Forget cached image regions of a PDF (dropPdf).
    static void forgetPdf(const QString& path);
    /// Count of renders that ran on the GUI thread (must be 0).
    static int guiThreadRenders();

private:
    void runLoop();
    /// Render one job synchronously on the calling (pool) thread.
    static QImage render(const PdfTileJob& job, PdfRenderCancel* cancel);
    /// Read the page sizes of a page-size job's block (pool thread).
    static void readPageSizes(const PdfTileJob& job, PdfTileResult* result);

    PdfTileScheduler m_scheduler;
    std::function<void(PdfTileResult)> m_deliver;
    QThreadPool m_pool;
    int m_maxThreads = 1;
    std::atomic<int> m_running{0};
    std::atomic<bool> m_shuttingDown{false};
};
