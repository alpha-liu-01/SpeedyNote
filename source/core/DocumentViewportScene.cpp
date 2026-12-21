// ============================================================================
// DocumentViewport - scene build and tool overlays (R1 Phase 3)
// ============================================================================
// paintEvent builds a CanvasScene from the camera, the document and the tools'
// state, and the CanvasRenderer draws it. This file holds the build and the
// overlay producers: each describes what a tool shows (selection outlines,
// handles, cursors, highlights, cached pixmaps) as OverlayItems, without
// painting. The producers move into the tool controllers in Phases 4-6.
//
// Every producer mirrors the drawing calls the viewport used to make, item for
// item and in the same order, so frames stay byte-identical.
// ============================================================================

#include "DocumentViewport.h"

#include "../objects/InsertedObject.h"
#include "../objects/TextBoxObject.h"
#include "../viewport/OverlayCaches.h"

#include <QFontMetricsF>
#include <QtMath>

#include <cmath>

namespace {

/// Rotate @p pt around @p center (degrees); exact identity below 0.01°.
QPointF rotatePoint(const QPointF& pt, const QPointF& center, qreal angleDegrees)
{
    if (qAbs(angleDegrees) < 0.01) return pt;
    const qreal rad = qDegreesToRadians(angleDegrees);
    const qreal cosA = qCos(rad);
    const qreal sinA = qSin(rad);
    const QPointF translated = pt - center;
    return QPointF(translated.x() * cosA - translated.y() * sinA + center.x(),
                   translated.x() * sinA + translated.y() * cosA + center.y());
}

}  // namespace

// ============================================================================
// Scene build
// ============================================================================

void DocumentViewport::buildScene(CanvasScene& scene, const QRect& dirtyRect,
                                  ViewportPerfMonitor::FrameSampler& perfSample)
{
    scene.viewportRect = rect();
    scene.dirtyRect = dirtyRect;
    scene.zoom = m_camera.zoom();
    scene.pan = m_camera.pan();
    scene.devicePixelRatio = devicePixelRatioF();
    scene.backgroundColor = m_backgroundColor;
    scene.font = font();

    // ========== Snapshot: viewport gesture (zoom or pan) ==========
    // The cached frame, transformed, instead of a re-render: smooth FPS during
    // rapid zoom/pan.
    if (m_gesture.isActive() && !m_gesture.cachedFrame.isNull()
        && m_gesture.view.startZoom > 0) {  // Guard against division by zero
        // grab() returns a pixmap at device pixel ratio, so divide by it to
        // get the logical size the widget's coordinates use.
        const qreal dpr = m_gesture.frameDevicePixelRatio;
        const QSizeF logicalSize(m_gesture.cachedFrame.width() / dpr,
                                 m_gesture.cachedFrame.height() / dpr);
        // The camera places the frame: scaled around the zoom centre and
        // shifted by the pan so far (zoom), or just shifted (pan).
        const QRectF frameRect = ViewportCamera::gestureFrameRect(m_gesture.view, logicalSize);

        scene.snapshot.pixmap = &m_gesture.cachedFrame;
        if (m_gesture.view.type == ViewGesture::Zoom) {
            perfSample.setPath(ViewportPerfMonitor::FramePath::GestureZoom);
            scene.snapshot.fill = SnapshotFrame::Fill::All;
            scene.snapshot.target = frameRect;
        } else {
            perfSample.setPath(ViewportPerfMonitor::FramePath::GesturePan);
            scene.snapshot.fill = SnapshotFrame::Fill::Around;
            scene.snapshot.target = QRectF(frameRect.topLeft(), logicalSize);
        }
        return;
    }

    // ========== Snapshot: lasso selection transform ==========
    // Background without the selection, plus the transformed selection cache.
    if (m_isTransformingSelection && !m_selectionBackgroundSnapshot.isNull()
        && m_lassoSelection.isValid() && !m_skipSelectionRendering) {
        perfSample.setPath(ViewportPerfMonitor::FramePath::SelectionTransform);
        const qreal dpr = m_backgroundSnapshotDpr;
        scene.snapshot.pixmap = &m_selectionBackgroundSnapshot;
        scene.snapshot.target = QRectF(QPointF(0, 0),
                                       QSizeF(m_selectionBackgroundSnapshot.width() / dpr,
                                              m_selectionBackgroundSnapshot.height() / dpr));
        addLassoSelectionOverlays(scene.viewportOverlays);
        addEraserCursorOverlay(scene.viewportOverlays);
        return;
    }

    // ========== Snapshot: object drag/resize (O4.1) ==========
    // Background without the selected objects, plus the objects where they are now.
    if ((m_isDraggingObjects || m_isResizingObject)
        && !m_objectDragBackgroundSnapshot.isNull()
        && !m_skipSelectedObjectRendering) {
        perfSample.setPath(ViewportPerfMonitor::FramePath::ObjectDrag);
        const qreal dpr = m_objectDragSnapshotDpr;
        scene.snapshot.pixmap = &m_objectDragBackgroundSnapshot;
        scene.snapshot.target = QRectF(QPointF(0, 0),
                                       QSizeF(m_objectDragBackgroundSnapshot.width() / dpr,
                                              m_objectDragBackgroundSnapshot.height() / dpr));
        addSelectedObjectsOverlays(scene.viewportOverlays);
        return;
    }

    // ========== Normal frame ==========
    // Only what is damaged: during stroke drawing the dirty region is small.
    scene.partial = (dirtyRect.width() < width() / 2 || dirtyRect.height() < height() / 2);

    if (!m_document) {
        scene.mode = CanvasScene::Mode::Empty;
        scene.emptyText = tr("No document loaded");
        return;
    }

    if (m_lassoSelection.isValid()) {
        scene.lassoExcludedIds = m_lassoSelection.getSelectedIds();
    }
    // Selected objects are left out while a drag background is captured (O4.1)
    if (m_skipSelectedObjectRendering) {
        scene.excludeSelectedObjects = true;
        for (InsertedObject* obj : m_selectedObjects) {
            if (obj) {
                scene.excludedObjectIds.insert(obj->id);
            }
            scene.excludedObjects.append(obj);
        }
    }

    if (m_document->isEdgeless()) {
        scene.mode = CanvasScene::Mode::Edgeless;
        buildEdgelessContainers(scene);
    } else {
        scene.mode = CanvasScene::Mode::Paged;
        buildPagedContainers(scene);
    }

    // In-progress stroke, from the incremental cache (Task 2.3)
    if (m_isDrawing && !m_currentStroke.points.isEmpty() && m_activeDrawingPage >= 0) {
        addLiveStroke(scene.liveStroke);
    }

    OverlayList& overlays = scene.viewportOverlays;

    // Straight line preview (Task 2.9)
    if (m_isDrawingStraightLine) {
        addStraightLinePreview(overlays);
    }

    // Lasso path while drawing, regular or eraser lasso (Task 2.10, P1:
    // incremental, O(1) per frame)
    if ((m_isDrawingLasso || m_isDrawingEraserLasso) && m_lassoPath.size() > 1) {
        addLassoPathOverlay(overlays);
    }

    // Lasso selection: selected strokes and box (Task 2.10.3). Left out while
    // its background snapshot is captured (P5).
    if (m_lassoSelection.isValid() && !m_skipSelectionRendering) {
        addLassoSelectionOverlays(overlays);
    }

    // Object selection: boxes, handles, hover (O2). Left out while its
    // background snapshot is captured (O4.1).
    if ((m_currentTool == ToolType::ObjectSelect || !m_selectedObjects.isEmpty())
        && !m_skipSelectedObjectRendering) {
        addObjectSelectionOverlays(overlays);
    }

    // Eraser cursor (Task 2.4); partial pen updates don't need it
    if (!m_isDrawing || !scene.partial) {
        addEraserCursorOverlay(overlays);
    }

    // Cross-document page-transfer drop indicator (Plan D2)
    if (scene.mode == CanvasScene::Mode::Paged
        && m_dropIndicatorActive && !m_dropIndicatorLine.isNull()) {
        QPen indicatorPen(QColor(0, 122, 255), 3.0);
        indicatorPen.setCosmetic(true);
        indicatorPen.setCapStyle(Qt::RoundCap);
        overlays << Overlay::line(m_dropIndicatorLine, indicatorPen);
    }
}

void DocumentViewport::buildPagedContainers(CanvasScene& scene)
{
    const qreal zoom = m_camera.zoom();
    const QPointF pan = m_camera.pan();
    const QRectF viewRect = visibleRect();

    m_camera.visibleContainers(m_containerScratch);
    for (CanvasContainer c : std::as_const(m_containerScratch)) {
        Page* page = m_document->page(c.pageIndex);
        if (!page) continue;

        // Partial updates only draw the pages the damage reaches
        if (scene.partial) {
            const QPointF pos = c.originDoc;
            const QRectF pageRectInViewport(
                (pos.x() - pan.x()) * zoom,
                (pos.y() - pan.y()) * zoom,
                page->size.width() * zoom,
                page->size.height() * zoom);
            if (!pageRectInViewport.intersects(scene.dirtyRect)) {
                continue;
            }
        }

        c.content = page;
        // A resident document's pages build caches as they are drawn; let
        // the residency service know which may hold one (O(visible))
        if (!m_document->isLazyLoadEnabled()) {
            m_residency.noteDisplayed(m_document->pageUuidAt(c.pageIndex));
        }
        SceneContainer sc;
        sc.container = c;
        sc.paperColor = paperColorForPage(page);

        // One tier and focus rect per page: its layers share size and origin
        sc.tier = chooseRenderTier(page->size, viewRect.translated(-c.originDoc), &sc.focusRect);

        if (m_lassoSelection.isValid() && m_lassoSelection.sourcePageIndex == c.pageIndex) {
            sc.lassoLayer = m_lassoSelection.sourceLayerIndex;
        }

        if (m_inlineEditSession.active
            && m_inlineEditSession.document == m_document
            && m_inlineEditSession.pageIndex == c.pageIndex) {
            sc.suppressedTextObjectId = m_inlineEditSession.objectId;
        }

        if (page->backgroundType == Page::BackgroundType::PDF) {
            planPdfBackground(sc);
        }

        sc.overlayBegin = scene.containerOverlays.size();
        if (m_currentTool == ToolType::Highlighter) {
            addTextSelectionOverlays(scene.containerOverlays, c.pageIndex);
        }
        addSearchMatchOverlays(scene.containerOverlays, c.pageIndex);
        sc.overlayEnd = scene.containerOverlays.size();

        scene.containers.append(std::move(sc));
    }
}

void DocumentViewport::buildEdgelessContainers(CanvasScene& scene)
{
    const qreal zoom = m_camera.zoom();

    // Confine the tile walk to the damaged area. Qt clips the rasterization
    // either way, but every visible tile's background pattern, stroke layers and
    // objects were still being walked and issued each frame - so a live stroke,
    // whose dirty rect is a few pixels across, paid for the whole viewport.
    // Widened slightly so rounding cannot drop a tile that just reaches in.
    const QRectF dirtyF(scene.dirtyRect);
    const qreal slack = 2.0 / zoom;
    const QRectF dirtyDoc = QRectF(viewportToDocument(dirtyF.topLeft()),
                                   viewportToDocument(dirtyF.bottomRight()))
                                .adjusted(-slack, -slack, slack, slack);
    const QRectF fullView = visibleRect();
    const QRectF viewRect = fullView.intersected(dirtyDoc);

    // Cross-tile strokes are split into per-tile segments, so a tile's strokes
    // stay near it: the margin covers thick strokes (CR-9) and objects, which
    // can extend past their tile (O1.5).
    const int objectMargin = m_document->maxObjectExtent();
    const int totalMargin = qMax(EDGELESS_STROKE_MARGIN, objectMargin);

    // An empty viewRect means nothing damaged intersects the canvas: no tiles,
    // while the overlays and the in-progress stroke still draw.
    m_containerScratch.clear();
    if (!viewRect.isEmpty()) {
        m_camera.visibleContainers(m_containerScratch,
                                   viewRect.adjusted(-totalMargin, -totalMargin,
                                                     totalMargin, totalMargin));
    }

    // Visible tile range: only these get a background (margin tiles are there
    // for strokes and objects that reach in)
    const int tileSize = Document::EDGELESS_TILE_SIZE;
    const int minVisibleTx = static_cast<int>(std::floor(viewRect.left() / tileSize));
    const int maxVisibleTx = static_cast<int>(std::floor(viewRect.right() / tileSize));
    const int minVisibleTy = static_cast<int>(std::floor(viewRect.top() / tileSize));
    const int maxVisibleTy = static_cast<int>(std::floor(viewRect.bottom() / tileSize));

    for (CanvasContainer c : std::as_const(m_containerScratch)) {
        // Existing tiles use their own settings; empty coordinates the defaults
        c.content = m_document->getTile(c.tile.first, c.tile.second);

        SceneContainer sc;
        sc.container = c;
        sc.drawBackground = c.tile.first >= minVisibleTx && c.tile.first <= maxVisibleTx
                         && c.tile.second >= minVisibleTy && c.tile.second <= maxVisibleTy;
        if (c.content) {
            sc.tier = chooseRenderTier(c.content->size, fullView.translated(-c.originDoc),
                                       &sc.focusRect);
        }
        if (m_inlineEditSession.active
            && m_inlineEditSession.document == m_document
            && m_inlineEditSession.tileCoord == c.tile) {
            sc.suppressedTextObjectId = m_inlineEditSession.objectId;
        }
        scene.containers.append(std::move(sc));
    }

    EdgelessSceneInfo& info = scene.edgeless;
    info.defaultBackgroundColor = m_document->defaultBackgroundColor;
    info.defaultBackgroundType = m_document->defaultBackgroundType;
    info.defaultGridColor = m_document->defaultGridColor;
    info.defaultGridSpacing = m_document->defaultGridSpacing;
    info.defaultLineSpacing = m_document->defaultLineSpacing;
    const auto& layers = m_document->edgelessLayers();
    info.layerVisible.reserve(static_cast<int>(layers.size()));
    for (const LayerDefinition& layer : layers) {
        info.layerVisible.append(layer.visible);
    }
    info.lassoLayer = m_edgelessActiveLayerIndex;
    info.objectCullRect = fullView.adjusted(-200, -200, 200, 200);

    // Document-space overlays. The text selection cache holds document-space
    // rects, so the view transform maps them; pageIndex -1 means edgeless.
    if (m_currentTool == ToolType::Highlighter) {
        addTextSelectionOverlays(scene.documentOverlays, -1);
    }
    addSearchMatchOverlaysEdgeless(scene.documentOverlays);
    if (m_showTileBoundaries) {
        addTileBoundaryOverlays(scene.documentOverlays, viewRect);
    }
}

void DocumentViewport::planPdfBackground(SceneContainer& sc)
{
    Page* page = sc.container.content;
    const int pageIndex = sc.container.pageIndex;

    PdfPageRef ref;
    qreal scale = 0.0;
    qreal deviceScale = 0.0;
    QRectF visible;
    if (!pdfPlanInputs(page, pageIndex, &ref, &scale, &visible, &deviceScale)) {
        return;  // not resolvable: page colour only
    }

    // Gesture snapshots only look up; while scrolling only the cheap base
    // image is requested; once settled, exact tiles and the prefetch ring.
    using Policy = PdfTileCache::RequestPolicy;
    const Policy policy = m_gesture.isActive() ? Policy::None
                        : isScrolling()        ? Policy::BaseOnly
                                               : Policy::Full;
    sc.pdfPlan = PdfTileCache::instance().planPage(
        pdfRequesterId(), ref, scale, pdfTileStyle(), visible, policy,
        std::abs(pageIndex - m_currentPageIndex), deviceScale);
    sc.pdfDeviceScale = deviceScale;
    sc.hasPdfPlan = true;
#ifdef SPEEDYNOTE_BENCH
    benchNotePdfCoverage(pageIndex, sc.pdfPlan, static_cast<int>(policy),
                         scale / PdfTileCache::baseScaleFor(ref.pageSizePt));
#endif
}

// ============================================================================
// Live stroke, straight line, lasso path
// ============================================================================

void DocumentViewport::addLiveStroke(LiveStroke& out)
{
    const int n = static_cast<int>(m_currentStroke.points.size());
    if (n < 1) return;

    // Paged mode needs a valid drawing page
    const bool isEdgeless = m_document && m_document->isEdgeless();
    if (!isEdgeless && m_activeDrawingPage < 0) return;

    // Rebuild after a resize or a transform change during drawing
    const qreal dpr = devicePixelRatioF();
    const QSize expectedSize(static_cast<int>(width() * dpr),
                             static_cast<int>(height() * dpr));
    if (m_liveStroke.needsReset(expectedSize, m_camera.zoom(), m_camera.pan())) {
        resetCurrentStrokeCache();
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
        snapOrigin = pagePosition(m_activeDrawingPage);
    }
    const qreal zoom = m_camera.zoom();
    const QPointF pan = m_camera.pan();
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

    m_liveStroke.update(m_currentStroke, toCache, rect());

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

void DocumentViewport::addStraightLinePreview(OverlayList& out) const
{
    QPointF vpStart, vpEnd;
    if (m_document && m_document->isEdgeless()) {
        // Edgeless: coordinates are in document space
        vpStart = documentToViewport(m_straightLineStart);
        vpEnd = documentToViewport(m_straightLinePreviewEnd);
    } else {
        // Paged: coordinates are in page-local space
        const QPointF pageOrigin = pagePosition(m_straightLinePageIndex);
        vpStart = documentToViewport(m_straightLineStart + pageOrigin);
        vpEnd = documentToViewport(m_straightLinePreviewEnd + pageOrigin);
    }

    // Current tool's color and thickness
    const QColor previewColor = (m_currentTool == ToolType::Marker) ? m_markerColor : m_penColor;
    const qreal previewThickness =
        (m_currentTool == ToolType::Marker) ? m_markerThickness : m_penThickness;

    out << Overlay::line(QLineF(vpStart, vpEnd),
                         QPen(previewColor, previewThickness * m_camera.zoom(),
                              Qt::SolidLine, Qt::RoundCap));
}

void DocumentViewport::addLassoPathOverlay(OverlayList& out)
{
    // Zoom or pan changed: the cached segments are in stale viewport pixels
    if (m_lassoPathCache.needsReset(m_camera.zoom(), m_camera.pan())) {
        resetLassoPathCache();
    }

    const bool isEdgeless = m_document && m_document->isEdgeless();
    QPointF pageOrigin;
    if (!isEdgeless) {
        const int srcPage = m_isDrawingEraserLasso ? m_eraserLassoPageIndex
                                                   : m_lassoSelection.sourcePageIndex;
        if (srcPage >= 0)
            pageOrigin = pagePosition(srcPage);
    }
    m_lassoPathCache.update(m_lassoPath, [&](const QPointF& pt) {
        return isEdgeless ? documentToViewport(pt) : documentToViewport(pt + pageOrigin);
    });

    out << Overlay::pixmapAt(&m_lassoPathCache.pixmap(), QPointF(0, 0), true, false);
}

// ============================================================================
// Lasso selection
// ============================================================================

void DocumentViewport::addLassoSelectionOverlays(OverlayList& out)
{
    if (!m_lassoSelection.isValid()) {
        return;
    }

    // P3: rebuild the cache when dirty or the zoom changed
    if (m_selectionCacheDirty || !qFuzzyCompare(m_selectionCacheZoom, m_camera.zoom())) {
        rebuildSelectionCache();
    }

    const bool edgeless = m_document->isEdgeless();
    const QTransform selectionTransform = buildSelectionTransform();
    const QPointF pageOrigin = edgeless ? QPointF()
                                        : pagePosition(m_lassoSelection.sourcePageIndex);
    auto docToViewport = [&](const QPointF& pt) {
        return edgeless ? documentToViewport(pt) : documentToViewport(pt + pageOrigin);
    };

    if (!m_selectionStrokeCache.isNull()) {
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

        const qreal zoom = m_camera.zoom();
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
        // Very large selection: draw the transformed strokes directly
        OverlayItem strokes;
        strokes.kind = OverlayItem::Kind::Strokes;
        strokes.antialias = true;
        strokes.strokes.reserve(m_lassoSelection.selectedStrokes.size());
        for (const VectorStroke& stroke : m_lassoSelection.selectedStrokes) {
            VectorStroke transformedStroke;
            transformedStroke.id = stroke.id;
            transformedStroke.color = stroke.color;
            transformedStroke.baseThickness = stroke.baseThickness;
            for (const StrokePoint& pt : stroke.points) {
                StrokePoint tPt;
                tPt.pos = selectionTransform.map(pt.pos);
                tPt.pressure = pt.pressure;
                transformedStroke.points.append(tPt);
            }
            transformedStroke.updateBoundingBox();
            strokes.strokes.append(std::move(transformedStroke));
        }
        const qreal zoom = m_camera.zoom();
        strokes.transform.translate(-m_camera.pan().x() * zoom, -m_camera.pan().y() * zoom);
        strokes.transform.scale(zoom, zoom);
        if (!edgeless) {
            strokes.transform.translate(pageOrigin.x(), pageOrigin.y());
        }
        out << strokes;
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
        const qreal halfSize = HANDLE_VISUAL_SIZE / 2.0;
        for (int i = 0; i < 8; ++i) {
            const QPointF vpPos = toViewport(handlePositions[i]);
            out << Overlay::rect(QRectF(vpPos.x() - halfSize, vpPos.y() - halfSize,
                                        HANDLE_VISUAL_SIZE, HANDLE_VISUAL_SIZE),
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

// ============================================================================
// Object selection
// ============================================================================

void DocumentViewport::addObjectSelectionOverlays(OverlayList& out)
{
    if (!m_document) return;

    // Object bounds as a viewport polygon, rotated in viewport space (the same
    // approach objectHandleAtPoint hit-tests with)
    auto objectToViewportPolygon = [&](InsertedObject* obj) -> QPolygonF {
        if (!obj) return QPolygonF();
        const QRectF vpRect = objectBoundsInViewport(obj);
        if (vpRect.isEmpty()) return QPolygonF();
        const QPointF vpCenter = vpRect.center();
        QPolygonF vpCorners;
        vpCorners << rotatePoint(vpRect.topLeft(), vpCenter, obj->rotation)
                  << rotatePoint(vpRect.topRight(), vpCenter, obj->rotation)
                  << rotatePoint(vpRect.bottomRight(), vpCenter, obj->rotation)
                  << rotatePoint(vpRect.bottomLeft(), vpCenter, obj->rotation);
        return vpCorners;
    };

    // ===== Hover highlight =====
    if (m_hoveredObject && !m_selectedObjects.contains(m_hoveredObject)) {
        const QPolygonF hoverPoly = objectToViewportPolygon(m_hoveredObject);
        if (!hoverPoly.isEmpty()) {
            // Light blue semi-transparent highlight
            out << Overlay::polygon(hoverPoly, QPen(QColor(0, 120, 215), 2),
                                    QColor(0, 120, 215, 30));
        }
    }

    // ===== Rubber band for text box creation (2C) =====
    if (m_isCreatingTextBox) {
        const QRectF rubberBand = proposedTextBoxCreationRectInViewport();
        QPen rbPenWhite(Qt::white, 1, Qt::DashLine);
        rbPenWhite.setCosmetic(true);
        QPen rbPenBlack(Qt::black, 1, Qt::DashLine);
        rbPenBlack.setCosmetic(true);
        rbPenBlack.setDashOffset(4);
        out << Overlay::rect(rubberBand, rbPenWhite, QColor(0, 120, 215, 30));
        out << Overlay::rect(rubberBand, rbPenBlack, QColor(0, 120, 215, 30));
    }

    // ===== Geometry feedback message =====
    if (!m_objectGeometryFeedbackText.isEmpty()) {
        // The painter's own font: the widget's, resolved for this widget
        QFont feedbackFont(font(), this);
        feedbackFont.setBold(true);
        const QFontMetricsF metrics(feedbackFont);
        const QSizeF textSize(
            metrics.horizontalAdvance(m_objectGeometryFeedbackText) + 20.0,
            metrics.height() + 12.0);
        QPointF topLeft(
            m_objectGeometryFeedbackAnchor.left(),
            m_objectGeometryFeedbackAnchor.bottom() + 8.0);
        topLeft.setX(qBound<qreal>(
            6.0, topLeft.x(), qMax<qreal>(6.0, width() - textSize.width() - 6.0)));
        topLeft.setY(qBound<qreal>(
            6.0, topLeft.y(), qMax<qreal>(6.0, height() - textSize.height() - 6.0)));
        const QRectF messageRect(topLeft, textSize);

        OverlayItem box;
        box.kind = OverlayItem::Kind::RoundedRect;
        box.rect = messageRect;
        box.radiusX = 5.0;
        box.radiusY = 5.0;
        box.pen = QPen(QColor(180, 40, 40), 1.0);
        box.brush = QColor(120, 20, 20, 220);
        out << box;

        OverlayItem text;
        text.kind = OverlayItem::Kind::Text;
        text.rect = messageRect.adjusted(10.0, 6.0, -10.0, -6.0);
        text.textFlags = Qt::AlignCenter;
        text.text = m_objectGeometryFeedbackText;
        text.font = feedbackFont;
        text.pen = QPen(Qt::white);
        out << text;
    }

    // ===== Selection boxes =====
    if (m_selectedObjects.isEmpty()) {
        return;
    }

    // Static dash pattern, white under black for any background
    QPen blackPen(Qt::black, 1, Qt::DashLine);
    blackPen.setDashOffset(0);
    QPen whitePen(Qt::white, 1, Qt::DashLine);
    whitePen.setDashOffset(4);

    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        if (m_inlineEditSession.active
            && obj->id == m_inlineEditSession.objectId)
            continue;

        const QPolygonF vpPoly = objectToViewportPolygon(obj);
        if (vpPoly.isEmpty()) continue;

        out << Overlay::polygon(vpPoly, whitePen, Qt::NoBrush);
        out << Overlay::polygon(vpPoly, blackPen, Qt::NoBrush);
    }

    // ===== Handles for a single selection =====
    if (m_selectedObjects.size() != 1) {
        return;
    }
    InsertedObject* obj = m_selectedObjects.first();
    // Annotations are neither resizable nor rotatable (see objectHandleAtPoint),
    // so handles would advertise gestures that do nothing; the dashed outline
    // still marks the selection.
    if (!obj || obj->type() == QLatin1String("link")) {
        return;
    }
    if (m_inlineEditSession.active && obj->id == m_inlineEditSession.objectId) {
        return;
    }

    // Axis-aligned viewport bounds, consistent with objectHandleAtPoint
    const QRectF vpRect = objectBoundsInViewport(obj);
    if (vpRect.isEmpty()) {
        return;
    }
    const QPointF vpCenter = vpRect.center();

    // 8 scale handles + 1 rotation, rotated in viewport space
    QVector<QPointF> handles;
    handles << rotatePoint(vpRect.topLeft(), vpCenter, obj->rotation);                             // 0: TopLeft
    handles << rotatePoint(QPointF(vpRect.center().x(), vpRect.top()), vpCenter, obj->rotation);   // 1: Top
    handles << rotatePoint(vpRect.topRight(), vpCenter, obj->rotation);                            // 2: TopRight
    handles << rotatePoint(QPointF(vpRect.left(), vpRect.center().y()), vpCenter, obj->rotation);  // 3: Left
    handles << rotatePoint(QPointF(vpRect.right(), vpRect.center().y()), vpCenter, obj->rotation); // 4: Right
    handles << rotatePoint(vpRect.bottomLeft(), vpCenter, obj->rotation);                          // 5: BottomLeft
    handles << rotatePoint(QPointF(vpRect.center().x(), vpRect.bottom()), vpCenter, obj->rotation);// 6: Bottom
    handles << rotatePoint(vpRect.bottomRight(), vpCenter, obj->rotation);                         // 7: BottomRight

    // Rotation handle: offset from top center in the rotated direction
    const QPointF topCenter = handles[1];
    const qreal rad = qDegreesToRadians(obj->rotation);
    const QPointF rotateOffset(ROTATE_HANDLE_OFFSET * qSin(rad),
                               -ROTATE_HANDLE_OFFSET * qCos(rad));
    const QPointF rotatePos = topCenter + rotateOffset;

    // Scale handles: squares rotated with the object. User text boxes only
    // expose the left/right width handles.
    const QPen handlePen(Qt::black, 1);
    const qreal halfSize = HANDLE_VISUAL_SIZE / 2.0;
    const bool userTextBox = obj->type() == QLatin1String("textbox");
    for (int i = 0; i < 8; ++i) {
        if (userTextBox && i != 3 && i != 4)
            continue;
        OverlayItem handle = Overlay::rect(
            QRectF(-halfSize, -halfSize, HANDLE_VISUAL_SIZE, HANDLE_VISUAL_SIZE),
            handlePen, Qt::white);
        handle.transform.translate(handles[i].x(), handles[i].y());
        handle.transform.rotate(obj->rotation);
        out << handle;
    }

    // Rotation handle (circle) with its connecting line
    out << Overlay::line(QLineF(topCenter, rotatePos), handlePen);
    out << Overlay::ellipse(rotatePos, halfSize, halfSize, handlePen, Qt::white);
}

void DocumentViewport::addSelectedObjectsOverlays(OverlayList& out)
{
    if (!m_dragObjectRenderedCache.isNull() && m_selectedObjects.size() == 1) {
        // O4.1.2: the pre-rendered object, mapped onto its current (rotated)
        // outline with quadToQuad, like the lasso selection cache
        InsertedObject* obj = m_selectedObjects.first();
        if (obj) {
            // Cached page/tile location: no searching during the drag
            QPointF docOrigin;
            if (m_document->isEdgeless()) {
                docOrigin = QPointF(m_dragObjectTileCoord.first * Document::EDGELESS_TILE_SIZE,
                                    m_dragObjectTileCoord.second * Document::EDGELESS_TILE_SIZE);
            } else {
                docOrigin = pagePosition(m_dragObjectPageIndex);
            }

            const QPointF docPos = docOrigin + obj->position;
            const QSizeF currentSize = obj->size;  // may have changed during resize
            const QPointF docCenter = docPos + QPointF(currentSize.width() / 2.0,
                                                       currentSize.height() / 2.0);
            const qreal rotation = obj->rotation;
            QPolygonF docCorners;
            docCorners << rotatePoint(docPos, docCenter, rotation)
                       << rotatePoint(docPos + QPointF(currentSize.width(), 0), docCenter, rotation)
                       << rotatePoint(docPos + QPointF(currentSize.width(), currentSize.height()), docCenter, rotation)
                       << rotatePoint(docPos + QPointF(0, currentSize.height()), docCenter, rotation);
            QPolygonF vpCorners;
            for (const QPointF& pt : docCorners) {
                vpCorners << documentToViewport(pt);
            }

            // The cache holds the object at its original size at this zoom
            const qreal cacheDpr = m_dragObjectRenderedCache.devicePixelRatio();
            const QSizeF cacheLogicalSize(m_dragObjectRenderedCache.width() / cacheDpr,
                                          m_dragObjectRenderedCache.height() / cacheDpr);
            QPolygonF sourceRect;
            sourceRect << QPointF(0, 0)
                       << QPointF(cacheLogicalSize.width(), 0)
                       << QPointF(cacheLogicalSize.width(), cacheLogicalSize.height())
                       << QPointF(0, cacheLogicalSize.height());

            QTransform blitTransform;
            if (QTransform::quadToQuad(sourceRect, vpCorners, blitTransform)) {
                OverlayItem blit = Overlay::pixmapAt(&m_dragObjectRenderedCache, QPointF(0, 0),
                                                     false, true);
                blit.transform = blitTransform;
                out << blit;
            } else {
                // Simple draw at the viewport position (shouldn't normally happen)
                out << Overlay::pixmapAt(&m_dragObjectRenderedCache,
                                         documentToViewport(docPos).toPoint(), false, false);
            }
        }
    } else {
        // Multi-selection or no cache: the objects themselves
        if (m_selectedObjects.isEmpty()) return;

        for (InsertedObject* obj : m_selectedObjects) {
            if (!obj || !obj->visible) continue;

            // BF.4: the page/tile ORIGIN only; render() applies obj->position
            QPointF origin;
            if (m_document->isEdgeless()) {
                for (const auto& coord : m_document->allLoadedTileCoords()) {
                    Page* tile = m_document->getTile(coord.first, coord.second);
                    if (!tile) continue;
                    for (const auto& tileObj : tile->objects) {
                        if (tileObj.get() == obj) {
                            origin = QPointF(coord.first * Document::EDGELESS_TILE_SIZE,
                                             coord.second * Document::EDGELESS_TILE_SIZE);
                            break;
                        }
                    }
                }
            } else {
                // Loaded pages only: selected objects are on loaded pages, and
                // this must not trigger lazy loading
                for (int i : m_document->loadedPageIndices()) {
                    Page* page = m_document->page(i);  // Already loaded, no disk I/O
                    if (!page) continue;
                    for (const auto& pageObj : page->objects) {
                        if (pageObj.get() == obj) {
                            origin = pagePosition(i);
                            break;
                        }
                    }
                }
            }

            const QPointF viewportOrigin = documentToViewport(origin);
            OverlayItem item;
            item.kind = OverlayItem::Kind::Object;
            item.object = obj;
            item.antialias = true;
            item.smoothPixmaps = true;
            item.transform.translate(viewportOrigin.x(), viewportOrigin.y());
            item.transform.scale(m_camera.zoom(), m_camera.zoom());
            out << item;
        }
    }

    // Also the selection handles
    addObjectSelectionOverlays(out);
}

// ============================================================================
// Eraser cursor, text selection, search matches, tile grid
// ============================================================================

void DocumentViewport::addEraserCursorOverlay(OverlayList& out) const
{
    // Selected eraser tool or active hardware eraser, in the disc modes only
    // (lasso mode shows the lasso path). Partial mode draws the same circle:
    // its reach is the same disc, only the amount removed differs.
    const bool showCursor = (m_input.effectiveTool() == ToolType::Eraser)
                            && eraserModeUsesDisc(m_eraserMode);
    if (!showCursor) {
        return;
    }

    // Only while the pointer is inside the viewport (enter/leave tracking), so
    // the cursor does not linger after the pen leaves
    if (!m_pointerInViewport) {
        return;
    }
    // Defensive, in case enterEvent was missed
    if (!rect().contains(m_input.lastPointerPos().toPoint())) {
        return;
    }

    // The radius comes from the helper hit testing uses, so the circle is the
    // eraser disc itself: whole-stroke mode removes a stroke once the disc
    // touches its drawn outline (VectorStroke::containsPoint()), partial mode
    // cuts what the disc covers of the centre line (subtractEraserSweep()).
    const qreal screenRadius = eraserRadiusViewportPixels();
    out << Overlay::ellipse(m_input.lastPointerPos(), screenRadius, screenRadius,
                            QPen(Qt::gray, 1, Qt::DashLine), Qt::NoBrush, false);
}

void DocumentViewport::addTextSelectionOverlays(OverlayList& out, int pageIndex) const
{
    // A selection, or one being made
    if (m_textSelection.highlightRects.isEmpty() && !m_textSelection.isSelecting) {
        return;
    }

    // Edgeless selections use document coordinates and span tiles, so the
    // page match is skipped; paged, only the selection's own page draws it.
    const bool edgelessRender = (pageIndex < 0);
    if (!edgelessRender && m_textSelection.pageIndex != pageIndex) {
        return;
    }

    // Windows selection blue with transparency
    const QColor selectionColor(0, 120, 215, 100);

    // PDF-source rects are in PDF coordinates (scaled), OCR-source rects in
    // page coordinates (as they are)
    const bool ocrSelection = (m_textSelection.source == TextSelection::Source::Ocr);
    auto toPageRect = [ocrSelection](const QRectF& rect) {
        if (ocrSelection) {
            return rect;
        }
        return QRectF(rect.x() * PDF_TO_PAGE_SCALE, rect.y() * PDF_TO_PAGE_SCALE,
                      rect.width() * PDF_TO_PAGE_SCALE,
                      rect.height() * PDF_TO_PAGE_SCALE);
    };

    for (const QRectF& rect : m_textSelection.highlightRects) {
        out << Overlay::rect(toPageRect(rect), Qt::NoPen, selectionColor);
    }

    // Adjust mode: carets at both ends, so it is obvious which edges a tap can
    // move. The rects come in reading order, so the first rect's left edge is
    // the start and the last rect's right edge the end.
    if (m_adjustSession.active && !m_textSelection.highlightRects.isEmpty()) {
        const QRectF startRect = toPageRect(m_textSelection.highlightRects.first());
        const QRectF endRect = toPageRect(m_textSelection.highlightRects.last());

        QPen caretPen(QColor(0, 90, 190));
        // Constant on-screen thickness: the painter carries the page transform
        caretPen.setWidthF(m_camera.zoom() > 0.0 ? 2.0 / m_camera.zoom() : 2.0);
        caretPen.setCapStyle(Qt::FlatCap);
        out << Overlay::line(QLineF(startRect.topLeft(), startRect.bottomLeft()), caretPen);
        out << Overlay::line(QLineF(endRect.topRight(), endRect.bottomRight()), caretPen);
    }
}

void DocumentViewport::addSearchMatchOverlays(OverlayList& out, int pageIndex) const
{
    if (m_searchMatches.isEmpty() || m_searchMatchPageIndex != pageIndex) {
        return;
    }

    for (int i = 0; i < m_searchMatches.size(); ++i) {
        const PdfSearchMatch& match = m_searchMatches[i];
        // Orange for the current match, yellow for the others
        const QColor fillColor = (i == m_currentSearchMatchIndex)
            ? m_searchHighlightCurrent
            : m_searchHighlightOther;

        QRectF pageRect;
        if (match.source == PdfSearchMatch::PdfText) {
            // PDF coords (72 DPI) -> page coords (96 DPI)
            const QRectF& r = match.boundingRect;
            pageRect = QRectF(r.x() * PDF_TO_PAGE_SCALE, r.y() * PDF_TO_PAGE_SCALE,
                              r.width() * PDF_TO_PAGE_SCALE, r.height() * PDF_TO_PAGE_SCALE);
        } else {
            // OcrText: already in page coords (96 DPI)
            pageRect = match.boundingRect;
        }
        out << Overlay::rect(pageRect, Qt::NoPen, fillColor);
    }
}

void DocumentViewport::addSearchMatchOverlaysEdgeless(OverlayList& out) const
{
    if (m_searchMatches.isEmpty()) return;

    const int tileSize = Document::EDGELESS_TILE_SIZE;
    for (int i = 0; i < m_searchMatches.size(); ++i) {
        const PdfSearchMatch& match = m_searchMatches[i];
        if (match.source != PdfSearchMatch::OcrTextTile
            && match.source != PdfSearchMatch::TextBoxObjTile) continue;

        const QColor fillColor = (i == m_currentSearchMatchIndex)
            ? m_searchHighlightCurrent
            : m_searchHighlightOther;

        // Tile-local rect to document coordinates
        const QRectF docRect(
            static_cast<qreal>(match.tileX) * tileSize + match.boundingRect.x(),
            static_cast<qreal>(match.tileY) * tileSize + match.boundingRect.y(),
            match.boundingRect.width(),
            match.boundingRect.height());
        out << Overlay::rect(docRect, Qt::NoPen, fillColor);
    }
}

void DocumentViewport::addTileBoundaryOverlays(OverlayList& out, const QRectF& viewRect) const
{
    const int tileSize = Document::EDGELESS_TILE_SIZE;
    const qreal zoom = m_camera.zoom();

    const int minTx = static_cast<int>(std::floor(viewRect.left() / tileSize));
    const int maxTx = static_cast<int>(std::ceil(viewRect.right() / tileSize));
    const int minTy = static_cast<int>(std::floor(viewRect.top() / tileSize));
    const int maxTy = static_cast<int>(std::ceil(viewRect.bottom() / tileSize));

    // Semi-transparent dashed lines
    const QPen gridPen(QColor(100, 100, 100, 100), 1.0 / zoom, Qt::DashLine);
    for (int tx = minTx; tx <= maxTx; ++tx) {
        const qreal x = tx * tileSize;
        out << Overlay::line(QLineF(QPointF(x, viewRect.top()), QPointF(x, viewRect.bottom())),
                             gridPen);
    }
    for (int ty = minTy; ty <= maxTy; ++ty) {
        const qreal y = ty * tileSize;
        out << Overlay::line(QLineF(QPointF(viewRect.left(), y), QPointF(viewRect.right(), y)),
                             gridPen);
    }

    // Origin marker (tile 0,0 corner)
    if (viewRect.contains(QPointF(0, 0))) {
        const QPen originPen(QColor(255, 100, 100), 2.0 / zoom);
        out << Overlay::line(QLineF(QPointF(-20 / zoom, 0), QPointF(20 / zoom, 0)), originPen);
        out << Overlay::line(QLineF(QPointF(0, -20 / zoom), QPointF(0, 20 / zoom)), originPen);
    }
}
