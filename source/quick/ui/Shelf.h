#pragma once

// ============================================================================
// Shelf - `Shelf` in QML: what the user does with notebooks and folders (beta1 2.4 to 2.9)
// ============================================================================
// Renaming, moving, copying, deleting, marks, import and export. What happens on the disk
// is done by NotebookMover and DeletedNotebooks, one thing after the other in a thread of
// its own. Notebooks that are open are the exception: on the same disk they are moved at
// once, as nothing may read or write their files meanwhile.
//
// Nothing asks beforehand if it can be taken back. What is deleted is only hidden as long
// as "Undo" can be seen.
//
// Places are named as in LibraryModel ("folder:<path>"), notebooks by their path.
// ============================================================================

#include "../../core/NotebookLibrary.h"
#include "../../library/NotebookMover.h"

#include <QHash>
#include <QObject>
#include <QStringList>
#include <QThreadPool>
#include <QVariantList>

#include <functional>
#include <memory>

class AppWindow;
class LibraryModel;
class QTemporaryDir;
class Talk;

class Shelf final : public QObject
{
    Q_OBJECT
    /// What was deleted is in the system's recycle bin, not in the launcher
    Q_PROPERTY(bool hasBin READ hasBin CONSTANT)
    /// The user has a file manager, and can choose folders
    Q_PROPERTY(bool hasFiles READ hasFiles CONSTANT)
    /// A system save picker, in addition to the share sheet
    Q_PROPERTY(bool canSaveExports READ canSaveExports CONSTANT)
    /// The notes folders: `path`, `name`, `there`, `main`
    Q_PROPERTY(QVariantList roots READ roots NOTIFY rootsChanged)
    /// Where notebooks are that are in no notes folder, see OldPlaces.qml: `id`, `name`, `about`,
    /// `books`, `count`, `own`, `on` (moving is a good idea), `stays` (it can become a notes folder)
    Q_PROPERTY(QVariantList oldPlaces READ oldPlaces NOTIFY oldPlacesChanged)

public:
    Shelf(AppWindow* window, LibraryModel* library, Talk* talk, QObject* parent);
    ~Shelf() override;

    static bool hasBin();
    static bool hasFiles();
    static bool canSaveExports();
    /// Only where the user has files. @p then not if they cancel
    static void chooseFolder(QObject* context, const QString& title, const QString& from, std::function<void(const QString& folder)> then);

    // ===== Notebooks =====

    Q_INVOKABLE void rename(const QString& path);
    /// @p place: a folder
    Q_INVOKABLE void moveTo(const QStringList& paths, const QString& place);
    Q_INVOKABLE void duplicate(const QStringList& paths);
    /// Somewhere else. The user goes on in the original.
    Q_INVOKABLE void saveCopy(const QString& path);
    Q_INVOKABLE void remove(const QStringList& paths);
    Q_INVOKABLE void toggleMark(const QStringList& paths, int mark);
    Q_INVOKABLE void nameMark(int mark);
    Q_INVOKABLE void newCategory(const QStringList& paths);
    Q_INVOKABLE void setCategory(const QStringList& paths, const QString& name);
    Q_INVOKABLE void setRating(const QStringList& paths, int stars);
    Q_INVOKABLE void showFile(const QString& path);

    // ----- "Deleted" -----
    Q_INVOKABLE void putBack(const QStringList& paths);
    /// Asks first. @p paths empty: all of them
    Q_INVOKABLE void removeForGood(const QStringList& paths);

    // ===== Folders =====

    /// @p place: the folder it is made in; the first notes folder if it is none. @p move: these go into it at once.
    Q_INVOKABLE void newFolder(const QString& place, const QStringList& move = {});
    Q_INVOKABLE void renameFolder(const QString& place);
    Q_INVOKABLE void removeFolder(const QString& place);

    QVariantList roots() const;
    Q_INVOKABLE void addRoot();
    /// Its notebooks stay where they are, under "Other places".
    Q_INVOKABLE void dropRoot(const QString& path);
    /// New notebooks go there.
    Q_INVOKABLE void setMainRoot(const QString& path);

    // ===== Notebooks of 1.x =====

    QVariantList oldPlaces() const;
    /// @p move and @p stay: ids of oldPlaces()
    Q_INVOKABLE void settle(const QStringList& move, const QStringList& stay);

    // ===== In and out =====

    /// Notebooks, packages and PDFs
    Q_INVOKABLE void openFiles();
    void import(const QStringList& packages, bool temporary);
    /// @p how: `kind`, `range`, `save` (use the system picker instead of sharing)
    Q_INVOKABLE void give(const QStringList& paths, const QVariantMap& how);
    /// `canvas`: one of them is a canvas. `pages`: one of them has pages. `count`: how many, if it is only one
    Q_INVOKABLE QVariantMap about(const QStringList& paths) const;
    /// Such as "3-7, 12". Also if it is empty. @p count: 0 if nobody knows
    Q_INVOKABLE static bool isRange(const QString& text, int count);
    /// The copy for SpeedyNote 1.x that the app keeps. Empty: there is none, or the user can get at it.
    Q_INVOKABLE QString oldCopyOf(const QString& path) const;

    /// It can't be opened just now.
    bool isMoving(const QString& path) const;
    /// What was going on ends, and what is deleted goes. Before the app does.
    void finish();
    /// "Deleted", without those that have been there long enough
    void readDeleted();

signals:
    void rootsChanged();
    void oldPlacesChanged();

private:
    friend class LauncherTests;
    friend class NotebookPageTests;
    struct Wanted {
        QString from;
        QString folder;
        QString name;     ///< What the user typed. Empty: as it is
        QString to;       ///< This, if nothing is there. Empty: up to the names that are free
    };
    struct Done {
        QHash<QString, QString> moved;   ///< From, to
        QStringList problems;            ///< For the user
        bool stopped = false;
        int count() const { return int(moved.size()); }
    };
    using Then = std::function<void(const Done&)>;

    /// @p work in the thread, @p then here
    template <typename Work, typename After>
    void inBackground(QThreadPool& pool, Work work, After then);
    std::shared_ptr<NotebookMover::Progress> newProgress();
    /// The same for what moves, adds or deletes notebooks
    template <typename Work, typename After>
    void changeFiles(Work work, After then);
    void moveSeveral(const QList<Wanted>& wanted, const QString& text, Then then);
    void moveSaved(const QList<Wanted>& wanted, const QString& text, Then then);
    void moveClosed(const QList<Wanted>& wanted, const QString& text, std::shared_ptr<Done> done, Then then);
    void tellProblems(const QString& title, const QStringList& problems);
    void throwAway(const QList<NotebookInfo>& books, const QString& folder);
    void removeNow(const QList<NotebookInfo>& books, const QString& folder);
    /// @p what: "\"Physics\"", or "3 notebooks"
    QString named(const QStringList& paths) const;
    QString wrongFolderName(const QString& parent, const QString& name, const QString& now = {}) const;
    void duplicateSaved(const QStringList& paths);
    void copySaved(const QString& path, const QString& name, const QString& to);
    void renameSaved(const QString& path, const QString& to);
    void giveSaved(const QStringList& paths, const QVariantMap& how);
    void write(const QStringList& paths, const QVariantMap& how, const QString& output,
               std::shared_ptr<QTemporaryDir> staging = {});
    /// PDFs that notebooks besides @p without use
    static QSet<QString> pdfsBeside(const QStringList& without);

    AppWindow* m_window;
    LibraryModel* m_library;
    Talk* m_talk;
    QThreadPool m_disk;       ///< One thing after the other
    QThreadPool m_exports;    ///< Beside it, as they take long
    QList<std::shared_ptr<NotebookMover::Progress>> m_going;
    QStringList m_moving;     ///< Closed ones on their way to another folder
    std::shared_ptr<std::atomic_bool> m_stopExport;
};
