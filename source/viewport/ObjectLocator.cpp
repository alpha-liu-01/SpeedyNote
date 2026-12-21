// ============================================================================
// ObjectLocator - Implementation
// ============================================================================

#include "ObjectLocator.h"

#include "../core/Page.h"
#include "../objects/InsertedObject.h"

void ObjectLocator::setDocument(Document* document)
{
    m_document = document;
    m_entries.clear();
}

void ObjectLocator::clear()
{
    m_entries.clear();
}

void ObjectLocator::forget(const QString& objectId)
{
    m_entries.remove(objectId);
}

ObjectLocator::Location ObjectLocator::locate(const InsertedObject* object, int hintPage) const
{
    if (!object) {
        return {};
    }
    Location where = locate(object->id, hintPage);
    return where.object == object ? where : Location{};
}

ObjectLocator::Location ObjectLocator::locate(const QString& objectId, int hintPage) const
{
    Location where;
    if (!m_document || objectId.isEmpty()) {
        return where;
    }

    // Remembered: O(objects in that container)
    const auto it = m_entries.constFind(objectId);
    if (it != m_entries.constEnd()) {
        if (verify(it.value(), objectId, &where)) {
            return where;
        }
        m_entries.erase(it);
    }

    // Walk the loaded containers once
    ++m_walks;
    if (m_document->isEdgeless()) {
        for (const auto& coord : m_document->allLoadedTileCoords()) {
            if (probe(m_document->getTile(coord.first, coord.second), -1, coord, objectId, &where)) {
                return where;
            }
        }
        return {};
    }
    if (hintPage >= 0 && m_document->isPageLoaded(hintPage)
        && probe(m_document->page(hintPage), hintPage, {0, 0}, objectId, &where)) {
        return where;
    }
    for (int i : m_document->loadedPageIndices()) {
        if (i != hintPage && probe(m_document->page(i), i, {0, 0}, objectId, &where)) {
            return where;
        }
    }
    return {};
}

bool ObjectLocator::verify(const Entry& entry, const QString& objectId, Location* out) const
{
    if (m_document->isEdgeless()) {
        // isTileLoaded first: getTile() would load an evicted tile from disk
        return m_document->isTileLoaded(entry.tile)
            && probe(m_document->getTile(entry.tile.first, entry.tile.second), -1, entry.tile,
                     objectId, out);
    }
    // isPageLoaded first: page() would load an evicted page
    return entry.pageIndex >= 0 && m_document->isPageLoaded(entry.pageIndex)
        && probe(m_document->page(entry.pageIndex), entry.pageIndex, {0, 0}, objectId, out);
}

bool ObjectLocator::probe(Page* container, int pageIndex, Document::TileCoord tile,
                          const QString& objectId, Location* out) const
{
    if (!container) {
        return false;
    }
    InsertedObject* object = container->objectById(objectId);
    if (!object) {
        return false;
    }
    out->container = container;
    out->object = object;
    out->pageIndex = pageIndex;
    out->tile = tile;
    remember(objectId, *out);
    return true;
}

void ObjectLocator::remember(const QString& objectId, const Location& where) const
{
    if (m_entries.size() >= kMaxEntries && !m_entries.contains(objectId)) {
        m_entries.clear();
    }
    Entry& entry = m_entries[objectId];
    entry.pageIndex = where.pageIndex;
    entry.tile = where.tile;
}
