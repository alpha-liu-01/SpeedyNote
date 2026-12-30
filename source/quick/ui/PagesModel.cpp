// ============================================================================
// PagesModel - Implementation
// ============================================================================

#include "PagesModel.h"

#include "AppWindow.h"
#include "PagePictures.h"
#include "Talk.h"
#include "../../app/AppState.h"
#include "../../app/Settings.h"
#include "../../core/Document.h"
#include "../../core/DocumentSession.h"
#include "../../core/DocumentViewport.h"
#include "../../objects/LinkObject.h"
#include "../../pdf/MuPdfExporter.h"
#include "../../platform/PlatformServices.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <utility>

namespace {
/// Pictures are made anew when the pen has rested for this long
constexpr int kSettledMs = 700;
/// A page may be a strip of paper. The others shouldn't stand far apart because of it.
constexpr qreal kTallest = 1.7;

bool hasNotes(const Page& page)
{
    return std::any_of(page.objects.cbegin(), page.objects.cend(), [](const auto& object) {
        const auto* link = dynamic_cast<const LinkObject*>(object.get());
        return link && std::any_of(std::begin(link->linkSlots), std::end(link->linkSlots), [](const LinkSlot& slot) {
            return slot.type == LinkSlot::Type::Markdown;
        });
    });
}
} // namespace

PagesModel::PagesModel(AppWindow* window, AppState* app, Talk* talk, QObject* parent)
    : SteadyList(parent)
    , m_window(window)
    , m_app(app)
    , m_talk(talk)
    , m_pictures(new PagePictures(this))
{
    m_takeChanges.setSingleShot(true);
    m_takeChanges.setInterval(kSettledMs);
    connect(&m_takeChanges, &QTimer::timeout, this, &PagesModel::takeChanges);
    // Reading the list of a long notebook takes a while: never when the pen has just come down
    connect(m_app, &AppState::viewChanged, this, [this] {
        m_window->isChangedByPress() ? m_useSoon.start() : useNotebook();
    });
    m_useSoon.setSingleShot(true);
    m_useSoon.setInterval(200);
    connect(&m_useSoon, &QTimer::timeout, this, [this] {
        m_window->isWriting() ? m_useSoon.start() : useNotebook();
    });
    m_app->follow(&DocumentViewport::documentIndexed, this, [this] { readSigns(); });
    m_app->follow(&DocumentViewport::pageStructureChangedByUndo, this, [this](int page) { goTo(page); });
    connect(m_window, &AppWindow::writingChanged, this, [this] { m_pictures->setPaused(m_window->isWriting()); });
    connect(m_window, &AppWindow::tabsChanged, this, &PagesModel::targetsChanged);
}

PagesModel::~PagesModel() { disconnect(m_following); }

// ============================================================================
// The list
// ============================================================================

void PagesModel::useNotebook()
{
    m_useSoon.stop();
    Document* notebook = m_app->isPaged() ? m_app->notebook() : nullptr;
    DocumentSession* session = notebook ? m_app->view()->session() : nullptr;
    if (session == m_session && (session || m_pages.isEmpty())) {
        return;
    }
    disconnect(m_following);
    m_session = session;
    m_pictures->setDocument(notebook);
    m_takeChanges.stop();
    m_changed.clear();
    m_versions.clear();
    ++m_look;  // a page may have changed since its picture was made
    beginResetModel();
    m_pages.clear();
    m_withNotes.clear();
    m_bookmarks.clear();
    endResetModel();
    if (session) {
        m_following = connect(session, &DocumentSession::changed, this, &PagesModel::changed);
    }
    if (m_picking || !m_picked.isEmpty()) {
        stopPicking();
    }
    readList();
    readSigns();
    emit notebookChanged();
    emit targetsChanged();
}

const Document* PagesModel::notebook() const { return m_session ? m_session->document() : nullptr; }

void PagesModel::leave(Document* notebook)
{
    m_pictures->leave(notebook);
    if (m_session && m_session->document() == notebook) {
        disconnect(m_following);
        m_session = nullptr;
    }
}

bool PagesModel::canChange() const { return m_app->isPaged() && !m_app->isReadOnly(); }

QHash<int, QByteArray> PagesModel::roleNames() const
{
    return {{UuidRole, "uuid"}, {PictureRole, "picture"}, {ShapeRole, "shape"},
            {PickedRole, "picked"}, {NotesRole, "notes"}, {BookmarkRole, "bookmark"}};
}

QVariant PagesModel::data(const QModelIndex& index, int role) const
{
    const QString uuid = m_pages.value(index.row());
    const Document* notebook = m_session ? m_session->document() : nullptr;
    if (uuid.isEmpty() || !notebook) {
        return {};
    }
    switch (role) {
    case UuidRole:
        return uuid;
    case PictureRole:
        return QStringLiteral("%1/%2/%3-%4").arg(notebook->sessionId(), uuid).arg(m_look).arg(m_versions.value(uuid));
    case ShapeRole: {
        const QSizeF size = notebook->pageSizeAt(index.row());
        return size.isEmpty() ? 1.3 : size.height() / size.width();
    }
    case PickedRole:
        return m_picked.contains(uuid);
    case NotesRole:
        return m_withNotes.contains(uuid);
    case BookmarkRole:
        return m_bookmarks.value(uuid);
    default:
        return {};
    }
}

void PagesModel::changed(const DocumentChange& change)
{
    if (change.kind == DocumentChange::Kind::PageList) {
        readList();
        return;
    }
    if (change.kind == DocumentChange::Kind::Content && change.page >= 0 && change.origin != DocumentChange::Origin::Ocr) {
        m_changed.insert(m_pages.value(change.page));
        m_takeChanges.start();
    }
}

void PagesModel::readList()
{
    const Document* notebook = m_session ? m_session->document() : nullptr;
    const QStringList now = notebook ? notebook->pageOrder() : QStringList();
    become(m_pages, now, [](const QString& a, const QString& b) { return a == b; });
    qreal tallest = 0;
    for (int i = 0; notebook && i < now.size(); ++i) {
        const QSizeF size = notebook->pageSizeAt(i);
        if (!size.isEmpty()) {
            tallest = qMax(tallest, size.height() / size.width());
        }
    }
    m_tallest = tallest > 0 ? qBound(0.4, tallest, kTallest) : 1.3;
    emit listChanged();
    emit bookmarksChanged();

    if (!m_picked.isEmpty()) {
        const QSet<QString> there(now.cbegin(), now.cend());
        const qsizetype before = m_picked.size();
        m_picked.intersect(there);
        if (m_picked.size() != before) {
            emit pickedChanged();
        }
    }
}

/// Of all pages. Afterwards takeChanges() does it for those that change.
void PagesModel::readSigns()
{
    m_withNotes.clear();
    m_bookmarks.clear();
    if (const Document* notebook = m_session ? m_session->document() : nullptr) {
        for (const LinkOutlineEntry& link : notebook->enumerateLinkOutline()) {
            m_withNotes.insert(m_pages.value(link.pageIndex));
        }
        for (const Document::Bookmark& bookmark : notebook->getBookmarks()) {
            m_bookmarks.insert(m_pages.value(bookmark.pageIndex), bookmark.label);
        }
    }
    if (!m_pages.isEmpty()) {
        emit dataChanged(index(0), index(int(m_pages.size()) - 1), {NotesRole, BookmarkRole});
    }
    emit bookmarksChanged();
    emit signsChanged();
}

QSet<int> PagesModel::withNotes() const
{
    QSet<int> pages;
    const Document* notebook = m_session ? m_session->document() : nullptr;
    for (const QString& uuid : m_withNotes) {
        if (const int at = notebook ? notebook->pageIndexByUuid(uuid) : -1; at >= 0) {
            pages.insert(at);
        }
    }
    return pages;
}

void PagesModel::takeChanges()
{
    if (m_window->isWriting()) {
        m_takeChanges.start();
        return;
    }
    Document* notebook = m_session ? m_session->document() : nullptr;
    const QSet<QString> pages = std::exchange(m_changed, {});
    bool marks = false, signs = false;
    for (const QString& uuid : pages) {
        const int at = notebook ? notebook->pageIndexByUuid(uuid) : -1;
        if (at < 0) {
            continue;
        }
        ++m_versions[uuid];
        if (notebook->isPageLoaded(at)) {
            const Page& page = *notebook->page(at);
            signs |= hasNotes(page) != m_withNotes.contains(uuid);
            hasNotes(page) ? void(m_withNotes.insert(uuid)) : void(m_withNotes.remove(uuid));
            const QString before = m_bookmarks.value(uuid);
            page.isBookmarked ? void(m_bookmarks.insert(uuid, page.bookmarkLabel)) : void(m_bookmarks.remove(uuid));
            marks |= before != m_bookmarks.value(uuid);
        }
        emit dataChanged(index(at), index(at));
    }
    if (marks) {
        emit bookmarksChanged();
    }
    if (marks || signs) {
        emit signsChanged();
    }
}

void PagesModel::redraw()
{
    ++m_look;
    if (!m_pages.isEmpty()) {
        emit dataChanged(index(0), index(int(m_pages.size()) - 1), {PictureRole});
    }
}

void PagesModel::emitFor(const QString& page, const QList<int>& roles)
{
    if (const Document* notebook = m_session ? m_session->document() : nullptr) {
        if (const int at = notebook->pageIndexByUuid(page); at >= 0) {
            emit dataChanged(index(at), index(at), roles);
        }
    }
}

QList<QPair<int, QString>> PagesModel::bookmarks() const
{
    QList<QPair<int, QString>> all;
    if (const Document* notebook = m_session ? m_session->document() : nullptr) {
        for (auto it = m_bookmarks.cbegin(); it != m_bookmarks.cend(); ++it) {
            if (const int at = notebook->pageIndexByUuid(it.key()); at >= 0) {
                all.append({at, *it});
            }
        }
        std::sort(all.begin(), all.end());
    }
    return all;
}

// ============================================================================
// Choosing
// ============================================================================

void PagesModel::pick(int number)
{
    const QString uuid = m_pages.value(number - 1);
    if (uuid.isEmpty()) {
        return;
    }
    if (!m_picked.remove(uuid)) {
        m_picked.insert(uuid);
        m_lastPicked = uuid;
    }
    m_picking = !m_picked.isEmpty();
    emitFor(uuid, {PickedRole});
    emit pickedChanged();
}

void PagesModel::pickUpTo(int number)
{
    const int from = m_picked.contains(m_lastPicked) ? int(m_pages.indexOf(m_lastPicked)) : number - 1;
    const int to = number - 1;
    if (to < 0 || to >= m_pages.size()) {
        return;
    }
    for (int i = qMin(from, to); i <= qMax(from, to); ++i) {
        m_picked.insert(m_pages[i]);
    }
    m_lastPicked = m_pages[to];
    m_picking = true;
    emit dataChanged(index(qMin(from, to)), index(qMax(from, to)), {PickedRole});
    emit pickedChanged();
}

void PagesModel::startPicking()
{
    m_picking = true;
    emit pickedChanged();
}

void PagesModel::pickAll()
{
    m_picked = QSet<QString>(m_pages.cbegin(), m_pages.cend());
    m_picking = !m_picked.isEmpty();
    if (m_picking) {
        emit dataChanged(index(0), index(int(m_pages.size()) - 1), {PickedRole});
    }
    emit pickedChanged();
}

void PagesModel::stopPicking()
{
    const bool any = !m_picked.isEmpty();
    m_picked.clear();
    m_picking = false;
    if (any && !m_pages.isEmpty()) {
        emit dataChanged(index(0), index(int(m_pages.size()) - 1), {PickedRole});
    }
    emit pickedChanged();
}

void PagesModel::pickRange()
{
    const int all = count();
    m_talk->askForText(tr("Choose pages"), tr("For example 3-7, 12. There are %n page(s).", nullptr, all), QString(),
                       [this](int button, const QString& text) {
                           if (button < 0) {
                               return;
                           }
                           for (const int page : MuPdfExporter::parsePageRange(text, count())) {
                               m_picked.insert(m_pages[page]);
                               m_lastPicked = m_pages[page];
                           }
                           m_picking = !m_picked.isEmpty();
                           if (!m_pages.isEmpty()) {
                               emit dataChanged(index(0), index(count() - 1), {PickedRole});
                           }
                           emit pickedChanged();
                       },
                       [all](const QString& text) {
                           return text.trimmed().isEmpty() || !MuPdfExporter::parsePageRange(text, all).isEmpty()
                               ? QString() : tr("There are no such pages.");
                       }, true);
}

QList<int> PagesModel::targetPages() const
{
    QList<int> pages;
    if (!m_picked.isEmpty()) {
        for (int i = 0; i < m_pages.size(); ++i) {
            if (m_picked.contains(m_pages[i])) {
                pages.append(i);
            }
        }
    } else if (!m_picking && m_app->page() >= 0) {
        pages.append(m_app->page());
    }
    return pages;
}

QString PagesModel::named(const QList<int>& pages) const
{
    return pages.size() == 1 ? tr("Page %1").arg(pages.first() + 1) : tr("%n page(s)", nullptr, int(pages.size()));
}

// ============================================================================
// What is done with them
// ============================================================================

void PagesModel::goTo(int index)
{
    if (index >= 0 && m_app->view()) {
        m_app->view()->scrollToPage(index);
    }
}

void PagesModel::sayDone(const QString& text)
{
    const quint64 state = m_session->historyState();
    m_talk->say(text, [session = QPointer<DocumentSession>(m_session), view = QPointer<DocumentViewport>(m_app->view()), state] {
        if (session && view && session->historyState() == state) {
            view->undo();
        }
    });
}

void PagesModel::add(int after)
{
    if (canChange() && m_session->insertPage(qBound(0, after, count()))) {
        goTo(qBound(0, after, count() - 1));
    }
}

void PagesModel::remove()
{
    const QList<int> pages = targetPages();
    if (!canChange() || pages.isEmpty()) {
        return;
    }
    if (pages.size() >= count()) {
        m_talk->say(tr("One page has to stay."));
        return;
    }
    const QString what = named(pages);
    // The view stays where it is, unless its page is one of them
    const bool gone = pages.contains(m_app->page());
    const int next = m_session->deletePages(pages);
    if (next < 0) {
        return;
    }
    stopPicking();
    if (gone) {
        goTo(next);
    }
    sayDone(pages.size() == 1 ? tr("Page deleted") : tr("%1 deleted").arg(what));
}

void PagesModel::duplicate()
{
    const QList<int> pages = targetPages();
    if (!canChange() || pages.isEmpty()) {
        return;
    }
    const int first = m_session->duplicatePages(pages);
    if (first >= 0) {
        stopPicking();
        goTo(first);
        sayDone(tr("%n page(s) duplicated", nullptr, int(pages.size())));
    }
}

void PagesModel::move(int after)
{
    const QList<int> pages = targetPages();
    if (canChange() && !pages.isEmpty() && m_session->movePages(pages, after) >= 0) {
        stopPicking();
        sayDone(tr("%n page(s) moved", nullptr, int(pages.size())));
    }
}

void PagesModel::drag(int number, int after)
{
    const QString uuid = m_pages.value(number - 1);
    if (!canChange() || uuid.isEmpty()) {
        return;
    }
    const quint64 before = m_session->historyState();
    const QList<int> pages = m_picked.contains(uuid) ? targetPages() : QList<int>{number - 1};
    if (m_session->movePages(pages, after) >= 0 && m_session->historyState() != before) {
        stopPicking();
        sayDone(tr("%n page(s) moved", nullptr, int(pages.size())));
    }
}

void PagesModel::give()
{
    const QList<int> pages = targetPages();
    if (pages.isEmpty()) {
        return;
    }
    // "3-7, 12"
    QStringList parts;
    for (qsizetype i = 0; i < pages.size(); ++i) {
        const int first = pages[i];
        while (i + 1 < pages.size() && pages[i + 1] == pages[i] + 1) {
            ++i;
        }
        parts += first == pages[i] ? QString::number(first + 1) : QStringLiteral("%1-%2").arg(first + 1).arg(pages[i] + 1);
    }
    m_window->givePages(parts.join(QStringLiteral(", ")));
}

void PagesModel::toggleBookmark()
{
    const QList<int> pages = targetPages();
    if (!canChange() || pages.isEmpty()) {
        return;
    }
    Document* notebook = m_session->document();
    // Several: all get one, unless they have one already
    const bool on = std::any_of(pages.cbegin(), pages.cend(), [this](int page) { return !hasBookmark(page + 1); });
    for (const int page : pages) {
        if (on && !hasBookmark(page + 1)) {
            notebook->setBookmark(page, tr("Bookmark"));
            m_bookmarks.insert(m_pages[page], tr("Bookmark"));
        } else if (!on) {
            notebook->removeBookmark(page);
            m_bookmarks.remove(m_pages[page]);
        }
        emitFor(m_pages[page], {BookmarkRole});
    }
    stopPicking();
    emit bookmarksChanged();
}

void PagesModel::nameBookmark(int number)
{
    const QString uuid = m_pages.value(number - 1);
    if (!canChange() || uuid.isEmpty()) {
        return;
    }
    m_talk->askForText(tr("Name of the bookmark"), QString(), m_bookmarks.value(uuid),
                       [this, uuid, session = m_session](int button, const QString& name) {
                           const int at = session && session->document() ? session->document()->pageIndexByUuid(uuid) : -1;
                           if (button < 0 || at < 0 || session != m_session) {
                               return;
                           }
                           session->document()->setBookmark(at, name.trimmed());
                           m_bookmarks.insert(uuid, name.trimmed());
                           emitFor(uuid, {BookmarkRole});
                           emit bookmarksChanged();
                       }, nullptr, true);
}

// ----- From elsewhere, and to elsewhere -----

void PagesModel::addFromPdf(int after)
{
    if (!canChange()) {
        return;
    }
    // Pages may have moved until a file is chosen
    const QString before = after > 0 ? m_pages.value(after - 1) : QString();
    PlatformServices::instance().pickPdf(
        nullptr, tr("Add pages of a PDF"), Settings::folder(Option::lastOpenFolder, QDir::homePath()),
        [self = QPointer<PagesModel>(this), session = m_session, before](const QString& file, const QString& folder) {
            if (!folder.isEmpty()) {
                Settings::set(Option::lastOpenFolder, folder);
            }
            if (!self || !session || self->m_session != session) {
                return;
            }
            const std::shared_ptr<Document> pdf = Document::createForPdf(QFileInfo(file).completeBaseName(), file);
            const int all = pdf && pdf->isPdfLoaded() ? pdf->pdfPageCount() : 0;
            if (all <= 0) {
                self->m_talk->tell(tr("The PDF can't be opened"), QDir::toNativeSeparators(file));
                return;
            }
            const auto take = [self, session, before, pdf](const QList<int>& pages) {
                if (!self || !session || self->m_session != session) {
                    return;
                }
                QStringList uuids;
                for (const int page : pages) {
                    uuids += pdf->pageUuidAt(page);
                }
                const int at = before.isEmpty() ? 0 : session->document()->pageIndexByUuid(before) + 1;
                self->importFrom(*pdf, uuids, at > 0 || before.isEmpty() ? at : self->count(),
                                 tr("%n page(s) added", nullptr, int(uuids.size())));
            };
            if (all == 1) {
                take({0});
                return;
            }
            self->m_talk->askForText(tr("Which pages of \"%1\"?").arg(QFileInfo(file).completeBaseName()),
                                     tr("For example 3-7, 12. There are %n page(s).", nullptr, all), QStringLiteral("1-%1").arg(all),
                                     [take, all](int button, const QString& text) {
                                         if (button >= 0) {
                                             take(MuPdfExporter::parsePageRange(text, all));
                                         }
                                     },
                                     [all](const QString& text) {
                                         return MuPdfExporter::parsePageRange(text, all).isEmpty() ? tr("There are no such pages.") : QString();
                                     }, true);
        });
}

void PagesModel::importFrom(Document& source, const QStringList& pages, int at, const QString& told)
{
    m_window->aboutToChangePdfs();
    const int first = pages.isEmpty() ? -1 : m_session->importPages(&source, pages, at);
    m_window->pdfsChanged(m_session->document());
    if (first < 0) {
        m_talk->say(tr("The pages could not be added."));
        return;
    }
    goTo(first);
    sayDone(told);
}

QVariantList PagesModel::targets() const { return m_window->copyTargets(); }

int PagesModel::pagesOf(const QString& target) const
{
    for (const QVariant& one : targets()) {
        if (const QVariantMap map = one.toMap(); map.value(QStringLiteral("id")) == target) {
            return map.value(QStringLiteral("pages")).toInt();
        }
    }
    return 0;
}

void PagesModel::copyTo(const QString& target, int after) { copy(targetPages(), target, after); }

void PagesModel::dragTo(int number, const QString& target, int after)
{
    const QString uuid = m_pages.value(number - 1);
    if (!uuid.isEmpty()) {
        copy(m_picked.contains(uuid) ? targetPages() : QList<int>{number - 1}, target, after);
    }
}

void PagesModel::copy(const QList<int>& pages, const QString& target, int after)
{
    if (pages.isEmpty() || !m_session) {
        return;
    }
    QStringList uuids;
    for (const int page : pages) {
        uuids += m_pages[page];
    }
    DocumentViewport* to = m_window->openForCopy(target);
    if (!to || !m_session) {
        return;  // it was told why
    }
    DocumentSession* session = to->session();
    m_window->aboutToChangePdfs();
    const int first = session->importPages(m_session->document(), uuids, after < 0 ? session->document()->pageCount() : after);
    m_window->pdfsChanged(session->document());
    if (first < 0) {
        m_talk->say(tr("The pages could not be copied."));
        return;
    }
    stopPicking();
    m_talk->offer(tr("%n page(s) copied to \"%1\"", nullptr, int(pages.size())).arg(session->document()->displayName()), tr("Open"),
                  [window = m_window, view = QPointer<DocumentViewport>(to), first] {
                      if (view) {
                          window->showNotebookOf(view->document());
                          view->scrollToPage(first);
                      }
                  });
}
