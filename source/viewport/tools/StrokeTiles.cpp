// ============================================================================
// StrokeTiles - Implementation
// ============================================================================

#include "StrokeTiles.h"

#include "../../core/NewId.h"
#include "../../core/Page.h"
#include "../../layers/VectorLayer.h"

#include <QLineF>

#include <algorithm>
#include <cmath>

namespace StrokeTiles {

namespace {

constexpr qreal kTileSize = Document::EDGELESS_TILE_SIZE;
/// Shared points are equal except for rounding, as each tile has its own origin
/// and an eraser cuts each piece by itself.
constexpr qreal kSamePoint = 0.01;
/// A line that only grazes the corner of a tile gets no piece there.
constexpr qreal kShortestPassage = 2.0;
/// Building the lookup of a tile pays off from this many searches on.
constexpr int kSearchesWithoutLookup = 8;
constexpr qreal kPlaceSize = 4.0;

bool samePoint(const QPointF& a, const QPointF& b)
{
    return std::abs(a.x() - b.x()) <= kSamePoint && std::abs(a.y() - b.y()) <= kSamePoint;
}

struct Passage {
    Document::TileCoord tile;
    qreal length = 0;
};

/// The tiles that the line from @p a to @p b passes through, in order.
QVector<Passage> passages(const Document* doc, const QPointF& a, const QPointF& b)
{
    // Where it crosses the grid, as a part of its length
    QVector<qreal> cuts{0.0, 1.0};
    const auto addCuts = [&](qreal from, qreal to) {
        if (from == to) {
            return;
        }
        const qreal first = std::floor(std::min(from, to) / kTileSize) + 1;
        const qreal last = std::floor(std::max(from, to) / kTileSize);
        for (qreal line = first; line <= last; ++line) {
            cuts.append(std::clamp((line * kTileSize - from) / (to - from), 0.0, 1.0));
        }
    };
    addCuts(a.x(), b.x());
    addCuts(a.y(), b.y());
    std::sort(cuts.begin(), cuts.end());

    const qreal length = QLineF(a, b).length();
    QVector<Passage> all;
    for (qsizetype i = 1; i < cuts.size(); ++i) {
        const qreal part = cuts[i] - cuts[i - 1];
        if (part <= 0.0) {
            continue;
        }
        const Document::TileCoord tile =
            doc->tileCoordForPoint(a + (b - a) * ((cuts[i] + cuts[i - 1]) / 2.0));
        if (!all.isEmpty() && all.last().tile == tile) {
            all.last().length += part * length;
        } else {
            all.append({tile, part * length});
        }
    }
    return all;
}

/// The same, and those that are so close that rounding decides.
QVector<Document::TileCoord> tilesAlong(const Document* doc, const QPointF& a, const QPointF& b)
{
    QVector<Document::TileCoord> tiles;
    const auto add = [&](Document::TileCoord tile) {
        if (!tiles.contains(tile)) {
            tiles.append(tile);
        }
    };
    for (const Passage& passage : passages(doc, a, b)) {
        add(passage.tile);
    }
    for (const QPointF& point : {a, b}) {
        for (const qreal dx : {-kSamePoint, kSamePoint}) {
            for (const qreal dy : {-kSamePoint, kSamePoint}) {
                add(doc->tileCoordForPoint(point + QPointF(dx, dy)));
            }
        }
    }
    return tiles;
}

QPoint placeOf(const QPointF& local)
{
    return QPoint(static_cast<int>(std::floor(local.x() / kPlaceSize)),
                  static_cast<int>(std::floor(local.y() / kPlaceSize)));
}

} // namespace

QVector<TileSegment> splitIntoTileSegments(const Document* doc, const QVector<StrokePoint>& points, const QString& ids)
{
    QVector<TileSegment> segments;
    if (points.isEmpty() || !doc) {
        return segments;
    }

    TileSegment current;
    current.coord = doc->tileCoordForPoint(points.first().pos);
    current.points.append(points.first());
    QString joint;  // of the cut that the current piece starts with

    const auto finish = [&](bool cut) {
        const QString next = !cut ? QString() : ids.isEmpty() ? NewId::make() : NewId::from(ids, QStringLiteral("joint %1").arg(segments.size()));
        current.joints = StrokeJoints(joint, next);
        segments.append(current);
        joint = next;
    };
    for (qsizetype i = 1; i < points.size(); ++i) {
        const StrokePoint& point = points[i];
        const Document::TileCoord tile = doc->tileCoordForPoint(point.pos);
        const StrokePoint previous = current.points.last();
        current.points.append(point);
        if (tile == current.coord) {
            continue;
        }
        // The line across the border goes to both sides (BUG-DRW-004), and to
        // every tile between them
        const Document::TileCoord from = current.coord;
        finish(true);
        current.points = {previous, point};
        current.first = i - 1;
        for (const Passage& passage : passages(doc, previous.pos, point.pos)) {
            if (passage.tile != from && passage.tile != tile && passage.length >= kShortestPassage) {
                current.coord = passage.tile;
                finish(true);
            }
        }
        current.coord = tile;
    }
    finish(false);
    return segments;
}

namespace {

/// Of the ink as it was written, for each piece it has now that it is tidied: the one in the
/// same tile, as that is where another device may have changed it
StrokeWas::Pieces inkIdsFor(const Document* doc, const VectorStroke& stroke, const QVector<TileSegment>& segments)
{
    const StrokeWas::Pieces all = stroke.was.all();
    QVector<StrokePoint> points = stroke.points;
    const QVector<QPointF> at = stroke.was.at();
    for (qsizetype i = 0; i < points.size(); ++i) {
        points[i].pos = at[i];
    }
    QVector<TileSegment> before = splitIntoTileSegments(doc, points, all.first().id);
    const bool isKnown = before.size() == all.size();
    QVector<bool> isTaken(all.size(), false);
    StrokeWas::Pieces ids;
    for (qsizetype i = 0; i < segments.size(); ++i) {
        StrokeWas::Piece id;
        for (qsizetype k = 0; isKnown && id.id.isEmpty() && k < before.size(); ++k) {
            if (!isTaken[k] && before[k].coord == segments[i].coord) {
                isTaken[k] = true;
                id = all[k];
            }
        }
        if (id.id.isEmpty() && i == 0 && !isKnown) {
            id = all.first();
        }
        ids.append(id.id.isEmpty() ? StrokeWas::Piece{NewId::from(all.first().id, QStringLiteral("tidied %1").arg(i)), {}} : id);
    }
    return ids;
}

} // namespace

QVector<QPair<Document::TileCoord, VectorStroke>> piecesFor(const Document* doc, const VectorStroke& stroke, const StrokeWas::Pieces& ids)
{
    QVector<QPair<Document::TileCoord, VectorStroke>> pieces;
    const QVector<TileSegment> segments = splitIntoTileSegments(doc, stroke.points, ids.value(0).id);
    const StrokeWas::Pieces inkIds = stroke.isTidied() ? inkIdsFor(doc, stroke, segments) : StrokeWas::Pieces();
    for (qsizetype i = 0; i < segments.size(); ++i) {
        const TileSegment& segment = segments[i];
        VectorStroke piece = stroke;  // colour, thickness and what else it has
        piece.id = ids.isEmpty() ? NewId::make() : ids.size() == segments.size() ? ids[i].id
            : NewId::from(ids.first().id, QStringLiteral("piece %1 of %2").arg(i).arg(segments.size()));
        piece.joints = segment.joints;
        piece.part = !ids.isEmpty() && ids.size() == segments.size() ? ids[i].part : segments.size() > 1 ? StrokePart() : piece.part;
        piece.points = segment.points;
        if (stroke.isTidied() && segments.size() > 1) {
            piece.was = StrokeWas(inkIds[i].id, stroke.was.at().mid(segment.first, segment.points.size()), stroke.was.made(), inkIds[i].part)
                            .withPieces(stroke.was.all(), stroke.points.size());
        }
        piece.translate(-tileOrigin(segment.coord));
        pieces.append({segment.coord, piece});
    }
    return pieces;
}

QVector<QPair<Document::TileCoord, VectorStroke>> addToEdgelessTiles(
    Document* doc, const VectorStroke& stroke, int layerIndex)
{
    QVector<QPair<Document::TileCoord, VectorStroke>> added;
    if (!doc || stroke.points.isEmpty()) {
        return added;
    }
    const QVector<QPair<Document::TileCoord, VectorStroke>> pieces = piecesFor(doc, stroke);
    for (const auto& [coord, piece] : pieces) {
        Page* tile = doc->getOrCreateTile(coord.first, coord.second);
        if (!tile) continue;
        while (tile->layerCount() <= layerIndex) {
            tile->addLayer(QString("Layer %1").arg(tile->layerCount() + 1));
        }
        VectorLayer* layer = tile->layer(layerIndex);
        if (!layer) continue;
        layer->addStroke(piece);  // updates the cache incrementally
        doc->markTileDirty(coord, true);
        added.append({coord, piece});
    }
    return added;
}

// ============================================================================
// Whole strokes
// ============================================================================

VectorStroke WholeStroke::joined() const
{
    VectorStroke stroke;
    if (pieces.isEmpty()) {
        return stroke;
    }
    stroke = pieces.first().stroke;
    stroke.part = pieces.size() > 1 ? StrokePart() : stroke.part;
    stroke.joints = StrokeJoints();
    stroke.points.clear();
    const bool tidied = std::all_of(pieces.cbegin(), pieces.cend(), [](const StrokePiece& piece) { return piece.stroke.isTidied(); });
    QVector<QPointF> was;
    for (qsizetype i = 0; i < pieces.size(); ++i) {
        const QPointF origin = tileOrigin(pieces[i].tile);
        const QVector<StrokePoint>& points = pieces[i].stroke.points;
        for (qsizetype k = i == 0 ? 0 : 2; k < points.size(); ++k) {
            StrokePoint point = points[k];
            point.pos += origin;
            stroke.points.append(point);
        }
        if (tidied) {
            const QVector<QPointF> at = pieces[i].stroke.was.at();
            for (qsizetype k = i == 0 ? 0 : 2; k < at.size(); ++k) {
                was.append(at[k] + origin);
            }
        }
    }
    if (tidied) {
        const StrokeWas first = stroke.was;
        if (first.points() == 0 || first.points() == was.size()) {
            const StrokeWas::Pieces all = first.all();
            stroke.was = StrokeWas(all.first().id, was, first.made(), all.size() > 1 ? StrokePart() : all.first().part).withPieces(all.size() > 1 ? all : StrokeWas::Pieces(), 0);
        } else {
            // Some of it was erased. What is left never had an id of its own
            const QString which = QStringLiteral("left %1 %2 %3").arg(was.first().x(), 0, 'g', 17).arg(was.first().y(), 0, 'g', 17).arg(was.size());
            stroke.was = StrokeWas(NewId::from(first.id(), which), was, first.made());
        }
    } else {
        stroke.was = StrokeWas();
    }
    stroke.updateBoundingBox();
    return stroke;
}

StrokeFollower::StrokeFollower(Document* doc, int layerIndex, Tiles tiles)
    : m_doc(doc)
    , m_layerIndex(layerIndex)
    , m_mode(tiles)
{
}

StrokeFollower::Tile& StrokeFollower::tileAt(Document::TileCoord coord)
{
    const auto known = m_tiles.find(coord);
    if (known != m_tiles.end()) {
        return known->second;
    }
    Tile tile;
    tile.loaded = m_mode == Tiles::All || m_doc->isTileLoaded(coord) || !m_doc->tileExistsOnDisk(coord);
    const Page* page = tile.loaded ? m_doc->getTile(coord.first, coord.second) : nullptr;
    tile.layer = page ? page->layer(m_layerIndex) : nullptr;
    return m_tiles.emplace(coord, std::move(tile)).first->second;
}

bool StrokeFollower::useLookups(Tile& tile)
{
    if (++tile.lookups <= kSearchesWithoutLookup) {
        return false;
    }
    if (tile.ids.isEmpty()) {
        const QVector<VectorStroke>& strokes = tile.layer->strokes();
        tile.ids.reserve(strokes.size());
        for (int i = 0; i < strokes.size(); ++i) {
            tile.ids.insert(strokes[i].id, i);
            if (strokes[i].points.size() >= 2) {
                tile.starts[placeOf(strokes[i].points.first().pos)].append(i);
                tile.ends[placeOf(strokes[i].points.last().pos)].append(i);
            }
        }
    }
    return true;
}

const VectorStroke* StrokeFollower::find(Tile& tile, const QString& strokeId)
{
    if (!tile.layer) {
        return nullptr;
    }
    const QVector<VectorStroke>& strokes = tile.layer->strokes();
    if (useLookups(tile)) {
        const auto found = tile.ids.constFind(strokeId);
        return found == tile.ids.constEnd() ? nullptr : &strokes[found.value()];
    }
    const auto found = std::find_if(strokes.cbegin(), strokes.cend(),
                                    [&](const VectorStroke& s) { return s.id == strokeId; });
    return found == strokes.cend() ? nullptr : &*found;
}

QVector<int> StrokeFollower::candidates(Tile& tile, const QPointF& origin, bool atStart,
                                        const QPointF& a, const QPointF& b)
{
    QVector<int> found;
    if (!tile.layer) {
        return found;
    }
    const QVector<VectorStroke>& strokes = tile.layer->strokes();
    const auto check = [&](int index) {
        const QVector<StrokePoint>& points = strokes[index].points;
        const qsizetype at = atStart ? 0 : points.size() - 2;
        if (points.size() >= 2 && samePoint(points[at].pos + origin, a)
            && samePoint(points[at + 1].pos + origin, b)) {
            found.append(index);
        }
    };
    if (!useLookups(tile)) {
        for (int i = 0; i < strokes.size(); ++i) {
            check(i);
        }
        return found;
    }

    const QPointF end = (atStart ? a : b) - origin;
    QVector<QPoint> places;
    for (const qreal dx : {-kSamePoint, kSamePoint}) {
        for (const qreal dy : {-kSamePoint, kSamePoint}) {
            const QPoint place = placeOf(end + QPointF(dx, dy));
            if (!places.contains(place)) {
                places.append(place);
            }
        }
    }
    const auto& lookup = atStart ? tile.starts : tile.ends;
    for (const QPoint& place : std::as_const(places)) {
        for (const int index : lookup.value(place)) {
            check(index);
        }
    }
    return found;
}

bool StrokeFollower::step(WholeStroke& whole, bool forward)
{
    const StrokePiece piece = forward ? whole.pieces.last() : whole.pieces.first();
    const QVector<StrokePoint>& points = piece.stroke.points;
    if (points.size() < 2) {
        return false;
    }
    const QString joint = forward ? piece.stroke.joints.end() : piece.stroke.joints.start();
    if (joint.isEmpty() && !piece.stroke.joints.isEmpty()) {
        return false;  // It has joints where it goes on, and here it doesn't
    }
    const QPointF origin = tileOrigin(piece.tile);
    const QPointF a = points[forward ? points.size() - 2 : 0].pos + origin;
    const QPointF b = points[forward ? points.size() - 1 : 1].pos + origin;

    StrokePiece best;
    bool isOpen = false;
    const QVector<Document::TileCoord> tiles = tilesAlong(m_doc, a, b);
    for (const Document::TileCoord& coord : tiles) {
        Tile& tile = tileAt(coord);
        if (!tile.loaded) {
            isOpen = true;
            continue;
        }
        const QVector<int> found = candidates(tile, tileOrigin(coord), forward, a, b);
        for (const int index : found) {
            const VectorStroke& other = tile.layer->strokes()[index];
            const bool fits = joint.isEmpty()
                ? other.joints.isEmpty()
                : joint == (forward ? other.joints.start() : other.joints.end());
            if (!fits || m_taken.contains(other.id)
                || other.color.rgba() != piece.stroke.color.rgba()
                || !qFuzzyCompare(1.0 + other.baseThickness, 1.0 + piece.stroke.baseThickness)) {
                continue;
            }
            // Joints are unique, except in layers that were copied and merged again.
            // Without them, whatever is longest is the stroke itself, and the same
            // line in the same tile is a copy.
            const bool isCopy = joint.isEmpty() && coord == piece.tile
                && points.size() == 2 && other.points.size() == 2;
            if (!isCopy && best.stroke.points.size() < other.points.size()) {
                if (joint.isEmpty() && best.stroke.points.size() == 2) {
                    whole.extras.append(best);
                    m_taken.insert(best.stroke.id);
                }
                best = {coord, other};
            } else if (joint.isEmpty() && other.points.size() == 2) {
                whole.extras.append({coord, other});
                m_taken.insert(other.id);
            }
        }
    }
    if (best.stroke.points.isEmpty()) {
        (forward ? whole.openEnd : whole.openStart) = isOpen;
        return false;
    }
    m_taken.insert(best.stroke.id);
    if (forward) {
        whole.pieces.append(best);
    } else {
        whole.pieces.prepend(best);
    }
    return true;
}

WholeStroke StrokeFollower::whole(Document::TileCoord coord, const QString& strokeId)
{
    WholeStroke stroke;
    if (m_taken.contains(strokeId)) {
        return stroke;
    }
    const VectorStroke* first = find(tileAt(coord), strokeId);
    if (!first) {
        return stroke;
    }
    stroke.pieces.append({coord, *first});
    m_taken.insert(strokeId);
    while (step(stroke, true)) {}
    while (step(stroke, false)) {}

    if (stroke.pieces.size() == 1 && !stroke.extras.isEmpty() && first->points.size() == 2) {
        // A straight line that somebody pasted twice, not a border
        for (const StrokePiece& extra : std::as_const(stroke.extras)) {
            m_taken.remove(extra.stroke.id);
        }
        stroke.extras.clear();
    }
    return stroke;
}

QVector<StrokePiece> StrokeFollower::extend(WholeStroke& stroke)
{
    QSet<QString> before;
    for (const StrokePiece& piece : stroke.all()) {
        before.insert(piece.stroke.id);
    }
    m_taken.unite(before);
    if (stroke.openEnd) {
        stroke.openEnd = false;
        while (step(stroke, true)) {}
    }
    if (stroke.openStart) {
        stroke.openStart = false;
        while (step(stroke, false)) {}
    }
    QVector<StrokePiece> added;
    for (const StrokePiece& piece : stroke.all()) {
        if (!before.contains(piece.stroke.id)) {
            added.append(piece);
        }
    }
    return added;
}

QVector<Document::TileCoord> tilesSharing(const Document* doc, Document::TileCoord tile,
                                          const VectorStroke& piece)
{
    QVector<Document::TileCoord> tiles;
    const qsizetype count = piece.points.size();
    if (count < 2) {
        return tiles;
    }
    const QPointF origin = tileOrigin(tile);
    for (const qsizetype i : {qsizetype(0), count - 2}) {
        const QPointF a = piece.points[i].pos + origin;
        const QPointF b = piece.points[i + 1].pos + origin;
        if (doc->tileCoordForPoint(a) == tile && doc->tileCoordForPoint(b) == tile) {
            continue;
        }
        for (const Passage& passage : passages(doc, a, b)) {
            if (passage.tile != tile && !tiles.contains(passage.tile)) {
                tiles.append(passage.tile);
            }
        }
    }
    return tiles;
}

bool isInTile(const Document* doc, Document::TileCoord tile, const VectorStroke& piece)
{
    const QPointF origin = tileOrigin(tile);
    const QVector<StrokePoint>& points = piece.points;
    if (std::any_of(points.cbegin(), points.cend(), [&](const StrokePoint& point) {
            return doc->tileCoordForPoint(point.pos + origin) == tile;
        })) {
        return true;
    }
    for (qsizetype i = 1; i < points.size(); ++i) {
        for (const Passage& passage : passages(doc, points[i - 1].pos + origin,
                                               points[i].pos + origin)) {
            if (passage.tile == tile) {
                return true;
            }
        }
    }
    return false;
}

QVector<StrokePiece> removePieces(Document* doc, int layerIndex, const QVector<StrokePiece>& pieces)
{
    QVector<StrokePiece> removed;
    std::map<Document::TileCoord, QSet<QString>> byTile;
    for (const StrokePiece& piece : pieces) {
        byTile[piece.tile].insert(piece.stroke.id);
    }
    for (const auto& [coord, ids] : byTile) {
        Page* tile = doc->getTile(coord.first, coord.second);
        VectorLayer* layer = tile ? tile->layer(layerIndex) : nullptr;
        if (!layer) {
            continue;
        }
        QVector<VectorStroke>& strokes = layer->strokes();
        QRectF bounds;
        const auto gone = std::remove_if(strokes.begin(), strokes.end(),
                                         [&, &ids = ids, &coord = coord](const VectorStroke& stroke) {
            if (!ids.contains(stroke.id)) {
                return false;
            }
            bounds = bounds.united(stroke.boundingBox);
            removed.append({coord, stroke});
            return true;
        });
        if (gone == strokes.end()) {
            continue;
        }
        strokes.erase(gone, strokes.end());
        // The cache may show them far outside of what the tool touched
        layer->patchCacheAfterRemovals(bounds);
        doc->markTileDirty(coord, true);
    }
    return removed;
}

void freeEmptyTiles(Document* doc, const QVector<StrokePiece>& pieces)
{
    for (const StrokePiece& piece : pieces) {
        doc->removeTileIfEmpty(piece.tile.first, piece.tile.second);
    }
}

bool intersectsLasso(const VectorStroke& stroke, const QPolygonF& lasso)
{
    // Check if any point of the stroke is inside the lasso polygon
    for (const auto& pt : stroke.points) {
        if (lasso.containsPoint(pt.pos, Qt::OddEvenFill)) {
            return true;
        }
    }
    return false;
}

}  // namespace StrokeTiles
