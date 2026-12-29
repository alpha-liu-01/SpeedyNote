#pragma once

// ============================================================================
// LocalMerge - brings together all versions of a notebook that are on this device
// ============================================================================
// There may be several: files that a sync program put next to those of the notebook
// (ConflictFiles), versions that the app wrote over while the notebook was open
// (they are in the history), and what came from a server. All of them are merged in
// memory, one after the other, and then the notebook changes once:
//
//     LocalMerge merge(path, false);
//     if (merge.open() && merge.addConflicts()) {
//         merge.save();
//     }
//
// The notebook is locked from open() until this object is gone. Conflict files are
// deleted when what was in them is saved, in the notebook and in its history.
// ============================================================================

#include "NotebookMerge.h"

#include "../core/NotebookLock.h"

#include <QCoreApplication>
#include <QTemporaryDir>

#include <memory>

namespace Merge {

/// One copy merged with others, one after the other, without changing any file.
class Chain {
public:
    void start(const Copy& mine, const Earlier& earlier);
    /// Error::None if it could be merged. If not, it is as before.
    /// @p apart: they were in different places on the same device, so one device may have
    /// written in both. Versions are told apart by device (Revision::known): without
    /// this, the later one would seem to know of the other, and what it hasn't got would
    /// seem to be deleted.
    Result::Error add(const Copy& theirs, bool apart = false);

    /// The notebook as it is by now.
    const Copy& now() const { return m_now; }
    /// What makes the first one that. The files are there as long as the chain is.
    Result result() const;
    const Report& report() const { return m_report; }
    /// By the last add() only.
    const QStringList& justDamaged() const { return m_justDamaged; }

private:
    QString keep(const QByteArray& data);

    Copy m_first;
    Copy m_now;
    Earlier m_earlier;
    Report m_report;
    QStringList m_justDamaged;
    QList<QMap<QString, QString>> m_others;
    std::unique_ptr<QTemporaryDir> m_made;
    int m_count = 0;
};

/// The files of a notebook that sync programs left.
struct Conflicts {
    QMap<QString, QStringList> versions;  ///< File -> paths of its other versions, sorted
    QStringList derived;                  ///< Paths. Can be made again.

    static Conflicts of(const QString& bundlePath);
    bool isEmpty() const { return versions.isEmpty() && derived.isEmpty(); }
    int count() const;
};

} // namespace Merge

/// What was done about one notebook, for whoever tells the user.
struct SyncResult {
    enum class State {
        Nothing,       ///< to do
        Done,
        InUse,         ///< Open in the app, or another sync is at it. Next time.
        Skipped,       ///< See message
        DeletedHere,   ///< It is on the server, but not here any more. Stays that way.
        DeletedThere,  ///< The other way round
        Failed,
    };
    State state = State::Nothing;
    QString path;       ///< Of the notebook, on this device
    QString message;
    Merge::Report report;
    int conflictFiles = 0;  ///< That were merged
    int fromHistory = 0;    ///< Versions the app had written over
    QStringList left;       ///< Conflict files that can't be read, and stay
    // With a server: files
    int fetched = 0;
    int sent = 0;
    int deletedThere = 0;
    bool isNew = false;     ///< On this device
    QString movedFrom;      ///< It had another name, on this device
    bool movedHere = false; ///< and has the new one because of the server. Else the other way round.

    /// What was done before, about the same notebook
    void add(const SyncResult& earlier);
    bool isProblem() const { return state == State::Failed || !left.isEmpty(); }
};

class LocalMerge {
    Q_DECLARE_TR_FUNCTIONS(LocalMerge)
public:
    enum class State {
        Ok,
        InUse,   ///< Open in the app, or another sync is at it
        Skipped, ///< Can't be merged as it is. See message().
        Failed,
    };

    /// @p dryRun: nothing is changed, and save() only says that it would work.
    LocalMerge(const QString& bundlePath, bool dryRun);

    /// All of it: looks, and merges what there is.
    static SyncResult run(const QString& bundlePath, bool dryRun);

    /// Whether there is anything on this device to merge. Fast, and without a lock.
    static bool isNeeded(const QString& bundlePath);

    bool open();
    /// What is on this device. Called once, after open().
    bool addConflicts();
    /// From elsewhere.
    bool add(const Merge::Copy& theirs, bool apart = false);
    bool save();

    State state() const { return m_state; }
    QString message() const { return m_message; }

    const Merge::Chain& chain() const { return m_chain; }
    QString id() const { return m_id; }
    /// By save(). In a dry run, whether it would have.
    bool changedAnything() const { return m_changed; }

    /// What came of it so far
    void tell(SyncResult& result) const;

    static QString text(Merge::Result::Error error);

private:
    bool fail(State state, const QString& message);
    bool fromHistoryToMerge(QMap<QString, QStringList>& versions);

    QString m_path;
    bool m_dryRun;
    State m_state = State::Ok;
    QString m_message;
    NotebookLock::Held m_lock;
    QString m_id;
    Merge::Chain m_chain;
    std::unique_ptr<QTemporaryDir> m_versions;  ///< From the history
    QStringList m_done;                         ///< Conflict files to delete
    QStringList m_left;                         ///< Conflict files that can't be read or don't fit
    int m_conflictFiles = 0;
    int m_fromHistory = 0;
    bool m_changed = false;
    qint64 m_historyUntil = 0;
};
