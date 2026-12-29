// ============================================================================
// FindModel - Implementation
// ============================================================================

#include "FindModel.h"

#include "PagesModel.h"
#include "../../app/AppState.h"
#include "../../app/Search.h"

#include <algorithm>

FindModel::FindModel(AppState* app, PagesModel* pages, QObject* parent)
    : SteadyList(parent)
    , m_app(app)
    , m_search(new Search(app, this))
{
    connect(m_search, &Search::counted, this, &FindModel::counted);
    connect(m_search, &Search::marksChanged, this, [this] {
        take();
        emit counted();
        emit marksChanged();
    });
    connect(app, &AppState::viewChanged, this, [this] {
        m_search->close();
        setOpen(false);
    });
    // Pages are told apart by their number here, and that is another one now
    connect(pages, &PagesModel::listChanged, this, [this] {
        if (m_open && m_search->view() && m_search->view() == m_app->view()) {
            m_search->forget();
            m_search->again(m_app->view());
        }
    });
}

QHash<int, QByteArray> FindModel::roleNames() const
{
    return {{NumberRole, "number"}, {FoundRole, "found"}, {AroundRole, "around"}, {NowRole, "now"}};
}

QVariant FindModel::data(const QModelIndex& index, int role) const
{
    const int page = m_pages.value(index.row(), -1);
    const auto there = m_search->matches().constFind(page);
    if (page < 0 || there == m_search->matches().cend()) {
        return {};
    }
    switch (role) {
    case NumberRole:
        return m_app->isPaged() ? page + 1 : 0;
    case FoundRole:
        return int(there->size());
    case AroundRole: {
        const auto first = std::find_if(there->cbegin(), there->cend(), [](const PdfSearchMatch& m) { return !m.around.isEmpty(); });
        return first == there->cend() ? QString() : first->around;
    }
    case NowRole:
        return page == m_now;
    default:
        return {};
    }
}

void FindModel::take()
{
    QList<int> pages = m_search->matches().keys();
    pages.removeIf([this](int page) { return m_search->matches().value(page).isEmpty(); });
    std::sort(pages.begin(), pages.end());
    m_now = m_search->page();
    become(m_pages, pages, [](int a, int b) { return a == b; });
}

void FindModel::setOpen(bool open)
{
    if (m_open == open) {
        return;
    }
    m_open = open;
    if (open) {
        look();  // for what was searched the last time
    } else {
        m_search->close();
    }
    emit openChanged();
}

void FindModel::look()
{
    if (m_open) {
        m_search->look(m_text, m_exact, m_words);
        emit counted();
    }
}

void FindModel::setText(const QString& text)
{
    if (m_text != text) {
        m_text = text;
        emit queryChanged();
        look();
    }
}

void FindModel::setExact(bool exact)
{
    if (m_exact != exact) {
        m_exact = exact;
        emit queryChanged();
        look();
    }
}

void FindModel::setWords(bool words)
{
    if (m_words != words) {
        m_words = words;
        emit queryChanged();
        look();
    }
}

int FindModel::count() const { return m_open ? m_search->count() : -1; }

bool FindModel::isBusy() const { return m_open && m_text.trimmed().size() >= 2 && !m_search->isDone(); }

int FindModel::at() const
{
    if (m_search->page() < 0) {
        return 0;
    }
    int before = 0;
    for (const int page : m_pages) {
        const QVector<PdfSearchMatch> matches = m_search->matches().value(page);
        if (page == m_search->page()) {
            const auto now = std::find_if(matches.cbegin(), matches.cend(),
                                          [this](const PdfSearchMatch& match) { return match.matchIndex == m_search->match(); });
            return before + int(now - matches.cbegin()) + 1;
        }
        before += int(matches.size());
    }
    return 0;
}

void FindModel::next()
{
    if (m_open && !m_text.trimmed().isEmpty()) {
        m_search->next(m_text, m_exact, m_words);
    }
}

void FindModel::previous()
{
    if (m_open && !m_text.trimmed().isEmpty()) {
        m_search->previous(m_text, m_exact, m_words);
    }
}

void FindModel::go(int row)
{
    const int page = m_pages.value(row, -1);
    const QVector<PdfSearchMatch> matches = m_search->matches().value(page);
    if (!matches.isEmpty()) {
        m_search->show(matches.first());
    }
}

void FindModel::goTo(int page, qreal y, int match) { m_search->goTo(page, y, match); }
