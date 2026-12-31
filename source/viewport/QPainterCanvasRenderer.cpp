// ============================================================================
// QPainterCanvasRenderer - Implementation
// ============================================================================
// R1 Phase 3. The page, tile, PDF and snapshot drawing below moved out of
// DocumentViewport (renderPage, renderEdgelessMode, dispatchTileLayer,
// renderEdgelessObjectsWithAffinity, drawPdfBackground, the paintEvent fast
// paths) with the drawing calls unchanged.
// ============================================================================

#include "QPainterCanvasRenderer.h"

#include "../core/Page.h"
#include "../objects/InsertedObject.h"
#include "../objects/TextBoxObject.h"
#include "../strokes/StrokeOutline.h"

#include <QPaintDevice>

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

/// How far an overlay's lines may be off, in pixels.
constexpr qreal kLineTolerance = 0.07;

/// The part of the document this frame draws.
QRectF documentView(const CanvasScene& scene)
{
    const QRectF view(scene.partial ? scene.dirtyRect : scene.viewportRect);
    return QRectF(view.topLeft() / scene.zoom + scene.pan, view.size() / scene.zoom);
}

} // namespace

// ============================================================================
// Frame
// ============================================================================

void QPainterCanvasRenderer::beginFrame(const CanvasScene& scene, const RenderTarget& target)
{
    m_scene = &scene;
    m_painter.begin(target.paintDevice);
    // Antialiasing is left off here: the snapshot paths only blit pixmaps.
    // drawContainers() turns it on for normal frames.
}

void QPainterCanvasRenderer::endFrame()
{
    // Ends (and flushes) the painter before the caller's perf sampler takes
    // its end timestamp.
    m_painter.end();
    m_scene = nullptr;
}

void QPainterCanvasRenderer::drawCachedFrame(const SnapshotFrame& frame)
{
    if (!frame.pixmap) {
        return;
    }
    const QPixmap& pm = *frame.pixmap;
    m_painter.setRenderHint(QPainter::SmoothPixmapTransform, false);  // Speed over quality

    switch (frame.fill) {
    case SnapshotFrame::Fill::All:
        // A scaled frame can expose a border on any side, so clear it all.
        m_painter.fillRect(m_scene->viewportRect, m_scene->backgroundColor);
        m_painter.drawPixmap(frame.target, pm, pm.rect());
        break;
    case SnapshotFrame::Fill::Around:
        // Clear only what the shifted frame won't cover. No need to snap the
        // offset to whole device pixels: with SmoothPixmapTransform off,
        // QRasterPaintEngine already quantises a pure-translate drawPixmap to
        // the device pixel grid (byte-compared at fractional and integral
        // offsets, DPR 1 and 2).
        fillBackgroundAround(frame.target);
        m_painter.drawPixmap(frame.target.topLeft(), pm);
        if (frame.beside) {
            m_painter.drawPixmap(frame.besideAt, *frame.beside);
        }
        break;
    case SnapshotFrame::Fill::None:
        m_painter.drawPixmap(frame.target, pm, pm.rect());
        break;
    }
}

void QPainterCanvasRenderer::fillBackgroundAround(const QRectF& coveredLogical)
{
    const QRect vp = m_scene->viewportRect;
    const QColor& bg = m_scene->backgroundColor;

    // Round inward: only pixels certain to be overdrawn may be skipped, so a
    // fractional edge ends up in a band instead of becoming an unfilled seam.
    const int left = static_cast<int>(std::ceil(coveredLogical.left()));
    const int top = static_cast<int>(std::ceil(coveredLogical.top()));
    const int right = static_cast<int>(std::floor(coveredLogical.left() + coveredLogical.width()));
    const int bottom = static_cast<int>(std::floor(coveredLogical.top() + coveredLogical.height()));
    const QRect covered = QRect(left, top, std::max(0, right - left),
                                std::max(0, bottom - top)).intersected(vp);

    if (covered.isEmpty()) {
        // Panned further than a full viewport: nothing survives, clear it all.
        m_painter.fillRect(vp, bg);
        return;
    }

    // Top and bottom bands span the full width; the side bands cover only the
    // remaining vertical extent. Together with `covered` these tile the
    // viewport exactly - no overlap, no gap.
    if (covered.top() > vp.top()) {
        m_painter.fillRect(QRect(vp.left(), vp.top(), vp.width(), covered.top() - vp.top()), bg);
    }
    if (covered.bottom() < vp.bottom()) {
        m_painter.fillRect(QRect(vp.left(), covered.bottom() + 1, vp.width(),
                                 vp.bottom() - covered.bottom()), bg);
    }
    if (covered.left() > vp.left()) {
        m_painter.fillRect(QRect(vp.left(), covered.top(), covered.left() - vp.left(),
                                 covered.height()), bg);
    }
    if (covered.right() < vp.right()) {
        m_painter.fillRect(QRect(covered.right() + 1, covered.top(),
                                 vp.right() - covered.right(), covered.height()), bg);
    }
}

// ============================================================================
// Containers
// ============================================================================

void QPainterCanvasRenderer::drawContainers(const CanvasScene& scene)
{
    m_painter.setRenderHint(QPainter::Antialiasing, true);

    // Only the damaged area for partial updates
    if (scene.partial) {
        m_painter.fillRect(scene.dirtyRect, scene.backgroundColor);
    } else {
        m_painter.fillRect(scene.viewportRect, scene.backgroundColor);
    }

    if (scene.mode == CanvasScene::Mode::Empty) {
        m_painter.setPen(Qt::white);
        m_painter.drawText(scene.viewportRect, Qt::AlignCenter, scene.emptyText);
        return;
    }

    if (scene.mode == CanvasScene::Mode::Map) {
        drawMap(scene);
        return;
    }
    if (scene.mode == CanvasScene::Mode::Edgeless) {
        drawEdgeless(scene);
        return;
    }

    // Paged: view transform, then each page at its position
    m_painter.save();
    m_painter.translate(-scene.pan.x() * scene.zoom, -scene.pan.y() * scene.zoom);
    m_painter.scale(scene.zoom, scene.zoom);
    for (const SceneContainer& sc : scene.containers) {
        m_painter.save();
        m_painter.translate(sc.container.originDoc);
        drawPage(scene, sc);
        m_painter.restore();
    }
    m_painter.restore();
}

void QPainterCanvasRenderer::drawPage(const CanvasScene& scene, const SceneContainer& sc)
{
    Page* page = sc.container.content;
    if (!page) return;

    const QSizeF pageSize = page->size;
    const QRectF pageRect(0, 0, pageSize.width(), pageSize.height());
    const qreal zoom = scene.zoom;

    // 1. Fill with page background color
    m_painter.fillRect(pageRect, sc.paperColor);

    // 2. The background: a PDF page or a template
    if (page->backgroundType == Page::BackgroundType::PDF) {
        // R2 tiles: base image, placeholders and exact tiles from the
        // app-wide PdfTileCache, planned at scene build. Never renders
        // PDF content here.
        if (sc.hasPdfPlan) {
            drawPdfPlan(sc);
        }
    } else {
        // Lines keep their width on screen at every zoom
        PageBackground::of(PageBackground::Style::of(*page, sc.look), pageSize)
            ->paint(m_painter, QPointF(0, 0), 1.0 / zoom,
                    documentView(scene).translated(-sc.container.originDoc));
    }

    // 3. Objects with affinity -1 (below all stroke layers, e.g. a pasted test
    //    paper). They are tied to Layer 0, so Layer 0's visibility applies.
    VectorLayer* layer0 = page->layer(0);
    bool layer0Visible = layer0 && scene.shows(*layer0);

    const QSet<QString>* objectExcludePtr =
        (scene.excludeSelectedObjects && !scene.excludedObjectIds.isEmpty())
            ? &scene.excludedObjectIds : nullptr;

    page->renderObjectsWithAffinity(
        m_painter, 1.0, -1, layer0Visible, objectExcludePtr,
        sc.suppressedTextObjectId, sc.look.turned);

    // 4. Vector layers through the zoom-aware stroke caches, interleaved with
    //    the objects tied to each layer. The cache is built at
    //    pageSize * zoom * dpr physical pixels with devicePixelRatio
    //    zoom * dpr, so Qt handles the coordinate mapping.
    m_painter.setRenderHint(QPainter::Antialiasing, true);

    for (int layerIdx = 0; layerIdx < page->layerCount(); ++layerIdx) {
        VectorLayer* layer = page->layer(layerIdx);
        bool layerIsVisible = layer && scene.shows(*layer);

        if (layerIsVisible) {
            drawStrokes(scene, sc, layer, layerIdx == sc.lassoLayer);
        }

        // Objects with affinity K are tied to Layer K+1 (O3.5.8)
        VectorLayer* nextLayer = page->layer(layerIdx + 1);
        bool nextLayerVisible = nextLayer ? scene.shows(*nextLayer) : true;  // If no next layer, show objects
        page->renderObjectsWithAffinity(
            m_painter, 1.0, layerIdx, nextLayerVisible,
            objectExcludePtr, sc.suppressedTextObjectId, sc.look.turned);
    }

    // 5. Container overlays: text selection, search matches
    for (int i = sc.overlayBegin; i < sc.overlayEnd; ++i) {
        drawItem(m_painter, scene.containerOverlays.at(i));
    }

    // 6. Page border. CUSTOMIZABLE: page border color (theme setting)
    m_painter.setPen(QPen(QColor(180, 180, 180), 1.0 / zoom));  // Light gray border
    m_painter.drawRect(pageRect);
}

void QPainterCanvasRenderer::drawPdfPlan(const SceneContainer& sc)
{
    const Page* page = sc.container.content;
    const PdfTileCache::DrawPlan& plan = sc.pdfPlan;
    const qreal ds = sc.pdfDeviceScale;

    // 1. Base image. Where exact tiles exist, anything drawn underneath is
    //    pure overdraw (measured on the N4000: scroll paint p95 4 -> 8 ms at
    //    300%), so the base only fills the visible cells still missing an
    //    exact tile, or the whole page when it is the final image (zoomed
    //    out, smoothed) or when no exact tile is resident yet.
    if (!plan.base.isNull()) {
        const QRectF pageLocal(QPointF(0, 0), page->size);
        if (plan.baseIsFinal || plan.exact.isEmpty()) {
            m_painter.save();
            m_painter.setRenderHint(QPainter::SmoothPixmapTransform, plan.baseIsFinal);
            m_painter.drawPixmap(pageLocal, plan.base, QRectF(plan.base.rect()));
            m_painter.restore();
        } else if (!plan.missing.isEmpty()) {
            // Base pixels per page device pixel.
            const qreal kx = plan.base.width() / (page->size.width() * ds);
            const qreal ky = plan.base.height() / (page->size.height() * ds);
            for (const QRect& cell : plan.missing) {
                m_painter.drawPixmap(QRectF(cell.x() / ds, cell.y() / ds, cell.width() / ds,
                                            cell.height() / ds),
                                     plan.base,
                                     QRectF(cell.x() * kx, cell.y() * ky, cell.width() * kx,
                                            cell.height() * ky));
            }
        }
    }

    // 2. Older-scale / other-style tiles, already mapped to this scale; only
    //    those overlapping a cell that is still missing its exact tile.
    for (const auto& placeholder : plan.placeholders) {
        const QRectF& r = placeholder.first;
        const bool needed = std::any_of(plan.missing.cbegin(), plan.missing.cend(),
                                        [&r](const QRect& cell) { return r.intersects(QRectF(cell)); });
        if (needed) {
            m_painter.drawPixmap(QRectF(r.x() / ds, r.y() / ds, r.width() / ds, r.height() / ds),
                                 placeholder.second, QRectF(placeholder.second.rect()));
        }
    }

    // 3. Exact tiles, 1:1. They carry devicePixelRatio = zoom x DPR and are
    //    drawn at a point exactly like the stroke caches, so Qt rounds the
    //    page's device origin identically for PDF and ink (no drift), and
    //    adjacent tiles share whole-pixel edges (no seams, Q3.5).
    for (const auto& tile : plan.exact) {
        const QRect& r = tile.first;
        const QPixmap& pm = tile.second;
        const QPointF at(r.x() / ds, r.y() / ds);
        if (qFuzzyCompare(pm.devicePixelRatio(), ds)) {
            m_painter.drawPixmap(at, pm);
        } else {
            // Rendered for another viewport/screen at this scale: right size anyway.
            m_painter.drawPixmap(QRectF(at, QSizeF(r.width() / ds, r.height() / ds)), pm,
                                 QRectF(pm.rect()));
        }
    }
}

// ============================================================================
// Edgeless tiles (Phase E2)
// ============================================================================

void QPainterCanvasRenderer::drawMap(const CanvasScene& scene)
{
    m_painter.fillRect(scene.viewportRect, scene.map.paper);
    m_painter.save();
    m_painter.setRenderHint(QPainter::SmoothPixmapTransform);
    for (const MapScene::Piece& piece : scene.map.pieces) {
        // On whole pixels, or there would be seams
        const QRectF at((piece.area.topLeft() - scene.pan) * scene.zoom, piece.area.size() * scene.zoom);
        m_painter.drawPixmap(QRect(at.topLeft().toPoint(), at.bottomRight().toPoint() - QPoint(1, 1)), piece.picture);
    }
    m_painter.restore();
    m_painter.save();
    m_painter.scale(scene.zoom, scene.zoom);
    m_painter.translate(-scene.pan);
    for (const OverlayItem& item : scene.documentOverlays) {
        drawItem(m_painter, item);
    }
    m_painter.restore();
}

void QPainterCanvasRenderer::drawEdgeless(const CanvasScene& scene)
{
    const qreal zoom = scene.zoom;
    const EdgelessSceneInfo& info = scene.edgeless;
    const int tileSize = Document::EDGELESS_TILE_SIZE;

    m_painter.save();
    m_painter.translate(-scene.pan.x() * zoom, -scene.pan.y() * zoom);
    m_painter.scale(zoom, zoom);

    if (scene.map.withTiles) {
        m_painter.fillRect(documentView(scene), scene.map.paper);
    }

    // PASS 1: backgrounds of the visible tiles only (margin tiles are there
    // for strokes and objects that reach in). Empty tile coordinates use the
    // document defaults; existing tiles their own settings.
    for (const SceneContainer& sc : scene.containers) {
        if (!sc.drawBackground) {
            continue;
        }
        const QRectF tileRect(sc.container.originDoc, QSizeF(tileSize, tileSize));
        const Page* tile = sc.container.content;
        PageBackground::paintPaper(
            m_painter, tileRect, tile ? sc.paperColor : info.defaultBackgroundColor,
            scene.map.withTiles ? PageBackground::Style()  // the pictures have no lines
                : tile ? PageBackground::Style::of(*tile, sc.look) : info.defaultBackground,
            1.0 / zoom,  // Constant pen width in screen pixels
            documentView(scene).translated(-sc.container.originDoc));
    }
    for (const MapScene::Piece& piece : scene.map.pieces) {
        const QSizeF size = piece.picture.size();
        m_painter.drawPixmap(piece.area, piece.picture,
                             QRectF(piece.part.x() * size.width(), piece.part.y() * size.height(),
                                    piece.part.width() * size.width(), piece.part.height() * size.height()));
    }

    // PASS 2: objects with the default affinity (-1), below every layer.
    drawEdgelessObjects(scene, -1);

    // PASS 3: per layer index, that layer's strokes from every tile, then the
    // objects tied to it. Layer 0 strokes -> affinity 0 objects -> Layer 1 ...
    int maxLayerCount = 0;
    for (const SceneContainer& sc : scene.containers) {
        if (sc.container.content) {
            maxLayerCount = qMax(maxLayerCount, sc.container.content->layerCount());
        }
    }

    m_painter.setRenderHint(QPainter::Antialiasing, true);
    for (int layerIdx = 0; layerIdx < maxLayerCount; ++layerIdx) {
        for (const SceneContainer& sc : scene.containers) {
            if (!sc.container.content) continue;
            m_painter.save();
            m_painter.translate(sc.container.originDoc);
            drawTileLayer(scene, sc, layerIdx);
            m_painter.restore();
        }
        drawEdgelessObjects(scene, layerIdx);
    }

    // Document-space overlays: text selection, search matches, tile grid
    for (const OverlayItem& item : scene.documentOverlays) {
        drawItem(m_painter, item);
    }

    m_painter.restore();
}

void QPainterCanvasRenderer::drawTileLayer(const CanvasScene& scene, const SceneContainer& sc,
                                           int layerIdx)
{
    Page* tile = sc.container.content;
    if (layerIdx < 0 || layerIdx >= tile->layerCount()) return;

    VectorLayer* layer = tile->layer(layerIdx);
    if (!layer || !scene.shows(*layer)) return;

    drawStrokes(scene, sc, layer, !scene.lassoExcludedIds.isEmpty() && layerIdx == scene.edgeless.lassoLayer);
}

/// The strokes of a layer, from its cache where that is quicker.
void QPainterCanvasRenderer::drawStrokes(const CanvasScene& scene, const SceneContainer& sc, VectorLayer* layer,
                                         bool isLassoSource)
{
    const QSizeF size = sc.container.content->size;
    const qreal zoom = scene.zoom;
    const qreal dpr = scene.devicePixelRatio;
    layer->showTurned(sc.look.turned);

    // A layer has one cache. If two views with different zooms took turns with it, each
    // stroke would paint all of it twice. So the view that hasn't got it paints small parts
    // without one, and leaves it to the other.
    if (scene.severalViews && scene.partial && !isLassoSource
        && !layer->hasCacheFor(sc.tier, zoom, dpr, sc.focusRect)) {
        const QRectF part = m_painter.transform().inverted().mapRect(QRectF(scene.dirtyRect));
        const qreal pixel = 2 / zoom;
        m_painter.save();  // it leaves its brush behind
        layer->renderDirectClipped(m_painter, part.adjusted(-pixel, -pixel, pixel, pixel));
        m_painter.restore();
        return;
    }

    // When we won't draw from the capped pixmap this paint, free it outright: holding
    // a 4096^2 pixmap per layer per page burns ~67 MB without serving any frame.
    if (sc.tier != VectorLayer::RenderTier::Capped && layer->hasStrokeCacheAllocated()) {
        layer->releaseStrokeCache();
    }

    // Lasso-selected strokes are drawn by the selection overlay, so the source layer
    // leaves them out (CR-2B-7). The tiered excluder keeps the high-zoom path under
    // viewport clipping. Both manage their own painter save/restore.
    if (isLassoSource) {
        layer->renderExcludingTiered(m_painter, scene.lassoExcludedIds, size, zoom, dpr, sc.tier, sc.focusRect);
    } else {
        layer->renderTiered(m_painter, size, zoom, dpr, sc.tier, sc.focusRect);
    }
}

/**
 * Objects with one affinity across all tiles.
 *
 * IMPORTANT (BF.4): objects store their position in tile-local coordinates
 * and render() applies obj->position itself, so the painter is translated to
 * the tile origin only, never to (tileOrigin + obj->position): that would
 * apply the position twice.
 */
void QPainterCanvasRenderer::drawEdgelessObjects(const CanvasScene& scene, int affinity)
{
    // Objects with affinity K are tied to Layer K+1; affinity -1 to Layer 0.
    // Out-of-range layers show their objects.
    const int tiedLayerIndex = affinity + 1;
    const QVector<bool>& layerVisible = scene.edgeless.layerVisible;
    if (tiedLayerIndex >= 0 && tiedLayerIndex < layerVisible.size()
        && !layerVisible.at(tiedLayerIndex)) {
        return;
    }

    for (const SceneContainer& sc : scene.containers) {
        const Page* tile = sc.container.content;
        if (!tile) continue;

        auto it = tile->objectsByAffinity.find(affinity);
        if (it == tile->objectsByAffinity.end() || it->second.empty()) {
            continue;
        }

        const QPointF tileOrigin = sc.container.originDoc;

        // Sort objects by zOrder within this affinity group
        std::vector<InsertedObject*> objs = it->second;
        std::sort(objs.begin(), objs.end(),
                  [](InsertedObject* a, InsertedObject* b) {
                      return a->zOrder < b->zOrder;
                  });

        for (InsertedObject* obj : objs) {
            if (!obj->visible) continue;

            // Left out of a drag background capture (O4.1)
            if (scene.excludeSelectedObjects && scene.excludedObjects.contains(obj)) {
                continue;
            }

            const QRectF objRect = obj->coveredRect().translated(tileOrigin);
            if (!objRect.intersects(scene.edgeless.objectCullRect)) {
                continue;
            }

            m_painter.save();
            m_painter.translate(tileOrigin);
            if (!sc.suppressedTextObjectId.isEmpty()
                && sc.suppressedTextObjectId == obj->id
                && obj->type() == QLatin1String("textbox")) {
                static_cast<const TextBoxObject&>(obj->shown(sc.look.turned)).renderWithTextSuppressed(m_painter, 1.0);
            } else {
                obj->shown(sc.look.turned).render(m_painter, 1.0);
            }
            m_painter.restore();
        }
    }
}

// ============================================================================
// Live stroke and overlays
// ============================================================================

void QPainterCanvasRenderer::drawLiveStroke(const LiveStroke& stroke)
{
    if (stroke.stroke) {  // only in comparisons with the GPU: slow for long ones
        m_painter.save();
        m_painter.setTransform(stroke.toViewport, true);
        VectorLayer::renderStroke(m_painter, *stroke.stroke, stroke.turned);
        m_painter.restore();
        return;
    }
    // A semi-transparent stroke was drawn opaque into the cache, so its alpha
    // is applied here, once, and overlapping caps and joints cannot compound.
    const bool translucent = stroke.opacity < 1.0;
    if (translucent) {
        m_painter.setOpacity(stroke.opacity);
    }
    m_painter.drawPixmap(0, 0, *stroke.cache);
    if (translucent) {
        m_painter.setOpacity(1.0);
    }

    // End cap at the newest point, in the cache's own (snapped) mapping
    if (stroke.hasEndCap) {
        m_painter.save();
        m_painter.setTransform(stroke.endCapTransform, true);
        m_painter.setPen(Qt::NoPen);
        m_painter.setBrush(stroke.endCapColor);
        m_painter.drawEllipse(stroke.endCapCentre, stroke.endCapRadius, stroke.endCapRadius);
        m_painter.restore();
    }
}

void QPainterCanvasRenderer::drawOverlays(const OverlayList& overlays)
{
    for (const OverlayItem& item : overlays) {
        drawItem(m_painter, item);
    }
}

void QPainterCanvasRenderer::drawItem(QPainter& p, const OverlayItem& it)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing, it.antialias);
    p.setRenderHint(QPainter::SmoothPixmapTransform, it.smoothPixmaps);
    if (it.opacity != 1.0) {
        p.setOpacity(it.opacity);
    }
    if (!it.transform.isIdentity()) {
        p.setTransform(it.transform, true);
    }
    // Pixmaps ignore pen and brush, strokes set their own, and objects were
    // always drawn with whatever the painter held, so only shapes and text
    // take the item's.
    const bool usesPen = it.kind != OverlayItem::Kind::Pixmap
                      && it.kind != OverlayItem::Kind::Strokes
                      && it.kind != OverlayItem::Kind::Lines
                      && it.kind != OverlayItem::Kind::Object;
    if (usesPen) {
        p.setPen(it.pen);
        p.setBrush(it.brush);
    }

    switch (it.kind) {
    case OverlayItem::Kind::Line:
        p.drawLine(it.line);
        break;
    case OverlayItem::Kind::Rect:
        p.drawRect(it.rect);
        break;
    case OverlayItem::Kind::RoundedRect:
        p.drawRoundedRect(it.rect, it.radiusX, it.radiusY);
        break;
    case OverlayItem::Kind::Polygon:
        p.drawPolygon(it.polygon);
        break;
    case OverlayItem::Kind::Ellipse:
        p.drawEllipse(it.centre, it.radiusX, it.radiusY);
        break;
    case OverlayItem::Kind::Text:
        p.setFont(it.font);
        p.drawText(it.rect, it.textFlags, it.text);
        break;
    case OverlayItem::Kind::Pixmap:
        if (it.pixmap) {
            if (it.rect.isNull()) {
                p.drawPixmap(it.point, *it.pixmap);
            } else {
                p.drawPixmap(it.rect, *it.pixmap,
                             it.source.isNull() ? QRectF(it.pixmap->rect()) : it.source);
            }
        }
        break;
    case OverlayItem::Kind::Path:
        if (it.path) {
            p.drawPolyline(it.pathTransform.map(*it.path));
        }
        break;
    case OverlayItem::Kind::Strokes:
        for (VectorStroke stroke : it.strokes) {
            if (!it.strokesTransform.isIdentity()) {
                for (StrokePoint& point : stroke.points) {
                    point.pos = it.strokesTransform.map(point.pos);
                }
                stroke.updateBoundingBox();
            }
            VectorLayer::renderStroke(p, stroke, it.turned);
        }
        break;
    case OverlayItem::Kind::Lines: {
        const qreal scale = std::hypot(it.strokesTransform.m11(), it.strokesTransform.m12());
        QVector<InkPoint> curve;
        QPolygonF line;
        for (const VectorStroke& stroke : it.strokes) {
            StrokeOutline::centreline(stroke, kLineTolerance / qMax(scale, 1e-6), curve);
            line.clear();
            for (const InkPoint& point : std::as_const(curve)) {
                line << it.strokesTransform.map(point.pos);
            }
            p.setPen(QPen(stroke.color, it.lineWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            if (line.size() == 1) {
                p.drawPoint(line.first());
            } else {
                p.drawPolyline(line);
            }
        }
        break;
    }
    case OverlayItem::Kind::Object:
        if (it.object) {
            it.object->shown(it.turned).render(p, 1.0);
        }
        break;
    }

    p.restore();
}
