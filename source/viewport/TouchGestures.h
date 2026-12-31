#pragma once

// ============================================================================
// TouchGestures - what fingers do to the view
// ============================================================================
// One finger moves the page and flicks it, two zoom and move it, three hold it.
// The number of fingers alone decides which, and a finger that takes the place
// of another starts from where it is. While the pen writes, everything on the
// screen is a palm. (The systems filter that themselves, as far as we have seen; it
// is for those that don't.)
//
// It gets clean fingers from FingerTracker and doesn't know about platforms.
// ============================================================================

#include "FingerTracker.h"
#include "PanMomentum.h"
#include "../core/ToolType.h"

#include <QPointF>
#include <QVector>

class DocumentViewport;

class TouchGestures {
public:
    /// @p host must outlive this.
    explicit TouchGestures(DocumentViewport& host) : m_host(host) {}

    /// @p penWrites: the pen is on the screen, so fingers that land now are a palm.
    void fingers(const FingersDown& now, bool penWrites);

    /// The pen has come down: what the fingers were doing is over, and until all
    /// have lifted they are a palm.
    void penDown();

    /// Forget everything. The view's own gesture, a coasting page included, is
    /// left to the caller.
    void reset();

    TouchGestureMode mode() const { return m_mode; }
    /// Ends the gesture if the mode is another one.
    void setMode(TouchGestureMode mode);

    /// Three fingers touched the screen for a moment. Nothing does that yet.
    int threeFingerTaps() const { return m_threeFingerTaps; }

private:
    enum class State {
        None,
        Pan,    ///< One finger
        Pinch,  ///< Two
        Hold,   ///< Three and more: nothing moves
        Palm    ///< Any number, until all have lifted
    };

    void enter(State state, const FingersDown& now);
    /// @p velocity: what the page coasts on with, viewport pixels per ms.
    void leave(QPointF velocity = QPointF());
    void pan(const FingersDown& now);
    void pinch(const FingersDown& now);
    bool beginsToZoom(qreal distance, QPointF middle, qint64 stamp);

    DocumentViewport& m_host;
    bool m_upright = false;       ///< This pan goes only up and down
    bool m_sideways = false;      ///< or only to the side
    bool m_mayTurn = false;       ///< which it does if it begins so
    QPointF m_wayFrom;
    TouchGestureMode m_mode = TouchGestureMode::Disabled;
    State m_state = State::None;

    // ----- Pan -----
    int m_first = 0;        ///< The finger that moves the page, or one of the two that pinch
    QPointF m_lastPos;
    FlickVelocity m_flick;

    // ----- Pinch -----
    int m_second = 0;
    qreal m_lastDistance = 0.0;
    bool m_zooms = false;   ///< The user means to zoom: from then on until a finger lifts
    qreal m_scale = 1.0;    ///< Smoothed, from one event to the next

    // Two fingers that move the page never stay at the same distance. It is a zoom if
    // their distance changes by enough, and by more than the hand has moved. The numbers
    // are from the recordings in tests/input.
    struct TwoFingers {
        qint64 stamp;
        qreal distance;
        QPointF middle;
        qreal way = 0.0;  ///< How far the middle has gone up to here: back and forth is not near
    };
    /// As they landed; once the hand moves, the last kMovingMs
    QVector<TwoFingers> m_pinchPath;
    bool m_handMoves = false;
    static constexpr qreal kZoomStarts = 0.1;        ///< Part of the distance, while the hand rests
    static constexpr qreal kZoomStartsMoving = 0.15; ///< The same just after landing, and while it moves,
    static constexpr qreal kZoomLeastMoving = 24.0;  ///< then at least this much, in pixels
    static constexpr qreal kHandMoves = 30.0;        ///< Pixels from where they landed
    static constexpr qint64 kMovingMs = 250;
    /// The first positions of a finger can be off, above all at the edge of the screen.
    static constexpr qint64 kLandingMs = 30;
    /// Smaller changes are jitter, until they add up.
    static constexpr qreal kZoomJitter = 0.007;
    /// How much of a change shows at once: more is quicker but restless.
    static constexpr qreal kZoomSmoothing = 0.4;

    // ----- Three fingers -----
    qint64 m_threeSince = -1;  ///< ms; -1: there were no three
    int m_threeFingerTaps = 0;
    static constexpr qint64 kTapMs = 300;
};
