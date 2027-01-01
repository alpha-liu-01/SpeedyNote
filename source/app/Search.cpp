// ============================================================================
// Search - Implementation
// ============================================================================

#include "Search.h"

#include "AppState.h"

#include <algorithm>
#include <utility>

Search::Search(AppState* app, QObject* parent)
    : QObject(parent)
    , m_app(app)
{
    m_scanSoon.setSingleShot(true);
    m_scanSoon.setInterval(250);
    connect(&m_scanSoon, &QTimer::timeout, this, &Search::scan);
    m_marksSoon.setSingleShot(true);
    m_marksSoon.setInterval(200);
    connect(&m_marksSoon, &QTimer::timeout, this, [this] {
        emit counted();
        emit marksChanged();
    });

    m_readSoon.setSingleShot(true);
    m_readSoon.setInterval(1000);
    connect(&m_readSoon, &QTimer::timeout, this, &Search::refresh);

    connect(&m_engine, &PdfSearchEngine::matchFound, this, &Search::found);
    connect(&m_engine, &PdfSearchEngine::notFound, this, [this] {
        m_now.resetMatch();
        if (m_view) {
            m_view->clearSearchMatches();
        }
        emit counted();
    });
    connect(&m_engine, &PdfSearchEngine::pageScanned, this,
            [this](int page, const QVector<PdfSearchMatch>& matches) {
        if (m_isRefreshing) {
            m_fresh.insert(page, matches);
            return;
        }
        m_count += matches.size() - m_matches.value(page).size();  // in case a page comes twice
        m_matches.insert(page, matches);
        if (!m_marksSoon.isActive()) {
            m_marksSoon.start();  // thousands of pages come within a second
        }
    });
    connect(&m_engine, &PdfSearchEngine::scanComplete, this, [this](int total) {
        m_count = total;
        m_done = true;
        if (std::exchange(m_isRefreshing, false)) {
            takeFresh();
        }
        emit counted();
        m_marksSoon.stop();
        emit marksChanged();
    });

    connect(this, &Search::marksChanged, this, [this] {
        if (m_view) {
            m_view->update();
        }
    });
    // What was found may have moved
    m_app->follow(&DocumentViewport::textBoxLayoutCommitted, this, [this] { forget(); });
    m_app->follow(&DocumentViewport::inkWasRead, this, [this](int page) {
        if (m_view && m_view == m_app->view() && m_query.text.trimmed().size() >= 2) {
            m_readPages.insert(page);
            m_readSoon.start();
        }
    });
}

Search::~Search() { letGo(); }

DocumentViewport* Search::view() const
{
    return m_view;
}

int Search::count() const
{
    // One can be found before they are counted
    const bool foundOne = m_now.hasCurrentMatch() && m_now.searchText == m_query.text;
    if (m_query.text.trimmed().size() < 2 || (m_count <= 0 && foundOne)) {
        return -1;
    }
    return qMax(0, m_count);
}

bool Search::useView()
{
    DocumentViewport* view = m_app->view();
    if (!view || !view->document()) {
        return false;
    }
    if (m_view != view) {
        letGo();
        m_view = view;
        view->setMatchesOfPage([this](int page) { return m_matches.value(page); });
    }
    m_engine.setDocument(view->document());
    m_engine.setLegacyLayoutZoom(view->zoomLevel());
    return true;
}

/// The view shows nothing of it any more.
void Search::letGo()
{
    if (m_view) {
        m_view->setMatchesOfPage({});
        m_view->clearSearchMatches();
    }
}

// ===== All matches =====

void Search::look(const QString& text, bool caseSensitive, bool wholeWord)
{
    m_query = {text, caseSensitive, wholeWord};
    if (text.trimmed().size() >= 2) {
        m_scanSoon.start();
        return;
    }
    m_engine.cancelScan();
    clearMatches();
    emit counted();
    emit marksChanged();
}

void Search::scan()
{
    if (!useView()) {
        return;
    }
    clearMatches();
    emit marksChanged();
    m_engine.scanAllPages(m_query.text, m_query.caseSensitive, m_query.wholeWord,
                          m_view->document()->isEdgeless() ? 0 : m_view->currentPageIndex());
}

void Search::clearMatches()
{
    m_scanSoon.stop();
    m_marksSoon.stop();
    m_readSoon.stop();
    m_readPages.clear();
    m_isRefreshing = false;
    m_fresh.clear();
    m_matches.clear();
    m_count = 0;
    m_done = false;
}

void Search::refresh()
{
    const QSet<int> pages = std::exchange(m_readPages, {});
    if (!m_view || m_view != m_app->view() || !useView()) {
        return;
    }
    m_engine.cancelAndWait();
    for (const int page : pages) {
        m_engine.forgetPage(page);
    }
    m_fresh.clear();
    m_isRefreshing = true;
    m_engine.scanAllPages(m_query.text, m_query.caseSensitive, m_query.wholeWord,
                          m_view->document()->isEdgeless() ? 0 : m_view->currentPageIndex());
}

void Search::takeFresh()
{
    m_matches = std::exchange(m_fresh, {});
    if (!m_view || !m_now.hasCurrentMatch()) {
        return;
    }
    // The one gone to is still that one, if it is where it was. Tiles may have other numbers now
    const QVector<PdfSearchMatch>& before = m_now.currentPageMatches;
    const auto was = std::find_if(before.cbegin(), before.cend(), [this](const PdfSearchMatch& match) { return match.matchIndex == m_now.currentMatchIndex; });
    const PdfSearchMatch* now = nullptr;
    for (auto it = m_matches.cbegin(); was != before.cend() && !now && it != m_matches.cend(); ++it) {
        if (it.key() != m_now.currentPageIndex && !was->onTile()) {
            continue;
        }
        for (const PdfSearchMatch& match : *it) {
            if (match.source == was->source && match.tileX == was->tileX && match.tileY == was->tileY
                && (match.boundingRect.center() - was->boundingRect.center()).manhattanLength() < 4) {
                now = &match;
                break;
            }
        }
    }
    const int page = now ? now->pageIndex : m_now.currentPageIndex;
    const QVector<PdfSearchMatch> onPage = m_matches.value(page);
    const int index = now ? now->matchIndex : -1;
    m_now.currentPageIndex = page;
    m_now.currentMatchIndex = index;
    m_now.currentPageMatches = onPage;
    const auto shown = std::find_if(onPage.cbegin(), onPage.cend(), [index](const PdfSearchMatch& match) { return match.matchIndex == index; });
    m_view->setSearchMatches(onPage, shown == onPage.cend() ? -1 : int(shown - onPage.cbegin()), page);
}

// ===== One of them =====

bool Search::prepare(const Query& query, int& page, int& match)
{
    const DocumentViewport* before = m_view;
    if (!useView()) {
        return false;
    }
    m_query = query;
    if (m_view == before && m_now.hasCurrentMatch() && m_now.searchText == query.text) {
        page = m_now.currentPageIndex;
        match = m_now.currentMatchIndex;
    } else {
        page = m_view->document()->isEdgeless() ? 0 : m_view->currentPageIndex();
        match = -1;
        m_now.clear();
    }
    m_now.searchText = query.text;
    return true;
}

void Search::next(const QString& text, bool caseSensitive, bool wholeWord)
{
    int page = 0;
    int match = -1;
    if (prepare({text, caseSensitive, wholeWord}, page, match)) {
        m_engine.findNext(text, caseSensitive, wholeWord, page, match);
    }
}

void Search::previous(const QString& text, bool caseSensitive, bool wholeWord)
{
    int page = 0;
    int match = -1;
    if (prepare({text, caseSensitive, wholeWord}, page, match)) {
        m_engine.findPrev(text, caseSensitive, wholeWord, page, match);
    }
}

void Search::found(const PdfSearchMatch& match, const QVector<PdfSearchMatch>& onPage)
{
    if (!m_view || !m_view->document()) {
        return;
    }
    if (match.onTile()) {
        const QPointF tile(qreal(match.tileX) * Document::EDGELESS_TILE_SIZE,
                           qreal(match.tileY) * Document::EDGELESS_TILE_SIZE);
        m_view->navigateToEdgelessPosition(match.tileX, match.tileY, tile + match.boundingRect.center());
    } else {
        // To the match, not to the top of its page, and only if it can't be seen yet
        const qreal y = m_view->searchMatchPageYFraction(match);
        if (y < 0.0) {
            m_view->scrollToPage(match.pageIndex);
        } else if (!m_view->isPagePositionVisible(match.pageIndex, y)) {
            m_view->scrollToPositionOnPage(match.pageIndex, QPointF(-1.0, y));
        }
    }
    setNow(match.pageIndex, match.matchIndex, onPage);
}

void Search::show(const PdfSearchMatch& match)
{
    if (m_view) {
        m_now.searchText = m_query.text;  // next() goes on from here
        found(match, m_matches.value(match.pageIndex));
    }
}

void Search::goTo(int page, qreal y, int match)
{
    if (!m_view) {
        return;
    }
    if (y < 0.0) {
        m_view->scrollToPage(page);
    } else {
        m_view->scrollToPositionOnPage(page, QPointF(-1.0, y));
    }
    m_now.searchText = m_query.text;  // next() goes on from here
    setNow(page, match, m_matches.value(page));
}

void Search::setNow(int page, int match, const QVector<PdfSearchMatch>& onPage)
{
    m_now.currentPageIndex = page;
    m_now.currentMatchIndex = match;
    m_now.currentPageMatches = onPage;
    const auto it = std::find_if(onPage.begin(), onPage.end(),
                                 [match](const PdfSearchMatch& other) { return other.matchIndex == match; });
    m_view->setSearchMatches(onPage, it == onPage.end() ? -1 : int(it - onPage.begin()), page);
    if (it != onPage.end() && it->source == PdfSearchMatch::Note) {
        emit noteFound(page, it->boundingRect);
    } else if (it != onPage.end() && it->source == PdfSearchMatch::NoteTile) {
        emit noteFound(page, it->boundingRect.translated(QPointF(it->tileX, it->tileY) * Document::EDGELESS_TILE_SIZE));
    }
    emit counted();
    emit marksChanged();
}

// ===== The end =====

void Search::close()
{
    m_engine.cancel();
    m_engine.cancelScan();
    m_engine.clearCache();
    clearMatches();
    m_query = {};
    m_now.clear();
    letGo();
    emit counted();
    emit marksChanged();
    m_view = nullptr;
}

void Search::stop()
{
    m_engine.cancelAndWait();
}

void Search::forget()
{
    m_engine.cancelAndWait();
    m_engine.clearCache();
    clearMatches();
    m_now.resetMatch();
    if (m_view) {
        m_view->clearSearchMatches();
    }
    emit marksChanged();
}

void Search::again(const DocumentViewport* view)
{
    if (view && view == m_app->view() && m_query.text.trimmed().size() >= 2) {
        m_scanSoon.start();
    }
}
