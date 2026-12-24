#include "ThreadPdfProviders.h"

#include "PdfProvider.h"

#include <QMutex>
#include <QMutexLocker>
#include <QSet>

#include <algorithm>
#include <memory>
#include <vector>

namespace ThreadPdfProviders {
namespace {

struct ThreadSet;

/// The registry of every thread's set. Allocated once and never destroyed: a
/// pool thread can still be exiting, and so running ~ThreadSet() (which locks
/// the mutex and edits the list), after main() returns and ordinary statics
/// are destroyed. Reachable for its whole life, so not a leak to LSan.
struct Registry {
    QMutex mutex;
    std::vector<ThreadSet*> sets;  // guarded by mutex
};
Registry& registry()
{
    static Registry* const instance = new Registry;
    return *instance;
}

// One thread's providers. The thread owns them while busy (between Use's
// constructor and destructor); otherwise closePdfFiles() may drop entries
// under the registry mutex.
struct ThreadSet {
    struct Item {
        QString path;
        quint32 epoch = 0;
        std::unique_ptr<PdfProvider> provider;
    };
    static constexpr size_t kMaxOpen = 3;
    std::vector<Item> items;      // most recently used first
    int busy = 0;                 ///< nesting depth of Use; guarded by the registry mutex
    QSet<QString> pendingClose;   ///< guarded by the registry mutex

    ThreadSet()
    {
        QMutexLocker locker(&registry().mutex);
        registry().sets.push_back(this);
    }
    ~ThreadSet()
    {
        // Unregister first; the items are then destroyed on this thread.
        QMutexLocker locker(&registry().mutex);
        std::vector<ThreadSet*>& sets = registry().sets;
        sets.erase(std::remove(sets.begin(), sets.end(), this), sets.end());
    }

    /// Registry mutex held.
    void closeLocked(const QString& path)
    {
        items.erase(std::remove_if(items.begin(), items.end(),
                                   [&path](const Item& item) { return item.path == path; }),
                    items.end());
    }
    /// Registry mutex held.
    void applyPendingLocked()
    {
        for (const QString& path : std::as_const(pendingClose)) {
            closeLocked(path);
        }
        pendingClose.clear();
    }

    /// Only while busy (this thread owns the items).
    PdfProvider* get(const QString& path, quint32 epoch)
    {
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].path == path) {
                if (items[i].epoch != epoch || !items[i].provider
                    || !items[i].provider->isValid()) {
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

thread_local ThreadSet t_set;

} // namespace

Use::Use()
{
    // Touch the thread_local BEFORE locking: its first use constructs it, and
    // the constructor registers itself under the same (non-recursive) mutex.
    ThreadSet& set = t_set;
    QMutexLocker locker(&registry().mutex);
    ++set.busy;
    set.applyPendingLocked();
}

Use::~Use()
{
    ThreadSet& set = t_set;
    QMutexLocker locker(&registry().mutex);
    --set.busy;
    if (set.busy == 0) {
        set.applyPendingLocked();
    }
}

PdfProvider* get(const QString& path, quint32 epoch)
{
    Q_ASSERT(t_set.busy > 0);
    return t_set.get(path, epoch);
}

void closePdfFiles(const QString& path)
{
    if (path.isEmpty()) {
        return;
    }
    QMutexLocker locker(&registry().mutex);
    for (ThreadSet* set : registry().sets) {
        if (set->busy > 0) {
            set->pendingClose.insert(path);  // closed right after its current job
        } else {
            set->closeLocked(path);
        }
    }
}

} // namespace ThreadPdfProviders
