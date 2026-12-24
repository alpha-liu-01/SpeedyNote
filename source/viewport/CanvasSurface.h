#pragma once

// ============================================================================
// CanvasSurface - the GPU surface a DocumentViewport draws on (R3 Task 4.3)
// ============================================================================
// With a GPU renderer selected, DocumentViewport stays the host (input, tools,
// overlay widgets) and creates one CanvasSurface as a child that fills it. The
// surface owns the renderer and asks the host for each frame. Without one, the
// viewport paints itself with QPainterCanvasRenderer.
//
// There are two. GpuCanvasSurface is a QRhiWidget: Qt draws its texture into the
// window, under the other widgets. GpuCanvasWindow has a surface of its own that
// the compositor shows directly, which saves that copy of the whole window; on a
// slow GPU it takes longer than drawing the canvas (R5 Task 5.4). Used on Wayland and
// Android; SPEEDYNOTE_CANVAS_WINDOW=0 turns it off, =1 on for other platforms.
//
// This interface and its factory are always built; the surface itself (gpu/)
// only with the SPEEDYNOTE_GPU_CANVAS CMake switch.
// ============================================================================

#include "RenderTarget.h"

#include <QImage>
#include <QString>

#include <functional>

class CanvasRenderer;
class QWidget;
class QWindow;

enum class CanvasBackend {
    Cpu,  ///< QPainterCanvasRenderer, no surface
    Gpu,  ///< GpuCanvasRenderer in a GpuCanvasWindow or GpuCanvasSurface
};

/// The backend from SPEEDYNOTE_RENDERER (cpu or gpu), or else from CanvasChoice.
/// Falls back to Cpu, with a warning, when this build has no GPU canvas.
CanvasBackend requestedCanvasBackend();

class CanvasSurface {
public:
    virtual ~CanvasSurface() = default;

    /// The surface for @p backend as a child of @p host, below its other
    /// children, ignoring input. Null for Cpu and for backends not built in.
    static CanvasSurface* create(CanvasBackend backend, QWidget* host);

    /**
     * @brief Make @p window GPU-composited from the start.
     *
     * Qt decides how a window is composited when it creates the native window,
     * and MainWindow is shown before its first tab exists. Without this the
     * window stays a raster one, a surface added later cannot render, and the
     * viewport falls back to the CPU. Call it before the window is first
     * shown. Does nothing with the CPU renderer selected, or where the canvas has a
     * surface of its own: the window then stays a raster one.
     */
    static void prepareWindow(QWidget* window);

    virtual QWidget* widget() = 0;
    virtual CanvasRenderer& renderer() = 0;
    /// Schedule a full frame. Requests before the next frame are merged, and a
    /// hidden surface does not render.
    virtual void requestFrame() = 0;
    /// "GPU / OpenGL / <device>"; the device is known after the first frame.
    virtual QString backendName() const = 0;
    /// Draws a frame now and returns it, with the widgets on it if the surface
    /// draws those. For tests; null while hidden.
    virtual QImage grabFrame() = 0;
    /// The window whose frames show the canvas, for the benchmark.
    virtual QWindow* frameWindow() = 0;

    /// Draws one frame into the target with renderer(). Set by the host.
    std::function<void(const RenderTarget&)> onFrame;
    /// The GPU could not be used, and why; the host should go back to the CPU. May
    /// be called while painting, so don't delete the surface from it.
    std::function<void(const QString& why)> onFailed;
};
