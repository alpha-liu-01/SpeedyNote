// ============================================================================
// CanvasChoice - Implementation
// ============================================================================

#include "CanvasChoice.h"

#ifdef SPEEDYNOTE_GPU_CANVAS
#include "gpu/GpuDevice.h"
#endif

#include <QCoreApplication>
#include <QDebug>
#include <QGuiApplication>
#include <QSettings>

#include <optional>

namespace {

const QString kSetting = QStringLiteral("display/canvasRenderer");  // auto, gpu, cpu
const QString kRate = QStringLiteral("display/canvasFrameRate");    // auto, once, twice
const QString kStarting = QStringLiteral("canvas/gpuStarting");
const QString kCrashed = QStringLiteral("canvas/gpuCrashed");
const QString kNotice = QStringLiteral("canvas/gpuCrashNotice");

bool s_ignoreSettings = false;

QSettings settings()
{
    return QSettings(QStringLiteral("SpeedyNote"), QStringLiteral("App"));
}

CanvasChoice::Rate rateNamed(const QString& name)
{
    return name == QLatin1String("once")  ? CanvasChoice::Rate::Once
         : name == QLatin1String("twice") ? CanvasChoice::Rate::Twice
                                          : CanvasChoice::Rate::Auto;
}

CanvasChoice choose()
{
    if (s_ignoreSettings || !CanvasChoice::gpuBuilt()) {
        return {};
    }
    if (GpuStartGuard::takeMark()) {
        QSettings s = settings();
        s.setValue(kCrashed, true);
        s.setValue(kNotice, true);
    }
    bool asked = false;
    const CanvasChoice choice = CanvasChoice::decide(
        CanvasChoice::setting(), CanvasChoice::gpuByDefault(), CanvasChoice::gpuCrashed(), [&] {
            asked = true;
#ifdef SPEEDYNOTE_GPU_CANVAS
            GpuStartGuard::instance().starting();
            return probeGpuDevice();
#else
            return GpuDevice();
#endif
        });
    if (asked && choice.backend == CanvasBackend::Cpu) {
        GpuStartGuard::instance().clear();
    }
    if (!choice.reason.isEmpty()) {
        qInfo().noquote() << "Canvas on the CPU:" << choice.reason;
    }
    return choice;
}

} // namespace

// ============================================================================
// CanvasChoice
// ============================================================================

const CanvasChoice& CanvasChoice::current()
{
    static const CanvasChoice choice = choose();
    return choice;
}

void CanvasChoice::ignoreSettings(bool ignore)
{
    s_ignoreSettings = ignore;
}

bool CanvasChoice::gpuBuilt()
{
#ifdef SPEEDYNOTE_GPU_CANVAS
    return true;
#else
    return false;
#endif
}

bool CanvasChoice::gpuByDefault()
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_WIN) || defined(Q_OS_DARWIN)
    return true;
#else
    // Not on X11, where the canvas is drawn another way (GpuCanvasSurface) that no
    // real GPU has run yet
    return QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
#endif
}

CanvasChoice::Setting CanvasChoice::setting()
{
    const QString value = settings().value(kSetting).toString();
    return value == QLatin1String("gpu") ? Setting::Gpu
         : value == QLatin1String("cpu") ? Setting::Cpu
                                         : Setting::Auto;
}

void CanvasChoice::setSetting(Setting setting)
{
    settings().setValue(kSetting, setting == Setting::Gpu   ? QStringLiteral("gpu")
                                  : setting == Setting::Cpu ? QStringLiteral("cpu")
                                                            : QStringLiteral("auto"));
    tryGpuAgain();
}

CanvasChoice::Rate CanvasChoice::rate()
{
    static const Rate rate = [] {
        if (!canPaintTwice()) {
            return Rate::Once;
        }
        const QString asked = qEnvironmentVariable("SPEEDYNOTE_FRAME_RATE").trimmed().toLower();
        if (!asked.isEmpty()) {
            return rateNamed(asked);
        }
        return s_ignoreSettings ? Rate::Auto : rateSetting();
    }();
    return rate;
}

bool CanvasChoice::canPaintTwice()
{
#ifdef Q_OS_IOS
    return false;  // Metal shows every frame there, one per refresh
#else
    return true;
#endif
}

CanvasChoice::Rate CanvasChoice::rateSetting()
{
    return rateNamed(settings().value(kRate).toString());
}

void CanvasChoice::setRateSetting(Rate rate)
{
    settings().setValue(kRate, rate == Rate::Once    ? QStringLiteral("once")
                               : rate == Rate::Twice ? QStringLiteral("twice")
                                                     : QStringLiteral("auto"));
}

bool CanvasChoice::gpuCrashed()
{
    return settings().value(kCrashed, false).toBool();
}

void CanvasChoice::tryGpuAgain()
{
    QSettings s = settings();
    s.remove(kCrashed);
    s.remove(kNotice);
}

bool CanvasChoice::takeCrashNotice()
{
    if (s_ignoreSettings) {
        return false;
    }
    QSettings s = settings();
    const bool notice = s.value(kNotice, false).toBool();
    if (notice) {
        s.remove(kNotice);
    }
    return notice;
}

CanvasChoice CanvasChoice::decide(Setting setting, bool gpuByDefault, bool crashed,
                                  const std::function<GpuDevice()>& device)
{
    if (setting == Setting::Cpu) {
        return {};
    }
    if (setting == Setting::Auto && !gpuByDefault) {
        return {};
    }
    if (crashed) {
        return {CanvasBackend::Cpu, QStringLiteral("the GPU canvas crashed while starting")};
    }
    if (setting == Setting::Auto) {
        const GpuDevice gpu = device();
        const QString why = gpu.found ? notAGpu(gpu) : QStringLiteral("no usable graphics API");
        if (!why.isEmpty()) {
            return {CanvasBackend::Cpu, why};
        }
    }
    return {CanvasBackend::Gpu, {}};
}

QString CanvasChoice::notAGpu(const GpuDevice& device)
{
    // Parts of driver names, in lower case. Keep this short: a wrong entry takes
    // the GPU canvas from someone, a missing one only leaves them to choose.
    static const char* const kSoftware[] = {
        "llvmpipe", "softpipe", "lavapipe",  // Mesa without a GPU; also most VMs on Linux
        "software rasterizer",               // Mesa's older name for the same
        "swiftshader",                       // Google's, in the Android emulator
        "microsoft basic render",            // Windows without a driver, or over Remote Desktop
        "gdi generic",                       // Windows' own OpenGL
    };
    // These pass drawing on to the host's GPU, slowly, and with bugs of their own.
    static const char* const kVirtual[] = {"svga3d", "vmware", "virtualbox"};

    const QString name = device.name.toLower();
    for (const char* part : kSoftware) {
        if (name.contains(QLatin1String(part))) {
            return QStringLiteral("no GPU, only %1").arg(QLatin1String(part));
        }
    }
    for (const char* part : kVirtual) {
        if (name.contains(QLatin1String(part))) {
            return QStringLiteral("a virtual GPU (%1)").arg(QLatin1String(part));
        }
    }
    return device.cpu ? QStringLiteral("no GPU, only software") : QString();
}

// ============================================================================
// GpuStartGuard
// ============================================================================

GpuStartGuard& GpuStartGuard::instance()
{
    // Never deleted, as nothing tells it when the last viewport is gone
    static GpuStartGuard* const guard = new GpuStartGuard;
    return *guard;
}

GpuStartGuard::GpuStartGuard()
{
    m_timer.setSingleShot(true);
    m_timer.setInterval(kGoodMs);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        // With no frame yet, only the preparations went well
        m_proven = m_frames > 0;
        clear();
    });
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { clear(); });
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
                if (state == Qt::ApplicationSuspended || state == Qt::ApplicationHidden) {
                    clear();
                }
            });
}

void GpuStartGuard::starting()
{
    if (!m_proven && !m_marked && !s_ignoreSettings
        && qEnvironmentVariableIsEmpty("SPEEDYNOTE_RENDERER")) {
        mark();
    }
}

void GpuStartGuard::frame()
{
    if (m_proven) {
        return;
    }
    if (m_frames++ >= kGoodFrames) {
        m_proven = true;
        clear();
    } else {
        starting();
    }
}

void GpuStartGuard::mark()
{
    m_marked = true;
    QSettings s = settings();
    s.setValue(kStarting, true);
    s.sync();  // on disk before the driver gets its chance
    m_timer.start();
}

void GpuStartGuard::clear()
{
    m_timer.stop();
    if (m_marked) {
        m_marked = false;
        settings().remove(kStarting);
    }
}

bool GpuStartGuard::takeMark()
{
    QSettings s = settings();
    const bool marked = s.value(kStarting, false).toBool();
    if (marked) {
        s.remove(kStarting);
    }
    return marked;
}
