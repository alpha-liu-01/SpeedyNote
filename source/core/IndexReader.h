#pragma once

// ============================================================================
// IndexReader - gets a document its index, in the background
// ============================================================================
// After a notebook was opened, its NotebookIndex is compared with the files, and
// those that changed since are read. The first time on a device, that is all of
// them. Until then links of pages that aren't loaded are missing on the scroll bar,
// and in an older notebook, an object is missing from other tiles as long as its
// own isn't loaded.
// ============================================================================

#include <atomic>
#include <functional>
#include <memory>

#include <QObject>

class Document;
class QThread;

class IndexReader : public QObject {
public:
    /// @p found is called if the document got to know anything new.
    explicit IndexReader(std::function<void()> found) : m_found(std::move(found)) {}
    ~IndexReader() override { clear(); }

    void start(Document* document);
    /// Stops, and no file of the notebook is open any more.
    void clear();
    bool idle() const { return !m_thread; }

private:
    std::function<void()> m_found;
    std::unique_ptr<QThread> m_thread;
    std::shared_ptr<std::atomic_bool> m_cancelled;
};
