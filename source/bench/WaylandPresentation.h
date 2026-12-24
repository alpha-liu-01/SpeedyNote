#pragma once

// ============================================================================
// WaylandPresentation - presented-frame timestamps for the benchmarks (R3.2)
// ============================================================================
// Built only in ENABLE_BENCHMARK builds on Linux with wayland-client found
// (defines SPEEDYNOTE_BENCH_WAYLAND).
//
// A painted frame is not a shown frame: Qt raster widgets on Wayland are not
// paced by frame callbacks, and the compositor may drop commits that arrive
// faster than it can show them. wp_presentation (presentation-time protocol)
// tells, per surface commit, whether and when the compositor displayed it.
//
// Use: request() right before a commit (the benchmark calls it at the end of
// paintEvent; Qt commits right after), then dispatch() regularly and take()
// the results. Feedback objects live on a private event queue, so this never
// interferes with Qt's own Wayland event handling.
// ============================================================================

#include <QVector>
#include <QtGlobal>

#include <memory>

class QWindow;

#ifdef SPEEDYNOTE_BENCH_WAYLAND

class WaylandPresentation {
public:
    struct Result {
        qint64 tag = 0;          ///< what request() was given
        bool presented = false;  ///< false: the compositor discarded the commit
        qint64 presentNs = 0;    ///< CLOCK_MONOTONIC ns when it reached the screen
        quint32 refreshNs = 0;   ///< output refresh period, 0 if unknown
        quint32 flags = 0;       ///< WP_PRESENTATION_FEEDBACK_KIND_* bits
    };

    /// nullptr unless @p window is a Wayland window whose compositor supports
    /// wp_presentation with CLOCK_MONOTONIC.
    static std::unique_ptr<WaylandPresentation> create(QWindow* window);
    ~WaylandPresentation();

    /// Ask for feedback on the next commit of the window's surface.
    void request(qint64 tag);
    /// Process feedback events that have arrived.
    void dispatch();
    /// Feedback requested but not yet answered.
    int pending() const { return m_pending; }
    /// Results since the last take(), in arrival order.
    QVector<Result> take();

    struct Impl;

private:
    WaylandPresentation() = default;
    std::unique_ptr<Impl> d;
    int m_pending = 0;
    QVector<Result> m_results;
    friend struct Impl;
};

#else  // !SPEEDYNOTE_BENCH_WAYLAND: same API, never available.

class WaylandPresentation {
public:
    struct Result {
        qint64 tag = 0;
        bool presented = false;
        qint64 presentNs = 0;
        quint32 refreshNs = 0;
        quint32 flags = 0;
    };
    static std::unique_ptr<WaylandPresentation> create(QWindow*) { return nullptr; }
    void request(qint64) {}
    void dispatch() {}
    int pending() const { return 0; }
    QVector<Result> take() { return {}; }
};

#endif
