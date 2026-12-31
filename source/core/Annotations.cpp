// ============================================================================
// Annotations - Implementation
// ============================================================================

#include "Annotations.h"

#include "DocumentSession.h"
#include "NewId.h"
#include "Page.h"
#include "../objects/LinkObject.h"

#include <QCoreApplication>

#include <optional>

namespace Annotations {

namespace {

/// As old versions name a note that belongs to a longer text
constexpr int kTitleLength = 50;

QPointF tileOrigin(const Document::TileCoord& tile)
{
    return QPointF(tile.first, tile.second) * Document::EDGELESS_TILE_SIZE;
}

Page* pageOf(Document& notebook, const Where& where, bool load)
{
    if (notebook.isEdgeless()) {
        return notebook.getTile(where.tile.first, where.tile.second);
    }
    const int index = notebook.pageIndexByUuid(where.page);
    return index >= 0 && (load || notebook.isPageLoaded(index)) ? notebook.page(index) : nullptr;
}

LinkObject* findIn(Page* page, const QString& id)
{
    return page ? dynamic_cast<LinkObject*>(page->objectById(id)) : nullptr;
}

/// Changes @p link and notes how for undoing. False: nothing is different.
bool put(Document& notebook, UndoAction& action, const Where& where, LinkObject& link,
         const std::function<void(LinkObject&)>& change)
{
    UndoAction::ChangedLink step;
    step.id = link.id;
    step.before = link.toJson();
    change(link);
    step.after = link.toJson();
    if (step.before == step.after) {
        return false;
    }
    if (notebook.isEdgeless()) {
        step.tileCoord = where.tile;
        notebook.markTileDirty(where.tile);
    } else {
        step.pageIndex = notebook.pageIndexByUuid(where.page);
        notebook.markPageDirty(step.pageIndex);
    }
    action.links.append(step);
    return true;
}

} // namespace

LinkObject* find(Document& notebook, const Where& where) { return findIn(pageOf(notebook, where, true), where.id); }
LinkObject* findLoaded(Document& notebook, const Where& where) { return findIn(pageOf(notebook, where, false), where.id); }

QPointF origin(const Where& where) { return where.page.isEmpty() ? tileOrigin(where.tile) : QPointF(); }

bool change(DocumentSession& session, const SessionView* view, const Where& where,
            const std::function<void(LinkObject&)>& change)
{
    Document* notebook = session.document();
    LinkObject* link = notebook && !notebook->isReadOnly() ? find(*notebook, where) : nullptr;
    if (!link) {
        return false;
    }
    const DocumentSession::ChangeFrom from(session, DocumentSession::Origin::View, view);
    UndoAction action;
    action.type = UndoAction::LinkChange;
    if (!put(*notebook, action, where, *link, change)) {
        return false;
    }
    session.push(action);
    return true;
}

bool attach(DocumentSession& session, const SessionView* view, const Where& where, const LinkSlot& thing,
            const QVector<UndoAction::ChangedNote>& notes)
{
    Document* notebook = session.document();
    LinkObject* link = notebook && !notebook->isReadOnly() ? find(*notebook, where) : nullptr;
    if (!link) {
        return false;
    }
    const DocumentSession::ChangeFrom from(session, DocumentSession::Origin::View, view);
    UndoAction action;
    action.type = UndoAction::LinkChange;
    action.notes = notes;
    put(*notebook, action, where, *link, [&](LinkObject& l) { l.attach(thing); });
    session.push(action);
    return true;
}

MarkdownNote newNote(const QString& about)
{
    MarkdownNote note;
    note.id = NewId::make();
    note.title = about.isEmpty() ? QCoreApplication::translate("DocumentViewport", "Untitled Note") : about.left(kTitleLength);
    return note;
}

bool detach(DocumentSession& session, const SessionView* view, const Where& where, int index)
{
    Document* notebook = session.document();
    LinkObject* link = notebook && !notebook->isReadOnly() ? find(*notebook, where) : nullptr;
    if (!link || index < 0 || index >= link->linkSlots.size() || link->linkSlots.at(index).isEmpty()) {
        return false;
    }
    const DocumentSession::ChangeFrom from(session, DocumentSession::Origin::View, view);
    const LinkSlot thing = link->linkSlots.at(index);
    UndoAction action;
    action.type = UndoAction::LinkChange;
    put(*notebook, action, where, *link, [index](LinkObject& l) { l.detach(index); });

    if (thing.type == LinkSlot::Type::Markdown) {
        if (const QByteArray data = notebook->noteData(thing.markdownNoteId); !data.isNull()) {
            action.notes.append({thing.markdownNoteId, data, {}});
            notebook->deleteNoteFile(thing.markdownNoteId);
        }
    } else if (thing.type == LinkSlot::Type::Position && thing.targetSlotIndex >= 0) {
        // Made in pairs by the old UI. Only if the other end still says so
        const Where other{thing.isEdgelessTarget ? QString() : thing.targetPageUuid,
                          {thing.edgelessTileX, thing.edgelessTileY}, thing.targetObjectId};
        LinkObject* partner = find(*notebook, other);
        const LinkSlot back = partner ? partner->linkSlots.value(thing.targetSlotIndex) : LinkSlot();
        if (back.type == LinkSlot::Type::Position && back.targetObjectId == where.id && back.targetSlotIndex == index) {
            put(*notebook, action, other, *partner, [&](LinkObject& l) { l.detach(thing.targetSlotIndex); });
        }
    }
    session.push(action);
    return true;
}

void noteWritten(DocumentSession& session, const Where& where, const QString& note, const QByteArray& before)
{
    Document* notebook = session.document();
    const QByteArray now = notebook ? notebook->noteData(note) : QByteArray();
    if (now == before) {
        return;
    }
    UndoAction action;
    action.type = UndoAction::LinkChange;
    action.notes.append({note, before, now});
    // Which page to show when it is undone
    if (notebook->isEdgeless()) {
        action.objectTileCoord = where.tile;
    } else {
        action.objectPageIndex = notebook->pageIndexByUuid(where.page);
    }
    session.push(action);
}

Target target(Document& notebook, const LinkSlot& place)
{
    Target to;
    if (place.type != LinkSlot::Type::Position || place.isEdgelessTarget != notebook.isEdgeless()) {
        return to;
    }
    to.page = place.isEdgelessTarget ? QString() : place.targetPageUuid;
    to.at = place.targetPosition;
    to.exists = place.isEdgelessTarget || notebook.pageIndexByUuid(place.targetPageUuid) >= 0;
    if (!place.targetObjectId.isEmpty()) {
        const Where where{to.page, {place.edgelessTileX, place.edgelessTileY}, place.targetObjectId};
        if (const LinkObject* link = find(notebook, where)) {
            to.annotation = where;
            to.at = origin(where) + link->position + QPointF(link->size.width(), link->size.height()) / 2.0;
        }
    }
    return to;
}

} // namespace Annotations
