#pragma once

// ============================================================================
// Annotations - what is attached to signs and highlights (beta1 Phase 5)
// ============================================================================
// A LinkObject has a list of notes, links and places. Everything that changes it for the
// new UI is here. Each is one step to undo, together with the files of notes that come or
// go, and works on pages that aren't in view: a link between two annotations has two ends.
//
// An annotation is named by where it is and its id, never by a pointer: what the user does
// next may come after its page has left the memory.
// ============================================================================

#include "Document.h"
#include "MarkdownNote.h"
#include "UndoAction.h"

#include <QColor>
#include <QPointF>
#include <QString>

#include <functional>

class DocumentSession;
class LinkObject;
class SessionView;
struct LinkSlot;

namespace Annotations {

struct Where {
    QString page;                          ///< Its UUID. Empty on a canvas without edges
    Document::TileCoord tile = {0, 0};
    QString id;

    bool isNull() const { return id.isEmpty(); }
    bool operator==(const Where& o) const { return id == o.id && page == o.page && tile == o.tile; }
    bool operator!=(const Where& o) const { return !(*this == o); }
};

/// Loads its page, if necessary. Null: it is gone.
LinkObject* find(Document& notebook, const Where& where);
/// Only if its page is in memory.
LinkObject* findLoaded(Document& notebook, const Where& where);
/// The page, or tile, on the canvas or in the notebook: what `position` is counted from.
QPointF origin(const Where& where);

/// @p view: which shows it already. False: it is gone, or nothing changed.
bool change(DocumentSession& session, const SessionView* view, const Where& where,
            const std::function<void(LinkObject&)>& change);

/// @p notes: whose files are there already
bool attach(DocumentSession& session, const SessionView* view, const Where& where, const LinkSlot& thing,
            const QVector<UndoAction::ChangedNote>& notes = {});
/// Without a file so far. It is called like the beginning of what is marked.
MarkdownNote newNote(const QString& about);
/// Takes the @p index th thing away: a note with its file, a link between two annotations at
/// both ends.
bool detach(DocumentSession& session, const SessionView* view, const Where& where, int index);

/// The note was written on. @p before: all of its file as it was. One step to undo.
void noteWritten(DocumentSession& session, const Where& where, const QString& note, const QByteArray& before);

/// Where a place leads to: with the annotation that is there, also if that was moved on its page.
struct Target {
    QString page;                          ///< Empty on a canvas without edges
    QPointF at;                            ///< On the page, or on the canvas
    Where annotation;                      ///< Null: only a place
    bool exists = false;
};
Target target(Document& notebook, const LinkSlot& place);

} // namespace Annotations
