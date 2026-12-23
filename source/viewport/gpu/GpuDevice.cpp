// ============================================================================
// GpuDevice - Implementation
// ============================================================================

#include "GpuDevice.h"

#include "GpuCanvasWindow.h"

#include <QOffscreenSurface>

#include <memory>
#include <rhi/qrhi.h>

namespace {

#ifndef Q_OS_DARWIN
GpuDevice deviceOf(QRhi* rhi)
{
    if (!rhi) {
        return {};
    }
    const QRhiDriverInfo info = rhi->driverInfo();
    return {true, QString::fromUtf8(info.deviceName),
            info.deviceType == QRhiDriverInfo::CpuDevice};
}
#endif

#ifdef Q_OS_WIN
const GpuDevice& direct3D12Device()
{
    static const GpuDevice device = [] {
        QRhiD3D12InitParams params;
        return deviceOf(std::unique_ptr<QRhi>(QRhi::create(QRhi::D3D12, &params)).get());
    }();
    return device;
}
#endif

GpuDevice probe()
{
    if (gpuFault("create")) {
        return {};
    }
#if defined(Q_OS_DARWIN)
    return {true, {}, false};  // Metal is always there, and never software
#elif defined(Q_OS_WIN)
    if (useDirect3D12()) {
        return direct3D12Device();
    }
    QRhiD3D11InitParams params;
    return deviceOf(std::unique_ptr<QRhi>(QRhi::create(QRhi::D3D11, &params)).get());
#else
    if (GpuCanvasWindow::available()) {
        return deviceOf(GpuCanvasWindow::sharedRhi());  // the canvas keeps using it
    }
#if QT_CONFIG(opengl)
    QRhiGles2InitParams params;
    const std::unique_ptr<QOffscreenSurface> surface(QRhiGles2InitParams::newFallbackSurface());
    params.fallbackSurface = surface.get();
    return deviceOf(std::unique_ptr<QRhi>(QRhi::create(QRhi::OpenGLES2, &params)).get());
#else
    return {};
#endif
#endif
}

} // namespace

const GpuDevice& probeGpuDevice()
{
    static const GpuDevice device = probe();
    return device;
}

#ifdef Q_OS_WIN
bool useDirect3D12()
{
    static const bool use = [] {
        const QString asked = qEnvironmentVariable("SPEEDYNOTE_GPU_API").trimmed().toLower();
        return asked != QLatin1String("d3d11") && direct3D12Device().found
            && !direct3D12Device().cpu;
    }();
    return use;
}
#endif

bool gpuFault(const char* where)
{
#if defined(SPEEDYNOTE_DEBUG) || defined(SPEEDYNOTE_BENCH)
    return qEnvironmentVariable("SPEEDYNOTE_GPU_FAULT") == QLatin1String(where);
#else
    Q_UNUSED(where);
    return false;
#endif
}
