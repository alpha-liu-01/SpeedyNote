#pragma once

// ============================================================================
// NotebookMover - moves, renames and copies notebooks
// ============================================================================
// Whenever it is stopped, there is exactly one notebook with a name that can be seen. What
// is going on is written down before anything happens, and recover() finishes or undoes it:
//
//     <device store>/moving/<number>.json    from, to, and the PDFs that go along
//     <folder>/.Physics.snb.part             a copy that isn't complete
//     <folder>/.Physics.snb.old              the original, as soon as the copy is
//
// On the same disk it is one step. To another one it is copied, compared, and only then
// removed from the old place.
//
// PDFs next to a notebook (in its folder, or in "embedded" beside it) go along. Those that
// another notebook uses as well are copied.
//
// What this device keeps about the notebook (DeviceStore) goes along, too. The list of
// notebooks is up to the caller. Any thread.
// ============================================================================

#include <QHash>
#include <QSet>
#include <QString>

#include <atomic>

namespace NotebookMover {

enum class Problem {
    None,
    Gone,          ///< Nothing is there any more
    Exists,        ///< Something has that name already
    TooLong,       ///< Windows couldn't open it there
    Busy,          ///< `speedynote sync` has it
    InUse,         ///< Another program has a file of it open
    NoPermission,
    NoSpace,
    OtherDisk,     ///< Only with Move::onlyHere
    Stopped,
    Failed,
};

struct Result {
    Problem problem = Problem::None;
    QString path;                 ///< Where it is now
    QHash<QString, QString> pdfs; ///< Those that are somewhere else now: from, to
    bool ok() const { return problem == Problem::None; }
};

/// How far it is. May be read from another thread.
struct Progress {
    std::atomic<qint64> doneBytes{0};
    std::atomic<qint64> allBytes{0};
    std::atomic_bool cancel{false};
};

struct Move {
    QString from;
    QString to;
    /// What the user called it. Empty: the name in the notebook stays.
    QString name;
    /// PDFs that other notebooks use: these stay, too.
    QSet<QString> shared;
    /// It is open, and saved: its files aren't written, as the open one writes them.
    bool open = false;
    /// Fails rather than taking long.
    bool onlyHere = false;
    /// For `speedynote sync`, if it has the notebook right now
    int waitMs = 10 * 1000;
};
Result move(const Move& what, Progress* progress = nullptr);

/// Another notebook with the same in it: an id of its own, no history.
Result copy(const QString& from, const QString& to, const QString& name, Progress* progress = nullptr);

/// What was going on when the app ended. Before anything is opened.
void recover();

/// The folder is where the notebooks in it are, for what this device keeps about them.
void folderMoved(const QString& from, const QString& to, const QHash<QString, QString>& ids);

/// The PDFs next to the notebook that go along with it
QStringList companions(const QString& bundlePath);

/// For the user
QString text(Problem problem);

/// Moves a folder on the same disk. Gated for tests, patient on Windows.
bool renameFolder(const QString& from, const QString& to);
/// Whether they have the same files with the same content.
bool isSame(const QString& folder, const QString& other);

/// For tests: as if this were another disk.
inline std::atomic_bool testOtherDisk{false};

} // namespace NotebookMover
