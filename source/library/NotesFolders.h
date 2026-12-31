#pragma once

// ============================================================================
// NotesFolders - the folders that notebooks are in, and what is in them (F11)
// ============================================================================
// The first one is where new notebooks go: Documents/SpeedyNote, or a folder in the app's
// storage on Android and iOS. On computers there may be more.
//
// Looking happens in the background. What the launcher needs to know of a notebook is in
// NotebookLibrary's list, so a notebook is only read when it is new or has changed, and
// two thousand of them are shown as fast as twenty.
//
// There is no watcher of the system: on Windows it would keep the user from renaming
// folders in Explorer, and on network drives it says nothing. As long as somebody looks
// at the launcher, the names are read again every few seconds, which takes milliseconds.
// ============================================================================

#include "../core/NotebookLibrary.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>

#include <atomic>
#include <functional>

class NotesFolders final : public QObject
{
    Q_OBJECT

public:
    struct Folder {
        QString path;
        QString name;
        int depth = 0;       ///< 0: a notes folder
        bool there = true;   ///< False for a notes folder whose drive isn't connected
        bool operator==(const Folder& o) const { return path == o.path && depth == o.depth && there == o.there; }
    };

    static NotesFolders& instance();

    // ===== Which =====

    /// Where new notebooks go. It is made when the first one does.
    static QString main();
    /// The usual place for it, which the user may have changed.
    static QString usual();
    static QStringList roots();
    static void setRoots(const QStringList& folders);
    /// The notes folder that the path is in. Empty: none.
    static QString rootOf(const QString& path);
    static bool isInside(const QString& path, const QString& folder);
    /// The same for all ways to write a path
    static QString key(const QString& path);

    // ===== What is in them =====

    /// Each one followed by what is in it, by name
    const QList<Folder>& folders() const { return m_folders; }
    /// Once all of it has been seen
    bool isKnown() const { return m_known; }
    /// Soon, in the background. @p namesOnly: without looking whether notebooks have changed.
    void look(bool namesOnly = false);
    /// While the app itself moves, adds or deletes notebooks: what is half done looks as if somebody
    /// had deleted it, and with the entry in the list its star would go. What is being looked for is
    /// dropped, and looking goes on after as many letGo().
    void hold();
    void letGo();
    /// Looks again every few seconds.
    void setWatching(bool on);
    /// A folder that the app has just made, renamed or deleted, until the next look.
    void setFolders(const QList<Folder>& folders);
    /// Waits until nothing is looked for any more. For tests, and before the app ends.
    void finish();

    // ===== The looking itself, any thread =====

    struct Found {
        QList<Folder> folders;
        QList<NotebookInfo> books;        ///< New ones and those that have changed
        QStringList gone;
        QSet<QString> away;               ///< Their drive isn't connected
        QHash<QString, QString> moved;    ///< By somebody else: from, to
        bool complete = true;
    };
    static Found find(const QStringList& roots, const QList<NotebookInfo>& known, bool namesOnly,
                      const std::atomic_bool& stop);

    static inline int everyMs = 4000;

signals:
    void changed();
    /// Somebody else has moved a notebook.
    void movedByOthers(const QString& from, const QString& to);

private:
    NotesFolders();
    ~NotesFolders() override;
    void start();
    void take(const Found& found, bool namesOnly);

    QList<Folder> m_folders;
    bool m_known = false;
    QThreadPool m_pool;
    QTimer m_again;
    std::atomic_bool m_stop{false};
    bool m_running = false;
    int m_run = 0;            ///< What was looked for before setFolders() or hold() is outdated.
    int m_held = 0;
    int m_wanted = 0;         ///< 1: names, 2: all
};
