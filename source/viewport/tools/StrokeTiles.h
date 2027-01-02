#pragma once

// ============================================================================
// StrokeTiles - strokes on an edgeless canvas, and the lasso hit test
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
//
// The canvas stores a stroke in pieces, one for each tile it passes through.
// This is the only place that cuts strokes (addToEdgelessTiles) and puts them
// together again (StrokeFollower, WholeStroke::joined). Tools that act on whole
// strokes go through here, or they would only get the piece they touched.
//
// Two neighbouring pieces both have the line across the border: the last two
// points of one are the first two of the next. Since 2.0.0-alpha2 they also
// have a joint with the same id (StrokeJoints). Older pieces are recognised by
// the two points alone.
// ============================================================================

#include "../../core/Document.h"
#include "../../strokes/VectorStroke.h"

#include <QHash>
#include <QPair>
#include <QPolygonF>
#include <QSet>
#include <QVector>

#include <map>

namespace StrokeTiles {

/**
 * @brief Document units a stroke can reach past the tile that stores it.
 *
 * There is a piece in every tile the line passes through, so only its thickness
 * crosses the border. Any search that maps a region to tiles has to grow the
 * region by this much, or it misses strokes that bulge in from a neighbour.
 */
constexpr int kEdgelessStrokeMargin = TileReach::kMargin;

/// A piece of a stroke that belongs to a single tile.
struct TileSegment {
    Document::TileCoord coord;      ///< The tile this segment belongs to
    QVector<StrokePoint> points;    ///< Points in document coordinates
    qsizetype first = 0;            ///< Which one of the stroke the first of them is
    StrokeJoints joints;
};

/// Where in the document a tile starts.
inline QPointF tileOrigin(Document::TileCoord coord)
{
    return QPointF(coord.first * static_cast<qreal>(Document::EDGELESS_TILE_SIZE),
                   coord.second * static_cast<qreal>(Document::EDGELESS_TILE_SIZE));
}

/**
 * @brief Cut stroke points (document coordinates) at the borders of tiles.
 *
 * The line across a border is in BOTH pieces, so that each covers the round cap
 * of the other. A tile that the line only passes through, without a point in it,
 * gets a piece with that line as well.
 */
QVector<TileSegment> splitIntoTileSegments(const Document* doc, const QVector<StrokePoint>& points, const QString& ids = {});

/**
 * @brief Add a stroke (document coordinates) to the edgeless tiles it crosses.
 *
 * Each piece goes to its tile's @p layerIndex in tile-local coordinates, with a
 * new id, and the tile is marked dirty. Tiles and layers are created as needed.
 * @return The (tile, stored stroke) pairs, for undo.
 */
QVector<QPair<Document::TileCoord, VectorStroke>> addToEdgelessTiles(
    Document* doc, const VectorStroke& stroke, int layerIndex);

/// Those pieces, without adding them to anything. @p ids: of the pieces. If there are more or
/// fewer of them, the new ids follow from the first, on every device the same. Empty: new ones.
QVector<QPair<Document::TileCoord, VectorStroke>> piecesFor(const Document* doc, const VectorStroke& stroke, const StrokeWas::Pieces& ids = {});

/// One piece as it is stored: in tile-local coordinates.
struct StrokePiece {
    Document::TileCoord tile;
    VectorStroke stroke;
};

struct WholeStroke {
    QVector<StrokePiece> pieces;   ///< In the order they were drawn
    /// Copies of the line across a border that older versions left behind with
    /// every move. They go with the stroke but add nothing to it.
    QVector<StrokePiece> extras;
    /// It goes on in a tile that isn't loaded.
    bool openStart = false;
    bool openEnd = false;

    bool isEmpty() const { return pieces.isEmpty(); }
    QVector<StrokePiece> all() const { return pieces + extras; }
    /// As one stroke, in document coordinates and without joints. It has the id of
    /// the first piece.
    VectorStroke joined() const;
};

/**
 * @brief Finds the pieces that belong together, for one operation.
 *
 * The next piece is in a tile that the shared line touches, so the cost depends
 * on the stroke, not on the canvas. Strokes may only be removed or changed when
 * nothing more is asked.
 */
class StrokeFollower {
public:
    enum class Tiles {
        LoadedOnly,  ///< While the pen moves. See WholeStroke::openEnd
        All,         ///< Loads what the stroke passes through
    };
    StrokeFollower(Document* doc, int layerIndex, Tiles tiles);

    /// The stroke that a piece belongs to. Empty if one that was returned before
    /// has that piece, or if there is none.
    WholeStroke whole(Document::TileCoord tile, const QString& strokeId);

    /// Goes on where @p stroke is open. Its pieces needn't be in the layer any more.
    /// Returns what was added.
    QVector<StrokePiece> extend(WholeStroke& stroke);

private:
    struct Tile {
        const VectorLayer* layer = nullptr;
        bool loaded = true;       ///< False: it exists, but may not be loaded now
        int lookups = 0;
        /// Only made for many lookups: strokes by id, and by the place of their first
        /// or last point.
        QHash<QString, int> ids;
        QHash<QPoint, QVector<int>> starts, ends;
    };
    Tile& tileAt(Document::TileCoord coord);
    /// Counts one search. True if the lookups are there to be used.
    static bool useLookups(Tile& tile);
    static const VectorStroke* find(Tile& tile, const QString& strokeId);
    /// Strokes of @p tile that begin (@p atStart) or end with the line @p a - @p b.
    static QVector<int> candidates(Tile& tile, const QPointF& origin, bool atStart,
                                   const QPointF& a, const QPointF& b);
    /// One piece more at one end. False if there is none.
    bool step(WholeStroke& stroke, bool forward);

    Document* m_doc;
    int m_layerIndex;
    Tiles m_mode;
    std::map<Document::TileCoord, Tile> m_tiles;
    QSet<QString> m_taken;        ///< Ids of the pieces that were returned
};

/// The tiles besides its own that also have the first or last line of a piece.
/// Whoever cuts a piece has to cut those too: their copy of the line may be the
/// one that is drawn there.
QVector<Document::TileCoord> tilesSharing(const Document* doc, Document::TileCoord tile,
                                          const VectorStroke& piece);

/// True if any of the line of @p piece is in @p tile. Its thickness doesn't count.
bool isInTile(const Document* doc, Document::TileCoord tile, const VectorStroke& piece);

/// Removes these pieces (by id) from their tiles and marks those dirty. Returns
/// them as they were stored, those of one tile in their drawing order. Tiles that
/// are empty then stay until freeEmptyTiles(): the operation may still add to them.
QVector<StrokePiece> removePieces(Document* doc, int layerIndex,
                                  const QVector<StrokePiece>& pieces);
void freeEmptyTiles(Document* doc, const QVector<StrokePiece>& pieces);

/// True if any point of @p stroke is inside @p lasso (odd-even fill).
bool intersectsLasso(const VectorStroke& stroke, const QPolygonF& lasso);

}  // namespace StrokeTiles
