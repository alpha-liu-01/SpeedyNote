// ============================================================================
// QuickInput - Implementation
// ============================================================================

#include "QuickInput.h"

#include "CanvasItem.h"
#include "../platform/PlatformServices.h"
#include "QuickFrames.h"
#include "WordEditor.h"
#include "../core/DocumentViewport.h"

#include <utility>

#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPointingDevice>
#include <QQuickWindow>
#include <QStyleHints>
#include <QTabletEvent>
#include <QTouchEvent>
#include <QWheelEvent>

#include <QtGui/private/qpointingdevice_p.h>
#include <QtQuick/private/qquickitem_p.h>

#include <QtQuick/private/qquickwindow_p.h>

#include <algorithm>
#include <cmath>

namespace {

/// Held so long, in ms, a finger means it. Qt's own time (800) is long for that, and Android's 400 to 500.
constexpr int kHoldMs = 500;

bool takesInput(const QQuickItem* item)
{
    return item->acceptedMouseButtons() != Qt::NoButton || item->acceptTouchEvents()
        || QQuickItemPrivate::get(item)->hasPointerHandlers()
        || item->property("solid").toBool();
}

/// The topmost of @p item and what is in it that takes input, or is a canvas.
bool lookAt(QQuickItem* item, const QPointF& scenePos, bool pen, bool finger, QQuickItem*& found)
{
    // What is disabled slides away, or something lies over it
    if (!item->isVisible() || !item->isEnabled() || item->opacity() <= 0.0) {
        return false;
    }
    if (pen && item->property("letsPenThrough").toBool()) {
        return false;  // scroll bars lie on the page
    }
    if (!finger && item->property("onlyForFingers").toBool()) {
        return false;
    }
    const bool inside = item->contains(item->mapFromScene(scenePos));
    if (!inside && item->clip()) {
        return false;
    }
    const QList<QQuickItem*> children = QQuickItemPrivate::get(item)->paintOrderChildItems();
    int i = int(children.size()) - 1;
    for (; i >= 0 && children.at(i)->z() >= 0; --i) {
        if (lookAt(children.at(i), scenePos, pen, finger, found)) {
            return true;
        }
    }
    if (inside) {
        if (qobject_cast<CanvasItem*>(item) || takesInput(item)) {
            found = item;
            return true;
        }
    }
    for (; i >= 0; --i) {
        if (lookAt(children.at(i), scenePos, pen, finger, found)) {
            return true;
        }
    }
    return false;
}

/// Where the pen is in the window. Windows rounds that to whole pixels, which makes steps
/// in what it writes, but is exact about the place on the screen. Widgets use that too.
QPointF exactPlace(const QWindow& window, const QTabletEvent& event)
{
    const QPointF exact = window.mapFromGlobal(event.globalPosition());
    const QPointF off = exact - event.position();
    return std::max(std::abs(off.x()), std::abs(off.y())) <= 1.0 ? exact : event.position();
}

QPointF in(const CanvasItem& canvas, const QPointF& scenePos) { return canvas.mapFromScene(scenePos); }

} // namespace

QuickInput* QuickInput::of(QQuickWindow* window)
{
    const QObjectList children = window->children();
    for (QObject* child : children) {
        if (auto* input = dynamic_cast<QuickInput*>(child)) {
            return input;
        }
    }
    return new QuickInput(window);
}

QuickInput::QuickInput(QQuickWindow* window)
    : QObject(window)
    , m_window(window)
{
    m_window->installEventFilter(this);
    m_hold.setSingleShot(true);
    connect(&m_hold, &QTimer::timeout, this, [this] {
        if (!m_tap.good || !m_tap.canvas || m_tap.item) {
            return;
        }
        if (m_tap.canvas->isAside()) {
            press(*m_tap.canvas);
        }
        if (m_tap.onText && m_tap.canvas->isTyping()) {
            m_tap.good = false;
            m_tap.canvas->words().hold(m_tap.at);
        } else if (m_tap.canvas->fingerHold(in(*m_tap.canvas, m_tap.at))) {
            m_tap.good = false;
        }
        if (!m_tap.good) {
            PlatformServices::instance().tick();  // something was there to be held
        }
    });
}

/// One finger that touches the canvas for a moment, and stays where it is
void QuickInput::lookAtTap(const QTouchEvent& event)
{
    if (!m_tap.good) {
        m_hold.stop();
        return;
    }
    for (const QEventPoint& point : event.points()) {
        if (point.id() != m_tap.id || event.type() == QEvent::TouchCancel
            || QLineF(point.position(), m_tap.at).length() > QGuiApplication::styleHints()->startDragDistance() + 4) {
            m_tap.good = false;
        }
    }
    if (m_tap.good && event.type() == QEvent::TouchEnd) {
        m_tap.good = false;
        const QPointer<CanvasItem> canvas = m_tap.onlyHold ? nullptr : m_tap.canvas;
        if (canvas && canvas->isAside()) {
            press(*canvas);
        }
        if (m_tap.item) {
            QMetaObject::invokeMethod(m_tap.item, "tapAt", Q_ARG(QVariant, m_tap.item->mapFromScene(m_tap.at)));
        } else if (canvas && m_tap.onText && canvas->isTyping()) {
            canvas->words().tap(m_tap.at);
        } else if (canvas) {
            canvas->fingerTap(in(*canvas, m_tap.at));
        }
    }
    if (!m_tap.good) {
        m_hold.stop();
    }
}

QQuickItem* QuickInput::itemAt(const QPointF& scenePos, bool pen, bool finger) const
{
    QQuickItem* found = nullptr;
    lookAt(m_window->contentItem(), scenePos, pen, finger, found);
    return found;
}

CanvasItem* QuickInput::canvasAt(const QPointF& scenePos, bool pen, bool finger) const
{
    return qobject_cast<CanvasItem*>(itemAt(scenePos, pen, finger));
}

/// The one that text is being written on right there, or that a card lies on. Fingers move the
/// page there, too. Such a card has the canvas as its `onPage`, and may have a `grip` that fingers
/// move the card itself with; what can be tapped has a function tapAt(point).
CanvasItem* QuickInput::canvasWithInputAt(const QPointF& scenePos, QQuickItem** tapped) const
{
    QQuickItem* const item = itemAt(scenePos, false, true);
    if (item && item->property("typesOnPage").toBool()) {
        for (QQuickItem* in = item->parentItem(); in; in = in->parentItem()) {
            if (auto* canvas = qobject_cast<CanvasItem*>(in)) {
                return canvas;
            }
        }
        return nullptr;
    }
    QQuickItem* forTap = nullptr;
    for (QQuickItem* in = item; in && !in->property("grip").toBool(); in = in->parentItem()) {
        if (!forTap && in->metaObject()->indexOfMethod("tapAt(QVariant)") >= 0) {
            forTap = in;
        }
        if (auto* canvas = qobject_cast<CanvasItem*>(in->property("onPage").value<QObject*>())) {
            if (tapped) {
                *tapped = forTap;
            }
            return canvas;
        }
    }
    return nullptr;
}

/// Qt Quick may do with it what it wants, and shows it at once.
bool QuickInput::toUi()
{
    QuickFrames::of(m_window)->request();
    return false;
}

void QuickInput::hover(CanvasItem* canvas)
{
    if (m_under == canvas) {
        return;
    }
    if (m_under) {
        QEvent leave(QEvent::Leave);
        m_under->viewport().hostEvent(&leave);
        m_under->setPointedAt(false);
    }
    m_under = canvas;
    if (m_under) {
        QEvent enter(QEvent::Enter);
        m_under->viewport().hostEvent(&enter);
        m_under->setPointedAt(true);
    }
}

bool QuickInput::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != m_window || m_passing) {
        return false;
    }
    switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
        case QEvent::MouseMove:
        case QEvent::MouseButtonRelease:
            return mouse(static_cast<QMouseEvent*>(event));
        case QEvent::TabletPress:
        case QEvent::TabletMove:
        case QEvent::TabletRelease:
            return pen(static_cast<QTabletEvent*>(event));
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
        case QEvent::TouchCancel:
            return touch(static_cast<QTouchEvent*>(event));
        case QEvent::Leave:
            hover(nullptr);
            return false;
        case QEvent::Wheel: {
            const auto& wheel = *static_cast<QWheelEvent*>(event);
            CanvasItem* canvas = canvasAt(wheel.position());
            canvas = canvas ? canvas : canvasWithInputAt(wheel.position());
            if (!canvas) {
                return toUi();
            }
            QWheelEvent here(in(*canvas, wheel.position()), wheel.globalPosition(), wheel.pixelDelta(),
                             wheel.angleDelta(), wheel.buttons(), wheel.modifiers(), wheel.phase(),
                             wheel.inverted(), wheel.source(), wheel.pointingDevice());
            here.setTimestamp(wheel.timestamp());
            canvas->viewport().hostEvent(&here);
            event->accept();
            return true;
        }
        case QEvent::NativeGesture: {
            const auto& pinch = *static_cast<QNativeGestureEvent*>(event);
            CanvasItem* canvas = canvasAt(pinch.position());
            canvas = canvas ? canvas : canvasWithInputAt(pinch.position());
            if (!canvas) {
                return toUi();
            }
            QNativeGestureEvent here(pinch.gestureType(), pinch.pointingDevice(), pinch.fingerCount(),
                                     in(*canvas, pinch.position()), pinch.position(),
                                     pinch.globalPosition(), pinch.value(), pinch.delta());
            here.setTimestamp(pinch.timestamp());
            if (!canvas->viewport().hostEvent(&here)) {
                return false;
            }
            event->accept();
            return true;
        }
        default:
            return false;
    }
}

// ============================================================================
// Mouse and pen
// ============================================================================

void QuickInput::send(CanvasItem& canvas, const QMouseEvent& event)
{
    QMouseEvent here(event.type(), in(canvas, event.position()), event.position(),
                     event.globalPosition(), event.button(), event.buttons(), event.modifiers(),
                     event.source(), event.pointingDevice());
    here.setTimestamp(event.timestamp());
    canvas.viewport().hostEvent(&here);
}

bool QuickInput::onSign(CanvasItem& canvas, const QPointF& scenePos)
{
    if (!canvas.taps.wants || !canvas.taps.wants(in(canvas, scenePos))) {
        return false;
    }
    m_sign = {&canvas, scenePos, true};
    return true;
}

bool QuickInput::followSign(const QPointF& scenePos, bool released)
{
    if (!m_sign.canvas) {
        return false;
    }
    if (QLineF(scenePos, m_sign.at).length() > QGuiApplication::styleHints()->startDragDistance() + 4) {
        m_sign.still = false;
    }
    if (released) {
        const Press sign = std::exchange(m_sign, {});
        if (sign.still && sign.canvas->taps.tap) {
            sign.canvas->taps.tap(in(*sign.canvas, sign.at), false);
        }
    }
    return true;
}

void QuickInput::press(CanvasItem& canvas)
{
    if (!canvas.hasActiveFocus()) {
        canvas.focusCanvas();
    }
    emit canvas.pressed();
}

/// Qt makes this event from the click, but only if the window saw the click.
void QuickInput::sendMenu(CanvasItem& canvas, const QMouseEvent& event)
{
    QContextMenuEvent menu(QContextMenuEvent::Mouse, in(canvas, event.position()).toPoint(),
                           event.globalPosition().toPoint(), event.modifiers());
    canvas.viewport().hostEvent(&menu);
}

bool QuickInput::mouse(QMouseEvent* event)
{
    // Windows repeats what a finger or the pen did, as a mouse. Qt Quick doesn't look at that either.
    // It would end the writing that the finger has just begun there.
    if (event->source() == Qt::MouseEventSynthesizedBySystem
        && (event->type() != QEvent::MouseMove || event->buttons() != Qt::NoButton)) {
        event->accept();
        return true;
    }
    // A dialog that opened with the press got the release
    if (m_mouse && (event->type() == QEvent::MouseMove || event->type() == QEvent::MouseButtonPress)
        && (event->buttons() & ~event->button()) == Qt::NoButton) {
        std::exchange(m_mouse, nullptr)->setWriting(false);
    }
    if (event->type() != QEvent::MouseButtonPress && event->type() != QEvent::MouseButtonDblClick
        && followSign(event->position(), event->type() == QEvent::MouseButtonRelease)) {
        event->accept();
        return true;
    }
    if (event->type() == QEvent::MouseButtonDblClick && m_sign.canvas) {
        event->accept();
        return true;  // the same press again: Qt sends both
    }
    m_sign = {};
    const bool right = event->button() == Qt::RightButton;
    const bool menuOnPress =
        QGuiApplication::styleHints()->contextMenuTrigger() == Qt::ContextMenuTrigger::Press;
    if (event->type() == QEvent::MouseMove) {
        if (event->buttons() == Qt::NoButton) {
            CanvasItem* canvas = canvasAt(event->position());
            hover(canvas);
            if (canvas) {
                send(*canvas, *event);
                return false;  // Qt Quick sets the cursor, and forgets which button it was on
            }
            return toUi();
        }
        if (!m_mouse) {
            return toUi();
        }
        send(*m_mouse, *event);
    } else if (event->type() == QEvent::MouseButtonRelease) {
        if (!m_mouse) {
            return toUi();
        }
        const QPointer<CanvasItem> canvas = m_mouse;
        if (event->buttons() == Qt::NoButton) {
            m_mouse = nullptr;
            canvas->setWriting(false);
        }
        send(*canvas, *event);
        if (canvas && right && !menuOnPress) {
            sendMenu(*canvas, *event);
        }
    } else if (event->type() == QEvent::MouseButtonDblClick && m_mouse) {
        return true;  // follows its press, which the canvas has had, and what counts clicks there counts itself
    } else {
        // Another button of a mouse that is already down goes where the first one went
        if (!m_mouse && (event->buttons() & ~event->button()) == Qt::NoButton) {
            m_mouse = canvasAt(event->position());
        }
        if (!m_mouse) {
            return toUi();
        }
        const QPointer<CanvasItem> canvas = m_mouse;
        hover(canvas);
        if (event->button() == Qt::LeftButton && event->buttons() == Qt::LeftButton && onSign(*canvas, event->position())) {
            m_mouse = nullptr;
            press(*canvas);
            event->accept();
            return true;
        }
        press(*canvas);
        if (canvas && event->button() == Qt::LeftButton) {
            canvas->setWriting(true);
        }
        if (canvas) {
            send(*canvas, *event);
        }
        if (canvas && right && menuOnPress) {
            sendMenu(*canvas, *event);
        }
    }
    event->accept();
    return true;
}

bool QuickInput::pen(QTabletEvent* event)
{
    if (m_pen && (event->type() == QEvent::TabletMove || event->type() == QEvent::TabletPress)
        && (event->buttons() & ~event->button()) == Qt::NoButton) {
        std::exchange(m_pen, nullptr)->setWriting(false);
    }
    const QPointF scenePos = exactPlace(*m_window, *event);
    const bool hovers = event->type() == QEvent::TabletMove && event->buttons() == Qt::NoButton;
    QPointer<CanvasItem> canvas = m_pen;
    bool arrives = false;
    if (hovers || event->type() == QEvent::TabletPress) {
        m_sign = {};  // its release was never reported
    } else if (followSign(scenePos, event->type() == QEvent::TabletRelease)) {
        event->accept();
        return true;
    }
    if (hovers) {
        canvas = canvasAt(scenePos, true);
        arrives = canvas != m_under;
        hover(canvas);
        if (canvas) {
            emit canvas->penHovers(scenePos);
        }
    } else if (event->type() == QEvent::TabletPress && !m_pen) {
        canvas = m_pen = canvasAt(scenePos, true);
        if (canvas && event->pointerType() != QPointingDevice::PointerType::Eraser && event->button() == Qt::LeftButton
            && onSign(*canvas, scenePos)) {
            m_pen = nullptr;
            hover(canvas);
            press(*canvas);
            event->accept();
            return true;
        }
        if (canvas) {
            hover(canvas);
            press(*canvas);
            if (canvas) {
                canvas->setWriting(true);
            }
        }
    } else if (event->type() == QEvent::TabletRelease && event->buttons() == Qt::NoButton) {
        m_pen = nullptr;
        if (canvas) {
            canvas->setWriting(false);
        }
    }
    if (!canvas) {
        return toUi();
    }
    QTabletEvent here(event->type(), event->pointingDevice(), in(*canvas, scenePos),
                      event->globalPosition(), event->pressure(), event->xTilt(), event->yTilt(),
                      event->tangentialPressure(), event->rotation(), event->z(), event->modifiers(),
                      event->button(), event->buttons());
    here.setTimestamp(event->timestamp());
    canvas->viewport().hostEvent(&here);
    if (arrives) {
        return false;  // as for the mouse; Qt makes a mouse event of it
    }
    if (hovers) {
        QQuickWindowPrivate::get(m_window)->updateCursor(scenePos);
    }
    event->accept();
    return true;
}

// ============================================================================
// Fingers
// ============================================================================

/// Qt Quick (6.12) forgets to tell the handlers that only watch a finger, like
/// TapHandler. A button would stay pressed, and its next tap would be lost.
void QuickInput::letGo(const QTouchEvent& event)
{
    auto* device = const_cast<QPointingDevice*>(event.pointingDevice());
    const auto points = QPointingDevicePrivate::get(device)->activePoints.values();
    for (const QPointingDevicePrivate::EventPointData& point : points) {
        for (const QPointer<QObject>& watcher : point.passiveGrabbers) {
            if (watcher) {
                emit device->grabChanged(watcher, QPointingDevice::CancelGrabPassive, &event, point.eventPoint);
            }
        }
    }
}

bool QuickInput::touch(QTouchEvent* event)
{
    // QEventPoint::scenePosition() is the position on the screen here (6.12)
    if (event->device() && event->device()->type() == QInputDevice::DeviceType::TouchPad) {
        return false;
    }
    const bool cancelled = event->type() == QEvent::TouchCancel;
    if (event->type() == QEvent::TouchBegin) {
        m_fingers.clear();  // whose lifting was never reported
        m_uiTouched = false;
    }

    // Who had fingers down before, and who gets which of these
    QHash<CanvasItem*, int> before;
    int uiBefore = 0;
    for (const Finger& finger : std::as_const(m_fingers)) {
        if (finger.canvas) {
            ++before[finger.canvas];
        }
        uiBefore += finger.onUi;
    }
    QHash<CanvasItem*, TouchFrame> frames;
    QList<QEventPoint> ui;
    const QList<QEventPoint>& points = event->points();
    for (const QEventPoint& point : points) {
        if (point.state() == QEventPoint::Pressed || !m_fingers.contains(point.id())) {
            CanvasItem* canvas = canvasAt(point.position(), false, true);
            QQuickItem* onPage = nullptr;
            CanvasItem* const typing = canvas ? nullptr : canvasWithInputAt(point.position(), &onPage);
            canvas = canvas ? canvas : typing;
            m_fingers.insert(point.id(), {canvas, !canvas});
            if (m_fingers.size() == 1 && canvas && point.state() == QEventPoint::Pressed) {
                m_tap = {canvas, point.id(), point.position(), typing && !onPage, true, false, onPage};
                m_hold.start(qMin(kHoldMs, QGuiApplication::styleHints()->mousePressAndHoldInterval()));
            } else if (QQuickItem* const input = m_fingers.size() == 1 && point.state() == QEventPoint::Pressed ? itemAt(point.position()) : nullptr;
                       input && input->property("typesOnPage").toBool()) {
                // A note in its card: the card scrolls, and taps are for Qt Quick
                m_tap = {qobject_cast<CanvasItem*>(input->property("canvas").value<QObject*>()), point.id(), point.position(), true, true, true, nullptr};
                m_hold.start(qMin(kHoldMs, QGuiApplication::styleHints()->mousePressAndHoldInterval()));
            } else {
                m_tap.good = false;
            }
        }
        const Finger finger = m_fingers.value(point.id());
        if (finger.onUi) {
            ui.append(point);
        } else if (finger.canvas) {
            TouchFrame::State state = TouchFrame::Updated;
            switch (point.state()) {
                case QEventPoint::Pressed: state = TouchFrame::Pressed; break;
                case QEventPoint::Stationary: state = TouchFrame::Stationary; break;
                case QEventPoint::Released: state = TouchFrame::Released; break;
                default: break;
            }
            frames[finger.canvas].points.append(
                {point.id(), state, in(*finger.canvas, point.position()), point.pressure()});
        }
    }
    if (cancelled) {
        for (auto it = before.cbegin(); it != before.cend(); ++it) {
            frames[it.key()];  // even if it names no points
        }
        m_fingers.clear();
    }
    for (const QEventPoint& point : points) {
        if (point.state() == QEventPoint::Released) {
            m_fingers.remove(point.id());
        }
    }

    for (auto it = frames.begin(); it != frames.end(); ++it) {
        CanvasItem* canvas = it.key();
        TouchFrame& frame = it.value();
        const auto lifted = [](const TouchFrame::Point& p) { return p.state == TouchFrame::Released; };
        const bool over = std::all_of(frame.points.cbegin(), frame.points.cend(), lifted);
        const bool begins = !before.value(canvas);
        frame.kind = cancelled ? TouchFrame::Cancel
                     : begins  ? TouchFrame::Begin
                     : over    ? TouchFrame::End
                               : TouchFrame::Update;
        frame.stamp = qint64(event->timestamp());
        frame.elsewhere = int(std::count_if(m_fingers.cbegin(), m_fingers.cend(), [canvas](const Finger& f) {
            return f.canvas != canvas;
        }));
        if (begins) {
            canvas->isAside() ? emit canvas->touchedAside() : press(*canvas);
        }
        if (begins && canvas->taps.wants && !frame.points.isEmpty() && canvas->taps.wants(frame.points.constFirst().pos)) {
            canvas->viewport().keepFingerFromTool();
        }
        canvas->viewport().touch(frame);
        // Bars and menus go out of the way, as for the pen
        const bool moves = canvas->viewport().isFingerGrabbing();
        const bool grabs = moves || canvas->viewport().isFingerDrawing();
        if (grabs && canvas->isAside()) {
            press(*canvas);
        }
        if (grabs != (m_grabs == canvas)) {
            m_grabs = grabs ? canvas : nullptr;
            if (!m_pen && !m_mouse) {
                canvas->setWriting(grabs, moves);
            }
        }
    }

    // Last: writing may begin or end with it
    lookAtTap(*event);

    if (cancelled) {
        letGo(*event);
        return std::exchange(m_uiTouched, false) ? toUi() : true;
    }
    if (ui.isEmpty()) {
        event->accept();
        return true;
    }
    if (frames.isEmpty()) {
        m_uiTouched = uiBefore > 0 || !ui.isEmpty();
        return toUi();
    }
    // Some of each: Qt Quick gets an event with its own only
    const bool over = std::all_of(ui.cbegin(), ui.cend(), [](const QEventPoint& p) {
        return p.state() == QEventPoint::Released;
    });
    const QEvent::Type type = uiBefore == 0 ? QEvent::TouchBegin
                              : over         ? QEvent::TouchEnd
                                             : QEvent::TouchUpdate;
    QTouchEvent rest(type, event->pointingDevice(), event->modifiers(), ui);
    rest.setTimestamp(event->timestamp());
    m_uiTouched = !over;
    m_passing = true;
    QCoreApplication::sendEvent(m_window, &rest);
    m_passing = false;
    QuickFrames::of(m_window)->request();
    event->accept();
    return true;
}
