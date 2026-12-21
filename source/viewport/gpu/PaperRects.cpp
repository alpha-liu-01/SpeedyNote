// ============================================================================
// PaperRects - Implementation
// ============================================================================

#include "PaperRects.h"

#include "../CanvasScene.h"

#include <QFontMetrics>
#include <QPainter>

#include <cmath>

void appendPaperRects(const CanvasScene& scene, QVector<SolidRect>& out)
{
    const auto toViewport = [&scene](const QRectF& doc) {
        return QRectF((doc.topLeft() - scene.pan) * scene.zoom, doc.size() * scene.zoom);
    };

    if (scene.mode == CanvasScene::Mode::Paged) {
        const QColor border(180, 180, 180);  // As QPainterCanvasRenderer::drawPage
        for (const SceneContainer& sc : scene.containers) {
            if (!sc.container.content) {
                continue;
            }
            const QRectF page = toViewport(QRectF(sc.container.originDoc,
                                                  sc.container.content->size));
            out.append({page, sc.paperColor});
            // One logical pixel wide, centred on the page's edge. The bars
            // overlap in the corners: butted together, their antialiased ends
            // would let the paper show through.
            const QRectF outer = page.adjusted(-0.5, -0.5, 0.5, 0.5);
            out.append({QRectF(outer.left(), outer.top(), outer.width(), 1.0), border});
            out.append({QRectF(outer.left(), outer.bottom() - 1.0, outer.width(), 1.0), border});
            out.append({QRectF(outer.left(), outer.top(), 1.0, outer.height()), border});
            out.append({QRectF(outer.right() - 1.0, outer.top(), 1.0, outer.height()), border});
        }
        return;
    }

    if (scene.mode == CanvasScene::Mode::Edgeless) {
        // Tiles abut: snapped to device pixels, neighbours share the same edge
        // and no antialiased seam shows between them.
        const qreal dpr = scene.devicePixelRatio;
        const auto snap = [dpr](qreal v) { return std::round(v * dpr) / dpr; };
        const QSizeF tileSize(Document::EDGELESS_TILE_SIZE, Document::EDGELESS_TILE_SIZE);
        for (const SceneContainer& sc : scene.containers) {
            if (!sc.drawBackground) {
                continue;
            }
            const QRectF tile = toViewport(QRectF(sc.container.originDoc, tileSize));
            const QPointF topLeft(snap(tile.left()), snap(tile.top()));
            const QPointF bottomRight(snap(tile.right()), snap(tile.bottom()));
            out.append({QRectF(topLeft, bottomRight),
                        sc.container.content ? sc.container.content->backgroundColor
                                             : scene.edgeless.defaultBackgroundColor});
        }
    }
}

QImage emptySceneImage(const CanvasScene& scene, QRectF* target)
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
