#pragma once

// ============================================================================
// ThreadPdfProviders - per-thread PDF providers for background renderers
// ============================================================================
//
// MuPDF contexts are not thread-safe, so every background thread that renders
// PDFs (tile workers, thumbnail renderers) opens its own provider per file
// instead of sharing the Document's. Those providers keep the file open
// between jobs, which on Windows blocks deleting, moving or overwriting it
// (e.g. a notebook's bundled PDF right after the notebook is closed).
//
// Every thread's set is registered, so closePdfFiles() can release a file in
// all of them: at once in idle threads, right after the current job in busy
// ones. The next job for that file simply reopens it.
// ============================================================================

#include <QString>
#include <QtGlobal>

class PdfProvider;

namespace ThreadPdfProviders {

/**
 * @brief Marks the calling thread as using its providers for one job.
 *
 * Hold one for as long as any provider pointer from get() is used:
 * closePdfFiles() never closes a busy thread's provider underneath it.
 */
class Use {
public:
    Use();
    ~Use();
    Use(const Use&) = delete;
    Use& operator=(const Use&) = delete;
};

/**
 * @brief This thread's provider for @p path, opened on first use.
 *
 * Only while a Use is alive on this thread. A different @p epoch than the
 * cached provider's reopens the file (a relinked or replaced PDF). Keeps at
 * most a few files open per thread. May return nullptr; check isValid().
 */
PdfProvider* get(const QString& path, quint32 epoch = 0);

/**
 * @brief Close every thread's provider for @p path.
 *
 * Thread-safe. Idle threads close it immediately (from the calling thread,
 * which is fine: a MuPDF context only must not be used concurrently), busy
 * threads right after their current job.
 */
void closePdfFiles(const QString& path);

} // namespace ThreadPdfProviders
