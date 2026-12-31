// ============================================================================
// InputRouter - Implementation
// ============================================================================
// R1 Phase 2. Moved out of DocumentViewport; see InputRouter.h.
// ============================================================================

#include "InputRouter.h"

#include "../core/DocumentViewport.h"
#include "InputSystem.h"
#include "PenNearby.h"
#include "tools/PanController.h"
#include "tools/TextBoxController.h"
#include "../compat/qt_compat.h"  // Qt5/Qt6 input device shims

#include <QDateTime>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QTabletEvent>
#include <QTouchEvent>
#include <QWheelEvent>
#include <QtMath>

#include <algorithm>
#include <utility>

/// The pen is turned around. Which way it is said depends on the driver and the system.
static bool isEraserEnd(const QTabletEvent* event)
{
    if (SN_IS_ERASER_TABLET(event)) {
        return true;
    }
#ifdef SN_HAS_POINTING_DEVICE
    const QPointingDevice* device = event->pointingDevice();
    if (SN_IS_STYLUS_TABLET(event) && device && device->name().contains(QLatin1String("eraser"), Qt::CaseInsensitive)) {
        return true;
    }
#endif
    return InputSystem::penIsEraser();
}

// ============================================================================
// Trackpad pinch: turning QNativeGestureEvent::value() into a scale factor
// ============================================================================
// value() for Qt::ZoomNativeGesture is not defined consistently across
// platforms, so it has to be interpreted rather than trusted. Cocoa reports an
// incremental *delta* (0.02 meaning "zoom in by 2%"), which is what Qt
// documents. Qt's HarmonyOS QPA reports the *ratio* between consecutive scales
// instead (1.02 for the same gesture), and its BeginNativeGesture carries 1.0.
//
// Reading a ratio as a delta is not merely inaccurate, it is destructive:
// 1.0 + 1.045 multiplies the zoom by more than two on every event, so a pinch
// reaches MAX_ZOOM within a few ticks, and a pinch the other way (ratio 0.96,
// read as factor 1.96) also zooms *in*, leaving no way back. That was the
// HarmonyOS symptom exactly.
//
// Sniffing the value beats an #ifdef because Qt is actively changing this: the
// 6.12.0 beta ships the ratio, while qtbase dev already subtracts 1.0 to
// produce a delta, so this code has to survive both. The two forms are easy to
// separate because they cluster around different numbers -- deltas near 0,
// ratios near 1 -- and no trackpad tick halves or doubles the scale at these
// event rates, so 0.5 divides them with room to spare.
static qreal zoomScaleFactorFromNativeGestureValue(qreal value)
{
    const qreal factor = (value > 0.5) ? value : 1.0 + value;

    // Defence in depth against a future semantic change: whichever reading is
    // right, one event may not zoom by more than 2x. Turns any later surprise
    // into a slow drift instead of an instant jump to a zoom limit.
    return qBound(0.5, factor, 2.0);
}

InputRouter::InputRouter(DocumentViewport& host)
    : m_host(host)
    , m_touchGestures(host)
{
    PenNearby::instance();  // listens from now on
}

InputRouter::~InputRouter()
{
    setPenCursorHidden(false);
}

// ============================================================================
// Trace
// ============================================================================

/// Around everything that comes in, whichever way it is handled.
class InputRouter::Traced {
public:
    Traced(InputRouter& router, const QEvent* event) : m_router(router)
    {
        if (router.m_trace) router.m_trace->event(*event);
    }
    Traced(InputRouter& router, const TouchFrame& frame) : m_router(router)
    {
        if (router.m_trace) router.m_trace->touch(frame);
    }
    Traced(InputRouter& router, const char* notice) : m_router(router)
    {
        if (router.m_trace) router.m_trace->notice(notice);
    }
    ~Traced()
    {
        if (m_router.m_trace) m_router.m_trace->handled();
    }
    Traced(const Traced&) = delete;
    Traced& operator=(const Traced&) = delete;

private:
    InputRouter& m_router;
};

void InputRouter::toTool(const PointerEvent& pe)
{
    if (m_trace) {
        m_trace->toTool(pe);
    }
    m_host.handlePointerEvent(pe);
}

InputRouter::Shown InputRouter::shown() const
{
    const ViewGesture& gesture = m_host.m_gesture.view;
    Shown shown{gesture.type, m_host.m_gesture.coasting, m_host.m_camera.pan(), m_host.m_camera.zoom()};
    if (gesture.type == ViewGesture::Pan) {
        shown.pan = gesture.targetPan;
    } else if (gesture.type == ViewGesture::Zoom) {
        // Where it would be if the fingers left now
        ViewportCamera camera = m_host.m_camera;
        camera.applyGesture(gesture, qMin(m_host.minZoom(), DocumentViewport::MIN_ZOOM));
        shown.pan = camera.pan();
        shown.zoom = camera.zoom();
    }
    return shown;
}

bool InputRouter::isSynthesizedMouse(const QMouseEvent* event)
{
    // Touch input should not draw - only stylus and real mouse.
    return event->source() == Qt::MouseEventSynthesizedBySystem
        || event->source() == Qt::MouseEventSynthesizedByQt;
}

/// Windows takes a short, quick stroke for a tap, and clicks with the mouse where
/// the pen came down, after it was lifted. Not all drivers mark that as made by the
/// system. As a mouse has full pressure, it left a thick dot on the stroke (#349).
bool InputRouter::isClickOfPenTap(const QMouseEvent* event) const
{
    constexpr qint64 kLatest = 700;   // ms; a tap may wait for a second one
    constexpr qreal kNearby = 12.0;   // pixels
    if (m_penUpMs < 0 || InputSystem::nowMs() - m_penUpMs > kLatest) {
        return false;
    }
    const auto isNear = [pos = SN_MOUSE_POS(event)](const QPointF& pen) {
        return QLineF(pos, pen).length() <= kNearby;
    };
    return isNear(m_penDown) || isNear(m_penUp);
}

// ============================================================================
// Mouse
// ============================================================================

void InputRouter::mousePress(QMouseEvent* event)
{
    const Traced traced(*this, event);
    const QPointF pos = SN_MOUSE_POS(event);

    leaveButton();  // the release of an earlier press got lost
    m_droppingClick = !m_pointerActive && isClickOfPenTap(event);
    if (m_droppingClick) {
        event->accept();
        return;
    }

    if (m_host.claimPressForInlineEditor(event->button(), pos)) {
        event->accept();
        return;
    }

    // A press over one of the viewport's child widgets belongs to that child.
    // It only reaches here because the child left it unhandled - a banner
    // label, or a bar's background - and running it as a canvas press would
    // pan or draw underneath the overlay. Skipped while a gesture is in flight
    // so a stroke that passes under a bar is not cut short.
    if (!m_pointerActive && m_host.host().uiAt(pos)) {
        event->ignore();
        return;
    }

    // Child-widget presses stay in the editor. Any press delivered to the
    // canvas is an explicit outside click and commits the current session.
    if (m_host.dismissEditorsForCanvasPress()) {
        event->accept();
        return;
    }
    m_host.stopCoasting();  // before anything looks at what is below the pointer

    // Middle mouse button: start pan gesture (independent of active tool)
    if (event->button() == Qt::MiddleButton) {
        m_host.beginPanGesture();
        m_middleMouseLastPos = pos;
        m_isMiddleMousePanning = true;
        m_host.host().setCanvasCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }

    // Drawing tools use left only. ObjectSelect also consumes right as the
    // temporary alternate action mode.
    if (event->button() != Qt::LeftButton
        && !m_host.toolTakesAlternateButton(event->button())) {
        event->ignore();
        return;
    }

    if (isSynthesizedMouse(event)) {
        event->ignore();
        return;
    }

    // Ignore if tablet is active (avoid duplicate events)
    if (stylusActive()) {
        event->accept();
        return;
    }

    // Ignore a second mouse button while an ObjectSelect gesture is active.
    if (m_host.toolOwnsMouseGesture()) {
        event->accept();
        return;
    }

    if (event->button() == Qt::LeftButton && pressButton(ButtonBy::Mouse, pos)) {
        event->accept();
        return;
    }

    toTool(fromMouse(event, PointerEvent::Press));
    event->accept();
}

void InputRouter::mouseMove(QMouseEvent* event)
{
    const Traced traced(*this, event);
    const QPointF pos = SN_MOUSE_POS(event);

    if (m_droppingClick && event->buttons() != Qt::NoButton) {
        event->accept();
        return;
    }
    m_droppingClick = false;

    if (m_buttonBy == ButtonBy::Mouse) {
        if (event->buttons() & Qt::LeftButton) {
            moveOnButton(pos);
            event->accept();
            return;
        }
        leaveButton();
    }

    // Middle mouse pan (independent of tool system)
    if (m_isMiddleMousePanning && (event->buttons() & Qt::MiddleButton)) {
        const QPointF delta = pos - m_middleMouseLastPos;
        const qreal zoom = m_host.m_camera.zoom();
        m_host.updatePanGesture(QPointF(-delta.x() / zoom, -delta.y() / zoom));
        m_middleMouseLastPos = pos;
        event->accept();
        return;
    }

    if (isSynthesizedMouse(event)) {
        event->ignore();
        return;
    }

    // Ignore if tablet is active
    if (stylusActive()) {
        event->accept();
        return;
    }

    // Over a child widget the canvas has no business reacting, not even to
    // hover: the off-page hover would otherwise advertise the pan cursor
    // across an overlay that will not pan.
    if (!m_pointerActive && m_host.host().uiAt(pos)) {
        event->ignore();
        return;
    }

    // Process move if we have an active pointer, otherwise it is hover
    if (m_pointerActive || (event->buttons() & Qt::LeftButton)
        || m_host.toolTracksAlternateDrag(event->buttons())) {
        toTool(fromMouse(event, PointerEvent::Move));
    } else {
        m_host.onMouseHover(pos);
    }
    event->accept();
}

void InputRouter::mouseRelease(QMouseEvent* event)
{
    const Traced traced(*this, event);
    if (std::exchange(m_droppingClick, false)) {
        event->accept();
        return;
    }

    if (m_buttonBy == ButtonBy::Mouse && event->button() == Qt::LeftButton) {
        releaseButton(m_host.addPageButtonAt(SN_MOUSE_POS(event)));
        event->accept();
        return;
    }

    // Middle mouse pan release
    if (event->button() == Qt::MiddleButton && m_isMiddleMousePanning) {
        m_host.endPanGesture();
        m_isMiddleMousePanning = false;
        m_host.refreshCursor();
        event->accept();
        return;
    }

    const bool alternateButton = m_host.toolTakesAlternateButton(event->button());
    if (event->button() != Qt::LeftButton && !alternateButton) {
        event->ignore();
        return;
    }

    if (isSynthesizedMouse(event)) {
        event->ignore();
        return;
    }

    // A release over a child with no gesture in flight is the tail of a press
    // the canvas already declined, so it has nothing to finish here.
    if (!m_pointerActive && m_host.host().uiAt(SN_MOUSE_POS(event))) {
        event->ignore();
        return;
    }

    // Ignore duplicate mouse releases from a stylus gesture, but never swallow
    // the release of a mouse ObjectSelect gesture if source state was disturbed.
    if (m_activeSource == PointerEvent::Stylus && !m_host.objectGestureButtonHeld()) {
        event->accept();
        return;
    }

    // The matching press was claimed for the inline editor; this release only
    // exists to carry the context menu that follows it.
    if (alternateButton && m_host.m_textBoxes->contextMenuTargetsInlineEditor()) {
        event->accept();
        return;
    }

    toTool(fromMouse(event, PointerEvent::Release));

    event->accept();
}

// ============================================================================
// Tablet
// ============================================================================

void InputRouter::tablet(QTabletEvent* event)
{
    const Traced traced(*this, event);
    // Before any early return, so that no path can leave the cursor hidden. A
    // move without buttons is a hover: the release went somewhere else.
    if (event->type() == QEvent::TabletRelease || event->buttons() == Qt::NoButton) {
        setPenCursorHidden(false);
    }

    if (m_buttonBy == ButtonBy::Pen) {
        const QPointF pos = SN_EVENT_POS(event);
        if (event->type() == QEvent::TabletRelease) {
            m_penUp = pos;
            m_penUpMs = InputSystem::nowMs();
            releaseButton(m_host.addPageButtonAt(pos));
            event->accept();
            return;
        }
        if (event->type() == QEvent::TabletMove && event->buttons() != Qt::NoButton) {
            m_penSeenMs = InputSystem::nowMs();
            moveOnButton(pos);
            event->accept();
            return;
        }
        leaveButton();
    }

    if (event->type() == QEvent::TabletPress) {
        takeFingerFromTool();  // it was a palm
        if (m_buttonBy == ButtonBy::Finger) {
            leaveButton();
        }
    }

    // A mouse press whose release never arrived leaves an armed off-page pan
    // behind, and the mouse-gesture guard further down would then swallow every
    // pen event for the rest of the session. Only a pan that has started
    // dragging holds state worth protecting, so drop stale arming here, before
    // the widget passthrough below needs a truthful m_pointerActive. Limited to
    // presses: hovering has nothing to recover.
    if (event->type() == QEvent::TabletPress && m_pointerActive
        && m_activeSource == PointerEvent::Mouse
        && m_offPagePanArmed && !m_offPagePanDragging) {
        cancelOffPagePan();
    }

    // Stylus events over any of the viewport's child widgets arrive here by
    // propagation. Leave them unhandled so a mouse event is synthesized for
    // that child instead of the pen being treated as a canvas interaction.
    // Accepting one is what once kept the missing-PDF banner pen-unreachable.
    if (!m_pointerActive && m_host.host().uiAt(SN_EVENT_POS(event))) {
        event->ignore();
        return;
    }

    PointerEvent::Type type;
    switch (event->type()) {
        case QEvent::TabletPress:
            type = PointerEvent::Press;
            m_penDown = SN_EVENT_POS(event);
            if (m_host.dismissEditorsForCanvasPress()) {
                event->accept();
                return;
            }
            m_host.stopCoasting();  // before anything looks at what is below the pen
            break;
        case QEvent::TabletMove:
            type = PointerEvent::Move;
            break;
        case QEvent::TabletRelease:
            type = PointerEvent::Release;
            m_penUp = SN_EVENT_POS(event);
            m_penUpMs = InputSystem::nowMs();
            break;
        default:
            event->ignore();
            return;
    }

    // Do not let a stylus press preempt a mouse ObjectSelect gesture and erase
    // its initiating-button/effective-mode state.
    if (m_pointerActive && m_activeSource == PointerEvent::Mouse) {
        event->accept();
        return;
    }

    // TabletMove events arrive even when the pen is hovering (not pressed).
    // The host's dispatch ignores moves without an active pointer, so hover
    // (the eraser cursor) is handled separately.
    if (type == PointerEvent::Move && !m_pointerActive) {
        m_host.onTabletHover(SN_EVENT_POS(event), isEraserEnd(event));
        event->accept();
        return;
    }

    m_penSeenMs = InputSystem::nowMs();
    if (type == PointerEvent::Press && pressButton(ButtonBy::Pen, SN_EVENT_POS(event))) {
        m_touchGestures.penDown();
        event->accept();
        return;
    }
    if (type == PointerEvent::Press) {
        setPenCursorHidden(true);
        m_touchGestures.penDown();
    }
    toTool(fromTablet(event, type));
    event->accept();
}

void InputRouter::setPenCursorHidden(bool hidden)
{
    if (hidden == m_penCursorHidden) {
        return;
    }
    m_penCursorHidden = hidden;
    // The override, not the widget's cursor: Qt applies that only to the widget
    // it last saw the mouse over, and a pen need not have moved the mouse.
    if (hidden) {
        QGuiApplication::setOverrideCursor(Qt::BlankCursor);
    } else {
        QGuiApplication::restoreOverrideCursor();
    }
}

// ============================================================================
// The button for a new page
// ============================================================================

bool InputRouter::pressButton(ButtonBy by, QPointF pos)
{
    if (m_pointerActive || !m_host.addPageButtonAt(pos, by == ButtonBy::Finger ? 6.0 : 0.0)) {
        return false;
    }
    m_buttonBy = by;
    m_host.setAddPageLook(DocumentViewport::ButtonLook::Pressed);
    return true;
}

void InputRouter::moveOnButton(QPointF pos)
{
    m_host.setAddPageLook(m_host.addPageButtonAt(pos) ? DocumentViewport::ButtonLook::Pressed
                                                      : DocumentViewport::ButtonLook::Rests);
}

void InputRouter::leaveButton()
{
    if (m_buttonBy != ButtonBy::None) {
        m_buttonBy = ButtonBy::None;
        m_host.setAddPageLook(DocumentViewport::ButtonLook::Rests);
    }
}

void InputRouter::releaseButton(bool clicked)
{
    leaveButton();
    if (clicked) {
        m_host.requestNewPage();
    }
}

// ============================================================================
// Normalisation
// ============================================================================

PointerEvent InputRouter::fromMouse(QMouseEvent* event, PointerEvent::Type type) const
{
    PointerEvent pe;
    pe.type = type;
    pe.source = PointerEvent::Mouse;
    pe.viewportPos = SN_MOUSE_POS(event);
    pe.pageHit = m_host.viewportToPage(pe.viewportPos);

    // Mouse has no pressure sensitivity
    pe.pressure = 1.0;
    pe.tiltX = 0;
    pe.tiltY = 0;
    pe.rotation = 0;

    // Hardware state
    pe.isEraser = false;
    pe.stylusButtons = 0;
    pe.button = event->button();
    pe.buttons = event->buttons();
    pe.modifiers = event->modifiers();
    pe.timestamp = QDateTime::currentMSecsSinceEpoch();

    return pe;
}

PointerEvent InputRouter::fromFinger(PointerEvent::Type type) const
{
    PointerEvent pe;
    pe.type = type;
    pe.source = PointerEvent::Touch;
    pe.viewportPos = m_fingerPos;
    pe.pageHit = m_host.viewportToPage(pe.viewportPos);
    pe.button = type == PointerEvent::Move ? Qt::NoButton : Qt::LeftButton;
    pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
    pe.timestamp = QDateTime::currentMSecsSinceEpoch();
    return pe;
}

PointerEvent InputRouter::fromTablet(QTabletEvent* event, PointerEvent::Type type) const
{
    PointerEvent pe;
    pe.type = type;
    pe.source = PointerEvent::Stylus;
    pe.viewportPos = SN_EVENT_POS(event);
    pe.pageHit = m_host.viewportToPage(pe.viewportPos);

    // Tablet pressure and tilt
    pe.pressure = event->pressure();
    pe.tiltX = event->xTilt();
    pe.tiltY = event->yTilt();
    pe.rotation = event->rotation();

    pe.isEraser = isEraserEnd(event);

    // Barrel buttons - Qt provides via buttons()
    // Common mappings: barrel button 1 = Qt::MiddleButton, barrel button 2 = Qt::RightButton
    pe.stylusButtons = static_cast<int>(event->buttons());
    pe.button = event->button();
    pe.buttons = event->buttons();
    pe.modifiers = event->modifiers();
    pe.timestamp = QDateTime::currentMSecsSinceEpoch();

    return pe;
}

// ============================================================================
// Pointer sequence
// ============================================================================

ToolType InputRouter::effectiveTool() const
{
    const bool erases = m_hardwareEraserActive || (m_eraserHovers && !m_pointerActive);
    return erases && !m_host.isReadOnly() ? ToolType::Eraser : m_host.m_currentTool;
}

bool InputRouter::setEraserHovers(bool hovers)
{
    return std::exchange(m_eraserHovers, hovers) != hovers;
}

void InputRouter::beginPointer(const PointerEvent& pe)
{
    m_pointerActive = true;
    m_activeSource = pe.source;
    m_lastPointerPos = pe.viewportPos;
    // Held for the entire stroke, starting from the press event's state.
    m_hardwareEraserActive = pe.isEraser;
}

QPointF InputRouter::trackPointer(QPointF pos)
{
    m_previousPointerPos = m_lastPointerPos;
    m_lastPointerPos = pos;
    return m_previousPointerPos;
}

void InputRouter::latchHardwareEraser(bool isEraser)
{
    if (isEraser) {
        m_hardwareEraserActive = true;
    }
}

void InputRouter::releasePointer()
{
    m_pointerActive = false;
    m_activeSource = PointerEvent::Unknown;
}

void InputRouter::endPointer()
{
    releasePointer();
    m_hardwareEraserActive = false;
    // m_lastPointerPos is kept: the eraser cursor stays where the pen lifted.
}

// ============================================================================
// Off-page pan
// ============================================================================

bool InputRouter::shouldArmOffPagePan(const PointerEvent& pe) const
{
    if (m_host.isMap()) {
        return pe.source != PointerEvent::Touch && pe.button != Qt::RightButton && !m_host.toolGestureInFlight();
    }
    if (!DocumentViewport::s_panOutsidePagesEnabled) return false;
    if (!m_host.m_document || m_host.m_document->isEdgeless()) return false;

    // Touch already pans with two fingers, and the right button carries the
    // context menu for ObjectSelect.
    if (pe.source == PointerEvent::Touch) return false;
    if (pe.button == Qt::RightButton || pe.button == Qt::MiddleButton) return false;

    if (pe.pageHit.valid()) return false;

    // A press should never arrive mid-gesture, but if one does the gesture in
    // flight owns it.
    if (m_host.toolGestureInFlight()) return false;

    if (!m_host.isPointOutsideAllPages(pe.viewportPos)) return false;

    return !m_host.toolClaimsOffPagePress(pe);
}

bool InputRouter::armOffPagePan(const PointerEvent& pe)
{
    if (!shouldArmOffPagePan(pe)) {
        return false;
    }
    m_offPagePanArmed = true;
    m_offPagePanDragging = false;
    m_offPagePanStart = pe.viewportPos;
    m_offPagePanModifiers = pe.modifiers;
    return true;
}

bool InputRouter::routeOffPagePanMove(const PointerEvent& pe)
{
    if (!m_offPagePanArmed) {
        return false;
    }
    if (!m_offPagePanDragging) {
        if (QLineF(m_offPagePanStart, pe.viewportPos).length() <= OFF_PAGE_PAN_TAP_SLOP_PX) {
            return true;  // Still within the tap slop - decide on release
        }
        // Seed the gesture from the press position so the movement that
        // crossed the slop is not swallowed.
        PointerEvent seed = pe;
        seed.viewportPos = m_offPagePanStart;
        m_host.m_panTool->beginDrag(seed);
        m_offPagePanDragging = true;
    }
    m_host.m_panTool->drag(pe);
    return true;
}

bool InputRouter::finishOffPagePan(const PointerEvent& pe)
{
    if (!m_offPagePanArmed) {
        return false;
    }
    // Either finish the pan, or treat a press that never moved as the tap
    // that used to clear the selection.
    if (m_offPagePanDragging) {
        m_host.m_panTool->endDrag();
    } else {
        m_host.handleOffPagePanTap(m_offPagePanModifiers, m_offPagePanStart);
    }
    m_offPagePanArmed = false;
    m_offPagePanDragging = false;
    endPointer();
    return true;
}

void InputRouter::cancelOffPagePan()
{
    if (!m_offPagePanArmed) {
        return;
    }
    if (m_offPagePanDragging) {
        m_host.endPanGesture();
        m_host.m_panTool->forgetDrag();
    }
    m_offPagePanArmed = false;
    m_offPagePanDragging = false;
    releasePointer();
    m_host.refreshCursor();
}

// ============================================================================
// Wheel
// ============================================================================

QPointF InputRouter::applyTrackpadAxisLock(const QWheelEvent* event,
                                           QPointF scrollDelta,
                                           QPoint pixelDelta)
{
    // Windows precision touchpads and libinput have such a lock themselves.
    if (InputSystem::platform() != InputSystem::Platform::MacOS) {
        return scrollDelta;
    }

    // A conventional wheel reports no phase and no pixel delta.  Its discrete
    // steps need no help staying on one axis, and without phases there is no
    // gesture boundary to latch a decision against.
    if (event->phase() == Qt::NoScrollPhase || pixelDelta.isNull()) {
        return scrollDelta;
    }

    // Shift and backtick are explicit requests for a specific axis (see the
    // dispatch in wheel()), so the lock must not second-guess them.
    if ((event->modifiers() & Qt::ShiftModifier) || m_backtickHeld) {
        return scrollDelta;
    }

    // ScrollBegin is the only reliable reset point.  macOS sends ScrollEnd when
    // the fingers lift, then keeps sending momentum updates followed by a second
    // ScrollEnd, so resetting on ScrollEnd would unlock mid-fling and let the
    // momentum drift off-axis.
    if (event->phase() == Qt::ScrollBegin) {
        m_scrollLock = ScrollAxisLock::Undecided;
        m_scrollLockAccum = QPointF();
        m_scrollLockCross = 0.0;
    }

    // The toolbar's mode for scrolling along the pages is a hard lock, matching what
    // TouchGestures applies to touchscreen pans.  Disabled is deliberately
    // not treated as "no lock": it means no touchscreen gestures, and on a Mac
    // the trackpad is the primary way to scroll.
    if (m_host.touchGestureMode() == TouchGestureMode::YAxisOnly) {
        return m_host.alongPages(scrollDelta);
    }

    const qreal dx = pixelDelta.x();
    const qreal dy = pixelDelta.y();

    if (m_scrollLock == ScrollAxisLock::Undecided) {
        m_scrollLockAccum += QPointF(dx, dy);
        const qreal ax = qAbs(m_scrollLockAccum.x());
        const qreal ay = qAbs(m_scrollLockAccum.y());
        const qreal strong = qMax(ax, ay);

        if (strong < SCROLL_LOCK_DECIDE_PX) {
            // Still ambiguous.  Pass both axes through so scrolling responds
            // from the very first event; the leak is bounded by the threshold.
            return scrollDelta;
        }

        // A gesture already travelling well off-axis is a deliberate diagonal.
        // Locking it just to make the user fight back out is wasted effort, so
        // commit straight to Free.
        if (qMin(ax, ay) >= strong * SCROLL_LOCK_DIAGONAL_RATIO) {
            m_scrollLock = ScrollAxisLock::Free;
            return scrollDelta;
        }

        m_scrollLock = (ay >= ax) ? ScrollAxisLock::Vertical
                                  : ScrollAxisLock::Horizontal;
        m_scrollLockCross = 0.0;
    }

    // Once released, stay released until the next gesture.  Re-evaluating here
    // is what made a diagonal impossible to hold: the lock kept re-forming
    // under the user mid-drag.
    if (m_scrollLock == ScrollAxisLock::Free) {
        return scrollDelta;
    }

    const bool vertical = (m_scrollLock == ScrollAxisLock::Vertical);
    const qreal along = vertical ? dy : dx;
    const qreal cross = vertical ? dx : dy;

    // Momentum must never break a lock the user's fingers established.
    if (event->phase() != Qt::ScrollMomentum) {
        if (qAbs(cross) > qAbs(along) * SCROLL_LOCK_CROSS_RATIO) {
            // Reversing direction restarts the push, so a wobble that happens to
            // straddle the threshold cannot creep past it.
            if (!qFuzzyIsNull(m_scrollLockCross) && (cross > 0) != (m_scrollLockCross > 0)) {
                m_scrollLockCross = 0.0;
            }
            m_scrollLockCross += cross;
        } else {
            // Too shallow to be intent.  Discarding it is what keeps a straight
            // scroll straight however far it runs, since every one of its cross
            // deltas shares a sign and would otherwise accumulate.
            m_scrollLockCross = 0.0;
        }

        if (qAbs(m_scrollLockCross) >= SCROLL_LOCK_BREAKOUT_PX) {
            // Release rather than flip to the perpendicular axis.  The user is
            // steering, and a flip would only trade one fight for another.
            m_scrollLock = ScrollAxisLock::Free;
            m_scrollLockCross = 0.0;
            return scrollDelta;
        }
    }

    if (m_scrollLock == ScrollAxisLock::Vertical) {
        scrollDelta.setX(0);
    } else {
        scrollDelta.setY(0);
    }
    return scrollDelta;
}

void InputRouter::wheel(QWheelEvent* event)
{
    const Traced traced(*this, event);
    if (!m_host.m_document) {
        event->ignore();
        return;
    }

    // Get scroll delta (in degrees * 8, or pixels for high-res touchpads)
    const QPoint pixelDelta = event->pixelDelta();
    const QPoint angleDelta = event->angleDelta();

    // Ctrl → zoom at the cursor (deferred rendering)
    if (event->modifiers() & Qt::ControlModifier) {
        qreal zoomDelta = 0;

        if (!angleDelta.isNull()) {
            // Mouse wheel: 120 units = 15 degrees = one "step"
            zoomDelta = angleDelta.y() / 120.0;
        } else if (!pixelDelta.isNull()) {
            // Touchpad: use pixel delta scaled down
            zoomDelta = pixelDelta.y() / 50.0;
        }

        if (qFuzzyIsNull(zoomDelta)) {
            event->accept();
            return;
        }

        // Multiplicative for a consistent feel: 10% per step. The deferred
        // gesture captures its frame on the first call.
        m_host.updateZoomGesture(qPow(1.1, zoomDelta), SN_WHEEL_POS(event));

        event->accept();
        return;
    }

    QPointF scrollDelta;

    if (!pixelDelta.isNull()) {
        // Touchpad: pixel delta is in viewport pixels; convert to document units
        scrollDelta = QPointF(-pixelDelta.x(), -pixelDelta.y()) / m_host.m_camera.zoom();
    } else if (!angleDelta.isNull()) {
        // Mouse wheel: 120 units = one step of s_wheelScrollSpeed document units
        const qreal scrollSpeed = DocumentViewport::s_wheelScrollSpeed;
        scrollDelta.setX(-angleDelta.x() / 120.0 * scrollSpeed);
        scrollDelta.setY(-angleDelta.y() / 120.0 * scrollSpeed);
    }

    // macOS trackpads deliver both axes with no OS-level lock, so keeping a
    // scroll straight is otherwise up to the steadiness of the user's fingers.
    scrollDelta = applyTrackpadAxisLock(event, scrollDelta, pixelDelta);

    // Without a way of their own, the beginning and the end of a movement count too
    const bool marks = event->phase() == Qt::ScrollBegin || event->phase() == Qt::ScrollEnd;
    if (!scrollDelta.isNull() || marks) {
        PageTurner::Wheel turn;
        const bool shift = event->modifiers() & Qt::ShiftModifier;
        turn.delta = shift ? QPointF(scrollDelta.y(), scrollDelta.x()) : scrollDelta;
        turn.steps = !pixelDelta.isNull() ? 0.0 : qAbs(angleDelta.y()) > qAbs(angleDelta.x())
            ? angleDelta.y() / 120.0 : angleDelta.x() / 120.0;
        // The last bit of a movement on a touchpad can be less than a pixel
        if (event->phase() != Qt::NoScrollPhase && qAbs(turn.steps) < 0.1) {
            turn.steps = 0.0;
        }
        turn.begins = event->phase() == Qt::ScrollBegin;
        turn.coasts = event->phase() == Qt::ScrollMomentum;
        turn.ends = event->phase() == Qt::ScrollEnd;
        turn.ms = InputSystem::nowMs();
        if (m_host.wheelTurns(turn)) {
            event->accept();
            return;
        }
        if (scrollDelta.isNull()) {
            event->accept();
            return;
        }
        if (!shift) {
            scrollDelta = turn.delta;
        }

        // Shift → deferred horizontal pan: swap X and Y
        if (event->modifiers() & Qt::ShiftModifier) {
            m_host.updatePanGesture(QPointF(scrollDelta.y(), scrollDelta.x()));
            event->accept();
            return;
        }

        // Backtick → deferred vertical pan. Tracked by hand since ` is not a
        // modifier key.
        if (m_backtickHeld) {
            m_host.updatePanGesture(scrollDelta);
            event->accept();
            return;
        }

        // Plain wheel (no modifier) → Immediate scroll.
        // A discrete mouse wheel reports angleDelta (no pixelDelta); a touchpad
        // reports pixelDelta as a high-frequency stream. Flag the discrete wheel
        // as a "stepped" scroll so the Qt5 build renders it synchronously instead
        // of flashing blank (see onScrollActivity). Qt6 ignores the flag.
        const bool steppedWheel = pixelDelta.isNull() && !angleDelta.isNull();
        m_host.scrollBy(scrollDelta, steppedWheel);
    }

    event->accept();
}

// ============================================================================
// Keys
// ============================================================================

bool InputRouter::keyPress(QKeyEvent* event)
{
    const Traced traced(*this, event);
    // Track backtick key for deferred vertical pan
    if (event->key() == Qt::Key_QuoteLeft) {
        // Only set flag on initial press, ignore auto-repeat events
        if (!event->isAutoRepeat()) {
            m_backtickHeld = true;
        }
        // Always consume backtick events (initial and auto-repeat) to prevent spam
        event->accept();
        return true;
    }
    return false;
}

bool InputRouter::keyRelease(QKeyEvent* event)
{
    const Traced traced(*this, event);
    const ViewGesture::Type gesture = m_host.m_gesture.view.type;

    // Ctrl release ends zoom gesture (if active)
    if (event->key() == Qt::Key_Control && gesture == ViewGesture::Zoom) {
        m_host.endZoomGesture();
        event->accept();
        return true;
    }

    // Shift release ends pan gesture (if active)
    if (event->key() == Qt::Key_Shift && gesture == ViewGesture::Pan) {
        m_host.endPanGesture();
        event->accept();
        return true;
    }

    // Backtick (`) release ends pan gesture (if active)
    // Ignore auto-repeat events - only handle actual key release
    if (event->key() == Qt::Key_QuoteLeft && !event->isAutoRepeat()) {
        m_backtickHeld = false;
        if (gesture == ViewGesture::Pan) {
            m_host.endPanGesture();
        }
        event->accept();
        return true;
    }

    return false;
}

// ============================================================================
// Focus and visibility
// ============================================================================

void InputRouter::focusLost()
{
    const Traced traced(*this, "focus-lost");
    // Reset backtick tracking (user can't release key if we don't have focus)
    m_backtickHeld = false;
    setPenCursorHidden(false);
    leaveButton();

    // End any active gesture if window loses focus (user can't release modifier otherwise)
    if (m_host.m_gesture.isActive()) {
        if (m_host.m_gesture.view.type == ViewGesture::Zoom) {
            m_host.endZoomGesture();
        } else if (m_host.m_gesture.view.type == ViewGesture::Pan) {
            m_host.endPanGesture();
        }
    }

    // The gesture above is gone, but the drag flags that fed it are not: left
    // set, they swallow the next press as a continuation of a dead drag.
    cancelOffPagePan();
}

void InputRouter::viewportHidden()
{
    const Traced traced(*this, "hidden");
    setPenCursorHidden(false);
    leaveButton();
    m_offPagePanArmed = false;
    m_offPagePanDragging = false;
    // A sequence interrupted by a tab switch never gets its TouchEnd, so clear
    // the latch here rather than leaving the next sequence routed to a child.
    m_touchSequenceOnChild = false;
    forgetTouch();
}

void InputRouter::forgetTouch()
{
    if (m_buttonBy == ButtonBy::Finger) {
        leaveButton();
    }
    takeFingerFromTool();
    m_fingers.clear();
    m_touchGestures.reset();
}

void InputRouter::setTouchMode(TouchGestureMode mode)
{
    if (mode != m_touchGestures.mode()) {
        if (m_buttonBy == ButtonBy::Finger) {
            leaveButton();
        }
        takeFingerFromTool();
        m_fingers.clear();
        m_touchGestures.setMode(mode);
    }
}

bool InputRouter::penWrites() const
{
    return stylusActive() && InputSystem::nowMs() - m_penSeenMs < 1000;
}

void InputRouter::startTouchCooldown()
{
    const Traced traced(*this, "cooldown");
    forgetTouch();
    m_touchCooldownActive = true;
    m_touchCooldownSince = InputSystem::nowMs();
}

// ============================================================================
// Touch and native gestures
// ============================================================================

bool InputRouter::gestureEvent(QEvent* event)
{
    switch (event->type()) {
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
        case QEvent::TouchCancel:
            return touchEvent(event);
        case QEvent::NativeGesture:
            return nativeGestureEvent(event);
        default:
            return false;
    }
}

namespace {

TouchFrame::State stateOf(const SN_TouchPoint& point)
{
    if (point.state() == SN_TP_PRESSED) return TouchFrame::Pressed;
    if (point.state() == SN_TP_RELEASED) return TouchFrame::Released;
    return point.state() == SN_TP_STATIONARY ? TouchFrame::Stationary : TouchFrame::Updated;
}

TouchFrame frameOf(const QTouchEvent& event)
{
    TouchFrame frame;
    frame.kind = event.type() == QEvent::TouchBegin    ? TouchFrame::Begin
                 : event.type() == QEvent::TouchUpdate ? TouchFrame::Update
                 : event.type() == QEvent::TouchEnd    ? TouchFrame::End
                                                       : TouchFrame::Cancel;
    frame.touchpad = event.device() && event.device()->type() == SN_TOUCHPAD_DEVICE_TYPE;
    frame.stamp = qint64(event.timestamp());
    const auto& points = SN_TOUCH_POINTS(&event);
    frame.points.reserve(points.size());
    for (const SN_TouchPoint& point : points) {
        frame.points.append({point.id(), stateOf(point), SN_TP_POS(point), point.pressure()});
    }
    return frame;
}

} // namespace

bool InputRouter::touchEvent(QEvent* event)
{
    if (!touch(frameOf(*static_cast<QTouchEvent*>(event)))) {
        return false;
    }
    event->accept();
    return true;
}

bool InputRouter::touch(const TouchFrame& frame)
{
    const Traced traced(*this, frame);

    // Skip touchpad events — only handle real touchscreen input.
    // On macOS, trackpad gestures are delivered as both raw QTouchEvents AND
    // synthesized QWheelEvent (for scroll) / QNativeGestureEvent (for pinch).
    // Intercepting the raw touch events here would conflict with the OS-level
    // gesture processing.  Letting them fall through keeps 2-finger scroll
    // working normally, while pinch-to-zoom is handled via NativeGesture.
    if (frame.touchpad) {
        return false;
    }

    // Touch cooldown: reject all touch events briefly after becoming visible
    // This prevents crashes from stale touch state after sleep/wake on Android
    if (m_touchCooldownActive) {
        const qint64 elapsed = InputSystem::nowMs() - m_touchCooldownSince;
        if (elapsed < TOUCH_COOLDOWN_MS) {
#ifdef SPEEDYNOTE_DEBUG
            qDebug() << "[InputRouter] Touch event rejected - cooldown active"
                     << "elapsed:" << elapsed << "ms";
#endif
            return true;  // Accept but ignore
        }
        m_touchCooldownActive = false;
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[InputRouter] Touch cooldown ended";
#endif
    }

    // Check if the touch started on a child widget (a format bar, the
    // inline editor). If so, let Qt's normal event
    // propagation handle it instead of intercepting.
    // Only TouchBegin can be routed by hit test, so the decision is latched
    // for the rest of the sequence: otherwise the gesture handler claims the
    // TouchUpdate and TouchEnd, and a finger that drifts while pressing a
    // floating button pans the canvas out from under it.
    if (frame.kind == TouchFrame::Begin) {
        m_touchSequenceOnChild = false;
        if (!frame.points.isEmpty()) {
            if (m_host.host().uiAt(frame.points.first().pos)) {
                // Don't intercept - let the event propagate, so that buttons and
                // fields receive touch input
                m_touchSequenceOnChild = true;
                return false;
            }
        }
    } else if (m_touchSequenceOnChild) {
        if (frame.kind == TouchFrame::End || frame.kind == TouchFrame::Cancel) {
            m_touchSequenceOnChild = false;
        }
        // Left unaccepted on purpose: that is what keeps Qt synthesizing
        // mouse events for the child, which is how a finger reaches a
        // widget that only handles mouse input.
        return false;
    }

    const bool penNear = PenNearby::instance().isNear();
    // Works even if fingers may not move the view
    if (frame.kind == TouchFrame::Begin) {
        leaveButton();
        if (frame.points.size() == 1 && !penNear && !penWrites()) {
            m_host.stopCoasting();  // before anything looks at what is below the finger
            m_buttonDown = frame.points.first().pos;
            pressButton(ButtonBy::Finger, m_buttonDown);
        }
    }
    if (m_buttonBy == ButtonBy::Finger) {
        const FingersDown now = m_fingers.update(frame, m_host.host());
        if (now.count == 0) {
            releaseButton(!now.cancelled && !penNear && !penWrites());
            return true;
        }
        const bool stays = now.count == 1 && !penNear && !penWrites()
            && (now.fingers.isEmpty()
                || QLineF(now.fingers[0].pos, m_buttonDown).length() <= BUTTON_SLOP_PX);
        if (!stays) {
            // It moves the page after all
            leaveButton();
            if (touchMode() != TouchGestureMode::Disabled) {
                m_touchGestures.fingers(now, penNear || penWrites());
            }
        }
        return true;
    }

    if (touchMode() == TouchGestureMode::Disabled) {
        return false;
    }
    if (penNear) {
        m_touchGestures.penDown();
    }
    const FingersDown now = m_fingers.update(frame, m_host.host());
    const bool palm = penNear || penWrites();
    if (!fingerToTool(now, frame.kind == TouchFrame::Begin, palm)) {
        m_touchGestures.fingers(now, palm);
        if (m_scribbles.watching && !palm) {
            lookForScribbles(now, frame.kind == TouchFrame::Begin);
        }
    }
    return true;
}

void InputRouter::lookForScribbles(const FingersDown& now, bool lands)
{
    constexpr qreal kSmall = 160.0;     // pixels, a large letter
    constexpr qreal kLongEnough = 60.0;
    constexpr qreal kToAndFro = 1.8;    // times the diagonal: a letter, but not a page that is moved
    constexpr qint64 kQuick = 1500, kSoonAgain = 6000;
    Scribbles& s = m_scribbles;
    if (now.count > 1) {
        s.since = -1;  // not this time
    } else if (now.count == 1 && !now.fingers.isEmpty()) {
        const QPointF at = now.fingers[0].pos;
        if (lands) {
            s.box = QRectF(at, QSizeF());
            s.way = 0.0;
            s.since = InputSystem::nowMs();
        } else {
            s.way += QLineF(s.last, at).length();
            s.box.setCoords(qMin(s.box.left(), at.x()), qMin(s.box.top(), at.y()),
                            qMax(s.box.right(), at.x()), qMax(s.box.bottom(), at.y()));
        }
        s.last = at;
    } else if (now.count == 0 && !now.cancelled && s.since >= 0) {
        const qint64 ms = InputSystem::nowMs();
        const qreal across = QLineF(s.box.topLeft(), s.box.bottomRight()).length();
        if (ms - s.since < kQuick && s.way > kLongEnough && across < kSmall && s.way > kToAndFro * across) {
            s.seen = ms - s.seenAt < kSoonAgain ? s.seen + 1 : 1;
            s.seenAt = ms;
            if (s.seen >= 2) {
                s.watching = false;
                emit m_host.fingerScribbles();
            }
        }
        s.since = -1;
    }
}

bool InputRouter::fingerWrites(const FingersDown& now, bool palm)
{
    const auto it = std::find_if(now.fingers.cbegin(), now.fingers.cend(),
                                 [this](const FingersDown::Finger& f) { return f.id == m_fingerId; });
    const bool soon = InputSystem::nowMs() - m_fingerSince < SECOND_FINGER_MS;
    if (palm || (now.count == 0 && now.cancelled) || (now.count > 1 && (m_fingerWaits || soon))) {
        takeFingerFromTool();  // two move the page
        return false;
    }
    if (now.count > 2 && it == now.fingers.cend()) {
        return true;  // the places of so many aren't always known
    }
    const bool lifted = it == now.fingers.cend();
    if (m_fingerWaits) {
        if (!lifted && QLineF(m_fingerPos, it->pos).length() <= WRITE_SLOP_PX) {
            return true;
        }
        m_fingerWaits = false;
        m_fingerDraws = m_fingerWrites = true;
        emit m_host.fingerBegins();
        m_host.dismissEditorsForCanvasPress();
        toTool(fromFinger(PointerEvent::Press));
        if (!m_fingerDraws) {
            return true;  // that has ended it
        }
    }
    if (lifted) {
        m_fingerDraws = m_fingerWrites = false;
        m_fingerIsDone = now.count > 0;
        toTool(fromFinger(PointerEvent::Release));
    } else {
        m_fingerPos = it->pos;
        toTool(fromFinger(PointerEvent::Move));
    }
    return true;
}

bool InputRouter::fingerToTool(const FingersDown& now, bool lands, bool palm)
{
    const bool one = now.count == 1 && !now.fingers.isEmpty() && !palm;
    const bool kept = std::exchange(m_fingerKept, false);
    if (lands) {
        m_fingerMayGrab = m_fingerIsDone = false;  // the lifting before was never reported
        if (m_fingerWaits || m_fingerWrites) {
            takeFingerFromTool();
        }
    }
    if (m_fingerIsDone) {
        m_fingerIsDone = now.count > 0;
        return true;
    }
    if (m_fingerWaits || m_fingerWrites) {
        return fingerWrites(now, palm);
    }
    if (m_fingerMayGrab) {
        if (one && QLineF(m_fingerPos, now.fingers[0].pos).length() <= GRAB_SLOP_PX) {
            return true;
        }
        m_fingerMayGrab = false;
        if (now.count == 0) {
            return true;
        }
        if (!one || m_pointerActive || !m_host.fingerGrabber(m_fingerPos)) {
            return false;
        }
        // From where it landed, so that it stays under the finger
        m_fingerDraws = m_fingerGrabs = true;
        emit m_host.fingerBegins();
        m_host.dismissEditorsForCanvasPress();
        toTool(fromFinger(PointerEvent::Press));
    }
    if (m_fingerDraws) {
        if (now.count == 0 && now.cancelled && m_fingerGrabs) {
            takeFingerFromTool();  // the system says that it was none: nothing has moved
        } else if (now.count == 0) {
            m_fingerDraws = m_fingerGrabs = false;
            toTool(fromFinger(PointerEvent::Release));
        } else if (one) {
            m_fingerPos = now.fingers[0].pos;
            toTool(fromFinger(PointerEvent::Move));
        } else {
            takeFingerFromTool();
            return false;  // two move the page
        }
        return true;
    }
    if (!lands || !one || m_pointerActive) {
        return false;
    }
    const bool writes = m_host.fingerDraws();
    if (writes && !m_host.fingerGrabber(now.fingers[0].pos)) {
        m_fingerPos = now.fingers[0].pos;
        // Beside the pages there is nothing to write on
        if (kept || (!m_host.document()->isEdgeless() && !m_host.viewportToPage(m_fingerPos).valid())) {
            return false;
        }
        m_fingerWaits = true;
        m_fingerId = now.fingers[0].id;
        m_fingerSince = InputSystem::nowMs();
        m_host.stopCoasting();
        return true;
    }
    if (writes || !m_host.toolTakesFinger()) {
        m_fingerPos = now.fingers[0].pos;
        m_fingerMayGrab = m_host.fingerGrabber(m_fingerPos) != nullptr;
        if (m_fingerMayGrab) {
            m_host.stopCoasting();
        }
        return m_fingerMayGrab;
    }
    m_fingerDraws = true;
    m_fingerPos = now.fingers[0].pos;
    emit m_host.fingerBegins();
    m_host.dismissEditorsForCanvasPress();
    toTool(fromFinger(PointerEvent::Press));
    return true;
}

bool InputRouter::grabWithFinger(QPointF pos)
{
    if (m_fingerDraws || m_pointerActive || m_buttonBy != ButtonBy::None || !m_host.fingerGrabber(pos)) {
        return false;
    }
    FingersDown none;
    none.cancelled = true;
    m_touchGestures.fingers(none, false);  // it moved the page, or could have
    m_fingerPos = pos;
    m_fingerMayGrab = true;
    return true;
}

void InputRouter::takeFingerFromTool()
{
    m_fingerMayGrab = m_fingerWaits = m_fingerWrites = m_fingerIsDone = false;
    if (m_fingerDraws) {
        m_fingerDraws = m_fingerGrabs = false;
        m_host.abandonToolSequence();
    }
}

bool InputRouter::nativeGestureEvent(QEvent* event)
{
    const Traced traced(*this, event);
    // Trackpad pinch-to-zoom on macOS and HarmonyOS. Both deliver pinch as
    // QNativeGestureEvent with Qt::ZoomNativeGesture, bypassing the touch
    // handler entirely. This works regardless of the TouchGestureMode setting,
    // so trackpad pinch-to-zoom is always available.
    auto* nge = static_cast<QNativeGestureEvent*>(event);

    if (nge->gestureType() == Qt::ZoomNativeGesture) {
        const qreal scaleFactor = zoomScaleFactorFromNativeGestureValue(nge->value());
        if (!qFuzzyCompare(scaleFactor, 1.0)) {
            m_host.updateZoomGesture(scaleFactor, SN_NGE_POS(nge));
        }
        event->accept();
        return true;
    }

    if (nge->gestureType() == Qt::EndNativeGesture) {
        if (m_host.m_gesture.view.type == ViewGesture::Zoom) {
            m_host.endZoomGesture();
        }
        event->accept();
        return true;
    }

    return false;
}
