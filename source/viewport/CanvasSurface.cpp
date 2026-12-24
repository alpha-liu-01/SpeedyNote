// ============================================================================
// CanvasSurface - backend selection and creation
// ============================================================================

#include "CanvasSurface.h"

#include "CanvasChoice.h"

#ifdef SPEEDYNOTE_GPU_CANVAS
#include "gpu/GpuCanvasSurface.h"
#include "gpu/GpuCanvasWindow.h"
#endif

#include <QDebug>
#include <QWidget>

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

CanvasSurface* CanvasSurface::create(CanvasBackend backend, QWidget* host)
{
    CanvasSurface* surface = nullptr;
#ifdef SPEEDYNOTE_GPU_CANVAS
    if (backend == CanvasBackend::Gpu) {
        GpuStartGuard::instance().starting();
        if (GpuCanvasWindow::available()) {
            surface = new GpuCanvasWindow(host);
        } else {
            surface = new GpuCanvasSurface(host);
        }
    }
#else
    Q_UNUSED(backend)
#endif
    if (surface) {
        QWidget* w = surface->widget();
        w->setObjectName(QStringLiteral("canvasSurface"));
        // Input goes to the host as if the surface were not there.
        w->setAttribute(Qt::WA_TransparentForMouseEvents);
        w->setFocusPolicy(Qt::NoFocus);
        w->setGeometry(host->rect());
        w->lower();
    }
    return surface;
}

void CanvasSurface::prepareWindow(QWidget* window)
{
#ifdef SPEEDYNOTE_GPU_CANVAS
    if (requestedCanvasBackend() == CanvasBackend::Gpu) {
        GpuStartGuard::instance().starting();
        if (GpuCanvasWindow::available()) {
            return;
        }
    }
#endif
    if (CanvasSurface* primer = create(requestedCanvasBackend(), window)) {
        // Never shown: Qt looks at hidden children too, and that is enough.
        primer->widget()->setGeometry(0, 0, 1, 1);
        primer->widget()->hide();
    }
}
