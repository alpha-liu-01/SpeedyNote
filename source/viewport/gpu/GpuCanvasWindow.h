#pragma once

// ============================================================================
// GpuCanvasWindow - CanvasSurface with a surface of its own (R5 Task 5.4)
// ============================================================================
// The canvas is a small window within the window, on Wayland a subsurface: what
// it draws goes to the compositor as it is. As a QRhiWidget it would first go
// through Qt, which draws the whole window once more. On a Mali-T860 at 2048x1536
// that takes 6 ms of the 16.7 there are, and the canvas itself 4.
//
// It lies in front of everything Qt paints, so it also draws the widgets that are
// on it (CanvasWidgets). The window has to stay opaque: with a hole for a canvas
// behind it, KWin was as slow as before.
//
// On Android it is a TextureView in the window (R6): there Android draws the window
// from it, and Qt's own drawing of the window falls away. That view would keep all
// input to itself; CanvasInput.java hands it on.
//
// All of them share one QRhi, on OpenGL.
// ============================================================================

#include "../CanvasSurface.h"
#include "../CanvasWidgets.h"
#include "CanvasPacer.h"
#include "GpuCanvasRenderer.h"

#include <QWidget>

#include <memory>

class GpuCanvasWindow final : public QWidget, public CanvasSurface, private CanvasPacer::Canvas {
public:
    /// Whether to use it: on Wayland and Android, if OpenGL works. Decided once.
    static bool available();

    /// What all of them draw with; null if there is no OpenGL.
    static QRhi* sharedRhi();

    explicit GpuCanvasWindow(QWidget* parent);
    ~GpuCanvasWindow() override;

    QWidget* widget() override { return this; }
    CanvasRenderer& renderer() override { return m_renderer; }
    void requestFrame() override;
    QString backendName() const override;
    QImage grabFrame() override;
    QWindow* frameWindow() override;

    int picturesTaken() const { return m_widgets.picturesTaken(); }  // for tests

protected:
    void resizeEvent(QResizeEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    bool event(QEvent* event) override;

private:
    class Window;
    struct Device;

    static std::shared_ptr<Device>& sharedDevice();
    static std::shared_ptr<Device> makeDevice();

    bool paintFrame() override;
    void waitForCompositor() override;
    double refreshMs() const override;

    bool drawFrame(QRhiReadbackResult* readback);
    bool ensureSwapChain();
    void dropSwapChain();
    void exposed();
    void joinPacer();
    void fail(const QString& what);

    Window* m_window;       ///< Belongs to m_container
    QWidget* m_container;
    CanvasWidgets m_widgets;
    std::shared_ptr<CanvasPacer> m_pacer;
    std::shared_ptr<Device> m_device;
    std::unique_ptr<QRhiSwapChain> m_swapChain;
    std::unique_ptr<QRhiRenderBuffer> m_depthStencil;
    std::unique_ptr<QRhiRenderPassDescriptor> m_renderPass;
    bool m_built = false;   ///< The swap chain fits the window
    bool m_resized = false; ///< It had to be made to fit for this frame
    bool m_failed = false;
    GpuCanvasRenderer m_renderer;
};
