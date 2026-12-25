// ============================================================================
// TileReach - Implementation
// ============================================================================

#include "TileReach.h"

#include "Document.h"
#include "Page.h"

#include <algorithm>
#include <cmath>

namespace {

/// Tiles between an object's corner and its other end at most: beyond that,
/// something is wrong with the notebook.
constexpr int kMost = 100000;

int tilesOut(qreal beyond)
{
    if (beyond <= TileReach::kMargin) {
        return 0;
    }
    return static_cast<int>(std::min<qreal>(std::ceil(beyond / Document::EDGELESS_TILE_SIZE), kMost));
}

} // namespace

void TileReach::Span::add(const QRectF& bounds)
{
    left = std::max(left, tilesOut(-bounds.left()));
    top = std::max(top, tilesOut(-bounds.top()));
    right = std::max(right, tilesOut(bounds.right() - Document::EDGELESS_TILE_SIZE));
    bottom = std::max(bottom, tilesOut(bounds.bottom() - Document::EDGELESS_TILE_SIZE));
}

TileReach::Span TileReach::Span::fromJson(const QJsonArray& json)
{
    const auto number = [&](int i) { return std::clamp(json.at(i).toInt(), 0, kMost); };
    return {number(0), number(1), number(2), number(3)};
}

TileReach::Span TileReach::of(const Page& tile)
{
    Span span;
    for (const auto& object : tile.objects) {
        if (!Page::isDerived(*object)) {
            span.add(object->coveredRect());
        }
    }
    return span;
}

TileReach::Span TileReach::of(const QJsonObject& tileJson)
{
    Span span;
    const QJsonArray objects = tileJson.value(QLatin1String("objects")).toArray();
    for (const auto& value : objects) {
        const QJsonObject object = value.toObject();
        const auto number = [&](const char* name) { return object.value(QLatin1String(name)).toDouble(); };
        span.add(InsertedObject::turned(QRectF(number("x"), number("y"), number("width"), number("height")),
                                        number("rotation")));
    }
    return span;
}

qint64 TileReach::cells(const Span& span)
{
    return (qint64(span.left) + span.right + 1) * (qint64(span.top) + span.bottom + 1);
}

void TileReach::enter(TileCoord tile, const Span& span, bool on)
{
    if (cells(span) > kMostCells) {
        if (on) {
            m_large.append(tile);
        } else {
            m_large.removeOne(tile);
        }
        return;
    }
    for (int y = tile.second - span.top; y <= tile.second + span.bottom; ++y) {
        for (int x = tile.first - span.left; x <= tile.first + span.right; ++x) {
            const TileCoord cell(x, y);
            if (cell == tile) {
                continue;
            }
            if (on) {
                m_into[cell].append(tile);
            } else if (const auto it = m_into.find(cell); it != m_into.end()) {
                it->removeOne(tile);
                if (it->isEmpty()) {
                    m_into.erase(it);
                }
            }
        }
    }
}

bool TileReach::set(TileCoord tile, const Span& span)
{
    const auto it = m_spans.find(tile);
    if (it == m_spans.end() ? span.isNull() : it->second == span) {
        return false;
    }
    if (it != m_spans.end()) {
        enter(tile, it->second, false);
        m_spans.erase(it);
    }
    if (!span.isNull()) {
        m_spans.emplace(tile, span);
        enter(tile, span, true);
    }
    return true;
}

QVector<TileReach::TileCoord> TileReach::tiles() const
{
    QVector<TileCoord> tiles;
    for (const auto& entry : m_spans) {
        tiles.append(entry.first);
    }
    return tiles;
}

TileReach::Span TileReach::at(TileCoord tile) const
{
    const auto it = m_spans.find(tile);
    return it == m_spans.end() ? Span() : it->second;
}

void TileReach::clear()
{
    m_spans.clear();
    m_into.clear();
    m_large.clear();
}

QVector<TileReach::TileCoord> TileReach::into(TileCoord first, TileCoord last) const
{
    QVector<TileCoord> tiles;
    if (m_spans.empty()) {
        return tiles;
    }
    const auto add = [&](TileCoord tile) {
        const bool among = tile.first >= first.first && tile.first <= last.first
            && tile.second >= first.second && tile.second <= last.second;
        if (!among) {
            tiles.append(tile);
        }
    };
    if (!m_into.isEmpty()) {
        for (int y = first.second; y <= last.second; ++y) {
            for (int x = first.first; x <= last.first; ++x) {
                if (const auto it = m_into.constFind({x, y}); it != m_into.cend()) {
                    std::for_each(it->cbegin(), it->cend(), add);
                }
            }
        }
    }
    for (const TileCoord& tile : m_large) {
        const Span span = at(tile);
        if (tile.first - span.left <= last.first && tile.first + span.right >= first.first
            && tile.second - span.top <= last.second && tile.second + span.bottom >= first.second) {
            add(tile);
        }
    }
    std::sort(tiles.begin(), tiles.end(), Document::inDrawingOrder);
    tiles.erase(std::unique(tiles.begin(), tiles.end()), tiles.end());
    return tiles;
}
