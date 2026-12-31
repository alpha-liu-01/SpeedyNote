#pragma once

// ============================================================================
// LibraryModel - `Library` in QML: what the launcher shows (beta1 2.5)
// ============================================================================
// The notebooks of one place, and beside them the places: folders, marks. What is done with
// them is in Shelf.
//
// A place is one of
//     recent, all        other: not in a notes folder       deleted: see DeletedNotebooks
//     folder:<path>      mark:<1 to 7>                      label:<name>, a starred folder of 1.x
//     category:<name>    rating:<1 to 5>
//     folders, marks     lists of these, where there is no room for them at the side
//
// Everything here comes from NotebookLibrary and NotesFolders, which have it in memory. The
// disk isn't asked, so two thousand notebooks are as fast as twenty.
// ============================================================================

#include "CoverMaker.h"
#include "SteadyList.h"

#include "../../core/NotebookLibrary.h"
#include "../../library/DeletedNotebooks.h"
#include "../../library/NotesFolders.h"

#include <QCollator>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QVariantList>

class LibraryModel final : public SteadyList
{
    Q_OBJECT
    Q_PROPERTY(QString place READ place WRITE setPlace NOTIFY placeChanged)
    /// What is searched for. Looks everywhere, whatever the place.
    Q_PROPERTY(QString text READ text WRITE setText NOTIFY placeChanged)
    Q_PROPERTY(QString title READ title NOTIFY placesChanged)
    Q_PROPERTY(bool inFolder READ isInFolder NOTIFY placeChanged)
    /// The folder, and before it those it is in: `id` and `name`
    Q_PROPERTY(QVariantList way READ way NOTIFY placesChanged)
    /// Folders that are shown as tiles above the notebooks: `id`, `name`, `count`, `there`
    Q_PROPERTY(QAbstractItemModel* inside READ inside CONSTANT)
    Q_PROPERTY(int insideCount READ insideCount NOTIFY placesChanged)
    /// All folders as a tree, without what is in closed ones: as above, and `depth`, `more`, `open`
    Q_PROPERTY(QAbstractItemModel* tree READ tree CONSTANT)
    /// With everything open, and the notes folders themselves. To choose one.
    Q_PROPERTY(QAbstractItemModel* wholeTree READ wholeTree CONSTANT)
    Q_PROPERTY(bool hasFolders READ hasFolders NOTIFY placesChanged)
    /// The marks in use: `mark`, `id`, `name`, `count`
    Q_PROPERTY(QAbstractItemModel* marks READ marks CONSTANT)
    Q_PROPERTY(bool hasMarks READ hasMarks NOTIFY placesChanged)
    Q_PROPERTY(bool hasCategories READ hasCategories NOTIFY placesChanged)
    Q_PROPERTY(QVariantList categories READ categories NOTIFY placesChanged)
    Q_PROPERTY(QAbstractItemModel* ratings READ ratings CONSTANT)
    Q_PROPERTY(bool hasRatings READ hasRatings NOTIFY placesChanged)
    /// How many notebooks are in no notes folder
    Q_PROPERTY(int others READ others NOTIFY placesChanged)
    Q_PROPERTY(int deleted READ deletedCount NOTIFY placesChanged)

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    /// Nothing is looked up while nobody sees it.
    Q_PROPERTY(bool shown READ isShown WRITE setShown NOTIFY shownChanged)
    /// "date" or "name"
    Q_PROPERTY(QString sort READ sort WRITE setSort NOTIFY lookChanged)
    Q_PROPERTY(bool asList READ isList WRITE setList NOTIFY lookChanged)

    /// Several are being chosen
    Q_PROPERTY(bool picking READ isPicking NOTIFY pickedChanged)
    Q_PROPERTY(QStringList picked READ picked NOTIFY pickedChanged)

public:
    enum Roles {
        PathRole = Qt::UserRole + 1, NameRole, DateRole, PagesRole, KindRole, MarksRole, CoverRole, PickedRole,
        LeftRole,   ///< Days until it goes for good, or -1
        CategoryRole, RatingRole,
    };
    static constexpr int kRecent = 30;

    explicit LibraryModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : count(); }
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // ===== Where =====

    QString place() const { return m_place; }
    void setPlace(const QString& place);
    QString text() const { return m_text; }
    void setText(const QString& text);
    QString title() const;
    bool isInFolder() const { return !folderOf(m_place).isEmpty(); }
    /// The path in the name of a place. Empty: it is no folder.
    static QString folderOf(const QString& place);
    static QString placeOf(const QString& folder) { return QStringLiteral("folder:") + folder; }
    /// Where new notebooks go: the folder that is shown, or the first notes folder
    QString newPlace() const;
    /// One place up. False if there is none. @p byLists: folders and marks have a page of their own
    Q_INVOKABLE bool up(bool byLists = false);
    Q_INVOKABLE void toggleFolder(const QString& id);

    QVariantList way() const;
    QAbstractItemModel* inside() { return &m_inside; }
    int insideCount() const { return m_inside.rowCount(); }
    QAbstractItemModel* tree() { return &m_tree; }
    QAbstractItemModel* wholeTree() { return &m_wholeTree; }
    bool hasFolders() const { return m_tree.rowCount() > 0; }
    QAbstractItemModel* marks() { return &m_marks; }
    bool hasMarks() const { return m_marks.rowCount() > 0; }
    bool hasCategories() const { return m_hasCategories; }
    QVariantList categories() const;
    QAbstractItemModel* ratings() { return &m_ratings; }
    bool hasRatings() const { return m_ratings.rowCount() > 0; }
    int others() const { return m_others; }
    int deletedCount() const { return int(m_deleted.size()); }

    static bool isNoFolder(const NotesFolders::Folder& folder);
    static QString nameOfFolder(const NotesFolders::Folder& folder);
    Q_INVOKABLE static QString markName(int mark);
    void setMarkName(int mark, const QString& name);

    // ===== The notebooks =====

    int count() const { return int(m_books.size()); }
    bool isShown() const { return m_shown; }
    void setShown(bool shown);
    QString sort() const;
    void setSort(const QString& sort);
    bool isList() const;
    void setList(bool on);

    /// The marks that all of these have
    Q_INVOKABLE QVariantList marksOf(const QStringList& paths) const;
    /// Shared values for batch editing. A mixed rating is -1.
    Q_INVOKABLE QVariantMap classificationOf(const QStringList& paths) const;

    /// They are about to go: nobody sees them any more. @p folders: with everything in them
    void hide(const QStringList& paths, const QStringList& folders = {});
    void unhide(const QStringList& paths, const QStringList& folders = {});
    void setDeleted(const QList<DeletedNotebooks::Entry>& deleted);
    const QList<DeletedNotebooks::Entry>& deletedOnes() const { return m_deleted; }

    // ===== Several at once =====

    bool isPicking() const { return !m_picked.isEmpty(); }
    /// As they are shown
    QStringList picked() const;
    Q_INVOKABLE void pick(const QString& path);
    Q_INVOKABLE void pickAll();
    Q_INVOKABLE void stopPicking();

signals:
    void placeChanged();
    /// Folders, marks, and how many notebooks they have
    void placesChanged();
    void countChanged();
    void shownChanged();
    void lookChanged();
    void pickedChanged();
    /// Somewhere else: the view begins at the top
    void wentElsewhere();

private:
    void changed();
    void coverChanged(const QString& path);
    void read(bool elsewhere = false);
    void readPlaces();
    void sort(QList<NotebookInfo>& books) const;
    QList<NotebookInfo> booksOf(const QString& place) const;
    QList<NotebookInfo> found() const;
    void sortByName(QList<NotebookInfo>& books) const;
    void sortStrings(QStringList& names) const;
    bool isHidden(const NotebookInfo& book) const;
    /// Of the folder that a notebook is in. Looked up once for each folder.
    const QString& homeOf(const NotebookInfo& book) const;
    void openUpTo(const QString& folder);

    QList<NotebookInfo> m_books;
    QString m_place = QStringLiteral("recent");
    QString m_text;
    bool m_shown = false;
    bool m_old = true;                ///< Something has changed since read()

    SteadyMaps m_inside{this};
    SteadyMaps m_tree{this};
    SteadyMaps m_wholeTree{this};
    SteadyMaps m_marks{this};
    SteadyMaps m_ratings{this};
    bool m_hasCategories = false;
    QSet<QString> m_openFolders;      ///< Keys (NotesFolders::key)
    int m_others = 0;
    QList<DeletedNotebooks::Entry> m_deleted;

    QSet<QString> m_hidden;
    QStringList m_hiddenFolders;
    bool isGoing(const QString& folder) const;
    QSet<QString> m_picked;
    CoverMaker m_maker;
    QHash<QString, int> m_covers;     ///< How often the picture of a notebook has changed

    mutable QHash<QString, QString> m_homes;                 ///< By folder: its key, or nothing if it is no notes folder
    mutable QHash<QString, QCollatorSortKey> m_sortKeys;     ///< Making them is what takes long
    QCollator m_byName;
};
