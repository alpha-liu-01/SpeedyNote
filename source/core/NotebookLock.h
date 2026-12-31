#pragma once

// ============================================================================
// NotebookLock - who may write to a notebook right now
// ============================================================================
// The app has a notebook open for hours, and `speedynote sync` runs whenever it
// likes. Both write to its files, so each notebook has a lock: the app holds it as
// long as the notebook is open, sync for as long as it merges.
//
//     NotebookLock::Held lock = NotebookLock::take(bundlePath);
//     if (!lock) { ... }            // somebody else has it
//     lock.reset();                 // or when it goes out of scope
//
// Within one process it can be taken any number of times: the parts of the app know
// of each other. It is on this device only. Devices can't lock each other out, that
// is what merging is for.
//
// The lock is a file next to what the device keeps about notebooks, never in the
// notebook, where a sync program would send it around. If a program crashes, the next
// one finds out and takes it.
// ============================================================================

#include <QString>

#include <memory>

class NotebookLock {
public:
    using Held = std::shared_ptr<NotebookLock>;

    /// Nothing if another program has it, also after @p waitMs. The notebook needn't
    /// exist yet. If no lock can be made at all (a full disk), it counts as taken by
    /// this program: that is no reason not to open a notebook.
    static Held take(const QString& bundlePath, int waitMs = 0);

    ~NotebookLock();
    NotebookLock(const NotebookLock&) = delete;
    NotebookLock& operator=(const NotebookLock&) = delete;

private:
    NotebookLock() = default;

    struct File;
    std::unique_ptr<File> m_file;
};
