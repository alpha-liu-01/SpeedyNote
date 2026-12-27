#pragma once

// ============================================================================
// BenchStage - the canvas that --bench-pan measures, and what it is in
// ============================================================================
// A widget, or with SPEEDYNOTE_CANVAS_QUICK=1 an item in Qt Quick, with BenchUi.qml
// around it (alpha3 4.4).
// ============================================================================

#include <functional>
#include <memory>

class DocumentViewport;
class QObject;
class QString;
class QWidget;
class QWindow;

class BenchStage {
public:
    static bool wantsQuick();
    /// Null, and why on stderr, if this build can't.
    static std::unique_ptr<BenchStage> create(const QString& title);
    virtual ~BenchStage() = default;

    virtual DocumentViewport& viewport() = 0;
    /// Null in Qt Quick.
    virtual QWidget* widget() { return nullptr; }
    /// Where the canvas gets its input, and on the screen.
    virtual QWindow* window() = 0;
    /// Whose frames show it.
    virtual QWindow* frameWindow() = 0;
    /// Full screen; back when it is there.
    virtual void show() = 0;
    virtual void hide() = 0;

    /// BenchUi.qml; null for a widget.
    virtual QObject* ui() { return nullptr; }
    /// Called for each frame of the window, with the canvas in it or not.
    virtual void onFrame(std::function<void()>) {}
};
