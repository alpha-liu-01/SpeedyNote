// ============================================================================
// SceneBackground - Implementation
// ============================================================================

#include "SceneBackground.h"

#include "../CanvasScene.h"

#include <QFontMetrics>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace {

QRectF toViewport(const CanvasScene& scene, const QRectF& doc)
{
    return QRectF((doc.topLeft() - scene.pan) * scene.zoom, doc.size() * scene.zoom);
}

/// Lines every @p spacing inside @p doc, as Page::renderBackgroundPattern
/// draws them, without the ones out of view.
void appendLines(const CanvasScene& scene, const QRectF& doc, qreal spacing, bool vertical,
                 const QColor& color, QVector<PatternLine>& out)
{
    if (spacing <= 0) {
        return;
    }
    const QRectF box = toViewport(scene, doc);
    const QRectF view(scene.viewportRect);
    const QRectF shown = box.intersected(view);
    if (shown.isEmpty()) {
        return;
    }
    const qreal step = spacing * scene.zoom;
    const qreal start = vertical ? box.left() : box.top();
    const qreal end = vertical ? box.right() : box.bottom();
    const qreal from = vertical ? shown.left() : shown.top();
    const qreal to = std::min(end, (vertical ? shown.right() : shown.bottom()) + 1.0);
    for (qint64 i = std::max<qint64>(1, qint64((from - 1.0 - start) / step)); ; ++i) {
        const qreal at = start + i * step;
        if (at >= to) {
            break;
        }
        out.append({vertical ? QLineF(at, shown.top(), at, shown.bottom())
                             : QLineF(shown.left(), at, shown.right(), at), color});
    }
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
                        sc.container.content ? sc.container.content->backgroundColor
                                             : scene.edgeless.defaultBackgroundColor});
        }
    }
}

void SceneBackground::appendPattern(const CanvasScene& scene, QVector<PatternLine>& out)
{
    using Type = Page::BackgroundType;
    const auto append = [&](const QRectF& doc, Type type, const QColor& color, qreal grid,
                            qreal lines) {
        if (type == Type::Grid) {
            appendLines(scene, doc, grid, true, color, out);
            appendLines(scene, doc, grid, false, color, out);
        } else if (type == Type::Lines) {
            appendLines(scene, doc, lines, false, color, out);
        }
    };
    const QSizeF tileSize(Document::EDGELESS_TILE_SIZE, Document::EDGELESS_TILE_SIZE);
    const EdgelessSceneInfo& defaults = scene.edgeless;
    for (const SceneContainer& sc : scene.containers) {
        const Page* page = sc.container.content;
        if (scene.mode == CanvasScene::Mode::Paged && page) {
            append(QRectF(sc.container.originDoc, page->size), page->backgroundType,
                   page->gridColor, page->gridSpacing, page->lineSpacing);
        } else if (scene.mode == CanvasScene::Mode::Edgeless && sc.drawBackground) {
            const QRectF tile(sc.container.originDoc, tileSize);
            if (page) {
                append(tile, page->backgroundType, page->gridColor, page->gridSpacing,
                       page->lineSpacing);
            } else {
                append(tile, defaults.defaultBackgroundType, defaults.defaultGridColor,
                       defaults.defaultGridSpacing, defaults.defaultLineSpacing);
            }
        }
    }
}

void SceneBackground::appendImages(const CanvasScene& scene, QVector<SceneImage>& out)
{
    if (scene.mode != CanvasScene::Mode::Paged) {
        return;
    }
    const QRectF whole(0, 0, 1, 1);
    for (const SceneContainer& sc : scene.containers) {
        const Page* page = sc.container.content;
        if (!page) {
            continue;
        }
        const QPointF origin = originPx(scene, sc);
        const QSizeF pagePx = page->size * scene.zoom * scene.devicePixelRatio;
        if (page->backgroundType == Page::BackgroundType::Custom) {
            if (!page->customBackground.isNull()) {
                out.append({page->customBackground, QRectF(origin, pagePx), whole});
            }
            continue;
        }
        if (page->backgroundType != Page::BackgroundType::PDF || !sc.hasPdfPlan) {
            continue;
        }
        // Same choices as QPainterCanvasRenderer::drawPdfPlan
        const PdfTileCache::DrawPlan& plan = sc.pdfPlan;
        if (!plan.base.isNull()) {
            if (plan.baseIsFinal || plan.exact.isEmpty()) {
                out.append({plan.base, QRectF(origin, pagePx), whole});
            } else {
                for (const QRect& cell : plan.missing) {
                    out.append({plan.base, QRectF(cell).translated(origin),
                                QRectF(cell.x() / pagePx.width(), cell.y() / pagePx.height(),
                                       cell.width() / pagePx.width(),
                                       cell.height() / pagePx.height())});
                }
            }
        }
        for (const auto& [rect, pixmap] : plan.placeholders) {
            const bool needed = std::any_of(
                plan.missing.cbegin(), plan.missing.cend(),
                [&r = rect](const QRect& cell) { return r.intersects(QRectF(cell)); });
            if (needed) {
                out.append({pixmap, rect.translated(origin), whole});
            }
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
