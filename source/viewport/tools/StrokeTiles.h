#pragma once

// ============================================================================
// StrokeTiles - stroke geometry shared by the drawing tools (R1 Phase 4)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// Splitting strokes at edgeless tile boundaries and the lasso hit test, used
// by the pen, the eraser and the lasso. Moved out of DocumentViewport.
// ============================================================================

#include "../../core/Document.h"
#include "../../strokes/VectorStroke.h"

#include <QPair>
#include <QPolygonF>
#include <QVector>

namespace StrokeTiles {

/**
 * @brief Document units a stroke can reach past the tile that stores it.
 *
 * Stroke splitting keeps a segment's points inside its own tile, so only the
 * rendered thickness and its anti-aliasing overhang cross the boundary. Any
 * search that maps a document region to candidate tiles has to grow the
 * region by this much, or it will miss strokes bulging in from a neighbour.
 */
constexpr int kEdgelessStrokeMargin = 100;

/**
 * @brief A segment of a stroke belonging to a single tile.
 *
 * Each segment holds the portion of the stroke within one tile, with
 * overlapping points at boundaries to ensure visual continuity.
 */
struct TileSegment {
    Document::TileCoord coord;      ///< The tile this segment belongs to
    QVector<StrokePoint> points;    ///< Points in document coordinates
};

/**
 * @brief Split a sequence of stroke points (document coordinates) into tile segments.
 *
 * To ensure visual continuity at boundaries (no visible gaps or caps), the
 * boundary-crossing line segment is included in BOTH adjacent tiles: segment
 * A ends with the point past the boundary, segment B starts with the point
 * before it. Each segment's round cap at the boundary is then covered by the
 * other segment's stroke body.
 */
QVector<TileSegment> splitIntoTileSegments(const Document* doc, const QVector<StrokePoint>& points);

/**
 * @brief Add a stroke (document coordinates) to the edgeless tiles it crosses.
 *
 * Split at tile boundaries; each segment goes to its tile's @p layerIndex in
 * tile-local coordinates, with a new id, and the tile is marked dirty.
 * Tiles and layers are created as needed.
 * @return The (tile, stored stroke) pairs, for undo.
 */
QVector<QPair<Document::TileCoord, VectorStroke>> addToEdgelessTiles(
    Document* doc, const VectorStroke& stroke, int layerIndex);

/// True if any point of @p stroke is inside @p lasso (odd-even fill).
bool intersectsLasso(const VectorStroke& stroke, const QPolygonF& lasso);

}  // namespace StrokeTiles
