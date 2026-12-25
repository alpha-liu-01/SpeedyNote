#pragma once

// ============================================================================
// TileReachReader - looks up in the background how far tiles reach
// ============================================================================
// Notebooks from before 2.0.0-alpha2 don't say which tiles have objects that
// stick out (TileReach), and the list of one that wasn't closed properly may be
// older than some of its tiles. After opening an edgeless notebook, this reads
// the files in question, without holding anything up. Until then, an object is
// missing from other tiles as long as its own isn't loaded.
// ============================================================================

#include <atomic>
#include <functional>
#include <memory>

#include <QObject>

class Document;
class QThread;

class TileReachReader : public QObject {
public:
    /// @p found is called if the document got to know anything new.
    explicit TileReachReader(std::function<void()> found) : m_found(std::move(found)) {}
    ~TileReachReader() override { clear(); }

    void start(Document* document);
    /// Stops, and no file of the notebook is open any more.
    void clear();
    bool idle() const { return !m_thread; }

private:
    std::function<void()> m_found;
    std::unique_ptr<QThread> m_thread;
    std::shared_ptr<std::atomic_bool> m_cancelled;
};
