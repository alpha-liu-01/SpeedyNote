// ============================================================================
// PageTurner - Implementation
// ============================================================================

#include "PageTurner.h"

// ===== Dragging =====

void PageTurner::beginDrag()
{
    m_way = Way::Open;
    m_mayTurn = false;
    m_start = m_wanted = m_camera.pan();
}

QPointF PageTurner::drag(QPointF delta)
{
    m_wanted += delta;
    const QPointF moved = (m_wanted - m_start) * m_camera.zoom();
    if (m_way == Way::Open && std::hypot(moved.x(), moved.y()) > kDecided) {
        m_way = std::abs(moved.x()) > std::abs(moved.y()) ? Way::Sideways : Way::UpAndDown;
    }

    const QPointF inside = m_camera.restingPan(m_camera.group(), m_wanted);
    const qreal over = m_wanted.x() - inside.x();
    m_wanted.setY(inside.y());  // no way back to go first when the finger turns around
    // Half a pixel: from where it began, the page can't move that way at all
    const QPointF atStart = m_camera.restingPan(m_camera.group(), m_start + QPointF(over, 0));
    const bool fromEdge = std::abs(atStart.x() - m_start.x()) * m_camera.zoom() < 0.5;
    if (qFuzzyIsNull(over) || !m_mayTurn || !fromEdge || m_way == Way::UpAndDown) {
        m_wanted = inside;
        return inside;
    }
    if (m_way == Way::Open) {
        return inside;
    }
    const int next = m_camera.group() + forward(over);
    if (next < 0 || next >= m_camera.groupCount()) {
        return inside + QPointF(over * kGivesWay, 0);
    }
    // No further than to the next one
    const qreal most = m_camera.restingPan(next, inside).x();
    if (std::abs(over) > std::abs(most - inside.x())) {
        m_wanted.setX(most);
    }
    return QPointF(m_wanted.x(), inside.y());
}

int PageTurner::groupBeside(QPointF pan) const
{
    const qreal over = pan.x() - m_camera.restingPan(m_camera.group(), pan).x();
    if (qFuzzyIsNull(over)) {
        return -1;
    }
    const int next = m_camera.group() + forward(over);
    return next >= 0 && next < m_camera.groupCount() ? next : -1;
}

int PageTurner::release(QPointF pan, QPointF velocity) const
{
    const int next = groupBeside(pan);
    if (next < 0) {
        return m_camera.group();
    }
    const qreal over = pan.x() - m_camera.restingPan(m_camera.group(), pan).x();
    const qreal speed = velocity.x() * m_camera.zoom();
    if (std::abs(speed) > kFastEnough) {
        return (speed > 0) == (over > 0) ? next : m_camera.group();
    }
    const bool far = std::abs(over) > kFarEnough * m_camera.visibleRect().width();
    return far ? next : m_camera.group();
}

// ===== Wheel and touchpad =====

PageTurner::Move PageTurner::wheel(const Wheel& event)
{
    const bool pad = qFuzzyIsNull(event.steps);
    if (event.begins || event.ms - m_lastMs > kPadRests) {
        m_done = false;
        m_turned = 0.0;
    }
    m_lastMs = event.ms;

    // Within the page as long as there is something to see
    const QPointF pan = m_camera.pan();
    Move move{m_camera.restingPan(m_camera.group(), pan + event.delta)};
    const bool sideways = std::abs(event.delta.x()) > std::abs(event.delta.y());
    const qreal moved = sideways ? move.pan.x() - pan.x() : move.pan.y() - pan.y();
    if (std::abs(moved) * m_camera.zoom() > 0.5) {
        m_turned = 0.0;
        m_done = pad;  // another movement for the next page
        return move;
    }
    move.pan = pan;
    if (pad && (m_done || event.coasts)) {
        return move;
    }

    const qreal way = sideways ? event.delta.x() : event.delta.y();
    if (qFuzzyIsNull(way)) {
        return move;
    }
    const int turn = sideways ? forward(way) : way > 0 ? 1 : -1;
    const qreal by = pad ? std::abs(way) * m_camera.zoom() / kPadTurns : std::abs(event.steps);
    if (m_turned * turn < 0) {
        m_turned = 0.0;  // it goes the other way now
    }
    m_turned += turn * by;
    if (std::abs(m_turned) > 0.99) {
        m_turned = 0.0;
        m_done = pad;
        move.turn = turn;
    }
    return move;
}

// ===== Sliding =====

qreal PageTurner::slideMs(QPointF from, QPointF to) const
{
    const qreal way = std::hypot(to.x() - from.x(), to.y() - from.y());
    const qreal view = m_camera.visibleRect().width();
    return 100.0 + 160.0 * (view > 0 ? qMin(1.0, way / view) : 0.0);
}

QPointF PageTurner::startOn(int group, bool atEnd, QPointF pan) const
{
    const QRectF now = m_camera.groupRect(m_camera.group());
    const QRectF then = m_camera.groupRect(group);
    const QRectF rests = m_camera.restingPans(group);
    // The same place sideways. Its top, or its bottom, at that of the view
    const qreal height = m_camera.visibleRect().height();
    const qreal y = atEnd ? then.bottom() - height : then.top();
    return m_camera.restingPan(group, QPointF(then.left() + pan.x() - now.left(),
                                              rests.height() > 0 ? y : rests.top()));
}
