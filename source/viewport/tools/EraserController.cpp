// ============================================================================
// EraserController - Implementation
// ============================================================================
// R1 Phase 4. Moved out of DocumentViewport (eraseAt, erasePartialAt,
// eraseAtEdgeless, the lasso eraser, the pass/undo batching, the eraser
// branches of the pointer dispatch, setEraserMode and the cursor overlay)
// unchanged, with the viewport reached through ViewportServices.
// ============================================================================

#include "EraserController.h"

#include "StrokeTiles.h"
#include "../InputRouter.h"
#include "../UndoSink.h"
#include "../ViewportCamera.h"
#include "../../core/Document.h"
#include "../../core/Page.h"
#include "../../layers/VectorLayer.h"

#include <QLineF>
#include <QSet>

#include <algorithm>
#include <cmath>

// ============================================================================
// Pointer
// ============================================================================

void EraserController::press(const PointerEvent& pe)
{
    if (DocumentViewport::eraserModeIsLasso(m_mode)) {
        // Lasso eraser: start drawing a freeform region
        m_lassoPath.clear();
        resetLassoPathCache();

        QPointF pt;
        if (document()->isEdgeless()) {
            pt = camera().viewportToDocument(pe.viewportPos);
            m_lassoPageIndex = -1;
        } else if (pe.pageHit.valid()) {
            pt = pe.pageHit.pagePoint;
            m_lassoPageIndex = pe.pageHit.pageIndex;
        } else {
            return;
        }

        m_lassoPath << pt;
        m_isDrawingLasso = true;
        m_services.input().setPointerActive(true);
        m_services.requestRepaint();
        return;
    }

    // The disc test starts at the press point; the first move is then swept
    // from here, so no gap opens up between press and move.
    m_sweepFrom = camera().viewportToDocument(pe.viewportPos);
    m_sweepValid = true;
    // Everything this pass removes becomes a single undo entry when the pen
    // lifts, instead of one entry per pointer event.
    beginGesture();
    eraseAt(pe);
    m_services.requestRepaint(cursorRegion(pe.viewportPos));
}

void EraserController::move(const PointerEvent& pe)
{
    const QPointF oldPos = m_services.input().previousPointerPos();

    // Erasing works in edgeless mode even without a valid drawing page
    // (eraseAtEdgeless uses document coordinates, not page coordinates)
    if (m_isDrawingLasso) {
        // Lasso eraser: append point
        QPointF pt;
        if (document()->isEdgeless()) {
            pt = camera().viewportToDocument(pe.viewportPos);
        } else if (pe.pageHit.valid() && pe.pageHit.pageIndex == m_lassoPageIndex) {
            pt = pe.pageHit.pagePoint;
        } else if (m_lassoPageIndex >= 0) {
            const QPointF docPos = camera().viewportToDocument(pe.viewportPos);
            const QPointF pageOrigin = camera().pagePosition(m_lassoPageIndex);
            pt = docPos - pageOrigin;
        } else {
            return;
        }

        // Point decimation: compare against the last ADDED path point in doc coords
        const bool hasLastPoint = !m_lassoPath.isEmpty();
        QPointF lastPt;
        if (hasLastPoint) {
            lastPt = m_lassoPath.last();
            const qreal dx = pt.x() - lastPt.x();
            const qreal dy = pt.y() - lastPt.y();
            if (dx * dx + dy * dy < 4.0) {
                return;
            }
        }

        m_lassoPath << pt;

        // Dirty rect: convert actual path endpoints to viewport coords
        if (hasLastPoint) {
            QPointF vpLast, vpCurrent;
            if (document()->isEdgeless()) {
                vpLast = camera().documentToViewport(lastPt);
                vpCurrent = camera().documentToViewport(pt);
            } else {
                const QPointF pageOrigin = camera().pagePosition(m_lassoPageIndex);
                vpLast = camera().documentToViewport(lastPt + pageOrigin);
                vpCurrent = camera().documentToViewport(pt + pageOrigin);
            }
            QRectF dirtyRect = QRectF(vpLast, vpCurrent).normalized();
            dirtyRect.adjust(-4, -4, 4, 4);
            m_services.requestRepaint(dirtyRect.toRect());
        } else {
            const QPointF vpPt = document()->isEdgeless()
                ? camera().documentToViewport(pt)
                : camera().documentToViewport(pt + camera().pagePosition(m_lassoPageIndex));
            const QRectF dirtyRect(vpPt.x() - 5, vpPt.y() - 5, 10, 10);
            m_services.requestRepaint(dirtyRect.toRect());
        }
        return;
    }

    eraseAt(pe);
    QRegion dirtyRegion = cursorRegion(oldPos);
    dirtyRegion += cursorRegion(pe.viewportPos);
    m_services.requestRepaint(dirtyRegion);

    // Advance the sweep origin: the next move is tested as a capsule from
    // this sample, so fast swipes cannot skip strokes between events.
    m_sweepFrom = camera().viewportToDocument(pe.viewportPos);
    m_sweepValid = true;
}

void EraserController::release(const PointerEvent& pe)
{
    Q_UNUSED(pe);
    // (The pass itself was committed before dispatch: the release never erases.)

    // Eraser lasso: finalize and delete strokes inside the region
    if (m_isDrawingLasso) {
        if (m_lassoPath.size() >= 2) {
            m_lassoPath << m_lassoPath.first();
        }
        finalizeLasso();

        m_isDrawingLasso = false;
        m_lassoPageIndex = -1;
        m_lassoPath.clear();
        m_services.input().endPointer();

        m_services.requestRepaint();
        m_services.preloadStrokeCaches();
        return;
    }

    m_services.finishPointerSequence();
}

void EraserController::deactivate(ToolType from, ToolType to)
{
    Q_UNUSED(from);
    Q_UNUSED(to);
    // Whatever the eraser already removed must still be undoable even if the
    // release arrives after the tool changed (or never arrives).
    cancelGesture();
    // Cancel any in-progress eraser lasso
    if (m_isDrawingLasso) {
        m_isDrawingLasso = false;
        m_lassoPageIndex = -1;
        m_lassoPath.clear();
        m_services.input().setPointerActive(false);
    }
}

void EraserController::setMode(EraserMode mode)
{
    // A disc gesture in flight belongs to the old mode: close it as its own
    // undo entry (grouping and the partial/whole distinction are per mode).
    cancelGesture();

    // Cancel any in-progress eraser lasso when switching away from Lasso mode
    if (m_isDrawingLasso) {
        m_isDrawingLasso = false;
        m_lassoPageIndex = -1;
        m_lassoPath.clear();
        m_services.input().setPointerActive(false);
    }

    m_mode = mode;
}

// ============================================================================
// Frame and cursor
// ============================================================================

void EraserController::contributeOverlays(OverlayList& out, OverlaySlot slot)
{
    if (slot == OverlaySlot::BelowSelection && m_isDrawingLasso && m_lassoPath.size() > 1) {
        // The lasso path while drawing
        const bool isEdgeless = document() && document()->isEdgeless();
        QPointF pageOrigin;
        if (!isEdgeless && m_lassoPageIndex >= 0) {
            pageOrigin = camera().pagePosition(m_lassoPageIndex);
        }
        if (m_services.overlaysAsGeometry()) {
            out << Overlay::path(&m_lassoPath, camera().toViewport(pageOrigin),
                                 LassoPathCache::pen());
            return;
        }
        // P1: incremental, O(1) per frame
        if (m_lassoPathCache.needsReset(camera().zoom(), camera().pan())) {
            resetLassoPathCache();
        }
        m_lassoPathCache.update(m_lassoPath, [&](const QPointF& pt) {
            return isEdgeless ? camera().documentToViewport(pt)
                              : camera().documentToViewport(pt + pageOrigin);
        });
        out << Overlay::pixmapAt(&m_lassoPathCache.pixmap(), QPointF(0, 0), true, false);
    } else if (slot == OverlaySlot::Cursor) {
        addCursorOverlay(out);
    }
}

qreal EraserController::radiusViewportPixels() const
{
    return m_size * camera().zoom();
}

QRegion EraserController::cursorRegion(QPointF viewportPos) const
{
    // Elliptical, to match the circular cursor; toAlignedRect() rounds the
    // fractional coordinates outward.
    const qreal r = radiusViewportPixels() + kCursorRepaintPad;
    const QRectF rect(viewportPos.x() - r, viewportPos.y() - r, r * 2, r * 2);
    return QRegion(rect.toAlignedRect(), QRegion::Ellipse);
}

void EraserController::setSize(qreal size)
{
    m_size = size;
    // Repaint to update eraser cursor size
    if (m_services.currentTool() == ToolType::Eraser) {
        m_services.requestRepaint();
    }
}

void EraserController::hoverMoved(QPointF from, QPointF to)
{
    if (m_services.input().effectiveTool() == ToolType::Eraser) {
        QRegion dirtyRegion = cursorRegion(from);
        dirtyRegion += cursorRegion(to);
        m_services.requestRepaint(dirtyRegion);
    }
}

void EraserController::stylusHover(QPointF pos, bool eraserEnd)
{
    if (m_services.currentTool() == ToolType::Eraser || eraserEnd) {
        const QPointF oldPos = m_services.input().trackPointer(pos);
        QRegion dirtyRegion = cursorRegion(oldPos);
        dirtyRegion += cursorRegion(pos);
        m_services.requestRepaint(dirtyRegion);
    }
}

void EraserController::pointerLeft()
{
    if (m_services.input().effectiveTool() == ToolType::Eraser) {
        m_services.requestRepaint(cursorRegion(m_services.input().lastPointerPos()));
    }
}

void EraserController::resetLassoPathCache()
{
    if (m_services.overlaysAsGeometry()) {
        m_lassoPathCache.release();
        return;
    }
    const qreal dpr = m_services.viewportDpr();
    const QRect vp = m_services.viewportRect();
    m_lassoPathCache.reset(QSize(static_cast<int>(vp.width() * dpr),
                                 static_cast<int>(vp.height() * dpr)),
                           dpr, camera().zoom(), camera().pan());
}

// ============================================================================
// Erasing (moved from DocumentViewport)
// ============================================================================

QRectF EraserController::docRectToViewportRect(const QRectF& docRect, qreal padPx) const
{
    const QRectF vpRect = QRectF(camera().documentToViewport(docRect.topLeft()),
                                 camera().documentToViewport(docRect.bottomRight())).normalized()
                              .adjusted(-padPx, -padPx, padPx, padPx);
    // Intersect with the widget so a huge rect does not make m_services.requestRepaint() walk an
    // area far larger than anything that can be on screen.
    return vpRect.intersected(QRectF(m_services.viewportRect()));
}

QRectF EraserController::removedStrokeViewportRect(const VectorStroke& stroke, int pageIndex) const
{
    // Strokes are stored page-local; shift to document space first.
    return docRectToViewportRect(stroke.boundingBox.translated(camera().pagePosition(pageIndex)));
}

void EraserController::eraseAt(const PointerEvent& pe)
{
    if (!document()) return;
    
    // Partial mode only removes the stretch the disc covered; it has to run
    // before the whole-stroke paths below, which delete strokes outright.
    if (m_mode == DocumentViewport::EraserMode::Partial) {
        erasePartialAt(pe);
        return;
    }
    
    // Branch for edgeless mode (Phase E4)
    if (document()->isEdgeless()) {
        eraseAtEdgeless(pe.viewportPos);
        return;
    }
    
    // Paged mode: require valid page hit
    if (!pe.pageHit.valid()) return;
    
    Page* page = document()->page(pe.pageHit.pageIndex);
    if (!page) return;
    
    VectorLayer* layer = page->activeLayer();
    if (!layer || layer->locked) return;
    
    const qreal radius = radiusDocUnits();
    
    // Hit test the disc at the current position plus, when the eraser has
    // moved since the previous sample, the capsule swept along the way. The
    // capsule keeps a fast swipe from jumping over strokes it visibly crossed.
    QVector<QString> hitIds = layer->strokesAtPoint(pe.pageHit.pagePoint, radius);
    if (m_sweepValid) {
        // Only sweep within one page: a previous sample taken over a different
        // page (or over empty space) maps to unrelated page-local coordinates,
        // and a capsule to it would erase strokes the eraser never crossed.
        const QPointF prevViewportDoc = m_sweepFrom;
        const QPointF prevDoc = prevViewportDoc - camera().pagePosition(pe.pageHit.pageIndex);
        const bool samePage = camera().pageAtPoint(prevViewportDoc) == pe.pageHit.pageIndex;
        if (samePage && prevDoc != pe.pageHit.pagePoint) {
            for (const QString& id : layer->strokesInEraserSweep(prevDoc, pe.pageHit.pagePoint, radius)) {
                if (!hitIds.contains(id)) {
                    hitIds.append(id);
                }
            }
        }
    }
    
    if (hitIds.isEmpty()) return;
    
    // Collect strokes for undo before removing
    // Use a set for O(1) lookup instead of O(n) per ID
    QSet<QString> hitIdSet(hitIds.begin(), hitIds.end());
    QVector<VectorStroke> removedStrokes;
    removedStrokes.reserve(hitIds.size());
    
    for (const VectorStroke& s : layer->strokes()) {
        if (hitIdSet.contains(s.id)) {
            removedStrokes.append(s);
            if (removedStrokes.size() == hitIds.size()) {
                break;  // Found all strokes, no need to continue
            }
        }
    }
    
    // Remove strokes
    for (const QString& id : hitIds) {
        layer->removeStroke(id);
    }
    
    // Stroke cache is incrementally patched by removeStroke()
    
    // Mark page dirty for lazy save (BUG FIX: was missing)
    if (!removedStrokes.isEmpty()) {
        document()->markPageDirty(pe.pageHit.pageIndex, true);
    }
    
    // Push undo action
    if (!removedStrokes.isEmpty()) {
        recordRemoval(pe.pageHit.pageIndex, removedStrokes, page->activeLayerIndex);
    }
    
    m_services.notify(ViewportEvent::DocumentModified);
    
    // ========== Dirty Region Update for Eraser ==========
    // Repaint the eraser circle AND the bounds of every stroke that was just
    // removed. Requesting only the circle left the removed stroke's ink outside
    // it on screen: the layer had already dropped the stroke, but those pixels
    // were never asked to repaint, so a flick (or the release repaint) appeared
    // to erase the rest of the stroke all at once. Erasing is immediate - the
    // repaint region has to say so.
    const qreal eraserRadius = radiusViewportPixels() + kCursorRepaintPad;
    const QPointF vpPos = pe.viewportPos;
    QRegion dirtyRegion(QRegion(QRectF(vpPos.x() - eraserRadius, vpPos.y() - eraserRadius,
                                      eraserRadius * 2, eraserRadius * 2)
                                    .toAlignedRect(),
                                QRegion::Ellipse));
    for (const VectorStroke& removed : removedStrokes) {
        dirtyRegion += removedStrokeViewportRect(removed, pe.pageHit.pageIndex).toAlignedRect();
    }
    m_services.requestRepaint(dirtyRegion);
}

void EraserController::erasePartialAt(const PointerEvent& pe)
{
    // ========== PARTIAL ERASER ==========
    // Look up the same candidate strokes whole-stroke mode would find, then
    // subtract the swept capsule from each instead of deleting it whole.
    if (!document()) return;

    // The undo entry is a diff against a pre-cut snapshot, so a gesture must be
    // open. Pointer press normally opened one; a direct call gets one scoped to
    // this call so it still yields exactly one undo entry.
    struct GestureScope {
        EraserController* eraser;
        bool owns;
        ~GestureScope() { if (owns) eraser->commitGesture(); }
    } gestureScope{this, !m_gestureActive};
    if (gestureScope.owns) {
        beginGesture();
    }
    
    const qreal radius = radiusDocUnits();
    const bool edgeless = document()->isEdgeless();

    // Everything below is in document space; each target converts to its own
    // container-local coordinates.
    int pageIndex = -1;
    QPointF docPt;          // Current sample
    QPointF sweepFromDoc;   // Previous sample
    bool haveSweep = false;

    if (edgeless) {
        docPt = camera().viewportToDocument(pe.viewportPos);
        if (m_sweepValid) {
            sweepFromDoc = m_sweepFrom;
            haveSweep = (sweepFromDoc != docPt);
        }
    } else {
        if (!pe.pageHit.valid()) return;
        pageIndex = pe.pageHit.pageIndex;
        docPt = pe.pageHit.pagePoint + camera().pagePosition(pageIndex);
        // Same containment guard as whole-stroke mode: a previous sample taken
        // on another page maps to unrelated page-local coordinates.
        if (m_sweepValid && camera().pageAtPoint(m_sweepFrom) == pageIndex) {
            sweepFromDoc = m_sweepFrom;
            haveSweep = (sweepFromDoc != docPt);
        }
    }
    if (!haveSweep) {
        sweepFromDoc = docPt;
    }

    const QRectF swept = QRectF(sweepFromDoc, docPt).normalized()
                             .adjusted(-radius, -radius, radius, radius);
    QVector<Target> targets = resolveTargets(swept, pageIndex);

    QVector<QRectF> dirtyDocRects;      ///< Per-stroke changed regions, document coords
    QVector<Target> cutTargets;

    for (qsizetype i = 0; i < targets.size(); ++i) {  // it may get longer
        const Target target = targets[i];
        VectorLayer* layer = target.container->layer(target.layerIndex);
        if (!layer || layer->locked || layer->isEmpty()) continue;

        const QPointF localPt = docPt - target.localToDoc;
        const QPointF localFrom = sweepFromDoc - target.localToDoc;

        // Capture the layer's pre-gesture contents before the first cut. The
        // commit step diffs against this, because successive moves keep cutting
        // the fragments the previous move produced.
        if (m_gestureActive) {
            snapshotLayer(target.container, target.layerIndex,
                                          target.pageIndex, target.tile, target.edgeless);
        }

        // Collect first: cutting mutates the list being iterated.
        QVector<QString> candidates;
        for (const VectorStroke& stroke : layer->strokes()) {
            const bool touched = haveSweep
                ? stroke.intersectsEraserSweep(localFrom, localPt, radius)
                : stroke.containsPoint(localPt, radius);
            if (touched) {
                candidates.append(stroke.id);
            }
        }
        if (candidates.isEmpty()) continue;
        addSharingTargets(targets, target, candidates);

        const int cut = cutStrokesInTarget(target, candidates,
            [&](const VectorStroke& stroke, QRectF* changed) {
                return stroke.subtractEraserSweep(localFrom, localPt, radius, changed);
            }, &dirtyDocRects);
        if (cut > 0) {
            cutTargets.append(target);
        }
    }

    if (cutTargets.isEmpty()) {
        return;
    }

    finishCuts(cutTargets);
    // One undo entry per pass comes from the snapshot diff in
    // commitGesture(); recording each move here would bury the history
    // (and, because the cuts chain, restore a half-cut state).
    m_gesturePartial = true;
    m_services.notify(ViewportEvent::StrokesChanged);
    m_services.notify(ViewportEvent::DocumentModified);

    // Repaint the cursor plus every region that changed.
    const qreal eraserRadius = radiusViewportPixels() + kCursorRepaintPad;
    QRegion dirtyRegion(QRectF(pe.viewportPos.x() - eraserRadius,
                              pe.viewportPos.y() - eraserRadius,
                              eraserRadius * 2, eraserRadius * 2).toAlignedRect(),
                        QRegion::Ellipse);
    for (const QRectF& docRect : dirtyDocRects) {
        // Grown by a pixel or two: antialiased edges bleed past the geometry.
        dirtyRegion += docRectToViewportRect(docRect, 2.0).toAlignedRect();
    }
    m_services.requestRepaint(dirtyRegion);
}

QVector<EraserController::Target> EraserController::resolveTargets(const QRectF& docRegion, int pageIndex) const
{
    QVector<Target> targets;
    if (!document()) {
        return targets;
    }

    if (document()->isEdgeless()) {
        const QRectF region = docRegion.adjusted(-StrokeTiles::kEdgelessStrokeMargin, -StrokeTiles::kEdgelessStrokeMargin,
                                                 StrokeTiles::kEdgelessStrokeMargin, StrokeTiles::kEdgelessStrokeMargin);
        for (const Document::TileCoord& coord : document()->tilesInRect(region)) {
            Target target;
            if (resolveTile(coord, &target)) {
                targets.append(target);
            }
        }
        return targets;
    }

    Page* page = (pageIndex >= 0 && pageIndex < document()->pageCount())
        ? document()->page(pageIndex) : nullptr;
    if (!page || page->activeLayerIndex < 0 || page->activeLayerIndex >= page->layerCount()) {
        return targets;
    }
    Target target;
    target.container = page;
    target.pageIndex = pageIndex;
    target.layerIndex = page->activeLayerIndex;
    target.localToDoc = camera().pagePosition(pageIndex);
    targets.append(target);
    return targets;
}

bool EraserController::resolveTile(Document::TileCoord coord, Target* target) const
{
    Page* tile = document()->getTile(coord.first, coord.second);
    const int layerIndex = m_services.edgelessActiveLayer();
    if (!tile || layerIndex < 0 || layerIndex >= tile->layerCount()) {
        return false;
    }
    target->container = tile;
    target->tile = coord;
    target->edgeless = true;
    target->layerIndex = layerIndex;
    target->localToDoc = StrokeTiles::tileOrigin(coord);
    return true;
}

void EraserController::addSharingTargets(QVector<Target>& targets, const Target& target,
                                         const QVector<QString>& candidates) const
{
    if (!target.edgeless) {
        return;
    }
    const QSet<QString> ids(candidates.cbegin(), candidates.cend());
    for (const VectorStroke& stroke : target.container->layer(target.layerIndex)->strokes()) {
        if (!ids.contains(stroke.id)) {
            continue;
        }
        for (const Document::TileCoord& coord :
             StrokeTiles::tilesSharing(document(), target.tile, stroke)) {
            const bool known = std::any_of(targets.cbegin(), targets.cend(),
                                           [&](const Target& t) { return t.tile == coord; });
            Target other;
            if (!known && resolveTile(coord, &other)) {
                targets.append(other);
            }
        }
    }
}

int EraserController::cutStrokesInTarget(const Target& target, const QVector<QString>& candidates,
                                        const StrokeCutFn& cutStroke, QVector<QRectF>* dirtyDocRects)
{
    VectorLayer* layer = target.container ? target.container->layer(target.layerIndex) : nullptr;
    if (!layer) {
        return 0;
    }

    int cut = 0;
    for (const QString& id : candidates) {
        const VectorStroke* original = nullptr;
        for (const VectorStroke& stroke : layer->strokes()) {
            if (stroke.id == id) { original = &stroke; break; }
        }
        if (!original) continue;

        QRectF changed;
        QVector<VectorStroke> fragments = cutStroke(*original, &changed);
        // The hit test is deliberately generous, so the cut may find nothing to
        // remove. The unchanged stroke comes back with its own id: keep it.
        if (fragments.size() == 1 && fragments.first().id == original->id) {
            continue;
        }

        if (target.edgeless) {
            // What is left of the line across a border may be only on its far
            // side, where the piece of that tile has the same.
            fragments.removeIf([&](const VectorStroke& fragment) {
                return !fragment.joints.isEmpty()
                    && !StrokeTiles::isInTile(document(), target.tile, fragment);
            });
        }

        // Only `changed` needs repainting, not the whole stroke: a long stroke
        // nicked at one end would otherwise repaint its full bounds.
        if (changed.isNull()) {
            changed = original->boundingBox;
        }
        if (dirtyDocRects) {
            dirtyDocRects->append(changed.translated(target.localToDoc));
        }
        // `original` dies with this call; nothing may touch it afterwards.
        layer->replaceStroke(id, fragments, changed);
        ++cut;
    }
    return cut;
}

void EraserController::finishCuts(const QVector<Target>& cutTargets)
{
    for (const Target& target : cutTargets) {
        if (target.edgeless) {
            document()->markTileDirty(target.tile, true);
            m_services.markOcrDirtyTile(target.tile);
            // The cut may have emptied the tile; this frees it.
            document()->removeTileIfEmpty(target.tile.first, target.tile.second);
        } else {
            document()->markPageDirty(target.pageIndex, true);
            m_services.markOcrDirtyPage(target.pageIndex);
        }
    }
}

void EraserController::eraseAtEdgeless(QPointF viewportPos)
{
    if (!document() || !document()->isEdgeless()) return;
    
    // Convert viewport position to document coordinates
    QPointF docPt = camera().viewportToDocument(viewportPos);
    
    // The swept capsule spans the previous sample to this one; use its extent
    // (not just the current disc) when deciding which tiles to scan.
    const bool haveSweep = m_sweepValid
        && m_sweepFrom != docPt;
    const QPointF sweepFrom = haveSweep ? m_sweepFrom : docPt;
    const qreal radius = radiusDocUnits();
    const QRectF sweptBounds = QRectF(sweepFrom, docPt).normalized()
                                   .adjusted(-radius, -radius, radius, radius);
    
    // Every tile has a piece of the strokes that can be seen in it, except for
    // the thickness that a stroke next door has here.
    const int layerIndex = m_services.edgelessActiveLayer();
    QVector<QPair<Document::TileCoord, QString>> hits;
    const QVector<Target> targets = resolveTargets(sweptBounds, -1);
    for (const Target& target : targets) {
        VectorLayer* layer = target.container->layer(layerIndex);
        if (!layer || layer->locked) continue;

        const QPointF localPt = docPt - target.localToDoc;
        QVector<QString> hitIds = layer->strokesAtPoint(localPt, radius);
        if (haveSweep) {
            for (const QString& id : layer->strokesInEraserSweep(
                     sweepFrom - target.localToDoc, localPt, radius)) {
                if (!hitIds.contains(id)) {
                    hitIds.append(id);
                }
            }
        }
        for (const QString& id : std::as_const(hitIds)) {
            hits.append({target.tile, id});
        }
    }
    if (hits.isEmpty()) return;

    const QVector<StrokeTiles::StrokePiece> removed = eraseWholeStrokes(hits, layerIndex);
    m_services.notify(ViewportEvent::StrokesChanged);
    m_services.notify(ViewportEvent::DocumentModified);

    // The eraser circle plus the bounds of every removed stroke. Without the
    // latter, ink outside the circle stayed on screen until some later repaint,
    // which read as a delayed whole-stroke erase.
    QRegion dirtyRegion = cursorRegion(viewportPos);
    for (const StrokeTiles::StrokePiece& piece : removed) {
        dirtyRegion += docRectToViewportRect(piece.stroke.boundingBox.translated(
            StrokeTiles::tileOrigin(piece.tile))).toAlignedRect();
    }
    m_services.requestRepaint(dirtyRegion);
}

namespace {

void addSegments(UndoAction& action, const QVector<StrokeTiles::StrokePiece>& pieces)
{
    for (const StrokeTiles::StrokePiece& piece : pieces) {
        UndoAction::StrokeSegment segment;
        segment.tileCoord = piece.tile;
        segment.stroke = piece.stroke;
        action.segments.append(segment);
    }
    action.type = action.segments.size() == 1 ? UndoAction::RemoveStroke
                                              : UndoAction::RemoveMultiple;
}

} // namespace

QVector<StrokeTiles::StrokePiece> EraserController::eraseWholeStrokes(
    const QVector<QPair<Document::TileCoord, QString>>& hits, int layerIndex)
{
    using namespace StrokeTiles;
    // Loading tiles while the pen moves could stall it
    StrokeFollower follower(document(), layerIndex,
                            m_gestureActive ? StrokeFollower::Tiles::LoadedOnly
                                            : StrokeFollower::Tiles::All);
    QVector<WholeStroke> strokes;
    for (const auto& [tile, id] : hits) {
        const WholeStroke stroke = follower.whole(tile, id);
        if (!stroke.isEmpty()) {
            strokes.append(stroke);
        }
    }

    QVector<StrokePiece> all;
    for (const WholeStroke& stroke : std::as_const(strokes)) {
        const QVector<StrokePiece> pieces = stroke.all();
        UndoAction action;
        action.layerIndex = layerIndex;
        addSegments(action, pieces);
        m_services.markOcrDirtyTiles(action);
        recordUndo(action);
        if (m_gestureActive && (stroke.openStart || stroke.openEnd)) {
            m_openStrokes.append({m_gestureActions.size() - 1, stroke});
        }
        all += pieces;
    }
    removePieces(document(), layerIndex, all);
    freeEmptyTiles(document(), all);
    return all;
}

void EraserController::finishOpenStrokes(QVector<UndoAction>& actions)
{
    using namespace StrokeTiles;
    const QVector<OpenStroke> open = std::move(m_openStrokes);
    m_openStrokes.clear();
    if (!document()) {
        return;
    }
    for (OpenStroke item : open) {
        UndoAction& action = actions[item.action];
        StrokeFollower follower(document(), action.layerIndex, StrokeFollower::Tiles::All);
        const QVector<StrokePiece> rest = follower.extend(item.stroke);
        if (rest.isEmpty()) {
            continue;
        }
        addSegments(action, rest);
        m_services.markOcrDirtyTiles(action);
        removePieces(document(), action.layerIndex, rest);
        freeEmptyTiles(document(), rest);
    }
}

void EraserController::finalizeLasso()
{
    if (!document() || m_lassoPath.size() < 3) {
        return;
    }

    // The two lasso erasers differ only in what happens to a stroke that
    // crosses the region: whole removes it, partial cuts it at the edge.
    if (m_mode == DocumentViewport::EraserMode::LassoPartial) {
        finalizeLassoPartial();
        return;
    }

    UndoAction undoAction;
    undoAction.type = UndoAction::RemoveMultiple;

    if (document()->isEdgeless()) {
        int layerIdx = m_services.edgelessActiveLayer();
        undoAction.layerIndex = layerIdx;

        const QRectF lassoBounds = m_lassoPath.boundingRect();
        QVector<QPair<Document::TileCoord, QString>> hits;

        // Only tiles the lasso reaches can hold strokes it selects, so scanning
        // every loaded tile made this proportional to canvas size rather than to
        // the gesture.
        const QVector<Document::TileCoord> tiles = document()->tilesInRect(
            lassoBounds.adjusted(-StrokeTiles::kEdgelessStrokeMargin, -StrokeTiles::kEdgelessStrokeMargin,
                                 StrokeTiles::kEdgelessStrokeMargin, StrokeTiles::kEdgelessStrokeMargin));
        for (const auto& coord : tiles) {
            Page* tile = document()->getTile(coord.first, coord.second);
            if (!tile || layerIdx >= tile->layerCount()) continue;
            VectorLayer* layer = tile->layer(layerIdx);
            if (!layer || layer->locked || layer->isEmpty()) continue;

            QPointF tileOrigin(coord.first * Document::EDGELESS_TILE_SIZE,
                               coord.second * Document::EDGELESS_TILE_SIZE);

            const auto& strokes = layer->strokes();
            for (const VectorStroke& stroke : strokes) {
                // Quick bounding-box rejection before expensive per-point copy + test
                QRectF docBBox = stroke.boundingBox.translated(tileOrigin);
                if (!docBBox.intersects(lassoBounds)) continue;

                VectorStroke docStroke = stroke;
                for (auto& pt : docStroke.points) {
                    pt.pos += tileOrigin;
                }
                if (StrokeTiles::intersectsLasso(docStroke, m_lassoPath)) {
                    hits.append({coord, stroke.id});
                }
            }
        }

        using namespace StrokeTiles;
        StrokeFollower follower(document(), layerIdx, StrokeFollower::Tiles::All);
        QVector<StrokePiece> pieces;
        for (const auto& [tile, id] : std::as_const(hits)) {
            pieces += follower.whole(tile, id).all();
        }
        addSegments(undoAction, removePieces(document(), layerIdx, pieces));
        freeEmptyTiles(document(), pieces);
    } else {
        if (m_lassoPageIndex < 0 || m_lassoPageIndex >= document()->pageCount()) return;
        Page* page = document()->page(m_lassoPageIndex);
        if (!page) return;
        VectorLayer* layer = page->activeLayer();
        if (!layer || layer->locked) return;

        undoAction.layerIndex = page->activeLayerIndex;

        // Bounds rejection before the per-point polygon test, matching the
        // edgeless branch above.
        const QRectF lassoBounds = m_lassoPath.boundingRect();

        QSet<QString> idsToRemove;
        for (const VectorStroke& stroke : layer->strokes()) {
            if (!stroke.boundingBox.intersects(lassoBounds)) continue;
            if (StrokeTiles::intersectsLasso(stroke, m_lassoPath)) {
                idsToRemove.insert(stroke.id);
            }
        }

        if (!idsToRemove.isEmpty()) {
            // See the edgeless branch: an intersecting stroke can extend past
            // the lasso, so its own bounds have to be repaired too.
            QRectF patchBounds = lassoBounds;

            QVector<VectorStroke>& layerStrokes = layer->strokes();
            for (int i = static_cast<int>(layerStrokes.size()) - 1; i >= 0; --i) {
                if (idsToRemove.contains(layerStrokes[i].id)) {
                    UndoAction::StrokeSegment seg;
                    seg.pageIndex = m_lassoPageIndex;
                    seg.stroke = layerStrokes[i];
                    undoAction.segments.append(seg);
                    patchBounds = patchBounds.united(layerStrokes[i].boundingBox);
                    layerStrokes.removeAt(i);
                }
            }
            std::reverse(undoAction.segments.begin(), undoAction.segments.end());  // as drawn
            layer->patchCacheAfterRemovals(patchBounds);
            document()->markPageDirty(m_lassoPageIndex);
        }
    }

    if (!undoAction.segments.isEmpty()) {
        m_services.markOcrDirtyTiles(undoAction);
        // A lasso is one entry per release by construction; it is not part of
        // the pointer-move eraser buffer.
        m_services.undoSink().push(undoAction);
        m_services.notify(ViewportEvent::StrokesChanged);
        m_services.notify(ViewportEvent::DocumentModified);
    }
}

void EraserController::finalizeLassoPartial()
{
    // ========== PARTIAL LASSO ERASER ==========
    // Same region and same hit test as the whole-stroke lasso, but strokes are
    // split along the polygon instead of deleted, so a stroke that merely
    // passes through the region keeps everything outside it.
    const QRectF lassoBounds = m_lassoPath.boundingRect();
    QVector<Target> targets = resolveTargets(lassoBounds, m_lassoPageIndex);

    // The undo entry is a diff of each touched layer against its state before
    // the cuts (same mechanism as the disc eraser), which also records every
    // stroke's draw-order slot so undo restores the stacking.
    m_gestureSnapshots.clear();

    QVector<Target> cutTargets;
    for (qsizetype i = 0; i < targets.size(); ++i) {  // it may get longer
        const Target target = targets[i];
        VectorLayer* layer = target.container->layer(target.layerIndex);
        if (!layer || layer->locked || layer->isEmpty()) continue;

        snapshotLayer(target.container, target.layerIndex,
                                      target.pageIndex, target.tile, target.edgeless);

        // Strokes live in page/tile-local coordinates, so the polygon has to be
        // shifted into the same space. The lasso path itself is stored in
        // page-local coordinates when paged, and in document space when edgeless.
        const QPointF pathToLocal = target.edgeless ? -target.localToDoc : QPointF();
        const QPolygonF localPath = m_lassoPath.translated(pathToLocal);
        const QRectF localBounds = localPath.boundingRect();

        // Collect first: cutting mutates the list being iterated.
        QVector<QString> candidates;
        for (const VectorStroke& stroke : layer->strokes()) {
            if (stroke.boundingBox.intersects(localBounds)) {
                candidates.append(stroke.id);
            }
        }
        if (candidates.isEmpty()) continue;

        addSharingTargets(targets, target, candidates);

        // No cache repair here: replaceStroke() patches the region the cut
        // changed (see VectorStroke::subtractWhere), which covers the ink that
        // disappeared (inside the lasso) and the ink that got reshaped.
        const int cut = cutStrokesInTarget(target, candidates,
            [&](const VectorStroke& stroke, QRectF* changed) {
                return stroke.subtractPolygon(localPath, changed);
            }, nullptr);
        if (cut > 0) {
            cutTargets.append(target);
        }
    }

    const QVector<LayerSnapshot> snapshots = std::move(m_gestureSnapshots);
    m_gestureSnapshots.clear();
    if (cutTargets.isEmpty()) {
        return;
    }

    finishCuts(cutTargets);
    const UndoAction undoAction = buildPartialUndo(snapshots);
    if (!undoAction.removedSegments.isEmpty()) {
        m_services.undoSink().push(undoAction);
    }
    m_services.notify(ViewportEvent::StrokesChanged);
    m_services.notify(ViewportEvent::DocumentModified);
}

void EraserController::recordUndo(const UndoAction& action)
{
    if (m_gestureActive) {
        m_gestureActions.append(action);
        return;
    }
    m_services.undoSink().push(action);
}

void EraserController::recordRemoval(int pageIndex, const QVector<VectorStroke>& strokes,
                                    int layerIndex)
{
    UndoAction action;
    action.type = strokes.size() == 1 ? UndoAction::RemoveStroke : UndoAction::RemoveMultiple;
    action.layerIndex = layerIndex;
    for (const VectorStroke& stroke : strokes) {
        UndoAction::StrokeSegment seg;
        seg.pageIndex = pageIndex;
        seg.stroke = stroke;
        action.segments.append(seg);
    }
    recordUndo(action);
    if (!document()->isEdgeless()) {
        m_services.notify(ViewportEvent::PageModified, pageIndex);
        m_services.markOcrDirtyPage(pageIndex);
    }
    m_services.notify(ViewportEvent::StrokesChanged);
}

void EraserController::cancelGesture(bool commit)
{
    m_sweepValid = false;
    if (commit) {
        commitGesture();
        return;
    }
    m_gestureActive = false;
    m_gestureActions.clear();
    m_openStrokes.clear();
    m_gestureSnapshots.clear();
    m_gesturePartial = false;
}

void EraserController::beginGesture()
{
    // A new press always starts a fresh entry: a gesture left open by a lost
    // release event must not swallow the next one.
    m_gestureActions.clear();
    m_openStrokes.clear();
    m_gestureSnapshots.clear();
    m_gesturePartial = false;
    m_gestureActive = true;
}

void EraserController::snapshotLayer(Page* container, int layerIndex, int pageIndex,
                                    Document::TileCoord tile, bool edgeless)
{
    if (!container) {
        return;
    }
    for (const LayerSnapshot& snapshot : m_gestureSnapshots) {
        if (snapshot.edgeless == edgeless && snapshot.pageIndex == pageIndex
            && snapshot.tile == tile && snapshot.layerIndex == layerIndex) {
            return;   // Already captured before the first cut into this layer.
        }
    }

    VectorLayer* layer = container->layer(layerIndex);
    if (!layer) {
        return;
    }

    LayerSnapshot snapshot;
    snapshot.layerIndex = layerIndex;
    snapshot.pageIndex = pageIndex;
    snapshot.tile = tile;
    snapshot.edgeless = edgeless;
    // QVector is implicitly shared: this costs nothing until the layer is
    // modified, which happens immediately, so it is one copy per pass.
    snapshot.before = layer->strokes();
    m_gestureSnapshots.append(snapshot);
}

UndoAction EraserController::buildPartialUndo(const QVector<LayerSnapshot>& snapshots) const
{
    // A cut replaces one stroke with several fragments, and further cuts split
    // those fragments again, so per-event records describe intermediate states
    // that no longer exist. Diffing each layer against the state captured
    // before the first cut yields exactly the strokes that disappeared and the
    // ones that are there now, each with its draw-order slot.
    UndoAction merged;
    merged.type = UndoAction::ErasePartial;
    if (!document()) {
        return merged;
    }

    static const QVector<VectorStroke> kNoStrokes;

    for (const LayerSnapshot& snapshot : snapshots) {
        // Resolve the container now, by coordinates. An edgeless tile that a
        // cut left empty has already been freed; its layer is then simply
        // empty, so every stroke it held counts as removed.
        Page* container = snapshot.edgeless
            ? document()->getTile(snapshot.tile.first, snapshot.tile.second)
            : document()->page(snapshot.pageIndex);
        const VectorLayer* layer = container ? container->layer(snapshot.layerIndex) : nullptr;
        const QVector<VectorStroke>& after = layer ? layer->strokes() : kNoStrokes;

        QSet<QString> beforeIds;
        beforeIds.reserve(snapshot.before.size());
        for (const VectorStroke& stroke : snapshot.before) {
            beforeIds.insert(stroke.id);
        }
        QSet<QString> afterIds;
        afterIds.reserve(after.size());
        for (const VectorStroke& stroke : after) {
            afterIds.insert(stroke.id);
        }

        for (int i = 0; i < snapshot.before.size(); ++i) {
            if (afterIds.contains(snapshot.before[i].id)) {
                continue;
            }
            UndoAction::StrokeSegment seg;
            seg.stroke = snapshot.before[i];
            seg.pageIndex = snapshot.pageIndex;
            seg.tileCoord = snapshot.tile;
            seg.layerIndex = snapshot.layerIndex;
            seg.zIndex = i;
            merged.removedSegments.append(seg);
        }
        for (int i = 0; i < after.size(); ++i) {
            if (beforeIds.contains(after[i].id)) {
                continue;
            }
            UndoAction::StrokeSegment seg;
            seg.stroke = after[i];
            seg.pageIndex = snapshot.pageIndex;
            seg.tileCoord = snapshot.tile;
            seg.layerIndex = snapshot.layerIndex;
            seg.zIndex = i;
            merged.addedSegments.append(seg);
        }
    }

    if (!merged.removedSegments.isEmpty()) {
        merged.layerIndex = merged.removedSegments.first().layerIndex;
    }
    return merged;
}

void EraserController::commitGesture()
{
    m_gestureActive = false;

    QVector<UndoAction> actions = std::move(m_gestureActions);
    m_gestureActions.clear();
    finishOpenStrokes(actions);

    const QVector<LayerSnapshot> snapshots = std::move(m_gestureSnapshots);
    m_gestureSnapshots.clear();
    const bool partial = m_gesturePartial;
    m_gesturePartial = false;

    if (partial) {
        const UndoAction merged = buildPartialUndo(snapshots);
        if (!merged.removedSegments.isEmpty()) {
            m_services.undoSink().push(merged);
        }
        return;
    }

    if (actions.isEmpty()) {
        return;
    }

    if (s_undoGrouping == DocumentViewport::EraserUndoGrouping::PerGesture) {
        UndoAction merged;
        for (const UndoAction& action : std::as_const(actions)) {
            // One drag can cross pages whose active layers differ, so every
            // segment carries its own layer instead of sharing the first one.
            for (UndoAction::StrokeSegment seg : action.segments) {
                if (seg.layerIndex < 0) {
                    seg.layerIndex = action.layerIndex;
                }
                merged.segments.append(seg);
            }
        }
        if (merged.segments.isEmpty()) {
            return;
        }
        merged.layerIndex = actions.first().layerIndex;
        merged.type = merged.segments.size() == 1 ? UndoAction::RemoveStroke
                                                  : UndoAction::RemoveMultiple;
        m_services.undoSink().push(merged);
        return;
    }

    // PerStroke: one entry per erased stroke, in the order they went. On an
    // edgeless canvas an action already is one stroke, with all its pieces.
    for (const UndoAction& action : std::as_const(actions)) {
        if (document() && document()->isEdgeless()) {
            m_services.undoSink().push(action);
            continue;
        }
        for (const UndoAction::StrokeSegment& seg : action.segments) {
            UndoAction single;
            single.type = UndoAction::RemoveStroke;
            single.layerIndex = action.layerIndex;
            single.segments.append(seg);
            m_services.undoSink().push(single);
        }
    }
}

void EraserController::addCursorOverlay(OverlayList& out) const
{
    // Selected eraser tool or active hardware eraser, in the disc modes only
    // (lasso mode shows the lasso path). Partial mode draws the same circle:
    // its reach is the same disc, only the amount removed differs.
    const bool showCursor = (m_services.input().effectiveTool() == ToolType::Eraser)
                            && DocumentViewport::eraserModeUsesDisc(m_mode);
    if (!showCursor) {
        return;
    }

    // Only while the pointer is inside the viewport (enter/leave tracking), so
    // the cursor does not linger after the pen leaves
    if (!m_services.pointerInViewport()) {
        return;
    }
    // Defensive, in case enterEvent was missed
    if (!m_services.viewportRect().contains(m_services.input().lastPointerPos().toPoint())) {
        return;
    }

    // The radius comes from the helper hit testing uses, so the circle is the
    // eraser disc itself: whole-stroke mode removes a stroke once the disc
    // touches its drawn outline (VectorStroke::containsPoint()), partial mode
    // cuts what the disc covers of the centre line (subtractEraserSweep()).
    const qreal screenRadius = radiusViewportPixels();
    out << Overlay::ellipse(m_services.input().lastPointerPos(), screenRadius, screenRadius,
                            QPen(Qt::gray, 1, Qt::DashLine), Qt::NoBrush, false);
}
