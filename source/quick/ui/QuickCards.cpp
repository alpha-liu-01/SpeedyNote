// ============================================================================
// QuickCards - Implementation
// ============================================================================

#include "QuickCards.h"

#include "AppWindow.h"
#include "FormFactor.h"
#include "NoteText.h"
#include "Pane.h"
#include "Talk.h"
#include "../CanvasItem.h"
#include "../WordEditor.h"
#include "../../app/AppState.h"
#include "../../app/Settings.h"
#include "../../core/DocumentSession.h"
#include "../../core/DocumentViewport.h"
#include "../../core/MarkdownNote.h"
#include "../../core/NewId.h"
#include "../../core/Page.h"
#include "../../core/ShortcutManager.h"
#include "../../objects/LinkObject.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

/// In units of the page, which are pixels at 100 %
constexpr qreal kCardWidth = 264.0;
constexpr qreal kBeside = 16.0;       ///< Between page and card, and after the card
constexpr qreal kGap = 10.0;
constexpr qreal kFolded = 38.0;       ///< Height of one that shows only a line
constexpr qreal kUnknown = 90.0;      ///< Until the card has said how high it is
constexpr int kKeepMs = 3000;         ///< After the last letter
constexpr int kHoverMs = 350;
constexpr int kArrivedMs = 1400;
constexpr int kAsideMs = 260;
constexpr int kMostBack = 30;

QString keyOf(const Document& notebook, const Annotations::Where& where)
{
    return notebook.isEdgeless() ? QStringLiteral("%1,%2").arg(where.tile.first).arg(where.tile.second) : where.page;
}

QString oneLine(const QString& text) { return text.simplified(); }

} // namespace

QuickCards::QuickCards(AppWindow* window, Pane* pane, AppState* app, FormFactor* form, Talk* talk, QObject* parent)
    : QObject(parent)
    , m_window(window)
    , m_pane(pane)
    , m_app(app)
    , m_form(form)
    , m_talk(talk)
{
    for (QTimer* timer : {&m_keepSoon, &m_lookSoon, &m_stackSoon, &m_again, &m_hover, &m_arrived.over}) {
        timer->setSingleShot(true);
    }
    m_keepSoon.setInterval(kKeepMs);
    m_hover.setInterval(kHoverMs);
    m_arrived.over.setInterval(kArrivedMs);
    m_again.setInterval(60);
    m_lookSoon.setInterval(120);
    m_stackSoon.setInterval(0);
    connect(&m_keepSoon, &QTimer::timeout, this, &QuickCards::keepWords);
    connect(&m_lookSoon, &QTimer::timeout, this, [this] {
        lookForPinned();  // undo and other devices pin cards, too
        look(true);
    });
    connect(&m_stackSoon, &QTimer::timeout, this, &QuickCards::stack);
    connect(&m_again, &QTimer::timeout, this, [this] { look(false); });
    connect(&m_arrived.over, &QTimer::timeout, this, &QuickCards::moved);
    m_aside.setDuration(kAsideMs);
    m_aside.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_aside, &QVariantAnimation::valueChanged, this, [this](const QVariant& pan) {
        if (view()) {
            view()->setPanOffset(pan.toPointF());
        }
    });
    connect(&m_hover, &QTimer::timeout, this, [this] {
        if (!m_hovers.isNull() && !m_open && m_canvas && !m_canvas->isWriting()) {
            openCard(m_hovers);
        }
    });
    connect(m_app, &AppState::viewChanged, this, &QuickCards::useView);
    connect(m_form, &FormFactor::changed, this, &QuickCards::applyBeside);
    m_app->follow(&DocumentViewport::documentIndexed, this, [this] { lookForPinned(); });
    // Notes on a hidden layer aren't seen either
    m_app->follow(&DocumentViewport::layersShownChanged, this, [this] {
        m_pinsOf.clear();
        look(true);
    });
    // The pages may be somewhere else now, although the view hasn't moved
    m_app->follow(&DocumentViewport::pageLayoutChanged, this, [this] {
        applyBeside();
        look(true);
    });
}

QuickCards::~QuickCards() { disconnect(m_following); }

QQuickItem* QuickCards::canvas() const { return m_canvas; }
DocumentViewport* QuickCards::view() const { return m_canvas ? &m_canvas->viewport() : nullptr; }
DocumentSession* QuickCards::session() const { return m_session; }
Document* QuickCards::notebook() const { return m_session ? m_session->document() : nullptr; }

qreal QuickCards::cardWidth() { return kCardWidth; }

// ============================================================================
// The canvas
// ============================================================================

void QuickCards::add(CanvasItem* canvas)
{
    canvas->taps.wants = [this, canvas](const QPointF& pos) { return canvas == m_canvas && wantsPress(pos); };
    canvas->taps.tap = [this, canvas](const QPointF& pos, bool finger) { return canvas == m_canvas && tapped(pos, finger); };
    connect(canvas, &CanvasItem::shownMoved, this, [this, canvas] {
        if (canvas == m_canvas) {
            follow();
        }
    });
    connect(canvas, &CanvasItem::pressed, this, [this, canvas] {
        m_hover.stop();
        m_aside.stop();
        m_closed = {};
        if (canvas == m_canvas && m_open) {
            m_closed = m_where;
            close();
        }
    });
    connect(canvas, &CanvasItem::penHovers, this, [this, canvas](const QPointF& at) {
        if (canvas == m_canvas) {
            hovered(at);
        }
    });
}

void QuickCards::remove(CanvasItem* canvas)
{
    canvas->taps = {};
    disconnect(canvas, nullptr, this, nullptr);
}

void QuickCards::useView()
{
    CanvasItem* const canvas = m_pane->canvas();
    if (canvas == m_canvas && canvas) {
        return;
    }
    close();
    stopWaiting();
    m_aside.stop();
    disconnect(m_following);
    m_canvas = canvas;
    m_session = canvas ? canvas->viewport().session() : nullptr;
    if (m_session) {
        m_following = connect(m_session, &DocumentSession::changed, this, &QuickCards::changed);
    }
    m_pinsOf.clear();
    m_seen.clear();
    m_stale.clear();
    m_heights.clear();
    m_back.clear();
    m_arrived.over.stop();
    lookForPinned();
    look(true);
    emit canvasChanged();
    emit backChanged();
    emit moved();
}

void QuickCards::leave(const CanvasItem* left)
{
    if (left && m_canvas == left) {
        close();
        stopWaiting();
        disconnect(m_following);
        m_session = nullptr;
        m_canvas = nullptr;
        m_pinsOf.clear();
        m_seen.clear();
        m_pinned.set({});
        emit canvasChanged();
    }
}

/// The view shows something else in this frame.
void QuickCards::follow()
{
    if (m_open && !m_pinned.maps().isEmpty()) {
        m_from = {};  // that one has moved on
    }
    look(false);
    if (!m_pinned.maps().isEmpty()) {
        NoteText::redrawSoon();
    }
    emit moved();
}

void QuickCards::changed(const DocumentChange& change)
{
    using Kind = DocumentChange::Kind;
    if (change.kind == Kind::Settings || change.onlyInk) {
        return;  // while one writes, nothing is read again
    }
    if (change.kind == Kind::PageList) {
        m_pinsOf.clear();
        m_seen.clear();
    } else if (Document* in = notebook()) {
        Where where;
        where.tile = change.tile;
        where.page = in->isEdgeless() ? QString() : in->pageUuidAt(change.page);
        m_stale.insert(keyOf(*in, where));
        if (m_open && m_writing.index < 0 && (change.origin != DocumentChange::Origin::View || change.view != view()->asSessionView())) {
            // Undone, or changed on another device
            QMetaObject::invokeMethod(this, &QuickCards::read, Qt::QueuedConnection);
        }
    }
    // While something is moved, this comes with every step
    m_lookSoon.start(change.origin == DocumentChange::Origin::View ? 120 : 0);
}

// ============================================================================
// Taps
// ============================================================================

std::optional<QuickCards::Where> QuickCards::whereOf(const LinkObject& link) const
{
    int page = -1;
    Where where;
    where.id = link.id;
    if (!view()->locateObjectContainer(link.id, page, where.tile)) {
        return std::nullopt;
    }
    where.page = notebook()->isEdgeless() ? QString() : notebook()->pageUuidAt(page);
    return where;
}

bool QuickCards::wantsPress(const QPointF& pos) const
{
    return !m_wanted.isEmpty() || (view() && notebook() && view()->linkForTap(pos, false));
}

bool QuickCards::tapped(const QPointF& pos, bool finger)
{
    if (!view() || !notebook()) {
        return false;
    }
    if (!m_wanted.isEmpty()) {
        placeChosen(pos);
        return true;
    }
    if (finger && view()->isTyping()) {
        return false;  // that ends with it
    }
    LinkObject* const link = view()->linkForTap(pos, finger);
    const std::optional<Where> where = link ? whereOf(*link) : std::nullopt;
    if (!where) {
        return false;
    }
    if (std::exchange(m_closed, {}) == *where) {
        return true;  // the press has closed it
    }
    const int things = link->filledSlotCount();
    if (things == 0 && !link->region.isEmpty() && !link->descriptionUserEdited) {
        // Only marked. What one can do with it is in the menu of what is selected
        if (notebook()->isReadOnly()) {
            return false;
        }
        view()->selectOnly(link);
        return true;
    }
    view()->putDownSelection();
    if (things == 1) {
        const auto one = std::find_if(link->linkSlots.cbegin(), link->linkSlots.cend(), [](const LinkSlot& s) { return !s.isEmpty(); });
        if (one->type == LinkSlot::Type::Url || one->type == LinkSlot::Type::Position) {
            m_where = *where;  // for the way back
            go({}, int(one - link->linkSlots.cbegin()));
            return true;
        }
    }
    openCard(*where);
    return true;
}

void QuickCards::hovered(const QPointF& scenePos)
{
    LinkObject* const link = m_open || !m_wanted.isEmpty() || m_canvas->isWriting() || !view() || !notebook()
        ? nullptr : view()->linkForTap(m_canvas->mapFromScene(scenePos), false);
    if (!link) {
        m_hovers = {};
        m_hover.stop();
    } else if (m_hovers.id != link->id) {
        m_hovers = whereOf(*link).value_or(Where());
        m_hover.start();
    }
}

// ----- A place that is wanted -----

void QuickCards::waitForPlace(const QString& what, std::function<void(const QPointF&, LinkObject*)> then)
{
    m_wanted = what;
    m_then = std::move(then);
    emit wantedChanged();
}

void QuickCards::stopWaiting()
{
    if (!m_wanted.isEmpty()) {
        m_wanted.clear();
        m_then = nullptr;
        emit wantedChanged();
    }
}

void QuickCards::placeChosen(const QPointF& pos)
{
    const QPointF at = view()->viewportToDocument(pos);
    if (!notebook()->isEdgeless() && view()->pageAtPoint(at) < 0) {
        m_talk->say(tr("Tap a place on a page."));
        return;
    }
    LinkObject* const there = view()->linkForTap(pos, true);
    const auto then = std::exchange(m_then, nullptr);
    m_wanted.clear();
    emit wantedChanged();
    then(at, there);
}

// ============================================================================
// The card that is open
// ============================================================================

QRectF QuickCards::sign() const
{
    if (!m_open || !view() || !notebook()) {
        return {};
    }
    QRectF at(m_newAt - QPointF(LinkObject::ICON_SIZE, LinkObject::ICON_SIZE) / 2.0, QSizeF(LinkObject::ICON_SIZE, LinkObject::ICON_SIZE));
    if (!m_where.isNull()) {
        const LinkObject* link = Annotations::findLoaded(*notebook(), m_where);
        const int page = notebook()->isEdgeless() ? 0 : notebook()->pageIndexByUuid(m_where.page);
        if (!link || page < 0) {
            return {};
        }
        at = link->shouldShowIcon() ? link->iconRect() : link->boundingRect();
        at.translate(Annotations::origin(m_where) + (notebook()->isEdgeless() ? QPointF() : view()->pagePosition(page)));
    }
    return QRectF((at.topLeft() - m_canvas->shownPan()) * m_canvas->shownZoom(), at.size() * m_canvas->shownZoom());
}

void QuickCards::openCard(const Where& where, const QRectF& from)
{
    close();
    m_hovers = {};
    m_where = where;
    m_from = from;
    m_open = true;
    read();
    emit moved();
}

/// Without a sign so far: that comes with the first thing.
void QuickCards::openNew(const QPointF& docPoint)
{
    close();
    m_where = {};
    m_newAt = docPoint;
    m_from = {};
    m_open = true;
    read();
    emit moved();
}

void QuickCards::close()
{
    m_hover.stop();
    if (!m_open) {
        return;
    }
    if (m_writing.index >= 0 && view()) {
        view()->commitInlineTextEdit();
    }
    m_open = false;
    m_from = {};
    m_card.clear();
    emit cardChanged();
    emit moved();
}

void QuickCards::openSelected()
{
    const LinkObject* link = view() ? view()->selectedLink() : nullptr;
    const std::optional<Where> where = link ? whereOf(*link) : std::nullopt;
    if (where) {
        view()->putDownSelection();
        openCard(*where);
    }
}

void QuickCards::openThing(int number)
{
    if (!m_open) {
        openSelected();
    }
    const QVariantMap thing = m_card.value(QStringLiteral("things")).toList().value(number).toMap();
    if (thing.value(QStringLiteral("kind")) == QLatin1String("note")) {
        emit writeNow(number);
    } else if (!thing.isEmpty()) {
        go({}, thing.value(QStringLiteral("index")).toInt());
    }
}

void QuickCards::openPinned(const QString& id, const QRectF& at)
{
    if (const Where where = whereOf(id); !where.isNull()) {
        openCard(where, at);
    }
}

void QuickCards::openAt(int page, const QRectF& at)
{
    if (!notebook()) {
        return;
    }
    Where where;
    Page* in = nullptr;
    if (notebook()->isEdgeless()) {
        where.tile = notebook()->tileCoordForPoint(at.center());
        in = notebook()->getTile(where.tile.first, where.tile.second);
    } else {
        where.page = notebook()->pageUuidAt(page);
        in = notebook()->page(page);
    }
    if (!in) {
        return;
    }
    for (const auto& object : in->objects) {
        const auto* link = dynamic_cast<const LinkObject*>(object.get());
        const QRectF there = link ? link->boundingRect().united(link->iconRect()).translated(Annotations::origin(where)) : QRectF();
        if (link && link->filledSlotCount() > 0 && there.intersects(at)) {
            where.id = link->id;
            openCard(where);
            return;
        }
    }
}

QVariantMap QuickCards::describe(const LinkObject& link) const
{
    Document& in = *notebook();
    QVariantList things;
    for (int i = 0; i < link.linkSlots.size(); ++i) {
        const LinkSlot& slot = link.linkSlots.at(i);
        QVariantMap thing{{QStringLiteral("index"), i}};
        const auto say = [&thing](const char* kind, const QString& text) {
            thing.insert(QStringLiteral("kind"), QLatin1String(kind));
            thing.insert(QStringLiteral("text"), text);
        };
        switch (slot.type) {
        case LinkSlot::Type::Empty:
            continue;
        case LinkSlot::Type::Markdown: {
            const MarkdownNote note = in.note(slot.markdownNoteId);
            say("note", note.content);
            thing.insert(QStringLiteral("note"), slot.markdownNoteId);
            thing.insert(QStringLiteral("gone"), !note.isValid());
            // It begins as the first words of the annotation, or with no words that say something
            const QString title = oneLine(note.title);
            const bool own = !title.isEmpty() && !oneLine(link.description).startsWith(title)
                && title != tr("Untitled Note") && title != QLatin1String("Untitled Note")
                && title != QCoreApplication::translate("DocumentViewport", "Untitled Note")
                && title != QCoreApplication::translate("MarkdownNote", "Untitled");
            thing.insert(QStringLiteral("title"), own ? title : QString());
            break;
        }
        case LinkSlot::Type::Url: {
            const QUrl url(slot.url);
            QString text = url.host().isEmpty() ? slot.url : url.host() + (url.path() == QLatin1String("/") ? QString() : url.path());
            say("link", text.startsWith(QLatin1String("www.")) ? text.mid(4) : text);
            thing.insert(QStringLiteral("address"), slot.url);
            break;
        }
        case LinkSlot::Type::Position: {
            const int page = slot.isEdgelessTarget ? -1 : in.pageIndexByUuid(slot.targetPageUuid);
            const bool gone = slot.isEdgelessTarget != in.isEdgeless() || (!slot.isEdgelessTarget && page < 0);
            say("place", gone ? tr("A page that is gone") : page >= 0 ? tr("Page %1").arg(page + 1) : tr("A place on the canvas"));
            thing.insert(QStringLiteral("gone"), gone);
            break;
        }
        case LinkSlot::Type::Unknown:
            say("other", tr("Something of a newer SpeedyNote"));
            break;
        }
        things.append(thing);
    }
    QColor color = link.region.isEmpty() ? link.iconColor : link.region.color;
    color.setAlpha(255);
    return {{QStringLiteral("id"), link.id},
            {QStringLiteral("words"), oneLine(link.description)},
            {QStringLiteral("named"), link.descriptionUserEdited},
            {QStringLiteral("color"), color},
            {QStringLiteral("marked"), !link.region.isEmpty()},
            {QStringLiteral("pinned"), link.pinned},
            {QStringLiteral("isNew"), false},
            {QStringLiteral("things"), things}};
}

/// What it shows, anew. Not while a note is being written: its text is in the editor.
void QuickCards::read()
{
    if (!m_open || !notebook() || m_writing.index >= 0) {
        return;
    }
    if (m_where.isNull()) {
        m_card = {{QStringLiteral("words"), QString()}, {QStringLiteral("named"), false}, {QStringLiteral("color"), QColor(253, 188, 75)},
                  {QStringLiteral("marked"), false}, {QStringLiteral("pinned"), false}, {QStringLiteral("isNew"), true},
                  {QStringLiteral("things"), QVariantList()}};
    } else if (const LinkObject* link = Annotations::find(*notebook(), m_where)) {
        m_card = describe(*link);
    } else {
        close();  // undone, for example
        return;
    }
    emit cardChanged();
}

QuickCards::Where QuickCards::whereOf(const QString& id) const
{
    if (id.isEmpty()) {
        return m_where;
    }
    for (const QList<Pin>& pins : m_pinsOf) {
        for (const Pin& pin : pins) {
            if (pin.where.id == id) {
                return pin.where;
            }
        }
    }
    return {};
}

// ===== What is in it =====

void QuickCards::attach(const LinkSlot& thing, const QVector<UndoAction::ChangedNote>& notes)
{
    if (!session()) {
        return;
    }
    if (!m_where.isNull()) {
        Annotations::attach(*session(), view()->asSessionView(), m_where, thing, notes);
        view()->update();
        look(true);
        return;
    }
    auto link = std::make_unique<LinkObject>();
    link->iconColor = QColor(100, 100, 100, 180);
    link->attach(thing);
    if (const LinkObject* made = view()->insertLink(std::move(link), m_newAt, notes)) {
        m_where = whereOf(*made).value_or(Where());
    }
}

void QuickCards::newNote()
{
    if (!view() || m_app->isReadOnly()) {
        return;
    }
    if (view()->hasTextSelection()) {
        if (LinkObject* marked = view()->highlightSelection()) {
            if (const std::optional<Where> where = whereOf(*marked)) {
                openCard(*where);
                emit writeNow(0);
            }
        }
        return;
    }
    if (const LinkObject* link = view()->selectedLink()) {
        const int things = link->filledSlotCount();
        openSelected();
        emit writeNow(things);
        return;
    }
    close();
    waitForPlace(tr("Tap where the note belongs"), [this](const QPointF& at, LinkObject* there) {
        const std::optional<Where> where = there ? whereOf(*there) : std::nullopt;
        where ? openCard(*where) : openNew(at);
        emit writeNow(where ? there->filledSlotCount() : 0);
    });
}

void QuickCards::highlight()
{
    if (view() && !m_app->isReadOnly()) {
        if (LinkObject* marked = view()->highlightSelection()) {
            view()->selectOnly(marked);
        }
    }
}

void QuickCards::askForAddress(const QString& now, std::function<void(const QString&)> then)
{
    m_talk->askForText(tr("Link"), tr("The address of a web page, or an e-mail address"), now,
                       [alive = QPointer<QuickCards>(this), then](int button, const QString& answer) {
        QString address = answer.trimmed();
        if (button < 0 || address.isEmpty() || !alive) {
            return;
        }
        if (!address.contains(QLatin1Char(':'))) {
            address.prepend(address.contains(QLatin1Char('@')) ? QStringLiteral("mailto:") : QStringLiteral("https://"));
        }
        then(address);
    }, nullptr, true);
}

void QuickCards::addLink()
{
    if (!m_open || m_app->isReadOnly()) {
        return;
    }
    m_writing.goesOn = true;
    view()->commitInlineTextEdit();
    m_writing.goesOn = false;
    askForAddress({}, [this](const QString& address) {
        if (!m_open || !session()) {
            return;
        }
        LinkSlot thing;
        thing.type = LinkSlot::Type::Url;
        thing.url = address;
        attach(thing);
        read();
    });
}

void QuickCards::addPlace()
{
    if (!m_open || m_app->isReadOnly()) {
        return;
    }
    m_writing.goesOn = true;
    view()->commitInlineTextEdit();
    m_writing.goesOn = false;
    const Where where = m_where;
    const QPointF newAt = m_newAt;
    Spot from = spot();
    close();
    waitForPlace(tr("Go to the place it should lead to, and tap it"), [this, where, newAt, from](const QPointF& at, LinkObject* there) {
        LinkSlot thing;
        thing.type = LinkSlot::Type::Position;
        if (there && there->id == where.id) {
            there = nullptr;  // rather this place than itself
        }
        thing.targetObjectId = there ? there->id : QString();
        if (notebook()->isEdgeless()) {
            const Document::TileCoord tile = notebook()->tileCoordForPoint(at);
            thing.isEdgelessTarget = true;
            thing.edgelessTileX = tile.first;
            thing.edgelessTileY = tile.second;
            thing.targetPosition = at;
        } else {
            const int page = view()->pageAtPoint(at);
            thing.targetPageUuid = notebook()->pageUuidAt(page);
            thing.targetPosition = at - view()->pagePosition(page);
        }
        m_back.append(from);
        goBack();  // to where the link is
        where.isNull() ? openNew(newAt) : openCard(where);
        attach(thing);
        read();
        m_talk->say(tr("The link is there."));
    });
}

void QuickCards::go(const QString& id, int index)
{
    const Where where = whereOf(id);
    const LinkObject* link = notebook() && !where.isNull() ? Annotations::find(*notebook(), where) : nullptr;
    const LinkSlot thing = link ? link->linkSlots.value(index) : LinkSlot();
    if (thing.type == LinkSlot::Type::Url) {
        QString address = thing.url.trimmed();
        if (QUrl(address).scheme().isEmpty()) {
            address.prepend(QStringLiteral("https://"));  // the old UI took them as they were typed
        }
        view()->openLink(address);
    } else if (thing.type == LinkSlot::Type::Position) {
        const Annotations::Target to = Annotations::target(*notebook(), thing);
        if (!to.exists) {
            m_talk->say(tr("The page it leads to is gone."));
            return;
        }
        goTo(to);
    }
}

void QuickCards::remove(int index)
{
    if (!m_open || !session() || m_app->isReadOnly()) {
        return;
    }
    view()->commitInlineTextEdit();
    if (const LinkObject* link = Annotations::find(*notebook(), m_where);
        link && link->region.isEmpty() && link->filledSlotCount() == 1 && !link->linkSlots.value(index).isEmpty()) {
        erase();  // a sign for nothing
        return;
    }
    if (Annotations::detach(*session(), view()->asSessionView(), m_where, index)) {
        view()->update();
        look(true);
        read();
    }
}

void QuickCards::change(int index)
{
    const LinkObject* link = m_open && notebook() && !m_app->isReadOnly() ? Annotations::find(*notebook(), m_where) : nullptr;
    const LinkSlot thing = link ? link->linkSlots.value(index) : LinkSlot();
    if (thing.type == LinkSlot::Type::Url) {
        askForAddress(thing.url, [this, where = m_where, index](const QString& address) {
            if (session()) {
                Annotations::change(*session(), view()->asSessionView(), where, [&](LinkObject& l) {
                    if (index < l.linkSlots.size() && l.linkSlots.at(index).type == LinkSlot::Type::Url) {
                        l.linkSlots[index].url = address;
                    }
                });
                look(true);
                read();
            }
        });
    } else if (thing.type == LinkSlot::Type::Markdown) {
        view()->commitInlineTextEdit();
        const MarkdownNote note = notebook()->note(thing.markdownNoteId);
        m_talk->askForText(tr("Title of the note"), QString(), note.title, [this, where = m_where, id = note.id](int button, const QString& title) {
            MarkdownNote now = button >= 0 && notebook() ? notebook()->note(id) : MarkdownNote();
            if (now.isValid()) {
                const QByteArray before = notebook()->noteData(id);
                now.title = title.trimmed();
                notebook()->saveNote(now);
                Annotations::noteWritten(*session(), where, id, before);
                look(true);
                read();
            }
        });
    }
}

void QuickCards::rename()
{
    const LinkObject* link = m_open && notebook() && !m_app->isReadOnly() ? Annotations::find(*notebook(), m_where) : nullptr;
    if (!link) {
        return;
    }
    m_talk->askForText(tr("What is it about?"), QString(), link->description, [this, where = m_where](int button, const QString& answer) {
        if (button < 0 || !session()) {
            return;
        }
        Annotations::change(*session(), view()->asSessionView(), where, [&](LinkObject& l) {
            if (l.description != answer.trimmed()) {
                l.description = answer.trimmed();
                l.descriptionUserEdited = !l.description.isEmpty();
            }
        });
        view()->update();
        look(true);
        read();
    });
}

void QuickCards::select()
{
    LinkObject* link = m_open && notebook() ? Annotations::find(*notebook(), m_where) : nullptr;
    if (link) {
        close();
        view()->selectOnly(link);
    }
}

void QuickCards::pin(bool on)
{
    if (!m_open || m_app->isReadOnly()) {
        return;
    }
    if (m_writing.index >= 0) {
        view()->commitInlineTextEdit();
    }
    if (m_where.isNull()) {
        return;  // there is nothing yet
    }
    Annotations::change(*session(), view()->asSessionView(), m_where, [on](LinkObject& l) {
        l.pinned = on;
        l.pinnedAt = {};
    });
    if (on) {
        m_hasPinned = true;
        const QString id = m_where.id;
        applyBeside();
        look(true);
        close();
        showPinned(id);
    } else {
        look(true);
        lookForPinned();
        read();
    }
}

/// The page goes aside as far as it takes to see the card. It is there on purpose.
void QuickCards::showPinned(const QString& id)
{
    const auto& all = m_pinned.maps();
    const auto card = std::find_if(all.cbegin(), all.cend(), [&id](const QVariantMap& map) { return map.value(QStringLiteral("id")) == id; });
    if (card == all.cend() || notebook()->isEdgeless()) {
        return;
    }
    const qreal left = m_deskAt.x() + card->value(QStringLiteral("x")).toReal() - kBeside;
    const qreal wide = m_canvas->width() / view()->zoomLevel();
    const QPointF from = view()->panOffset();
    const qreal to = qBound(left + kCardWidth + 2 * kBeside - wide, from.x(), left);
    if (qAbs(to - from.x()) < 1.0) {
        return;
    }
    m_aside.stop();
    m_aside.setStartValue(from);
    m_aside.setEndValue(QPointF(to, from.y()));
    m_aside.start();
}

void QuickCards::unpin(const QString& id)
{
    const Where where = whereOf(id);
    if (session() && !where.isNull() && !m_app->isReadOnly()) {
        Annotations::change(*session(), view()->asSessionView(), where, [](LinkObject& l) {
            l.pinned = false;
            l.pinnedAt = {};
        });
        look(true);
        lookForPinned();
    }
}

void QuickCards::movePinned(const QString& id, qreal dx, qreal dy)
{
    const Where where = whereOf(id);
    if (!session() || where.isNull() || m_app->isReadOnly() || !notebook()->isEdgeless()) {
        return;
    }
    const QPointF by = QPointF(dx, dy) / qMax(0.01, zoom());
    Annotations::change(*session(), view()->asSessionView(), where, [by](LinkObject& l) {
        const QPointF now = l.pinnedAt.isNull() ? QPointF(l.boundingRect().right() + kBeside, l.boundingRect().top()) - l.position : l.pinnedAt;
        l.pinnedAt = now + by;
    });
    look(true);
}

void QuickCards::erase()
{
    LinkObject* link = m_open && notebook() && !m_app->isReadOnly() ? Annotations::find(*notebook(), m_where) : nullptr;
    const bool isNew = m_where.isNull();
    if (m_writing.index >= 0 && isNew) {
        m_writing.ends = true;  // without keeping what was typed
    }
    close();
    if (link) {
        view()->selectOnly(link);
        m_window->run(QStringLiteral("edit.delete"));
        look(true);
    }
}

void QuickCards::copyWords()
{
    const LinkObject* link = !view() || !notebook() ? nullptr : m_open ? Annotations::find(*notebook(), m_where) : view()->selectedLink();
    if (link && !link->description.isEmpty()) {
        QGuiApplication::clipboard()->setText(link->description);
        m_talk->say(tr("Copied"));
    }
}

void QuickCards::recolor(const QColor& color)
{
    Where where = m_where;
    if (!m_open) {
        const LinkObject* link = view() ? view()->selectedLink() : nullptr;
        where = link ? whereOf(*link).value_or(Where()) : Where();
    }
    if (!session() || where.isNull() || m_app->isReadOnly()) {
        return;
    }
    const QColor stored = view()->look().stored(color);
    Annotations::change(*session(), view()->asSessionView(), where, [&color, &stored](LinkObject& l) {
        if (l.region.isEmpty()) {
            l.iconColor = color;
        } else {
            l.region.color = stored;
            l.region.color.setAlpha(HighlightRegion::DEFAULT_OPACITY);
            l.iconColor = HighlightRegion::signColor(l.region.color);
        }
    });
    view()->update();
    look(true);
    read();
}

// ============================================================================
// Writing
// ============================================================================

QString QuickCards::words() const
{
    const StyledText now = m_canvas->words().content();
    return m_writing.plain ? now.toPlain() : now.toMarkdown();
}

void QuickCards::write(int index, QQuickItem* item, const QPointF& at)
{
    auto* text = qobject_cast<NoteText*>(item);
    if (!text || !m_open || !view() || m_app->isReadOnly() || (m_writing.index == index && m_writing.text == text)) {
        return;
    }
    view()->commitInlineTextEdit();
    const QVariantMap thing = m_card.value(QStringLiteral("things")).toList().value(index).toMap();
    if (!thing.isEmpty() && (thing.value(QStringLiteral("kind")) != QLatin1String("note") || thing.value(QStringLiteral("gone")).toBool())) {
        return;
    }
    CanvasWordEditor* lent = view()->lendWords(
        [this] {
            if (m_writing.text) {
                m_writing.text->setWriting(qMax(1.0, m_canvas->words().height()));
            }
            m_keepSoon.start();
        },
        [this] { keepWords(); }, [this] { endWords(); });
    if (!lent) {
        return;
    }
    m_writing = {};
    m_writing.index = index;
    m_writing.text = text;
    m_writing.note = thing.value(QStringLiteral("note")).toString();
    m_writing.before = m_writing.note.isEmpty() ? QByteArray() : notebook()->noteData(m_writing.note);
    StyledText content = text->styled();
    m_writing.plain = content.isNull();
    if (content.isNull()) {
        content = StyledText::fromPlain(text->text());
    }
    WordEditor& words = m_canvas->words();
    // Light and dark change what it is written with
    m_writing.look = connect(text, &NoteText::lookChanged, this, [this] { view()->commitInlineTextEdit(); }, Qt::QueuedConnection);
    words.openIn(text, content, text->base(), m_writing.plain);
    m_writing.asItWas = this->words();
    text->setWriting(qMax(1.0, words.height()));
    words.takeFocus();
    if (at.x() >= 0.0) {
        words.tap(text->mapToScene(at));
    }
    emit writingChanged();
}

/// What was typed so far goes to the file; a new note gets one with its first words.
void QuickCards::keepWords()
{
    m_keepSoon.stop();
    if (m_writing.index < 0 || m_writing.ends || !notebook()) {
        return;
    }
    const QString now = words();
    if (now == m_writing.asItWas) {
        return;
    }
    MarkdownNote note;
    const bool isNew = m_writing.note.isEmpty();
    if (isNew) {
        const LinkObject* link = m_where.isNull() ? nullptr : Annotations::find(*notebook(), m_where);
        note = Annotations::newNote(link ? link->description : QString());
    } else {
        note = notebook()->note(m_writing.note);
        note.id = m_writing.note;
    }
    note.content = now;
    if (!notebook()->saveNote(note)) {
        m_talk->say(tr("The note can't be saved. Is there room on the disk?"));
        return;
    }
    m_writing.asItWas = now;
    if (isNew) {
        m_writing.note = note.id;
        LinkSlot thing;
        thing.type = LinkSlot::Type::Markdown;
        thing.markdownNoteId = note.id;
        attach(thing, {{note.id, {}, notebook()->noteData(note.id)}});
    }
}

/// The editor is about to be closed.
void QuickCards::endWords()
{
    keepWords();
    const Writing was = std::exchange(m_writing, {});
    disconnect(was.look);
    if (!was.before.isNull() && session()) {
        Annotations::noteWritten(*session(), m_where, was.note, was.before);
    }
    if (was.text) {
        if (!was.note.isEmpty() && notebook()) {
            was.text->setText(notebook()->note(was.note).content);
        }
        was.text->setWriting(0.0);
    }
    look(true);
    read();
    emit writingChanged();
    if (m_open && m_where.isNull() && !was.goesOn) {
        close();  // nothing was written: there is no sign, either
    }
}

bool QuickCards::touch(const QString& id, int index, QQuickItem* item, const QPointF& at)
{
    const auto* text = qobject_cast<NoteText*>(item);
    const Where where = whereOf(id);
    if (!text || !notebook() || where.isNull()) {
        return false;
    }
    if (const int paragraph = m_app->isReadOnly() ? -1 : text->boxAt(at); paragraph >= 0) {
        const LinkObject* link = Annotations::find(*notebook(), where);
        const QString note = link ? link->linkSlots.value(index).markdownNoteId : QString();
        MarkdownNote now = notebook()->note(note);
        QList<TextParagraph> all = text->styled().paragraphs();
        if (!now.isValid() || paragraph >= all.size()) {
            return false;
        }
        const QByteArray before = notebook()->noteData(note);
        all[paragraph].done = !all[paragraph].done;
        now.content = StyledText(all).toMarkdown();
        notebook()->saveNote(now);
        Annotations::noteWritten(*session(), where, note, before);
        look(true);
        read();
        return true;
    }
    const QString link = text->linkAt(at);
    if (link.isEmpty()) {
        return false;
    }
    if (link.startsWith(QLatin1String("speedynote:"))) {
        const Spot from = spot();
        close();
        view()->openLink(link);
        m_back.append(from);
        emit backChanged();
        m_talk->offer(tr("You followed a link."), tr("Back"), [this] { goBack(); });
    } else {
        view()->openLink(link);
    }
    return true;
}

// ============================================================================
// There and back
// ============================================================================

QuickCards::Spot QuickCards::spot() const
{
    Spot now;
    now.zoom = view()->zoomLevel();
    now.card = m_open ? m_where : Where();
    if (notebook()->isEdgeless()) {
        now.at = view()->panOffset();
    } else {
        const int page = view()->currentPageIndex();
        now.page = notebook()->pageUuidAt(page);
        now.at = view()->panOffset() - view()->pagePosition(page);
        now.name = tr("page %1").arg(page + 1);
    }
    return now;
}

void QuickCards::goTo(const Annotations::Target& to)
{
    const Spot from = spot();
    close();
    m_back.append(from);
    while (m_back.size() > kMostBack) {
        m_back.removeFirst();
    }
    QRectF there(-24, -24, 48, 48);
    there.translate(to.at);
    if (!to.annotation.isNull()) {
        if (const LinkObject* link = Annotations::find(*notebook(), to.annotation)) {
            there = (link->region.isEmpty() ? link->iconRect() : link->boundingRect()).translated(Annotations::origin(to.annotation));
        }
    }
    if (notebook()->isEdgeless()) {
        const Document::TileCoord tile = notebook()->tileCoordForPoint(to.at);
        view()->navigateToEdgelessPosition(tile.first, tile.second, to.at);
    } else {
        view()->navigateToPosition(to.page, to.at);
        there.translate(view()->pagePosition(notebook()->pageIndexByUuid(to.page)));
    }
    m_arrived.at = there;
    m_arrived.over.start();
    emit backChanged();
    emit moved();
    m_talk->offer(from.name.isEmpty() ? tr("You followed a link.") : tr("You came from %1.").arg(from.name), tr("Back"), [this] { goBack(); });
}

void QuickCards::goBack()
{
    if (m_back.isEmpty() || !view() || !notebook()) {
        return;
    }
    const Spot to = m_back.takeLast();
    emit backChanged();
    close();
    if (!qFuzzyCompare(view()->zoomLevel(), to.zoom)) {
        view()->setZoomLevel(to.zoom);
    }
    if (notebook()->isEdgeless()) {
        view()->setPanOffset(to.at);
    } else if (const int page = notebook()->pageIndexByUuid(to.page); page >= 0) {
        view()->scrollToPage(page);  // for layouts that show only one
        view()->setPanOffset(view()->pagePosition(page) + to.at);
    }
    if (!to.card.isNull() && Annotations::find(*notebook(), to.card)) {
        openCard(to.card);
    }
}

QRectF QuickCards::arrived() const
{
    if (!m_arrived.over.isActive() || !m_canvas) {
        return {};
    }
    const QRectF& at = m_arrived.at;
    return QRectF((at.topLeft() - m_canvas->shownPan()) * m_canvas->shownZoom(), at.size() * m_canvas->shownZoom());
}

// ============================================================================
// The desk: what lies beside the pages
// ============================================================================

namespace {
/// Items of Qt Quick have places with six digits, and a notebook is higher than that.
/// So the desk begins at the first page in view.
QPointF deskOrigin(const DocumentViewport& view)
{
    const QPointF pan = view.panOffset();
    constexpr qreal step = 4096.0;
    return {std::floor(pan.x() / step) * step, std::floor(pan.y() / step) * step};
}
}

QPointF QuickCards::desk() const
{
    if (!m_canvas) {
        return {};
    }
    return (m_deskAt - m_canvas->shownPan()) * m_canvas->shownZoom();
}

qreal QuickCards::zoom() const { return m_canvas ? m_canvas->shownZoom() : 1.0; }

/// Looks at the pages that came into view, or @p again at those that are.
void QuickCards::look(bool again)
{
    if (!view() || !notebook() || !m_canvas) {
        if (!m_pinned.maps().isEmpty()) {
            m_pinned.set({});
        }
        return;
    }
    Document& in = *notebook();
    struct Part {
        Where where;
        int index = -1;
    };
    QList<Part> parts;
    // On a phone there is no room, and a tap on the sign opens it
    if (m_hasPinned && !m_form->isNarrow()) {
        const QRectF seen(m_canvas->shownPan(), QSizeF(m_canvas->width(), m_canvas->height()) / m_canvas->shownZoom());
        if (in.isEdgeless()) {
            const qreal more = kCardWidth + kBeside;
            for (const Document::TileCoord& tile : in.tilesInRect(seen.adjusted(-more, -more, more, more))) {
                parts.append({{QString(), tile, {}}, -1});
            }
        } else if (view()->hasRoomBeside()) {
            for (const int page : view()->visiblePages()) {
                parts.append({{in.pageUuidAt(page), {0, 0}, {}}, page});
            }
        }
    }
    QList<QString> keys;
    for (const Part& part : std::as_const(parts)) {
        keys.append(keyOf(in, part.where));
    }
    const QPointF desk = deskOrigin(*view());
    if (!again && !m_waiting && keys == m_seen && desk == m_deskAt) {
        return;
    }
    m_deskAt = desk;
    m_waiting = false;
    m_seen.clear();
    QHash<QString, QList<Pin>> pins;
    for (int i = 0; i < parts.size(); ++i) {
        const Part& part = parts.at(i);
        const QString& key = keys.at(i);
        const bool isLoaded = in.isEdgeless() ? in.isTileLoaded(part.where.tile) : in.isPageLoaded(part.index);
        if (!isLoaded) {
            m_waiting = true;
            continue;
        }
        m_seen.append(key);
        const auto known = m_pinsOf.constFind(key);
        if (known != m_pinsOf.cend() && !again && !m_stale.contains(key)) {
            pins.insert(key, *known);
            continue;
        }
        QList<Pin> found;
        const Page* page = in.isEdgeless() ? in.getTile(part.where.tile.first, part.where.tile.second) : in.page(part.index);
        const QPointF origin = in.isEdgeless() ? Annotations::origin(part.where) : view()->pagePosition(part.index);
        for (const auto& object : page->objects) {
            const auto* link = dynamic_cast<const LinkObject*>(object.get());
            if (!link || !link->pinned || !link->visible || !view()->showsObject(*page, *link)) {
                continue;
            }
            Pin pin;
            pin.where = part.where;
            pin.where.id = link->id;
            pin.card = describe(*link);
            pin.at = link->boundingRect().translated(origin);
            pin.pinnedAt = link->pinnedAt.isNull() ? QPointF() : link->position + origin + link->pinnedAt;
            pin.index = part.index;
            if (part.index >= 0) {
                pin.page = view()->pageRect(part.index);
                pin.left = view()->isBesideLeft(part.index);
            }
            found.append(pin);
        }
        pins.insert(key, found);
    }
    m_stale.clear();
    m_pinsOf = pins;
    if (m_waiting) {
        m_again.start();
    }
    stack();
}

void QuickCards::setHeight(const QString& id, qreal height)
{
    if (height > 0.0 && m_heights.value(id) != height) {
        m_heights.insert(id, height);
        if (!m_stackSoon.isActive()) {
            m_stackSoon.start();
        }
    }
}

/// Each at the height of what it is about, or a little lower if there is another one. If a
/// page has more than fit beside it they show one line each, and after that they overlap. What
/// is in those isn't even made, as no card is lower than a line.
void QuickCards::stack()
{
    QList<QVariantMap> all;
    const auto put = [&all, this](const Pin& pin, const QPointF& at, bool folded, bool measured = true) {
        all.append({{QStringLiteral("id"), pin.where.id}, {QStringLiteral("x"), at.x() - m_deskAt.x()},
                    {QStringLiteral("y"), at.y() - m_deskAt.y()}, {QStringLiteral("folded"), folded},
                    {QStringLiteral("measured"), measured}, {QStringLiteral("card"), pin.card}});
    };
    for (const QString& key : std::as_const(m_seen)) {
        const QList<Pin> pins = m_pinsOf.value(key);
        if (pins.isEmpty()) {
            continue;
        }
        if (pins.first().index < 0) {
            for (const Pin& pin : pins) {
                put(pin, pin.pinnedAt.isNull() ? QPointF(pin.at.right() + kBeside, pin.at.top()) : pin.pinnedAt, false);
            }
            continue;
        }
        QList<Pin> sorted = pins;
        std::stable_sort(sorted.begin(), sorted.end(), [](const Pin& a, const Pin& b) { return a.at.top() < b.at.top(); });
        const QRectF page = sorted.first().page;
        const int count = int(sorted.size());
        const auto height = [&](int i) { return m_heights.value(sorted.at(i).where.id, kUnknown); };
        qreal sum = kGap * (count - 1);
        for (int i = 0; i < count; ++i) {
            sum += height(i);
        }
        const bool folded = sum > page.height();
        const bool overlap = folded && count * (kFolded + kGap) - kGap > page.height();
        const qreal x = sorted.first().left ? page.left() - kBeside - kCardWidth : page.right() + kBeside;
        QList<qreal> y(count);
        qreal from = page.top();
        for (int i = 0; i < count; ++i) {
            y[i] = overlap ? page.top() + i * (page.height() - kFolded) / (count - 1) : qMax(from, sorted.at(i).at.top());
            from = y[i] + (folded ? kFolded : height(i)) + kGap;
        }
        qreal to = page.bottom();
        for (int i = count - 1; i >= 0 && !overlap; --i) {
            y[i] = qMin(y[i], to - (folded ? kFolded : height(i)));
            to = y[i] - kGap;
        }
        for (int i = 0; i < count; ++i) {
            put(sorted.at(i), {x, y[i]}, folded, !overlap);
        }
    }
    const bool before = !m_pinned.maps().isEmpty();
    if (m_pinned.set(all) || before) {
        emit moved();
    }
}

/// Whether there is something beside any page, also of those that aren't loaded.
void QuickCards::lookForPinned()
{
    const bool has = notebook() && notebook()->hasPinnedCards();
    const bool changed = has != m_hasPinned;
    m_hasPinned = has;
    applyBeside();
    if (changed) {
        look(true);
    }
}

void QuickCards::applyBeside()
{
    if (!view() || !notebook()) {
        return;
    }
    const qreal room = m_hasPinned && !m_form->isNarrow() ? kCardWidth + 2 * kBeside : 0.0;
    view()->setBeside(view()->isTwoAcross() ? room : 0.0, room);
}

// ============================================================================
// By name
// ============================================================================

void QuickCards::registerActions()
{
    ShortcutManager* shortcuts = ShortcutManager::instance();
    shortcuts->registerAction(QStringLiteral("annotation.note"), QStringLiteral("Ctrl+Alt+M"), tr("New Note"), tr("Annotations"));
    shortcuts->registerAction(QStringLiteral("annotation.highlight"), QString(), tr("Highlight the Selected Text"), tr("Annotations"));
    shortcuts->registerAction(QStringLiteral("annotation.open"), QString(), tr("Open the Selected Annotation"), tr("Annotations"));
    shortcuts->registerAction(QStringLiteral("navigation.back"), QStringLiteral("Alt+Left"), tr("Back to Where the Link Was"), tr("Navigation"));
}
