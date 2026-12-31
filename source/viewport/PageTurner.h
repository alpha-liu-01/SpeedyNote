#pragma once

// ============================================================================
// PageTurner - turning pages in "one page at a time" (F3)
// ============================================================================
// What a finger, a wheel or a key does to the page is decided here; the viewport
// moves the camera and draws. Plain logic without a clock: whoever calls says how
// late it is.
//
//   - A page that fits the view stays in its middle. Dragged sideways it takes the
//     next one along, and when let go one of the two slides into place.
//   - A page that is larger moves up to its edge first. Only a drag that began at
//     the edge goes on to the next page.
//   - Past the last page it gives way a little and comes back.
//   - Only fingers turn pages by dragging, on the screen or on a touchpad that says
//     when they are put down and lifted. The pen and the mouse move the page.
// ============================================================================

#include "PanMomentum.h"
#include "ViewportCamera.h"

#include <QPointF>

#include <cmath>

/// From one pan to another, quickly at first.
class PanGlide {
public:
    void start(QPointF from, QPointF to, qreal ms)
    {
        m_from = from;
        m_to = to;
        m_duration = ms;
        m_elapsed = 0.0;
    }
    void stop() { m_duration = 0.0; }
    bool active() const { return m_duration > 0.0; }

    /// @p ms later. The step that reaches the end ends it.
    QPointF advance(qreal ms)
    {
        // A long stall continues the movement instead of jumping
        m_elapsed += qBound<qreal>(0.0, ms, 50.0);
        if (m_elapsed >= m_duration) {
            stop();
            return m_to;
        }
        const qreal left = 1.0 - m_elapsed / m_duration;
        return m_to + (m_from - m_to) * (left * left * left);
    }

private:
    QPointF m_from;
    QPointF m_to;
    qreal m_duration = 0.0;
    qreal m_elapsed = 0.0;
};

class PageTurner {
public:
    explicit PageTurner(const ViewportCamera& camera) : m_camera(camera) {}

    // ----- Dragging -----

    /// The view is at rest at the camera's pan.
    void beginDrag();
    /// This drag may take the next page along.
    void letTurn() { m_mayTurn = true; }
    /// Moves by @p delta (document units). @return where the view is then.
    QPointF drag(QPointF delta);
    /// The group beside the one the view is on that shows at @p pan, or -1.
    int groupBeside(QPointF pan) const;
    /// Let go at @p pan, with @p velocity (document units per ms, of the pan).
    /// @return the group to go to.
    int release(QPointF pan, QPointF velocity) const;

    // ----- Wheel and touchpad -----

    struct Wheel {
        QPointF delta;         ///< Document units, as for scrolling
        qreal steps = 0.0;     ///< Of a wheel; 0: a touchpad
        bool begins = false;   ///< The fingers were put on the touchpad
        bool coasts = false;   ///< They have left it, and the system goes on by itself
        qint64 ms = 0;         ///< When
        bool ends = false;     ///< They have just left it
    };
    struct Move {
        QPointF pan;           ///< Within the page
        int turn = 0;          ///< Or one page on (1) or back (-1)
    };
    Move wheel(const Wheel& event);
    /// The wheel or touchpad moved while a page was still sliding into place: that
    /// doesn't count, but it is no new movement either.
    void wheelWhileSliding(qint64 ms) { m_lastMs = ms; }

    // Two fingers on a touchpad that tells when a movement begins and ends. Sideways
    // from where the page can't move any further they hold it like a finger on the
    // screen does. All else is for wheel().

    enum class Pad {
        Scrolls,   ///< Not for turning: wheel(), with the event as it is now
        Waits,     ///< Nothing to do
        Grabs,     ///< Start dragging, by the event's delta
        Drags,     ///< Drag on by the event's delta
        LetsGo,    ///< See padVelocity()
    };
    Pad pad(Wheel& event);
    /// Whether with @p event the fingers begin to say where they go. A page that
    /// slides has to be in its place before, as they may take hold of it.
    bool padSetsOut(const Wheel& event) const
    {
        return (m_hold == Hold::Begun || m_hold == Hold::Open) && !event.begins && !event.ends
            && !event.coasts && !event.delta.isNull();
    }
    /// For release(). Zero for a short way: the page then slides back.
    QPointF padVelocity(qint64 ms) const;

    // ----- Sliding -----

    /// How long it takes from one pan to another.
    qreal slideMs(QPointF from, QPointF to) const;
    /// Where to start on @p group: its beginning, or its end when going back.
    /// @p pan: where on the page the view is now.
    QPointF startOn(int group, bool atEnd, QPointF pan) const;

private:
    /// Forward in the notebook for a way to the right.
    int forward(qreal x) const { return (x > 0) != m_camera.isMirrored() ? 1 : -1; }

    const ViewportCamera& m_camera;

    // Dragging
    enum class Way { Open, Sideways, UpAndDown };
    Way m_way = Way::Open;
    bool m_mayTurn = false;
    QPointF m_start;
    QPointF m_wanted;       ///< Where the finger wants the view to be
    static constexpr qreal kDecided = 8.0;      ///< Pixels until it is clear where a finger goes
    static constexpr qreal kFarEnough = 0.25;   ///< Of the view, to turn when let go
    static constexpr qreal kFastEnough = 0.3;   ///< Pixels per ms
    static constexpr qreal kGivesWay = 0.25;    ///< Of the way, where there is no page

    // Wheel
    qreal m_turned = 0.0;   ///< Towards the next turn: steps of a wheel, or pixels
    qint64 m_lastMs = 0;
    bool m_done = false;    ///< This movement on the touchpad has scrolled or turned
    static constexpr qreal kPadTurns = 150.0;   ///< Pixels on a touchpad for one turn
    static constexpr qint64 kPadRests = 200;    ///< ms without events: a new movement

    // Touchpad that tells when a movement begins
    /// Begun: by fingers, if they go on. What macOS adds after they have left may
    /// begin like a movement of its own, and is still part of the one before.
    enum class Hold { None, Begun, Open, Page, Scroll, Over };
    Hold m_hold = Hold::None;
    Hold m_before = Hold::Over;   ///< Of the movement before
    qint64 m_begunMs = 0;
    QPointF m_padWay;             ///< Pixels, since the movement began
    FlickVelocity m_padSpeed;
    static constexpr qreal kPadFlick = 60.0;    ///< Pixels, for the speed to count
};
