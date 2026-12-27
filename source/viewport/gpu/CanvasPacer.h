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
//
// Where the GPU has time to spare, or the user says so, they paint twice per refresh
// instead (DoubleRate, CanvasChoice::Rate). Then nothing waits for the compositor;
// its answers only tell whether it still shows a frame at every refresh.
// Android never asks for a frame, so there a clock keeps the rate (FrameCap).
// ============================================================================

#include "../CanvasChoice.h"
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
        /// Its last frame had to wait for older ones: leave one out, or that stays so.
        virtual bool isBehind() const { return false; }

    private:
        friend class CanvasPacer;
        bool m_wanted = false;
        bool m_inFlight = false;   ///< The compositor has not taken its last frame yet
        bool m_waiting = false;    ///< waitForCompositor() has not been answered yet
        bool m_outdated = false;   ///< Its answer will be about an older frame
        QElapsedTimer m_since;     ///< It asked for this frame; invalid if it didn't
        QElapsedTimer m_handedOver;  ///< The frame that the compositor's answer is about
    };

    /// The one that all canvases in @p window share.
    static std::shared_ptr<CanvasPacer> of(const QWidget* window);

    /// @p paced, @p late: see SPEEDYNOTE_FRAME_PACING and SPEEDYNOTE_LATE_START.
    /// @p asks: the compositor answers waitForCompositor() when it wants a frame.
    CanvasPacer(bool paced, bool late, CanvasChoice::Rate rate = CanvasChoice::Rate::Once,
                bool asks = true);

    void add(Canvas* canvas) { m_canvases.append(canvas); }
    void remove(Canvas* canvas) { m_canvases.removeAll(canvas); }

    /// @p canvas has something new to show.
    void request(Canvas* canvas);
    /// The compositor wants the next frame of @p canvas.
    void asked(Canvas* canvas);
    /// It was hidden or shown again: its last frame may never be taken.
    void giveUp(Canvas* canvas);

    int waitMs() const { return m_lateStart.waitMs(); }
    bool paintsTwice() const;

protected:
    bool event(QEvent* event) override;

private:
    void paintSoon();
    void paint();
    void lookForLost();

    QVector<Canvas*> m_canvases;
    LateStart m_lateStart;
    DoubleRate m_doubleRate;
    FrameCap m_frameCap;
    QElapsedTimer m_clock;
    QTimer m_wait;            ///< Until painting: after the compositor asked, or after a frame
    QTimer m_watchdog;        ///< A hidden window hears nothing from the compositor
    bool m_posted = false;
    const bool m_paced;
    const bool m_late;
    const bool m_asks;
    const CanvasChoice::Rate m_rate;
};
