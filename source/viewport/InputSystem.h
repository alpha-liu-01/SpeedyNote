#pragma once

// ============================================================================
// InputSystem - what the input code asks the system besides the events
// ============================================================================
// The time, which platform's corrections apply, how many fingers the system
// itself counts, and whether the pen is turned around. In one place, so that a
// recording can answer instead (InputPlayer): then a gesture made on an Android
// tablet takes the same way through InputRouter in a test on any computer.
// The system's own answers come from PlatformServices.
//
// GUI thread only.
// ============================================================================

#include <QPointF>
#include <QVector>
#include <QtGlobal>

class CanvasHost;

/// One touch event, with positions in viewport coordinates.
struct TouchFrame {
    enum Kind { Begin, Update, End, Cancel };
    enum State { Pressed, Updated, Stationary, Released };
    struct Point {
        int id = 0;
        State state = Updated;
        QPointF pos;
        qreal pressure = 0.0;
    };

    Kind kind = Update;
    bool touchpad = false;   ///< From a touchpad, not a screen
    qint64 stamp = 0;        ///< When it happened (ms), if the system says; else 0
    QVector<Point> points;
    int elsewhere = 0;       ///< Fingers on the UI, that the system counts as well
};

namespace InputSystem {

enum class Platform { Other, Android, IOS, MacOS };

/// What the system itself knows about the fingers on the screen. Qt loses some,
/// on Android after sleep and on iOS when a second one joins.
struct Fingers {
    int count = 0;
    qint64 ageMs = -1;      ///< Since the last touch; -1: none yet
    QPointF first, second;  ///< Viewport coordinates; only if positions is set
    bool positions = false;

    /// Older answers may be left over from before.
    bool fresh() const { return ageMs >= 0 && ageMs < 100; }
};

/// Answers from a recording.
struct Answers {
    Platform platform = Platform::Other;
    qint64 nowNs = 0;
    Fingers fingers;
    bool penIsEraser = false;
};

/// Whose corrections apply.
Platform platform();

/// A clock that only goes forward. Only differences count.
qint64 nowNs();
inline qint64 nowMs() { return nowNs() / 1000000; }

/// Android and iOS count the fingers themselves; elsewhere count is 0.
Fingers fingers();
/// Where the first two are, in the coordinates of @p view. @return false if unknown.
bool fingerPositions(const CanvasHost& canvas, QPointF& first, QPointF& second);

/// The pen is turned to its eraser end, and Qt may not have noticed (Android).
bool penIsEraser();

/// From now on @p answers count instead of the system; null: the system again.
/// They are read at every question, so the caller may change them in between.
void answerWith(const Answers* answers);

/// Until the next call these are the fingers, whoever asks; null: ask again.
/// Android counts on another thread, so two questions during one event can get
/// different answers, and a recording would not say what SpeedyNote went by.
void holdFingers(const Fingers* fingers);

} // namespace InputSystem
