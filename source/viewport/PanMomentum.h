#pragma once

// ============================================================================
// PanMomentum - a flicked page coasting to a stop (R5 Task 5.1)
// ============================================================================
// Plain maths, no clock and no timer: whoever draws the frames says how much
// time went by since the last one. The way only depends on the time, so it is
// the same on a 60, 90, 120 or 144 Hz screen and when frames are missed.
//
// Lengths are document units, so the same flick on the screen goes less far in
// the document when zoomed in.
// ============================================================================

#include <QPointF>
#include <QVector>

#include <cmath>

class PanMomentum {
public:
    /// Below this the page stands still (document units per ms).
    static constexpr qreal MIN_VELOCITY = 0.05;

    /// Start from @p velocity (document units per ms).
    /// @return false, and not started, if that is too slow.
    bool start(QPointF velocity)
    {
        const qreal speed = std::hypot(velocity.x(), velocity.y());
        m_velocity = velocity;
        m_elapsed = 0.0;
        m_duration = speed > MIN_VELOCITY ? DECAY_MS * std::log(speed / MIN_VELOCITY) : 0.0;
        return active();
    }

    void stop() { m_duration = 0.0; }
    bool active() const { return m_duration > 0.0; }

    /// @p ms later: what to add to the pan. The step that reaches the end ends it.
    QPointF advance(qreal ms)
    {
        if (!active()) {
            return QPointF();
        }
        // A long stall (a page being read) continues the movement instead of
        // jumping to where it would have been.
        const qreal before = m_elapsed;
        m_elapsed = qMin(m_elapsed + qBound<qreal>(0.0, ms, MAX_STEP_MS), m_duration);
        const QPointF step = m_velocity * (reach(m_elapsed) - reach(before));
        if (m_elapsed >= m_duration) {
            stop();
        }
        return step;
    }

private:
    // The speed falls to 0.92 of itself in 16 ms. Those were the steps of the
    // timer this replaces; at multiples of 16 ms the way is still the same.
    static constexpr qreal DECAY_MS = 191.8894;  ///< -16 / ln(0.92)
    static constexpr qreal REACH_MS = 184.0;     ///< 16 * 0.92 / (1 - 0.92)
    static constexpr qreal MAX_STEP_MS = 100.0;

    /// The way after @p ms, for a velocity of 1.
    static qreal reach(qreal ms) { return -REACH_MS * std::expm1(-ms / DECAY_MS); }

    QPointF m_velocity;
    qreal m_elapsed = 0.0;
    qreal m_duration = 0.0;
};

/**
 * @brief How fast a finger was when it left the screen.
 *
 * From the way it made in the last moments, not from single events: those come in
 * bunches when the GUI thread was busy with a frame, some 0 ms apart and some 15.
 */
class FlickVelocity {
public:
    void clear() { m_samples.clear(); }

    void add(qint64 ms, QPointF position)
    {
        while (!m_samples.isEmpty() && ms - m_samples.first().ms > HORIZON_MS) {
            m_samples.removeFirst();
        }
        m_samples.append({ms, position});
    }

    /// Pixels per ms for a finger lifted at @p ms; zero if it had stopped before.
    QPointF at(qint64 ms) const
    {
        if (m_samples.isEmpty() || ms - m_samples.last().ms > HORIZON_MS) {
            return QPointF();
        }
        const Sample& last = m_samples.last();
        for (int i = int(m_samples.size()) - 2; i >= 0; --i) {
            const qint64 span = last.ms - m_samples[i].ms;
            if (span >= SPAN_MS || (i == 0 && span > 0)) {
                return (last.position - m_samples[i].position) / qreal(span);
            }
        }
        return QPointF();
    }

private:
    static constexpr qint64 HORIZON_MS = 100;  ///< What is older doesn't count
    static constexpr qint64 SPAN_MS = 40;      ///< Enough to look at

    struct Sample {
        qint64 ms;
        QPointF position;
    };
    QVector<Sample> m_samples;
};
