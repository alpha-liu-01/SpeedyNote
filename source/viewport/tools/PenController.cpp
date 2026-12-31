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

#include "../../core/NewId.h"
#include "StrokeTiles.h"
#include "../InputRouter.h"
#include "../UndoSink.h"
#include "../ViewportCamera.h"
#include "../../core/Document.h"
#include "../../core/Page.h"
#include "../../layers/VectorLayer.h"
#include "../../platform/PlatformServices.h"

#include <QLineF>
#include <QRegion>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <utility>

#ifdef SPEEDYNOTE_DEBUG
#include <QDebug>
#endif

PenController::PenController(ViewportServices& services)
    : ToolController(services)
{
    m_restTimer.setInterval(REST_LOOK_MS);
    QObject::connect(&m_restTimer, &QTimer::timeout, &m_restTimer, [this] { lookIfItRests(); });
}

// ============================================================================
// Pointer
// ============================================================================

void PenController::press(const PointerEvent& pe)
{
    m_regular = pe.modifiers & Qt::ShiftModifier;
    // A shape is pulled open: only the start counts. (A polygon is drawn.)
    if (m_shapeKind != Shape::Kind::None && m_shapeKind != Shape::Kind::Polygon) {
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
        m_strokeLook = m_services.lookOf(m_straightLinePageIndex, document()->tileCoordForPoint(m_straightLineStart));
        m_straightLinePreviewEnd = m_straightLineStart;
        m_isDrawingStraightLine = true;
        m_services.input().setPointerActive(true);  // Keep pointer active for move/release
        return;
    }

    startStroke(pe);
}

void PenController::move(const PointerEvent& pe)
{
    m_regular = pe.modifiers & Qt::ShiftModifier;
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
    if (m_isDrawing && m_snapped.isValid()) {
        changeSnapped(pe);
    } else if (m_isDrawing && (tool == ToolType::Pen || tool == ToolType::Marker)) {
        continueStroke(pe);
        if (m_restTimer.isActive() && (pe.viewportPos - m_restsAt).manhattanLength() > REST_PX) {
            m_restsAt = pe.viewportPos;
            m_resting.start();
            m_lookedAtRest = false;
        }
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

        if (const Shape shape = pulledTo(endPoint); (m_straightLineStart - endPoint).manhattanLength() >= 1.0) {
            addShape(shape, m_straightLinePageIndex);
        }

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
    if (slot != OverlaySlot::BelowSelection) {
        return;
    }
    if (m_isDrawingStraightLine && (m_shapeKind == Shape::Kind::Line || m_shapeKind == Shape::Kind::None) && !m_regular) {
        addStraightLinePreview(out);
    } else if (m_isDrawingStraightLine) {
        showShape(out, pulledTo(m_straightLinePreviewEnd), m_straightLinePageIndex, nullptr);
    } else if (m_isDrawing && m_snapped.isValid()) {
        showShape(out, m_snapped, m_services.activeDrawingPage(), &m_currentStroke);
    }
}

bool PenController::contributeLiveStroke(LiveStroke& out)
{
    // In-progress stroke, from the incremental cache (Task 2.3)
    if (m_isDrawing && !m_snapped.isValid() && !m_currentStroke.points.isEmpty() && m_services.activeDrawingPage() >= 0) {
        addLiveStroke(out);
        return out.active();
    }
    return false;
}

void PenController::updateCursor()
{
    const bool marker = m_services.currentTool() == ToolType::Marker;
    m_services.setToolCursor(m_cursor.get(seenOn(m_services.look()),
                                          (marker ? m_markerThickness : m_penThickness) * camera().zoom(),
                                          m_services.viewportDpr()));
}

// ============================================================================
// Settings
// ============================================================================

void PenController::setPenColors(const QColor& onLight, const QColor& onDark)
{
    m_penColor = onLight;
    m_penColorOnDark = onDark;
}

QColor PenController::seenOn(PaperLook look) const
{
    return m_services.currentTool() == ToolType::Marker ? markerColor(look) : penColor(look);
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

void PenController::setMarkerColors(const QColor& onLight, const QColor& onDark)
{
    m_markerColor = onLight;
    m_markerColorOnDark = onDark;
}

void PenController::setMarkerThickness(qreal thickness)
{
    // Marker is typically wider than the pen
    m_markerThickness = qBound(1.0, thickness, 100.0);
}

void PenController::abandon()
{
    m_isDrawingStraightLine = false;
    m_straightLinePageIndex = -1;
    m_isDrawing = false;
    m_snapped = {};
    m_restTimer.stop();
    m_currentStroke = VectorStroke();
    m_liveStroke.restartStroke();
    m_services.requestRepaint();
}

qreal PenController::pressureOfFinger(QPointF pos, qint64 timestamp)
{
    if (m_currentStroke.points.isEmpty()) {
        m_fingerSpeed = 0.0;
    } else {
        // Several events may come at once, so each counts as much as the time it stands for
        const qreal ms = qMax<qint64>(1, timestamp - m_fingerWhen);
        const qreal speed = QLineF(m_fingerAt, pos).length() / ms;
        m_fingerSpeed += (speed - m_fingerSpeed) * (1.0 - std::exp(-ms / FINGER_SMOOTH_MS));
    }
    m_fingerAt = pos;
    m_fingerWhen = timestamp;
    return FINGER_SLOW - (FINGER_SLOW - FINGER_QUICK) * qMin(1.0, m_fingerSpeed / FINGER_QUICK_AT);
}

// ============================================================================
// Shapes
// ============================================================================

QPointF PenController::onPage(const PointerEvent& pe, int pageIndex) const
{
    const QPointF at = camera().viewportToDocument(pe.viewportPos);
    return document()->isEdgeless() ? at : at - camera().pagePosition(pageIndex);
}

Shape PenController::pulledTo(const QPointF& end) const
{
    const Shape::Kind kind = m_shapeKind == Shape::Kind::None ? Shape::Kind::Line : m_shapeKind;
    return Shape::pulled(kind, m_straightLineStart, end, m_regular);
}

void PenController::lookIfItRests()
{
    if (!m_isDrawing || m_snapped.isValid()) {
        m_restTimer.stop();
        return;
    }
    if (m_lookedAtRest || m_resting.elapsed() < REST_MS) {
        return;
    }
    m_lookedAtRest = true;  // once, until it goes on
    m_snapped = Shape::recognized(m_currentStroke.points, 1.0 / camera().zoom());
    if (!m_snapped.isValid()) {
        return;
    }
    m_restTimer.stop();
    m_snappedFirst = m_snapped;
    m_snappedAt = m_currentStroke.points.last().pos;
    m_changesSnapped = false;
    PlatformServices::instance().tick();
    m_services.requestRepaint();
}

/// The pen hasn't lifted yet: the end of a line follows it, and everything else grows and shrinks.
void PenController::changeSnapped(const PointerEvent& pe)
{
    const QPointF at = onPage(pe, m_services.activeDrawingPage());
    const QPointF by = at - m_snappedAt;
    m_changesSnapped = m_changesSnapped || QLineF({}, by).length() * camera().zoom() > SNAPPED_PX;
    if (!m_changesSnapped) {
        return;
    }
    if (m_snapped.kind == Shape::Kind::Line || m_snapped.kind == Shape::Kind::Arrow) {
        m_snapped = m_snappedFirst.withCorner(1, m_snappedFirst.corners[1] + by, m_regular);
    } else {
        QPointF centre;
        for (const QPointF& corner : m_snappedFirst.corners) {
            centre += corner / m_snappedFirst.corners.size();
        }
        const qreal before = QLineF(centre, m_snappedAt).length();
        const qreal grows = before > 0.0 ? qMax(0.05, QLineF(centre, at).length() / before) : 1.0;
        QTransform larger;
        larger.translate(centre.x(), centre.y());
        larger.scale(grows, grows);
        larger.translate(-centre.x(), -centre.y());
        m_snapped = m_snappedFirst.mapped(larger);
    }
    m_services.requestRepaint();
}

VectorStroke PenController::strokeOf(const Shape& shape, const VectorStroke* from) const
{
    VectorStroke stroke;
    stroke.id = NewId::make();
    qreal pressure = 1.0;
    if (from) {
        stroke.color = from->color;
        stroke.baseThickness = from->baseThickness;
        // As wide as it was drawn, on average
        qreal sum = 0.0;
        for (const StrokePoint& point : from->points) {
            sum += point.pressure;
        }
        pressure = from->points.isEmpty() ? 1.0 : sum / from->points.size();
    } else {
        stroke.color = m_strokeLook.stored(seenOn(m_strokeLook));
        stroke.baseThickness = m_services.currentTool() == ToolType::Marker ? m_markerThickness : m_penThickness;
    }
    shape.applyTo(stroke, pressure);
    if (document()->isEdgeless() && !stroke.points.isEmpty()) {
        // With points along it, so that each piece stays near its tile
        const QPointF first = shape.corners.first();
        if (std::any_of(stroke.points.cbegin(), stroke.points.cend(), [&](const StrokePoint& point) {
                return document()->tileCoordForPoint(point.pos) != document()->tileCoordForPoint(first);
            })) {
            shape.applyTo(stroke, pressure, shape.kind == Shape::Kind::Line ? 10.0 : 40.0);
        }
    }
    return stroke;
}

void PenController::addShape(const Shape& shape, int pageIndex, const VectorStroke* from, bool inkFirst)
{
    if (!document() || !shape.isValid()) {
        return;
    }
    const VectorStroke stroke = strokeOf(shape, from);
    from = inkFirst ? from : nullptr;
    UndoAction change;
    change.type = UndoAction::TransformSelection;
    if (document()->isEdgeless()) {
        if (!from) {
            addEdgelessStroke(stroke);
            return;
        }
        change.layerIndex = m_services.edgelessActiveLayer();
        const auto inkPieces = StrokeTiles::addToEdgelessTiles(document(), *from, change.layerIndex);
        UndoAction ink;
        ink.type = UndoAction::AddStroke;
        ink.layerIndex = change.layerIndex;
        QVector<StrokeTiles::StrokePiece> pieces;
        for (const auto& [tile, piece] : inkPieces) {
            UndoAction::StrokeSegment segment;
            segment.tileCoord = tile;
            segment.stroke = piece;
            segment.layerIndex = change.layerIndex;
            ink.segments.append(segment);
            pieces.append({tile, piece});
        }
        change.removedSegments = ink.segments;
        const auto removed = StrokeTiles::removePieces(document(), change.layerIndex, pieces);
        const auto added = StrokeTiles::addToEdgelessTiles(document(), stroke, change.layerIndex);
        for (const auto& [tile, piece] : added) {
            UndoAction::StrokeSegment segment;
            segment.tileCoord = tile;
            segment.stroke = piece;
            segment.layerIndex = change.layerIndex;
            change.addedSegments.append(segment);
        }
        StrokeTiles::freeEmptyTiles(document(), removed);
        m_services.markOcrDirtyTiles(change);
        m_services.undoSink().push(ink);
        m_services.undoSink().push(change);
    } else {
        Page* page = document()->page(pageIndex);
        VectorLayer* layer = page ? page->activeLayer() : nullptr;
        if (!layer) {
            return;
        }
        layer->addStroke(stroke);
        document()->markPageDirty(pageIndex, true);
        const int index = page->activeLayerIndex;
        m_services.undoSink().pushPageStroke(pageIndex, UndoAction::AddStroke, from ? *from : stroke, index);
        if (from) {
            change.layerIndex = index;
            UndoAction::StrokeSegment segment;
            segment.pageIndex = pageIndex;
            segment.layerIndex = index;
            segment.stroke = *from;
            change.removedSegments.append(segment);
            segment.stroke = stroke;
            change.addedSegments.append(segment);
            m_services.undoSink().push(change);
        }
    }
    m_services.notify(ViewportEvent::StrokesChanged);
    m_services.notify(ViewportEvent::DocumentModified);
}

void PenController::showShape(OverlayList& out, const Shape& shape, int pageIndex, const VectorStroke* from)
{
    if (shape.kind != m_shownShape.kind || shape.corners != m_shownShape.corners) {
        m_shownShape = shape;
        m_shown = strokeOf(shape, from);  // with another id: renderers keep what they made of it
    }
    OverlayItem item;
    item.kind = OverlayItem::Kind::Strokes;
    item.strokes = {m_shown};
    item.turned = m_strokeLook.turned;
    item.transform = camera().toViewport(document()->isEdgeless() ? QPointF() : camera().pagePosition(pageIndex));
    out << item;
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
    qreal strokeThickness;
    bool useFixedPressure = false;  // Marker uses fixed thickness (ignores pressure)
    
    if (m_services.currentTool() == ToolType::Marker) {
        strokeThickness = m_markerThickness;
        useFixedPressure = true;            // Fixed thickness, no pressure variation
    } else {
        strokeThickness = m_penThickness;
        useFixedPressure = false;           // Pen uses pressure for thickness
    }
    
    m_snapped = {};
    m_shownShape = {};
    if (m_holdMakesShapes && m_shapeKind == Shape::Kind::None) {
        m_restsAt = pe.viewportPos;
        m_resting.start();
        m_lookedAtRest = false;
        m_restTimer.start();
    }

    // A mouse has no pressure that could rise
    const bool softens = m_softStart && !useFixedPressure && pe.source == PointerEvent::Stylus;
    
    // For edgeless mode, we don't require a page hit - we use document coordinates
    if (document()->isEdgeless()) {
        m_isDrawing = true;
        // CR-4: active drawing page 0 is used for edgeless mode to satisfy
        // the activeDrawingPage() >= 0 checks of the live-stroke overlay (addLiveStroke).
        // The actual tile is tracked in m_edgelessDrawingTile.
        m_services.setActiveDrawingPage(0);
        
        // Initialize new stroke
        const QPointF docPt = camera().viewportToDocument(pe.viewportPos);
        m_edgelessDrawingTile = document()->tileCoordForPoint(docPt);
        m_strokeLook = m_services.lookOf(-1, m_edgelessDrawingTile);
        m_currentStroke = VectorStroke();
        m_currentStroke.id = NewId::make();
        m_currentStroke.color = m_strokeLook.stored(seenOn(m_strokeLook));
        m_currentStroke.baseThickness = strokeThickness;
        
        // Reset incremental rendering cache
        resetLiveStrokeCache();
        
        m_softens = softens;
        
        // Add first point (stored in DOCUMENT coordinates for edgeless)
        // Marker uses fixed pressure (1.0) for consistent thickness.
        takePoint(docPt, useFixedPressure ? 1.0 : pe.source == PointerEvent::Touch ? pressureOfFinger(pe.viewportPos, pe.timestamp) : pe.pressure,
                  pe.timestamp);
        return;
    }
    
    // Paged mode - require valid page hit
    if (!pe.pageHit.valid()) return;
    
    m_isDrawing = true;
    m_services.setActiveDrawingPage(pe.pageHit.pageIndex);
    
    // Initialize new stroke
    m_strokeLook = m_services.lookOf(pe.pageHit.pageIndex, {});
    m_currentStroke = VectorStroke();
    m_currentStroke.id = NewId::make();
    m_currentStroke.color = m_strokeLook.stored(seenOn(m_strokeLook));
    m_currentStroke.baseThickness = strokeThickness;
    
    // Reset incremental rendering cache (Task 2.3)
    resetLiveStrokeCache();
    m_softens = softens;
    
    // Add first point (in page-local coordinates)
    // Marker uses fixed pressure (1.0) for consistent thickness
    qreal effectivePressure = useFixedPressure ? 1.0
        : pe.source == PointerEvent::Touch ? pressureOfFinger(pe.viewportPos, pe.timestamp) : pe.pressure;
    addPointToStroke(pe.pageHit.pagePoint, effectivePressure, pe.timestamp);
}

void PenController::continueStroke(const PointerEvent& pe)
{
    if (!m_isDrawing || !document()) return;
    
    // Task 2.8: Marker uses fixed pressure (1.0) for consistent thickness.
    bool useFixedPressure = (m_services.currentTool() == ToolType::Marker);
    qreal effectivePressure = useFixedPressure ? 1.0
        : pe.source == PointerEvent::Touch ? pressureOfFinger(pe.viewportPos, pe.timestamp) : pe.pressure;

    // For edgeless mode, use document coordinates directly
    if (document()->isEdgeless()) {
        QPointF docPt = camera().viewportToDocument(pe.viewportPos);

        if (!takePoint(docPt, effectivePressure, pe.timestamp)) {
            return;
        }
        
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
    
    m_restTimer.stop();
    // Finalize stroke
    m_currentStroke.updateBoundingBox();

    const bool asked = m_shapeKind == Shape::Kind::Polygon;
    if (asked) {
        m_snapped = Shape::recognized(m_currentStroke.points, 1.0 / camera().zoom(), m_shapeKind);
    }
    if (m_snapped.isValid()) {
        const VectorStroke ink = std::exchange(m_currentStroke, VectorStroke());
        const Shape shape = std::exchange(m_snapped, Shape());
        m_isDrawing = false;
        m_liveStroke.restartStroke();
        addShape(shape, m_services.activeDrawingPage(), &ink, !asked);
        m_services.requestRepaint();
        return;
    }
    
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
            document()->markPageDirty(m_services.activeDrawingPage(), true);
            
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
    // StrokeTiles cuts the stroke at the borders of tiles, so that the stroke
    // cache can work per tile.
    
    if (m_currentStroke.points.isEmpty()) {
        m_isDrawing = false;
        m_currentStroke = VectorStroke();
        m_liveStroke.release();
        return;
    }
    
    addEdgelessStroke(m_currentStroke);

    // Clear stroke state
    m_currentStroke = VectorStroke();
    m_isDrawing = false;
    m_liveStroke.restartStroke();
    // Keep the live-stroke pixmap for reuse (see finishStroke() comment)
    
    // Trigger repaint
    m_services.requestRepaint();
    
    m_services.notify(ViewportEvent::DocumentModified);
}

void PenController::addEdgelessStroke(const VectorStroke& stroke)
{
    UndoAction undoAction;
    undoAction.type = UndoAction::AddStroke;
    undoAction.layerIndex = m_services.edgelessActiveLayer();
    const auto pieces = StrokeTiles::addToEdgelessTiles(document(), stroke, undoAction.layerIndex);
    for (const auto& [tile, piece] : pieces) {
        UndoAction::StrokeSegment segment;
        segment.tileCoord = tile;
        segment.stroke = piece;
        undoAction.segments.append(segment);
        m_services.markOcrDirtyTile(tile);
    }
    if (!pieces.isEmpty()) {
        m_services.undoSink().push(undoAction);
        m_services.notify(ViewportEvent::StrokesChanged);
    }
}

void PenController::createStraightLineStroke(const QPointF& start, const QPointF& end)
{
    // Don't create zero-length lines
    if ((start - end).manhattanLength() >= 1.0) {
        addShape({Shape::Kind::Line, {start, end}}, m_straightLinePageIndex);
    }
}

bool PenController::takePoint(const QPointF& pos, qreal pressure, qint64 timestamp)
{
    // ========== OPTIMIZATION: Point Decimation ==========
    // At 360Hz, consecutive points are often <1 pixel apart.
    // Skip points that are too close to reduce memory and rendering work.
    // This typically reduces point count by 50-70% with no visible quality loss.
    // The threshold is zoom-aware: MIN_SCREEN_DISTANCE screen pixels mapped to
    // document space, so decimation granularity stays constant on screen.
    QVector<StrokePoint>& points = m_currentStroke.points;
    if (!points.isEmpty()) {
        const QPointF d = pos - points.last().pos;
        const qreal docThreshold = MIN_SCREEN_DISTANCE / camera().zoom();
        if (QPointF::dotProduct(d, d) < docThreshold * docThreshold) {
            // Too close, but the pressure counts if it is higher. As long as there is
            // only one point it may be a dot, which is as thick as it was pressed.
            const qreal most = points.size() > 1 ? mostPressureAt(points.size() - 1) : 1.0;
            points.last().pressure = qMax(points.last().pressure,
                                          applyPenPressureFloor(qMin(pressure, most)));
            return false;
        }
        if (points.size() == 1) {
            // Not a dot, so it begins a line
            points.first().pressure =
                applyPenPressureFloor(qMin(points.first().pressure, mostPressureAt(0)));
        }
    }

    // The preset's min-width floor is baked into the pressure, here for all callers.
    // For markers this is a no-op, as their pressure is always 1.0.
    StrokePoint pt;
    pt.pos = pos;
    pt.pressure = applyPenPressureFloor(points.isEmpty() ? pressure
                                                         : qMin(pressure, mostPressureAt(points.size())));
    pt.timestamp = timestamp;
    points.append(pt);
    return true;
}

qreal PenController::mostPressureAt(qsizetype index) const
{
    if (!m_softens || index >= SOFT_START_POINTS) {
        return 1.0;
    }
    return SOFT_START_PRESSURE + (1.0 - SOFT_START_PRESSURE) * qreal(index) / SOFT_START_POINTS;
}

void PenController::addPointToStroke(const QPointF& pagePos, qreal pressure, qint64 timestamp)
{
    if (!takePoint(pagePos, pressure, timestamp)) {
        return;
    }
    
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
        out.turned = m_strokeLook.turned;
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

    VectorStroke shown = m_currentStroke;  // shares the points
    shown.color = m_strokeLook.ink(shown.color);
    m_liveStroke.update(shown, toCache, m_services.viewportRect());

    out.cache = &m_liveStroke.pixmap();
    const int strokeAlpha = shown.color.alpha();
    out.opacity = (strokeAlpha < 255) ? strokeAlpha / 255.0 : 1.0;

    // End cap at the current position (always moving, so never cached)
    out.hasEndCap = true;
    out.endCapTransform = toCache;
    out.endCapCentre = m_currentStroke.points[n - 1].pos;
    out.endCapRadius =
        qMax(m_currentStroke.baseThickness * m_currentStroke.points[n - 1].pressure, 1.0) / 2.0;
    out.endCapColor = shown.color;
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
    const QColor previewColor = m_strokeLook.ink(m_strokeLook.stored(seenOn(m_strokeLook)));
    const qreal previewThickness =
        (m_services.currentTool() == ToolType::Marker) ? m_markerThickness : m_penThickness;

    out << Overlay::line(QLineF(vpStart, vpEnd),
                         QPen(previewColor, previewThickness * camera().zoom(),
                              Qt::SolidLine, Qt::RoundCap));
}
