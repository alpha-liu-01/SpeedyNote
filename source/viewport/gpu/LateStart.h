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
