// ============================================================================
// ScrollModel - Implementation
// ============================================================================

#include "ScrollModel.h"

#include "FindModel.h"
#include "PagesModel.h"
#include "../../app/AppState.h"
#include "../../app/Search.h"
#include "../../app/Settings.h"
#include "../../core/Document.h"
#include "../../core/DocumentViewport.h"

#include <QInputDevice>

#include <algorithm>

namespace {

constexpr int kSoonMs = 120;
/// More matches than this: one mark for each page
constexpr int kMostMatches = 2000;
/// Marks closer than this are one, in pixels
constexpr qreal kTogether = 4.0;

const char* const kKinds[] = {"match", "bookmark", "note", "link"};

} // namespace

ScrollModel::ScrollModel(AppState* app, PagesModel* pages, FindModel* find, QObject* parent)
    : QObject(parent)
    , m_app(app)
    , m_pages(pages)
    , m_find(find)
{
    m_soon.setSingleShot(true);
    m_soon.setInterval(kSoonMs);
    connect(&m_soon, &QTimer::timeout, this, &ScrollModel::collect);
    const auto soon = [this] { m_soon.start(); };
    app->follow(&DocumentViewport::panChanged, this, [this] { look(); });
    app->follow(&DocumentViewport::zoomChanged, this, [this] { look(); });
    app->follow(&DocumentViewport::pageLayoutChanged, this, [this, soon] {
        look();
        soon();
    });
    app->follow(&DocumentViewport::linkObjectListMayHaveChanged, this, soon);
    connect(app, &AppState::viewChanged, this, [this] {
        m_marks.clear();
        m_bands.clear();
        look();
        show();
        collect();
    });
    connect(pages, &PagesModel::listChanged, this, [this, soon] {
        look();
        soon();
    });
    connect(pages, &PagesModel::signsChanged, this, soon);
    connect(pages, &PagesModel::bookmarksChanged, this, soon);
    connect(find, &FindModel::marksChanged, this, soon);
    connect(find, &FindModel::openChanged, this, soon);
    Settings::instance().onChange(Option::scrollBarPinned, this, [this] { emit staysChanged(); });
}

bool ScrollModel::stays()
{
    // With a keyboard there is a mouse, and people who look for a bar
    const QList<const QInputDevice*> devices = QInputDevice::devices();
    const bool keyboard = std::any_of(devices.cbegin(), devices.cend(), [](const QInputDevice* device) {
        return device && device->type() == QInputDevice::DeviceType::Keyboard;
    });
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return Settings::get(Option::scrollBarPinned, false);
#else
    return Settings::get(Option::scrollBarPinned, keyboard);
#endif
}

void ScrollModel::look()
{
    const DocumentViewport* view = m_app->isPaged() ? m_app->view() : nullptr;
    const bool down = !view || view->flowAxis() == Qt::Vertical;
    const ScrollFractions at = view ? view->scrollFractions() : ScrollFractions();
    const ScrollFractions part = view ? view->scrollHandles() : ScrollFractions();
    const qreal along = down ? at.vertical : at.horizontal, across = down ? at.horizontal : at.vertical;
    const qreal alongPart = view ? (down ? part.vertical : part.horizontal) : 1.0;
    const qreal acrossPart = view ? (down ? part.horizontal : part.vertical) : 1.0;
    if (down != m_down) {
        m_down = down;
        emit downChanged();
    }
    if (along != m_along || across != m_across || alongPart != m_alongPart || acrossPart != m_acrossPart) {
        m_along = along;
        m_across = across;
        m_alongPart = alongPart;
        m_acrossPart = acrossPart;
        emit moved();
    }
}

void ScrollModel::collect()
{
    m_soon.stop();
    const DocumentViewport* view = m_app->isPaged() ? m_app->view() : nullptr;
    const Document* notebook = m_app->notebook();
    if (view && notebook != m_pages->notebook()) {
        return;  // the other pane is in use
    }
    m_marks.clear();
    m_bands.clear();
    if (view && notebook) {
        const auto add = [this, view](int page, int kind) {
            if (const qreal at = view->pageTrackFraction(page); at >= 0.0) {
                m_marks.append({at, kind, page});
            }
        };
        if (m_find->isOpen()) {
            const Search& search = m_find->search();
            const auto& found = search.matches();
            const bool all = search.count() <= kMostMatches;
            for (auto it = found.cbegin(); it != found.cend(); ++it) {
                const qreal begin = view->pageTrackFraction(it.key()), end = view->pageTrackFraction(it.key() + 1);
                if (it->isEmpty() || begin < 0.0) {
                    continue;
                }
                const qreal height = end >= 0.0 ? end - begin : 0.0;  // below 0 from right to left
                for (const PdfSearchMatch& match : it.value()) {
                    const qreal y = qMax(0.0, view->searchMatchPageYFraction(match));
                    const bool now = it.key() == search.page() && (!all || match.matchIndex == search.match());
                    m_marks.append({begin + (m_down ? y : 0.5) * height, 0, it.key(), y, match.matchIndex, now});
                    if (!all) {
                        break;
                    }
                }
            }
        }
        for (const auto& [page, name] : m_pages->bookmarks()) {
            add(page, 1);
        }
        const QSet<int> notes = m_pages->withNotes();
        for (const int page : notes) {
            add(page, 2);
        }
        const QVector<Document::PageLinkMarker> links = notebook->pageLinkMarkers();
        for (const Document::PageLinkMarker& link : links) {
            if (!notes.contains(link.pageIndex)) {
                add(link.pageIndex, 3);
            }
        }
        std::stable_sort(m_marks.begin(), m_marks.end(), [](const Mark& a, const Mark& b) { return a.at < b.at; });

        if (const QVector<Document::SourceRun> runs = notebook->sourceRuns(); runs.size() > 1) {
            for (const Document::SourceRun& run : runs) {
                const qreal a = view->pageTrackFraction(run.firstPage), b = view->pageTrackFraction(run.lastPage + 1);
                if (a >= 0.0 && b >= 0.0) {
                    m_bands.append(QVariantMap{{QStringLiteral("from"), qMin(a, b)}, {QStringLiteral("to"), qMax(a, b)},
                                               {QStringLiteral("slot"), run.slot}});
                }
            }
        }
    }
    show();
}

void ScrollModel::setLength(qreal length)
{
    if (m_length != length) {
        m_length = length;
        emit lengthChanged();
        show();
    }
}

void ScrollModel::show()
{
    m_merged.clear();
    m_shown.clear();
    const qreal together = kTogether / qMax<qreal>(1.0, m_length);
    for (const Mark& mark : std::as_const(m_marks)) {
        if (!m_merged.isEmpty() && mark.at - m_merged.last().at < together) {
            Mark& last = m_merged.last();
            if (mark.now || (!last.now && mark.kind < last.kind)) {
                const qreal at = last.at;  // or a row of them would never end
                last = mark;
                last.at = at;
            }
            continue;
        }
        m_merged.append(mark);
    }
    for (const Mark& mark : std::as_const(m_merged)) {
        m_shown.append(QVariantMap{{QStringLiteral("at"), mark.at}, {QStringLiteral("kind"), QLatin1String(kKinds[mark.kind])},
                                   {QStringLiteral("now"), mark.now}});
    }
    emit marksChanged();
}

void ScrollModel::goAlong(qreal at)
{
    if (m_app->isPaged()) {
        m_down ? m_app->view()->setVerticalScrollFraction(qBound(0.0, at, 1.0))
               : m_app->view()->setHorizontalScrollFraction(qBound(0.0, at, 1.0));
    }
}

void ScrollModel::goAcross(qreal at)
{
    if (m_app->isPaged()) {
        m_down ? m_app->view()->setHorizontalScrollFraction(qBound(0.0, at, 1.0))
               : m_app->view()->setVerticalScrollFraction(qBound(0.0, at, 1.0));
    }
}

void ScrollModel::tapped(qreal at, qreal reach)
{
    const Mark* best = nullptr;
    for (const Mark& mark : std::as_const(m_merged)) {
        if (const qreal away = qAbs(mark.at - at); away <= reach && (!best || away < qAbs(best->at - at))) {
            best = &mark;
        }
    }
    if (!m_app->isPaged()) {
        return;
    }
    if (!best) {
        const qreal rest = 1.0 - m_alongPart;
        const qreal screen = rest > 0.0 ? m_alongPart / rest : 0.0;
        goAlong(m_along + (at < m_along * rest ? -screen : screen));
    } else if (best->match >= 0) {
        m_find->goTo(best->page, best->y, best->match);
    } else {
        m_app->view()->scrollToPage(best->page);
    }
}
