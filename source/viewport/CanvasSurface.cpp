// ============================================================================
// CanvasSurface - backend selection
// ============================================================================

#include "CanvasSurface.h"

#include "CanvasChoice.h"

#include <QDebug>

CanvasBackend requestedCanvasBackend()
{
    const QString name = qEnvironmentVariable("SPEEDYNOTE_RENDERER").trimmed().toLower();
    if (name.isEmpty()) {
        return CanvasChoice::current().backend;
    }
    if (name == QLatin1String("cpu")) {
        return CanvasBackend::Cpu;
    }
#ifdef SPEEDYNOTE_GPU_CANVAS
    if (name == QLatin1String("gpu")) {
        return CanvasBackend::Gpu;
    }
#endif
    static bool warned = false;
    if (!warned) {
        warned = true;
        qWarning().noquote() << "SPEEDYNOTE_RENDERER=" + name
                             << "is unknown or not in this build; using the CPU renderer";
    }
    return CanvasBackend::Cpu;
}
