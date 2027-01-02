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
#include "../objects/TextBoxObject.h"

#include <QElapsedTimer>
#include <QScopedValueRollback>

#include <algorithm>
#include <climits>
#include <functional>
#include <map>
#include <set>
#include <tuple>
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
    for (auto* objects : {&action.removedObjects, &action.addedObjects}) {
        for (auto& object : *objects) {
            use(object.pageIndex, object.pageUuid);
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

/// Takes some and puts others, of which there may be thousands: each layer is gone through once.
void replaceStrokes(Document* doc, const UndoAction& action, bool back)
{
    struct Change {
        StrokeSegment where;
        QSet<QString> gone;
        QVector<const StrokeSegment*> put;
    };
    std::map<std::tuple<int, Document::TileCoord, int>, Change> changes;  // by the layer
    const auto changeOf = [&](const StrokeSegment& segment) -> Change& {
        Change& change = changes[{segment.pageIndex, segment.tileCoord, layerIndexOf(action, segment)}];
        change.where = segment;
        return change;
    };
    for (const StrokeSegment& segment : back ? action.addedSegments : action.removedSegments) {
        changeOf(segment).gone.insert(segment.stroke.id);
    }
    for (const StrokeSegment& segment : back ? action.removedSegments : action.addedSegments) {
        changeOf(segment).put.append(&segment);
    }
    std::set<Document::TileCoord> emptied;
    for (auto& [key, change] : changes) {
        Page* container = containerOf(doc, change.where, !change.put.isEmpty());
        if (!container) {
            continue;
        }
        const auto takeFrom = [&change](VectorLayer* layer) {
            const qsizetype before = layer->strokeCount();
            layer->strokes().removeIf([&change](const VectorStroke& stroke) { return change.gone.contains(stroke.id); });
            return before - layer->strokeCount();
        };
        VectorLayer* const layer = layerOf(container, action, change.where);
        qsizetype taken = layer && !change.gone.isEmpty() ? takeFrom(layer) : 0;
        for (int i = 0; taken < change.gone.size() && i < container->layerCount(); ++i) {
            taken += takeFrom(container->layer(i));  // layers were merged since
            container->layer(i)->invalidateStrokeCache();
        }
        if (layer && !change.put.isEmpty()) {
            // Each at its place. The others keep their order
            std::stable_sort(change.put.begin(), change.put.end(), [](const StrokeSegment* a, const StrokeSegment* b) {
                return (a->zIndex < 0 ? INT_MAX : a->zIndex) < (b->zIndex < 0 ? INT_MAX : b->zIndex);
            });
            QVector<VectorStroke>& strokes = layer->strokes();
            QVector<VectorStroke> all;
            all.reserve(strokes.size() + change.put.size());
            qsizetype other = 0;
            for (const StrokeSegment* segment : std::as_const(change.put)) {
                while (other < strokes.size() && (segment->zIndex < 0 || all.size() < segment->zIndex)) {
                    all.append(std::move(strokes[other++]));
                }
                all.append(segment->stroke);
            }
            while (other < strokes.size()) {
                all.append(std::move(strokes[other++]));
            }
            strokes = std::move(all);
        }
        if (layer) {
            layer->invalidateStrokeCache();
        }
        markChanged(doc, change.where);
        if (doc->isEdgeless()) {
            emptied.insert(change.where.tileCoord);
        }
    }
    for (const auto& [x, y] : emptied) {
        doc->removeTileIfEmpty(x, y);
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

void correctInk(Document* doc, const UndoAction& action, bool back)
{
    const QVector<Says>& wanted = back ? action.saysBefore : action.saysAfter;
    for (qsizetype i = 0; i < action.segments.size(); ++i) {
        const StrokeSegment& segment = action.segments[i];
        Page* container = containerOf(doc, segment, false);
        VectorLayer* layer = container ? layerWith(container, action, segment) : nullptr;
        if (!layer) continue;
        for (VectorStroke& stroke : layer->strokes()) {
            if (stroke.id == segment.stroke.id) {
                wanted.value(i).writeTo(stroke);
                break;
            }
        }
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
    nameLayers(action);
    noteInk(action);
    noteChangedSince(action);
    m_undoStack.push(std::move(action));
    trimHistory();
    m_redoStack.clear();
    ++m_historyState;
    tellViews([](SessionView* view) { view->historyChanged(); });
}

void DocumentSession::noteChangedSince(const UndoAction& action)
{
    const auto open = m_open.lock();
    if (!open || open->isClosed || action.steps == open) {
        return;
    }
    for (const auto* segments : {&action.segments, &action.removedSegments, &action.addedSegments}) {
        for (const StrokeSegment& segment : *segments) {
            open->changedSince.insert(segment.stroke.id);
        }
    }
}

void DocumentSession::nameLayers(UndoAction& action)
{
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
    if (stack.isEmpty() || !m_document || m_all.steps) {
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
    } else if (action.type == UndoAction::RemakeAllInk) {
        action.steps->isClosed = true;
        m_all = {action.steps, back, {}};
        for (int part = action.steps->count() - 1; part >= 0; --part) {
            m_all.left.append(part);
        }
        goOnWithAll();
    } else {
        apply(action, back);
        if (!m_document->isEdgeless()) {
            const QVector<StrokeSegment>& compound = back ? action.removedSegments
                                                          : action.addedSegments;
            const int objectSide = back ? action.objectOldPageIndex : action.objectNewPageIndex;
            step.focusPage = !action.segments.isEmpty() ? action.segments.first().pageIndex
                : !compound.isEmpty()                   ? compound.first().pageIndex
                : !action.links.isEmpty()               ? action.links.first().pageIndex
                : !(back ? action.removedObjects : action.addedObjects).isEmpty()
                      ? (back ? action.removedObjects : action.addedObjects).first().pageIndex
                : action.objectPageIndex >= 0           ? action.objectPageIndex
                                                        : objectSide;
        }
        noteInk(action);
        noteChangedSince(action);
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
    case UndoAction::RemakeInk:
        takeObjects(back ? action.addedObjects : action.removedObjects);
        replaceStrokes(doc, action, back);
        putObjects(back ? action.removedObjects : action.addedObjects);
        break;
    case UndoAction::RemakeAllInk:
        break;  // see goOnWithAll()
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
    case UndoAction::CorrectInk:
        correctInk(doc, action, back);
        break;
    case UndoAction::PageDelete:
    case UndoAction::PageInsert:
    case UndoAction::PageMove:
        break;  // see step()
    }
}

// ===== Ink made into something else =====

void DocumentSession::takeObjects(const QVector<UndoAction::ChangedObject>& objects)
{
    for (const UndoAction::ChangedObject& object : objects) {
        forgetObject(object.id);
        const auto [x, y] = object.tileCoord;
        Page* container = m_document->isEdgeless() ? m_document->getTile(x, y) : m_document->page(object.pageIndex);
        if (!container) {
            continue;
        }
        container->removeObject(object.id);
        if (m_document->isEdgeless()) {
            m_document->markTileDirty(object.tileCoord);
            m_document->removeTileIfEmpty(x, y);
        } else {
            m_document->markPageDirty(object.pageIndex);
        }
    }
}

void DocumentSession::putObjects(const QVector<UndoAction::ChangedObject>& objects)
{
    for (const UndoAction::ChangedObject& object : objects) {
        const auto [x, y] = object.tileCoord;
        Page* container = m_document->isEdgeless() ? m_document->getOrCreateTile(x, y) : m_document->page(object.pageIndex);
        std::unique_ptr<InsertedObject> made = container ? InsertedObject::fromJson(object.data) : nullptr;
        if (!made) {
            continue;
        }
        container->addObject(std::move(made));
        m_document->isEdgeless() ? m_document->markTileDirty(object.tileCoord) : m_document->markPageDirty(object.pageIndex);
    }
}

void DocumentSession::perform(UndoAction action, SessionView* view)
{
    if (!m_document) {
        return;
    }
    nameLayers(action);
    {
        const ChangeFrom from(*this, Origin::Program, view);
        apply(action, false);
    }
    push(std::move(action));
}

std::shared_ptr<StepsOnDisk> DocumentSession::beginAll()
{
    const auto steps = std::make_shared<StepsOnDisk>();
    UndoAction action;
    action.type = UndoAction::RemakeAllInk;
    action.steps = steps;
    push(std::move(action));
    m_open = steps;
    return steps;
}

bool DocumentSession::addToAll(const std::shared_ptr<StepsOnDisk>& steps, UndoAction action)
{
    if (!m_document || steps->isClosed) {
        return false;
    }
    if (!m_document->isEdgeless()) {
        forEachPage(action, [this](int index, QString& uuid) { uuid = index >= 0 ? m_document->pageUuidAt(index) : QString(); });
    }
    nameLayers(action);
    if (!steps->append(action)) {
        return false;
    }
    const ChangeFrom from(*this, Origin::Program);
    apply(action, false);
    noteInk(action);
    return true;
}

void DocumentSession::endAll(const std::shared_ptr<StepsOnDisk>& steps)
{
    steps->isClosed = true;
    letGo();
    if (steps->count() == 0) {
        m_undoStack.removeIf([&steps](const UndoAction& action) { return action.steps == steps; });
        m_redoStack.removeIf([&steps](const UndoAction& action) { return action.steps == steps; });
        ++m_historyState;
        tellViews([](SessionView* view) { view->historyChanged(); });
    }
}

void DocumentSession::goOnWithAll()
{
    constexpr int kMs = 12;  // at least one page, then as many as there is time for
    QElapsedTimer time;
    time.start();
    const bool isCanvas = m_document && m_document->isEdgeless();
    for (bool first = true; m_document && !m_all.left.isEmpty(); first = false) {
        // What is in memory can be seen, or soon will be
        const auto isHere = [&](int part) {
            if (!isCanvas) {
                return m_document->isPageLoaded(m_document->pageIndexByUuid(m_all.steps->page(part)));
            }
            const auto& tiles = m_all.steps->tiles(part);
            return std::any_of(tiles.cbegin(), tiles.cend(), [this](const Document::TileCoord& tile) { return m_document->isTileLoaded(tile); });
        };
        const auto here = first ? std::find_if(m_all.left.cbegin(), m_all.left.cend(), isHere) : m_all.left.cend();
        const int part = m_all.left.takeAt(here == m_all.left.cend() ? m_all.left.size() - 1 : here - m_all.left.cbegin());
        UndoAction action = m_all.steps->read(part);
        const int page = isCanvas ? -1 : m_document->pageIndexByUuid(m_all.steps->page(part));
        if (isCanvas) {
            for (const Document::TileCoord& tile : m_all.steps->tiles(part)) {
                if (!m_document->isTileLoaded(tile)) {
                    isPassing(tile);
                }
            }
        } else if (page < 0) {
            continue;
        } else if (!m_document->isPageLoaded(page)) {
            isPassing(page);
        }
        forEachPage(action, [this](int& index, const QString& uuid) { index = uuid.isEmpty() ? -1 : m_document->pageIndexByUuid(uuid); });
        const ChangeFrom from(*this, Origin::Undo);
        apply(action, m_all.back);
        noteInk(action);
        letGo(false);
        if (time.elapsed() >= kMs) {
            break;
        }
    }
    if (m_document && !m_all.left.isEmpty()) {
        m_goOn.start(0);
    } else {
        m_all = {};
        letGo();
        tellViews([](SessionView* view) { view->historyChanged(); });
    }
    emit goingOnChanged();
}

void DocumentSession::letGo(bool all)
{
    constexpr int kTogether = 50;  // (the first one to go writes them all)
    if (!m_document || (!all && m_passing.size() + m_passingTiles.size() < kTogether)) {
        return;
    }
    const QStringList pages = std::exchange(m_passing, {});
    const QVector<Document::TileCoord> tiles = std::exchange(m_passingTiles, {});
    if (!m_document->isLazyLoadEnabled()) {
        return;
    }
    const QScopedValueRollback<bool> atOnce(m_writeAtOnce, true);
    for (const QString& page : pages) {
        m_document->evictPage(m_document->pageIndexByUuid(page));
    }
    for (const Document::TileCoord& tile : tiles) {
        m_document->evictTile(tile);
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
