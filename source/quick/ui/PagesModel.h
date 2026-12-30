#pragma once

// ============================================================================
// PagesModel - `Pages` in QML: the pages of the notebook in use (beta1 3.1, 3.2)
// ============================================================================
// What the sidebar and the overview show, and what is done with pages: one or several at
// once. All of it can be undone in the normal way.
//
// Pages are remembered by their UUID, so those that are chosen stay chosen when others
// come or go. Nothing here loads a page, and what is done for a stroke doesn't depend on
// how many pages there are.
// ============================================================================

#include "SteadyList.h"

#include <QHash>
#include <QMetaObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

#include <functional>
#include <memory>

class AppState;
class AppWindow;
class Document;
class DocumentSession;
class PagePictures;
class Talk;
struct DocumentChange;

class PagesModel final : public SteadyList
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY listChanged)
    /// The tallest page, in widths. All places in the grid are as high as this one's.
    Q_PROPERTY(qreal tallest READ tallest NOTIFY listChanged)
    Q_PROPERTY(bool canChange READ canChange NOTIFY notebookChanged)
    Q_PROPERTY(bool picking READ isPicking NOTIFY pickedChanged)
    Q_PROPERTY(int picked READ pickedCount NOTIFY pickedChanged)
    /// Where chosen pages can be copied to: `id`, `name`, `open`
    Q_PROPERTY(QVariantList targets READ targets NOTIFY targetsChanged)

public:
    enum Role { UuidRole = Qt::UserRole + 1, PictureRole, ShapeRole, PickedRole, NotesRole, BookmarkRole };

    PagesModel(AppWindow* window, AppState* app, Talk* talk, QObject* parent);
    ~PagesModel() override;

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : int(m_pages.size()); }
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return int(m_pages.size()); }
    qreal tallest() const { return m_tallest; }
    bool canChange() const;
    /// Null for a canvas
    const Document* notebook() const;

    // ===== Choosing. Numbers are from 1, as people count =====

    bool isPicking() const { return m_picking; }
    int pickedCount() const { return int(m_picked.size()); }
    Q_INVOKABLE void pick(int number);
    /// From the one picked last up to this one, too
    Q_INVOKABLE void pickUpTo(int number);
    Q_INVOKABLE void startPicking();
    Q_INVOKABLE void pickAll();
    Q_INVOKABLE void stopPicking();
    /// Asks for something like "3-7, 12"
    Q_INVOKABLE void pickRange();

    // ===== What is done with those that are chosen, or else with the page in use =====

    /// An empty one after this many pages
    Q_INVOKABLE void add(int after);
    /// Pages of a PDF, after this many
    Q_INVOKABLE void addFromPdf(int after);
    Q_INVOKABLE void remove();
    Q_INVOKABLE void duplicate();
    /// Behind this many pages, counted as they are now
    Q_INVOKABLE void move(int after);
    /// Only this one, if it isn't among those that are chosen
    Q_INVOKABLE void drag(int number, int after);
    /// @p target: an id from targets(). @p after: that many of its pages, -1: at the end
    Q_INVOKABLE void copyTo(const QString& target, int after);
    /// Dragged there; as drag() if this one isn't among those that are chosen
    Q_INVOKABLE void dragTo(int number, const QString& target, int after);
    /// As a PDF
    Q_INVOKABLE void give();

    /// A bookmark on them, or none any more
    Q_INVOKABLE void toggleBookmark();
    Q_INVOKABLE void nameBookmark(int number);
    bool hasBookmark(int number) const { return m_bookmarks.contains(m_pages.value(number - 1)); }
    /// By page
    QList<QPair<int, QString>> bookmarks() const;
    /// Indices of pages that have some
    QSet<int> withNotes() const;

    QVariantList targets() const;
    /// Of a target that is open, else 0
    Q_INVOKABLE int pagesOf(const QString& target) const;

    PagePictures& pictures() { return *m_pictures; }
    /// Its files are about to be moved, or it is closed.
    void leave(Document* notebook);
    /// The one in use, after another one or after leave()
    void useNotebook();
    /// They may look different: another PDF, light or dark
    void redraw();
    /// Says it, with a way back that is there as long as nothing else was done.
    void sayDone(const QString& text);

signals:
    void listChanged();
    void notebookChanged();
    void pickedChanged();
    void targetsChanged();
    void bookmarksChanged();
    /// Bookmarks or notes, on some page
    void signsChanged();

private:
    friend class NotebookPageTests;
    void changed(const DocumentChange& change);
    void readList();
    void readSigns();
    void takeChanges();
    /// Chosen, or the one in use. In order.
    QList<int> targetPages() const;
    void copy(const QList<int>& pages, const QString& target, int after);
    QString named(const QList<int>& pages) const;
    void goTo(int index);
    void emitFor(const QString& page, const QList<int>& roles = {});
    void importFrom(Document& source, const QStringList& pages, int at, const QString& told);

    AppWindow* m_window;
    AppState* m_app;
    Talk* m_talk;
    PagePictures* m_pictures;
    QPointer<DocumentSession> m_session;
    QMetaObject::Connection m_following;

    QList<QString> m_pages;
    qreal m_tallest = 1.3;
    QSet<QString> m_picked;
    QString m_lastPicked;
    bool m_picking = false;

    QSet<QString> m_withNotes;
    QHash<QString, QString> m_bookmarks;
    QHash<QString, int> m_versions;  ///< Of the pictures, for those that have changed
    int m_look = 0;                  ///< Of all of them
    QSet<QString> m_changed;         ///< Since the last time
    QTimer m_takeChanges;
    QTimer m_useSoon;                 ///< Another notebook is in use, the pen is still writing
};
