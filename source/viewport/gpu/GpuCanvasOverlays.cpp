// ============================================================================
// GpuCanvasRenderer - overlays: selections, handles, cursors, highlights (R4
// Task 4.6)
// ============================================================================
// Lines, dashes, boxes and circles are shapes: boxes in any direction, that a
// shader gives their edges and dashes. Nothing is kept for them, because most
// change with every frame they are seen in. Selected strokes are ink like any
// other, meshed once and then only moved. What is left, which is text, QPainter
// draws into small textures.
//
// Items are in the space of a container, the document or the view. The first two
// move by whole pixels, as their contents do (SceneBackground::originPx), so that
// a highlight stays on its text and a stroke where it was when it is selected.
// ============================================================================

#include "GpuCanvasRenderer.h"

#include "../CanvasScene.h"
#include "../QPainterCanvasRenderer.h"

#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QVector2D>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

/// Text over the canvas.
constexpr qint64 kLabelBudget = 4ll << 20;
/// Points of a line closer than this are left out, in device pixels: a pen adds
/// hundreds per second.
constexpr qreal kPointDistance = 1.5;
/// Cosine of the angle at which a line turns so sharply that both pieces go on
/// to the outside of the corner. Below that they meet without any gap to see.
constexpr qreal kSharp = 0.9;
/// Selected strokes are meshed from near their own origin where floats would
/// lose too much of a coordinate, far out on an edgeless canvas.
constexpr qreal kFarOut = 65536.0;

/// How much longer @p t makes things, or 0 if not everything by the same.
qreal scaleOf(const QTransform& t)
{
    const qreal scale = std::hypot(t.m11(), t.m12());
    const qreal slack = 1e-6 * scale;
    const bool turnsOnly = t.isAffine() && std::abs(t.m11() - t.m22()) <= slack
        && std::abs(t.m12() + t.m21()) <= slack;
    return turnsOnly ? scale : 0.0;
}

QTransform moved(const QTransform& t, const QPointF& to)
{
    return QTransform(t.m11(), t.m12(), t.m21(), t.m22(), to.x(), to.y());
}

} // namespace

// ============================================================================
// Shapes
// ============================================================================

void GpuCanvasRenderer::addShape(const Shape& shape)
{
    const float reach = std::hypot(shape.half[0], shape.half[1]) + shape.outline + 1.0f;
    const QSize view = viewPixels();
    if (shape.color[3] <= 0.0f || shape.centre[0] + reach < 0.0f || shape.centre[1] + reach < 0.0f
        || shape.centre[0] - reach > float(view.width())
        || shape.centre[1] - reach > float(view.height())) {
        return;
    }
    addSolidStep();
    static_assert(sizeof(Shape) == 2 * sizeof(Instance));
    const int first = int(m_instances.size());
    m_instances.resize(first + 2);
    std::memcpy(&m_instances[first], &shape, sizeof(Shape));
    addStep(Step::Kind::Shapes, first, 2);
}

GpuCanvasRenderer::Shape GpuCanvasRenderer::shapeOf(const QPointF& centre, const QPointF& along,
                                                    qreal halfLength, qreal halfWidth,
                                                    const QColor& color, qreal opacity)
{
    const float alpha = color.alphaF() * float(opacity);
    Shape s{};
    s.centre[0] = float(centre.x());
    s.centre[1] = float(centre.y());
    s.along[0] = float(along.x());
    s.along[1] = float(along.y());
    s.half[0] = float(halfLength);
    s.half[1] = float(halfWidth);
    s.color[0] = color.redF() * alpha;
    s.color[1] = color.greenF() * alpha;
    s.color[2] = color.blueF() * alpha;
    s.color[3] = alpha;
    return s;
}

/// The line through @p points, in device pixels, as QPainter draws it with
/// @p pen. @p scale: pixels per unit of the pen's width.
void GpuCanvasRenderer::addLine(const QPolygonF& points, bool closed, const QPen& pen, qreal scale,
                                qreal opacity)
{
    // Up to a pixel wide QPainter draws lines a pixel wide, and dashes without
    // their caps
    const qreal wide = pen.isCosmetic() ? pen.widthF() : pen.widthF() * scale;
    const qreal width = std::max<qreal>(1.0, wide);
    const qreal capped = pen.capStyle() == Qt::FlatCap || wide <= 1.0 ? 0.0 : width / 2.0;
    const QList<qreal> pattern = pen.style() == Qt::SolidLine ? QList<qreal>() : pen.dashPattern();
    const bool dashed = pattern.size() == 2;
    const qreal period = dashed ? (pattern.at(0) + pattern.at(1)) * width : 0.0;
    const bool round = pen.capStyle() == Qt::RoundCap && !dashed;

    QVector<QPointF>& kept = m_linePoints;
    kept.clear();
    for (int i = 0; i < points.size(); ++i) {
        const QPointF d = kept.isEmpty() ? QPointF() : points.at(i) - kept.last();
        const bool near = QPointF::dotProduct(d, d) < kPointDistance * kPointDistance;
        if (kept.isEmpty() || !near) {
            kept.append(points.at(i));
        } else if (i + 1 == points.size() && !closed && !d.isNull()) {
            if (kept.size() > 1) {
                kept.last() = points.at(i);
            } else {
                kept.append(points.at(i));  // short, but a line
            }
        }
    }
    if (closed && kept.size() > 1) {
        kept.append(kept.first());
    }

    qreal length = dashed ? pen.dashOffset() * width : 0.0;
    QPointF before = closed && kept.size() > 2 ? kept.last() - kept.at(kept.size() - 2) : QPointF();
    if (const qreal l = std::hypot(before.x(), before.y()); l > 0.0) {
        before /= l;
    }
    const int pieces = int(kept.size()) - 1;
    for (int i = 0; i < pieces; ++i) {
        const QPointF from = kept.at(i), to = kept.at(i + 1);
        const auto unit = [](const QPointF& d) {
            const qreal l = std::hypot(d.x(), d.y());
            return l > 0.0 ? d / l : QPointF(1, 0);
        };
        const QPointF along = unit(to - from);
        const qreal l = std::hypot(to.x() - from.x(), to.y() - from.y());
        const QPointF after = i + 1 < pieces ? unit(kept.at(i + 2) - to)
                                             : closed ? unit(kept.at(1) - kept.at(0)) : QPointF();
        // At its ends a line has its cap, at corners it goes on to the outside,
        // and anywhere else it stops exactly where the next piece begins
        const auto beyond = [&](const QPointF& next, bool* hard) {
            if (next.isNull()) {
                return round ? width / 2.0 : capped;
            }
            const qreal cosine = QPointF::dotProduct(along, next);
            *hard = !round && cosine >= kSharp;
            if (round || *hard) {
                return round ? width / 2.0 : 0.0;
            }
            const qreal sine = std::sqrt(std::max(0.0, 1.0 - cosine * cosine));
            return width / 2.0 * (cosine > 0.0 ? (1.0 - cosine) / sine : sine);
        };
        bool hardStart = false, hardEnd = false;
        const qreal start = beyond(before, &hardStart), end = beyond(after, &hardEnd);
        Shape s = shapeOf((from + to) / 2.0 + along * (end - start) / 2.0, along,
                          (l + start + end) / 2.0, width / 2.0, pen.color(), opacity);
        if (round) {
            s.radius = float(width / 2.0);
        }
        if (dashed) {
            s.dash[0] = float(period);
            s.dash[1] = float(pattern.at(0) * width + 2 * capped);
            s.dash[2] = float(std::fmod(length - start + capped + period, period));
        }
        s.hardEnds = float((hardStart ? 1 : 0) + (hardEnd ? 2 : 0));
        addShape(s);
        length += l;
        before = along;
    }
}

/// Fills @p box, a rectangle after @p t.
void GpuCanvasRenderer::addBox(const QRectF& box, const QTransform& t, qreal radius,
                               const QColor& color, qreal opacity)
{
    const QPointF centre = t.map(box.center());
    const qreal scale = scaleOf(t);
    const QPointF along(t.m11() / scale, t.m12() / scale);
    Shape s = shapeOf(centre, along, std::abs(box.width()) * scale / 2.0,
                      std::abs(box.height()) * scale / 2.0, color, opacity);
    if (radius <= 0.0 && along.y() == 0.0) {
        // Upright, so the cheaper solids do: some highlights fill the screen
        const qreal dpr = m_target.dpr;
        QColor faded = color;
        faded.setAlphaF(float(color.alphaF() * opacity));
        m_rects.append({QRectF((centre.x() - s.half[0]) / dpr, (centre.y() - s.half[1]) / dpr,
                               2 * s.half[0] / dpr, 2 * s.half[1] / dpr), faded});
        return;
    }
    s.radius = float(std::min({radius * scale, qreal(s.half[0]), qreal(s.half[1])}));
    addShape(s);
}

// ============================================================================
// Items
// ============================================================================

/// Items [@p begin, @p end) of @p items; @p toPixels maps their space to device
/// pixels.
void GpuCanvasRenderer::addOverlays(const OverlayList& items, int begin, int end,
                                    const QTransform& toPixels)
{
    for (int i = begin; i < end; ++i) {
        const OverlayItem& item = items.at(i);
        if (item.kind == OverlayItem::Kind::Strokes) {
            addSelectedStrokes(item, toPixels);
        } else if (item.kind == OverlayItem::Kind::Lines) {
            addLines(item, toPixels);
        } else if (item.kind == OverlayItem::Kind::Object) {
            addLiftedObject(item, toPixels);
        } else if (!addShapes(item, item.transform * toPixels)) {
            addLabel(item, item.transform * toPixels);
        }
    }
    addSolidStep();
}

/// False if @p item can't be made of shapes.
bool GpuCanvasRenderer::addShapes(const OverlayItem& item, const QTransform& t)
{
    using Kind = OverlayItem::Kind;
    const qreal scale = scaleOf(t);
    const bool fills = item.brush.style() != Qt::NoBrush;
    const bool lines = item.pen.style() != Qt::NoPen;
    const bool dashed = lines && item.pen.style() != Qt::SolidLine;
    if (scale <= 0.0 || (fills && item.brush.style() != Qt::SolidPattern)
        || (dashed && item.pen.dashPattern().size() != 2)) {
        return false;
    }
    const auto outline = [&](const QPolygonF& points, bool closed) {
        if (lines) {
            addLine(points, closed, item.pen, scale, item.opacity);
        }
    };

    switch (item.kind) {
    case Kind::Line:
        outline(QPolygonF({t.map(item.line.p1()), t.map(item.line.p2())}), false);
        return true;
    case Kind::Path:
        if (item.path) {
            outline((item.pathTransform * t).map(*item.path), false);
        }
        return true;
    case Kind::Rect:
        if (fills) {
            addBox(item.rect, t, 0.0, item.brush.color(), item.opacity);
        }
        outline(QPolygonF({t.map(item.rect.topLeft()), t.map(item.rect.topRight()),
                           t.map(item.rect.bottomRight()), t.map(item.rect.bottomLeft())}), true);
        return true;
    case Kind::Polygon: {
        if (fills) {
            // Only rectangles, turned: outlines of objects
            const QPolygonF& p = item.polygon;
            if (p.size() != 4) {
                return false;
            }
            const QPointF side = p.at(1) - p.at(0), down = p.at(3) - p.at(0);
            const qreal width = std::hypot(side.x(), side.y());
            const qreal height = std::hypot(down.x(), down.y());
            const QPointF off = p.at(0) + side + down - p.at(2);
            const qreal slack = 1e-3 * (width + height);
            if (width <= 0.0 || height <= 0.0 || std::hypot(off.x(), off.y()) > slack
                || std::abs(QPointF::dotProduct(side, down)) > slack * std::min(width, height)) {
                return false;
            }
            const QPointF along = side / width;
            const QPointF centre = (p.at(0) + p.at(2)) / 2.0;
            addBox(QRectF(-width / 2, -height / 2, width, height),
                   QTransform(along.x(), along.y(), -along.y(), along.x(), centre.x(), centre.y())
                       * t,
                   0.0, item.brush.color(), item.opacity);
        }
        outline(t.map(item.polygon), true);
        return true;
    }
    case Kind::RoundedRect:
    case Kind::Ellipse: {
        if (item.radiusX != item.radiusY) {
            return false;
        }
        const qreal radius = item.radiusX;
        const QRectF box = item.kind == Kind::RoundedRect
            ? item.rect : QRectF(item.centre.x() - radius, item.centre.y() - radius,
                                 2 * radius, 2 * radius);
        if (box.isEmpty() || radius <= 0.0) {
            return false;
        }
        if (fills) {
            addBox(box, t, radius, item.brush.color(), item.opacity);
        }
        if (dashed) {
            QPainterPath path;
            if (item.kind == Kind::Ellipse) {
                path.addEllipse(box);
            } else {
                path.addRoundedRect(box, radius, radius);
            }
            for (const QPolygonF& polygon : path.toSubpathPolygons(t)) {
                outline(polygon, true);
            }
        } else if (lines) {
            const qreal width = item.pen.isCosmetic() ? item.pen.widthF()
                                                      : item.pen.widthF() * scale;
            Shape s = shapeOf(t.map(box.center()), QPointF(t.m11(), t.m12()) / scale,
                              box.width() * scale / 2.0, box.height() * scale / 2.0,
                              item.pen.color(), item.opacity);
            s.radius = float(std::min({radius * scale, qreal(s.half[0]), qreal(s.half[1])}));
            s.outline = float(std::max<qreal>(1.0, width) / 2.0);
            addShape(s);
        }
        return true;
    }
    case Kind::Text:
    case Kind::Pixmap:   // see wantsOverlayPixmaps()
    case Kind::Object:
    case Kind::Strokes:
    case Kind::Lines:
        break;
    }
    return false;
}

/// What QPainter has to draw, as a texture that is kept until the item changes in
/// any way but its position. It goes to whole pixels, as text on screen does.
void GpuCanvasRenderer::addLabel(const OverlayItem& item, const QTransform& t)
{
    using Kind = OverlayItem::Kind;
    QRectF bounds;
    switch (item.kind) {
    case Kind::Text:
    case Kind::Rect:
    case Kind::RoundedRect: bounds = item.rect; break;
    case Kind::Polygon: bounds = item.polygon.boundingRect(); break;
    case Kind::Line: bounds = QRectF(item.line.p1(), item.line.p2()).normalized(); break;
    case Kind::Ellipse:
        bounds = QRectF(item.centre.x() - item.radiusX, item.centre.y() - item.radiusY,
                        2 * item.radiusX, 2 * item.radiusY);
        break;
    default: return;
    }
    const qreal reach = (item.pen.style() == Qt::NoPen ? 0.0 : item.pen.widthF()) + 2.0;
    const QTransform turn = moved(t, QPointF());
    const QRectF px = turn.mapRect(bounds.adjusted(-reach, -reach, reach, reach));
    const QSize size(int(std::ceil(px.width())), int(std::ceil(px.height())));
    const QSize view = viewPixels();
    const QPointF anchor = turn.map(bounds.topLeft());
    const QPointF topLeft = t.map(bounds.topLeft()) + px.topLeft() - anchor;
    const QRectF target(QPointF(std::round(topLeft.x()), std::round(topLeft.y())), size);
    if (size.isEmpty() || !target.intersects(QRectF(QPointF(0, 0), view))) {
        return;
    }

    // Everything the picture depends on, positions relative to the bounds
    size_t key = qHashMulti(0, int(item.kind), bounds.width(), bounds.height(), item.radiusX,
                            item.radiusY, item.text, item.font, item.textFlags, item.opacity,
                            item.antialias);
    key = qHashMulti(key, t.m11(), t.m12(), t.m21(), t.m22(), item.pen.color().rgba(),
                     item.pen.widthF(), int(item.pen.style()), item.pen.dashOffset(),
                     item.brush.color().rgba(), int(item.brush.style()));
    for (const QPointF& p : item.polygon) {
        key = qHashMulti(key, p.x() - bounds.x(), p.y() - bounds.y());
    }
    QPixmap* label = m_labels.find(key);
    if (!label) {
        // Not the format of the screen: see kPaintFormat in PictureSource.cpp
        QImage image(size, QImage::Format_RGBA8888_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setTransform(moved(t, turn.map(QPointF()) - px.topLeft()));
        OverlayItem plain = item;
        plain.transform = QTransform();
        QPainterCanvasRenderer::drawItem(painter, plain);
        painter.end();
        label = &m_labels.insert(key, QPixmap::fromImage(std::move(image)),
                                 4ll * size.width() * size.height());
    }
    addSolidStep();
    const int first = int(m_images.size());
    addImage({*label, target, QRectF(0, 0, 1, 1)}, m_images);
    addStep(Step::Kind::Images, first, int(m_images.size()) - first);
}

/// The ordinary widgets that lie on the canvas (CanvasWidgets).
void GpuCanvasRenderer::addWidgets()
{
    const qreal dpr = m_target.dpr;
    for (const CanvasWidgetLayer& widget : std::as_const(m_widgets)) {
        addOverlays(widget.items, 0, int(widget.items.size()),
                    QTransform::fromTranslate(widget.topLeft.x(), widget.topLeft.y())
                        * QTransform::fromScale(dpr, dpr));
        if (widget.picture.isNull()) {
            continue;
        }
        const QPointF at(std::round(widget.topLeft.x() * dpr), std::round(widget.topLeft.y() * dpr));
        const int first = int(m_images.size());
        addImage({widget.picture, QRectF(at, widget.picture.size()), QRectF(0, 0, 1, 1)}, m_images);
        addStep(Step::Kind::Images, first, int(m_images.size()) - first);
    }
}

// ============================================================================
// Selected strokes
// ============================================================================

/// Overlays come last in a frame. Until then nothing else may push it out.
void GpuCanvasRenderer::keepSelectedInk(bool selected)
{
    if (selected) {
        m_ink.find(kSelectionKey);
    } else {
        m_ink.remove(kSelectionKey);
        m_selectedPoints = SelectedPoints();
    }
    if (m_linesFrame != 0 && m_linesFrame + 1 >= m_frame) {
        m_ink.find(kLinesKey);
    } else {
        m_ink.remove(kLinesKey);
    }
}

/// The ink of @p strokes, at once: they have just left their layer, and must not
/// be gone for a frame. It is kept under @p key.
const GpuCanvasRenderer::LayerInk*
GpuCanvasRenderer::overlayInk(quint64 key, const QVector<VectorStroke>& strokes,
                              qreal tolerance)
{
    LayerInk* ink = m_ink.find(key);
    if (!ink) {
        LayerInk made;
        made.tolerance = tolerance;
        ink = &m_ink.insert(key, std::move(made), 0);
    }
    const auto same = [](const QVector<VectorStroke>& a, const QVector<VectorStroke>& b) {
        return a.constData() == b.constData() && a.size() == b.size();
    };
    if (!same(ink->strokes, strokes)) {
        updateInk(*ink, strokes, tolerance);
        m_ink.resize(key, ink->bytes);
    }

    // Finer once the zoom has settled, as for a layer
    const auto job = m_jobs.find(key);
    if (job != m_jobs.end()) {
        job->frame = m_frame;
        if (job->result->done) {
            job->future.waitForFinished();
            if (same(job->strokes, strokes)) {
                const LayerInk finer = uploadInk(*job);
                ink = &m_ink.insert(key, finer, finer.bytes);
            }
            m_jobs.erase(job);
        }
    } else if (ink->tolerance > tolerance * InkRibbon::kMaxExcess) {
        if (!m_zoomSettled) {
            m_needsFrame = true;
        } else if (m_wake) {
            startJob(key, 0, 0, strokes, tolerance);
        } else {
            LayerInk finer;
            updateInk(finer, strokes, tolerance);
            const qint64 bytes = finer.bytes;
            ink = &m_ink.insert(key, std::move(finer), bytes);
        }
    }
    return ink;
}

void GpuCanvasRenderer::addSelectedStrokes(const OverlayItem& item, const QTransform& toPixels)
{
    if (item.strokes.isEmpty()) {
        return;
    }
    QTransform view = item.transform * toPixels;
    const qreal scale = scaleOf(view);
    if (scale <= 0.0) {
        return;
    }
    // To where the layer had them
    view = moved(view, QPointF(std::floor(view.dx() + 0.5), std::floor(view.dy() + 0.5)));

    // The shader turns, scales and moves. Stretching bends the ribbons, so that
    // is done to the points.
    const QTransform& s = item.strokesTransform;
    const QTransform linear = moved(s, QPointF());
    const bool stretched = scaleOf(s) <= 0.0;
    const QPointF start = item.strokes.first().boundingBox.topLeft();
    const bool farOut = std::max(std::abs(start.x()), std::abs(start.y())) > kFarOut;
    const QPointF base = farOut ? QPointF(std::floor(start.x()), std::floor(start.y())) : QPointF();
    QTransform points = QTransform::fromTranslate(-base.x(), -base.y());
    if (stretched) {
        points *= linear;
    }
    QVector<VectorStroke> strokes = item.strokes;
    if (!points.isIdentity()) {
        SelectedPoints& made = m_selectedPoints;
        if (made.points != points || made.from.constData() != strokes.constData()
            || made.from.size() != strokes.size()) {
            made.from = strokes;
            made.points = points;
            made.strokes = strokes;
            for (VectorStroke& stroke : made.strokes) {
                for (StrokePoint& p : stroke.points) {
                    p.pos = points.map(p.pos);
                }
                stroke.updateBoundingBox();
            }
        }
        strokes = made.strokes;
    } else {
        m_selectedPoints = SelectedPoints();
    }
    const QPointF at = linear.map(base) + QPointF(s.dx(), s.dy());
    const QTransform place = (stretched ? QTransform() : linear)
        * QTransform::fromTranslate(at.x(), at.y()) * view;
    const qreal along = scaleOf(place);
    if (along <= 0.0) {
        return;  // scaled down to nothing
    }

    const LayerInk* ink = overlayInk(kSelectionKey, strokes, inkTolerance(along));

    const QVector2D perPixel(m_projection(0, 0), m_projection(1, 1));
    Placement p{};
    p.unit[0] = float(place.m11());
    p.unit[1] = float(place.m12());
    p.origin[0] = float(place.dx()) * perPixel.x() + m_projection(0, 3);
    p.origin[1] = float(place.dy()) * perPixel.y() + m_projection(1, 3);
    p.pixel[0] = perPixel.x();
    p.pixel[1] = perPixel.y();
    p.pixelsPerUnit = float(scale);
    const int placement = int(m_placements.size());
    m_placements.append(p);

    qreal thickest = 0.0;
    for (const VectorStroke& stroke : std::as_const(strokes)) {
        thickest = std::max(thickest, stroke.baseThickness);
    }
    const qreal reach = thickest * scale + 1.0;  // they don't get thinner with the rest
    const QRect clip(QPoint(0, 0), viewPixels());
    addSolidStep();
    const int first = int(m_inkDraws.size());
    for (const InkRun& run : ink->runs) {
        const QRectF seen = place.mapRect(run.bounds).adjusted(-reach, -reach, reach, reach);
        if (run.count > 0 && seen.intersects(QRectF(clip))) {
            m_inkDraws.append({run.vertices.get(), run.first, run.count, placement,
                               run.translucent, clip, true});
        }
    }
    addStep(Step::Kind::Ink, first, int(m_inkDraws.size()) - first);
}

/// Lines are ink, too: one piece each, so their edges are smooth where a chain of
/// shapes would cover the pixels at its joints twice. How wide they are is up to the
/// shader, so zooming and fading mesh nothing.
void GpuCanvasRenderer::addLines(const OverlayItem& item, const QTransform& toPixels)
{
    const QTransform view = item.strokesTransform * item.transform * toPixels;
    const qreal scale = scaleOf(view);
    if (scale <= 0.0 || item.strokes.isEmpty() || item.lineWidth <= 0.0) {
        return;
    }
    const qreal width = item.lineWidth * scaleOf(item.transform * toPixels);
    Placement p = placementAt(QPointF(view.dx(), view.dy()), scale);
    p.pixelsPerUnit = float(width / item.strokes.first().baseThickness);
    const int placement = int(m_placements.size());
    m_placements.append(p);
    m_linesFrame = m_frame;

    const qreal tolerance = inkTolerance(scale);
    QVector<VectorStroke> finished = item.strokes;
    if (item.growing) {
        finished.removeLast();
    }
    addSolidStep();
    if (!finished.isEmpty()) {
        const QRect clip(QPoint(0, 0), viewPixels());
        const int first = int(m_inkDraws.size());
        for (const InkRun& run : overlayInk(kLinesKey, finished, tolerance)->runs) {
            const QRectF seen = view.mapRect(run.bounds).adjusted(-width, -width, width, width);
            if (run.count > 0 && seen.intersects(QRectF(clip))) {
                m_inkDraws.append({run.vertices.get(), run.first, run.count, placement,
                                   run.translucent, clip});
            }
        }
        addStep(Step::Kind::Ink, first, int(m_inkDraws.size()) - first);
    }
    if (item.growing) {
        addGrowingInk(m_growingLine, m_lineTail, item.strokes.last(), QPointF(), tolerance, placement);
    }
}

void GpuCanvasRenderer::drawOverlays(const OverlayList& overlays)
{
    addOverlays(overlays, 0, int(overlays.size()),
                QTransform::fromScale(m_target.dpr, m_target.dpr));
    m_labels.trim(kLabelBudget, [](QPixmap&) {});
}
