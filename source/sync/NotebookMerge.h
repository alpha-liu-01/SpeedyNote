#pragma once

// ============================================================================
// NotebookMerge - one notebook out of two copies of it
// ============================================================================
// For copies that were changed on different devices, whatever brought them together.
// It looks at files only, so a notebook must be closed, and it never waits for
// anybody: what can't be decided is kept, twice if need be, and counted in Report.
//
//     Merge::Copy mine = Merge::Copy::of(folder), theirs = mine;
//     theirs.files["pages/1.json"] = "…/1.sync-conflict-20270101.json";
//     Merge::Result result = Merge::merge(mine, theirs);
//     if (result.ok()) result.applyTo(folder);
//
// The result is the same for both, to the byte, whoever does it. With more than two
// copies, the order makes no difference to what is in the notebook, apart from a few
// cases that 06_SYNC.md names.
//
// Runs on any thread. The rules are in docs/2.0_rework/06_SYNC.md.
// ============================================================================

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

struct Revision;

namespace Merge {

/// Where the files of a notebook are. Usually all in one folder.
struct Copy {
    QMap<QString, QString> files;  ///< "pages/<id>.json" and so on -> path

    /// The notebook in that folder. Not what sync programs or a save leave there: an
    /// interrupted save has to be finished before (BundleSave::finish).
    static Copy of(const QString& bundlePath);
};

struct Report {
    int merged = 0;          ///< Pages, tiles and notes that both had changed
    int taken = 0;           ///< Files that came from the other one
    int conflictCopies = 0;  ///< Objects that are there twice, as both had changed them
    int joinedNotes = 0;     ///< Text notes with both texts one after the other
    int keptPages = 0;       ///< Deleted on one side, changed on the other
    bool orderChosen = false;  ///< Both had moved pages: one order was taken
    /// They had been apart for longer than deletions are noted. So much is there again,
    /// or is new.
    int maybeBack = 0;
    QStringList damaged;     ///< Paths of files that can't be read. The other one's was taken.

    void add(const Report& other);
    /// Whether the user is to be told.
    bool isNotable() const
    {
        return conflictCopies > 0 || joinedNotes > 0 || keptPages > 0 || orderChosen || maybeBack > 0 || !damaged.isEmpty();
    }
};

struct Result {
    enum class Error {
        None,
        NotANotebook,   ///< Or its main file is damaged
        OtherNotebook,  ///< The ids are different
        OldFormat,      ///< Of 1.x. It has to be opened and changed here first.
        TooNew,         ///< Only a newer version may change it
        NoSpace,        ///< For what was merged
    };
    Error error = Error::None;
    Report report;

    // What makes "mine" the merged notebook
    QMap<QString, QByteArray> write;
    QMap<QString, QString> copy;  ///< File -> path to take it from
    QStringList remove;

    /// For the history: what other copies had of the files that were made out of both.
    /// One entry for each copy.
    QList<QMap<QString, QString>> others;

    bool ok() const { return error == Error::None; }
    bool changesNothing() const { return write.isEmpty() && copy.isEmpty() && remove.isEmpty(); }

    /// Changes the notebook, in one step. What was there goes to its history. The
    /// notebook must not be open.
    bool applyTo(const QString& bundlePath) const;
};

/// An earlier version of a file from which both of these were made, if there is one at
/// hand. Not needed, see MergeRules.h.
using Earlier = std::function<std::optional<QByteArray>(const QString& file, const Revision& a, const Revision& b)>;

Result merge(const Copy& mine, const Copy& theirs, const Earlier& earlier = {});

/// Earlier versions from the history that this device keeps of a notebook.
Earlier fromHistory(const QString& notebookId, const QString& bundlePath);

/// Both texts of a note, unless one is empty or the same.
QString joinedText(const QString& older, const QString& newer);

} // namespace Merge
