// ============================================================================
// NotebookText - Implementation
// ============================================================================

#include "NotebookText.h"

#include "../core/Page.h"

#include <algorithm>

namespace {

bool hasInk(const Page& page)
{
    return std::any_of(page.vectorLayers.cbegin(), page.vectorLayers.cend(), [](const auto& layer) { return layer && layer->visible && !layer->isEmpty(); });
}

} // namespace

NotebookText::Result NotebookText::of(Document& document, InkReader* reader, int page, const std::function<bool(const Part&)>& tell)
{
    if (document.isEdgeless()) {
        return ofCanvas(document, reader, tell);
    }
    Result result;
    const int first = page < 0 ? 0 : page, last = page < 0 ? document.pageCount() - 1 : page;
    for (int i = first; i <= last; ++i) {
        const bool wasLoaded = document.isPageLoaded(i);
        Part part;
        part.page = i;
        if (wasLoaded || document.pageNeedsFile(i)) {
            const Page* own = document.page(i);
            if (own && hasInk(*own)) {
                part.lines = own->inkText.linesOn(*own);
                if (document.isInkOutdated(*own)) {
                    InkReader::Result read;
                    if (reader) {
                        InkReader::Job job;
                        job.page = own->uuid;
                        job.also = document.alsoRead();
                        job.containers[{0, 0}] = [own] { return InkPieces::Container::of(*own); };
                        read = reader->readNow(job);
                    }
                    if (!reader || !read.failure.isEmpty()) {
                        ++result.notRead;
                        result.failure = read.failure;
                    } else if (!read.read.isEmpty()) {
                        part.lines = read.read.constFirst().text.lines;
                    }
                }
            }
            if (!wasLoaded && !document.isPageDirty(i)) {
                document.evictPage(i);
            }
        }
        if (!tell(part)) {
            result.isComplete = false;
            break;
        }
    }
    return result;
}

NotebookText::Result NotebookText::ofCanvas(Document& document, InkReader* reader, const std::function<bool(const Part&)>& tell)
{
    Result result;
    QVector<Document::TileCoord> tiles = document.allKnownTileCoords();
    std::sort(tiles.begin(), tiles.end(), Document::inDrawingOrder);
    QHash<Document::TileCoord, InkText> read;  // (only the text)
    QVector<Document::TileCoord> loaded;
    const auto letGo = [&] {
        for (const Document::TileCoord& tile : std::as_const(loaded)) {
            if (!document.isTileDirty(tile)) {
                document.evictTile(tile);
            }
        }
        loaded.clear();
    };
    const auto tileAt = [&](const Document::TileCoord& tile) -> const Page* {
        if (!document.isTileLoaded(tile)) {
            if (!document.tileExistsOnDisk(tile)) {
                return nullptr;
            }
            loaded.append(tile);
        }
        return document.getTile(tile.first, tile.second);
    };
    const auto sourceOf = [&](const Document::TileCoord& tile) -> InkReader::Source {
        const Page* page = tileAt(tile);
        if (!page) {
            return {};
        }
        return [&read, page, tile] {
            InkPieces::Container container = InkPieces::Container::of(*page);
            if (const auto known = read.constFind(tile); known != read.cend()) {
                container.text = *known;
            }
            return container;
        };
    };

    Part all;
    for (const Document::TileCoord& tile : std::as_const(tiles)) {
        const Page* page = tileAt(tile);
        if (page && !read.contains(tile) && hasInk(*page) && document.isInkOutdated(tile)) {
            InkReader::Result now;
            if (reader) {
                InkReader::Job job;
                job.isCanvas = true;
                job.also = document.alsoRead();
                job.changed = {tile};
                job.containers[tile] = sourceOf(tile);
                now = reader->readNow(job, [&](const QVector<Document::TileCoord>& wanted) {
                    std::map<InkReader::Tile, InkReader::Source> more;
                    for (const Document::TileCoord& other : wanted) {
                        if (InkReader::Source source = sourceOf(other)) {
                            more[other] = std::move(source);
                        }
                    }
                    return more;
                });
            }
            if (!reader || !now.failure.isEmpty()) {
                ++result.notRead;
                result.failure = now.failure;
            }
            for (const InkReader::Read& part : std::as_const(now.read)) {
                read.insert(part.tile, part.text);
            }
        }
        letGo();
        if (!tell({})) {
            result.isComplete = false;
            return result;
        }
    }
    // A line may have been read with a tile that came later
    for (const Document::TileCoord& tile : std::as_const(tiles)) {
        QVector<InkLine> lines;
        if (const auto known = read.constFind(tile); known != read.cend()) {
            lines = known->lines;
        } else if (const Page* page = tileAt(tile)) {
            lines = page->inkText.linesOn(*page);
        }
        for (InkLine& line : lines) {
            line.translate(QPointF(tile.first, tile.second) * Document::EDGELESS_TILE_SIZE);
            all.lines.append(line);
        }
        letGo();
    }
    InkText::sort(all.lines);
    result.isComplete = tell(all);
    return result;
}
