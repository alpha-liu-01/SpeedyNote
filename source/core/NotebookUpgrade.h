#pragma once

// ============================================================================
// NotebookUpgrade - keeps a notebook for SpeedyNote 1.x before format 4 replaces it
// ============================================================================
// The first change to a notebook of 1.x or 2.0.0-alpha1 writes it in format 4,
// and there is no way back. So a copy as it was is made first:
//
//     Notebooks/Physics.snb                              format 4 from now on
//     Notebooks/SpeedyNote 1.x copies/Physics.snb        opens in 1.x
//
// It stays until the user deletes it. Where the user can't get at that folder
// (Android, iOS, or if nothing can be created there), the copy is in the
// DeviceStore instead, for DeviceStore::kOldCopyDays.
// ============================================================================

#include <QSet>
#include <QString>

#include <atomic>

namespace NotebookUpgrade {

inline constexpr const char* kFolder = "SpeedyNote 1.x copies";

struct Result {
    enum class Status { Done, NoSpace, Failed, Cancelled };
    Status status = Status::Failed;
    QString copy;            ///< Where it is, if Done
    bool insideApp = false;  ///< The user can't see that folder
    qint64 neededBytes = 0;  ///< For NoSpace

    bool done() const { return status == Status::Done; }
};

/// How far it is. May be read from another thread.
struct Progress {
    std::atomic<qint64> doneBytes{0};
    std::atomic<qint64> allBytes{0};
    std::atomic_bool cancel{false};
};

/// Can take long, and may run on any thread. A copy of exactly this version that
/// is there already counts. `onlyNew`: files in the bundle that were written
/// after the last save and that it didn't have before; they aren't copied.
Result makeOldCopy(const QString& bundlePath, Progress* progress = nullptr,
                   const QSet<QString>& onlyNew = {});

/// Whether @p bundlePath is such a copy. It is not to be changed: 1.x could no
/// longer open it.
bool isOldCopy(const QString& bundlePath);

/// For tests: how much space there is. -1 asks the system.
inline std::atomic<qint64> testAvailableBytes{-1};

} // namespace NotebookUpgrade
