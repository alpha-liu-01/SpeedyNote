// ============================================================================
// CanvasSurface - backend selection and creation
// ============================================================================

#include "CanvasSurface.h"

#ifdef SPEEDYNOTE_GPU_CANVAS
#include "gpu/RhiCanvasSurface.h"
#ifdef SPEEDYNOTE_CANVAS_PAINTER
#include "gpu/PainterCanvasSurface.h"
#endif
#endif

#include <QDebug>
#include <QWidget>

CanvasBackend requestedCanvasBackend()
{
    const QString name = qEnvironmentVariable("SPEEDYNOTE_RENDERER").trimmed().toLower();
    if (name.isEmpty() || name == QLatin1String("cpu")) {
        return CanvasBackend::Cpu;
    }
#ifdef SPEEDYNOTE_GPU_CANVAS
    if (name == QLatin1String("rhi")) {
        return CanvasBackend::Rhi;
    }
#ifdef SPEEDYNOTE_CANVAS_PAINTER
    if (name == QLatin1String("painter")) {
        return CanvasBackend::Painter;
    }
#endif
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
    if (backend == CanvasBackend::Rhi) {
        surface = new RhiCanvasSurface(host);
    }
#ifdef SPEEDYNOTE_CANVAS_PAINTER
    if (backend == CanvasBackend::Painter) {
        surface = new PainterCanvasSurface(host);
    }
#endif
#else
    Q_UNUSED(backend)
#endif
    if (surface) {
        QWidget* w = surface->widget();
        // Input goes to the host as if the surface were not there.
        w->setAttribute(Qt::WA_TransparentForMouseEvents);
        w->setFocusPolicy(Qt::NoFocus);
        // It covers the host, so the host need not paint underneath.
        w->setAttribute(Qt::WA_OpaquePaintEvent);
        w->setGeometry(host->rect());
        w->lower();
    }
    return surface;
}

void CanvasSurface::prepareWindow(QWidget* window)
{
    if (CanvasSurface* primer = create(requestedCanvasBackend(), window)) {
        // Never shown: Qt looks at hidden children too, and that is enough.
        primer->widget()->setGeometry(0, 0, 1, 1);
        primer->widget()->hide();
    }
}
