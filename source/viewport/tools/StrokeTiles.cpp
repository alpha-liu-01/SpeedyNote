// ============================================================================
// StrokeTiles - Implementation
// ============================================================================
// R1 Phase 4. Moved out of DocumentViewport (splitStrokeIntoTileSegments,
// addStrokeToEdgelessTiles, strokeIntersectsLasso) unchanged.
// ============================================================================

#include "StrokeTiles.h"

#include "../../core/Page.h"
#include "../../layers/VectorLayer.h"

#include <QUuid>

#ifdef SPEEDYNOTE_DEBUG
#include <QDebug>
#endif

namespace StrokeTiles {

QVector<TileSegment> splitIntoTileSegments(const Document* doc, const QVector<StrokePoint>& points)
{
    QVector<TileSegment> segments;
    
    if (points.isEmpty() || !doc) {
        return segments;
    }
    
    // Start first segment
    TileSegment currentSegment;
    currentSegment.coord = doc->tileCoordForPoint(points.first().pos);
    currentSegment.points.append(points.first());
    
    // Walk through remaining points, detecting tile boundary crossings
    for (int i = 1; i < points.size(); ++i) {
        const StrokePoint& pt = points[i];
        Document::TileCoord ptTile = doc->tileCoordForPoint(pt.pos);
        
        if (ptTile != currentSegment.coord) {
            // Tile boundary crossed!
            // Both segments need the boundary-crossing line segment (prevPt → pt)
            // so that each segment's cap is covered by the other's stroke body.
            // (BUG-DRW-004 fix)
            StrokePoint prevPt = currentSegment.points.last();
            
            // End current segment WITH the new point (extends past boundary)
            currentSegment.points.append(pt);
            segments.append(currentSegment);
            
            // Start new segment with PREVIOUS point (extends before boundary)
            // Now both tiles have the line segment crossing the boundary
            currentSegment.coord = ptTile;
            currentSegment.points.clear();
            currentSegment.points.append(prevPt);  // Previous point (in old tile)
            currentSegment.points.append(pt);      // Current point (in new tile)
        } else {
            // Same tile, just add point
            currentSegment.points.append(pt);
        }
    }
    
    // Don't forget the last segment
    if (!currentSegment.points.isEmpty()) {
        segments.append(currentSegment);
    }
    
    return segments;
}

QVector<QPair<Document::TileCoord, VectorStroke>> addToEdgelessTiles(
    Document* doc, const VectorStroke& stroke, int layerIndex)
{
    // ========== STROKE SPLITTING AT TILE BOUNDARIES ==========
    // Used by the lasso (applying a transform, pasting) so a stroke crossing
    // tile boundaries is split the same way as a freshly drawn one
    // (PenController::finishStrokeEdgeless).
    //
    // Input: stroke with points in DOCUMENT coordinates
    // Output: multiple segments, each added to appropriate tile in tile-local coords
    
    QVector<QPair<Document::TileCoord, VectorStroke>> addedStrokes;
    
    if (!doc || stroke.points.isEmpty()) {
        return addedStrokes;
    }
    
    // Split stroke into tile segments using the common helper
    // (handles boundary crossings with overlapping points for visual continuity)
    QVector<TileSegment> segments = splitIntoTileSegments(doc, stroke.points);
    
#ifdef SPEEDYNOTE_DEBUG
    if (segments.size() > 1) {
        qDebug() << "StrokeTiles::addToEdgelessTiles: stroke split into" << segments.size() << "segments";
    }
#endif
    
    // ========== ADD EACH SEGMENT TO ITS TILE ==========
    for (const TileSegment& seg : segments) {
        // Get or create tile
        Page* tile = doc->getOrCreateTile(seg.coord.first, seg.coord.second);
        if (!tile) continue;
        
        // Ensure tile has enough layers
        while (tile->layerCount() <= layerIndex) {
            tile->addLayer(QString("Layer %1").arg(tile->layerCount() + 1));
        }
        
        VectorLayer* layer = tile->layer(layerIndex);
        if (!layer) continue;
        
        // Create local stroke (convert from document coords to tile-local)
        VectorStroke localStroke = stroke;  // Copy base properties (color, width, etc.)
        localStroke.id = QUuid::createUuid().toString(QUuid::WithoutBraces);  // New unique ID
        localStroke.points.clear();
        
        QPointF tileOrigin(seg.coord.first * Document::EDGELESS_TILE_SIZE,
                           seg.coord.second * Document::EDGELESS_TILE_SIZE);
        
        for (const StrokePoint& pt : seg.points) {
            StrokePoint localPt = pt;
            localPt.pos -= tileOrigin;
            localStroke.points.append(localPt);
        }
        localStroke.updateBoundingBox();
        
        // Add to tile's layer (addStroke handles cache update incrementally)
        layer->addStroke(localStroke);
        
        // Mark tile as dirty for persistence
        doc->markTileDirty(seg.coord);
        
        addedStrokes.append({seg.coord, localStroke});
    }
    
    return addedStrokes;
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
