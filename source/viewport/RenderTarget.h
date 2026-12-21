#pragma once

// ============================================================================
// RenderTarget - what a CanvasRenderer draws one frame into (R3 Task 4.2)
// ============================================================================
// The CPU renderer reads paintDevice; the GPU renderers read the rest. Plain
// pointers and forward declarations only, so builds without the GPU canvas
// need no QRhi headers. Everything is owned by the caller and valid for the
// frame only.
// ============================================================================

#include <QtGlobal>

QT_BEGIN_NAMESPACE
class QCanvasPainter;
class QPaintDevice;
class QRhi;
class QRhiCommandBuffer;
class QRhiRenderTarget;
QT_END_NAMESPACE

struct RenderTarget {
    // ----- CPU -----
    QPaintDevice* paintDevice = nullptr;

    // ----- GPU -----
    QRhi* rhi = nullptr;
    QRhiCommandBuffer* cb = nullptr;   ///< Recording, no pass begun (raw QRhi)
    QRhiRenderTarget* rt = nullptr;
    /// Canvas Painter: the painter of a pass the caller has begun (and ends),
    /// in logical coordinates.
    QCanvasPainter* painter = nullptr;

    qreal dpr = 1.0;                   ///< Device pixels per logical pixel

    static RenderTarget forPaintDevice(QPaintDevice* device)
    {
        RenderTarget target;
        target.paintDevice = device;
        return target;
    }
};
