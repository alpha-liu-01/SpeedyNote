#pragma once

// ============================================================================
// CanvasSurface - the GPU surface a DocumentViewport draws on (R3 Task 4.3)
// ============================================================================
// With a GPU renderer selected, DocumentViewport stays the host (input, tools,
// overlay widgets) and creates one CanvasSurface as a child that fills it. The
// surface owns the renderer and asks the host for each frame. Without one, the
// viewport paints itself with QPainterCanvasRenderer.
//
// This interface and its factory are always built; the surfaces themselves
// (gpu/) only with the SPEEDYNOTE_GPU_CANVAS CMake switch.
// ============================================================================

#include "RenderTarget.h"

#include <QColor>
#include <QString>

#include <functional>

class CanvasRenderer;
class QWidget;

enum class CanvasBackend {
    Cpu,      ///< QPainterCanvasRenderer, no surface
    Painter,  ///< Qt Canvas Painter
    Rhi,      ///< Raw QRhi meshes
};

/// The backend from SPEEDYNOTE_RENDERER (cpu, painter or rhi; default cpu).
/// Falls back to Cpu, with a warning, when this build lacks the one asked for.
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
     * shown. Does nothing with the CPU renderer selected.
     */
    static void prepareWindow(QWidget* window);

    virtual QWidget* widget() = 0;
    virtual CanvasRenderer& renderer() = 0;
    /// Schedule a full frame. Requests before the next frame are merged, and a
    /// hidden surface does not render.
    virtual void requestFrame() = 0;
    /// Colour around the pages, for surfaces that clear before the frame.
    virtual void setClearColor(const QColor& color) = 0;
    /// "Canvas Painter / OpenGL / <device>"; the device is known after the
    /// first frame.
    virtual QString backendName() const = 0;

    /// Draws one frame into the target with renderer(). Set by the host.
    std::function<void(const RenderTarget&)> onFrame;
    /// The GPU could not be used; the host should go back to the CPU. May be
    /// called while painting, so don't delete the surface from it.
    std::function<void()> onFailed;
};
