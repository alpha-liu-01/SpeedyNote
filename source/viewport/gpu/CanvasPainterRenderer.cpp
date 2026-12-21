// ============================================================================
// CanvasPainterRenderer - Implementation
// ============================================================================

#include "CanvasPainterRenderer.h"

#include <QCanvasPainter>

void CanvasPainterRenderer::releaseResources()
{
    m_emptyImage = QCanvasImage();
    m_emptyViewport = QRect();
}

void CanvasPainterRenderer::beginFrame(const CanvasScene& scene, const RenderTarget& target)
{
    m_painter = target.painter;
    if (m_clearColor != scene.backgroundColor) {
        const QRectF all(scene.viewportRect);
        m_painter->setFillStyle(scene.backgroundColor);
        m_painter->fillRect(all.x(), all.y(), all.width(), all.height());
    }
}

void CanvasPainterRenderer::drawContainers(const CanvasScene& scene)
{
    if (scene.mode == CanvasScene::Mode::Empty) {
        if (m_emptyImage.isNull() || m_emptyViewport != scene.viewportRect) {
            if (!m_emptyImage.isNull()) {
                m_painter->removeImage(m_emptyImage);
            }
            const QImage image = emptySceneImage(scene, &m_emptyTarget);
            m_emptyImage = image.isNull() ? QCanvasImage() : m_painter->addImage(image);
            m_emptyViewport = scene.viewportRect;
        }
        if (!m_emptyImage.isNull()) {
            m_painter->drawImage(m_emptyImage, m_emptyTarget.x(), m_emptyTarget.y(),
                                 m_emptyTarget.width(), m_emptyTarget.height());
        }
        return;
    }

    m_rects.clear();
    appendPaperRects(scene, m_rects);
    for (const SolidRect& r : std::as_const(m_rects)) {
        m_painter->setFillStyle(r.color);
        m_painter->fillRect(r.rect.x(), r.rect.y(), r.rect.width(), r.rect.height());
    }
}

void CanvasPainterRenderer::endFrame()
{
    m_painter = nullptr;
}
