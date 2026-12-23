#pragma once

// ============================================================================
// LateStart - how long a frame may wait before it is painted (R5)
// ============================================================================
// The compositor asks for a frame right after it has shown the last one. A frame
// painted at once is often ready long before it is needed, and shows input that
// old. Waiting a few milliseconds first shows newer input. How long is safe
// depends on the device and on what is on screen, and the only way to see that a
// wait was too long is a missed refresh. So the wait grows by a millisecond after
// a good while without a miss, and any miss ends it. The more misses, the longer
// that while: a device without time to spare soon stops trying.
// ============================================================================

#include <QtGlobal>

class LateStart {
public:
    static constexpr int kSteadyFrames = 120;      ///< Without a miss, before the wait grows
    static constexpr int kMaxSteadyFrames = 3840;  ///< The same after many misses
    static constexpr int kMaxWaitMs = 5;

    /// The compositor asked for the next frame @p elapsedMs after it had asked
    /// for this one, on a screen that refreshes every @p refreshMs.
    void frameShown(double elapsedMs, double refreshMs)
    {
        // Fast screens leave less room
        const int most = qMin(kMaxWaitMs, int(refreshMs * 0.31));
        m_waitMs = qMin(m_waitMs, most);
        if (elapsedMs > 1.5 * refreshMs) {
            if (m_steady > 0 || m_waitMs > 0) {  // several in a row count once
                m_needed = qMin(2 * m_needed, kMaxSteadyFrames);
            }
            m_waitMs = m_steady = 0;
            return;
        }
        if (++m_steady < m_needed) {
            return;
        }
        m_steady = 0;
        if (m_waitMs < most) {
            ++m_waitMs;
        } else {
            m_needed = qMax(m_needed / 2, kSteadyFrames);
        }
    }

    int waitMs() const { return m_waitMs; }

private:
    int m_waitMs = 0;
    int m_steady = 0;              ///< Frames since the last miss or change
    int m_needed = kSteadyFrames;
};

/// On Windows no compositor asks for frames and misses can't be seen. With
/// Direct3D 11 a frame that is handed over first waits for the screen, and then for
/// the next picture of the screen: with one frame in the queue (GpuCanvasSurface) a
/// frame painted at once shows input some 40 ms old. So painting waits after each
/// frame, as long as the paint itself still fits in before the refresh. The GPU
/// keeps more than one refresh for its part, so it loses nothing.
class WaitAfterFrame {
public:
    static constexpr double kMostOfRefresh = 0.6;  ///< 10 ms at 60 Hz
    static constexpr double kSpareMs = 4.0;        ///< For the window's own part, and late timers

    /// The canvas took @p ms of the GUI thread.
    void painted(double ms) { m_paintMs = qMax(ms, m_paintMs * 0.95); }

    int waitMs(double refreshMs) const
    {
        return qMax(0, int(qMin(refreshMs * kMostOfRefresh, refreshMs - m_paintMs - kSpareMs)));
    }

private:
    double m_paintMs = 0.0;  ///< The longest lately
};

/// With Direct3D 12 frames wait for nothing: a new one replaces the one that is
/// about to be shown. Painting more often than the screen shows then makes what it
/// shows newer. This keeps that to a useful rate.
class FrameCap {
public:
    /// Twice the screen's rate, or the same where that is fast already.
    static double periodMs(double refreshMs)
    {
        return refreshMs > 1000.0 / 119.0 ? refreshMs / 2.0 : refreshMs;
    }

    /// After a frame, @p nowMs on any clock: how long until the next may be painted.
    /// Whole milliseconds, but the rate is right on average.
    int waitMs(double nowMs, double periodMs)
    {
        m_dueMs = qMax(m_dueMs + periodMs, nowMs - periodMs);
        return qMax(0, int(m_dueMs - nowMs));
    }

private:
    double m_dueMs = 0.0;
};
