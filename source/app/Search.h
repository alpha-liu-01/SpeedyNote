#pragma once

// ============================================================================
// Search - Finding text in the notebook in use
// ============================================================================
// The search bar tells what to look for and shows count(); the scroll bar shows
// matches(). All matches are counted while the user types, in the background.
// next() and previous() go to one.
// ============================================================================

#include "../pdf/PdfSearchEngine.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>

class AppState;
class DocumentViewport;

class Search : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY counted)

public:
    explicit Search(AppState* app, QObject* parent = nullptr);
    ~Search() override;

    /// Counts and marks all matches, soon. A single letter is too little for that.
    Q_INVOKABLE void look(const QString& text, bool caseSensitive, bool wholeWord);
    Q_INVOKABLE void next(const QString& text, bool caseSensitive, bool wholeWord);
    Q_INVOKABLE void previous(const QString& text, bool caseSensitive, bool wholeWord);
    /// Shows the match a mark on the scroll bar stands for. @p y: on the page, 0 to 1,
    /// or less than 0 if unknown.
    void goTo(int page, qreal y, int match);
    /// The same for one of matches(), which may be on a canvas
    void show(const PdfSearchMatch& match);
    /// The user is done.
    Q_INVOKABLE void close();

    /// Returns when nothing is read from the notebook any more, so it can be changed.
    void stop();
    /// The same, and what was found is no longer true.
    void forget();
    /// After forget(): looks again if @p view is the one in use and there is something to look for.
    void again(const DocumentViewport* view);

    /// The view that was searched last
    DocumentViewport* view() const;
    /// In the whole notebook. -1: there is nothing to say about it.
    int count() const;
    /// All pages have been looked through
    bool isDone() const { return m_done; }
    /// By page
    const QHash<int, QVector<PdfSearchMatch>>& matches() const { return m_matches; }
    /// The match next() has gone to. -1: none
    int page() const { return m_now.currentPageIndex; }
    int match() const { return m_now.currentMatchIndex; }

signals:
    void counted();
    /// matches(), page() or match()
    void marksChanged();
    /// The match gone to is in a note. @p at: its sign, on the page or canvas
    void noteFound(int page, const QRectF& at);

private:
    struct Query {
        QString text;
        bool caseSensitive = false;
        bool wholeWord = false;
    };

    bool useView();
    void letGo();
    void scan();
    /// Where next() and previous() start from
    bool prepare(const Query& query, int& page, int& match);
    void found(const PdfSearchMatch& match, const QVector<PdfSearchMatch>& onPage);
    void setNow(int page, int match, const QVector<PdfSearchMatch>& onPage);
    void clearMatches();
    /// Handwriting was read meanwhile. What was found stays until it is known what there is now.
    void refresh();
    void takeFresh();

    AppState* m_app;
    QPointer<DocumentViewport> m_view;
    PdfSearchEngine m_engine;
    Query m_query;
    PdfSearchState m_now;
    QHash<int, QVector<PdfSearchMatch>> m_matches;
    int m_count = 0;
    bool m_done = false;
    bool m_isRefreshing = false;
    QHash<int, QVector<PdfSearchMatch>> m_fresh;  ///< Instead of m_matches, when they are complete
    QSet<int> m_readPages;
    QTimer m_readSoon;   ///< While somebody is writing
    QTimer m_scanSoon;   ///< While the user is typing
    QTimer m_marksSoon;  ///< While pages are coming in
};
