// ============================================================================
// DocumentSession - the undo history
// ============================================================================
// Undoing a step and redoing it are the same thing with the two sides swapped, so
// there is one function for both: @p back says which side is wanted.
// ============================================================================

#include "DocumentSession.h"

#include "MarkdownNote.h"
#include "Page.h"
#include "../layers/VectorLayer.h"
#include "../objects/ImageObject.h"
#include "../objects/LinkObject.h"
#include "../objects/OcrTextObject.h"
#include "../objects/TextBoxObject.h"

#include <algorithm>
#include <functional>
#include <utility>

namespace {

using StrokeSegment = UndoAction::StrokeSegment;

constexpr int kMaxSteps = 100;

/// Calls @p use for each page that @p action mentions, with its index and its UUID.
template <typename Action, typename Use>
void forEachPage(Action& action, Use use)
{
    for (auto* segments : {&action.segments, &action.removedSegments, &action.addedSegments}) {
        for (auto& segment : *segments) {
            use(segment.pageIndex, segment.pageUuid);
        }
    }
    for (auto& link : action.links) {
        use(link.pageIndex, link.pageUuid);
    }
    use(action.objectPageIndex, action.objectPageUuid);
    use(action.objectOldPageIndex, action.objectOldPageUuid);
    use(action.objectNewPageIndex, action.objectNewPageUuid);
}

QString uuidOf(const UndoAction::DeletedPageSnapshot& snapshot)
{
    return snapshot.pageJson.value(QLatin1String("uuid")).toString();
}

Page* containerOf(Document* doc, const StrokeSegment& segment, bool create)
{
    if (!doc->isEdgeless()) {
        return doc->page(segment.pageIndex);
    }
    const auto [x, y] = segment.tileCoord;
    return create ? doc->getOrCreateTile(x, y) : doc->getTile(x, y);
}

Page* containerOf(Document* doc, const UndoAction& action, bool create)
{
    if (!doc->isEdgeless()) {
        return doc->page(action.objectPageIndex);
    }
    const auto [x, y] = action.objectTileCoord;
    return create ? doc->getOrCreateTile(x, y) : doc->getTile(x, y);
}

void markChanged(Document* doc, const StrokeSegment& segment)
{
    if (doc->isEdgeless()) {
        doc->markTileDirty(segment.tileCoord);
    } else {
        doc->markPageDirty(segment.pageIndex);
    }
}

void markChanged(Document* doc, const UndoAction& action)
{
    if (doc->isEdgeless()) {
        doc->markTileDirty(action.objectTileCoord);
    } else {
        doc->markPageDirty(action.objectPageIndex);
    }
}

// ----- Strokes -----

/// Layer a segment belongs to: its own when it names one, else the action's.
int layerIndexOf(const UndoAction& action, const StrokeSegment& segment)
{
    return segment.layerIndex >= 0 ? segment.layerIndex : action.layerIndex;
}

/// That layer, wherever it is by now. If it is gone, the one in its place.
VectorLayer* layerOf(Page* container, const UndoAction& action, const StrokeSegment& segment)
{
    for (int i = 0; i < container->layerCount(); ++i) {
        if (container->layer(i)->id == segment.layerId) {
            return container->layer(i);
        }
    }
    return container->layer(qBound(0, layerIndexOf(action, segment), container->layerCount() - 1));
}

/// The layer that has the stroke: another one if layers were merged since.
VectorLayer* layerWith(Page* container, const UndoAction& action, const StrokeSegment& segment)
{
    const auto has = [&segment](const VectorLayer* layer) {
        return layer
               && std::any_of(layer->strokes().cbegin(), layer->strokes().cend(),
                              [&segment](const VectorStroke& s) { return s.id == segment.stroke.id; });
    };
    VectorLayer* expected = layerOf(container, action, segment);
    for (int i = 0; i < container->layerCount() && !has(expected); ++i) {
        if (has(container->layer(i))) {
            return container->layer(i);
        }
    }
    return expected;
}

void takeStrokes(Document* doc, const UndoAction& action, const QVector<StrokeSegment>& segments)
{
    for (const StrokeSegment& segment : segments) {
        Page* container = containerOf(doc, segment, false);
        if (!container) continue;
        if (VectorLayer* layer = layerWith(container, action, segment)) {
            layer->removeStroke(segment.stroke.id);
        }
        markChanged(doc, segment);
        if (doc->isEdgeless()) {
            doc->removeTileIfEmpty(segment.tileCoord.first, segment.tileCoord.second);
        }
    }
}

/// Where they were in the layer if that was recorded, else on top.
void putStrokes(Document* doc, const UndoAction& action, QVector<StrokeSegment> segments)
{
    // From the bottom up: each lands at an index that no later one shifts
    std::stable_sort(segments.begin(), segments.end(),
                     [](const StrokeSegment& a, const StrokeSegment& b) { return a.zIndex < b.zIndex; });
    for (const StrokeSegment& segment : std::as_const(segments)) {
        Page* container = containerOf(doc, segment, true);
        if (!container) continue;
        if (VectorLayer* layer = layerOf(container, action, segment)) {
            if (segment.zIndex >= 0) {
                layer->insertStroke(segment.zIndex, segment.stroke);
            } else {
                layer->addStroke(segment.stroke);
            }
        }
        markChanged(doc, segment);
    }
}

void recolorStrokes(Document* doc, const UndoAction& action, bool back)
{
    for (const StrokeSegment& segment : action.segments) {
        Page* container = containerOf(doc, segment, false);
        VectorLayer* layer = container ? layerWith(container, action, segment) : nullptr;
        if (!layer) continue;
        for (VectorStroke& stroke : layer->strokes()) {
            if (stroke.id == segment.stroke.id) {
                stroke.color = action.recolored(stroke.color, segment.stroke.color, back);
                break;
            }
        }
        layer->invalidateStrokeCache();
        markChanged(doc, segment);
    }
}

// ----- Objects -----

void putObject(Document* doc, const UndoAction& action)
{
    Page* container = containerOf(doc, action, true);
    std::unique_ptr<InsertedObject> object =
        container ? InsertedObject::fromJson(action.objectData) : nullptr;
    if (!object) {
        return;
    }
    auto* image = dynamic_cast<ImageObject*>(object.get());
    if (image && action.objectImageSnapshot.isNull() && action.objectImageEncodedData.isEmpty()) {
        doc->flushPendingImageWrites();
    }
    if (!object->loadAssets(doc->bundlePath()) && image) {
        QImage recovery = action.objectImageSnapshot;
        if (recovery.isNull() && !action.objectImageEncodedData.isEmpty()) {
            recovery.loadFromData(action.objectImageEncodedData);
        }
        if (!recovery.isNull()) {
            image->setSourceImage(recovery, action.objectImageEncodedData, action.objectImageFormat);
        }
    }
    container->addObject(std::move(object));
    markChanged(doc, action);
}

/// Position, size and all else of the object that @p action changed.
void setState(InsertedObject* object, const UndoAction& a, bool old)
{
    switch (a.type) {
    case UndoAction::ObjectMove:
        object->position = old ? a.objectOldPosition : a.objectNewPosition;
        break;
    case UndoAction::ObjectResize:
        if (!a.objectHasTextBoxState) {
            object->position = old ? a.objectOldPosition : a.objectNewPosition;
            object->size = old ? a.objectOldSize : a.objectNewSize;
            object->rotation = old ? a.objectOldRotation : a.objectNewRotation;
        } else if (auto* textBox = dynamic_cast<TextBoxObject*>(object)) {
            textBox->applyState(old ? a.objectOldTextBoxState : a.objectNewTextBoxState);
        }
        if (auto* image = dynamic_cast<ImageObject*>(object)) {
            image->maintainAspectRatio = old ? a.objectOldAspectLock : a.objectNewAspectLock;
        }
        break;
    case UndoAction::ObjectTextEdit:
        if (auto* textBox = dynamic_cast<TextBoxObject*>(object)) {
            textBox->applyState(old ? a.objectOldTextBoxState : a.objectNewTextBoxState);
        }
        break;
    case UndoAction::ObjectRegionChange:
        if (auto* link = dynamic_cast<LinkObject*>(object)) {
            link->region = old ? a.objectOldRegion : a.objectNewRegion;
            link->position = old ? a.objectOldPosition : a.objectNewPosition;
            link->size = old ? a.objectOldSize : a.objectNewSize;
            if (const QColor& tint = old ? a.objectOldIconColor : a.objectNewIconColor; tint.isValid()) {
                link->iconColor = tint;
            }
        }
        break;
    default:
        break;
    }
}

/// Gives an object the state of the wanted side. If it was on another page or tile
/// then, it goes there: its position is what decides about the tile.
void changeObject(Document* doc, const UndoAction& a, bool back)
{
    const bool edgeless = doc->isEdgeless();
    const bool elsewhere = edgeless
        ? a.objectOldTile != a.objectNewTile
        : a.objectOldPageIndex >= 0 && a.objectNewPageIndex >= 0
              && a.objectOldPageIndex != a.objectNewPageIndex;
    if (!elsewhere) {
        if (Page* container = containerOf(doc, a, false)) {
            if (InsertedObject* object = container->objectById(a.objectId)) {
                setState(object, a, back);
            }
            markChanged(doc, a);
        }
        return;
    }

    const Document::TileCoord fromTile = back ? a.objectNewTile : a.objectOldTile;
    const Document::TileCoord toTile = back ? a.objectOldTile : a.objectNewTile;
    const int fromPage = back ? a.objectNewPageIndex : a.objectOldPageIndex;
    const int toPage = back ? a.objectOldPageIndex : a.objectNewPageIndex;

    Page* source = edgeless ? doc->getTile(fromTile.first, fromTile.second) : doc->page(fromPage);
    std::unique_ptr<InsertedObject> object = source ? source->extractObject(a.objectId) : nullptr;
    if (!object) {
        return;
    }
    Page* target = edgeless ? doc->getOrCreateTile(toTile.first, toTile.second) : doc->page(toPage);
    if (!target) {
        source->addObject(std::move(object));  // rather than losing it
        return;
    }
    setState(object.get(), a, back);
    target->addObject(std::move(object));
    if (edgeless) {
        doc->markTileDirty(toTile);
        doc->markTileDirty(fromTile);
        doc->removeTileIfEmpty(fromTile.first, fromTile.second);
    } else {
        doc->markPageDirty(toPage);
        doc->markPageDirty(fromPage);
    }
}

// ----- Links and their notes -----

void changeLinks(Document* doc, const UndoAction& action, bool back)
{
    for (const UndoAction::ChangedLink& change : action.links) {
        const auto [x, y] = change.tileCoord;
        Page* container = doc->isEdgeless() ? doc->getTile(x, y) : doc->page(change.pageIndex);
        auto* link = container ? dynamic_cast<LinkObject*>(container->objectById(change.id)) : nullptr;
        if (!link) {
            continue;
        }
        link->loadFromJson(back ? change.before : change.after);
        if (doc->isEdgeless()) {
            doc->markTileDirty(change.tileCoord);
        } else {
            doc->markPageDirty(change.pageIndex);
        }
    }
}

void changeNotes(Document* doc, UndoAction& action, bool back)
{
    for (UndoAction::ChangedNote& note : action.notes) {
        // As it is now: it may have been written on since
        const QByteArray now = doc->noteData(note.id);
        if (!now.isNull()) {
            (back ? note.after : note.before) = now;
        }
        const QByteArray& wanted = back ? note.before : note.after;
        if (wanted.isNull()) {
            doc->deleteNoteFile(note.id);
        } else {
            doc->saveNote(MarkdownNote::fromData(note.id, wanted));
        }
    }
}

} // namespace

// ===== The history =====

void DocumentSession::push(UndoAction action)
{
    if (!m_document) {
        return;
    }
    if (!m_document->isEdgeless()) {
        forEachPage(action, [this](int index, QString& uuid) {
            uuid = index >= 0 ? m_document->pageUuidAt(index) : QString();
        });
    }
    for (auto* segments : {&action.segments, &action.removedSegments, &action.addedSegments}) {
        for (StrokeSegment& segment : *segments) {
            const int index = layerIndexOf(action, segment);
            if (m_document->isEdgeless()) {
                const auto& layers = m_document->edgelessLayers();
                segment.layerId = index < int(layers.size()) ? layers[size_t(index)].id : QString();
            } else if (const Page* page = containerOf(m_document, segment, false)) {
                segment.layerId = index < page->layerCount() ? page->layer(index)->id : QString();
            }
        }
    }
    m_undoStack.push(std::move(action));
    trimHistory();
    m_redoStack.clear();
    ++m_historyState;
    tellViews([](SessionView* view) { view->historyChanged(); });
}

void DocumentSession::clearHistory()
{
    m_undoStack.clear();
    m_redoStack.clear();
    tellViews([](SessionView* view) { view->historyChanged(); });
}

void DocumentSession::trimHistory()
{
    while (m_undoStack.size() > kMaxSteps) {
        m_undoStack.remove(0);
    }

    // Pictures that aren't saved yet are kept whole: 100 of a 4K screen would be
    // several GiB. The newest step stays in any case.
    const qint64 most = (sizeof(void*) >= 8 ? 512LL : 128LL) * 1024 * 1024;
    const auto bytesOf = [](const UndoAction& action) {
        return static_cast<qint64>(action.objectImageEncodedData.size())
            + static_cast<qint64>(action.objectImageSnapshot.sizeInBytes());
    };
    qint64 bytes = 0;
    for (const UndoAction& action : std::as_const(m_undoStack)) {
        bytes += bytesOf(action);
    }
    while (m_undoStack.size() > 1 && bytes > most) {
        bytes -= bytesOf(m_undoStack.first());
        m_undoStack.remove(0);
    }
}

std::optional<DocumentSession::Step> DocumentSession::step(bool back, SessionView* view)
{
    // This may add a step, which is then the one to undo, and leaves nothing to redo
    finishEditing(view);
    QStack<UndoAction>& stack = back ? m_undoStack : m_redoStack;
    if (stack.isEmpty() || !m_document) {
        return std::nullopt;
    }

    const std::shared_ptr<DocumentSession> alive = shared_from_this();
    const ChangeFrom from(*this, Origin::Undo, view);
    Step step;
    step.action = stack.pop();
    UndoAction& action = step.action;
    if (!m_document->isEdgeless()) {
        // Where the pages are now
        forEachPage(action, [this](int& index, const QString& uuid) {
            if (!uuid.isEmpty()) {
                index = m_document->pageIndexByUuid(uuid);
            }
        });
    }

    if (action.type == UndoAction::PageMove) {
        step.pageList = true;
        const auto& where = back ? action.movedFrom : action.movedTo;
        movePages(where);
        step.focusPage = m_document->pageIndexByUuid(where.isEmpty() ? QString() : where.first().uuid);
    } else if (action.type == UndoAction::PageDelete || action.type == UndoAction::PageInsert) {
        step.pageList = true;
        const PageListChanges asOne(*this);
        if ((action.type == UndoAction::PageDelete) == back) {
            restorePages(action);
        } else {
            removePages(action);
        }
        step.focusPage = qBound(0, action.focusPageIndex, m_document->pageCount() - 1);
    } else {
        apply(action, back);
        if (!m_document->isEdgeless()) {
            const QVector<StrokeSegment>& compound = back ? action.removedSegments
                                                          : action.addedSegments;
            const int objectSide = back ? action.objectOldPageIndex : action.objectNewPageIndex;
            step.focusPage = !action.segments.isEmpty() ? action.segments.first().pageIndex
                : !compound.isEmpty()                   ? compound.first().pageIndex
                : !action.links.isEmpty()               ? action.links.first().pageIndex
                : action.objectPageIndex >= 0           ? action.objectPageIndex
                                                        : objectSide;
        }
        if (UndoAction::affectsInk(action.type)) {
            for (const auto* segments :
                 {&action.segments, &action.removedSegments, &action.addedSegments}) {
                for (const StrokeSegment& segment : *segments) {
                    if (m_document->isEdgeless()) {
                        markOcrDirtyTile(segment.tileCoord);
                    } else {
                        markOcrDirtyPage(segment.pageIndex);
                    }
                }
            }
        }
    }

    (back ? m_redoStack : m_undoStack).push(action);
    ++m_historyState;
    tellViews([](SessionView* v) { v->historyChanged(); });
    return step;
}

void DocumentSession::apply(UndoAction& action, bool back)
{
    Document* const doc = m_document;
    changeNotes(doc, action, back);  // first: whoever hears of the object reads them
    switch (action.type) {
    case UndoAction::AddStroke:
    case UndoAction::RemoveStroke:
    case UndoAction::RemoveMultiple:
        if ((action.type == UndoAction::AddStroke) != back) {
            putStrokes(doc, action, action.segments);
        } else {
            takeStrokes(doc, action, action.segments);
        }
        break;
    case UndoAction::TransformSelection:
    case UndoAction::ErasePartial:
        takeStrokes(doc, action, back ? action.addedSegments : action.removedSegments);
        putStrokes(doc, action, back ? action.removedSegments : action.addedSegments);
        break;
    case UndoAction::RecolorStrokes:
        recolorStrokes(doc, action, back);
        break;
    case UndoAction::ObjectInsert:
    case UndoAction::ObjectDelete:
        if ((action.type == UndoAction::ObjectInsert) != back) {
            putObject(doc, action);
        } else {
            forgetObject(action.objectId);
            if (Page* container = containerOf(doc, action, false)) {
                container->removeObject(action.objectId);
                markChanged(doc, action);
                if (doc->isEdgeless()) {
                    doc->removeTileIfEmpty(action.objectTileCoord.first,
                                           action.objectTileCoord.second);
                }
            }
        }
        break;
    case UndoAction::ObjectMove:
    case UndoAction::ObjectResize:
    case UndoAction::ObjectTextEdit:
    case UndoAction::ObjectRegionChange:
        changeObject(doc, action, back);
        break;
    case UndoAction::LinkChange:
        changeLinks(doc, action, back);
        break;
    case UndoAction::ObjectAffinityChange:
        if (Page* container = containerOf(doc, action, false)) {
            container->updateObjectAffinity(action.objectId, back ? action.objectOldAffinity
                                                                  : action.objectNewAffinity);
            markChanged(doc, action);
        }
        break;
    case UndoAction::OcrLockChange:
        applyOcrLock(action, back ? !action.ocrLockNewState : action.ocrLockNewState);
        break;
    case UndoAction::OcrConvertToTextBox:
        if (back) {
            revertOcrConversion(action);
        } else {
            applyOcrConversion(action);
        }
        break;
    case UndoAction::PageDelete:
    case UndoAction::PageInsert:
    case UndoAction::PageMove:
        break;  // see step()
    }
}

// ===== Whole pages =====

void DocumentSession::removePages(UndoAction& action)
{
    // From the last one on: the places of the others stay, and are looked up only once
    std::vector<std::pair<int, UndoAction::DeletedPageSnapshot*>> pages;
    for (UndoAction::DeletedPageSnapshot& snapshot : action.deletedPages) {
        if (const int index = m_document->pageIndexByUuid(uuidOf(snapshot)); index >= 0) {
            pages.emplace_back(index, &snapshot);
        }
    }
    std::sort(pages.begin(), pages.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [index, taken] : pages) {
        UndoAction::DeletedPageSnapshot& snapshot = *taken;
        // As it is now: not everything that changes a page is a step of its own
        if (const Page* page = m_document->page(index)) {
            snapshot.pageJson = page->toJson();
            if (page->backgroundType == Page::BackgroundType::PDF) {
                m_document->retainPdfSourceForUndo(page->pdfSourceId);
            }
        }
        m_document->removePage(index);
    }
}

void DocumentSession::movePages(const QVector<UndoAction::MovedPage>& where)
{
    // Pages may have come and gone since, so each goes after the page it belongs after
    QSet<QString> moving;
    QHash<QString, QString> follower;
    for (const UndoAction::MovedPage& page : where) {
        if (m_document->pageIndexByUuid(page.uuid) >= 0) {
            moving.insert(page.uuid);
        }
    }
    QStringList lost;  // the page before them is gone
    for (const UndoAction::MovedPage& page : where) {
        if (!moving.contains(page.uuid)) {
            continue;
        }
        if (page.after.isEmpty() || m_document->pageIndexByUuid(page.after) >= 0) {
            follower.insert(page.after, page.uuid);
        } else {
            lost.append(page.uuid);
        }
    }
    const QStringList order = m_document->pageOrder();
    QStringList next;
    next.reserve(order.size());
    const auto putFollowers = [&](QString after) {
        for (auto it = follower.constFind(after); it != follower.cend(); it = follower.constFind(after)) {
            after = *it;
            next.append(after);
        }
    };
    putFollowers({});
    for (const QString& uuid : order) {
        if (!moving.contains(uuid)) {
            next.append(uuid);
            putFollowers(uuid);
        }
    }
    for (const QString& uuid : std::as_const(lost)) {
        next.append(uuid);
        putFollowers(uuid);
    }
    m_document->setPageOrder(next);
}

void DocumentSession::restorePages(UndoAction& action)
{
    std::sort(action.deletedPages.begin(), action.deletedPages.end(),
              [](const auto& a, const auto& b) { return a.index < b.index; });
    bool first = true;
    for (UndoAction::DeletedPageSnapshot& snapshot : action.deletedPages) {
        // After the page it was after, wherever that is now: mostly at the same place, and
        // to look for it takes as long as there are pages
        if (snapshot.previousUuid.isEmpty()) {
            snapshot.index = 0;
        } else if (m_document->pageUuidAt(snapshot.index - 1) != snapshot.previousUuid) {
            const int previous = m_document->pageIndexByUuid(snapshot.previousUuid);
            snapshot.index = previous >= 0 ? previous + 1 : qMin(snapshot.index, m_document->pageCount());
        }
        m_document->restorePageFromSnapshot(snapshot.index, snapshot.pageJson);
        if (std::exchange(first, false)) {
            action.focusPageIndex = snapshot.index;
        }
    }
}

// ===== Recognized text =====

void DocumentSession::applyOcrLock(const UndoAction& action, bool locked)
{
    const auto lock = [&](Page* container) {
        bool found = false;
        for (const QString& id : action.ocrLockObjectIds) {
            if (auto* text = dynamic_cast<OcrTextObject*>(container->objectById(id))) {
                text->ocrLocked = locked;
                found = true;
            }
        }
        return found;
    };
    Page* container = containerOf(m_document, action, false);  // may have to be loaded
    if (!m_document->isEdgeless()) {
        if (container) {
            lock(container);
            markChanged(m_document, action);
        }
        return;
    }
    for (const Document::TileCoord& coord : m_document->allLoadedTileCoords()) {
        if (Page* tile = m_document->getTile(coord.first, coord.second); tile && lock(tile)) {
            m_document->markTileDirty(coord);
        }
    }
}

void DocumentSession::saveRecognizedText(Page* container, const UndoAction& action)
{
    markChanged(m_document, action);
    if (m_document->isEdgeless()) {
        m_document->saveTileOcr(action.objectTileCoord);
    } else {
        m_document->savePageOcr(container->uuid, container);
    }
    noteRecognizedText(m_document->isEdgeless() ? -1 : action.objectPageIndex);
}

void DocumentSession::applyOcrConversion(const UndoAction& action)
{
    Page* container = m_document ? containerOf(m_document, action, true) : nullptr;
    if (!container) {
        return;
    }
    for (const QString& strokeId : action.ocrSuppressedStrokeIdsAdded) {
        container->suppressedStrokeIds.insert(strokeId);
    }
    if (!action.ocrDismissedBlockKeyAdded.isEmpty()) {
        container->dismissedOcrBlockKeys.insert(action.ocrDismissedBlockKeyAdded);
    }

    const QString ocrId = action.ocrSourceObjectData.value(QStringLiteral("id")).toString();
    for (int i = container->ocrTextBlocks.size() - 1; i >= 0; --i) {
        if (container->ocrTextBlocks[i].id == ocrId) {
            container->ocrTextBlocks.removeAt(i);
            break;
        }
    }
    if (!ocrId.isEmpty()) {
        forgetObject(ocrId);
        container->removeObject(ocrId);
    }
    if (auto textBox = InsertedObject::fromJson(action.objectData)) {
        container->addObject(std::move(textBox));
    }
    saveRecognizedText(container, action);
}

void DocumentSession::revertOcrConversion(const UndoAction& action)
{
    Page* container = containerOf(m_document, action, true);
    if (!container) {
        return;
    }
    forgetObject(action.objectId);
    container->removeObject(action.objectId);

    // Only the ids this conversion added: a stroke suppressed by an earlier OCR
    // deletion must stay suppressed.
    for (const QString& strokeId : action.ocrSuppressedStrokeIdsAdded) {
        container->suppressedStrokeIds.remove(strokeId);
    }
    if (!action.ocrDismissedBlockKeyAdded.isEmpty()) {
        container->dismissedOcrBlockKeys.remove(action.ocrDismissedBlockKeyAdded);
    }
    if (action.ocrSourceBlockValid) {
        const int index = qBound(0, action.ocrSourceBlockIndex, container->ocrTextBlocks.size());
        container->ocrTextBlocks.insert(index, OcrTextBlock::fromJson(action.ocrSourceBlock));
    }

    const QJsonObject& source = action.ocrSourceObjectData;
    auto object = InsertedObject::fromJson(source);
    if (auto* text = dynamic_cast<OcrTextObject*>(object.get())) {
        text->showConfidence = source.value(QStringLiteral("uiShowConfidence")).toBool(false);
        text->ocrSnapEnabled = source.value(QStringLiteral("uiSnapEnabled")).toBool(false);
        text->ocrCjkGridMode = source.value(QStringLiteral("uiCjkGridMode")).toBool(false);
        text->ocrGridSpacing = source.value(QStringLiteral("uiGridSpacing")).toInt(32);
    }
    if (object) {
        container->addObject(std::move(object));
    }
    saveRecognizedText(container, action);
}
