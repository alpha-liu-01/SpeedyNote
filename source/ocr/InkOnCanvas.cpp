#include "InkOnCanvas.h"

#include "../core/Page.h"

#include <algorithm>
#include <map>

namespace InkOnCanvas {

QVector<Line> linesOf(const Document& document, const QVector<Document::TileCoord>& tiles)
{
    std::map<Document::TileCoord, const Page*> loaded;
    const auto look = [&](const Document::TileCoord& tile) {
        if (loaded.find(tile) == loaded.end()) {
            loaded[tile] = document.isTileLoaded(tile) ? document.getTile(tile.first, tile.second) : nullptr;
        }
        return loaded[tile];
    };
    QVector<Document::TileCoord> all = tiles;
    for (const Document::TileCoord& tile : tiles) {
        if (const Page* page = look(tile)) {
            for (const InkText::Tile& other : page->inkText.with) {
                if (!all.contains(other)) {
                    all.append(other);
                }
            }
        }
    }
    // Which strokes there are. In tiles that aren't loaded, nothing was changed
    std::map<Document::TileCoord, QSet<QString>> ids;
    const auto isThere = [&](const Document::TileCoord& tile, const QString& id) {
        auto known = ids.find(tile);
        if (known == ids.end()) {
            known = ids.emplace(tile, QSet<QString>()).first;
            if (const Page* page = look(tile)) {
                for (const auto& layer : page->vectorLayers) {
                    if (layer && layer->visible) {
                        for (const VectorStroke& stroke : std::as_const(*layer).strokes()) {
                            known->second.insert(stroke.id);
                        }
                    }
                }
            }
        }
        return known->second.contains(id);
    };

    QVector<Line> lines;
    QVector<InkLine> inOrder;
    for (const Document::TileCoord& tile : std::as_const(all)) {
        const Page* page = look(tile);
        if (!page) {
            continue;
        }
        bool anyAway = false;
        for (const InkText::Tile& other : page->inkText.with) {
            anyAway = anyAway || (!look(other) && document.tileExistsOnDisk(other));
        }
        for (InkLine line : page->inkText.lines) {
            const bool whole = std::all_of(line.strokes.cbegin(), line.strokes.cend(), [&](const QString& id) { return isThere(tile, id); })
                && std::all_of(line.beside.cbegin(), line.beside.cend(), [&](const QString& id) {
                       return anyAway || std::any_of(page->inkText.with.cbegin(), page->inkText.with.cend(),
                                                     [&](const InkText::Tile& other) { return isThere(other, id); });
                   });
            if (!whole) {
                continue;
            }
            line.translate({tile.first * double(Document::EDGELESS_TILE_SIZE), tile.second * double(Document::EDGELESS_TILE_SIZE)});
            lines.append({line, tile});
            inOrder.append(line);
        }
    }
    InkText::sort(inOrder);
    QVector<Line> sorted;
    for (const InkLine& line : std::as_const(inOrder)) {
        const auto it = std::find_if(lines.begin(), lines.end(), [&](const Line& other) { return other.line.at == line.at && other.line.strokes == line.strokes; });
        if (it != lines.end()) {
            sorted.append(*it);
            lines.erase(it);
        }
    }
    return sorted;
}

} // namespace InkOnCanvas
