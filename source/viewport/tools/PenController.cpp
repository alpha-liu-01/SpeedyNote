// ============================================================================
// PenController - Implementation
// ============================================================================
// R1 Phase 4. Moved out of DocumentViewport (startStroke, continueStroke,
// finishStroke, finishStrokeEdgeless, createStraightLineStroke,
// addPointToStroke, applyPenPressureFloor, the pen branches of the pointer
// dispatch, and the live-stroke and straight-line overlays) unchanged, with the
// viewport reached through ViewportServices.
// ============================================================================

#include "PenController.h"

#include "StrokeTiles.h"
#include "../InputRouter.h"
#include "../UndoSink.h"
#include "../ViewportCamera.h"
#include "../../core/Document.h"
#include "../../core/Page.h"
#include "../../layers/VectorLayer.h"

#include <QRegion>
#include <QTransform>
#include <QUuid>

#include <cmath>

#ifdef SPEEDYNOTE_DEBUG
#include <QDebug>
#endif

// ============================================================================
// Pointer
// ============================================================================

void PenController::press(const PointerEvent& pe)
{
    // Task 2.9: Straight line mode - record start point instead of normal stroke
    if (m_straightLineMode) {
        // Use document coords for edgeless, page coords for paged mode
        if (document()->isEdgeless()) {
            m_straightLineStart = camera().viewportToDocument(pe.viewportPos);
            m_straightLinePageIndex = -1;  // Not used in edgeless
        } else if (pe.pageHit.valid()) {
            m_straightLineStart = pe.pageHit.pagePoint;
            m_straightLinePageIndex = pe.pageHit.pageIndex;
        } else {
            return;  // No valid page hit in paged mode
        }
        m_straightLinePreviewEnd = m_straightLineStart;
        m_isDrawingStraightLine = true;
        m_services.input().setPointerActive(true);  // Keep pointer active for move/release
        return;
    }

    startStroke(pe);
}

void PenController::move(const PointerEvent& pe)
{
    // Task 2.9: Straight line mode - update preview end point
    if (m_isDrawingStraightLine) {
        // Use document coords for edgeless, page coords for paged mode
        if (document()->isEdgeless()) {
            m_straightLinePreviewEnd = camera().viewportToDocument(pe.viewportPos);
        } else if (pe.pageHit.valid() && pe.pageHit.pageIndex == m_straightLinePageIndex) {
            m_straightLinePreviewEnd = pe.pageHit.pagePoint;
        } else {
            // Moved off the original page - extrapolate position
            const QPointF docPos = camera().viewportToDocument(pe.viewportPos);
            const QPointF pageOrigin = camera().pagePosition(m_straightLinePageIndex);
            m_straightLinePreviewEnd = docPos - pageOrigin;
        }
        m_services.requestRepaint();  // Trigger repaint for preview
        return;
    }

    // For stroke drawing, require an active drawing page
    if (m_services.activeDrawingPage() < 0) {
        return;
    }

    const ToolType tool = m_services.currentTool();
    if (m_isDrawing && (tool == ToolType::Pen || tool == ToolType::Marker)) {
        continueStroke(pe);
    }
}

void PenController::release(const PointerEvent& pe)
{
    // Task 2.9: Straight line mode - create the actual stroke
    if (m_isDrawingStraightLine) {
        // Get final end point
        QPointF endPoint;
        if (document()->isEdgeless()) {
            endPoint = camera().viewportToDocument(pe.viewportPos);
        } else if (pe.pageHit.valid() && pe.pageHit.pageIndex == m_straightLinePageIndex) {
            endPoint = pe.pageHit.pagePoint;
        } else {
            // Moved off the original page - extrapolate position
            const QPointF docPos = camera().viewportToDocument(pe.viewportPos);
            const QPointF pageOrigin = camera().pagePosition(m_straightLinePageIndex);
            endPoint = docPos - pageOrigin;
        }

        createStraightLineStroke(m_straightLineStart, endPoint);

        m_isDrawingStraightLine = false;
        m_straightLinePageIndex = -1;
        m_services.input().endPointer();

        m_services.requestRepaint();
        m_services.preloadStrokeCaches();
        return;
    }

    // Finish stroke if we were drawing
    if (m_isDrawing) {
        finishStroke();
    }
    m_services.finishPointerSequence();
}

// ============================================================================
// Frame
// ============================================================================

void PenController::contributeOverlays(OverlayList& out, OverlaySlot slot)
{
    // Straight line preview (Task 2.9)
    if (slot == OverlaySlot::BelowSelection && m_isDrawingStraightLine) {
        addStraightLinePreview(out);
    }
}

bool PenController::contributeLiveStroke(LiveStroke& out)
{
    // In-progress stroke, from the incremental cache (Task 2.3)
    if (m_isDrawing && !m_currentStroke.points.isEmpty() && m_services.activeDrawingPage() >= 0) {
        addLiveStroke(out);
        return out.active();
    }
    return false;
}

// ============================================================================
// Settings
// ============================================================================

void PenController::setPenColor(const QColor& color)
{
    m_penColor = color;
}

void PenController::setPenThickness(qreal thickness)
{
    m_penThickness = qBound(0.5, thickness, 100.0);
}

void PenController::setPenMinStrokeWidth(qreal minWidth)
{
    // The preset editor bounds it to [0, thickness]; guard malformed callers.
    // No repaint: the floor only affects strokes captured after this point.
    m_penMinStrokeWidth = qBound(0.0, minWidth, 100.0);
}

void PenController::setMarkerColor(const QColor& color)
{
    m_markerColor = color;
}

void PenController::setMarkerThickness(qreal thickness)
{
    // Marker is typically wider than the pen
    m_markerThickness = qBound(1.0, thickness, 100.0);
}

void PenController::cancelStraightLine()
{
    m_isDrawingStraightLine = false;
}

// ============================================================================
// Strokes (moved from DocumentViewport)
// ============================================================================

void PenController::startStroke(const PointerEvent& pe)
{
    if (!document()) return;
    
    // Only drawing tools start strokes (Pen, Marker)
    if (m_services.currentTool() != ToolType::Pen && m_services.currentTool() != ToolType::Marker) {
        return;
    }
    
    // Determine stroke properties based on current tool (Task 2.8: Marker support)
    QColor strokeColor;
    qreal strokeThickness;
    bool useFixedPressure = false;  // Marker uses fixed thickness (ignores pressure)
    
    if (m_services.currentTool() == ToolType::Marker) {
        strokeColor = m_markerColor;        // Includes alpha for opacity
        strokeThickness = m_markerThickness;
        useFixedPressure = true;            // Fixed thickness, no pressure variation
    } else {
        strokeColor = m_penColor;
        strokeThickness = m_penThickness;
        useFixedPressure = false;           // Pen uses pressure for thickness
    }
    
    // For edgeless mode, we don't require a page hit - we use document coordinates
    if (document()->isEdgeless()) {
        m_isDrawing = true;
        // CR-4: active drawing page 0 is used for edgeless mode to satisfy
        // the activeDrawingPage() >= 0 checks of the live-stroke overlay (addLiveStroke).
        // The actual tile is tracked in m_edgelessDrawingTile.
        m_services.setActiveDrawingPage(0);
        
        // Initialize new stroke
        m_currentStroke = VectorStroke();
        m_currentStroke.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_currentStroke.color = strokeColor;
        m_currentStroke.baseThickness = strokeThickness;
        
        // Reset incremental rendering cache
        resetLiveStrokeCache();
        
        // Get document coordinates for the first point
        QPointF docPt = camera().viewportToDocument(pe.viewportPos);
        
        // Store the tile coordinate where stroke starts
        m_edgelessDrawingTile = document()->tileCoordForPoint(docPt);
        
        // Add first point (stored in DOCUMENT coordinates for edgeless)
        // Marker uses fixed pressure (1.0) for consistent thickness.
        // Pen applies the preset's min-width floor at capture time.
        StrokePoint pt;
        pt.pos = docPt;
        pt.pressure = useFixedPressure ? 1.0 : applyPenPressureFloor(pe.pressure);
        pt.timestamp = pe.timestamp;
        m_currentStroke.points.append(pt);
        return;
    }
    
    // Paged mode - require valid page hit
    if (!pe.pageHit.valid()) return;
    
    m_isDrawing = true;
    m_services.setActiveDrawingPage(pe.pageHit.pageIndex);
    
    // Initialize new stroke
    m_currentStroke = VectorStroke();
    m_currentStroke.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_currentStroke.color = strokeColor;
    m_currentStroke.baseThickness = strokeThickness;
    
    // Reset incremental rendering cache (Task 2.3)
    resetLiveStrokeCache();
    
    // Add first point (in page-local coordinates)
    // Marker uses fixed pressure (1.0) for consistent thickness
    qreal effectivePressure = useFixedPressure ? 1.0 : pe.pressure;
    addPointToStroke(pe.pageHit.pagePoint, effectivePressure, pe.timestamp);
}

void PenController::continueStroke(const PointerEvent& pe)
{
    if (!m_isDrawing || !document()) return;
    
    // Task 2.8: Marker uses fixed pressure (1.0) for consistent thickness.
    // Pen applies the active preset's min-width floor (baked into pressure).
    bool useFixedPressure = (m_services.currentTool() == ToolType::Marker);
    qreal effectivePressure = useFixedPressure ? 1.0 : applyPenPressureFloor(pe.pressure);

    // For edgeless mode, use document coordinates directly
    if (document()->isEdgeless()) {
        QPointF docPt = camera().viewportToDocument(pe.viewportPos);

        // Point decimation (same logic as addPointToStroke but for document coords)
        // Zoom-aware: threshold is constant in screen pixels, not document space.
        if (!m_currentStroke.points.isEmpty()) {
            const QPointF& lastPos = m_currentStroke.points.last().pos;
            qreal dx = docPt.x() - lastPos.x();
            qreal dy = docPt.y() - lastPos.y();
            qreal distSq = dx * dx + dy * dy;

            qreal docThreshold = MIN_SCREEN_DISTANCE / camera().zoom();
            if (distSq < docThreshold * docThreshold) {
                // Point too close - but update pressure peak if higher.
                // Compare the floored effective pressure, not the raw reading,
                // so the stored pressure can never slip below the min-width floor.
                if (!useFixedPressure && effectivePressure > m_currentStroke.points.last().pressure) {
                    m_currentStroke.points.last().pressure = effectivePressure;
                }
                return;
            }
        }

        StrokePoint pt;
        pt.pos = docPt;
        pt.pressure = effectivePressure;
        pt.timestamp = pe.timestamp;
        m_currentStroke.points.append(pt);
        
        // Dirty region update for edgeless (document coords → viewport coords)
        // Use current stroke thickness (may be pen or marker)
        qreal padding = m_currentStroke.baseThickness * 2 * camera().zoom();
        QPointF vpPos = camera().documentToViewport(docPt);
        QRectF dirtyRect(vpPos.x() - padding, vpPos.y() - padding, padding * 2, padding * 2);
        
        if (m_currentStroke.points.size() > 1) {
            const auto& prevPt = m_currentStroke.points[m_currentStroke.points.size() - 2];
            QPointF prevVpPos = camera().documentToViewport(prevPt.pos);
            dirtyRect = dirtyRect.united(QRectF(prevVpPos.x() - padding, prevVpPos.y() - padding, 
                                                 padding * 2, padding * 2));
        }
        
        m_services.requestRepaint(dirtyRect.toAlignedRect());
        return;
    }
    
    // Paged mode
    if (m_services.activeDrawingPage() < 0) return;
    
    // Get page-local coordinates
    // Note: Even if pointer moves off the active page, we continue drawing
    // to that page (don't switch pages mid-stroke)
    QPointF pagePos;
    if (pe.pageHit.valid() && pe.pageHit.pageIndex == m_services.activeDrawingPage()) {
        pagePos = pe.pageHit.pagePoint;
    } else {
        // Pointer moved off active page - extrapolate position
        QPointF docPos = camera().viewportToDocument(pe.viewportPos);
        QPointF pageOrigin = camera().pagePosition(m_services.activeDrawingPage());
        pagePos = docPos - pageOrigin;
    }
    
    // Use effective pressure (fixed 1.0 for marker, actual pressure for pen)
    addPointToStroke(pagePos, effectivePressure, pe.timestamp);
}

void PenController::finishStroke()
{
    if (!m_isDrawing) return;
    
    // Don't save empty strokes
    if (m_currentStroke.points.isEmpty()) {
        m_isDrawing = false;
        m_currentStroke = VectorStroke();
        m_liveStroke.release();  // Release cache memory
        return;
    }
    
    // Finalize stroke
    m_currentStroke.updateBoundingBox();
    
    // Branch for edgeless mode
    if (document() && document()->isEdgeless()) {
        finishStrokeEdgeless();
        return;
    }
    
    // Paged mode: add to page's active layer
    Page* page = document() ? document()->page(m_services.activeDrawingPage()) : nullptr;
    if (page) {
        VectorLayer* layer = page->activeLayer();
        if (layer) {
            layer->addStroke(m_currentStroke);
            
            // Mark page dirty for lazy save (BUG FIX: was missing, causing strokes to not save)
            document()->markPageDirty(m_services.activeDrawingPage());
            
            // Push to undo stack
            m_services.undoSink().pushPageStroke(m_services.activeDrawingPage(), UndoAction::AddStroke, m_currentStroke, page->activeLayerIndex);
        }
    }
    
    // Clear stroke state
    m_currentStroke = VectorStroke();
    m_isDrawing = false;
    m_liveStroke.restartStroke();  // Reset incremental rendering state
    
    // Keep the live-stroke pixmap allocated for reuse by the next stroke.
    // resetLiveStrokeCache() will clear it with fill(Qt::transparent).
    // This avoids a costly 4MB+ dealloc+realloc cycle on every stroke start,
    // which matters on bandwidth-limited devices (Cortex-A9, etc.).
    // The cache is released on resize or when the widget is hidden.
    
    m_services.notify(ViewportEvent::DocumentModified);
}

void PenController::finishStrokeEdgeless()
{
    // In edgeless mode, stroke points are in DOCUMENT coordinates.
    // We split the stroke at tile boundaries so each segment is stored in its home tile.
    // This allows the stroke cache to work per-tile while strokes can span multiple tiles.
    
    if (m_currentStroke.points.isEmpty()) {
        m_isDrawing = false;
        m_currentStroke = VectorStroke();
        m_liveStroke.release();
        return;
    }
    
    // ========== STROKE SPLITTING AT TILE BOUNDARIES ==========
    // Strategy: Walk through all points, group consecutive points by tile.
    // Split stroke into tile segments using the common helper
    // (handles boundary crossings with overlapping points for visual continuity)
    QVector<StrokeTiles::TileSegment> segments = StrokeTiles::splitIntoTileSegments(document(), m_currentStroke.points);
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Edgeless: Stroke split into" << segments.size() << "segments";
#endif
    
    // ========== ADD EACH SEGMENT TO ITS TILE ==========
    QVector<QPair<Document::TileCoord, VectorStroke>> addedStrokes;  // For undo
    
    for (const StrokeTiles::TileSegment& seg : segments) {
        // Get or create tile
        Page* tile = document()->getOrCreateTile(seg.coord.first, seg.coord.second);
        if (!tile) continue;
        
        // Ensure tile has enough layers
        while (tile->layerCount() <= m_services.edgelessActiveLayer()) {
            tile->addLayer(QString("Layer %1").arg(tile->layerCount() + 1));
        }
        
        VectorLayer* layer = tile->layer(m_services.edgelessActiveLayer());
        if (!layer) continue;
        
        // Create local stroke (convert from document coords to tile-local)
        VectorStroke localStroke = m_currentStroke;  // Copy base properties (color, width, etc.)
        localStroke.id = QUuid::createUuid().toString(QUuid::WithoutBraces);  // New unique ID for each segment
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
        
        // Mark tile as dirty for persistence (Phase E5)
        document()->markTileDirty(seg.coord);
        
        addedStrokes.append({seg.coord, localStroke});
        
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "  -> Tile" << seg.coord.first << "," << seg.coord.second
                 << "points:" << localStroke.points.size();
#endif
    }
    
    if (!addedStrokes.isEmpty()) {
        UndoAction undoAction;
        undoAction.type = UndoAction::AddStroke;
        undoAction.layerIndex = m_services.edgelessActiveLayer();
        for (const auto& pair : addedStrokes) {
            UndoAction::StrokeSegment seg;
            seg.tileCoord = pair.first;
            seg.stroke = pair.second;
            undoAction.segments.append(seg);
            m_services.markOcrDirtyTile(pair.first);
        }
        m_services.undoSink().push(undoAction);
        m_services.notify(ViewportEvent::StrokesChanged);
    }
    
    // Clear stroke state
    m_currentStroke = VectorStroke();
    m_isDrawing = false;
    m_liveStroke.restartStroke();
    // Keep the live-stroke pixmap for reuse (see finishStroke() comment)
    
    // Trigger repaint
    m_services.requestRepaint();
    
    m_services.notify(ViewportEvent::DocumentModified);
}

void PenController::createStraightLineStroke(const QPointF& start, const QPointF& end)
{
    if (!document()) return;
    
    // Don't create zero-length lines
    if ((start - end).manhattanLength() < 1.0) {
        return;
    }
    
    // Determine color and thickness based on current tool
    QColor strokeColor;
    qreal strokeThickness;
    if (m_services.currentTool() == ToolType::Marker) {
        strokeColor = m_markerColor;
        strokeThickness = m_markerThickness;
    } else {
        strokeColor = m_penColor;
        strokeThickness = m_penThickness;
    }
    
    // Create stroke with just two points (start and end)
    VectorStroke stroke;
    stroke.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    stroke.color = strokeColor;
    stroke.baseThickness = strokeThickness;
    
    // Both points have pressure 1.0 (no pressure variation for straight lines)
    StrokePoint startPt;
    startPt.pos = start;
    startPt.pressure = 1.0;
    stroke.points.append(startPt);
    
    StrokePoint endPt;
    endPt.pos = end;
    endPt.pressure = 1.0;
    stroke.points.append(endPt);
    
    stroke.updateBoundingBox();
    
    if (document()->isEdgeless()) {
        // ========== EDGELESS MODE: Handle tile splitting ==========
        // A straight line may cross multiple tiles. We use a simplified approach:
        // Find all tiles the line passes through and add the appropriate segment.
        
        Document::TileCoord startTile = document()->tileCoordForPoint(start);
        Document::TileCoord endTile = document()->tileCoordForPoint(end);
        
        if (startTile == endTile) {
            // Simple case: line is within one tile
            Page* tile = document()->getOrCreateTile(startTile.first, startTile.second);
            if (!tile) return;
            
            // Ensure tile has enough layers
            while (tile->layerCount() <= m_services.edgelessActiveLayer()) {
                tile->addLayer(QString("Layer %1").arg(tile->layerCount() + 1));
            }
            
            VectorLayer* layer = tile->layer(m_services.edgelessActiveLayer());
            if (!layer) return;
            
            // Convert to tile-local coordinates
            QPointF tileOrigin(startTile.first * Document::EDGELESS_TILE_SIZE,
                               startTile.second * Document::EDGELESS_TILE_SIZE);
            VectorStroke localStroke = stroke;
            localStroke.points[0].pos -= tileOrigin;
            localStroke.points[1].pos -= tileOrigin;
            localStroke.updateBoundingBox();
            
            layer->addStroke(localStroke);
            document()->markTileDirty(startTile);
            
            {
                UndoAction undoAction;
                undoAction.type = UndoAction::AddStroke;
                undoAction.layerIndex = m_services.edgelessActiveLayer();
                UndoAction::StrokeSegment seg;
                seg.tileCoord = startTile;
                seg.stroke = localStroke;
                undoAction.segments.append(seg);
                m_services.markOcrDirtyTile(startTile);
                m_services.undoSink().push(undoAction);
                m_services.notify(ViewportEvent::StrokesChanged);
            }
        } else {
            // Line crosses tile boundaries - sample points along the line
            // and split at tile boundaries (same algorithm as freehand strokes)
            
            // Generate intermediate points along the line
            qreal lineLength = std::sqrt(std::pow(end.x() - start.x(), 2) + 
                                         std::pow(end.y() - start.y(), 2));
            int numPoints = qMax(2, static_cast<int>(lineLength / 10.0));  // ~10px spacing
            
            QVector<StrokePoint> linePoints;
            for (int i = 0; i <= numPoints; ++i) {
                qreal t = static_cast<qreal>(i) / numPoints;
                StrokePoint pt;
                pt.pos = start + t * (end - start);
                pt.pressure = 1.0;
                linePoints.append(pt);
            }
            
            // Split at tile boundaries using the common helper
            // (handles boundary crossings with overlapping points for visual continuity)
            QVector<StrokeTiles::TileSegment> segments = StrokeTiles::splitIntoTileSegments(document(), linePoints);
            
            // Add each segment to its tile
            QVector<QPair<Document::TileCoord, VectorStroke>> addedStrokes;
            
            for (const StrokeTiles::TileSegment& seg : segments) {
                Page* tile = document()->getOrCreateTile(seg.coord.first, seg.coord.second);
                if (!tile) continue;
                
                while (tile->layerCount() <= m_services.edgelessActiveLayer()) {
                    tile->addLayer(QString("Layer %1").arg(tile->layerCount() + 1));
                }
                
                VectorLayer* layer = tile->layer(m_services.edgelessActiveLayer());
                if (!layer) continue;
                
                VectorStroke localStroke;
                localStroke.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
                localStroke.color = strokeColor;
                localStroke.baseThickness = strokeThickness;
                
                QPointF tileOrigin(seg.coord.first * Document::EDGELESS_TILE_SIZE,
                                   seg.coord.second * Document::EDGELESS_TILE_SIZE);
                
                for (const StrokePoint& pt : seg.points) {
                    StrokePoint localPt = pt;
                    localPt.pos -= tileOrigin;
                    localStroke.points.append(localPt);
                }
                localStroke.updateBoundingBox();
                
                layer->addStroke(localStroke);
                document()->markTileDirty(seg.coord);
                
                addedStrokes.append({seg.coord, localStroke});
            }
            
            if (!addedStrokes.isEmpty()) {
                UndoAction undoAction;
                undoAction.type = UndoAction::AddStroke;
                undoAction.layerIndex = m_services.edgelessActiveLayer();
                for (const auto& pair : addedStrokes) {
                    UndoAction::StrokeSegment seg;
                    seg.tileCoord = pair.first;
                    seg.stroke = pair.second;
                    undoAction.segments.append(seg);
                    m_services.markOcrDirtyTile(pair.first);
                }
                m_services.undoSink().push(undoAction);
                m_services.notify(ViewportEvent::StrokesChanged);
            }
        }
    } else {
        // ========== PAGED MODE: Add directly to page ==========
        if (m_straightLinePageIndex < 0 || m_straightLinePageIndex >= document()->pageCount()) {
            return;
        }
        
        Page* page = document()->page(m_straightLinePageIndex);
        if (!page) return;
        
        VectorLayer* layer = page->activeLayer();
        if (!layer) return;
        
        layer->addStroke(stroke);
        
        // Mark page dirty for lazy save (BUG FIX: was missing)
        document()->markPageDirty(m_straightLinePageIndex);
        
        // Push to undo stack (same pattern as finishStroke)
        m_services.undoSink().pushPageStroke(m_straightLinePageIndex, UndoAction::AddStroke, stroke, page->activeLayerIndex);
    }
    
    m_services.notify(ViewportEvent::DocumentModified);
}

void PenController::addPointToStroke(const QPointF& pagePos, qreal pressure, qint64 timestamp)
{
    // ========== OPTIMIZATION: Point Decimation ==========
    // At 360Hz, consecutive points are often <1 pixel apart.
    // Skip points that are too close to reduce memory and rendering work.
    // This typically reduces point count by 50-70% with no visible quality loss.
    // The threshold is zoom-aware: MIN_SCREEN_DISTANCE screen pixels mapped to
    // document space, so decimation granularity stays constant on screen.
    
    // Apply the pen preset's min-width floor here as well so callers that
    // forward raw pressure (e.g. paged-mode startStroke) inherit the floor
    // without every call site having to remember.  For markers this is a
    // no-op since useFixedPressure already clamps pressure to 1.0 upstream.
    const qreal flooredPressure = applyPenPressureFloor(pressure);

    if (!m_currentStroke.points.isEmpty()) {
        const QPointF& lastPos = m_currentStroke.points.last().pos;
        qreal dx = pagePos.x() - lastPos.x();
        qreal dy = pagePos.y() - lastPos.y();
        qreal distSq = dx * dx + dy * dy;

        qreal docThreshold = MIN_SCREEN_DISTANCE / camera().zoom();
        if (distSq < docThreshold * docThreshold) {
            // Point too close - but update pressure peak if higher.
            // Compare the *floored* pressure so the stored peak never slips
            // below the preset's min-width floor.
            if (flooredPressure > m_currentStroke.points.last().pressure) {
                m_currentStroke.points.last().pressure = flooredPressure;
            }
            return;  // Skip this point
        }
    }

    StrokePoint pt;
    pt.pos = pagePos;
    pt.pressure = flooredPressure;
    pt.timestamp = timestamp;
    m_currentStroke.points.append(pt);
    
    // ========== OPTIMIZATION: Dirty Region Update ==========
    // Only repaint the small region around the new point instead of the entire widget.
    // This significantly improves performance, especially on lower-end hardware.
    
    // Use current stroke's thickness (may be pen or marker - marker is typically larger)
    qreal padding = m_currentStroke.baseThickness * 2 * camera().zoom();  // Extra padding for stroke width
    
    // Convert page position to viewport coordinates
    QPointF vpPos = camera().pageToViewport(m_services.activeDrawingPage(), pagePos);
    QRectF dirtyRect(vpPos.x() - padding, vpPos.y() - padding, padding * 2, padding * 2);
    
    // Include line from previous point if exists
    if (m_currentStroke.points.size() > 1) {
        const auto& prevPt = m_currentStroke.points[m_currentStroke.points.size() - 2];
        QPointF prevVpPos = camera().pageToViewport(m_services.activeDrawingPage(), prevPt.pos);
        QRectF prevRect(prevVpPos.x() - padding, prevVpPos.y() - padding, padding * 2, padding * 2);
        dirtyRect = dirtyRect.united(prevRect);
    }
    
    // Update only the dirty region (much faster than full widget repaint)
    m_services.requestRepaint(dirtyRect.toRect().adjusted(-2, -2, 2, 2));
}

qreal PenController::applyPenPressureFloor(qreal rawPressure) const
{
    // Marker uses a fixed pressure of 1.0; no floor needed and no division
    // concerns.  Callers still wrap marker handling with useFixedPressure,
    // but handle it here defensively so the helper is symmetric.
    if (m_services.currentTool() == ToolType::Marker) {
        return qBound(0.1, rawPressure, 1.0);
    }

    const qreal base = m_currentStroke.baseThickness;
    const qreal minP = (base > 0.0)
        ? qBound(0.1, m_penMinStrokeWidth / base, 1.0)
        : 0.1;
    return qBound(minP, rawPressure, 1.0);
}

void PenController::resetLiveStrokeCache()
{
    if (m_services.overlaysAsGeometry()) {
        return;  // the GPU draws the stroke itself
    }
    // Viewport size at the device pixel ratio; the cache remembers the view
    // it was built for and keeps its pixmap when the size still matches.
    const qreal dpr = m_services.viewportDpr();
    const QSize physicalSize(static_cast<int>(m_services.viewportRect().width() * dpr),
                             static_cast<int>(m_services.viewportRect().height() * dpr));
    m_liveStroke.reset(physicalSize, dpr, camera().zoom(), camera().pan());
}

void PenController::addLiveStroke(LiveStroke& out)
{
    const int n = static_cast<int>(m_currentStroke.points.size());
    if (n < 1) return;

    // Paged mode needs a valid drawing page
    const bool isEdgeless = document() && document()->isEdgeless();
    if (!isEdgeless && m_services.activeDrawingPage() < 0) return;

    if (m_services.overlaysAsGeometry()) {
        out.stroke = &m_currentStroke;
        if (isEdgeless) {
            const qreal tile = Document::EDGELESS_TILE_SIZE;
            const QPointF& start = m_currentStroke.points[0].pos;
            out.base = QPointF(std::floor(start.x() / tile), std::floor(start.y() / tile)) * tile;
        }
        out.toViewport = camera().toViewport(
            isEdgeless ? QPointF() : camera().pagePosition(m_services.activeDrawingPage()));
        return;
    }

    // Rebuild after a resize or a transform change during drawing
    const qreal dpr = m_services.viewportDpr();
    const QSize expectedSize(static_cast<int>(m_services.viewportRect().width() * dpr),
                             static_cast<int>(m_services.viewportRect().height() * dpr));
    if (m_liveStroke.needsReset(expectedSize, camera().zoom(), camera().pan())) {
        resetLiveStrokeCache();
    }

    // ========== Sub-Pixel Grid Alignment ==========
    // The layer zoom cache rasterizes strokes in page-local coordinates where
    // the page origin is always at physical pixel (0,0). This live cache
    // rasterizes in viewport coordinates where the page origin lands at
    // physical pixel (pagePos - pan) * zoom * dpr, which is generally
    // fractional. The resulting anti-aliasing mismatch causes a visible
    // sub-pixel shift on pen-up. Fix: snap the page/tile origin to the
    // nearest integer physical pixel so both caches produce identical
    // anti-aliasing for every polygon vertex.
    QPointF snapOrigin;
    if (isEdgeless) {
        const int tileSize = Document::EDGELESS_TILE_SIZE;
        const int tx = static_cast<int>(std::floor(m_currentStroke.points[0].pos.x() / tileSize));
        const int ty = static_cast<int>(std::floor(m_currentStroke.points[0].pos.y() / tileSize));
        snapOrigin = QPointF(tx * tileSize, ty * tileSize);
    } else {
        snapOrigin = camera().pagePosition(m_services.activeDrawingPage());
    }
    const qreal zoom = camera().zoom();
    const QPointF pan = camera().pan();
    const QPointF originPhysical = (snapOrigin - pan) * zoom * dpr;
    const QPointF snapCorrection(std::round(originPhysical.x()) - originPhysical.x(),
                                 std::round(originPhysical.y()) - originPhysical.y());
    const qreal snapTxLogical = snapCorrection.x() / dpr;
    const qreal snapTyLogical = snapCorrection.y() / dpr;

    // Stroke coordinates to cache pixels; also the end cap's mapping
    QTransform toCache;
    toCache.translate(snapTxLogical, snapTyLogical);
    toCache.translate(-pan.x() * zoom, -pan.y() * zoom);
    toCache.scale(zoom, zoom);
    if (!isEdgeless) {
        toCache.translate(snapOrigin.x(), snapOrigin.y());
    }

    m_liveStroke.update(m_currentStroke, toCache, m_services.viewportRect());

    out.cache = &m_liveStroke.pixmap();
    const int strokeAlpha = m_currentStroke.color.alpha();
    out.opacity = (strokeAlpha < 255) ? strokeAlpha / 255.0 : 1.0;

    // End cap at the current position (always moving, so never cached)
    out.hasEndCap = true;
    out.endCapTransform = toCache;
    out.endCapCentre = m_currentStroke.points[n - 1].pos;
    out.endCapRadius =
        qMax(m_currentStroke.baseThickness * m_currentStroke.points[n - 1].pressure, 1.0) / 2.0;
    out.endCapColor = m_currentStroke.color;
}

void PenController::addStraightLinePreview(OverlayList& out) const
{
    QPointF vpStart, vpEnd;
    if (document() && document()->isEdgeless()) {
        // Edgeless: coordinates are in document space
        vpStart = camera().documentToViewport(m_straightLineStart);
        vpEnd = camera().documentToViewport(m_straightLinePreviewEnd);
    } else {
        // Paged: coordinates are in page-local space
        const QPointF pageOrigin = camera().pagePosition(m_straightLinePageIndex);
        vpStart = camera().documentToViewport(m_straightLineStart + pageOrigin);
        vpEnd = camera().documentToViewport(m_straightLinePreviewEnd + pageOrigin);
    }

    // Current tool's color and thickness
    const QColor previewColor = (m_services.currentTool() == ToolType::Marker) ? m_markerColor : m_penColor;
    const qreal previewThickness =
        (m_services.currentTool() == ToolType::Marker) ? m_markerThickness : m_penThickness;

    out << Overlay::line(QLineF(vpStart, vpEnd),
                         QPen(previewColor, previewThickness * camera().zoom(),
                              Qt::SolidLine, Qt::RoundCap));
}
