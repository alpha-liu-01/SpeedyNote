#pragma once

// ============================================================================
// HeadingsModel - `Headings` in QML: bookmarks, and the outline of the notebook's PDFs (3.1)
// ============================================================================
// A line for each, as they can be seen now: what is folded away isn't in the list. Each is
//   id, text, depth, number (of the page, 0: it isn't in the notebook), more (has parts),
//   open, kind ("bookmark", "pdf": the name of one of several, or "heading"), slot (which
//   PDF, for its colour; -1 if there is only one)
//
// Read when somebody looks for the first time: a PDF may have thousands of headings.
// What is folded is remembered as long as the notebook is open.
// ============================================================================

#include "SteadyList.h"

#include <QColor>
#include <QHash>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QSet>
#include <QString>

class AppState;
class Document;
class PagesModel;
struct PdfOutlineItem;

class HeadingsModel final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QAbstractListModel* lines READ lines CONSTANT)
    /// There is something to show. Known only once somebody looks
    Q_PROPERTY(bool any READ any NOTIFY changed)
    /// Which line the page in use belongs to, or -1
    Q_PROPERTY(int now READ now NOTIFY nowChanged)
    /// They are seen, and have to be right.
    Q_PROPERTY(bool shown READ isShown NOTIFY changed)
    /// The user looks at them rather than at the pages. Kept for each notebook.
    Q_PROPERTY(bool chosen READ isChosen WRITE setChosen NOTIFY chosenChanged)

public:
    HeadingsModel(AppState* app, PagesModel* pages, QObject* parent);

    QAbstractListModel* lines() { return &m_lines; }
    bool any() const { return !m_items.isEmpty() || m_hasBookmarks; }
    int now() const { return m_now; }
    bool isShown() const { return m_shown > 0; }
    /// Each list that is there says so, and when it goes: the sidebar and the overview may both have one.
    Q_INVOKABLE void show(bool on);
    bool isChosen() const { return m_chosen.contains(notebook()); }
    void setChosen(bool chosen);
    /// Of a PDF, if there are several
    Q_INVOKABLE static QColor colorOf(int slot, bool dark);

    Q_INVOKABLE void go(int line);
    Q_INVOKABLE void toggle(int line);
    /// Other PDFs, or another notebook: they are read again.
    void forget();

signals:
    void changed();
    void nowChanged();
    void chosenChanged();

private:
    struct Item {
        QString id;
        QString text;
        QString source;
        int page = -1;        ///< In the PDF
        QPointF at;           ///< On that page, or -1
        int depth = 0;
        int next = 0;         ///< The first item that isn't inside this one
        int slot = -1;
        bool open = false;
        bool isPdf = false;
    };
    QString notebook() const;
    void take(const QVector<PdfOutlineItem>& items, int depth, const QString& path, bool several, int slot);
    void read();
    void update();
    void findNow();
    int pageOf(const Item& item) const;

    AppState* m_app;
    PagesModel* m_pages;
    QList<Item> m_items;            ///< All of them, each before what is inside it
    QPointer<QObject> m_of;         ///< The session they are of
    bool m_read = false;
    int m_shown = 0;
    bool m_hasBookmarks = false;
    int m_now = -1;
    SteadyMaps m_lines;
    QList<int> m_at;                ///< For each line, its item, or -1 for a bookmark
    QSet<QString> m_chosen;         ///< Notebooks
    QHash<QString, QSet<QString>> m_turned;  ///< By notebook: those not as they are at first
};
