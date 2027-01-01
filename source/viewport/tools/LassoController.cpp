// ============================================================================
// LassoController - Implementation
// ============================================================================
// R1 Phase 5. Moved out of DocumentViewport (the lasso pointer handlers,
// finalizeLassoSelection, the selection cache and background snapshot, the
// transform handles, apply/cancel, the clipboard commands, recolour and the
// lasso overlays) unchanged, with the viewport reached through
// ViewportServices.
// ============================================================================

#include "LassoController.h"

#include "../../core/NewId.h"
#include "SelectionHandles.h"
#include "StrokeTiles.h"
#include "../InputRouter.h"
#include "../UndoSink.h"
#include "../ViewportCamera.h"
#include "../../core/Document.h"
#include "../../core/Page.h"
#include "../../layers/VectorLayer.h"

#include <QHash>
#include <QSet>

#include <algorithm>
#include <cmath>

// Shared by every viewport
LassoController::StrokeClipboard LassoController::s_clipboard;

// ============================================================================
// Pointer
// ============================================================================

void LassoController::press(const PointerEvent& pe)
{
    if (!document()) return;
    
    // Task 2.10.5: Check for handle/transform hit on existing selection
    if (m_lassoSelection.isValid()) {
        HandleHit hit = hitTestSelectionHandles(pe.viewportPos, pe.source == PointerEvent::Touch);
        
        if (hit != HandleHit::None) {
            // Start transform operation
            startSelectionTransform(hit, pe.viewportPos);
            m_services.input().setPointerActive(true);
            return;
        }
        
        // Task 2.10.6: Click outside selection - apply transform (if any) and clear
        if (m_lassoSelection.hasTransform()) {
            applySelectionTransform();  // This also clears the selection
        } else {
            clearSelection();
        }
    }
    
    // Start new lasso path
    m_lassoPath.clear();
    resetLassoPathCache();  // P1: Initialize cache for incremental rendering
    
    // Use appropriate coordinates based on mode
    QPointF pt;
    if (document()->isEdgeless()) {
        pt = camera().viewportToDocument(pe.viewportPos);
    } else if (pe.pageHit.valid()) {
        pt = pe.pageHit.pagePoint;
        m_lassoSelection.sourcePageIndex = pe.pageHit.pageIndex;
    } else {
        return;  // No valid page hit in paged mode
    }
    
    m_lassoPath << pt;
    m_isDrawingLasso = true;
    m_services.input().setPointerActive(true);
    
    m_services.requestRepaint();
}

void LassoController::move(const PointerEvent& pe)
{
    if (!document()) return;
    m_regular = pe.modifiers & Qt::ShiftModifier;
    
    // Task 2.10.5: Handle transform updates
    if (m_isTransformingSelection) {
        updateSelectionTransform(pe.viewportPos);
        return;
    }
    
    if (!m_isDrawingLasso) return;
    
    // Add point to lasso path
    QPointF pt;
    if (document()->isEdgeless()) {
        pt = camera().viewportToDocument(pe.viewportPos);
    } else if (pe.pageHit.valid() && pe.pageHit.pageIndex == m_lassoSelection.sourcePageIndex) {
        pt = pe.pageHit.pagePoint;
    } else if (m_lassoSelection.sourcePageIndex >= 0) {
        // Pointer moved off page - extrapolate
        QPointF docPos = camera().viewportToDocument(pe.viewportPos);
        QPointF pageOrigin = camera().pagePosition(m_lassoSelection.sourcePageIndex);
        pt = docPos - pageOrigin;
    } else {
        return;
    }
    
    // Point decimation for lasso path (similar to stroke)
    QPointF lastPt;
    bool hasLastPoint = !m_lassoPath.isEmpty();
    if (hasLastPoint) {
        lastPt = m_lassoPath.last();
        qreal dx = pt.x() - lastPt.x();
        qreal dy = pt.y() - lastPt.y();
        if (dx * dx + dy * dy < 4.0) {  // 2px minimum distance
            return;  // Skip this point
        }
    }
    
    m_lassoPath << pt;
    
    // P2: Dirty region update - only repaint the new segment's bounding rect
    if (hasLastPoint) {
        // Convert both points to viewport coordinates
        QPointF vpLast, vpCurrent;
        if (document()->isEdgeless()) {
            vpLast = camera().documentToViewport(lastPt);
            vpCurrent = camera().documentToViewport(pt);
        } else {
            QPointF pageOrigin = camera().pagePosition(m_lassoSelection.sourcePageIndex);
            vpLast = camera().documentToViewport(lastPt + pageOrigin);
            vpCurrent = camera().documentToViewport(pt + pageOrigin);
        }
        
        // Calculate dirty rect with padding for line width and antialiasing
        QRectF dirtyRect = QRectF(vpLast, vpCurrent).normalized();
        dirtyRect.adjust(-4, -4, 4, 4);  // Account for line width (1.5) + padding
        m_services.requestRepaint(dirtyRect.toRect());
    } else {
        // First point - update a small region around it
        QPointF vpPt = document()->isEdgeless() 
            ? camera().documentToViewport(pt)
            : camera().documentToViewport(pt + camera().pagePosition(m_lassoSelection.sourcePageIndex));
        QRectF dirtyRect(vpPt.x() - 5, vpPt.y() - 5, 10, 10);
        m_services.requestRepaint(dirtyRect.toRect());
    }
}

void LassoController::release(const PointerEvent& pe)
{
    // A press that started nothing (paged, off every page) ends like any
    // other sequence.
    if (!m_isDrawingLasso && !m_isTransformingSelection) {
        m_services.finishPointerSequence();
        return;
    }

    if (!document()) return;
    
    // Task 2.10.5: Finalize transform if active
    if (m_isTransformingSelection) {
        finalizeSelectionTransform();
        m_services.input().setPointerActive(false);
        return;
    }
    
    if (m_isDrawingLasso) {
        // Add final point
        QPointF pt;
        if (document()->isEdgeless()) {
            pt = camera().viewportToDocument(pe.viewportPos);
        } else if (pe.pageHit.valid()) {
            pt = pe.pageHit.pagePoint;
        } else if (m_lassoSelection.sourcePageIndex >= 0) {
            QPointF docPos = camera().viewportToDocument(pe.viewportPos);
            QPointF pageOrigin = camera().pagePosition(m_lassoSelection.sourcePageIndex);
            pt = docPos - pageOrigin;
        }
        
        if (!pt.isNull()) {
            m_lassoPath << pt;
        }
        
        // Task 2.10.2: Find strokes within the lasso path
        finalizeLassoSelection();
        m_isDrawingLasso = false;
    }
    
    m_services.input().setPointerActive(false);
    m_services.requestRepaint();
    if (!m_lastPath.isEmpty()) {
        m_services.notify(ViewportEvent::LassoFoundNoStrokes);
        m_lastPath.clear();
    }
}

void LassoController::resetLassoPathCache()
{
    if (m_services.overlaysAsGeometry()) {
        m_lassoPathCache.release();
        return;
    }
    // Viewport size at the device pixel ratio
    const qreal dpr = m_services.viewportDpr();
    const QRect view = m_services.viewportRect();
    m_lassoPathCache.reset(QSize(static_cast<int>(view.width() * dpr),
                                 static_cast<int>(view.height() * dpr)),
                           dpr, camera().zoom(), camera().pan());
}

// ============================================================================
// Lifecycle and commands
// ============================================================================

void LassoController::deactivate(ToolType from, ToolType to)
{
    if (from == ToolType::Lasso && to != ToolType::Lasso) {
        putDown();
    }
}

bool LassoController::isSelectionThere() const
{
    if (!m_lassoSelection.isValid() || !document()) {
        return false;
    }
    const auto idsOf = [this](const Page* page) {
        QSet<QString> ids;
        if (const VectorLayer* layer = page ? page->layer(m_lassoSelection.sourceLayerIndex) : nullptr) {
            for (const VectorStroke& stroke : layer->strokes()) {
                ids.insert(stroke.id);
            }
        }
        return ids;
    };
    if (!document()->isEdgeless()) {
        const int page = m_lassoSelection.sourcePageIndex;
        const QSet<QString> there = idsOf(document()->isPageLoaded(page) ? document()->page(page) : nullptr);
        return std::all_of(m_lassoSelection.selectedStrokes.cbegin(), m_lassoSelection.selectedStrokes.cend(),
                           [&](const VectorStroke& stroke) { return there.contains(stroke.id); });
    }
    QHash<Document::TileCoord, QSet<QString>> there;
    return std::all_of(m_lassoSelection.pieces.cbegin(), m_lassoSelection.pieces.cend(), [&](const StrokeTiles::StrokePiece& piece) {
        if (!document()->isTileLoaded(piece.tile)) {
            return document()->tileExistsOnDisk(piece.tile);  // then nothing was undone there
        }
        if (!there.contains(piece.tile)) {
            there.insert(piece.tile, idsOf(document()->getTile(piece.tile.first, piece.tile.second)));
        }
        return there.value(piece.tile).contains(piece.stroke.id);
    });
}

void LassoController::putDown()
{
    if (m_lassoSelection.isValid() && m_lassoSelection.hasTransform()) {
        applySelectionTransform();
    } else {
        clearSelection();
    }
}

bool LassoController::escapeGesture()
{
    // Priority 1: Cancel lasso selection or drawing. The selection is cleared
    // when switching away from the Lasso tool, so only this tool can have one.
    if (m_lassoSelection.isValid() || m_isDrawingLasso) {
        cancelSelectionTransform();
        return true;
    }
    return false;
}

bool LassoController::claimsOffPagePress(const PointerEvent& pe) const
{
    // The selection box can be dragged past a page edge, and its handles are
    // drawn outside the box either way.
    return m_lassoSelection.isValid()
        && hitTestSelectionHandles(pe.viewportPos) != HandleHit::None;
}

void LassoController::offPageTap(Qt::KeyboardModifiers modifiers)
{
    Q_UNUSED(modifiers);
    if (m_lassoSelection.isValid()) {
        if (m_lassoSelection.hasTransform()) {
            applySelectionTransform();  // Also clears the selection
        } else {
            clearSelection();
        }
    }
}

void LassoController::copy()
{
    if (!m_lassoSelection.isValid()) {
        return;
    }
    
    s_clipboard.clear();
    
    // Get current transform and apply it to strokes before copying
    QTransform transform = buildSelectionTransform();
    
    for (const VectorStroke& stroke : m_lassoSelection.selectedStrokes) {
        VectorStroke transformedStroke = stroke;
        transformStrokePoints(transformedStroke, transform);
        // Give new ID to avoid conflicts when pasting
        transformedStroke.id = NewId::make();
        s_clipboard.strokes.append(transformedStroke);
    }
    
    s_clipboard.hasContent = true;
    s_clipboard.turned = selectionLook().turned;
    
    // Action Bar: Notify that stroke clipboard now has content
    m_services.notify(ViewportEvent::StrokeClipboardChanged);
}

void LassoController::cut()
{
    if (!m_lassoSelection.isValid()) {
        return;
    }
    
    // Copy first
    copy();
    
    // Then delete
    deleteSelection();
}

void LassoController::paste() { pasteStrokes(false); }

void LassoController::pasteAndSelect()
{
    putDown();
    pasteStrokes(true);
}

void LassoController::pasteStrokes(bool select)
{
    LassoSelection pasted;
    if (!s_clipboard.hasContent || s_clipboard.strokes.isEmpty() || !document()) {
        return;
    }
    
    // Calculate clipboard bounding box
    QRectF clipboardBounds;
    for (const VectorStroke& stroke : s_clipboard.strokes) {
        if (clipboardBounds.isNull()) {
            clipboardBounds = stroke.boundingBox;
        } else {
            clipboardBounds = clipboardBounds.united(stroke.boundingBox);
        }
    }
    
    // Calculate paste offset: center clipboard content at viewport center
    const QRect view = m_services.viewportRect();
    QPointF viewCenter(view.width() / 2.0, view.height() / 2.0);
    QPointF docCenter = camera().viewportToDocument(viewCenter);
    QPointF clipboardCenter = clipboardBounds.center();
    QPointF offset = docCenter - clipboardCenter;
    
    // They look as they did where they were copied
    const bool other = m_services.look().turned != s_clipboard.turned;
    Says::NewWords words;  // what was typed for them goes with them
    const auto toHere = [&, other](VectorStroke& stroke) { words.rename(stroke); stroke.color = other && stroke.color.alpha() == 255 ? DarkPaper::turned(stroke.color) : stroke.color; };

    if (document()->isEdgeless()) {
        UndoAction undoAction;
        undoAction.type = UndoAction::AddStroke;
        undoAction.layerIndex = m_services.edgelessActiveLayer();

        for (const VectorStroke& stroke : s_clipboard.strokes) {
            VectorStroke pastedStroke = stroke;
            toHere(pastedStroke);
            for (StrokePoint& pt : pastedStroke.points)
                pt.pos += offset;
            pastedStroke.updateBoundingBox();

            auto addedSegments = StrokeTiles::addToEdgelessTiles(document(), pastedStroke, m_services.edgelessActiveLayer());
            for (const auto& seg : addedSegments) {
                UndoAction::StrokeSegment s;
                s.tileCoord = seg.first;
                s.stroke = seg.second;
                undoAction.segments.append(s);
                pasted.pieces.append({seg.first, seg.second});
            }
            pasted.selectedStrokes.append(pastedStroke);
        }
        pasted.sourceLayerIndex = m_services.edgelessActiveLayer();
        if (!undoAction.segments.isEmpty())
            m_services.undoSink().push(undoAction);
    } else {
        int pageIndex = m_services.currentPage();
        if (pageIndex < 0 || pageIndex >= document()->pageCount()) return;
        Page* page = document()->page(pageIndex);
        if (!page) return;
        VectorLayer* layer = page->activeLayer();
        if (!layer) return;

        UndoAction undoAction;
        undoAction.type = UndoAction::AddStroke;
        undoAction.layerIndex = page->activeLayerIndex;

        QPointF pageOrigin = camera().pagePosition(pageIndex);
        QPointF pageCenter = docCenter - pageOrigin;
        offset = pageCenter - clipboardCenter;

        for (const VectorStroke& stroke : s_clipboard.strokes) {
            VectorStroke pastedStroke = stroke;
            for (StrokePoint& pt : pastedStroke.points)
                pt.pos += offset;
            pastedStroke.updateBoundingBox();
            pastedStroke.id = NewId::make();
            toHere(pastedStroke);
            layer->addStroke(pastedStroke);
            pasted.selectedStrokes.append(pastedStroke);

            UndoAction::StrokeSegment seg;
            seg.pageIndex = pageIndex;
            seg.stroke = pastedStroke;
            undoAction.segments.append(seg);
        }
        document()->markPageDirty(pageIndex);
        m_services.undoSink().push(undoAction);
        pasted.sourcePageIndex = pageIndex;
        pasted.sourceLayerIndex = page->activeLayerIndex;
    }

    if (select && pasted.isValid()) {
        m_lassoSelection = pasted;
        selectionIsMade();
    }
    m_services.requestRepaint();
    m_services.notify(ViewportEvent::DocumentModified);
}

namespace {

QVector<UndoAction::StrokeSegment> undoSegments(const QVector<StrokeTiles::StrokePiece>& pieces)
{
    QVector<UndoAction::StrokeSegment> segments;
    segments.reserve(pieces.size());
    for (const StrokeTiles::StrokePiece& piece : pieces) {
        UndoAction::StrokeSegment segment;
        segment.tileCoord = piece.tile;
        segment.stroke = piece.stroke;
        segments.append(segment);
    }
    return segments;
}

} // namespace

void LassoController::deleteSelection()
{
    if (!m_lassoSelection.isValid() || !document()) {
        return;
    }
    
    UndoAction undoAction;
    undoAction.type = UndoAction::RemoveMultiple;
    undoAction.layerIndex = m_lassoSelection.sourceLayerIndex;

    if (document()->isEdgeless()) {
        const auto removed = StrokeTiles::removePieces(
            document(), m_lassoSelection.sourceLayerIndex, m_lassoSelection.pieces);
        undoAction.segments = undoSegments(removed);
        StrokeTiles::freeEmptyTiles(document(), removed);
    } else {
        int srcPage = m_lassoSelection.sourcePageIndex;
        if (srcPage < 0 || srcPage >= document()->pageCount()) return;
        Page* page = document()->page(srcPage);
        if (!page) return;
        VectorLayer* layer = page->layer(m_lassoSelection.sourceLayerIndex);
        if (!layer) return;

        QVector<VectorStroke>& layerStrokes = layer->strokes();
        for (int i = static_cast<int>(layerStrokes.size()) - 1; i >= 0; --i) {
            for (const VectorStroke& selectedStroke : m_lassoSelection.selectedStrokes) {
                if (layerStrokes[i].id == selectedStroke.id) {
                    UndoAction::StrokeSegment seg;
                    seg.pageIndex = srcPage;
                    seg.stroke = layerStrokes[i];
                    undoAction.segments.append(seg);
                    layerStrokes.removeAt(i);
                    break;
                }
            }
        }
        std::reverse(undoAction.segments.begin(), undoAction.segments.end());  // as drawn
        layer->invalidateStrokeCache();
        if (!undoAction.segments.isEmpty())
            document()->markPageDirty(srcPage);
    }

    if (!undoAction.segments.isEmpty())
        m_services.undoSink().push(undoAction);
    
    clearSelection();
    m_services.requestRepaint();
    m_services.notify(ViewportEvent::DocumentModified);
}

void LassoController::recolorSelection(const QColor& seen)
{
    if (!m_lassoSelection.isValid() || !document() || !seen.isValid()) {
        return;
    }
    const QColor newColor = selectionLook().stored(seen);

    // Build the set of selected stroke IDs once for O(1) lookup per layer
    // stroke (the existing selection stores strokes by value, not just by id).
    const QSet<QString>& selectedIds = m_lassoSelection.getSelectedIds();

    UndoAction action;
    action.type = UndoAction::RecolorStrokes;
    action.layerIndex = m_lassoSelection.sourceLayerIndex;
    action.recolorNewColor = newColor;
    action.recolorNewMarker = seen;

    // Apply NEW color to one stroke, preserving its existing alpha so marker /
    // highlighter opacity is kept. Snapshots the old stroke into action.segments
    // first so undo() can restore the previous color.
    auto patchStroke = [&](VectorStroke& stroke,
                           int pageIndex,
                           Document::TileCoord coord) {
        UndoAction::StrokeSegment seg;
        seg.pageIndex = pageIndex;
        seg.tileCoord = coord;
        seg.stroke    = stroke;             // OLD color baked in here
        action.segments.append(seg);

        stroke.color = action.recolored(stroke.color, stroke.color, false);
    };

    // Walk one container's layer, patch every stroke whose id is selected,
    // and invalidate the layer cache if anything changed. Returns true iff
    // at least one stroke was patched, so the caller can mark just the
    // affected page/tile dirty.
    auto applyToLayer = [&](VectorLayer* layer,
                            int pageIndex,
                            Document::TileCoord coord) -> bool {
        if (!layer) return false;
        QVector<VectorStroke>& strokes = layer->strokes();
        bool modified = false;
        for (int i = 0; i < strokes.size(); ++i) {
            if (selectedIds.contains(strokes[i].id)) {
                patchStroke(strokes[i], pageIndex, coord);
                modified = true;
            }
        }
        if (modified) layer->invalidateStrokeCache();
        return modified;
    };

    if (document()->isEdgeless()) {
        QSet<Document::TileCoord> tiles;
        for (const StrokeTiles::StrokePiece& piece : std::as_const(m_lassoSelection.pieces)) {
            tiles.insert(piece.tile);
        }
        for (const auto& coord : std::as_const(tiles)) {
            Page* tile = document()->getTile(coord.first, coord.second);
            if (!tile || action.layerIndex >= tile->layerCount()) continue;
            if (applyToLayer(tile->layer(action.layerIndex), -1, coord))
                document()->markTileDirty(coord);
        }
    } else {
        int srcPage = m_lassoSelection.sourcePageIndex;
        if (srcPage < 0 || srcPage >= document()->pageCount()) return;
        Page* page = document()->page(srcPage);
        if (!page) return;
        if (applyToLayer(page->layer(action.layerIndex), srcPage, {0, 0}))
            document()->markPageDirty(srcPage);
    }

    if (action.segments.isEmpty()) {
        return;
    }

    // Also patch the selection's own cached stroke copies so subsequent
    // recolors / transforms see the up-to-date colors. This keeps the
    // selection stroke cache (rendered overlay) consistent with the layer.
    for (VectorStroke& s : m_lassoSelection.selectedStrokes) {
        s.color = action.recolored(s.color, s.color, false);
    }

    m_services.undoSink().push(action);
    m_services.notify(ViewportEvent::StrokesChanged);
    m_services.notify(ViewportEvent::DocumentModified);

    // Selection stays active so the user can re-recolor or transform.
    // Invalidate the selection overlay cache so the new color paints.
    m_selectionStrokeCache = QPixmap();
    m_selectionCacheDirty = true;
    m_services.requestRepaint();

    if (!document()->isEdgeless()) {
        QSet<int> pages;
        for (const auto& s : action.segments) {
            if (s.pageIndex >= 0) pages.insert(s.pageIndex);
        }
        for (int p : pages) m_services.notify(ViewportEvent::PageModified, p);
    }
}

void LassoController::patchSelectedStrokes(const std::function<bool(VectorStroke&)>& patch)
{
    if (!m_lassoSelection.isValid()) {
        return;
    }
    bool patched = false;
    for (VectorStroke& s : m_lassoSelection.selectedStrokes) {
        if (patch(s)) {
            patched = true;
        }
    }
    if (patched) {
        if (!m_reshaped.isEmpty()) {
            m_reshaped = m_lassoSelection.selectedStrokes;
            m_reshaped.first().id = NewId::make();
        }
        m_selectionStrokeCache = QPixmap();
        m_selectionCacheDirty = true;
    }
}

void LassoController::clearSelection()
{
    bool hadSelection = m_lassoSelection.isValid();
    
    m_lassoSelection.clear();
    m_movedStrokes = MovedStrokes();
    m_lassoPath.clear();
    m_isDrawingLasso = false;
    
    // P1: Reset cache state
    m_lassoPathCache.restartPath();
    
    // P3: Clear selection stroke cache
    m_selectionStrokeCache = QPixmap();
    m_selectionCacheDirty = true;
    
    // P5: Clear background snapshot
    m_selectionBackgroundSnapshot = QPixmap();
    
    // Action Bar: Notify that lasso selection was cleared
    if (hadSelection) {
        m_services.notify(ViewportEvent::LassoSelectionChanged);
    }
    
    m_services.requestRepaint();
}

// ============================================================================
// Selection
// ============================================================================

bool LassoController::selectAll()
{
    if (!document() || gestureInFlight()) {
        return false;
    }
    offPageTap(Qt::NoModifier);  // what was moved stays where it is now
    QRectF all;
    if (document()->isEdgeless()) {
        all = camera().visibleRect();
    } else {
        Page* page = document()->page(m_services.currentPage());
        const VectorLayer* layer = page ? page->activeLayer() : nullptr;
        if (!layer) {
            return false;
        }
        for (const VectorStroke& stroke : layer->strokes()) {
            all = all.united(stroke.boundingBox);
        }
        m_lassoSelection.sourcePageIndex = m_services.currentPage();
        all.adjust(-1, -1, 1, 1);
    }
    m_lassoPath = QPolygonF(all);
    finalizeLassoSelection();
    m_lastPath.clear();
    return hasSelection();
}

bool LassoController::selectLines(const QVector<InkOnCanvas::Line>& lines, int page)
{
    if (!document() || gestureInFlight()) {
        return false;
    }
    offPageTap(Qt::NoModifier);
    LassoSelection found;
    found.sourcePageIndex = document()->isEdgeless() ? -1 : page;
    if (document()->isEdgeless()) {
        found.sourceLayerIndex = m_services.edgelessActiveLayer();
        StrokeTiles::StrokeFollower follower(document(), found.sourceLayerIndex, StrokeTiles::StrokeFollower::Tiles::All);
        for (const InkOnCanvas::Line& line : lines) {
            const auto take = [&](const Document::TileCoord& tile, const QString& id) {
                if (!found.getSelectedIds().contains(id)) {
                    const StrokeTiles::WholeStroke whole = follower.whole(tile, id);
                    if (!whole.isEmpty()) {
                        found.selectedStrokes.append(whole.joined());
                        found.pieces += whole.all();
                        found.m_cachedIds.clear();
                    }
                }
            };
            for (const QString& id : line.line.strokes) {
                take(line.tile, id);
            }
            const Page* home = document()->getTile(line.tile.first, line.tile.second);
            for (const InkText::Tile& other : home ? home->inkText.with : QVector<InkText::Tile>()) {
                for (const QString& id : line.line.beside) {
                    take(other, id);
                }
            }
        }
    } else if (Page* in = document()->page(page); in && in->activeLayer()) {
        found.sourceLayerIndex = in->activeLayerIndex;
        QSet<QString> wanted;
        for (const InkOnCanvas::Line& line : lines) {
            wanted.unite(QSet<QString>(line.line.strokes.cbegin(), line.line.strokes.cend()));
        }
        for (const VectorStroke& stroke : std::as_const(*in->activeLayer()).strokes()) {
            if (wanted.contains(stroke.id)) {
                found.selectedStrokes.append(stroke);
            }
        }
    }
    if (!found.isValid()) {
        return false;
    }
    m_lassoSelection = found;
    selectionIsMade();
    m_services.requestRepaint();
    return true;
}

void LassoController::finalizeLassoSelection()
{
    // Where nothing was found, for whoever looks for something else there
    const auto foundNothing = [this] {
        m_lastPath = document()->isEdgeless() ? m_lassoPath
            : m_lassoPath.translated(camera().pagePosition(m_lassoSelection.sourcePageIndex));
    };
    // A tap selects the shape that is there
    const QRectF reach = m_lassoPath.boundingRect();
    const qreal pixel = 1.0 / camera().zoom();
    if (document() && !m_lassoPath.isEmpty() && qMax(reach.width(), reach.height()) < 5.0 * pixel) {
        const int page = m_lassoSelection.sourcePageIndex;
        m_lassoSelection.clear();
        m_lassoSelection.sourcePageIndex = page;
        if (selectShapeAt(m_lassoPath.first(), (m_forFingers ? 12.0 : 8.0) * pixel)) {
            m_lassoPath.clear();
            m_lassoPathCache.restartPath();
            selectionIsMade();
            m_services.requestRepaint();
            return;
        }
    }
    if (!document() || m_lassoPath.size() < 3) {
        // Need at least 3 points to form a valid selection polygon
        if (document() && !m_lassoPath.isEmpty()) {
            foundNothing();  // a tap
        }
        m_lassoPath.clear();
        // P1: Reset cache state
        m_lassoPathCache.restartPath();
        return;
    }
    
    // BUG FIX: Save sourcePageIndex BEFORE clearing selection
    // (it was set during press())
    int savedSourcePageIndex = m_lassoSelection.sourcePageIndex;
    
    // Clear any existing selection (but we saved the page index)
    m_lassoSelection.clear();
    
    // Restore the source page index for paged mode
    m_lassoSelection.sourcePageIndex = savedSourcePageIndex;
    
    if (document()->isEdgeless()) {
        // ========== EDGELESS MODE ==========
        // Check strokes across all visible tiles
        // Lasso path is in document coordinates
        // Tile strokes are in tile-local coordinates
        
        m_lassoSelection.sourceLayerIndex = m_services.edgelessActiveLayer();
        
        // Only tiles the lasso reaches can contribute, and within those, a stroke
        // whose bounds miss the lasso cannot intersect it. Both rejections come
        // before the per-point copy below, which used to be paid for every stroke
        // on the canvas no matter how small the lasso was.
        const QRectF lassoBounds = m_lassoPath.boundingRect();
        const QVector<Document::TileCoord> tiles = document()->tilesInRect(
            lassoBounds.adjusted(-StrokeTiles::kEdgelessStrokeMargin, -StrokeTiles::kEdgelessStrokeMargin,
                                 StrokeTiles::kEdgelessStrokeMargin, StrokeTiles::kEdgelessStrokeMargin));
        
        StrokeTiles::StrokeFollower follower(document(), m_lassoSelection.sourceLayerIndex,
                                             StrokeTiles::StrokeFollower::Tiles::All);
        for (const auto& coord : tiles) {
            Page* tile = document()->getTile(coord.first, coord.second);
            if (!tile || m_services.edgelessActiveLayer() >= tile->layerCount()) continue;
            
            VectorLayer* layer = tile->layer(m_services.edgelessActiveLayer());
            if (!layer || layer->isEmpty()) continue;
            
            // Calculate tile origin in document coordinates
            QPointF tileOrigin(coord.first * Document::EDGELESS_TILE_SIZE,
                               coord.second * Document::EDGELESS_TILE_SIZE);
            
            const auto& strokes = layer->strokes();
            for (int i = 0; i < strokes.size(); ++i) {
                const VectorStroke& stroke = strokes[i];
                
                if (!stroke.boundingBox.translated(tileOrigin).intersects(lassoBounds)) {
                    continue;
                }
                
                // Transform stroke to document coordinates for hit test
                // We create a temporary copy with document coords
                VectorStroke docStroke = stroke;
                for (auto& pt : docStroke.points) {
                    pt.pos += tileOrigin;
                }
                docStroke.updateBoundingBox();
                
                if (StrokeTiles::intersectsLasso(docStroke, m_lassoPath)) {
                    // All of it, also where it goes on in other tiles
                    const StrokeTiles::WholeStroke whole = follower.whole(coord, stroke.id);
                    if (!whole.isEmpty()) {
                        m_lassoSelection.selectedStrokes.append(whole.joined());
                        m_lassoSelection.pieces += whole.all();
                    }
                }
            }
        }
    } else {
        // ========== PAGED MODE ==========
        // Check strokes on the active layer of the current page
        // Lasso path is in page-local coordinates
        
        if (m_lassoSelection.sourcePageIndex < 0 || 
            m_lassoSelection.sourcePageIndex >= document()->pageCount()) {
            m_lassoPath.clear();
            return;
        }
        
        Page* page = document()->page(m_lassoSelection.sourcePageIndex);
        if (!page) {
            m_lassoPath.clear();
            return;
        }
        
        VectorLayer* layer = page->activeLayer();
        if (!layer) {
            m_lassoPath.clear();
            return;
        }
        
        m_lassoSelection.sourceLayerIndex = page->activeLayerIndex;
        
        // Bounds rejection first: StrokeTiles::intersectsLasso() tests every point of the
        // stroke against the polygon, and each of those tests walks the polygon.
        const QRectF lassoBounds = m_lassoPath.boundingRect();
        const auto& strokes = layer->strokes();
        for (int i = 0; i < strokes.size(); ++i) {
            const VectorStroke& stroke = strokes[i];
            
            if (!stroke.boundingBox.intersects(lassoBounds)) continue;
            
            if (StrokeTiles::intersectsLasso(stroke, m_lassoPath)) {
                m_lassoSelection.selectedStrokes.append(stroke);
            }
        }
    }
    
    if (m_lassoSelection.isValid()) {
        selectionIsMade();
    } else {
        foundNothing();
    }

    // Clear the lasso path now that selection is complete
    m_lassoPath.clear();
    
    // P1: Reset cache state (cache is no longer needed after selection)
    m_lassoPathCache.restartPath();
    
    m_services.requestRepaint();
}

bool LassoController::selectShapeAt(const QPointF& pos, qreal slack)
{
    if (document()->isEdgeless()) {
        m_lassoSelection.sourceLayerIndex = m_services.edgelessActiveLayer();
        const QVector<Document::TileCoord> tiles = document()->tilesInRect(QRectF(pos, pos).adjusted(-slack, -slack, slack, slack));
        StrokeTiles::StrokeFollower follower(document(), m_lassoSelection.sourceLayerIndex, StrokeTiles::StrokeFollower::Tiles::All);
        for (const auto& coord : tiles) {
            Page* tile = document()->getTile(coord.first, coord.second);
            const VectorLayer* layer = tile ? tile->layer(m_lassoSelection.sourceLayerIndex) : nullptr;
            const QPointF origin = QPointF(coord.first, coord.second) * Document::EDGELESS_TILE_SIZE;
            for (int i = layer ? int(layer->strokes().size()) - 1 : -1; i >= 0; --i) {
                const VectorStroke& stroke = layer->strokes()[i];
                if (!Shape::mayBe(stroke) || !stroke.containsPoint(pos - origin, slack)) {
                    continue;
                }
                const StrokeTiles::WholeStroke whole = follower.whole(coord, stroke.id);
                if (whole.isEmpty()) {
                    continue;
                }
                const VectorStroke joined = whole.joined();
                if (Shape::of(joined).isValid()) {
                    m_lassoSelection.selectedStrokes = {joined};
                    m_lassoSelection.pieces = whole.all();
                    return true;
                }
            }
        }
        return false;
    }
    const int index = m_lassoSelection.sourcePageIndex;
    Page* page = index >= 0 && index < document()->pageCount() ? document()->page(index) : nullptr;
    const VectorLayer* layer = page ? page->activeLayer() : nullptr;
    for (int i = layer ? int(layer->strokes().size()) - 1 : -1; i >= 0; --i) {
        const VectorStroke& stroke = layer->strokes()[i];
        if (Shape::mayBe(stroke) && stroke.containsPoint(pos, slack) && Shape::of(stroke).isValid()) {
            m_lassoSelection.sourceLayerIndex = page->activeLayerIndex;
            m_lassoSelection.selectedStrokes = {stroke};
            return true;
        }
    }
    return false;
}

void LassoController::reshape(const Shape& shape)
{
    VectorStroke& stroke = m_lassoSelection.selectedStrokes.first();
    const qreal pressure = stroke.points.isEmpty() ? 1.0 : stroke.points.first().pressure;
    shape.applyTo(stroke, pressure, document()->isEdgeless() ? 40.0 : 0.0);
    m_lassoSelection.shape = shape;
    m_lassoSelection.reshaped = true;
    m_lassoSelection.boundingBox = calculateSelectionBoundingBox();
    m_lassoSelection.transformOrigin = m_lassoSelection.boundingBox.center();
    m_reshaped = m_lassoSelection.selectedStrokes;
    m_reshaped.first().id = NewId::make();  // renderers keep what they made of an id
    m_movedStrokes = {};
    invalidateSelectionCache();
}

void LassoController::settleShape()
{
    if (m_lassoSelection.offset.isNull() && qFuzzyIsNull(m_lassoSelection.rotation)) {
        return;
    }
    const Shape shape = m_lassoSelection.shape.mapped(buildSelectionTransform());
    m_lassoSelection.rotation = 0.0;
    m_lassoSelection.scaleX = m_lassoSelection.scaleY = 1.0;
    m_lassoSelection.offset = {};
    reshape(shape);
}

bool LassoController::turnsByCorners() const
{
    const Shape::Kind kind = m_lassoSelection.shape.kind;
    return kind == Shape::Kind::Line || kind == Shape::Kind::Arrow;
}

qreal LassoController::selectedShapeWidth() const
{
    return m_lassoSelection.shape.isValid() ? m_lassoSelection.selectedStrokes.first().baseThickness : 0.0;
}

void LassoController::setSelectedShapeWidth(qreal width)
{
    if (!m_lassoSelection.shape.isValid() || width <= 0.0) {
        return;
    }
    settleShape();
    m_lassoSelection.selectedStrokes.first().baseThickness = width;
    reshape(m_lassoSelection.shape);
    m_services.requestRepaint();
    m_services.notify(ViewportEvent::LassoSelectionChanged);
}

void LassoController::selectionIsMade()
{
    m_reshaped.clear();
    m_lassoSelection.reshaped = false;
    m_lassoSelection.shape = m_lassoSelection.selectedStrokes.size() == 1 ? Shape::of(m_lassoSelection.selectedStrokes.first()) : Shape();
    m_lassoSelection.boundingBox = calculateSelectionBoundingBox();
    m_lassoSelection.transformOrigin = m_lassoSelection.boundingBox.center();
    invalidateSelectionCache();
    m_selectionBackgroundSnapshot = QPixmap();  // others are left out of it now
    m_services.notify(ViewportEvent::LassoSelectionChanged);
}

QRectF LassoController::calculateSelectionBoundingBox() const
{
    if (m_lassoSelection.selectedStrokes.isEmpty()) {
        return QRectF();
    }
    
    QRectF bounds = m_lassoSelection.selectedStrokes[0].boundingBox;
    for (int i = 1; i < m_lassoSelection.selectedStrokes.size(); ++i) {
        bounds = bounds.united(m_lassoSelection.selectedStrokes[i].boundingBox);
    }
    return bounds;
}

QTransform LassoController::buildSelectionTransform() const
{
    // Build transform: rotate/scale around origin, then apply offset
    // 
    // CR-2B-6: Qt transforms are composed in REVERSE order (last added = first applied)
    // To achieve: 1) rotate/scale around origin, 2) then apply offset
    // We must add offset FIRST (so it's applied LAST to points)
    //
    // Application order (to point P):
    //   1. translate(-origin)     -> P - origin
    //   2. scale                  -> scale * (P - origin)
    //   3. rotate                 -> rotate * scale * (P - origin)
    //   4. translate(+origin)     -> origin + rotate * scale * (P - origin)
    //   5. translate(offset)      -> offset + origin + rotate * scale * (P - origin)
    //
    // Qt composition order (reverse):
    QTransform t;
    QPointF origin = m_lassoSelection.transformOrigin;
    
    t.translate(m_lassoSelection.offset.x(), m_lassoSelection.offset.y());  // Applied 5th (last)
    t.translate(origin.x(), origin.y());                                      // Applied 4th
    t.rotate(m_lassoSelection.rotation);                                      // Applied 3rd
    t.scale(m_lassoSelection.scaleX, m_lassoSelection.scaleY);                // Applied 2nd
    t.translate(-origin.x(), -origin.y());                                    // Applied 1st
    
    return t;
}

// ============================================================================
// Handles and transform
// ============================================================================

QVector<QPointF> LassoController::getHandlePositions() const
{
    // Returns 9 positions: 8 scale handles + 1 rotation handle
    // Positions are in document/page coordinates (before transform)
    QRectF box = m_lassoSelection.boundingBox;
    
    QVector<QPointF> positions;
    positions.reserve(9);
    
    // Scale handles: TL, T, TR, L, R, BL, B, BR (8 handles)
    positions << box.topLeft();                                    // 0: TopLeft
    positions << QPointF(box.center().x(), box.top());             // 1: Top
    positions << box.topRight();                                   // 2: TopRight
    positions << QPointF(box.left(), box.center().y());            // 3: Left
    positions << QPointF(box.right(), box.center().y());           // 4: Right
    positions << box.bottomLeft();                                 // 5: BottomLeft
    positions << QPointF(box.center().x(), box.bottom());          // 6: Bottom
    positions << box.bottomRight();                                // 7: BottomRight
    
    // Rotation handle: above top center
    // Use a fixed offset in document coords (will scale with zoom)
    qreal rotateOffset = SelectionHandles::kRotateOffset / camera().zoom();
    positions << QPointF(box.center().x(), box.top() - rotateOffset);  // 8: Rotate
    
    return positions;
}

bool LassoController::fingerGrabs(QPointF viewportPos) const
{
    return hitTestSelectionHandles(viewportPos, true) != HandleHit::None;
}

void LassoController::abandon()
{
    if (m_isTransformingSelection && m_transformHandle == HandleHit::Corner) {
        m_lassoSelection = m_beforeDrag;
        m_reshaped.clear();
        invalidateSelectionCache();
        finalizeSelectionTransform();
    } else if (m_isTransformingSelection) {
        m_lassoSelection.rotation = m_transformStartRotation;
        m_lassoSelection.scaleX = m_transformStartScaleX;
        m_lassoSelection.scaleY = m_transformStartScaleY;
        m_lassoSelection.offset = m_transformStartOffset;
        finalizeSelectionTransform();
    } else if (m_isDrawingLasso) {
        clearSelection();
    }
}

LassoController::HandleHit LassoController::hitTestSelectionHandles(const QPointF& viewportPos, bool finger) const
{
    if (!m_lassoSelection.isValid()) {
        return HandleHit::None;
    }
    
    QTransform transform = buildSelectionTransform();
    QVector<QPointF> handlePositions = getHandlePositions();
    
    // Determine page origin for coordinate conversion
    QPointF pageOrigin;
    if (!document()->isEdgeless()) {
        pageOrigin = camera().pagePosition(m_lassoSelection.sourcePageIndex);
    }
    
    // Convert handle positions to viewport coordinates
    auto toViewport = [&](const QPointF& docPt) -> QPointF {
        QPointF transformed = transform.map(docPt);
        if (document()->isEdgeless()) {
            return camera().documentToViewport(transformed);
        } else {
            return camera().documentToViewport(transformed + pageOrigin);
        }
    };
    
    // Hit area, larger than what is drawn. Within a small selection a finger reaches less far,
    // or nothing would be left to move it by.
    qreal hitRadius = SelectionHandles::kHitSize / 2.0;
    if (finger) {
        const QPolygonF seen({toViewport(handlePositions[0]), toViewport(handlePositions[2]),
                              toViewport(handlePositions[7]), toViewport(handlePositions[5])});
        const qreal reach = SelectionHandles::kFingerSize / 2.0;
        const qreal least = qMin(QLineF(seen[0], seen[1]).length(), QLineF(seen[1], seen[2]).length());
        hitRadius = seen.containsPoint(viewportPos, Qt::OddEvenFill) ? qMin(reach, qMax(hitRadius, least / 4.0)) : reach;
    }
    
    if (m_lassoSelection.shape.isValid()) {
        if (!turnsByCorners() && QLineF(viewportPos, toViewport(handlePositions[8])).length() <= hitRadius) {
            return HandleHit::Rotate;
        }
        qreal least = hitRadius;
        int corner = -1;
        for (int i = 0; i < m_lassoSelection.shape.corners.size(); ++i) {
            if (const qreal d = QLineF(viewportPos, toViewport(m_lassoSelection.shape.corners[i])).length(); d <= least) {
                least = d;
                corner = i;
            }
        }
        if (corner >= 0) {
            m_corner = corner;
            return HandleHit::Corner;
        }
        if (turnsByCorners()) {
            // Its box is mostly empty
            const QLineF line(toViewport(m_lassoSelection.shape.corners[0]), toViewport(m_lassoSelection.shape.corners[1]));
            const QPointF way = line.p2() - line.p1();
            const qreal square = QPointF::dotProduct(way, way);
            const qreal t = square > 0.0 ? qBound(0.0, QPointF::dotProduct(viewportPos - line.p1(), way) / square, 1.0) : 0.0;
            return QLineF(viewportPos, line.pointAt(t)).length() <= (finger ? SelectionHandles::kFingerSize / 2.0 : 12.0) ? HandleHit::Inside : HandleHit::None;
        }
    }
    
    // Map handle indices to HandleHit enum
    // Order matches getHandlePositions(): TL(0), T(1), TR(2), L(3), R(4), BL(5), B(6), BR(7), Rotate(8)
    static const HandleHit handleTypes[] = {
        HandleHit::TopLeft, HandleHit::Top, HandleHit::TopRight,
        HandleHit::Left, HandleHit::Right,
        HandleHit::BottomLeft, HandleHit::Bottom, HandleHit::BottomRight,
        HandleHit::Rotate
    };
    
    // Test rotation handle first (highest priority, on top visually)
    {
        QPointF vpPos = toViewport(handlePositions[8]);
        qreal dx = viewportPos.x() - vpPos.x();
        qreal dy = viewportPos.y() - vpPos.y();
        if (dx * dx + dy * dy <= hitRadius * hitRadius) {
            return HandleHit::Rotate;
        }
    }
    
    // Test scale handles in reverse order (corners have priority over edges)
    // Test corners: TL, TR, BL, BR (indices 0, 2, 5, 7)
    const bool box = !m_lassoSelection.shape.isValid();
    int cornerIndices[] = {0, 2, 5, 7};
    for (int idx : cornerIndices) {
        if (!box) break;
        QPointF vpPos = toViewport(handlePositions[idx]);
        qreal dx = viewportPos.x() - vpPos.x();
        qreal dy = viewportPos.y() - vpPos.y();
        if (dx * dx + dy * dy <= hitRadius * hitRadius) {
            return handleTypes[idx];
        }
    }
    
    // Test edge handles: T, L, R, B (indices 1, 3, 4, 6)
    int edgeIndices[] = {1, 3, 4, 6};
    for (int idx : edgeIndices) {
        if (!box) break;
        QPointF vpPos = toViewport(handlePositions[idx]);
        qreal dx = viewportPos.x() - vpPos.x();
        qreal dy = viewportPos.y() - vpPos.y();
        if (dx * dx + dy * dy <= hitRadius * hitRadius) {
            return handleTypes[idx];
        }
    }
    
    // Test if inside bounding box (for move)
    // Transform the bounding box corners and check if point is inside
    const QRectF bounds = m_lassoSelection.boundingBox;
    QPolygonF corners;
    corners << bounds.topLeft() << bounds.topRight() 
            << bounds.bottomRight() << bounds.bottomLeft();
    corners = transform.map(corners);
    
    // Convert to viewport
    QPolygonF vpCorners;
    for (const QPointF& pt : corners) {
        if (document()->isEdgeless()) {
            vpCorners << camera().documentToViewport(pt);
        } else {
            vpCorners << camera().documentToViewport(pt + pageOrigin);
        }
    }
    
    if (vpCorners.containsPoint(viewportPos, Qt::OddEvenFill)) {
        return HandleHit::Inside;
    }
    
    return HandleHit::None;
}

void LassoController::startSelectionTransform(HandleHit handle, const QPointF& viewportPos)
{
    if (!m_lassoSelection.isValid() || handle == HandleHit::None) {
        return;
    }
    
    m_isTransformingSelection = true;
    m_transformHandle = handle;
    m_transformStartPos = viewportPos;
    m_beforeDrag = m_lassoSelection;
    
    // P5: Capture background snapshot for fast transform rendering
    // Only capture if we don't already have a valid snapshot
    // (consecutive transforms reuse the existing snapshot)
    if (m_selectionBackgroundSnapshot.isNull() || m_snapshotPan != camera().pan()
        || !qFuzzyCompare(m_snapshotZoom, camera().zoom())) {
        captureSelectionBackground();
    }
    
    // Store document position for coordinate-independent calculations
    if (document()->isEdgeless()) {
        m_transformStartDocPos = camera().viewportToDocument(viewportPos);
    } else {
        QPointF pageOrigin = camera().pagePosition(m_lassoSelection.sourcePageIndex);
        m_transformStartDocPos = camera().viewportToDocument(viewportPos) - pageOrigin;
    }
    
    if (handle == HandleHit::Corner) {
        m_beforeDragBy = buildSelectionTransform();
        settleShape();
    }
    
    // CR-2B-8 + CR-2B-9: Before starting a new transform, "bake in" only the OFFSET.
    // 
    // We must NOT bake in rotation or scale because:
    // - Rotation: Baking creates an axis-aligned bounding box, losing the tilt.
    //   Subsequent operations would use X/Y axes instead of the rotated axes.
    // - Scale: Similar issue - we'd lose the local coordinate orientation.
    //
    // ONLY offset is safe to bake in because it's pure translation.
    // Rotation and scale remain as cumulative values.
    if (!m_lassoSelection.offset.isNull()) {
        // Translate bounding box and origin by the offset
        m_lassoSelection.boundingBox.translate(m_lassoSelection.offset);
        m_lassoSelection.transformOrigin += m_lassoSelection.offset;
        
        // Translate stored strokes to match
        const bool asGeometry = m_services.overlaysAsGeometry();
        MovedStrokes& moved = m_movedStrokes;
        if (!asGeometry || moved.after.constData() != m_lassoSelection.selectedStrokes.constData()) {
            moved = {asGeometry ? m_lassoSelection.selectedStrokes : QVector<VectorStroke>(), {}, {}};
        }
        moved.after.clear();  // or the next line would copy them
        for (VectorStroke& stroke : m_lassoSelection.selectedStrokes) {
            for (StrokePoint& pt : stroke.points) {
                pt.pos += m_lassoSelection.offset;
            }
            stroke.updateBoundingBox();
        }
        
        if (asGeometry) {
            moved.after = m_lassoSelection.selectedStrokes;
            moved.by += m_lassoSelection.offset;
        }

        if (m_lassoSelection.shape.isValid()) {
            m_lassoSelection.shape = m_lassoSelection.shape.mapped(QTransform::fromTranslate(m_lassoSelection.offset.x(), m_lassoSelection.offset.y()));
            m_reshaped.clear();
        }
        m_lassoSelection.reshaped = true;  // the offset is gone from here, but the layer doesn't have it yet

        // Reset offset only (rotation and scale remain)
        m_lassoSelection.offset = QPointF(0, 0);
        
        // P3: Strokes changed, invalidate cache so it rebuilds with new positions
        invalidateSelectionCache();
    }
    
    // Store current transform state so we can compute deltas
    m_transformStartBounds = m_lassoSelection.boundingBox;
    m_transformStartRotation = m_lassoSelection.rotation;
    m_transformStartScaleX = m_lassoSelection.scaleX;
    m_transformStartScaleY = m_lassoSelection.scaleY;
    m_transformStartOffset = m_lassoSelection.offset;
}

void LassoController::updateSelectionTransform(const QPointF& viewportPos)
{
    if (!m_isTransformingSelection || !m_lassoSelection.isValid()) {
        return;
    }
    
    // Get current document position
    QPointF currentDocPos;
    if (document()->isEdgeless()) {
        currentDocPos = camera().viewportToDocument(viewportPos);
    } else {
        QPointF pageOrigin = camera().pagePosition(m_lassoSelection.sourcePageIndex);
        currentDocPos = camera().viewportToDocument(viewportPos) - pageOrigin;
    }
    
    switch (m_transformHandle) {
        case HandleHit::Inside: {
            // Move: offset by delta in document coordinates
            QPointF delta = currentDocPos - m_transformStartDocPos;
            m_lassoSelection.offset = m_transformStartOffset + delta;
            break;
        }
        
        case HandleHit::Rotate: {
            // Rotate around transform origin
            // Calculate angle from origin to start and current positions
            QPointF origin = m_lassoSelection.transformOrigin;
            
            // Use viewport coordinates for angle calculation (more intuitive for user)
            QPointF originVp;
            if (document()->isEdgeless()) {
                originVp = camera().documentToViewport(origin);
            } else {
                QPointF pageOrigin = camera().pagePosition(m_lassoSelection.sourcePageIndex);
                originVp = camera().documentToViewport(origin + pageOrigin);
            }
            
            qreal startAngle = std::atan2(m_transformStartPos.y() - originVp.y(),
                                          m_transformStartPos.x() - originVp.x());
            qreal currentAngle = std::atan2(viewportPos.y() - originVp.y(),
                                            viewportPos.x() - originVp.x());
            
            qreal deltaAngle = (currentAngle - startAngle) * 180.0 / M_PI;
            m_lassoSelection.rotation = m_transformStartRotation + deltaAngle;
            break;
        }
        
        case HandleHit::TopLeft:
        case HandleHit::Top:
        case HandleHit::TopRight:
        case HandleHit::Left:
        case HandleHit::Right:
        case HandleHit::BottomLeft:
        case HandleHit::Bottom:
        case HandleHit::BottomRight:
            // Scale handles
            updateScaleFromHandle(m_transformHandle, viewportPos);
            break;
            
        case HandleHit::Corner: {
            const Shape& was = m_beforeDrag.shape;
            const QPointF by = currentDocPos - m_transformStartDocPos;
            const Shape start = m_beforeDrag.offset.isNull() && qFuzzyIsNull(m_beforeDrag.rotation) ? was : was.mapped(m_beforeDragBy);
            if (m_corner >= 0 && m_corner < start.corners.size()) {
                reshape(start.withCorner(m_corner, start.corners[m_corner] + by, m_regular));
            }
            m_services.requestRepaint();
            return;
        }
            
        case HandleHit::None:
            break;
    }
    
    // P2: Dirty region update - only repaint selection area + handles
    // Calculate visual bounds in viewport coordinates
    QRectF visualBoundsVp = getSelectionVisualBounds();
    if (!visualBoundsVp.isEmpty()) {
        // Expand for handles and rotation handle offset
        visualBoundsVp.adjust(
            -SelectionHandles::kHitSize, 
            -SelectionHandles::kRotateOffset - SelectionHandles::kHitSize,  // Rotation handle above
            SelectionHandles::kHitSize, 
            SelectionHandles::kHitSize
        );
        m_services.requestRepaint(visualBoundsVp.toRect());
    } else {
        m_services.requestRepaint();  // Fallback to full update
    }
}

QRectF LassoController::getSelectionVisualBounds() const
{
    // Calculate the visual bounding box of the selection in viewport coordinates
    if (!m_lassoSelection.isValid()) {
        return QRectF();
    }
    
    QRectF box = m_lassoSelection.boundingBox;
    QTransform transform = buildSelectionTransform();
    
    // Transform the four corners
    QPolygonF corners;
    corners << box.topLeft() << box.topRight() 
            << box.bottomRight() << box.bottomLeft();
    corners = transform.map(corners);
    
    // Convert to viewport coordinates and get bounding rect
    QPolygonF vpCorners;
    if (document() && document()->isEdgeless()) {
        for (const QPointF& pt : corners) {
            vpCorners << camera().documentToViewport(pt);
        }
    } else {
        QPointF pageOrigin = camera().pagePosition(m_lassoSelection.sourcePageIndex);
        for (const QPointF& pt : corners) {
            vpCorners << camera().documentToViewport(pt + pageOrigin);
        }
    }
    
    return vpCorners.boundingRect();
}

void LassoController::updateScaleFromHandle(HandleHit handle, const QPointF& viewportPos)
{
    // Get current document position
    QPointF currentDocPos;
    if (document()->isEdgeless()) {
        currentDocPos = camera().viewportToDocument(viewportPos);
    } else {
        QPointF pageOrigin = camera().pagePosition(m_lassoSelection.sourcePageIndex);
        currentDocPos = camera().viewportToDocument(viewportPos) - pageOrigin;
    }
    
    QPointF origin = m_lassoSelection.transformOrigin;
    QRectF startBounds = m_transformStartBounds;
    
    // Calculate original distances from center to edges
    qreal origLeft = startBounds.left() - origin.x();
    qreal origRight = startBounds.right() - origin.x();
    qreal origTop = startBounds.top() - origin.y();
    qreal origBottom = startBounds.bottom() - origin.y();
    
    // Calculate new distance from origin to current position
    qreal dx = currentDocPos.x() - origin.x();
    qreal dy = currentDocPos.y() - origin.y();
    
    // Apply rotation to get the position relative to the unrotated bounds
    qreal rotRad = m_transformStartRotation * M_PI / 180.0;
    qreal cosR = std::cos(-rotRad);
    qreal sinR = std::sin(-rotRad);
    qreal localX = dx * cosR - dy * sinR;
    qreal localY = dx * sinR + dy * cosR;
    
    // Calculate scale factors based on which handle is being dragged
    qreal newScaleX = m_transformStartScaleX;
    qreal newScaleY = m_transformStartScaleY;
    
    switch (handle) {
        case HandleHit::TopLeft:
            if (std::abs(origLeft) > 0.001) newScaleX = localX / origLeft;
            if (std::abs(origTop) > 0.001) newScaleY = localY / origTop;
            break;
            
        case HandleHit::Top:
            if (std::abs(origTop) > 0.001) newScaleY = localY / origTop;
            break;
            
        case HandleHit::TopRight:
            if (std::abs(origRight) > 0.001) newScaleX = localX / origRight;
            if (std::abs(origTop) > 0.001) newScaleY = localY / origTop;
            break;
            
        case HandleHit::Left:
            if (std::abs(origLeft) > 0.001) newScaleX = localX / origLeft;
            break;
            
        case HandleHit::Right:
            if (std::abs(origRight) > 0.001) newScaleX = localX / origRight;
            break;
            
        case HandleHit::BottomLeft:
            if (std::abs(origLeft) > 0.001) newScaleX = localX / origLeft;
            if (std::abs(origBottom) > 0.001) newScaleY = localY / origBottom;
            break;
            
        case HandleHit::Bottom:
            if (std::abs(origBottom) > 0.001) newScaleY = localY / origBottom;
            break;
            
        case HandleHit::BottomRight:
            if (std::abs(origRight) > 0.001) newScaleX = localX / origRight;
            if (std::abs(origBottom) > 0.001) newScaleY = localY / origBottom;
            break;
            
        default:
            break;
    }
    
    // Clamp scale to reasonable values (prevent inversion and extreme scaling)
    // Use 0.1 minimum to allow shrinking but prevent disappearance
    newScaleX = qBound(0.1, newScaleX, 10.0);
    newScaleY = qBound(0.1, newScaleY, 10.0);
    
    m_lassoSelection.scaleX = newScaleX;
    m_lassoSelection.scaleY = newScaleY;
}

void LassoController::finalizeSelectionTransform()
{
    m_isTransformingSelection = false;
    m_transformHandle = HandleHit::None;
    // Transform is applied visually; actual stroke modification happens on:
    // - Click elsewhere (apply and clear)
    // - Paste (apply to new location)
    // - Delete (remove originals)
    m_services.requestRepaint();
}

void LassoController::transformStrokePoints(VectorStroke& stroke, const QTransform& transform)
{
    for (StrokePoint& pt : stroke.points) {
        pt.pos = transform.map(pt.pos);
    }
    stroke.updateBoundingBox();
}

void LassoController::applySelectionTransform(int toLayer)
{
    if (!m_lassoSelection.isValid() || !document()) {
        return;
    }
    
    const int fromLayer = m_lassoSelection.sourceLayerIndex;
    if (toLayer < 0) {
        toLayer = fromLayer;
    }
    QTransform transform = buildSelectionTransform();
    // Words that stay behind are no longer in one line with these, or only a part of a word
    Says::NewWords words;
    
    UndoAction undoAction;
    undoAction.type = UndoAction::TransformSelection;
    undoAction.layerIndex = fromLayer;

    if (document()->isEdgeless()) {
        // ========== EDGELESS MODE ==========
        const auto removed = StrokeTiles::removePieces(
            document(), m_lassoSelection.sourceLayerIndex, m_lassoSelection.pieces);
        undoAction.removedSegments = undoSegments(removed);

        for (const VectorStroke& stroke : m_lassoSelection.selectedStrokes) {
            VectorStroke transformedStroke = stroke;
            transformStrokePoints(transformedStroke, transform);
            words.rename(transformedStroke);
            auto addedSegments = StrokeTiles::addToEdgelessTiles(document(), transformedStroke, toLayer);
            for (const auto& s : addedSegments) {
                UndoAction::StrokeSegment seg;
                seg.tileCoord = s.first;
                seg.stroke = s.second;
                seg.layerIndex = toLayer;
                undoAction.addedSegments.append(seg);
            }
        }
        StrokeTiles::freeEmptyTiles(document(), removed);
    } else {
        // ========== PAGED MODE (with cross-page relocation) ==========
        int srcPage = m_lassoSelection.sourcePageIndex;
        if (srcPage < 0 || srcPage >= document()->pageCount()) return;

        Page* page = document()->page(srcPage);
        if (!page) return;
        VectorLayer* layer = page->layer(m_lassoSelection.sourceLayerIndex);
        if (!layer) return;

        // Remove original strokes from source page
        QVector<VectorStroke>& layerStrokes = layer->strokes();
        for (int i = static_cast<int>(layerStrokes.size()) - 1; i >= 0; --i) {
            for (const VectorStroke& selectedStroke : m_lassoSelection.selectedStrokes) {
                if (layerStrokes[i].id == selectedStroke.id) {
                    UndoAction::StrokeSegment seg;
                    seg.pageIndex = srcPage;
                    seg.stroke = layerStrokes[i];
                    undoAction.removedSegments.append(seg);
                    layerStrokes.removeAt(i);
                    break;
                }
            }
        }
        std::reverse(undoAction.removedSegments.begin(), undoAction.removedSegments.end());
        layer->invalidateStrokeCache();

        // Add transformed strokes -- each may land on a different page
        QPointF srcOrigin = camera().pagePosition(srcPage);
        for (const VectorStroke& stroke : m_lassoSelection.selectedStrokes) {
            VectorStroke transformedStroke = stroke;
            transformStrokePoints(transformedStroke, transform);
            words.rename(transformedStroke);
            transformedStroke.id = NewId::make();
            transformedStroke.updateBoundingBox();

            // Determine destination page by stroke centre in document coords
            QPointF docCenter = srcOrigin + transformedStroke.boundingBox.center();
            int destPage = camera().pageAtPoint(docCenter);
            if (destPage < 0) {
                // Landed in a page gap: snap to the page whose vertical centre
                // is nearest (binary search, not a walk over every page).
                destPage = camera().pageWithNearestCenter(docCenter);
                if (destPage < 0) destPage = srcPage;
            }

            // If destination differs, translate stroke points to destination-local coords
            if (destPage != srcPage) {
                QPointF dstOrigin = camera().pagePosition(destPage);
                QPointF offset = srcOrigin - dstOrigin;
                for (auto& pt : transformedStroke.points)
                    pt.pos += offset;
                transformedStroke.updateBoundingBox();
            }

            Page* dstPageObj = document()->page(destPage);
            if (!dstPageObj) continue;
            while (dstPageObj->layerCount() <= toLayer)
                dstPageObj->addLayer(QString("Layer %1").arg(dstPageObj->layerCount() + 1));
            VectorLayer* dstLayer = dstPageObj->layer(toLayer);
            if (!dstLayer) continue;
            dstLayer->addStroke(transformedStroke);
            dstLayer->invalidateStrokeCache();
            document()->markPageDirty(destPage);

            UndoAction::StrokeSegment seg;
            seg.pageIndex = destPage;
            seg.stroke = transformedStroke;
            seg.layerIndex = toLayer;
            undoAction.addedSegments.append(seg);
        }

        document()->markPageDirty(srcPage);
    }

    if (!undoAction.removedSegments.isEmpty() || !undoAction.addedSegments.isEmpty()) {
        m_services.undoSink().push(undoAction);
        m_services.notify(ViewportEvent::StrokesChanged);
    }
    
    clearSelection();
    m_services.notify(ViewportEvent::DocumentModified);

    if (!document()->isEdgeless()) {
        QSet<int> pages;
        for (const auto& s : undoAction.removedSegments) if (s.pageIndex >= 0) pages.insert(s.pageIndex);
        for (const auto& s : undoAction.addedSegments) if (s.pageIndex >= 0) pages.insert(s.pageIndex);
        for (int p : pages) m_services.notify(ViewportEvent::PageModified, p);
    }
}

void LassoController::moveSelectionToLayer(int layer)
{
    if (!m_lassoSelection.isValid() || !document() || layer == m_lassoSelection.sourceLayerIndex) {
        return;
    }
    const Page* page = document()->isEdgeless() ? nullptr : document()->page(m_lassoSelection.sourcePageIndex);
    const int count = document()->isEdgeless() ? document()->edgelessLayerCount() : page ? page->layerCount() : 0;
    if (layer >= 0 && layer < count) {
        applySelectionTransform(layer);
        m_services.requestRepaint();
    }
}

void LassoController::cancelSelectionTransform()
{
    // Simply clear the selection without applying the transform
    // The original strokes remain untouched
    clearSelection();
}

// ============================================================================
// Caches (P3 selection strokes, P5 background snapshot)
// ============================================================================

PaperLook LassoController::selectionLook() const
{
    return document()->isEdgeless() ? m_services.look() : m_services.lookOf(m_lassoSelection.sourcePageIndex, {});
}

void LassoController::invalidateSelectionCache()
{
    m_selectionCacheDirty = true;
}

void LassoController::rebuildSelectionCache()
{
    if (!m_lassoSelection.isValid()) {
        m_selectionStrokeCache = QPixmap();
        m_selectionCacheDirty = true;
        return;
    }

    // Padding for stroke thickness: strokes may reach past the bounding box
    constexpr qreal STROKE_PADDING = 20.0;
    QRectF bounds = m_lassoSelection.boundingBox;
    bounds.adjust(-STROKE_PADDING, -STROKE_PADDING, STROKE_PADDING, STROKE_PADDING);

    m_selectionStrokeCache = OverlayCaches::renderSelectionStrokes(
        m_lassoSelection.selectedStrokes, bounds, camera().zoom(), m_services.viewportDpr(), selectionLook().turned);
    if (m_selectionStrokeCache.isNull()) {
        // Too large to cache: the overlay draws the strokes directly
        m_selectionCacheDirty = true;
        return;
    }

    m_selectionCacheBounds = bounds;
    m_selectionCacheZoom = camera().zoom();
    m_selectionCacheTurned = selectionLook().turned;
    m_selectionCacheDirty = false;
}

void LassoController::captureSelectionBackground()
{
    // P5: Capture viewport without selection for fast transform rendering
    // Uses same pattern as zoom/pan gesture caching
    
    // Temporarily disable selection rendering
    m_skipSelectionRendering = true;
    
    // Capture the viewport (this triggers a paint without selection)
    m_selectionBackgroundSnapshot = m_services.grabViewport();
    m_backgroundSnapshotDpr = m_selectionBackgroundSnapshot.devicePixelRatio();
    m_snapshotPan = camera().pan();
    m_snapshotZoom = camera().zoom();
    
    // Re-enable selection rendering
    m_skipSelectionRendering = false;
}

void LassoController::releaseCaches()
{
    // Viewport-sized pixmaps: free them in a known order
    m_selectionBackgroundSnapshot = QPixmap();
    m_selectionStrokeCache = QPixmap();
    m_lassoPathCache.release();
}

// ============================================================================
// Frame
// ============================================================================

void LassoController::contributeOverlays(OverlayList& out, OverlaySlot slot)
{
    switch (slot) {
    case OverlaySlot::BelowSelection:
        // Lasso path while drawing (Task 2.10, P1: incremental, O(1) per frame)
        if (m_isDrawingLasso && m_lassoPath.size() > 1) {
            addLassoPathOverlay(out);
        }
        break;
    case OverlaySlot::Selection:
        // Lasso selection: selected strokes and box (Task 2.10.3). Left out
        // while its background snapshot is captured (P5).
        if (m_lassoSelection.isValid() && !m_skipSelectionRendering) {
            addLassoSelectionOverlays(out);
        }
        break;
    case OverlaySlot::Cursor:
        break;
    }
}

bool LassoController::contributeSnapshotFrame(SnapshotFrame& snapshot, OverlayList& overlays)
{
    // Background without the selection, plus the transformed selection cache.
    if (!m_isTransformingSelection || m_selectionBackgroundSnapshot.isNull()
        || !m_lassoSelection.isValid() || m_skipSelectionRendering) {
        return false;
    }
    const qreal dpr = m_backgroundSnapshotDpr;
    snapshot.pixmap = &m_selectionBackgroundSnapshot;
    snapshot.target = QRectF(QPointF(0, 0),
                             QSizeF(m_selectionBackgroundSnapshot.width() / dpr,
                                    m_selectionBackgroundSnapshot.height() / dpr));
    addLassoSelectionOverlays(overlays);
    return true;
}

void LassoController::addLassoPathOverlay(OverlayList& out)
{
    const bool isEdgeless = document() && document()->isEdgeless();
    QPointF pageOrigin;
    if (!isEdgeless) {
        const int srcPage = m_lassoSelection.sourcePageIndex;
        if (srcPage >= 0)
            pageOrigin = camera().pagePosition(srcPage);
    }
    if (m_services.overlaysAsGeometry()) {
        out << Overlay::path(&m_lassoPath, camera().toViewport(pageOrigin),
                             LassoPathCache::pen());
        return;
    }

    // Zoom or pan changed: the cached segments are in stale viewport pixels
    if (m_lassoPathCache.needsReset(camera().zoom(), camera().pan())) {
        resetLassoPathCache();
    }
    m_lassoPathCache.update(m_lassoPath, [&](const QPointF& pt) {
        return isEdgeless ? camera().documentToViewport(pt) : camera().documentToViewport(pt + pageOrigin);
    });
    out << Overlay::pixmapAt(&m_lassoPathCache.pixmap(), QPointF(0, 0), true, false);
}

void LassoController::addLassoSelectionOverlays(OverlayList& out)
{
    if (!m_lassoSelection.isValid()) {
        return;
    }

    // P3: rebuild the cache when dirty or the zoom changed
    const bool asGeometry = m_services.overlaysAsGeometry();
    if (!asGeometry
        && (m_selectionCacheDirty || !qFuzzyCompare(m_selectionCacheZoom, camera().zoom())
            || m_selectionCacheTurned != selectionLook().turned)) {
        rebuildSelectionCache();
    }

    const bool edgeless = document()->isEdgeless();
    const QTransform selectionTransform = buildSelectionTransform();
    const QPointF pageOrigin = edgeless ? QPointF()
                                        : camera().pagePosition(m_lassoSelection.sourcePageIndex);
    auto docToViewport = [&](const QPointF& pt) {
        return edgeless ? camera().documentToViewport(pt) : camera().documentToViewport(pt + pageOrigin);
    };

    if (!asGeometry && !m_selectionStrokeCache.isNull()) {
        // P3: the cache was drawn at identity with its bounds as origin; map
        // it through the selection transform (rotate/scale around the
        // selection centre, then offset) into the viewport.
        const QRectF cacheBounds = m_selectionCacheBounds;
        QPolygonF corners;
        corners << cacheBounds.topLeft() << cacheBounds.topRight()
                << cacheBounds.bottomRight() << cacheBounds.bottomLeft();
        const QPolygonF transformedCorners = selectionTransform.map(corners);

        QPolygonF vpCorners;
        for (const QPointF& pt : transformedCorners) {
            vpCorners << docToViewport(pt);
        }

        const qreal zoom = camera().zoom();
        QPolygonF sourceRect;
        sourceRect << QPointF(0, 0)
                   << QPointF(cacheBounds.width() * zoom, 0)
                   << QPointF(cacheBounds.width() * zoom, cacheBounds.height() * zoom)
                   << QPointF(0, cacheBounds.height() * zoom);

        QTransform blitTransform;
        if (QTransform::quadToQuad(sourceRect, vpCorners, blitTransform)) {
            // P4: alpha is baked into the cache per stroke
            OverlayItem blit = Overlay::pixmapAt(&m_selectionStrokeCache, QPointF(0, 0), true, false);
            blit.transform = blitTransform;
            out << blit;
        } else {
            // Simple positioning (no rotation/scale - shouldn't normally happen)
            out << Overlay::pixmapAt(&m_selectionStrokeCache,
                                     docToViewport(selectionTransform.map(cacheBounds.topLeft())),
                                     true, false);
        }
    } else {
        // For the GPU, or a very large selection: the strokes themselves
        OverlayItem strokes;
        strokes.kind = OverlayItem::Kind::Strokes;
        strokes.strokes = m_reshaped.isEmpty() ? m_lassoSelection.selectedStrokes : m_reshaped;
        strokes.turned = selectionLook().turned;
        strokes.strokesTransform = selectionTransform;
        if (const MovedStrokes& moved = m_movedStrokes; !moved.before.isEmpty()
            && moved.after.constData() == strokes.strokes.constData()) {
            strokes.strokes = moved.before;
            strokes.strokesTransform =
                QTransform::fromTranslate(moved.by.x(), moved.by.y()) * selectionTransform;
        }
        strokes.transform = camera().toViewport(pageOrigin);
        out << strokes;
    }

    // ----- A shape: its corners, and one to turn it by -----
    const Shape& shape = m_lassoSelection.shape;
    if (shape.isValid()) {
        const auto toViewport = [&](const QPointF& docPt) { return docToViewport(selectionTransform.map(docPt)); };
        const qreal radius = (m_forFingers ? SelectionHandles::kFingerVisualSize : SelectionHandles::kVisualSize) / 2.0 + 0.5;
        if (!turnsByCorners()) {
            const QVector<QPointF> handles = getHandlePositions();
            const QPointF turn = toViewport(handles[8]);
            out << Overlay::line(QLineF(toViewport(handles[1]), turn), QPen(Qt::black, 1));
            out << Overlay::ellipse(turn, radius, radius, QPen(Qt::black, 1), Qt::white);
            out << Overlay::line(QLineF(turn.x() - radius * 0.4, turn.y(), turn.x(), turn.y()), QPen(Qt::black, 1));
            out << Overlay::line(QLineF(turn.x(), turn.y(), turn.x() + radius * 0.4, turn.y() - radius * 0.3), QPen(Qt::black, 1));
        }
        for (const QPointF& corner : shape.corners) {
            out << Overlay::ellipse(toViewport(corner), radius, radius, QPen(Qt::black, 1), Qt::white);
        }
        return;
    }

    // ----- Bounding box: dashed, white under black for any background -----
    {
        const QRectF box = m_lassoSelection.boundingBox;
        QPolygonF corners;
        corners << box.topLeft() << box.topRight() << box.bottomRight() << box.bottomLeft();
        corners = selectionTransform.map(corners);
        QPolygonF vpCorners;
        for (const QPointF& pt : corners) {
            vpCorners << docToViewport(pt);
        }

        // Static dash pattern (marching ants would animate the offset)
        QPen blackPen(Qt::black, 1, Qt::DashLine);
        blackPen.setDashOffset(0);
        QPen whitePen(Qt::white, 1, Qt::DashLine);
        whitePen.setDashOffset(4);  // Offset for contrast
        out << Overlay::polygon(vpCorners, whitePen, Qt::NoBrush);
        out << Overlay::polygon(vpCorners, blackPen, Qt::NoBrush);
    }

    // ----- Transform handles: 8 scale squares, the rotation circle -----
    {
        const QVector<QPointF> handlePositions = getHandlePositions();
        auto toViewport = [&](const QPointF& docPt) {
            return docToViewport(selectionTransform.map(docPt));
        };

        const QPen handlePen(Qt::black, 1);
        const qreal visualSize = m_forFingers ? SelectionHandles::kFingerVisualSize : SelectionHandles::kVisualSize;
        const qreal halfSize = visualSize / 2.0;
        for (int i = 0; i < 8; ++i) {
            const QPointF vpPos = toViewport(handlePositions[i]);
            out << Overlay::rect(QRectF(vpPos.x() - halfSize, vpPos.y() - halfSize,
                                        visualSize, visualSize),
                                 handlePen, Qt::white);
        }

        const QPointF topCenterVp = toViewport(handlePositions[1]);  // Top center
        const QPointF rotateVp = toViewport(handlePositions[8]);     // Rotation handle
        out << Overlay::line(QLineF(topCenterVp, rotateVp), QPen(Qt::black, 1));
        out << Overlay::ellipse(rotateVp, halfSize, halfSize, QPen(Qt::black, 1), Qt::white);

        // Small rotation indicator inside the circle
        const QPointF arrowStart(rotateVp.x() - halfSize * 0.4, rotateVp.y());
        const QPointF arrowEnd(rotateVp.x() + halfSize * 0.4, rotateVp.y() - halfSize * 0.3);
        out << Overlay::line(QLineF(arrowStart, rotateVp), QPen(Qt::black, 1));
        out << Overlay::line(QLineF(rotateVp, arrowEnd), QPen(Qt::black, 1));
    }
}
