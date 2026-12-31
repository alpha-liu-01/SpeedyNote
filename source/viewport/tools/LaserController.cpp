// ============================================================================
// LaserController - Implementation
// ============================================================================

#include "LaserController.h"

#include "../InputRouter.h"
#include "../InputSystem.h"
#include "../ViewportCamera.h"

#include <QLineF>
#include <QPolygonF>

#include <cmath>
#include <utility>

LaserController::LaserController(ViewportServices& services)
    : ToolController(services)
{
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] { tick(); });
}

// ============================================================================
// Pointer
// ============================================================================

void LaserController::press(const PointerEvent& pe)
{
    m_timer.stop();
    if (m_strength < 1.0) {
        // Caught while it fades: all of it is back
        m_strength = 1.0;
        repaint(bounds());
    }
    m_pressed = true;
    if (!glows()) {
        const QPointF at = m_services.camera().viewportToDocument(pe.viewportPos);
        m_origin = QPointF(std::floor(at.x()), std::floor(at.y()));
        m_thickness = kWidth / m_services.camera().zoom();
    }
    VectorStroke line;
    line.id = QString::number(++m_drawn);
    line.color = m_color;
    line.baseThickness = m_thickness;
    m_lines.append(line);
    m_last.clear();
    add(m_services.camera().viewportToDocument(pe.viewportPos));
}

void LaserController::move(const PointerEvent& pe)
{
    if (m_pressed) {
        add(m_services.camera().viewportToDocument(pe.viewportPos));
    }
}

void LaserController::release(const PointerEvent&)
{
    end();
    m_services.finishPointerSequence();
}

void LaserController::abandon()
{
    if (!m_pressed) {
        return;
    }
    const QVector<StrokePoint>& line = m_lines.last().points;
    qreal length = 0.0;
    for (int i = 1; i < line.size(); ++i) {
        length += QLineF(line.at(i - 1).pos, line.at(i).pos).length();
    }
    if (length * m_services.camera().zoom() < kMeantPixels) {
        m_points -= int(line.size());
        m_lines.removeLast();
        m_services.requestRepaint();
    }
    end();
}

void LaserController::deactivate(ToolType, ToolType)
{
    // What glows stays as long as it would have
    end();
}

void LaserController::end()
{
    if (!std::exchange(m_pressed, false)) {
        return;
    }
    m_last.clear();
    if (glows()) {
        m_lines.last().updateBoundingBox();
    }
    m_ended = InputSystem::nowMs();
    if (glows()) {
        m_timer.start(int(kStays));
        repaint(bounds());  // the dot at its end
    }
}

void LaserController::add(const QPointF& documentPos)
{
    const qreal zoom = m_services.camera().zoom();
    const QPointF at = documentPos - m_origin;
    if (!m_last.isEmpty() && QLineF(m_last.last(), at).length() * zoom < kPointDistance) {
        return;
    }
    QVector<StrokePoint>& line = m_lines.last().points;
    const auto append = [&line](const QPointF& pos) {
        StrokePoint point;
        point.pos = pos;
        line.append(point);
    };

    // Drawn like the pen's strokes, a curve through all points. But fingers report only
    // 60 points a second, and of those that are far apart one would see the corners.
    // Never changes more than the last point: see LiveInkMesh.
    if (m_last.size() >= 2) {
        const QPointF p1 = m_last.at(m_last.size() - 2), p2 = m_last.last();
        const QPointF p0 = m_last.size() > 2 ? m_last.first() : p1;
        const int steps = qBound(1, int(std::ceil(QLineF(p1, p2).length() * zoom / kWideGap)), 8);
        if (steps > 1) {
            line.removeLast();
            for (int i = 1; i <= steps; ++i) {
                const qreal t = qreal(i) / steps, t2 = t * t, t3 = t2 * t;
                append(0.5 * (2.0 * p1 + (p2 - p0) * t + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - at) * t2
                              + (3.0 * p1 - p0 - 3.0 * p2 + at) * t3));
            }
            m_points += steps - 1;
        }
    }
    append(at);
    ++m_points;

    // The curve changes up to two points back, and swings out a little
    QPolygonF changed(m_last);
    changed << at;
    const QRectF rect = changed.boundingRect().translated(m_origin);
    const qreal swing = qMax(rect.width(), rect.height()) / 4.0;
    repaint(rect.adjusted(-swing, -swing, swing, swing));
    m_last << at;
    if (m_last.size() > 3) {
        m_last.removeFirst();
    }

    if (m_points > kMostPoints) {
        VectorStroke& oldest = m_lines.first();
        const int gone = qMin(int(oldest.points.size()), kMostPoints / 10);
        repaint(bounds());
        m_points -= gone;
        if (gone == oldest.points.size() && m_lines.size() > 1) {
            m_lines.removeFirst();
        } else {
            oldest.points.remove(0, gone);
            oldest.updateBoundingBox();
        }
    }
}

// ============================================================================
// Fading
// ============================================================================

void LaserController::tick()
{
    if (m_pressed || !glows()) {
        return;
    }
    const qint64 fadesFor = InputSystem::nowMs() - m_ended - kStays;
    if (fadesFor >= kFades) {
        clear();
        return;
    }
    if (fadesFor >= 0) {
        m_strength = 1.0 - qreal(fadesFor) / kFades;
        repaint(bounds());
    }
    m_timer.start(fadesFor < 0 ? int(-fadesFor) : 15);
}

void LaserController::clear()
{
    m_timer.stop();
    m_pressed = false;
    m_last.clear();
    m_strength = 1.0;
    if (glows()) {
        const QRectF gone = bounds();
        m_lines.clear();
        m_points = 0;
        repaint(gone);
    }
}

// ============================================================================
// Look
// ============================================================================

QRectF LaserController::bounds() const
{
    // Not united(), for which a dot is nothing
    qreal left = 0, top = 0, right = 0, bottom = 0;
    bool first = true;
    for (const VectorStroke& line : m_lines) {
        for (const StrokePoint& point : line.points) {
            const QPointF& at = point.pos;
            left = first ? at.x() : qMin(left, at.x());
            top = first ? at.y() : qMin(top, at.y());
            right = first ? at.x() : qMax(right, at.x());
            bottom = first ? at.y() : qMax(bottom, at.y());
            first = false;
        }
    }
    // With what the curve swings out between the points
    const qreal swing = kWideGap / m_services.camera().zoom();
    return QRectF(QPointF(left, top), QPointF(right, bottom))
        .translated(m_origin).adjusted(-swing, -swing, swing, swing);
}

void LaserController::repaint(const QRectF& documentRect)
{
    const qreal reach = qMax(kWidth, kDot) / 2.0 + 2.0;
    const ViewportCamera& camera = m_services.camera();
    const QRectF rect(camera.documentToViewport(documentRect.topLeft()),
                      camera.documentToViewport(documentRect.bottomRight()));
    // Zoomed in, it can reach further than an int
    const QRectF seen = rect.adjusted(-reach, -reach, reach, reach)
                            .intersected(QRectF(m_services.viewportRect()));
    if (!seen.isEmpty()) {
        m_services.requestRepaint(seen.toAlignedRect());
    }
}

void LaserController::contributeOverlays(OverlayList& out, OverlaySlot slot)
{
    if (slot != OverlaySlot::Cursor || !glows()) {
        return;
    }
    // It fades by getting thinner: a see-through line would be darker where it
    // crosses another one.
    const QTransform toView = m_services.camera().toViewport(m_origin);
    out << Overlay::lines(m_lines, toView, kWidth * m_strength, m_pressed);
    // The cursor is hidden under a pen, and a finger has none.
    if (m_pressed) {
        out << Overlay::ellipse(toView.map(m_lines.last().points.last().pos), kDot / 2, kDot / 2,
                                Qt::NoPen, m_color);
    }
}

void LaserController::updateCursor()
{
    m_services.setToolCursor(m_cursor.get(m_color, kDot, m_services.viewportDpr()));
}

void LaserController::setColor(const QColor& color)
{
    if (m_color != color) {
        m_color = color;
        for (VectorStroke& line : m_lines) {
            line.color = color;
        }
        repaint(bounds());
    }
}
