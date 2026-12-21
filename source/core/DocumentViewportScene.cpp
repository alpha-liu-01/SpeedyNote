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
#include "../viewport/tools/EraserController.h"
#include "../viewport/tools/LassoController.h"
#include "../viewport/tools/ObjectSelectController.h"
#include "../viewport/tools/PenController.h"

#include <cmath>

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
    // Background without the selection, plus the transformed selection.
    if (m_lassoTool->contributeSnapshotFrame(scene.snapshot, scene.viewportOverlays)) {
        perfSample.setPath(ViewportPerfMonitor::FramePath::SelectionTransform);
        m_eraserTool->contributeOverlays(scene.viewportOverlays, ToolController::OverlaySlot::Cursor);
        return;
    }

    // ========== Snapshot: object drag/resize (O4.1) ==========
    // Background without the selected objects, plus the objects where they are now.
    if (m_objectTool->contributeSnapshotFrame(scene.snapshot, scene.viewportOverlays)) {
        perfSample.setPath(ViewportPerfMonitor::FramePath::ObjectDrag);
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

    if (m_lassoTool->hasSelection()) {
        scene.lassoExcludedIds = m_lassoTool->selection().getSelectedIds();
    }
    // Selected objects are left out while a drag background is captured (O4.1)
    m_objectTool->contributeSceneExclusions(scene);

    if (m_document->isEdgeless()) {
        scene.mode = CanvasScene::Mode::Edgeless;
        buildEdgelessContainers(scene);
    } else {
        scene.mode = CanvasScene::Mode::Paged;
        buildPagedContainers(scene);
    }

    // In-progress stroke, from the incremental cache (Task 2.3)
    for (ToolController* controller : overlayControllers()) {
        if (controller->contributeLiveStroke(scene.liveStroke)) {
            break;
        }
    }

    // Tool overlays, slot by slot (R1 Phase 4). Partial pen updates skip the
    // cursor slot: the eraser cursor is not part of a pen stroke's damage.
    using Slot = ToolController::OverlaySlot;
    const bool skipCursor = m_penTool->isDrawing() && scene.partial;
    for (Slot slot : {Slot::BelowSelection, Slot::Selection, Slot::Cursor}) {
        if (slot == Slot::Cursor && skipCursor) {
            continue;
        }
        for (ToolController* controller : overlayControllers()) {
            controller->contributeOverlays(scene.viewportOverlays, slot);
        }
    }

    OverlayList& overlays = scene.viewportOverlays;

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

        if (const auto& lasso = m_lassoTool->selection();
            lasso.isValid() && lasso.sourcePageIndex == c.pageIndex) {
            sc.lassoLayer = lasso.sourceLayerIndex;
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
// Eraser cursor, text selection, search matches, tile grid
// ============================================================================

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
