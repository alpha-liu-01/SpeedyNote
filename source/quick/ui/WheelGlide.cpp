// ============================================================================
// WheelGlide - Implementation
// ============================================================================

#include "WheelGlide.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QStyleHints>
#include <QWheelEvent>

#include <QtQuick/private/qquickflickable_p.h>

#include <cmath>

namespace {

constexpr qreal kLine = 36.0;
constexpr int kGlideMs = 160;

struct Ends {
    qreal first, last;
};

Ends endsOf(const QQuickFlickable& list, bool upright)
{
    const qreal first = upright ? list.originY() - list.topMargin() : list.originX() - list.leftMargin();
    const qreal last = upright ? list.originY() + list.contentHeight() + list.bottomMargin() - list.height()
                               : list.originX() + list.contentWidth() + list.rightMargin() - list.width();
    return {first, qMax(first, last)};
}

qreal placeOf(const QQuickFlickable& list, bool upright) { return upright ? list.contentY() : list.contentX(); }

} // namespace

WheelGlide::WheelGlide(QObject* parent)
    : QObject(parent)
{
    m_glide.setDuration(kGlideMs);
    m_glide.setEasingCurve(QEasingCurve::OutCubic);
    m_glide.setStartValue(0.0);
    m_glide.setEndValue(1.0);
    connect(&m_glide, &QVariantAnimation::valueChanged, this, [this](const QVariant& part) { step(part.toReal()); });
    qApp->installEventFilter(this);
}

qreal WheelGlide::notch() { return qMax(1, QGuiApplication::styleHints()->wheelScrollLines()) * kLine; }

bool WheelGlide::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() != QEvent::Wheel) {
        return false;
    }
    auto* list = qobject_cast<QQuickFlickable*>(watched);
    const auto& wheel = static_cast<const QWheelEvent&>(*event);
    if (!list || !list->isInteractive() || (wheel.phase() != Qt::NoScrollPhase && !wheel.pixelDelta().isNull())) {
        return false;
    }
    // At its end, what is behind it may have it
    event->setAccepted(turn(list, wheel));
    return true;
}

bool WheelGlide::turn(QQuickFlickable* list, const QWheelEvent& wheel)
{
    const bool upright = list->contentHeight() > list->height() + 0.5;
    // Tabs and pens lie side by side: an ordinary wheel moves them, too
    const QPoint turned = wheel.angleDelta();
    const int angle = upright ? turned.y() : turned.y() != 0 ? turned.y() : turned.x();
    if (angle == 0) {
        return false;
    }
    const bool goesOn = m_glide.state() == QAbstractAnimation::Running && m_list == list && m_upright == upright;
    const qreal left = goesOn ? m_way - m_done : 0.0;
    const qreal more = -angle / 120.0 * notch();
    const qreal now = placeOf(*list, upright);
    const Ends ends = endsOf(*list, upright);
    // Turned the other way: what is left of the old way doesn't count
    const qreal way = qBound(ends.first - now, (left * more < 0 ? 0.0 : left) + more, ends.last - now);
    if (qAbs(way) < 0.5) {
        return goesOn;
    }
    m_glide.stop();
    if (!goesOn) {
        list->cancelFlick();
        emit list->movementStarted();
    }
    m_list = list;
    m_upright = upright;
    m_way = way;
    m_done = 0.0;
    m_glide.start();
    return true;
}

void WheelGlide::step(qreal part)
{
    if (!m_list || m_list->isDragging()) {
        m_glide.stop();  // a finger has it now
        return;
    }
    const Ends ends = endsOf(*m_list, m_upright);  // a list finds out how long it is on the way
    const qreal move = m_way * part - m_done;
    m_done += move;
    qreal to = placeOf(*m_list, m_upright) + move;
    if (part >= 1.0) {
        const qreal scale = m_list->window() ? m_list->window()->effectiveDevicePixelRatio() : 1.0;
        to = std::round(to * scale) / scale;  // letters are sharp only on whole pixels
    }
    to = qBound(ends.first, to, ends.last);
    m_upright ? m_list->setContentY(to) : m_list->setContentX(to);
}
