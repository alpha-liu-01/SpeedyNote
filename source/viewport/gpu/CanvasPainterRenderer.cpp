// ============================================================================
// CanvasPainterRenderer - Implementation
// ============================================================================

#include "CanvasPainterRenderer.h"

#include "DashPath.h"
#include "InkRibbon.h"

#include <QCanvasImagePattern>
#include <QCanvasPainter>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace {

constexpr qint64 kInkBudget = 64ll << 20;
constexpr qint64 kImageBudget = 64ll << 20;

/// How far the zoom may move before cached edges are rebuilt: they are then
/// between 0.7 and 1.4 times as soft as they should be.
constexpr qreal kEdgeZoomRange = M_SQRT2;

/// A fill's soft edge, in device pixels (QCPAINTER_ANTIALIAS_MULTIPLIER).
constexpr qreal kEdgePx = 1.25;

/// Thin runs get a harder edge: the correction below then only has to act on
/// lines under about a pixel, and leaves the others at full strength.
constexpr qreal kThinRunPx = 2.2;
constexpr qreal kThinRunEdge = 0.6;

/// Opacity that gives a thin run its proper weight. Canvas Painter insets a
/// fill by half its edge; a shape thinner than the edge turns inside out, is
/// filled all the same, and comes out up to two edges wide. @p width is the
/// true width in edges; the drawn weight is the integral across such a stroke.
qreal thinStrokeOpacity(qreal width)
{
    if (width >= 2.0) {
        return 1.0;
    }
    const qreal drawn = width < 1.0 ? 2.0 - 0.74 * width : 1.26 + 0.74 * (width - 1.0);
    return std::min(1.0, width / drawn);
}

/// The outline of a stroke with its round caps, as one closed subpath, so a
/// translucent stroke blends once however often it crosses itself.
/// Returns the points added.
int addOutline(const QVector<InkPoint>& ribbon, QCanvasPath& path)
{
    int points = 0;
    const auto to = [&](const QPointF& p) {
        if (points++ == 0) {
            path.moveTo(p);
        } else {
            path.lineTo(p);
        }
    };
    // A half circle from the right edge round to the left one, or back.
    const auto cap = [&](const InkPoint& p, const QPointF& from) {
        const int steps = std::clamp(int(std::ceil(4.0 * std::sqrt(p.halfWidth))), 4, 24);
        const QPointF across(from.y(), -from.x());
        for (int i = 1; i < steps; ++i) {
            const qreal a = M_PI * i / steps;
            to(p.pos + (from * std::cos(a) + across * std::sin(a)) * p.halfWidth);
        }
    };
    for (const InkPoint& p : ribbon) {
        to(p.pos + p.normal * p.halfWidth);
    }
    cap(ribbon.last(), ribbon.last().normal);
    for (auto p = ribbon.crbegin(); p != ribbon.crend(); ++p) {
        to(p->pos - p->normal * p->halfWidth);
    }
    cap(ribbon.first(), -ribbon.first().normal);
    path.closePath();
    return points;
}

QVector4D premultiplied(const QColor& c)
{
    const float a = c.alphaF();
    return QVector4D(c.redF() * a, c.greenF() * a, c.blueF() * a, a);
}

/// Path groups are shared by every canvas in the window.
int nextPathGroup()
{
    static int last = 0;
    return ++last;
}

} // namespace

CanvasPainterRenderer::CanvasPainterRenderer()
    : m_cached(qEnvironmentVariableIntValue("SPEEDYNOTE_PAINTER_NOCACHE") == 0)
    , m_stockShaders(qEnvironmentVariableIntValue("SPEEDYNOTE_PAINTER_STOCK_SHADERS") != 0)
{
    m_fillBrush.setFragmentShader(QStringLiteral(":/gpu/painter_fill.frag.qsb"));
    m_strokeBrush.setFragmentShader(QStringLiteral(":/gpu/painter_fill.frag.qsb"));
    m_imageBrush.setFragmentShader(QStringLiteral(":/gpu/painter_image.frag.qsb"));
}

void CanvasPainterRenderer::releaseResources()
{
    m_ink.clear();
    m_images.clear();
}

void CanvasPainterRenderer::beginFrame(const CanvasScene& scene, const RenderTarget& target)
{
    m_painter = target.painter;
    m_dpr = target.dpr;
    m_ink.nextFrame();
    m_images.nextFrame();
    if (m_clearColor != scene.backgroundColor) {
        setFill(scene.backgroundColor);
        m_painter->fillRect(QRectF(scene.viewportRect));
    }
}

void CanvasPainterRenderer::setFill(const QColor& color)
{
    if (m_stockShaders) {
        m_painter->setFillStyle(color);
    } else {
        m_fillBrush.setData1(premultiplied(color));
        m_painter->setFillStyle(m_fillBrush);
    }
}

void CanvasPainterRenderer::setStroke(const QColor& color)
{
    if (m_stockShaders) {
        m_painter->setStrokeStyle(color);
    } else {
        m_strokeBrush.setData1(premultiplied(color));
        m_painter->setStrokeStyle(m_strokeBrush);
    }
}

void CanvasPainterRenderer::drawImage(const SceneImage& image)
{
    const QSize size = image.pixmap.size();
    if (size.isEmpty()) {
        return;
    }
    QCanvasImage* entry = m_images.find(image.pixmap.cacheKey());
    if (!entry) {
        entry = &m_images.insert(image.pixmap.cacheKey(),
                                 m_painter->addImage(image.pixmap.toImage()),
                                 4ll * size.width() * size.height());
    }
    const QRectF target(image.target.topLeft() / m_dpr, image.target.size() / m_dpr);
    if (!m_stockShaders) {
        // A custom brush has no image of its own: it samples the one of the
        // brush set before it.
        m_painter->setFillStyle(QCanvasImagePattern(*entry));
        const QRectF& s = image.source;
        const qreal sx = s.width() / target.width();
        const qreal sy = s.height() / target.height();
        m_imageBrush.setData1(QVector4D(float(s.x() - target.x() * sx),
                                        float(s.y() - target.y() * sy), float(sx), float(sy)));
        m_painter->setFillStyle(m_imageBrush);
        m_painter->save();
        m_painter->setAntialias(0);
        m_painter->fillRect(target);
        m_painter->restore();
    } else if (image.source == QRectF(0, 0, 1, 1)) {
        m_painter->drawImage(*entry, target);
    } else {
        const qreal w = entry->width();
        const qreal h = entry->height();
        const QRectF& s = image.source;
        m_painter->drawImage(*entry, QRectF(s.x() * w, s.y() * h, s.width() * w, s.height() * h),
                             target);
    }
}

void CanvasPainterRenderer::drawInk(const CanvasScene& scene, const SceneContainer& sc,
                                    int layerIndex, bool lassoLayer)
{
    const VectorLayer* layer = sc.container.content->layer(layerIndex);
    if (!layer || !layer->visible || layer->isEmpty()) {
        return;
    }
    const QSet<QString>* excluded =
        lassoLayer && !scene.lassoExcludedIds.isEmpty() ? &scene.lassoExcludedIds : nullptr;
    const size_t exclusion = excluded ? InkRibbon::exclusionKey(*excluded) : 0;

    LayerInk* ink = m_ink.find(layer);
    if (!ink || ink->revision != layer->revision() || ink->exclusion != exclusion) {
        if (ink) {
            m_painter->removePathGroup(ink->group);
        }
        LayerInk built;
        built.revision = layer->revision();
        built.exclusion = exclusion;
        built.group = nextPathGroup();
        QVector<InkPoint> ribbon;
        int strokesInRun = 0;
        qint64 points = 0;
        for (const VectorStroke& stroke : layer->strokes()) {
            if (excluded && excluded->contains(stroke.id)) {
                continue;
            }
            InkRibbon::build(stroke, ribbon);
            if (ribbon.isEmpty()) {
                continue;
            }
            // A fill has one colour, so every colour change starts a new run;
            // and one opacity correction, so every change of thickness too.
            if (built.runs.empty() || stroke.color.alpha() < 255
                || built.runs.back().color != stroke.color
                || std::abs(built.runs.back().thickness - stroke.baseThickness)
                    > 0.2 * stroke.baseThickness
                || strokesInRun >= InkRibbon::kChunkStrokes) {
                built.runs.push_back({QCanvasPath(), QRectF(), stroke.color, stroke.baseThickness});
                strokesInRun = 0;
            }
            InkRun& run = built.runs.back();
            points += addOutline(ribbon, run.path);
            run.bounds |= InkRibbon::bounds(stroke);
            for (const InkPoint& p : std::as_const(ribbon)) {
                run.widthSum += 2.0 * p.halfWidth;
            }
            run.widthCount += int(ribbon.size());
            ++strokesInRun;
        }
        // Per outline point: about three 16-byte vertices kept twice (CPU and
        // GPU), three indices, and the path's own command and coordinates.
        ink = &m_ink.insert(layer, std::move(built), points * 120);
    }

    const qreal zoom = scene.zoom;
    if (ink->edgeZoom <= 0 || zoom > ink->edgeZoom * kEdgeZoomRange
        || zoom < ink->edgeZoom / kEdgeZoomRange) {
        if (ink->edgeZoom > 0) {
            m_painter->removePathGroup(ink->group);  // or the old edges stay cached too
        }
        ink->edgeZoom = zoom;
    }

    const qreal margin = 2.0 / zoom;
    const QRectF view = QRectF(scene.pan - sc.container.originDoc,
                               QSizeF(scene.viewportRect.size()) / zoom)
                            .adjusted(-margin, -margin, margin, margin);
    m_painter->save();
    m_painter->translate(SceneBackground::originPx(scene, sc) / m_dpr);
    m_painter->scale(zoom);
    const qreal edgeZoom = m_cached ? ink->edgeZoom : zoom;
    for (const InkRun& run : ink->runs) {
        if (run.bounds.intersects(view)) {
            const qreal width = run.widthSum / run.widthCount * m_dpr;  // px at zoom 1
            const qreal softness = width * edgeZoom < kThinRunPx ? kThinRunEdge : 1.0;
            // Cached edges are in container units, and only right at the zoom
            // they were made for
            m_painter->setAntialias(m_cached ? softness / edgeZoom : softness);
            m_painter->setGlobalAlpha(
                thinStrokeOpacity(width * zoom / (kEdgePx * softness * zoom / edgeZoom)));
            setFill(run.color);
            m_painter->fill(run.path, m_cached ? ink->group : -1);  // non-zero is the default
        }
    }
    m_painter->restore();
}

void CanvasPainterRenderer::drawContainers(const CanvasScene& scene)
{
    if (scene.mode == CanvasScene::Mode::Empty) {
        if (m_emptyImage.isNull() || m_emptyViewport != scene.viewportRect
            || m_emptyImage.devicePixelRatio() != scene.devicePixelRatio) {
            m_emptyImage = QPixmap::fromImage(
                SceneBackground::emptySceneImage(scene, &m_emptyTarget));
            m_emptyViewport = scene.viewportRect;
        }
        drawImage({m_emptyImage, QRectF(m_emptyTarget.topLeft() * m_dpr,
                                        m_emptyTarget.size() * m_dpr), QRectF(0, 0, 1, 1)});
        return;
    }

    const auto fillRects = [this] {
        for (const SolidRect& r : std::as_const(m_rects)) {
            setFill(r.color);
            m_painter->fillRect(r.rect);
        }
    };
    m_rects.clear();
    SceneBackground::appendPaper(scene, m_rects);
    fillRects();

    // One stroke call per run of equal colours
    m_lines.clear();
    SceneBackground::appendPattern(scene, m_lines);
    m_painter->setLineWidth(1.0);
    m_painter->setLineCap(QCanvasPainter::LineCap::Butt);
    for (qsizetype i = 0; i < m_lines.size();) {
        const QColor color = m_lines[i].color;
        m_painter->beginPath();
        for (; i < m_lines.size() && m_lines[i].color == color; ++i) {
            m_painter->moveTo(m_lines[i].line.p1());
            m_painter->lineTo(m_lines[i].line.p2());
        }
        setStroke(color);
        m_painter->stroke();
    }

    m_sceneImages.clear();
    SceneBackground::appendImages(scene, m_sceneImages);
    for (const SceneImage& image : std::as_const(m_sceneImages)) {
        drawImage(image);
    }
    m_sceneImages.clear();

    // Ink. Pages one after the other; edgeless layer by layer across all
    // tiles, because strokes reach over tile edges.
    if (scene.mode == CanvasScene::Mode::Edgeless) {
        int maxLayers = 0;
        for (const SceneContainer& sc : scene.containers) {
            if (sc.container.content) {
                maxLayers = std::max(maxLayers, int(sc.container.content->layerCount()));
            }
        }
        for (int layer = 0; layer < maxLayers; ++layer) {
            for (const SceneContainer& sc : scene.containers) {
                if (sc.container.content && layer < sc.container.content->layerCount()) {
                    drawInk(scene, sc, layer, layer == scene.edgeless.lassoLayer);
                }
            }
        }
    } else {
        for (const SceneContainer& sc : scene.containers) {
            for (int layer = 0; sc.container.content && layer < sc.container.content->layerCount();
                 ++layer) {
                drawInk(scene, sc, layer, layer == sc.lassoLayer);
            }
        }
    }

    m_rects.clear();
    SceneBackground::appendBorders(scene, m_rects);
    fillRects();
}

void CanvasPainterRenderer::drawOverlays(const OverlayList& overlays)
{
    // R3.5: only the lasso path.
    for (const OverlayItem& item : overlays) {
        if (item.kind != OverlayItem::Kind::Pixmap || !item.path) {
            continue;
        }
        QPen pen = item.pen;
        if (pen.isCosmetic()) {
            pen.setWidthF(pen.widthF() / m_dpr);  // cosmetic widths are device pixels
        }
        setStroke(pen.color());
        m_painter->setLineWidth(pen.widthF());
        m_painter->setLineCap(QCanvasPainter::LineCap::Square);  // QPen's default
        m_painter->beginPath();
        for (const QPolygonF& dash : dashPath(item.pathTransform.map(*item.path), pen)) {
            m_painter->moveTo(dash.first());
            for (qsizetype i = 1; i < dash.size(); ++i) {
                m_painter->lineTo(dash[i]);
            }
        }
        m_painter->stroke();
    }
}

void CanvasPainterRenderer::endFrame()
{
    m_ink.trim(kInkBudget, [this](LayerInk& ink) { m_painter->removePathGroup(ink.group); });
    m_images.trim(kImageBudget, [this](QCanvasImage& image) { m_painter->removeImage(image); });
    m_painter = nullptr;
}
