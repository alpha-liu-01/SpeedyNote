#pragma once

// ============================================================================
// StorageCare - keeps what the app stores outside of notebooks within limits
// ============================================================================
// On tablets nobody but the app can get at this storage, so whatever is left there
// by mistake stays for good. All of it is in the DeviceStore. This looks after it:
//
//   - folders of notebooks that are gone go away after 30 days, unless their drive
//     just isn't connected. Deleting a notebook in the launcher does it at once.
//   - copies for 1.x go away after 30 days
//   - the history of each notebook is thinned out
//   - if everything together is too much, or the disk is nearly full, the oldest
//     versions of all notebooks go first
//
// Once shortly after the start, then every hour, on a thread of its own.
// ============================================================================

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <functional>

namespace StorageCare {

struct Limits {
    qint64 most;       ///< Of everything
    qint64 leastFree;  ///< History shrinks before less than this is left on the disk
};
/// Tests change them.
extern Limits limits;
extern std::function<qint64(const QString& path)> freeBytes;

/// Starts looking after it. Once, when the app starts.
void start();

/// All of the above.
void clean(qint64 now);

/// A save failed as the disk is full. Deletes the oldest versions if they are on the
/// same disk. False if nothing could be deleted.
bool makeRoom(const QString& path, qint64 bytes);

/// In bytes. May take a while.
struct Sizes {
    qint64 history = 0;
    qint64 oldCopies = 0;  ///< For 1.x
    qint64 other = 0;
    qint64 all() const { return history + oldCopies + other; }
};
Sizes sizes();
/// Of all notebooks, except for what open ones were when they were opened.
void clearHistory();

/// Notebooks that versions up to 2.0.0-alpha1 had in the temporary folder when they
/// crashed. Without those changed after @p before. Deletes those with nothing in them.
QStringList leftovers(const QString& folder, const QDateTime& before);

} // namespace StorageCare
