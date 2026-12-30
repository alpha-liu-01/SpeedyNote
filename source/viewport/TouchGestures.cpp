// ============================================================================
// TouchGestures - Implementation
// ============================================================================

#include "TouchGestures.h"

#include "../core/DocumentViewport.h"

#include <QLineF>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

constexpr qreal kTellsWay = 12.0;  ///< So far, in pixels, and one knows where the finger goes

const FingersDown::Finger* fingerWithId(const FingersDown& now, int id)
{
    const auto it = std::find_if(now.fingers.cbegin(), now.fingers.cend(),
                                 [id](const FingersDown::Finger& f) { return f.id == id; });
    return it == now.fingers.cend() ? nullptr : &*it;
}

qreal distanceOf(QPointF a, QPointF b)
{
    return std::max(1.0, QLineF(a, b).length());
}

} // namespace

void TouchGestures::fingers(const FingersDown& now, bool penWrites)
{
    if (now.count >= 3 && m_threeSince < 0) {
        m_threeSince = InputSystem::nowMs();
    }
    if (now.count == 0) {
        const bool lifted = !now.cancelled;
        leave(lifted && m_state == State::Pan ? m_flick.at(now.stamp) : QPointF());
        const qint64 since = std::exchange(m_threeSince, -1);
        const qint64 held = InputSystem::nowMs() - since;
        if (lifted && since >= 0 && held > 0 && held < kTapMs) {
            ++m_threeFingerTaps;
        }
        return;
    }

    const State state = m_state == State::Palm || (penWrites && m_state == State::None) ? State::Palm
                        : now.count == 1       ? State::Pan
                        : now.count == 2       ? State::Pinch
                                               : State::Hold;
    if (state != m_state) {
        enter(state, now);
    } else if (state == State::Pan) {
        pan(now);
    } else if (state == State::Pinch) {
        pinch(now);
    }
}

void TouchGestures::enter(State state, const FingersDown& now)
{
    if (m_state == State::None) {
        // A page that coasts, or a pan of which the end never came
        if (m_host.isPanGestureActive()) {
            m_host.endPanGesture();
        }
        if (m_host.isZoomGestureActive()) {
            m_host.endZoomGesture();
        }
    }
    leave();
    m_state = state;
    if (state == State::Pan) {
        m_first = now.fingers[0].id;
        m_lastPos = now.fingers[0].pos;
        m_flick.clear();
        m_flick.add(now.stamp, m_lastPos);
        // Beside the pages lies something: a page that goes up doesn't go there, too
        m_mayTurn = m_host.fitsBesideCards();
        m_upright = m_mayTurn || m_host.fitsAcross();
        m_sideways = false;
        m_wayFrom = m_lastPos;
        m_host.beginPanGesture();
        m_host.letPanTurnPages();
    } else if (state == State::Pinch) {
        m_first = now.fingers[0].id;
        m_second = now.fingers[1].id;
        m_lastDistance = distanceOf(now.fingers[0].pos, now.fingers[1].pos);
        m_pinchPath = {{now.stamp, m_lastDistance, (now.fingers[0].pos + now.fingers[1].pos) / 2.0}};
        m_handMoves = m_zooms = false;
        m_scale = 1.0;
        m_host.beginZoomGesture((now.fingers[0].pos + now.fingers[1].pos) / 2.0);
    }
}

void TouchGestures::leave(QPointF velocity)
{
    const State was = std::exchange(m_state, State::None);
    if (was == State::Pan) {
        m_flick.clear();
        // The page follows the finger, so the pan goes the other way. In document
        // units, as the pan is.
        velocity = -velocity / m_host.zoomLevel();
        if (m_mode == TouchGestureMode::YAxisOnly) {
            velocity = m_host.alongPages(velocity);
        }
        if (m_upright) {
            velocity.setX(0);
        } else if (m_sideways) {
            velocity.setY(0);
        }
        m_host.coastPanGesture(velocity);  // ends it, now or when the page is at rest
    } else if (was == State::Pinch) {
        m_host.endZoomGesture();
    }
}

void TouchGestures::pan(const FingersDown& now)
{
    const FingersDown::Finger& finger = now.fingers[0];
    if (finger.id != m_first) {
        // Another one landed as the first lifted. The page stays where it is.
        m_first = finger.id;
        m_lastPos = finger.pos;
        m_flick.clear();
        m_flick.add(now.stamp, m_lastPos);
        return;
    }
    if (m_host.isCoasting()) {
        // One finger of a pinch is left, and the page slides into place first
        m_lastPos = finger.pos;
        return;
    }
    if (!m_host.isPanGestureActive()) {
        // After that, or after resting for so long that the page went back
        m_host.beginPanGesture();
        m_host.letPanTurnPages();
    }
    m_flick.add(now.stamp, finger.pos);
    // Up with the finger, down with the pan, as with a wheel
    QPointF delta = -(finger.pos - m_lastPos) / m_host.zoomLevel();
    if (m_mode == TouchGestureMode::YAxisOnly) {
        delta = m_host.alongPages(delta);
    }
    if (const QPointF way = finger.pos - m_wayFrom; m_mayTurn && way.manhattanLength() > kTellsWay) {
        m_mayTurn = false;
        m_sideways = std::abs(way.x()) > 1.5 * std::abs(way.y());
        m_upright = !m_sideways;
    }
    if (m_upright) {
        delta.setX(0);
    } else if (m_sideways) {
        delta.setY(0);
    }
    m_lastPos = finger.pos;
    m_host.updatePanGesture(delta);
}

void TouchGestures::pinch(const FingersDown& now)
{
    const FingersDown::Finger* first = fingerWithId(now, m_first);
    const FingersDown::Finger* second = fingerWithId(now, m_second);
    if (!first || !second) {
        // One of the two is another one now: begin again from where they are
        enter(State::Pinch, now);
        return;
    }

    const qreal distance = distanceOf(first->pos, second->pos);
    const QPointF middle = (first->pos + second->pos) / 2.0;
    m_zooms = m_zooms || beginsToZoom(distance, middle, now.stamp);
    const qreal change = distance / m_lastDistance;
    const bool isMore = std::abs(change - 1.0) > kZoomJitter;
    m_scale = m_scale * (1.0 - kZoomSmoothing) + (m_zooms && isMore ? change : 1.0) * kZoomSmoothing;
    if (isMore || !m_zooms) {
        m_lastDistance = distance;  // Smaller changes add up
    }
    // The page follows the middle between the fingers
    m_host.updateZoomGesture(m_scale, middle);
}

bool TouchGestures::beginsToZoom(qreal distance, QPointF middle, qint64 stamp)
{
    TwoFingers here{stamp, distance, middle};
    if (!m_handMoves) {
        const TwoFingers& start = m_pinchPath.constFirst();
        const qreal part = stamp - start.stamp < kLandingMs ? kZoomStartsMoving : kZoomStarts;
        const qreal change = std::abs(distance - start.distance);
        const qreal moved = QLineF(start.middle, middle).length();
        if (change > part * start.distance && change > moved) {
            return true;
        }
        if (moved > kHandMoves) {
            m_handMoves = true;
            m_pinchPath = {here};
        }
        return false;
    }
    // Moving first and then zooming, without lifting the fingers
    here.way = m_pinchPath.constLast().way + QLineF(m_pinchPath.constLast().middle, middle).length();
    m_pinchPath.removeIf([stamp](const TwoFingers& then) { return stamp - then.stamp > kMovingMs; });
    const bool zooms = std::any_of(m_pinchPath.cbegin(), m_pinchPath.cend(), [&](const TwoFingers& then) {
        const qreal change = std::abs(distance - then.distance);
        return change > std::max(kZoomLeastMoving, kZoomStartsMoving * then.distance)
               && change > here.way - then.way;
    });
    m_pinchPath.append(here);
    return zooms;
}

void TouchGestures::penDown()
{
    if (m_state != State::None) {
        leave();
        m_state = State::Palm;
    }
}

void TouchGestures::reset()
{
    m_state = State::None;
    m_flick.clear();
    m_threeSince = -1;
}

void TouchGestures::setMode(TouchGestureMode mode)
{
    if (mode == m_mode) {
        return;
    }
    m_host.stopCoasting();  // not on into the new mode
    leave();
    m_mode = mode;
}
