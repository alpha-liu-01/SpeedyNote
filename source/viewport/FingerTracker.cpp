// ============================================================================
// FingerTracker - Implementation
// ============================================================================

#include "FingerTracker.h"

#include <QLineF>

#include <algorithm>

FingerTracker::Finger* FingerTracker::nearest(QPointF pos, bool (*wanted)(const Finger&), qreal within)
{
    Finger* best = nullptr;
    for (Finger& finger : m_fingers) {
        const qreal distance = QLineF(finger.pos, pos).length();
        if (wanted(finger) && distance <= within) {
            best = &finger;
            within = distance;
        }
    }
    return best;
}

void FingerTracker::takePoint(const TouchFrame::Point& point, qint64 now)
{
    const auto known = std::find_if(m_fingers.begin(), m_fingers.end(),
                                    [&](const Finger& f) { return f.qtId == point.id; });
    if (point.state == TouchFrame::Released) {
        if (known != m_fingers.end()) {
            m_fingers.erase(known);
        }
        return;
    }
    Finger* finger = nullptr;
    if (point.state == TouchFrame::Pressed) {
        // The system may have told of it before Qt did
        finger = nearest(point.pos, [](const Finger& f) { return f.qtId < 0 && !f.inEvent; }, kLandedPx);
        if (!finger && known != m_fingers.end()) {
            known->qtId = -1;  // the number is used again
        }
    } else if (known != m_fingers.end()) {
        finger = &*known;
    } else {
        return;  // it landed before we looked, or somewhere else
    }
    if (!finger) {
        m_fingers.append(Finger());
        finger = &m_fingers.last();
        finger->id = m_nextId++;
    }
    finger->qtId = point.id;
    finger->pos = point.pos;
    finger->seen = now;
    finger->inEvent = true;
}

/// Does a new gesture begin while fingers are still on the screen? On the iPad each
/// finger can begin one, and after Qt has lost them all.
bool FingerTracker::othersAreDown(const TouchFrame& frame)
{
    const InputSystem::Fingers system = InputSystem::fingers();
    return system.fresh() && system.count - frame.elsewhere > frame.points.size();
}

int FingerTracker::askSystem(const CanvasHost& canvas, int elsewhere)
{
    InputSystem::Fingers system = InputSystem::fingers();
    system.count -= elsewhere;
    if (system.count < 2 || !system.fresh()) {
        return 0;
    }
    const auto told = std::count_if(m_fingers.cbegin(), m_fingers.cend(),
                                    [](const Finger& f) { return f.inEvent; });
    QPointF places[2];
    if (told >= system.count || told >= 2 || !InputSystem::fingerPositions(canvas, places[0], places[1])) {
        return system.count;
    }

    // Which of the two is the finger that Qt tells of too? The other one is missing.
    QVector<QPointF> missing{places[0], places[1]};
    for (const Finger& finger : std::as_const(m_fingers)) {
        if (!finger.inEvent) {
            continue;
        }
        const qreal first = QLineF(finger.pos, places[0]).length();
        const qreal second = QLineF(finger.pos, places[1]).length();
        if (std::min(first, second) > kSameFingerPx) {
            continue;  // neither, there are more than two
        }
        const QPointF same = first <= second ? places[0] : places[1];
        missing = {first <= second ? places[1] : places[0]};
        const QPointF offset = finger.pos - same;
        if (std::max(std::abs(offset.x()), std::abs(offset.y())) >= kOffsetPx) {
            missing[0] += offset;
        }
    }
    for (const QPointF& pos : std::as_const(missing)) {
        Finger* finger = nearest(pos, [](const Finger& f) { return !f.inEvent; }, kSameFingerPx);
        if (!finger) {
            m_fingers.append(Finger());
            finger = &m_fingers.last();
            finger->id = m_nextId++;
        }
        finger->pos = pos;
        finger->inEvent = true;  // as good as
    }
    return system.count;
}

FingersDown FingerTracker::update(const TouchFrame& frame, const CanvasHost& canvas)
{
    const qint64 now = InputSystem::nowMs();
    FingersDown down;
    down.stamp = frame.stamp > 0 ? frame.stamp : now;
    for (Finger& finger : m_fingers) {
        finger.inEvent = false;
    }
    if (frame.kind == TouchFrame::Begin && !othersAreDown(frame)) {
        m_fingers.clear();  // whose lifting was never reported
    }
    const bool over = frame.kind == TouchFrame::End || frame.kind == TouchFrame::Cancel;
    // Those that land last: they must not take the place of one that was there
    for (const bool landing : {false, true}) {
        for (TouchFrame::Point point : frame.points) {
            if (landing == (point.state == TouchFrame::Pressed)) {
                point.state = over ? TouchFrame::Released : point.state;
                takePoint(point, now);
            }
        }
    }
    if (frame.kind == TouchFrame::Begin) {
        for (Finger& finger : m_fingers) {
            finger.qtId = finger.inEvent ? finger.qtId : -1;  // Qt has forgotten it
        }
    }
    const int counted = askSystem(canvas, frame.elsewhere);

    // Gone: those that neither Qt nor the system tells of
    const bool tooMany = counted > 0 && m_fingers.size() > counted;
    m_fingers.erase(std::remove_if(m_fingers.begin(), m_fingers.end(),
                                   [&](const Finger& finger) {
                                       return !finger.inEvent
                                              && (over || tooMany || finger.qtId < 0
                                                  || now - finger.seen > kForgottenMs);
                                   }),
                    m_fingers.end());

    down.fingers.reserve(m_fingers.size());
    for (const Finger& finger : std::as_const(m_fingers)) {
        down.fingers.append({finger.id, finger.pos});
    }
    down.count = m_fingers.isEmpty() ? 0 : std::max(int(m_fingers.size()), counted);
    if (down.count == 2 && m_fingers.size() < 2) {
        down.count = 1;  // where is it?
    }
    down.cancelled = frame.kind == TouchFrame::Cancel && down.count == 0;
    return down;
}
