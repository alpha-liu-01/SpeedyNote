#pragma once

// ============================================================================
// FingerTracker - which fingers are really on the screen
// ============================================================================
// Qt's touch events are not always the whole truth: after sleep Android forgets
// fingers, and on the iPad events leave out fingers that moved, or a gesture
// "ends" while two of three fingers are still there. Both systems count the
// fingers themselves (InputSystem::fingers()). All corrections are in here, so
// that TouchGestures only sees fingers that land, move and lift.
//
// What each correction is for is in tests/input: the gestures of real devices.
// ============================================================================

#include "InputSystem.h"

#include <QPointF>
#include <QVector>

class CanvasHost;

/// The fingers after one touch event.
struct FingersDown {
    struct Finger {
        int id = 0;    ///< Ours: stays the same until this finger lifts
        QPointF pos;   ///< Viewport coordinates
    };
    QVector<Finger> fingers;   ///< Those whose place is known
    int count = 0;             ///< How many there are. From three on, not all places may be known.
    bool cancelled = false;    ///< The system took them away, nobody lifted them
    qint64 stamp = 0;          ///< When, in ms. Only differences count.
};

class FingerTracker {
public:
    /// @p view: to ask the system for places in its coordinates.
    FingersDown update(const TouchFrame& frame, const CanvasHost& canvas);

    /// Forget all fingers.
    void clear() { m_fingers.clear(); }

private:
    struct Finger {
        int id = 0;
        int qtId = -1;       ///< -1: only the system knows of it
        QPointF pos;
        qint64 seen = 0;     ///< When an event last told of it (ms)
        bool inEvent = false;
    };

    void takePoint(const TouchFrame::Point& point, qint64 now);
    static bool othersAreDown(const TouchFrame& frame);
    /// Adds and moves the fingers that Qt leaves out. @return how many the system counts, 0 if unknown.
    int askSystem(const CanvasHost& canvas, int elsewhere);
    Finger* nearest(QPointF pos, bool (*wanted)(const Finger&), qreal within);

    QVector<Finger> m_fingers;
    int m_nextId = 1;

    /// A finger that no event tells of for so long has lifted, if the system
    /// doesn't say otherwise. (After sleep, Android may not report the lifting.)
    static constexpr qint64 kForgottenMs = 500;
    /// As far as a finger can be from where it was a moment ago ...
    static constexpr qreal kSameFingerPx = 100.0;
    /// ... and one that Qt reports as new from where the system saw it land.
    static constexpr qreal kLandedPx = 40.0;
    /// Android's own positions count from the top of the window, Qt's from below the
    /// status bar (at least 24 pixels). Less than this is only a finger that moved on.
    static constexpr qreal kOffsetPx = 12.0;
};
