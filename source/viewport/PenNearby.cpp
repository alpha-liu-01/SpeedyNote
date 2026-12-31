// ============================================================================
// PenNearby - Implementation
// ============================================================================

#include "PenNearby.h"

#include "InputSystem.h"
#include "../app/Settings.h"

#include <QCoreApplication>
#include <QEvent>

#include <utility>

PenNearby& PenNearby::instance()
{
    static PenNearby* const nearby = new PenNearby;  // the app deletes it
    return *nearby;
}

PenNearby::PenNearby()
    : QObject(QCoreApplication::instance())
{
    // Qt tells the application, not a widget.
    QCoreApplication::instance()->installEventFilter(this);
}

bool PenNearby::isNear() const
{
    if (!m_near && m_leftMs < 0) {
        return false;
    }
    return Settings::get(Option::palmRejection)
           && (m_near || InputSystem::nowMs() - m_leftMs < Settings::get(Option::palmRejectionDelayMs));
}

bool PenNearby::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::TabletEnterProximity) {
        m_near = true;
        m_usedMs = InputSystem::nowMs();
        emit arrived();
    } else if (event->type() == QEvent::TabletLeaveProximity) {
        m_near = false;
        m_leftMs = InputSystem::nowMs();
    } else if (event->type() == QEvent::TabletPress || event->type() == QEvent::TabletMove) {
        const qint64 now = InputSystem::nowMs();
        const qint64 before = std::exchange(m_usedMs, now);
        if (!m_near && (before < 0 || now - before > kAwayMs)) {
            emit arrived();
        }
    }
    return QObject::eventFilter(watched, event);
}
