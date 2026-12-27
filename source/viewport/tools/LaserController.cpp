// ============================================================================
// LaserController - Implementation
// ============================================================================

#include "LaserController.h"

#include "../InputRouter.h"
#include "../InputSystem.h"
#include "../ViewportCamera.h"

#include <QLineF>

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
    m_lines.append(QPolygonF());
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
    const QPolygonF& line = m_lines.last();
    qreal length = 0.0;
    for (int i = 1; i < line.size(); ++i) {
        length += QLineF(line.at(i - 1), line.at(i)).length();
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
    m_ended = InputSystem::nowMs();
    if (glows()) {
        m_timer.start(int(kStays));
        repaint(bounds());  // the dot at its end
    }
}

void LaserController::add(const QPointF& at)
{
    const qreal zoom = m_services.camera().zoom();
    QPolygonF& line = m_lines.last();
    if (!m_last.isEmpty() && QLineF(m_last.last(), at).length() * zoom < kPointDistance) {
        return;
    }

    // Fingers report 60 points a second, which are corners when they move fast. The
    // line is a curve up to the last point but one, and straight from there.
    qsizetype changed = qMax(qsizetype(0), line.size() - 1);
    if (m_last.size() >= 2) {
        const QPointF p1 = m_last.at(m_last.size() - 2), p2 = m_last.last();
        const QPointF p0 = m_last.size() > 2 ? m_last.first() : p1;
        line.removeLast();
        changed = line.size() - 1;
        const int steps = qBound(1, int(QLineF(p1, p2).length() * zoom / kCurveStep), 16);
        for (int i = 1; i <= steps; ++i) {
            const qreal t = qreal(i) / steps, t2 = t * t, t3 = t2 * t;
            line << 0.5 * (2.0 * p1 + (p2 - p0) * t + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - at) * t2
                           + (3.0 * p1 - p0 - 3.0 * p2 + at) * t3);
        }
        m_points += steps - 1;
    }
    line << at;
    ++m_points;
    m_last << at;
    if (m_last.size() > 3) {
        m_last.removeFirst();
    }
    repaint(QPolygonF(line.mid(changed)).boundingRect());

    if (m_points > kMostPoints) {
        QPolygonF& oldest = m_lines.first();
        const int gone = qMin(int(oldest.size()), kMostPoints / 10);
        repaint(QPolygonF(oldest.mid(0, gone)).boundingRect());
        m_points -= gone;
        if (gone == oldest.size() && m_lines.size() > 1) {
            m_lines.removeFirst();
        } else {
            oldest.remove(0, gone);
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
    for (const QPolygonF& line : m_lines) {
        if (line.isEmpty()) {
            continue;
        }
        const QRectF r = line.boundingRect();
        left = first ? r.left() : qMin(left, r.left());
        top = first ? r.top() : qMin(top, r.top());
        right = first ? r.right() : qMax(right, r.right());
        bottom = first ? r.bottom() : qMax(bottom, r.bottom());
        first = false;
    }
    return QRectF(QPointF(left, top), QPointF(right, bottom));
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
    // It fades by getting thinner: see-through lines are darker at their joints
    // where a renderer draws them in pieces.
    const ViewportCamera& camera = m_services.camera();
    const QTransform toView = camera.toViewport(QPointF());
    const QPen pen(m_color, kWidth * m_strength, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    const auto dot = [&](const QPointF& at, qreal size) {
        out << Overlay::ellipse(toView.map(at), size / 2, size / 2, Qt::NoPen, m_color);
    };
    for (const QPolygonF& line : std::as_const(m_lines)) {
        if (line.size() == 1) {
            dot(line.first(), pen.widthF());
        } else {
            out << Overlay::path(&line, toView, pen);
        }
    }
    // The cursor is hidden under a pen, and a finger has none.
    if (m_pressed && !m_lines.last().isEmpty()) {
        dot(m_lines.last().last(), kDot);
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
        repaint(bounds());
    }
}
