// ============================================================================
// SceneBackground - Implementation
// ============================================================================

#include "SceneBackground.h"

#include "../CanvasScene.h"

#include <QFontMetrics>
#include <QPainter>
#include <QRegion>

#include <algorithm>
#include <cmath>

namespace {

QRectF toViewport(const CanvasScene& scene, const QRectF& doc)
{
    return QRectF((doc.topLeft() - scene.pan) * scene.zoom, doc.size() * scene.zoom);
}

QPointF snapPx(const QPointF& p)
{
    return QPointF(std::floor(p.x() + 0.5), std::floor(p.y() + 0.5));
}

/// Pages only.
QSizeF pageSize(const SceneContainer& sc)
{
    return sc.container.content ? sc.container.content->size : sc.pendingSize;
}

/// Whether PDF images cover the visible part of the page (see appendImages()).
/// They are always opaque.
bool pdfCoversPage(const SceneContainer& sc)
{
    const PdfTileCache::DrawPlan& plan = sc.pdfPlan;
    return sc.hasPdfPlan
        && (!plan.base.isNull() || (!plan.exact.isEmpty() && plan.missing.isEmpty()));
}

} // namespace

QPointF SceneBackground::originPx(const CanvasScene& scene, const SceneContainer& sc)
{
    const qreal scale = scene.zoom * scene.devicePixelRatio;
    // Halves go up, as QPainter places pixmaps; also for negative positions, so
    // a steady pan moves in steady steps.
    if (scene.mode == CanvasScene::Mode::Edgeless) {
        return snapPx(-scene.pan * scale) + sc.container.originDoc * scale;
    }
    return snapPx((sc.container.originDoc - scene.pan) * scale);
}

QRect SceneBackground::contentPx(const CanvasScene& scene, const SceneContainer& sc)
{
    const qreal scale = scene.zoom * scene.devicePixelRatio;
    QPointF from = originPx(scene, sc);
    QPointF to;
    if (scene.mode == CanvasScene::Mode::Edgeless) {
        // The next tile's origin, by the same formula
        SceneContainer next;
        next.container.originDoc = sc.container.originDoc
            + QPointF(Document::EDGELESS_TILE_SIZE, Document::EDGELESS_TILE_SIZE);
        to = snapPx(originPx(scene, next));
        from = snapPx(from);
    } else {
        const QSizeF size = pageSize(sc) * scale;
        to = snapPx(from + QPointF(size.width(), size.height()));
    }
    return QRect(from.toPoint(), QSize(int(to.x() - from.x()), int(to.y() - from.y())));
}

void SceneBackground::appendPaper(const CanvasScene& scene, QVector<SolidRect>& out)
{
    if (scene.mode == CanvasScene::Mode::Paged) {
        for (const SceneContainer& sc : scene.containers) {
            out.append({toViewport(scene, QRectF(sc.container.originDoc, pageSize(sc))),
                        sc.paperColor, pdfCoversPage(sc)});
        }
    } else if (scene.mode == CanvasScene::Mode::Edgeless) {
        // Tiles abut: snapped to device pixels, neighbours share the same edge
        // and no antialiased seam shows between them.
        const qreal dpr = scene.devicePixelRatio;
        const auto snap = [dpr](qreal v) { return std::round(v * dpr) / dpr; };
        const QSizeF tileSize(Document::EDGELESS_TILE_SIZE, Document::EDGELESS_TILE_SIZE);
        for (const SceneContainer& sc : scene.containers) {
            if (!sc.drawBackground) {
                continue;
            }
            const QRectF tile = toViewport(scene, QRectF(sc.container.originDoc, tileSize));
            const QPointF topLeft(snap(tile.left()), snap(tile.top()));
            const QPointF bottomRight(snap(tile.right()), snap(tile.bottom()));
            out.append({QRectF(topLeft, bottomRight),
                        sc.container.content ? sc.paperColor
                                             : scene.edgeless.defaultBackgroundColor});
        }
    }
}

std::shared_ptr<const PageBackground> SceneBackground::templateOf(const CanvasScene& scene,
                                                                  const SceneContainer& sc)
{
    const Page* page = sc.container.content;
    if (scene.mode == CanvasScene::Mode::Paged) {
        if (!page || page->backgroundType == Page::BackgroundType::PDF) {
            return nullptr;
        }
        return PageBackground::of(PageBackground::Style::of(*page, sc.look), page->size);
    }
    if (!sc.drawBackground || scene.map.withTiles) {  // the pictures have no lines
        return nullptr;
    }
    return PageBackground::of(page ? PageBackground::Style::of(*page, sc.look)
                                   : scene.edgeless.defaultBackground,
                              QSizeF(Document::EDGELESS_TILE_SIZE, Document::EDGELESS_TILE_SIZE));
}

QRectF SceneBackground::visiblePart(const CanvasScene& scene, const SceneContainer& sc)
{
    const QRectF view(scene.viewportRect);
    const qreal margin = 2.0 / scene.zoom;  // a hairline and its soft edge
    return QRectF(view.topLeft() / scene.zoom + scene.pan - sc.container.originDoc,
                  view.size() / scene.zoom)
        .adjusted(-margin, -margin, margin, margin);
}

bool SceneBackground::isSolid(const PageBackground::Item& item)
{
    using Kind = PageBackground::Item::Kind;
    return item.kind == Kind::Rect
        || (item.kind == Kind::Line && item.isUpright());
}

bool SceneBackground::isPainted(const PageBackground::Item& item)
{
    using Kind = PageBackground::Item::Kind;
    return item.kind == Kind::Shape || item.kind == Kind::Text;
}

void SceneBackground::appendSolids(const CanvasScene& scene, const SceneContainer& sc,
                                   const PageBackground::Item& item, QVector<SolidRect>& out)
{
    const QSizeF size = scene.mode == CanvasScene::Mode::Edgeless
        ? QSizeF(Document::EDGELESS_TILE_SIZE, Document::EDGELESS_TILE_SIZE) : pageSize(sc);
    const QRectF box = toViewport(scene, QRectF(sc.container.originDoc, size));
    const QRectF shown = box.intersected(QRectF(scene.viewportRect));
    if (shown.isEmpty()) {
        return;
    }
    const bool line = item.kind == PageBackground::Item::Kind::Line;
    const bool vertical = line && item.p1.x() == item.p2.x();
    const QRectF own = line ? QRectF(item.p1, item.p2).normalized() : item.rect;
    // A line's own width is around it, also where it runs along the page's edge
    const qreal half = !line ? 0.0 : (item.width > 0.0 ? item.width * scene.zoom : 1.0) / 2.0;
    item.forEach(visiblePart(scene, sc), [&](const QPointF& offset) {
        const QPointF at = box.topLeft() + (own.topLeft() + offset) * scene.zoom;
        QRectF rect(at, own.size() * scene.zoom);
        if (!line || !vertical) {
            rect.setLeft(std::max(rect.left(), shown.left()));
            rect.setRight(std::min(rect.right(), shown.right()));
        }
        if (!line || vertical) {
            rect.setTop(std::max(rect.top(), shown.top()));
            rect.setBottom(std::min(rect.bottom(), shown.bottom()));
        }
        if (rect.width() < 0.0 || rect.height() < 0.0) {
            return;
        }
        if (line) {
            rect.adjust(vertical ? -half : 0, vertical ? 0 : -half, vertical ? half : 0,
                        vertical ? 0 : half);
        }
        out.append({rect, item.color});
    });
}

void SceneBackground::appendPictures(const CanvasScene& scene, const SceneContainer& sc,
                                     const PageBackground::Item& item, QVector<SceneImage>& out)
{
    const qreal scale = scene.zoom * scene.devicePixelRatio;
    const QPointF origin = originPx(scene, sc);
    const QRectF page(contentPx(scene, sc));
    item.forEach(visiblePart(scene, sc), [&](const QPointF& offset) {
        const QRectF all(origin + (item.rect.topLeft() + offset) * scale, item.rect.size() * scale);
        const QRectF target = all.intersected(page);
        if (target.isEmpty()) {
            return;
        }
        out.append({item.image, target,
                    QRectF((target.x() - all.x()) / all.width(),
                           (target.y() - all.y()) / all.height(), target.width() / all.width(),
                           target.height() / all.height())});
    });
}

void SceneBackground::appendPdf(const CanvasScene& scene, QVector<SceneImage>& out)
{
    if (scene.mode != CanvasScene::Mode::Paged) {
        return;
    }
    const QRectF whole(0, 0, 1, 1);
    for (const SceneContainer& sc : scene.containers) {
        const Page* page = sc.container.content;
        if (!page || page->backgroundType != Page::BackgroundType::PDF || !sc.hasPdfPlan) {
            continue;
        }
        const QPointF origin = originPx(scene, sc);
        const QSizeF pagePx = page->size * scene.zoom * scene.devicePixelRatio;
        // Same choices as QPainterCanvasRenderer::drawPdfPlan, except that the
        // page's image is not painted where other tiles stand in: during a pinch
        // that is everywhere, and a slow GPU can't afford a second layer.
        const PdfTileCache::DrawPlan& plan = sc.pdfPlan;
        QVector<QPair<QRectF, QPixmap>> standIns;
        QRegion covered;
        for (const auto& tile : plan.placeholders) {
            const QRectF& r = tile.first;
            const bool needed = std::any_of(
                plan.missing.cbegin(), plan.missing.cend(),
                [&r](const QRect& cell) { return r.intersects(QRectF(cell)); });
            if (needed) {
                standIns.append(tile);
                // Less the edges, where rounding may leave a pixel open
                covered += QRect(QPoint(int(std::ceil(r.left())) + 1, int(std::ceil(r.top())) + 1),
                                 QPoint(int(std::floor(r.right())) - 2,
                                        int(std::floor(r.bottom())) - 2));
            }
        }
        const bool everywhere = plan.baseIsFinal || plan.exact.isEmpty();
        if (!plan.base.isNull() && everywhere && standIns.isEmpty()) {
            out.append({plan.base, QRectF(origin, pagePx), whole});
        } else if (!plan.base.isNull()) {
            const QRectF page(QPointF(0, 0), pagePx);
            const auto fill = [&](const QRectF& part) {
                out.append({plan.base, part.translated(origin),
                            QRectF(part.x() / pagePx.width(), part.y() / pagePx.height(),
                                   part.width() / pagePx.width(),
                                   part.height() / pagePx.height())});
            };
            if (standIns.isEmpty()) {
                for (const QRect& cell : plan.missing) {
                    fill(QRectF(cell));
                }
            } else {
                QRegion open;
                if (everywhere) {
                    open = page.toAlignedRect();
                } else {
                    for (const QRect& cell : plan.missing) {
                        open += cell;
                    }
                }
                const QRectF view(-origin, QSizeF(scene.viewportRect.size()) * scene.devicePixelRatio);
                open &= view.toAlignedRect().adjusted(-1, -1, 1, 1);
                for (const QRect& part : open - covered) {
                    fill(QRectF(part) & page);
                }
            }
        }
        for (const auto& [rect, pixmap] : std::as_const(standIns)) {
            out.append({pixmap, rect.translated(origin), whole});
        }
        for (const auto& [rect, pixmap] : plan.exact) {
            out.append({pixmap, QRectF(rect).translated(origin), whole});
        }
    }
}

void SceneBackground::appendBorders(const CanvasScene& scene, QVector<SolidRect>& out)
{
    if (scene.mode != CanvasScene::Mode::Paged) {
        return;
    }
    const QColor border(180, 180, 180);  // As QPainterCanvasRenderer::drawPage
    for (const SceneContainer& sc : scene.containers) {
        // One logical pixel wide, centred on the page's edge. The bars overlap
        // in the corners: butted together, their antialiased ends would let
        // the paper show through.
        const QRectF outer = toViewport(scene, QRectF(sc.container.originDoc, pageSize(sc)))
                                 .adjusted(-0.5, -0.5, 0.5, 0.5);
        out.append({QRectF(outer.left(), outer.top(), outer.width(), 1.0), border});
        out.append({QRectF(outer.left(), outer.bottom() - 1.0, outer.width(), 1.0), border});
        out.append({QRectF(outer.left(), outer.top(), 1.0, outer.height()), border});
        out.append({QRectF(outer.right() - 1.0, outer.top(), 1.0, outer.height()), border});
    }
}

QImage SceneBackground::emptySceneImage(const CanvasScene& scene, QRectF* target)
{
    if (scene.emptyText.isEmpty()) {
        return QImage();
    }
    const QRect box = QFontMetrics(scene.font)
                          .boundingRect(scene.viewportRect, Qt::AlignCenter, scene.emptyText)
                          .adjusted(-2, -2, 2, 2);
    const qreal dpr = scene.devicePixelRatio;
    QImage image(QSizeF(QSizeF(box.size()) * dpr).toSize(), QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setFont(scene.font);
    painter.setPen(Qt::white);
    painter.translate(-box.topLeft());
    painter.drawText(scene.viewportRect, Qt::AlignCenter, scene.emptyText);
    painter.end();
    *target = QRectF(box);
    return image;
}
