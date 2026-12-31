#pragma once

// ============================================================================
// FolderMerge - puts back together what a sync program left of whole notebooks
// ============================================================================
// A sync program knows files, not notebooks. If two devices do something to the same
// folder before they hear of each other, it may leave:
//
//   Mixed     Both made an "Untitled". The files of two notebooks are in one folder,
//             one of them with its main file under a conflict name. -> Two folders again.
//   Parts     One device renamed a notebook while the other wrote in it. What was
//             written is left at the old place, without the rest. -> Goes into the
//             whole one.
//   Strays    The same, but the main file isn't left there, or only under a conflict
//             name. -> Same. If the whole one is nowhere, it becomes a notebook again.
//
// A notebook that is there twice and whole both times may be a copy somebody made in
// the file manager: that stays, unless the user says otherwise (Options::join).
//
// While files are still arriving, all of this looks the same. So nothing is done in a
// folder where something has changed in the last minutes. And because the sync program
// may still have to hear that the other device deleted files here, the whole notebook
// counts as changed afterwards: that wins against deleting.
//
// The rules are in docs/2.0_rework/06_SYNC.md.
// ============================================================================

#include "LocalMerge.h"

#include <functional>

class FolderMerge {
    Q_DECLARE_TR_FUNCTIONS(FolderMerge)
public:
    struct Options {
        bool dryRun = false;
        bool join = false;  ///< Also those that are there twice, and whole
    };
    /// Everything below the folders, also what is in the notebooks themselves (LocalMerge).
    /// @p report is called for each notebook, and says whether to go on.
    /// @return where the same notebook still is more than once, without anything missing.
    static QList<QStringList> run(const QStringList& folders, const Options& options,
                                  const std::function<bool(const SyncResult&)>& report);

    /// How long nothing must have changed. The tests don't wait.
    static inline int quietMs = 10 * 60 * 1000;

private:
    struct Places;
    static bool separate(const QString& bundlePath, Places& places, bool dryRun, QList<SyncResult>& results);
    static void gather(const QString& id, Places& places, const Options& options, QList<SyncResult>& results);
    static void takeStrays(const QString& folder, Places& places, bool dryRun, QList<SyncResult>& results);
};
