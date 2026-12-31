#pragma once

// ============================================================================
// InputRouter - normalises Qt input and routes it into the viewport
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md,
// Phase 2). DocumentViewport's Qt event overrides delegate here. The router
// turns mouse and tablet events into PointerEvents, drops the ones the canvas
// must not see (synthesised mouse, child-widget presses, the second source of
// a gesture), runs the view gestures that belong to no tool (middle-button pan,
// wheel scroll and zoom, off-page pan, trackpad pinch) and those of fingers
// (FingerTracker, TouchGestures). Everything else goes to the host's handlePointerEvent(),
// which is also the seam the tests drive.
//
// Not here: keyboard shortcuts (Actions) and tool
// behaviour (DocumentViewport until R1 Phase 4 moves it into controllers).
// ============================================================================

#include "InputSystem.h"
#include "PointerEvent.h"
#include "TouchGestures.h"
#include "../core/ToolType.h"

#include <QPointF>
#include <QRectF>

class DocumentViewport;
class QEvent;
class QKeyEvent;
class QMouseEvent;
class QTabletEvent;
class QWheelEvent;

/// Hears what comes into the router, before anything is made of it, and what the
/// tools get (InputRecorder, InputPlayer).
class InputTrace {
public:
    virtual ~InputTrace() = default;
    /// Mouse, pen, wheel, keys, trackpad pinch.
    virtual void event(const QEvent& event) = 0;
    virtual void touch(const TouchFrame& frame) = 0;
    /// "cooldown", "focus-lost" or "hidden".
    virtual void notice(const char* what) = 0;
    virtual void toTool(const PointerEvent& pe) = 0;
    /// The last one of event(), touch() and notice() has had its effect.
    virtual void handled() = 0;
};

class InputRouter {
public:
    /// @p host must outlive the router; the viewport owns it as a member.
    explicit InputRouter(DocumentViewport& host);
    ~InputRouter();

    InputRouter(const InputRouter&) = delete;
    InputRouter& operator=(const InputRouter&) = delete;

    // ===== Qt entry points =====

    void mousePress(QMouseEvent* event);
    void mouseMove(QMouseEvent* event);
    void mouseRelease(QMouseEvent* event);
    void tablet(QTabletEvent* event);
    void wheel(QWheelEvent* event);

    /// Gesture keys only (backtick pan, modifier release ending a deferred
    /// gesture). @return true if consumed; the caller passes the rest on.
    bool keyPress(QKeyEvent* event);
    bool keyRelease(QKeyEvent* event);

    /// Touch and native (trackpad) gestures. @return true if consumed; false
    /// means the caller should let the host have the event.
    bool gestureEvent(QEvent* event);

    /// Touch, from Qt by way of gestureEvent() or from a recording.
    bool touch(const TouchFrame& frame);

    /// Window focus lost: no key or button release can arrive any more, so
    /// end what they would have ended.
    void focusLost();

    /// Viewport hidden (tab switch, launcher). Drops sequences whose ending
    /// events will never be delivered.
    void viewportHidden();

    /// Reject touch briefly. After sleep/wake or a tab switch, Android may
    /// deliver stale touch events that crash Qt's touch processing.
    void startTouchCooldown();

    /// What fingers may do to the view. Ends what they are doing if it changes.
    void setTouchMode(TouchGestureMode mode);
    TouchGestureMode touchMode() const { return m_touchGestures.mode(); }

    /// A new document was loaded; held keys belong to the old one.
    void resetKeyTracking() { m_backtickHeld = false; }

    // ===== Trace =====

    /// @p trace hears everything from now on; null: nobody does. Not owned.
    void setTrace(InputTrace* trace) { m_trace = trace; }

    /// Where the view is, a gesture that hasn't ended yet included.
    struct Shown {
        ViewGesture::Type gesture;
        bool coasting;
        QPointF pan;
        qreal zoom;
    };
    Shown shown() const;

    // ===== Pointer sequence =====
    // One press-to-release sequence from a single source. The host's
    // dispatch reads and updates it while the tool code still lives there.

    /// The one finger that is down there takes hold of what is selected (it was held).
    bool grabWithFinger(QPointF pos);
    bool isFingerGrabbing() const { return m_fingerGrabs; }
    /// It writes, erases or the like (DocumentViewport::setFingerDraws).
    bool isFingerDrawing() const { return m_fingerDraws && m_fingerWrites; }
    /// What a finger that lands next does there belongs to somebody else, a sign for example.
    void keepFingerFromTool() { m_fingerKept = true; }
    /// The tool gets no more of the finger that is down, and forgets what it did.
    void endFinger() { takeFingerFromTool(); }
    void watchForScribbles(bool on)
    {
        m_scribbles = {};
        m_scribbles.watching = on;
    }
    bool pointerActive() const { return m_pointerActive; }
    PointerEvent::Source activeSource() const { return m_activeSource; }
    QPointF lastPointerPos() const { return m_lastPointerPos; }
    /// The position before the last trackPointer() (for cursor repaints).
    QPointF previousPointerPos() const { return m_previousPointerPos; }
    bool hardwareEraserActive() const { return m_hardwareEraserActive; }

    /// The tool this sequence acts as: the stylus eraser end erases whatever
    /// tool is selected.
    ToolType effectiveTool() const;

    /// Start a sequence from its press.
    void beginPointer(const PointerEvent& pe);
    /// Keep the sequence alive (or let it go) without touching its source.
    void setPointerActive(bool active) { m_pointerActive = active; }
    void setLastPointerPos(QPointF pos) { m_lastPointerPos = pos; }
    /// Record a new position. @return the previous one, for cursor repaints.
    QPointF trackPointer(QPointF pos);
    /// Some tablet drivers report the eraser only on moves, not the press:
    /// once any event of the sequence is an eraser event, all of it is.
    void latchHardwareEraser(bool isEraser);
    /// The eraser end is above the canvas: it is the tool from now on, not only once
    /// it touches. @return true if that is new.
    bool setEraserHovers(bool hovers);
    /// End the sequence but keep the hardware eraser flag for the cursor.
    void releasePointer();
    /// End the sequence completely.
    void endPointer();

    // ===== Off-page pan =====
    // A press in the empty space around the pages pans instead of reaching the
    // tool. It is only armed on press: it becomes a pan once the pointer moves
    // past the slop, and a release before that is a tap, so "click empty space
    // to deselect" survives.

    /// Press: arm if shouldArmOffPagePan(). @return true if armed (consumed).
    bool armOffPagePan(const PointerEvent& pe);
    /// Move: drive an armed pan. @return true if consumed.
    bool routeOffPagePanMove(const PointerEvent& pe);
    /// Release: finish the pan, or apply the tap. Ends the pointer sequence.
    /// @return true if consumed.
    bool finishOffPagePan(const PointerEvent& pe);
    /// Abandon an armed or running off-page pan without acting on it. For the
    /// paths that can steal the release: tool switch, focus loss, a stylus
    /// press after a lost mouse release.
    void cancelOffPagePan();

private:
    // ----- Pen cursor -----
    // KWin draws the cursor of a pen into the frame itself, and every move of
    // it asks for another frame of the whole screen, out of step with the
    // canvas's. On a slow GPU that held every second frame of ink back by a
    // refresh. Under the tip the cursor tells the user nothing and covers the ink,
    // so it is hidden from press to release; a hovering pen keeps it.

    /// Hide the cursor or give it back; asking twice does no harm.
    void setPenCursorHidden(bool hidden);

    class Traced;
    /// Every press, move and release that is the canvas's.
    void toTool(const PointerEvent& pe);
    InputTrace* m_trace = nullptr;

    // ----- Normalisation -----
    PointerEvent fromMouse(QMouseEvent* event, PointerEvent::Type type) const;
    PointerEvent fromTablet(QTabletEvent* event, PointerEvent::Type type) const;

    /// True if this press should arm an off-page pan instead of the tool:
    /// paged documents, non-touch sources, left or stylus tip only, a miss of
    /// every page by more than the edge tolerance, and nothing the current
    /// tool wants to grab there.
    bool shouldArmOffPagePan(const PointerEvent& pe) const;

    /// Movement below this many viewport pixels makes the release a tap.
    static constexpr qreal OFF_PAGE_PAN_TAP_SLOP_PX = 4.0;

    static bool isSynthesizedMouse(const QMouseEvent* event);
    bool isClickOfPenTap(const QMouseEvent* event) const;
    bool stylusActive() const
    {
        return m_pointerActive && m_activeSource == PointerEvent::Stylus;
    }

    bool touchEvent(QEvent* event);
    bool nativeGestureEvent(QEvent* event);

    /**
     * @brief Suppress off-axis scrolling for macOS trackpad gestures.
     * @param scrollDelta Scroll delta in document units.
     * @param pixelDelta The event's raw pixel delta, used for the thresholds so
     *                   that the feel does not change with zoom.
     * @return scrollDelta with the locked-out axis zeroed, or unchanged if this
     *         event is not a phase-carrying trackpad scroll.
     *
     * Only macOS needs it; elsewhere it changes nothing.
     */
    QPointF applyTrackpadAxisLock(const QWheelEvent* event,
                                  QPointF scrollDelta,
                                  QPoint pixelDelta);

    DocumentViewport& m_host;

    // ----- Pointer sequence -----
    bool m_pointerActive = false;                                 ///< A press is in flight
    PointerEvent::Source m_activeSource = PointerEvent::Unknown;  ///< Its source
    QPointF m_lastPointerPos;           ///< Last position, kept while hovering for the eraser cursor
    QPointF m_previousPointerPos;       ///< Position before the last trackPointer()
    bool m_hardwareEraserActive = false;  ///< The stylus eraser end is in use
    bool m_eraserHovers = false;          ///< It is about to be

    // ----- Pen cursor -----
    bool m_penCursorHidden = false;

    // ----- Off-page pan -----
    bool m_offPagePanArmed = false;     ///< Press landed off-page; still undecided
    bool m_offPagePanDragging = false;  ///< Slop exceeded, pan gesture running
    QPointF m_offPagePanStart;          ///< Viewport position of the arming press
    Qt::KeyboardModifiers m_offPagePanModifiers = Qt::NoModifier;  ///< Modifiers at press time

    // ----- Middle mouse pan (independent of the tool) -----
    bool m_isMiddleMousePanning = false;
    QPointF m_middleMouseLastPos;

    // ----- The button for a new page -----
    // The canvas draws it, so it is pressed here. What presses it doesn't reach the
    // tools and moves nothing; only a finger that wanders off moves the page.
    enum class ButtonBy { None, Mouse, Pen, Finger };
    ButtonBy m_buttonBy = ButtonBy::None;
    QPointF m_buttonDown;                          ///< Where the finger landed
    static constexpr qreal BUTTON_SLOP_PX = 12.0;  ///< How far it may move and still click
    /// @return true if @p pos is on the button.
    bool pressButton(ButtonBy by, QPointF pos);
    void moveOnButton(QPointF pos);
    void leaveButton();
    void releaseButton(bool clicked);

    // ----- A finger that uses the tool (ToolController::takesFinger) -----
    bool m_fingerDraws = false;
    QPointF m_fingerPos;
    /// It landed on something selected, and takes it along once it moves: a tap means
    /// something else, and two fingers move the page.
    bool m_fingerMayGrab = false;
    bool m_fingerGrabs = false;
    static constexpr qreal GRAB_SLOP_PX = 10.0;
    /// A finger that writes. The tool hears of it once it has moved so far, or is lifted: until
    /// then it could be the first of two.
    bool m_fingerWrites = false;
    bool m_fingerWaits = false;
    bool m_fingerKept = false;
    bool m_fingerIsDone = false;      ///< It was lifted, but not a hand that lies there, too
    int m_fingerId = 0;
    qint64 m_fingerSince = 0;         ///< When it landed (ms, InputSystem's clock)
    static constexpr qreal WRITE_SLOP_PX = 6.0;
    /// A second finger that lands later than that is a palm.
    static constexpr qint64 SECOND_FINGER_MS = 250;
    /// @return true if the finger is the tool's.
    bool fingerWrites(const FingersDown& now, bool palm);

    /// Does somebody try to write, while a finger moves the page? Twice within a few seconds
    /// it goes to and fro in a small place.
    struct Scribbles {
        bool watching = false;
        int seen = 0;
        QRectF box;
        QPointF last;
        qreal way = 0.0;
        qint64 since = 0;
        qint64 seenAt = 0;
    };
    Scribbles m_scribbles;
    void lookForScribbles(const FingersDown& now, bool lands);

    /// @return true if the finger is the tool's.
    bool fingerToTool(const FingersDown& now, bool lands, bool palm);
    PointerEvent fromFinger(PointerEvent::Type type) const;
    /// It belongs to something else from now on.
    void takeFingerFromTool();

    // ----- Touch -----
    FingerTracker m_fingers;
    TouchGestures m_touchGestures;
    void forgetTouch();
    /// The pen is on the screen. If it says nothing for a second, its release got lost.
    bool penWrites() const;
    qint64 m_penSeenMs = 0;           ///< The last pen event, InputSystem's clock
    qint64 m_touchCooldownSince = 0;  ///< ms, InputSystem's clock
    
    // Where the pen was last down, for isClickOfPenTap()
    QPointF m_penDown;
    QPointF m_penUp;
    qint64 m_penUpMs = -1;            ///< When it was lifted; -1: never
    bool m_droppingClick = false;
    bool m_touchCooldownActive = false;
    static constexpr qint64 TOUCH_COOLDOWN_MS = 300;
    /// True while the touch sequence in flight began on a child widget. Only
    /// TouchBegin carries a position we can hit-test, so the routing decision
    /// has to be remembered for the TouchUpdate and TouchEnd that follow.
    bool m_touchSequenceOnChild = false;

    // ----- Keys -----
    bool m_backtickHeld = false;  ///< Backtick (`) held: wheel pans vertically, deferred

    // ----- macOS trackpad axis lock -----
    // Windows precision touchpads and libinput lock a scroll gesture to one
    // axis at the driver level. macOS does not: it delivers raw two-axis deltas
    // as QWheelEvent, so scrolling straight by hand is difficult. This
    // reproduces the lock in-app, using the scroll phases that Qt only reports
    // on macOS.

    enum class ScrollAxisLock {
        Undecided,   ///< Too little travel so far to know what the user meant
        Vertical,    ///< X suppressed
        Horizontal,  ///< Y suppressed
        Free         ///< Both axes pass; the user is steering diagonally
    };

    ScrollAxisLock m_scrollLock = ScrollAxisLock::Undecided;
    QPointF m_scrollLockAccum;         ///< Travel since gesture start, screen px
    qreal m_scrollLockCross = 0.0;     ///< Signed cross-axis push since lock, screen px

    // The four numbers below trade "keeps a straight scroll straight" against
    // "lets a deliberate diagonal through". They are the only tuning knobs.

    /// Accumulated travel before committing. Enough to sample the gesture's
    /// real direction rather than its opening jitter, but every pixel of it is
    /// a window where both axes still pass, so it cannot grow far.
    static constexpr qreal SCROLL_LOCK_DECIDE_PX = 10.0;
    /// Consistent cross-axis travel needed to release the lock mid-gesture.
    static constexpr qreal SCROLL_LOCK_BREAKOUT_PX = 36.0;
    /// A sideways push only counts toward release once it exceeds this
    /// fraction of the same event's along-axis motion, i.e. steeper than ~31
    /// degrees off the locked axis. Below it the motion reads as drift, and
    /// letting it accumulate would unlock a straight scroll. At 1.0 and above
    /// no real diagonal can ever escape, which is the failure mode to avoid.
    static constexpr qreal SCROLL_LOCK_CROSS_RATIO = 0.6;
    /// If the weaker axis is at least this fraction of the stronger when the
    /// gesture commits, it started diagonal by intent, so never lock it. Set
    /// well clear of a casual crooked swipe: this is ~35 degrees off-axis.
    static constexpr qreal SCROLL_LOCK_DIAGONAL_RATIO = 0.7;

    friend class InputStage;
    friend class DocumentViewportTests;
    friend class PageLayoutTests;
    friend class InputRouterTests;
    friend class ToolControllerTests;
    friend class EdgelessBorderTests;
};
