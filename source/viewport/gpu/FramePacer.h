#pragma once

// ============================================================================
// FramePacer - when and how a window with a GPU canvas paints (R3)
// ============================================================================
// One per top-level window. Two things Qt does cost too much with a canvas that
// changes on every frame:
//
// 1. Waiting. Qt paints widgets as soon as something changes and then blocks in
//    the buffer swap until the compositor has taken the previous frame. Every
//    frame then shows input from one refresh earlier, the GUI thread sleeps
//    through most of the time, and one late frame leaves the queue a frame
//    deeper. The pacer turns that around: while a frame is on its way to the
//    compositor it holds the window's updates back, and when the compositor
//    asks for the next frame it lets one update through that paints everything
//    that changed since. The swap has nothing left to wait for.
//    On Wayland QWindow::requestUpdate() follows the compositor's frame callbacks.
//    On Windows with Direct3D 12 the swap doesn't wait at all, and the pacer lets up
//    to twice as many frames through as the screen shows (FrameCap). With Direct3D 11
//    the swap goes on waiting, but painting starts later (WaitAfterFrame).
//    With CanvasChoice::Rate::Twice the swap doesn't wait on X11 and macOS either.
//    Once per refresh on Windows is Direct3D 11 (useDirect3D12()).
//    SPEEDYNOTE_FRAME_PACING=0 turns it off, for comparison.
//    Where frames are ready with time to spare, painting on Wayland also waits a few
//    milliseconds after the compositor asked (LateStart), so that it shows newer
//    input. SPEEDYNOTE_LATE_START=0 turns only these waits off.
//
// 2. Repainting. When a canvas and an ordinary widget (a scroll bar, a label)
//    need painting in the same update, Qt adds the whole canvas to what it
//    paints with QPainter and uploads: some 12 MB per frame on a tablet. So the
//    canvas asks the pacer for its frames and is never dirty as far as Qt knows.
//    The pacer renders it just before the window's update, which then paints
//    only the other widgets and shows the canvas's new texture with them.
// ============================================================================

#include "LateStart.h"

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVector>
#include <QWindow>

class QWidget;

class FramePacer final : public QObject {
public:
    /// The pacer of @p window, a top-level widget; made on first use. Null
    /// while it has no native window.
    static FramePacer* of(QWidget* window);

    /// Render @p canvas, a QRhiWidget, with the window's next frame. Use this
    /// instead of canvas->update().
    void requestFrame(QWidget* canvas);

protected:
    bool eventFilter(QObject* object, QEvent* event) override;

private:
    explicit FramePacer(QWidget* window);
    void update();
    bool capped() const;
    void framePainted();
    void giveUp();
    void frameTaken();
    void frameAsked();

    QWidget* m_window;
    QPointer<QWindow> m_handle;
    QVector<QPointer<QWidget>> m_canvases;  ///< Want a frame
    bool m_posted = false;    ///< An update for them is in the event queue
    bool m_updating = false;  ///< Within update()

    // Pacing
    bool m_paced = false;
    bool m_inFlight = false;  ///< The compositor has not asked for a new frame yet
    bool m_held = false;      ///< An update waits for that
    bool m_requested = false; ///< requestUpdate() has not been answered yet
    bool m_outdated = false;  ///< Its answer will be about an older frame
    QTimer m_watchdog;        ///< A hidden window gets no frame callbacks
    LateStart m_lateStart;            ///< Wayland
    WaitAfterFrame m_waitAfterFrame;  ///< Windows, Direct3D 11
    FrameCap m_frameCap;              ///< Where the swap doesn't wait
    QElapsedTimer m_clock;
    QTimer m_wait;            ///< Between the compositor asking and painting
    QElapsedTimer m_asked;    ///< Since it last asked; invalid if this frame didn't wait for that
};
