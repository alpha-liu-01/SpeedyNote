#pragma once

// ============================================================================
// CanvasSurface - the GPU surface a DocumentViewport draws on (R3 Task 4.3)
// ============================================================================
// With a GPU renderer selected, DocumentViewport stays the host (input, tools) and
// asks its CanvasHost for one CanvasSurface. The surface owns the renderer and asks
// back for each frame. Without one, the viewport paints itself with
// QPainterCanvasRenderer. CanvasItem has one, which draws into the window of Qt Quick,
// under its items (QuickFrames).
//
// This interface is always built; what it is made of (gpu/) only with the
// SPEEDYNOTE_GPU_CANVAS CMake switch.
// ============================================================================

#include "RenderTarget.h"

#include <QImage>
#include <QString>

#include <functional>

class CanvasRenderer;
class QWindow;

enum class CanvasBackend {
    Cpu,  ///< QPainterCanvasRenderer, no surface
    Gpu,  ///< GpuCanvasRenderer
};

/// The backend from SPEEDYNOTE_RENDERER (cpu or gpu), or else from CanvasChoice.
/// Falls back to Cpu, with a warning, when this build has no GPU canvas.
CanvasBackend requestedCanvasBackend();

class CanvasSurface {
public:
    virtual ~CanvasSurface() = default;

    virtual CanvasRenderer& renderer() = 0;
    /// Schedule a full frame. Requests before the next frame are merged, and a
    /// hidden surface does not render.
    virtual void requestFrame() = 0;
    /// "GPU / OpenGL / <device>"; the device is known after the first frame.
    virtual QString backendName() const = 0;
    /// Draws a frame now and returns it, with what lies on it. For tests; null while hidden.
    virtual QImage grabFrame() = 0;
    /// The window whose frames show the canvas, for the benchmark.
    virtual QWindow* frameWindow() = 0;

    /// Draws one frame into the target with renderer(). Set by the host.
    std::function<void(const RenderTarget&)> onFrame;
    /// The GPU could not be used, and why; the host should go back to the CPU. May
    /// be called while painting, so don't delete the surface from it.
    std::function<void(const QString& why)> onFailed;
};
