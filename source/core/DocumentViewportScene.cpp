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
#include "../viewport/CanvasMap.h"
#include "../viewport/OverlayCaches.h"
#include "../viewport/tools/EraserController.h"
#include "../viewport/tools/LassoController.h"
#include "../viewport/tools/ObjectSelectController.h"
#include "../viewport/tools/TextBoxController.h"
#include "../viewport/tools/HighlighterController.h"
#include "../viewport/tools/PenController.h"

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>
#include <vector>

// ============================================================================
// Scene build
// ============================================================================

void DocumentViewport::buildScene(CanvasScene& scene, const QRect& dirtyRect,
                                  ViewportPerfMonitor::FrameSampler& perfSample)
{
    scene.viewportRect = rect();
    scene.dirtyRect = dirtyRect;
    scene.zoom = m_camera.zoom();
    scene.severalViews = m_session && m_session->hasSeveralViews();
    scene.layersShown = m_layersShown;
    scene.pan = m_camera.pan();
    scene.devicePixelRatio = devicePixelRatioF();
    scene.backgroundColor = m_backgroundColor;
    scene.darkMode = darkMode();
    noteLook();
    scene.font = m_host.canvasFont();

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
            if (!m_gesture.besideFrame.isNull()) {
                scene.snapshot.beside = &m_gesture.besideFrame;
                scene.snapshot.besideAt =
                    (m_gesture.besidePan - m_gesture.view.targetPan) * m_camera.zoom();
            }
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

    if (isMap()) {
        scene.mode = CanvasScene::Mode::Map;
        if (!buildMap(scene, visibleRect(), m_camera.zoom())) {
            addTilesToMap(scene);
            // Also if nothing else happens: it counts the frames
            QMetaObject::invokeMethod(this, [this] { update(); }, Qt::QueuedConnection);
        }
    } else if (m_document->isEdgeless()) {
        scene.mode = CanvasScene::Mode::Edgeless;
        buildEdgelessContainers(scene);
        prepareMap(scene);
    } else {
        scene.mode = CanvasScene::Mode::Paged;
        buildPagedContainers(scene);
    }
    m_builtZoom = m_camera.zoom();

    // In-progress stroke, from the incremental cache (Task 2.3)
    for (ToolController* controller : overlayControllers()) {
        if (controller->contributeLiveStroke(scene.liveStroke)) {
            break;
        }
    }

    // Tool overlays, slot by slot (R1 Phase 4). Partial pen updates skip the
    // cursor slot: the eraser cursor is not part of a pen stroke's damage.
    contributeAddPageButton(scene.viewportOverlays);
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
}

void DocumentViewport::buildPagedContainers(CanvasScene& scene)
{
    const qreal zoom = m_camera.zoom();
    const QPointF pan = m_camera.pan();
    const QRectF viewRect = visibleRect();

    QVector<ContainerRequest> missing;

    m_camera.visibleContainers(m_containerScratch);
    for (CanvasContainer c : std::as_const(m_containerScratch)) {
        if (m_loader && m_document->pageNeedsFile(c.pageIndex)) {
            missing.append(m_document->pageRequest(c.pageIndex));
            SceneContainer sc;
            sc.container = c;
            sc.pendingSize = m_document->pageSizeAt(c.pageIndex);
            sc.look = lookOf(c.pageIndex, {});
            sc.paperColor = m_document->isPdfPageAt(c.pageIndex) ? pdfPaperColor()
                : sc.look.turned ? DarkPaper::paper(m_document->defaultBackgroundColor) : m_document->defaultBackgroundColor;
            scene.containers.append(std::move(sc));
            if (m_document->pageReadable(c.pageIndex) == Document::Readable::Yes) {
                ++scene.pendingContainers;
            } else {
                addUnreadableNotice(scene.viewportOverlays, c);
            }
            continue;
        }
        Page* page = m_document->page(c.pageIndex);
        if (!page) {
            addUnreadableNotice(scene.viewportOverlays, c);
            continue;
        }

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
        sc.look = lookOfPage(page);
        sc.paperColor = paperColorForPage(page);

        // One tier and focus rect per page: its layers share size and origin
        sc.tier = chooseRenderTier(page->size, viewRect.translated(-c.originDoc), &sc.focusRect);

        if (const auto& lasso = m_lassoTool->selection();
            lasso.isValid() && lasso.sourcePageIndex == c.pageIndex) {
            sc.lassoLayer = lasso.sourceLayerIndex;
        }

        sc.suppressedTextObjectId = m_textBoxes->editedObjectOnPage(m_document, c.pageIndex);

        if (page->backgroundType == Page::BackgroundType::PDF) {
            planPdfBackground(scene, sc);
        }

        sc.overlayBegin = scene.containerOverlays.size();
        m_highlighter->addTextSelectionOverlays(scene.containerOverlays, c.pageIndex);
        addSearchMatchOverlays(scene.containerOverlays, c.pageIndex);
        sc.overlayEnd = scene.containerOverlays.size();

        scene.containers.append(std::move(sc));
    }
    loadAhead(scene, std::move(missing));
}

bool DocumentViewport::buildMap(CanvasScene& scene, const QRectF& view, qreal zoom)
{
    if (!m_map) {
        m_map = std::make_unique<CanvasMap>([this] { update(); });
        m_map->setDocument(m_document);
    }
    CanvasMap::Look look;
    look.mode = darkMode();
    look.paper = lookOfPage(nullptr).turned ? DarkPaper::paper(m_document->defaultBackgroundColor) : m_document->defaultBackgroundColor;
    for (const LayerDefinition& layer : m_document->edgelessLayers()) {
        look.layers.append({layer.id, layer.opacity, showsLayer(layer)});
    }
    const bool whole = m_map->show(scene, view, zoom * devicePixelRatioF(), look);
    if (!isMap()) {
        return whole;
    }
    addSearchMatchOverlaysEdgeless(scene.documentOverlays);
    if (m_loader) {
        m_loader->want(m_document, {});
    }
    m_lastView = visibleRect();
    return whole;
}

void DocumentViewport::addTilesToMap(CanvasScene& scene)
{
    constexpr qreal kFarthest = 4.0;  // times nearZoom(): beyond it, hardly any is loaded
    constexpr int kMostDrawn = 64;
    if (m_camera.zoom() * kFarthest < nearZoom()) {
        return;
    }
    QVector<QRectF> pictures;
    for (const MapScene::Piece& piece : std::as_const(scene.map.pieces)) {
        if (piece.settled) {
            pictures.append(piece.area);
        }
    }
    const QRectF view = visibleRect();
    const qreal size = Document::EDGELESS_TILE_SIZE;
    QVector<SceneContainer> tiles;
    QVector<QRectF> unread;
    for (const Document::TileCoord& tile : m_document->tilesInRect(view)) {
        const QRectF area(tile.first * size, tile.second * size, size, size);
        const bool isDrawn = std::any_of(pictures.cbegin(), pictures.cend(), [&](const QRectF& p) { return p.contains(area); });
        if (!m_document->isTileLoaded(tile)) {
            if (!isDrawn && m_document->tileExistsOnDisk(tile)) {
                unread.append(area);
            }
            continue;
        }
        if (isDrawn && m_document->tileReach(tile).isNull()) {
            continue;
        }
        SceneContainer sc;
        sc.container = CanvasContainer::ofTile(tile);
        sc.container.content = m_document->getTile(tile.first, tile.second);
        sc.drawBackground = !isDrawn;
        sc.look = lookOfPage(sc.container.content);
        sc.paperColor = paperColorForPage(sc.container.content);
        sc.tier = chooseRenderTier(sc.container.content->size, view.translated(-sc.container.originDoc), &sc.focusRect);
        tiles.append(std::move(sc));
    }
    if (tiles.isEmpty() || tiles.size() > kMostDrawn) {
        return;
    }
    std::sort(tiles.begin(), tiles.end(), [](const SceneContainer& a, const SceneContainer& b) {
        return Document::inDrawingOrder(a.container.tile, b.container.tile);
    });
    scene.mode = CanvasScene::Mode::Edgeless;
    scene.map.withTiles = true;
    scene.containers = std::move(tiles);
    for (const MapScene::Piece& piece : std::as_const(scene.map.pieces)) {
        if (!piece.settled) {
            scene.upcomingPdf.append(piece.picture);  // so that it is there when it is needed
        }
    }
    // One from before is better than nothing, but not below the tile itself
    scene.map.pieces.removeIf([&](const MapScene::Piece& piece) {
        return !piece.settled && std::none_of(unread.cbegin(), unread.cend(), [&](const QRectF& r) { return piece.area.contains(r); });
    });
    scene.edgeless.defaultBackgroundColor = scene.map.paper;
    for (const LayerDefinition& layer : m_document->edgelessLayers()) {
        scene.edgeless.layerVisible.append(showsLayer(layer));
    }
    scene.edgeless.lassoLayer = m_edgelessActiveLayerIndex;
    scene.edgeless.objectCullRect = view.adjusted(-200, -200, 200, 200);
}

void DocumentViewport::prepareMap(CanvasScene& scene)
{
    constexpr qreal kSoon = 1.6;
    const qreal edge = nearZoom();
    if (m_camera.zoom() >= m_builtZoom || m_camera.zoom() > kSoon * edge) {
        return;
    }
    const QSizeF size = QSizeF(width(), height()) / edge;
    CanvasScene soon;
    buildMap(soon, QRectF(visibleRect().center() - QPointF(size.width(), size.height()) / 2.0, size), 0.95 * edge);
    for (const MapScene::Piece& piece : std::as_const(soon.map.pieces)) {
        scene.upcomingPdf.append(piece.picture);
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

    // Every tile has the strokes that are seen in it, except for their thickness:
    // that is what the margin is for. Objects may belong to a tile far away.
    m_objectTool->noteChangingObjects();

    // An empty viewRect means nothing damaged intersects the canvas: no tiles,
    // while the overlays and the in-progress stroke still draw.
    m_containerScratch.clear();
    QVector<CanvasContainer> containers;
    if (!viewRect.isEmpty()) {
        m_camera.visibleContainers(m_containerScratch,
                                   viewRect.adjusted(-EDGELESS_STROKE_MARGIN, -EDGELESS_STROKE_MARGIN,
                                                     EDGELESS_STROKE_MARGIN, EDGELESS_STROKE_MARGIN));
        containers = m_containerScratch;
        const auto reaching = m_document->tilesReachingInto(viewRect);
        for (const Document::TileCoord& tile : reaching) {
            containers.append(CanvasContainer::ofTile(tile));
        }
        if (!reaching.isEmpty()) {
            std::sort(containers.begin(), containers.end(),
                      [](const CanvasContainer& a, const CanvasContainer& b) {
                          return Document::inDrawingOrder(a.tile, b.tile);
                      });
        }
    }

    // Visible tile range: only these get a background (margin tiles are there
    // for strokes and objects that reach in)
    const int tileSize = Document::EDGELESS_TILE_SIZE;
    const int minVisibleTx = static_cast<int>(std::floor(viewRect.left() / tileSize));
    const int maxVisibleTx = static_cast<int>(std::floor(viewRect.right() / tileSize));
    const int minVisibleTy = static_cast<int>(std::floor(viewRect.top() / tileSize));
    const int maxVisibleTy = static_cast<int>(std::floor(viewRect.bottom() / tileSize));

    QVector<ContainerRequest> missing;
    for (CanvasContainer c : std::as_const(containers)) {
        // Existing tiles use their own settings; empty coordinates the defaults
        bool pending = false;
        if (m_loader && !m_document->isTileLoaded(c.tile) && m_document->isLazyLoadEnabled()
            && m_document->tileExistsOnDisk(c.tile)) {
            missing.append(m_document->tileRequest(c.tile));  // so do these, meanwhile
            pending = m_document->tileReadable(c.tile) == Document::Readable::Yes;
        } else {
            c.content = m_document->getTile(c.tile.first, c.tile.second);
        }
        if (!c.content && m_document->tileReadable(c.tile) == Document::Readable::No) {
            addUnreadableNotice(scene.viewportOverlays, c);
        }

        SceneContainer sc;
        sc.container = c;
        sc.drawBackground = c.tile.first >= minVisibleTx && c.tile.first <= maxVisibleTx
                         && c.tile.second >= minVisibleTy && c.tile.second <= maxVisibleTy;
        scene.pendingContainers += pending && sc.drawBackground ? 1 : 0;
        if (pending && sc.drawBackground && m_map) {
            m_map->showTile(scene, c.tile);
        }
        if (c.content) {
            sc.look = lookOfPage(c.content);
            sc.paperColor = paperColorForPage(c.content);
            sc.tier = chooseRenderTier(c.content->size, fullView.translated(-c.originDoc),
                                       &sc.focusRect);
        }
        sc.suppressedTextObjectId = m_textBoxes->editedObjectInTile(m_document, c.tile);
        scene.containers.append(std::move(sc));
    }

    EdgelessSceneInfo& info = scene.edgeless;
    const PaperLook look = lookOfPage(nullptr);
    info.defaultBackgroundColor = look.turned ? DarkPaper::paper(m_document->defaultBackgroundColor) : m_document->defaultBackgroundColor;
    info.defaultBackground = PageBackground::Style::ofNewPages(*m_document, look);
    const auto& layers = m_document->edgelessLayers();
    info.layerVisible.reserve(static_cast<int>(layers.size()));
    for (const LayerDefinition& layer : layers) {
        info.layerVisible.append(showsLayer(layer));
    }
    info.lassoLayer = m_edgelessActiveLayerIndex;
    info.objectCullRect = fullView.adjusted(-200, -200, 200, 200);

    // Document-space overlays. The text selection cache holds document-space
    // rects, so the view transform maps them; pageIndex -1 means edgeless.
    m_highlighter->addTextSelectionOverlays(scene.documentOverlays, -1);
    addSearchMatchOverlaysEdgeless(scene.documentOverlays);
    if (m_showTileBoundaries) {
        addTileBoundaryOverlays(scene.documentOverlays, viewRect);
    }
    loadAhead(scene, std::move(missing));
}

void DocumentViewport::addUnreadableNotice(OverlayList& out, const CanvasContainer& c) const
{
    const bool page = !m_document->isEdgeless();
    const QSizeF size = page ? m_document->pageSizeAt(c.pageIndex)
                             : QSizeF(Document::EDGELESS_TILE_SIZE, Document::EDGELESS_TILE_SIZE);
    const QRectF area(documentToViewport(c.originDoc),
                      documentToViewport(c.originDoc + QPointF(size.width(), size.height())));
    // Opaque, so that the text is readable on any paper and window colour
    out << Overlay::rect(area.adjusted(1, 1, -1, -1), QPen(QColor(214, 138, 124), 1.0),
                         QColor(249, 235, 233), false);

    OverlayItem text;
    text.kind = OverlayItem::Kind::Text;
    text.rect = area.intersected(QRectF(rect())).adjusted(8, 8, -8, -8);
    text.text = !page ? tr("This part of the canvas can't be read right now.")
        : m_document->pageReadable(c.pageIndex) == Document::Readable::Missing
            ? tr("The file of this page is missing.")
            : tr("This page can't be read right now.");
    text.textFlags = Qt::AlignCenter | Qt::TextWordWrap;
    text.pen = QPen(QColor(150, 45, 30));
    text.font = m_host.canvasFont();
    if (text.rect.width() > 40 && text.rect.height() > 20) {
        out << text;
    }
}

void DocumentViewport::trackViewMotion()
{
    const QPointF centre = visibleRect().center();
    const QPointF moved = centre - m_lastViewCentre;
    const qreal length = std::hypot(moved.x(), moved.y());
    // Not the rounding of a zoom around the centre
    if (length * m_camera.zoom() > 0.5) {
        m_viewMotion = moved / length;
    }
    m_lastViewCentre = centre;
    m_lastView = visibleRect();
}

QVector<int> DocumentViewport::pagesBeside(int first, int last) const
{
    const int reach = m_camera.pagesAcross();
    const bool backwards = m_camera.flowAxis() == Qt::Vertical ? m_viewMotion.y() < 0
        : m_viewMotion.x() != 0 && (m_viewMotion.x() < 0) != m_camera.isMirrored();
    QVector<int> pages;
    for (const bool before : {backwards, !backwards}) {
        for (int i = 1; i <= reach; ++i) {
            const int index = before ? first - i : last + i;
            if (index >= 0 && index < m_document->pageCount()) {
                pages.append(index);
            }
        }
    }
    return pages;
}

/// Asks for what the frame lacks (@p missing), then for one page, row or ring
/// of tiles around it, first where the view is heading.
void DocumentViewport::loadAhead(CanvasScene& scene, QVector<ContainerRequest> missing)
{
    if (!m_loader) {
        return;
    }
    trackViewMotion();
    if (m_containerScratch.isEmpty()) {
        m_loader->want(m_document, std::move(missing));
        return;
    }

    if (!m_document->isEdgeless()) {
        int first = m_containerScratch.first().pageIndex;
        int last = first;
        for (const CanvasContainer& c : std::as_const(m_containerScratch)) {
            first = std::min(first, c.pageIndex);
            last = std::max(last, c.pageIndex);
        }
        m_lastPages = {first, last};
        qint64 pdfBytes = 0;
        for (const int index : pagesBeside(first, last)) {
            if (m_document->pageNeedsFile(index)) {
                missing.append(m_document->pageRequest(index));
            } else if (const Page* page = m_document->page(index)) {
                // In memory, or a page of a PDF with nothing on it: that is only made
                scene.upcoming.append(page);
                // During a pan too, or it would show its paper first
                if (const PdfPageRef ref = pdfPageRefFor(page); ref.isValid()) {
                    PdfTileCache& cache = PdfTileCache::instance();
                    pdfBytes += cache.requestBase(pdfRequesterId(), ref, pdfTileStyle(),
                                                  std::abs(index - m_currentPageIndex), pdfBytes);
                    if (const QPixmap base = cache.residentBase(ref, pdfTileStyle());
                        !base.isNull()) {
                        scene.upcomingPdf.append(base);
                    }
                }
            }
        }
    } else {
        // Nearest first; what lies ahead counts as nearer. The ring is around what
        // the view covers, not around tiles that only reach in.
        const qreal tileSize = Document::EDGELESS_TILE_SIZE;
        const auto rank = [&](const std::pair<int, int>& tile) {
            const QPointF d = QPointF(tile.first + 0.5, tile.second + 0.5)
                              - m_lastViewCentre / tileSize;
            return std::hypot(d.x(), d.y()) - 0.7 * QPointF::dotProduct(d, m_viewMotion);
        };
        // Ranked once each: with -ffast-math the same tile's rank can come out
        // differently in two places, and std::sort does not survive that.
        const auto sortByRank = [&](auto& items, auto tileOf) {
            std::vector<std::pair<qreal, qsizetype>> order;
            order.reserve(items.size());
            for (qsizetype i = 0; i < items.size(); ++i) {
                order.emplace_back(rank(tileOf(items.at(i))), i);
            }
            std::sort(order.begin(), order.end());
            std::decay_t<decltype(items)> sorted;
            sorted.reserve(items.size());
            for (const auto& entry : order) {
                sorted.append(items.at(entry.second));
            }
            items = std::move(sorted);
        };
        sortByRank(missing, [](const ContainerRequest& r) { return r.tile; });

        Document::TileCoord low = m_containerScratch.first().tile;
        Document::TileCoord high = low;
        for (const CanvasContainer& c : std::as_const(m_containerScratch)) {
            low = {std::min(low.first, c.tile.first), std::min(low.second, c.tile.second)};
            high = {std::max(high.first, c.tile.first), std::max(high.second, c.tile.second)};
        }
        QVector<Document::TileCoord> ring;
        for (int ty = low.second - 1; ty <= high.second + 1; ++ty) {
            for (int tx = low.first - 1; tx <= high.first + 1; ++tx) {
                const Document::TileCoord tile(tx, ty);
                const bool inView = tx >= low.first && tx <= high.first
                                 && ty >= low.second && ty <= high.second;
                if (!inView && (m_document->isTileLoaded(tile)
                                || (m_document->isLazyLoadEnabled()
                                    && m_document->tileExistsOnDisk(tile)))) {
                    ring.append(tile);
                }
            }
        }
        sortByRank(ring, [](const Document::TileCoord& tile) { return tile; });
        for (const Document::TileCoord& tile : std::as_const(ring)) {
            if (m_document->isTileLoaded(tile)) {
                scene.upcoming.append(m_document->getTile(tile.first, tile.second));
            } else {
                missing.append(m_document->tileRequest(tile));
            }
        }
    }
    m_loader->want(m_document, std::move(missing));
}

void DocumentViewport::planPdfBackground(CanvasScene& scene, SceneContainer& sc)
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

    // Gesture snapshots only look up; while scrolling, or in a gesture that is
    // drawn live (GPU), only the cheap base image is requested; once settled,
    // exact tiles and the prefetch ring.
    using Policy = PdfTileCache::RequestPolicy;
    const Policy policy = m_liveGestureFrame   ? Policy::BaseOnly
                        : m_gesture.isActive() ? Policy::None
                        : isScrolling()        ? Policy::BaseOnly
                                               : Policy::Full;
    sc.pdfPlan = PdfTileCache::instance().planPage(
        pdfRequesterId(), ref, scale, pdfTileStyle(), visible, policy,
        std::abs(pageIndex - m_currentPageIndex), deviceScale);
    sc.pdfDeviceScale = deviceScale;
    sc.hasPdfPlan = true;
    if (m_loader) {
        PdfTileCache::instance().residentAround(ref, scale, pdfTileStyle(), visible, m_viewMotion,
                                                scene.upcomingPdf);
        if (!sc.pdfPlan.base.isNull()) {
            scene.upcomingPdf.append(sc.pdfPlan.base);  // under the exact tiles once they run out
        }
    }
#ifdef SPEEDYNOTE_BENCH
    benchNotePdfCoverage(pageIndex, sc.pdfPlan, static_cast<int>(policy),
                         scale / PdfTileCache::baseScaleFor(ref.pageSizePt));
#endif
}

// ============================================================================
// Eraser cursor, text selection, search matches, tile grid
// ============================================================================

void DocumentViewport::addSearchMatchOverlays(OverlayList& out, int pageIndex) const
{
    // The page with the current one, or any other with matches
    const bool isCurrent = !m_searchMatches.isEmpty() && m_searchMatchPageIndex == pageIndex;
    const QVector<PdfSearchMatch> matches = isCurrent ? m_searchMatches
        : m_matchesOfPage ? m_matchesOfPage(pageIndex) : QVector<PdfSearchMatch>();

    for (int i = 0; i < matches.size(); ++i) {
        const PdfSearchMatch& match = matches[i];
        // Orange for the current match, yellow for the others
        const QColor fillColor = (isCurrent && i == m_currentSearchMatchIndex)
            ? m_searchHighlightCurrent
            : m_searchHighlightOther;

        QRectF pageRect;
        if (match.source == PdfSearchMatch::PdfText) {
            // PDF coords (72 DPI) -> page coords (96 DPI)
            const QRectF& r = match.boundingRect;
            pageRect = QRectF(r.x() * PDF_TO_PAGE_SCALE, r.y() * PDF_TO_PAGE_SCALE,
                              r.width() * PDF_TO_PAGE_SCALE, r.height() * PDF_TO_PAGE_SCALE);
        } else {
            // Already in page coords (96 DPI)
            pageRect = match.boundingRect;
        }
        if (!match.bands.isEmpty()) {
            for (const QPolygonF& band : match.bands) {
                out << Overlay::polygon(band, Qt::NoPen, fillColor);
            }
            continue;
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
        if (!match.onTile()) continue;

        const QColor fillColor = (i == m_currentSearchMatchIndex)
            ? m_searchHighlightCurrent
            : m_searchHighlightOther;

        for (const QPolygonF& band : match.bands) {
            out << Overlay::polygon(band.translated(QPointF(match.tileX, match.tileY) * tileSize), Qt::NoPen, fillColor);
        }
        if (!match.bands.isEmpty()) {
            continue;
        }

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
