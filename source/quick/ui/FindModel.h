#pragma once

// ============================================================================
// FindModel - `Find` in QML: searching in the notebook in use (beta1 3.4)
// ============================================================================
// The text, how it is searched, and the pages with results: `number`, `found` (how many),
// `around` (some text at the first), `now` (the match gone to is there).
//
// Search does the work, in the background, and marks what can be seen while the user
// types. Nothing moves until they ask for the next one or tap a result.
// ============================================================================

#include "SteadyList.h"

#include <QObject>
#include <QString>

class AppState;
class PagesModel;
class Search;

class FindModel final : public SteadyList
{
    Q_OBJECT
    /// The field for it can be seen.
    Q_PROPERTY(bool open READ isOpen WRITE setOpen NOTIFY openChanged)
    Q_PROPERTY(QString text READ text WRITE setText NOTIFY queryChanged)
    Q_PROPERTY(bool exact READ isExact WRITE setExact NOTIFY queryChanged)  ///< Large and small letters matter
    Q_PROPERTY(bool words READ isWords WRITE setWords NOTIFY queryChanged)  ///< Whole ones only
    /// All of them. -1: nothing to say yet
    Q_PROPERTY(int count READ count NOTIFY counted)
    /// Which of them the user is at, from 1. 0: none
    Q_PROPERTY(int at READ at NOTIFY counted)
    /// Not all pages have been looked through so far.
    Q_PROPERTY(bool busy READ isBusy NOTIFY counted)

public:
    enum Role { NumberRole = Qt::UserRole + 1, FoundRole, AroundRole, NowRole };

    FindModel(AppState* app, PagesModel* pages, QObject* parent);

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : int(m_pages.size()); }
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    bool isOpen() const { return m_open; }
    void setOpen(bool open);
    QString text() const { return m_text; }
    void setText(const QString& text);
    bool isExact() const { return m_exact; }
    void setExact(bool exact);
    bool isWords() const { return m_words; }
    void setWords(bool words);
    int count() const;
    int at() const;
    bool isBusy() const;

    Q_INVOKABLE void next();
    Q_INVOKABLE void previous();
    /// The first match on the page of a result
    Q_INVOKABLE void go(int row);
    /// A match by its page and number there, from a mark on the scroll bar
    void goTo(int page, qreal y, int match);

    Search& search() { return *m_search; }

signals:
    void openChanged();
    void queryChanged();
    void counted();
    /// For the marks on the scroll bar
    void marksChanged();

private:
    void look();
    void take();

    AppState* m_app;
    Search* m_search;
    bool m_open = false;
    QString m_text;
    bool m_exact = false;
    bool m_words = false;
    QList<int> m_pages;  ///< With matches, in order
    int m_now = -1;      ///< The page of the match gone to
};
