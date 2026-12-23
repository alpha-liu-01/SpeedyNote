#pragma once

// ============================================================================
// CanvasPacer - when canvases with surfaces of their own paint (R5 Task 5.4)
// ============================================================================
// What FramePacer does for a window with canvases in it, for canvases that are
// windows themselves (GpuCanvasWindow): no frame is painted before the compositor
// has taken the one before, so that the buffer swap never waits, and where there
// is time to spare painting starts a little later (LateStart), for newer input.
//
// Each canvas hears from the compositor on its own, but all of one window (split
// view) share this: they paint on the same thread and the same GPU, so when both
// move, one that waits holds up the other. They wait together, and a refresh that
// either misses ends the wait for both.
// ============================================================================

#include "LateStart.h"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <QVector>

#include <functional>
#include <memory>

class QWidget;

class CanvasPacer final : public QObject {
public:
    /// What a canvas has to be able to do.
    class Canvas {
    public:
        virtual ~Canvas() = default;
        /// Paint a frame and hand it over. False: it can't be seen, nothing was done.
        virtual bool paintFrame() = 0;
        /// Have the compositor call asked() when it wants the next frame.
        virtual void waitForCompositor() = 0;
        virtual double refreshMs() const = 0;

    private:
        friend class CanvasPacer;
        bool m_wanted = false;
        bool m_inFlight = false;   ///< The compositor has not taken its last frame yet
        bool m_waiting = false;    ///< waitForCompositor() has not been answered yet
        bool m_outdated = false;   ///< Its answer will be about an older frame
        QElapsedTimer m_since;     ///< It asked for this frame; invalid if it didn't
        QElapsedTimer m_handedOver;
    };

    /// The one that all canvases in @p window share.
    static std::shared_ptr<CanvasPacer> of(const QWidget* window);

    /// @p paced, @p late: see SPEEDYNOTE_FRAME_PACING and SPEEDYNOTE_LATE_START
    CanvasPacer(bool paced, bool late);

    void add(Canvas* canvas) { m_canvases.append(canvas); }
    void remove(Canvas* canvas) { m_canvases.removeAll(canvas); }

    /// @p canvas has something new to show.
    void request(Canvas* canvas);
    /// The compositor wants the next frame of @p canvas.
    void asked(Canvas* canvas);
    /// It was hidden or shown again: its last frame may never be taken.
    void giveUp(Canvas* canvas);

    int waitMs() const { return m_lateStart.waitMs(); }

protected:
    bool event(QEvent* event) override;

private:
    void paintSoon();
    void paint();
    void lookForLost();

    QVector<Canvas*> m_canvases;
    LateStart m_lateStart;
    QTimer m_wait;            ///< Between the compositor asking and painting
    QTimer m_watchdog;        ///< A hidden window hears nothing from the compositor
    bool m_posted = false;
    const bool m_paced;
    const bool m_late;
};
