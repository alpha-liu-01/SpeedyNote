#pragma once

// ============================================================================
// QuickFrames - when a Qt Quick window paints, and canvases under its items
// ============================================================================
// (alpha3 4.4) Qt Quick paints whenever its window gets an UpdateRequest. This keeps
// Qt's own requests back and sends one when CanvasPacer says so, so that the canvas
// is as fast here as in a window of its own: Qt's timing cost a refresh more of lag.
// It needs Qt Quick's render loop to be on the main thread, see prepareApp().
//
// Canvases (Part) are drawn first in the window's one pass, each in its part of it,
// and Qt Quick's items on top. There is no copy of the canvas, and nothing else is
// painted under it.
//
// Animations in the UI go on with our frames; the timer Qt has for them would ask
// for frames at the wrong moments.
// ============================================================================

#include "../viewport/RenderTarget.h"
#include "../viewport/gpu/CanvasPacer.h"

#include <QColor>
#include <QElapsedTimer>
#include <QObject>
#include <QVector>

#include <functional>
#include <memory>
#include <utility>

class QQuickWindow;

class QuickFrames final : public QObject, private CanvasPacer::Canvas {
public:
    /// A canvas in the window.
    class Part {
    public:
        virtual ~Part() = default;
        /// Before the pass; see RenderTarget::inPass. @p target has all but its part.
        virtual void prepareFrame(RenderTarget target) = 0;
        /// What is around its pages.
        virtual QColor color() const = 0;
        /// The window's graphics are going away, and all that was made with them.
        virtual void releaseGraphics() = 0;
        /// Qt Quick itself does without a GPU here.
        virtual void noGraphics() = 0;
    };

    /// Before the first window of Qt Quick is made.
    static void prepareApp();
    /// How a window has to be set up, before it is first shown.
    static void prepareWindow(QQuickWindow* window);

    /// The one for @p window, made when first asked for. Lives as long as the window.
    static QuickFrames* of(QQuickWindow* window);

    void add(Part* part);
    void remove(Part* part);

    /// Something new is to be seen, or an item has to hear about a finger: Qt Quick
    /// keeps its movements until the next frame, so without one nothing moves.
    void request();

    /// Each time a frame is about to be handed over. For the benchmark.
    std::function<void()> onFrame;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    class Animations;

    explicit QuickFrames(QQuickWindow* window);
    ~QuickFrames() override;

    bool paintFrame() override;
    void waitForCompositor() override;
    double refreshMs() const override;
    /// Direct3D 12: a frame can get stuck in the queue and stay there, because we fill
    /// it as fast as it empties. Then each frame has to wait before it can begin.
    bool isBehind() const override { return m_beginMs > 2.0; }

    bool uiChanged() const;
    void prepareParts();
    void drawParts();

    QQuickWindow* m_window;
    std::unique_ptr<CanvasPacer> m_pacer;
    std::shared_ptr<Animations> m_animations;  ///< One for all windows
    QVector<Part*> m_parts;
    QVector<std::pair<Part*, std::function<void()>>> m_drawn;  ///< In this frame
    QColor m_clearedTo;           ///< This frame's
    QElapsedTimer m_begin;
    double m_beginMs = 0.0;
    bool m_passing = false;       ///< The UpdateRequest is ours
    bool m_awaited = false;       ///< One will be the compositor's answer
    bool m_painted = false;
};
