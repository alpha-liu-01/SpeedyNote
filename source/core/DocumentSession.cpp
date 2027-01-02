// ============================================================================
// DocumentSession - Implementation (undo and redo are in DocumentUndo.cpp)
// ============================================================================

#include "DocumentSession.h"

#include "Page.h"
#include "StepsOnDisk.h"

#include <QScopedValueRollback>

#include <algorithm>
#include <functional>
#include <utility>

DocumentSession::DocumentSession(Document* document)
    : m_document(document)
    , m_indexReader([this] { tellViews([](SessionView* view) { view->indexRead(); }); })
{
    document->setListener(this);
    m_goOn.setSingleShot(true);
    connect(&m_goOn, &QTimer::timeout, this, &DocumentSession::goOnWithAll);
}

DocumentSession::~DocumentSession()
{
    close();
}

std::shared_ptr<DocumentSession> DocumentSession::open(std::unique_ptr<Document> document)
{
    std::shared_ptr<DocumentSession> session(new DocumentSession(document.get()));
    session->m_owned = std::move(document);
    return session;
}

std::shared_ptr<DocumentSession> DocumentSession::of(Document* document)
{
    if (!document) {
        return nullptr;
    }
    if (document->listener()) {  // nothing else is one
        return static_cast<DocumentSession*>(document->listener())->shared_from_this();
    }
    return std::shared_ptr<DocumentSession>(new DocumentSession(document));
}

void DocumentSession::close()
{
    if (!m_document) {
        return;
    }
    m_document->setListener(nullptr);
    documentGoingAway();
    m_owned.reset();
}

void DocumentSession::documentGoingAway()
{
    m_indexReader.clear();
    m_document = nullptr;
    m_undoStack.clear();
    m_redoStack.clear();
    m_goOn.stop();
    m_all = {};
    m_passing.clear();
    m_passingTiles.clear();
    m_pagesToRead.clear();
    m_tilesToRead.clear();
}

// ===== Views =====

void DocumentSession::addView(SessionView* view)
{
    m_views.push_back(view);
    if (!m_activeView) {
        m_activeView = view;
    }
    if (m_document && m_indexReader.idle()) {
        m_indexReader.start(m_document);
    }
    emit viewsChanged();
}

void DocumentSession::removeView(SessionView* view)
{
    m_views.erase(std::remove(m_views.begin(), m_views.end(), view), m_views.end());
    if (m_activeView == view) {
        m_activeView = m_views.empty() ? nullptr : m_views.front();
    }
    if (m_views.empty()) {
        m_indexReader.clear();  // the notebook may be about to be moved or deleted
    }
    emit viewsChanged();
}

void DocumentSession::setActiveView(SessionView* view)
{
    m_activeView = view;
}

void DocumentSession::finishEditing(SessionView* last)
{
    // What is finished last is undone first
    tellViews([last](SessionView* view) { if (view != last) view->finishEditing(); });
    if (last) {
        last->finishEditing();
    }
}

DocumentSession::ChangeFrom::ChangeFrom(DocumentSession& session, Origin origin,
                                        const SessionView* view)
    : m_session(session.shared_from_this())
    , m_before(session.m_from)
{
    session.m_from = From{origin, view};
}

DocumentSession::ChangeFrom::~ChangeFrom()
{
    m_session->m_from = m_before;
}

// ===== What the document reports =====

void DocumentSession::report(DocumentChange change)
{
    const From from = m_from.value_or(From{Origin::View, m_activeView});
    change.origin = from.origin;
    change.view = from.view;
    tellViews([&change](SessionView* view) { view->documentChanged(change); });
    emit changed(change);
}

void DocumentSession::pageChanged(int index, bool onlyInk)
{
    DocumentChange change;
    change.kind = DocumentChange::Kind::Content;
    change.page = index;
    change.onlyInk = onlyInk;
    report(change);
}

void DocumentSession::tileChanged(TileCoord coord, bool onlyInk)
{
    DocumentChange change;
    change.kind = DocumentChange::Kind::Content;
    change.tile = coord;
    change.onlyInk = onlyInk;
    report(change);
}

void DocumentSession::pageListChanged(int firstChanged)
{
    if (m_batches > 0) {
        m_firstChanged = m_firstChanged < 0 ? firstChanged : qMin(m_firstChanged, firstChanged);
        return;
    }
    DocumentChange change;
    change.kind = DocumentChange::Kind::PageList;
    change.firstPage = firstChanged;
    report(change);
}

DocumentSession::PageListChanges::~PageListChanges()
{
    if (--m_session.m_batches == 0 && m_session.m_firstChanged >= 0) {
        const int first = m_session.m_firstChanged;
        m_session.m_firstChanged = -1;
        m_session.pageListChanged(first);
    }
}

void DocumentSession::settingsChanged()
{
    report({});
}

bool DocumentSession::isPageNeeded(int index) const
{
    return std::any_of(m_views.cbegin(), m_views.cend(),
                       [index](const SessionView* view) { return view->needsPage(index); });
}

bool DocumentSession::isTileNeeded(TileCoord coord) const
{
    return std::any_of(m_views.cbegin(), m_views.cend(),
                       [coord](const SessionView* view) { return view->needsTile(coord); });
}

void DocumentSession::containerGoingAway(Page* container)
{
    tellViews([container](SessionView* view) { view->containerGoingAway(container); });
}

// ===== Changes =====

void DocumentSession::removeObject(Page* container, const QString& objectId)
{
    const SessionView* const own = m_from.value_or(From{Origin::View, m_activeView}).view;
    tellViews([&](SessionView* view) { if (view != own) view->objectGoingAway(objectId); });
    container->removeObject(objectId);
}

void DocumentSession::forgetObject(const QString& objectId)
{
    if (!objectId.isEmpty()) {
        tellViews([&objectId](SessionView* view) { view->objectGoingAway(objectId); });
    }
}

void DocumentSession::noteRecognizedText(int pageIndex)
{
    tellViews([pageIndex](SessionView* view) { view->inkTextChanged(pageIndex); });
}

bool DocumentSession::appendPage()
{
    return m_document && insertPage(m_document->pageCount());
}

bool DocumentSession::insertPage(int index)
{
    if (!m_document) {
        return false;
    }
    finishEditing(m_activeView);
    if (!m_document->insertPage(index)) {
        return false;
    }
    pushInserted(index, 1);
    return true;
}

void DocumentSession::pushInserted(int first, int count)
{
    UndoAction action;
    action.type = UndoAction::PageInsert;
    for (int index = first; index < first + count; ++index) {
        // What is on it is taken when it is undone
        UndoAction::DeletedPageSnapshot snapshot;
        snapshot.index = index;
        snapshot.pageJson.insert(QLatin1String("uuid"), m_document->pageUuidAt(index));
        snapshot.previousUuid = index > 0 ? m_document->pageUuidAt(index - 1) : QString();
        action.deletedPages.append(snapshot);
    }
    action.focusPageIndex = qBound(0, first, m_document->pageCount() - 1);
    push(std::move(action));
}

bool DocumentSession::movePage(int from, int to)
{
    if (!m_document || from < 0 || to < 0 || from >= m_document->pageCount()
        || to >= m_document->pageCount()) {
        return false;
    }
    return from == to || movePages({from}, to > from ? to + 1 : to) >= 0;
}

int DocumentSession::movePages(const QList<int>& indices, int before)
{
    if (!m_document || m_document->isReadOnly() || m_document->isEdgeless()) {
        return -1;
    }
    const QStringList order = m_document->pageOrder();
    const int count = int(order.size());
    std::set<int> moving;
    for (const int index : indices) {
        if (index >= 0 && index < count) {
            moving.insert(index);
        }
    }
    before = qBound(0, before, count);
    if (moving.empty()) {
        return -1;
    }

    QStringList next;
    next.reserve(count);
    int first = -1;
    const auto putThem = [&] {
        first = int(next.size());
        for (const int index : moving) {
            next.append(order[index]);
        }
    };
    for (int i = 0; i < count; ++i) {
        if (i == before) {
            putThem();
        }
        if (!moving.count(i)) {
            next.append(order[i]);
        }
    }
    if (before == count) {
        putThem();
    }
    if (next == order) {
        return first;
    }
    finishEditing(m_activeView);

    UndoAction action;
    action.type = UndoAction::PageMove;
    int at = first;
    for (const int index : moving) {
        action.movedFrom.append({order[index], index > 0 ? order[index - 1] : QString()});
        action.movedTo.append({next[at], at > 0 ? next[at - 1] : QString()});
        ++at;
    }
    action.focusPageIndex = first;
    if (!m_document->setPageOrder(next)) {
        return -1;
    }
    push(std::move(action));
    return first;
}

int DocumentSession::deletePages(const QList<int>& indices)
{
    if (!m_document || m_document->isReadOnly()) {
        return -1;
    }
    // From the last to the first, so that those still to go stay where they are
    const int count = m_document->pageCount();
    std::set<int, std::greater<int>> targets;
    for (const int index : indices) {
        if (index >= 0 && index < count) {
            targets.insert(index);
        }
    }
    if (targets.empty() || static_cast<int>(targets.size()) >= count) {
        return -1;
    }
    finishEditing(m_activeView);

    UndoAction action;
    action.type = UndoAction::PageDelete;
    {
        const PageListChanges asOne(*this);
        for (const int index : targets) {
            const Page* page = m_document->page(index);
            if (!page) {
                continue;
            }
            UndoAction::DeletedPageSnapshot snapshot;
            snapshot.index = index;
            snapshot.pageJson = page->toJson();
            snapshot.previousUuid = index > 0 ? m_document->pageUuidAt(index - 1) : QString();
            // Saving drops PDFs that no page shows
            if (page->backgroundType == Page::BackgroundType::PDF) {
                m_document->retainPdfSourceForUndo(page->pdfSourceId);
            }
            if (m_document->removePage(index)) {
                action.deletedPages.append(snapshot);
            }
        }
    }
    if (action.deletedPages.isEmpty()) {
        return -1;
    }
    action.focusPageIndex = qMin(*targets.crbegin(), m_document->pageCount() - 1);
    push(action);
    return action.focusPageIndex;
}

int DocumentSession::importPages(Document* source, const QStringList& pageUuids, int destIndex)
{
    if (!m_document || !source || pageUuids.isEmpty()) {
        return -1;
    }
    finishEditing(m_activeView);

    PageImportResult result;
    {
        const PageListChanges asOne(*this);
        result = m_document->importPagesFrom(source, pageUuids, destIndex);
    }
    if (result.insertedPageJson.isEmpty()) {
        return -1;
    }

    const int first = result.destStartIndex >= 0 ? result.destStartIndex : destIndex;
    QSet<QString> pdfs;
    for (const QJsonObject& page : std::as_const(result.insertedPageJson)) {
        pdfs.insert(page.value(QStringLiteral("pdfSourceId")).toString());
    }
    pdfs.remove(QString());
    for (const QString& id : std::as_const(pdfs)) {
        m_document->retainPdfSourceForUndo(id);
    }
    pushInserted(first, int(result.insertedPageJson.size()));
    return qBound(0, first, m_document->pageCount() - 1);
}

int DocumentSession::duplicatePages(const QList<int>& indices)
{
    if (!m_document) {
        return -1;
    }
    std::set<int> sorted(indices.cbegin(), indices.cend());
    QStringList uuids;
    for (const int index : sorted) {
        if (index >= 0 && index < m_document->pageCount()) {
            uuids.append(m_document->pageUuidAt(index));
        }
    }
    return uuids.isEmpty() ? -1 : importPages(m_document, uuids, *sorted.crbegin() + 1);
}

void DocumentSession::setPaperOfAllPages(const Paper& paper,
                                         const std::function<void(int, int)>& progress)
{
    PaperChange change{paper};
    while (changePaper(change)) {
        if (progress) progress(change.next, change.total);
    }
}

bool DocumentSession::changePaper(PaperChange& change)
{
    if (!m_document || m_document->isReadOnly()) {
        return false;
    }
    const Paper& paper = change.paper;
    const bool begins = change.total < 0;
    if (begins) {
        finishEditing(m_activeView);
    }
    const ChangeFrom from(*this, Origin::Program);
    if (begins) {
        m_document->defaultBackgroundType = paper.type;
        m_document->defaultBackgroundColor = paper.color;
        m_document->defaultGridColor = paper.gridColor;
        m_document->defaultGridSpacing = paper.gridSpacing;
        m_document->defaultLineSpacing = paper.lineSpacing;
        m_document->markModified();
        if (m_document->isEdgeless()) {
            change.tiles = m_document->allKnownTileCoords();
        }
    }

    // A page of a PDF shows only that, so it keeps what it has
    const auto apply = [&paper](Page* page) {
        if (!page || page->backgroundType == Page::BackgroundType::PDF) {
            return false;
        }
        page->backgroundType = paper.type;
        page->backgroundColor = paper.color;
        page->gridColor = paper.gridColor;
        page->gridSpacing = paper.gridSpacing;
        page->lineSpacing = paper.lineSpacing;
        return true;
    };

    // Unloading writes everything that has changed, so only now and then
    constexpr int kTogether = 50;
    const QScopedValueRollback<bool> atOnce(m_writeAtOnce, true);
    const bool unloads = m_document->isLazyLoadEnabled();
    if (m_document->isEdgeless()) {
        const QVector<Document::TileCoord> before = m_document->allLoadedTileCoords();
        const std::set<Document::TileCoord> keep(before.cbegin(), before.cend());
        QVector<Document::TileCoord> loaded;
        change.total = int(change.tiles.size());
        while (change.next < change.total && loaded.size() < kTogether) {
            const Document::TileCoord coord = change.tiles[change.next++];
            if (apply(m_document->getTile(coord.first, coord.second))) {
                m_document->markTileDirty(coord);
            }
            if (unloads && keep.count(coord) == 0) {
                loaded.append(coord);
            }
        }
        for (const Document::TileCoord& coord : std::as_const(loaded)) {
            m_document->evictTile(coord);
        }
        return change.next < change.total;
    }
    QVector<int> loaded;
    change.total = m_document->pageCount();
    while (change.next < change.total && loaded.size() < kTogether) {
        const int i = change.next++;
        const bool wasLoaded = m_document->isPageLoaded(i);
        if (!wasLoaded && !m_document->pageNeedsFile(i)) {
            continue;  // a PDF page with nothing on it
        }
        if (apply(m_document->page(i))) {
            m_document->markPageDirty(i);
        }
        if (!wasLoaded && unloads) {
            loaded.append(i);
        }
    }
    for (const int index : std::as_const(loaded)) {
        m_document->evictPage(index);
    }
    return change.next < change.total;
}

// ===== Ink that is to be read =====

void DocumentSession::noteInk(const UndoAction& action)
{
    if (!UndoAction::affectsInk(action.type)) {
        return;
    }
    for (const auto* segments : {&action.segments, &action.removedSegments, &action.addedSegments}) {
        for (const UndoAction::StrokeSegment& segment : *segments) {
            if (m_document->isEdgeless()) {
                m_tilesToRead.insert(segment.tileCoord);
            } else if (const QString uuid = m_document->pageUuidAt(segment.pageIndex); !uuid.isEmpty()) {
                m_pagesToRead.insert(uuid);
            }
        }
    }
}

QStringList DocumentSession::takePagesToRead()
{
    const std::set<QString> pages = std::exchange(m_pagesToRead, {});
    return QStringList(pages.cbegin(), pages.cend());
}

QVector<Document::TileCoord> DocumentSession::takeTilesToRead()
{
    const std::set<Document::TileCoord> tiles = std::exchange(m_tilesToRead, {});
    return QVector<Document::TileCoord>(tiles.cbegin(), tiles.cend());
}
