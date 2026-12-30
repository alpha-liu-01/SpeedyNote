#pragma once

// ============================================================================
// BenchStage - the canvas that --bench-pan measures, and what it is in
// ============================================================================
// A widget, or with SPEEDYNOTE_CANVAS_QUICK=1 an item in Qt Quick, with BenchUi.qml
// around it (alpha3 4.4), or with SPEEDYNOTE_CANVAS_QUICK=app the real new UI (7.5).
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
    /// A second canvas beside the first, which gets half of the room. Null: it can't.
    virtual DocumentViewport* split() { return nullptr; }
    /// Full screen; back when it is there.
    virtual void show() = 0;
    virtual void hide() = 0;

    // UI that can be moved; a widget has none.
    virtual bool hasUi() const { return false; }
    virtual void showLauncher(bool) {}
    virtual void flickLauncher(double /*speed*/) {}
    /// 0: away, 1: all of it is seen
    virtual void pullSheet(double) {}
    virtual void openTray(bool) {}
    /// The canvas gets another size in every frame.
    virtual void openSidebar(bool) {}
    virtual void showSettings(bool) {}
    virtual void flickSettings(double /*speed*/) {}
    /// Called for each frame of the window, with the canvas in it or not.
    virtual void onFrame(std::function<void()>) {}
};
