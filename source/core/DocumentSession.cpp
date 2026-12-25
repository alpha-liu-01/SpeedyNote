// ============================================================================
// DocumentSession - Implementation (undo and redo are in DocumentUndo.cpp)
// ============================================================================

#include "DocumentSession.h"

#include "Page.h"

#include <QScopedValueRollback>

#include <algorithm>
#include <functional>
#include <utility>

DocumentSession::DocumentSession(Document* document)
    : m_document(document)
    , m_indexReader([this] { tellViews([](SessionView* view) { view->indexRead(); }); })
{
    document->setListener(this);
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
    m_ocrDirtyPages.clear();
    m_ocrDirtyTiles.clear();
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

void DocumentSession::pageChanged(int index)
{
    DocumentChange change;
    change.kind = DocumentChange::Kind::Content;
    change.page = index;
    report(change);
}

void DocumentSession::tileChanged(TileCoord coord)
{
    DocumentChange change;
    change.kind = DocumentChange::Kind::Content;
    change.tile = coord;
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
    tellViews([pageIndex](SessionView* view) { view->recognizedTextChanged(pageIndex); });
}

bool DocumentSession::appendPage()
{
    return m_document && m_document->addPage();
}

bool DocumentSession::insertPage(int index)
{
    if (!m_document) {
        return false;
    }
    finishEditing(m_activeView);
    return m_document->insertPage(index);
}

bool DocumentSession::movePage(int from, int to)
{
    if (!m_document) {
        return false;
    }
    finishEditing(m_activeView);
    return m_document->movePage(from, to);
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

    UndoAction action;
    action.type = UndoAction::PageInsert;
    const int first = result.destStartIndex >= 0 ? result.destStartIndex : destIndex;
    QSet<QString> pdfs;
    for (int k = 0; k < result.insertedPageJson.size(); ++k) {
        UndoAction::DeletedPageSnapshot snapshot;
        snapshot.index = first + k;
        snapshot.pageJson = result.insertedPageJson[k];
        snapshot.previousUuid = snapshot.index > 0 ? m_document->pageUuidAt(snapshot.index - 1)
                                                   : QString();
        action.deletedPages.append(snapshot);
        pdfs.insert(snapshot.pageJson.value(QStringLiteral("pdfSourceId")).toString());
    }
    pdfs.remove(QString());
    for (const QString& id : std::as_const(pdfs)) {
        m_document->retainPdfSourceForUndo(id);
    }
    action.focusPageIndex = qBound(0, first, m_document->pageCount() - 1);
    push(action);
    return action.focusPageIndex;
}

void DocumentSession::setPaperOfAllPages(const Paper& paper,
                                         const std::function<void(int, int)>& progress)
{
    if (!m_document || m_document->isReadOnly()) {
        return;
    }
    finishEditing(m_activeView);
    const ChangeFrom from(*this, Origin::Program);

    m_document->defaultBackgroundType = paper.type;
    m_document->defaultBackgroundColor = paper.color;
    m_document->defaultGridColor = paper.gridColor;
    m_document->defaultGridSpacing = paper.gridSpacing;
    m_document->defaultLineSpacing = paper.lineSpacing;
    m_document->markModified();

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
    if (m_document->isEdgeless()) {
        QVector<Document::TileCoord> loaded;
        const auto unload = [&] {
            for (const Document::TileCoord& coord : std::as_const(loaded)) {
                m_document->evictTile(coord);
            }
            loaded.clear();
        };
        const QVector<Document::TileCoord> before = m_document->allLoadedTileCoords();
        const std::set<Document::TileCoord> keep(before.cbegin(), before.cend());
        const QVector<Document::TileCoord> all = m_document->allKnownTileCoords();
        int done = 0;
        for (const Document::TileCoord& coord : all) {
            ++done;
            if (apply(m_document->getTile(coord.first, coord.second))) {
                m_document->markTileDirty(coord);
            }
            if (m_document->isLazyLoadEnabled() && keep.count(coord) == 0) {
                loaded.append(coord);
                if (loaded.size() >= kTogether) {
                    unload();
                    if (progress) progress(done, all.size());
                }
            }
        }
        unload();
        return;
    }
    QVector<int> loaded;
    const auto unload = [&] {
        for (const int index : std::as_const(loaded)) {
            m_document->evictPage(index);
        }
        loaded.clear();
    };
    for (int i = 0; i < m_document->pageCount(); ++i) {
        const bool wasLoaded = m_document->isPageLoaded(i);
        if (!wasLoaded && !m_document->pageNeedsFile(i)) {
            continue;  // a PDF page with nothing on it
        }
        if (apply(m_document->page(i))) {
            m_document->markPageDirty(i);
        }
        if (!wasLoaded && m_document->isLazyLoadEnabled()) {
            loaded.append(i);
            if (loaded.size() >= kTogether) {
                unload();
                if (progress) progress(i + 1, m_document->pageCount());
            }
        }
    }
    unload();
}

// ===== Waiting for text recognition =====

void DocumentSession::markOcrDirtyPage(int pageIndex)
{
    if (const QString uuid = m_document ? m_document->pageUuidAt(pageIndex) : QString();
        !uuid.isEmpty()) {
        m_ocrDirtyPages.insert(uuid);
    }
}

std::set<int> DocumentSession::takeOcrDirtyPages()
{
    std::set<int> result;
    for (const QString& uuid : std::as_const(m_ocrDirtyPages)) {
        if (const int index = m_document ? m_document->pageIndexByUuid(uuid) : -1; index >= 0) {
            result.insert(index);
        }
    }
    m_ocrDirtyPages.clear();
    return result;
}

std::set<Document::TileCoord> DocumentSession::takeOcrDirtyTiles()
{
    return std::exchange(m_ocrDirtyTiles, {});
}
