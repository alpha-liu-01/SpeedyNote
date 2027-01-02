#include "Remake.h"

#include "AppState.h"
#include "Ocr.h"
#include "Settings.h"
#include "../core/DocumentViewport.h"
#include "../core/Page.h"
#include "../ocr/InkLineFinder.h"
#include "../text/HandFonts.h"

#include <QScopedValueRollback>
#include <QThreadPool>

#include <algorithm>
#include <cmath>
#include <set>

namespace {

constexpr int kPenMs = 250;      // until it is looked whether the pen is up
constexpr int kMostTiles = 24;   // of a canvas at a time, as in InkReader

/// Tiles that touch each other, in groups that aren't too large
QList<QVector<Document::TileCoord>> groupsOf(const QVector<Document::TileCoord>& all)
{
    std::set<Document::TileCoord> left(all.cbegin(), all.cend());
    QList<QVector<Document::TileCoord>> groups;
    while (!left.empty()) {
        QVector<Document::TileCoord> group{*left.begin()};
        left.erase(left.begin());
        for (qsizetype i = 0; i < group.size(); ++i) {
            const auto [x, y] = group[i];
            for (int dx = -1; dx <= 1; ++dx) {
                for (int dy = -1; dy <= 1; ++dy) {
                    if (const auto other = left.find({x + dx, y + dy}); other != left.end()) {
                        group.append(*other);
                        left.erase(other);
                    }
                }
            }
        }
        if (group.size() <= kMostTiles) {
            groups.append(group);
            continue;
        }
        std::map<std::pair<int, int>, QVector<Document::TileCoord>> squares;
        for (const auto& [x, y] : std::as_const(group)) {
            squares[{int(std::floor(x / 4.0)), int(std::floor(y / 4.0))}].append({x, y});
        }
        for (const auto& [at, tiles] : squares) {
            groups.append(tiles);
        }
    }
    return groups;
}

} // namespace

Remake::Remake(AppState* app, Ocr* ocr, QObject* parent)
    : QObject(parent)
    , m_app(app)
    , m_ocr(ocr)
{
    connect(m_ocr, &Ocr::looked, this, [this](int number, const QVector<InkReader::Wanted>&, int, const QString& failure) { looked(number, failure); });
    connect(m_app, &AppState::viewChanged, this, [this] {
        if (m_try && m_try->view != m_app->view()) {
            endTry();
        }
        m_last.reset();
        followSession();
        emit changed();
    });
    m_app->follow(&DocumentViewport::currentPageChanged, this, [this] {
        if (m_last && m_app->page() != m_last->page) {
            m_last.reset();
            emit changed();
        }
    });
    m_later.setSingleShot(true);
    m_later.setInterval(kPenMs);
    connect(&m_later, &QTimer::timeout, this, &Remake::nextUnit);
    followSession();
}

Remake::~Remake() = default;

QString Remake::handFont()
{
    const QString chosen = Settings::get(Option::handFont);
    return !chosen.isEmpty() && HandFonts::own().contains(chosen) ? chosen : HandFonts::family();
}

Document* Remake::notebook() const { return m_app->notebook(); }

void Remake::followSession()
{
    DocumentSession* const session = m_app->view() ? m_app->view()->session() : nullptr;
    if (session == m_followed) {
        return;
    }
    if (m_followed) {
        disconnect(m_followed, nullptr, this, nullptr);
    }
    m_followed = session;
    if (session) {
        connect(session, &DocumentSession::changed, this, [this] { noteChange(); });
        connect(session, &DocumentSession::goingOnChanged, this, &Remake::progressChanged);
    }
    emit progressChanged();
}

// ============================================================================
// A selection or a page
// ============================================================================

Remake::Where Remake::whereOf(What what) const
{
    Where where;
    DocumentViewport* const view = m_app->view();
    Document* const notebook = m_app->notebook();
    if (!view || !notebook) {
        return where;
    }
    if (what == Selection) {
        const DocumentViewport::InkChosen chosen = view->chosenInk();
        where.page = chosen.page;
        where.tiles = chosen.tiles;
        where.only = chosen.strokes;
        for (const InsertedObject* object : view->selectedObjects()) {
            where.only.insert(object->id);
        }
        if (where.only.isEmpty()) {
            return where;
        }
        if (notebook->isEdgeless() ? where.tiles.isEmpty() : where.page < 0) {  // only objects
            where.page = notebook->isEdgeless() ? -1 : m_app->page();
            where.tiles = notebook->isEdgeless() ? view->visibleTiles() : QVector<Document::TileCoord>();
        }
        return where;
    }
    if (!notebook->isEdgeless()) {
        where.page = m_app->page();
        return where;
    }
    where.tiles = view->visibleTiles();
    // A line that begins here goes on over there
    for (const Document::TileCoord& tile : view->visibleTiles()) {
        const ::Page* page = notebook->isTileLoaded(tile) ? notebook->getTile(tile.first, tile.second) : nullptr;
        for (const InkText::Tile& other : page ? page->inkText.with : QVector<InkText::Tile>()) {
            if (!where.tiles.contains(other)) {
                where.tiles.append(other);
            }
        }
    }
    return where;
}

bool Remake::isRemade(What what) const
{
    const Document* const notebook = m_app->notebook();
    if (!notebook) {
        return false;
    }
    const Where where = whereOf(what);
    return (what != Selection || !where.only.isEmpty()) && InkRemake::isRemade(*notebook, where);
}

void Remake::begin(Kind kind, What what)
{
    Document* const notebook = m_app->notebook();
    DocumentViewport* const view = m_app->view();
    if (!notebook || !view || !view->session() || notebook->isReadOnly() || m_run || view->session()->goingOn() >= 0) {
        return;
    }
    endTry();
    if (what == All) {
        beginAll(kind);
        return;
    }
    Where where;
    if (what == Selection) {
        const DocumentViewport::InkChosen chosen = view->takeChosen();
        if (chosen.strokes.isEmpty()) {
            return;
        }
        where.page = chosen.page;
        where.tiles = chosen.tiles;
        where.only = chosen.strokes;
    } else {
        where = whereOf(what);
    }
    if (kind == Back) {
        const std::optional<UndoAction> action = InkRemake::asWritten(*notebook, where);
        if (!action) {
            emit told(tr("This is the ink as it was written."), nullptr);
            return;
        }
        {
            const QScopedValueRollback<bool> mine(m_isChanging, true);
            view->perform(*action);
        }
        m_last.reset();
        emit changed();
        emit told(tr("This is your ink again."), undoOf(view));
        return;
    }
    m_try.emplace();
    m_try->kind = kind;
    m_try->view = view;
    m_try->where = where;
    m_try->state = view->session()->historyState();
    m_last.reset();
    if (kind == Tidy) {
        m_try->ink = InkRemake::inkAt(*notebook, where);
        calculate();
    } else {
        // It has to be read first. What was read before costs nothing
        if (!m_ocr->mayBeAvailable()) {
            m_try.reset();
            emit told(tr("There is no handwriting recognition on this device."), nullptr);
            return;
        }
        m_try->look = m_ocr->look(notebook->sessionId(), where.page >= 0 ? notebook->pageUuidAt(where.page) : QString(), where.tiles, where.only);
    }
    emit changed();
}

void Remake::looked(int number, const QString& failure)
{
    if (m_try && m_try->look == number) {
        m_try->look = 0;
        if (!failure.isEmpty() || !isStill()) {
            m_try.reset();
            emit told(tr("The handwriting could not be read."), nullptr);
            emit changed();
            return;
        }
        m_try->ink = InkRemake::inkAt(*notebook(), m_try->where);
        calculate();
    } else if (m_run && m_run->look == number) {
        m_run->look = 0;
        const auto session = m_run->session.lock();
        Document* const notebook = session ? session->document() : nullptr;
        if (!notebook || !failure.isEmpty()) {
            unitIsDone({});
            return;
        }
        Where where = m_run->units[m_run->next - 1];
        if (!notebook->isEdgeless()) {
            where.page = notebook->pageIndexByUuid(m_run->pages[m_run->next - 1]);
        }
        unitIsDone(InkRemake::asText(*notebook, InkRemake::inkAt(*notebook, where, m_run->steps->changedSince), letters() == QLatin1String("hand") ? handFont() : Settings::get(Option::textFont), &m_run->formulas));
    }
}

void Remake::tidyElsewhere(const InkRemake::Ink& ink, int strength, std::function<void(QVector<QVector<QPointF>>)> then)
{
    QPointer<Remake> me(this);
    QThreadPool::globalInstance()->start([me, strokes = ink.strokes, paper = ink.paper, strength, then = std::move(then)] {
        InkLineFinder finder;
        QVector<QVector<QPointF>> to = InkTidy::tidied(strokes, paper, InkTidy::Strength(strength), finder);
        QMetaObject::invokeMethod(qApp, [me, to = std::move(to), then] {
            if (me) {
                then(to);
            }
        }, Qt::QueuedConnection);
    });
}

void Remake::calculate()
{
    m_try->waits = true;
    m_try->job = ++m_jobs;
    if (m_try->kind == Text) {
        m_try->formulas = 0;
        apply(InkRemake::asText(*notebook(), m_try->ink, letters() == QLatin1String("hand") ? handFont() : Settings::get(Option::textFont), &m_try->formulas));
        return;
    }
    tidyElsewhere(m_try->ink, m_try->strength, [this, job = m_try->job](const QVector<QVector<QPointF>>& to) {
        if (m_try && m_try->job == job) {
            apply(m_try->view && notebook() ? InkRemake::tidied(*notebook(), m_try->ink, to) : std::nullopt);
        }
    });
}

bool Remake::isStill() const
{
    return m_try && m_try->view && m_try->view == m_app->view() && m_try->view->session() && m_try->view->session()->historyState() == m_try->state;
}

void Remake::takeBack()
{
    if (m_try->isApplied) {
        const QScopedValueRollback<bool> mine(m_isChanging, true);
        m_try->view->undo();
        m_try->isApplied = false;
        m_try->state = m_try->view->session()->historyState();
    }
}

void Remake::apply(const std::optional<UndoAction>& action)
{
    if (!isStill()) {
        endTry();
        return;
    }
    takeBack();
    m_try->waits = false;
    if (action) {
        const QScopedValueRollback<bool> mine(m_isChanging, true);
        m_try->view->perform(*action);
        m_try->isApplied = true;
        m_try->state = m_try->view->session()->historyState();
    } else if (m_try->kind == Text) {
        const What what = m_try->where.only.isEmpty() ? Page : Selection;
        const bool areFormulas = m_try->formulas > 0;
        m_try.reset();
        if (areFormulas) {
            emit leftFormulas(what, false);
        } else {
            emit told(tr("No handwriting was recognized."), nullptr);
        }
    }
    emit changed();
}

void Remake::setStrength(int strength)
{
    if (!m_try || m_try->kind != Tidy || m_try->strength == strength) {
        return;
    }
    m_try->strength = strength;
    if (!isStill()) {
        endTry();
    } else {
        calculate();
    }
    emit changed();
}

QString Remake::letters() const { return Settings::get(Option::madeTextFont); }

void Remake::setLetters(const QString& letters)
{
    if (letters == this->letters()) {
        return;
    }
    Settings::set(Option::madeTextFont, letters);
    if (m_try && m_try->kind == Text && !m_try->waits) {
        if (!isStill()) {
            endTry();
        } else {
            // (with the ink, which is what the text is made of)
            takeBack();
            calculate();
        }
    }
    emit changed();
}

void Remake::remember()
{
    m_last = Last{m_try->view, m_try->state, m_app->page()};
}

void Remake::done()
{
    if (!m_try) {
        return;
    }
    if (m_try->isApplied && isStill()) {
        remember();
        const Kind kind = m_try->kind;
        const What what = m_try->where.only.isEmpty() ? Page : Selection;
        const bool areFormulas = m_try->formulas > 0;
        m_try.reset();
        // (the way back stays on the page, see RemakeBar)
        if (areFormulas) {
            emit leftFormulas(what, true);
        } else if (kind == Text) {
            emit told(tr("Now it is text. Tap it to write in it."), nullptr);
        }
    } else {
        m_try.reset();
    }
    emit changed();
}

void Remake::cancel()
{
    if (!m_try) {
        return;
    }
    if (isStill()) {
        takeBack();
    }
    m_try.reset();
    emit changed();
}

std::function<void()> Remake::undoOf(DocumentViewport* view) const
{
    return [view = QPointer<DocumentViewport>(view), state = view->session()->historyState()] {
        if (view && view->session() && view->session()->historyState() == state) {
            view->undo();
        }
    };
}

void Remake::endTry()
{
    if (m_try) {
        m_try.reset();
        emit changed();
    }
}

void Remake::goBack()
{
    if (m_last && m_last->view && m_last->view == m_app->view() && m_last->view->session()->historyState() == m_last->state) {
        const QScopedValueRollback<bool> mine(m_isChanging, true);
        m_last->view->undo();
    }
    m_last.reset();
    emit changed();
}

void Remake::noteChange()
{
    // (told of each page while it is being changed: the history is only right afterwards)
    if (m_isChanging || (!m_try && !m_last)) {
        return;
    }
    QMetaObject::invokeMethod(this, [this] {
        if (m_try && !isStill()) {
            endTry();
        }
        if (m_last && (!m_last->view || !m_last->view->session() || m_last->view->session()->historyState() != m_last->state)) {
            m_last.reset();
            emit changed();
        }
    }, Qt::QueuedConnection);
}

// ============================================================================
// A whole notebook
// ============================================================================

void Remake::beginAll(Kind kind)
{
    Document* const notebook = m_app->notebook();
    if (kind == Text && !m_ocr->mayBeAvailable()) {
        emit told(tr("There is no handwriting recognition on this device."), nullptr);
        return;
    }
    Run run;
    run.kind = kind;
    run.notebook = notebook->sessionId();
    run.session = m_app->view()->session()->weak_from_this();
    if (notebook->isEdgeless()) {
        const auto groups = groupsOf(notebook->allKnownTileCoords());
        for (const QVector<Document::TileCoord>& group : groups) {
            Where where;
            where.tiles = group;
            run.units.append(where);
        }
    } else {
        for (int i = 0; i < notebook->pageCount(); ++i) {
            if (notebook->isPageLoaded(i) || notebook->pageNeedsFile(i)) {  // the others are PDF pages with nothing on them
                run.units.append(Where());
                run.pages.append(notebook->pageUuidAt(i));
            }
        }
    }
    {
        const QScopedValueRollback<bool> mine(m_isChanging, true);
        run.steps = m_app->view()->session()->beginAll();
    }
    m_last.reset();
    m_run = run;
    emit changed();
    emit progressChanged();
    nextUnit();
}

void Remake::nextUnit()
{
    if (!m_run || m_run->isBusy) {
        return;
    }
    const auto session = m_run->session.lock();
    Document* const notebook = session ? session->document() : nullptr;
    if (!notebook || m_run->steps->isClosed || m_run->next >= m_run->units.size()) {
        endRun();
        return;
    }
    if (m_app->view() && m_app->view()->isInUse()) {
        m_later.start();
        return;
    }
    const int number = m_run->next++;
    m_run->isBusy = true;
    Where where = m_run->units[number];
    if (notebook->isEdgeless()) {
        for (const Document::TileCoord& tile : std::as_const(where.tiles)) {
            if (!notebook->isTileLoaded(tile)) {
                session->isPassing(tile);
            }
        }
    } else {
        where.page = notebook->pageIndexByUuid(m_run->pages[number]);
        if (where.page < 0) {
            unitIsDone({});  // deleted meanwhile
            return;
        }
        if (!notebook->isPageLoaded(where.page)) {
            session->isPassing(where.page);
        }
    }
    const QSet<QString>& without = m_run->steps->changedSince;
    if (m_run->kind == Back) {
        unitIsDone(InkRemake::asWritten(*notebook, where, without));
    } else if (m_run->kind == Text) {
        m_run->look = m_ocr->look(m_run->notebook, notebook->isEdgeless() ? QString() : m_run->pages[number], where.tiles, {});
    } else {
        const InkRemake::Ink ink = InkRemake::inkAt(*notebook, where, without);
        m_run->job = ++m_jobs;
        const quint64 state = session->historyState();
        tidyElsewhere(ink, InkTidy::Even, [this, job = m_run->job, ink, state](const QVector<QVector<QPointF>>& to) {
            if (!m_run || m_run->job != job) {
                return;
            }
            const auto session = m_run->session.lock();
            if (!session || !session->document()) {
                endRun();
                return;
            }
            if (session->historyState() != state) {
                // Somebody has written or moved a page meanwhile: once more
                --m_run->next;
                m_run->isBusy = false;
                m_later.start();
                return;
            }
            unitIsDone(InkRemake::tidied(*session->document(), ink, to));
        });
    }
}

void Remake::unitIsDone(const std::optional<UndoAction>& action)
{
    const auto session = m_run->session.lock();
    if (action && session && session->document()) {
        const QScopedValueRollback<bool> mine(m_isChanging, true);
        if (session->addToAll(m_run->steps, *action)) {
            ++m_run->changed;
            if (session->document()->isEdgeless()) {
                // What goes on in the next group isn't done twice
                for (const UndoAction::StrokeSegment& segment : action->addedSegments) {
                    m_run->steps->changedSince.insert(segment.stroke.id);
                }
            }
        } else if (!m_run->steps->isClosed) {
            emit told(tr("There isn't enough room on this device to go on."), nullptr);
            endRun();
            return;
        }
    }
    if (session && session->document()) {
        session->letGo(false);
    }
    m_run->isBusy = false;
    emit progressChanged();
    QMetaObject::invokeMethod(this, &Remake::nextUnit, Qt::QueuedConnection);
}

void Remake::stop()
{
    endRun();
}

void Remake::endRun()
{
    if (!m_run) {
        return;
    }
    const Run run = *m_run;
    m_run.reset();
    m_later.stop();
    const auto session = run.session.lock();
    const bool wasUndone = run.steps->isClosed;
    if (session && session->document()) {
        const QScopedValueRollback<bool> mine(m_isChanging, true);
        session->endAll(run.steps);
    }
    emit progressChanged();
    emit changed();
    if (wasUndone || !session || !session->document()) {
        return;
    }
    if (run.formulas > 0) {
        emit leftFormulas(All, run.changed > 0);
        return;
    }
    if (run.changed == 0) {
        emit told(run.kind == Tidy ? tr("There is nothing to tidy up.") : run.kind == Text ? tr("No handwriting was recognized.") : tr("This is the ink as it was written."), nullptr);
        return;
    }
    const QString text = session->document()->isEdgeless()
        ? (run.kind == Tidy ? tr("Tidied up.") : run.kind == Text ? tr("Now it is text. Tap it to write in it.") : tr("This is your ink again."))
        : (run.kind == Tidy ? tr("%n page(s) tidied up.", nullptr, run.changed) : run.kind == Text ? tr("%n page(s) are text now.", nullptr, run.changed)
                                                                                                   : tr("%n page(s) are your ink again.", nullptr, run.changed));
    DocumentViewport* const view = m_app->view();
    emit told(text, view && view->session() == session.get() ? undoOf(view) : nullptr);
}

double Remake::progress() const
{
    if (m_run) {
        return m_run->units.isEmpty() ? 1 : double(m_run->next - (m_run->isBusy ? 1 : 0)) / double(m_run->units.size());
    }
    return m_followed ? m_followed->goingOn() : -1;
}

QString Remake::doing() const
{
    return !m_run ? tr("Taking it back") : m_run->kind == Tidy ? tr("Tidying up") : m_run->kind == Text ? tr("Making text") : tr("Back to your ink");
}
