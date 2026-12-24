#pragma once

// ============================================================================
// RenderTarget - what a CanvasRenderer draws one frame into (R3 Task 4.2)
// ============================================================================
// The CPU renderer reads paintDevice; the GPU renderer reads the rest. Plain
// pointers and forward declarations only, so builds without the GPU canvas
// need no QRhi headers. Everything is owned by the caller and valid for the
// frame only.
// ============================================================================

#include <QtGlobal>

QT_BEGIN_NAMESPACE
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
    QRhiCommandBuffer* cb = nullptr;   ///< Recording, no pass begun
    QRhiRenderTarget* rt = nullptr;

    qreal dpr = 1.0;                   ///< Device pixels per logical pixel

    static RenderTarget forPaintDevice(QPaintDevice* device)
    {
        RenderTarget target;
        target.paintDevice = device;
        return target;
    }
};
