#pragma once

// ============================================================================
// OffscreenCanvas - renders frames into a texture and reads them back (R3 4.4)
// ============================================================================
// Runs a GPU CanvasRenderer without a window, for --test-gpu-golden. The API
// comes from SPEEDYNOTE_GPU_TEST_API (gl, vulkan, d3d11, metal) or is the
// platform's usual one; Linux tries OpenGL, then Vulkan.
// ============================================================================

#include "../CanvasSurface.h"

#include <QImage>
#include <QSize>

#include <functional>
#include <memory>

class OffscreenCanvas {
public:
    /// Null, with a printed reason, when no graphics API works here.
    static std::unique_ptr<OffscreenCanvas> create();
    ~OffscreenCanvas();

    /// "Vulkan / llvmpipe ..."
    QString deviceName() const;

    /**
     * @brief Renders one frame and reads it back.
     * @param pixels      Size in device pixels.
     * @param clearColor  What a Canvas Painter pass clears to (raw QRhi
     *                    renderers clear for themselves).
     * @param draw        Draws the frame, as CanvasSurface::onFrame.
     */
    QImage render(CanvasBackend backend, QSize pixels, qreal dpr, const QColor& clearColor,
                  const std::function<void(const RenderTarget&)>& draw);

    /// The same without the picture: returns when the GPU has finished the
    /// frame. False if it could not be drawn.
    bool renderOnly(CanvasBackend backend, QSize pixels, qreal dpr, const QColor& clearColor,
                    const std::function<void(const RenderTarget&)>& draw);

private:
    OffscreenCanvas();
    struct Private;
    QImage renderFrame(CanvasBackend backend, QSize pixels, qreal dpr, const QColor& clearColor,
                       const std::function<void(const RenderTarget&)>& draw, QRect readBack);
    std::unique_ptr<Private> d;
};
