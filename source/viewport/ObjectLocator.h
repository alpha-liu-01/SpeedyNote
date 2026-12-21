#pragma once

// ============================================================================
// ObjectLocator - which loaded page or tile holds an object (R1 Task 6.0)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// Selection overlays, hit tests, drags and the object commands all need the
// container of an object they hold. Walking the loaded pages or tiles for it
// costs O(loaded containers) per call - O(page count) for a document that is
// not lazily loaded - and several of those calls ran per frame.
//
// The locator remembers where each object was found. A remembered location is
// checked before it is used (the container must be loaded and still hold the
// object), so it can never answer wrong: an object that moved, or a container
// that was evicted, misses once and is walked for again. Document has no change
// events to keep an exact index from; checking costs O(objects in the container).
//
// Never loads a page or tile.
// ============================================================================

#include "../core/Document.h"  // Document::TileCoord

#include <QHash>
#include <QString>

class InsertedObject;
class Page;

class ObjectLocator {
public:
    /// Where an object is. Empty when it is in no loaded container.
    struct Location {
        Page* container = nullptr;
        InsertedObject* object = nullptr;
        int pageIndex = -1;                  ///< Paged mode; -1 in edgeless
        Document::TileCoord tile = {0, 0};   ///< Edgeless mode

        explicit operator bool() const { return container != nullptr; }
    };

    /// Forget everything; locate in @p document from now on (may be null).
    void setDocument(Document* document);

    /**
     * @brief The loaded container holding the object with @p objectId.
     * @param hintPage Paged mode: a page to try first on a miss (usually the
     *        current page), or -1.
     */
    Location locate(const QString& objectId, int hintPage = -1) const;
    /// As above, for this very object (the id must also resolve to @p object).
    Location locate(const InsertedObject* object, int hintPage = -1) const;

    /// Drop what is remembered for @p objectId (it was deleted).
    void forget(const QString& objectId);
    void clear();

    /// Lookups that had to walk the loaded containers (for tests).
    int walkCount() const { return m_walks; }

private:
    struct Entry {
        int pageIndex = -1;
        Document::TileCoord tile = {0, 0};
    };

    /// The remembered entry still holds @p objectId: fill @p out.
    bool verify(const Entry& entry, const QString& objectId, Location* out) const;
    /// Try one container; remember and fill @p out on a hit.
    bool probe(Page* container, int pageIndex, Document::TileCoord tile,
               const QString& objectId, Location* out) const;
    void remember(const QString& objectId, const Location& where) const;

    Document* m_document = nullptr;
    mutable QHash<QString, Entry> m_entries;
    mutable int m_walks = 0;

    /// Entries are cheap, but deleted objects are never reported by the
    /// document; start over past this many rather than grow without bound.
    static constexpr int kMaxEntries = 8192;
};
