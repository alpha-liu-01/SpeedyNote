#pragma once

// ============================================================================
// CanvasChoice - which renderer the canvas gets, and why (R6)
// ============================================================================
// SPEEDYNOTE_RENDERER=cpu|gpu decides if it is set. Otherwise it is decided once
// per run, before the first window with a canvas, from the user's setting:
//
//   CPU   the CPU canvas
//   GPU   the GPU canvas
//   Auto  the GPU canvas where it is the default and there is a real GPU
//
// Neither gets the GPU after it crashed there (GpuStartGuard), until the user asks
// for it again. Whatever is chosen here, a viewport whose GPU canvas can't start
// goes on with the CPU by itself (CanvasSurface::onFailed).
//
// Also how often the GPU canvas paints while something moves (Rate).
// ============================================================================

#include "CanvasSurface.h"

#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>

/// The GPU that the canvas would use (see gpu/GpuDevice.h).
struct GpuDevice {
    bool found = false;
    QString name;          ///< With the driver; may be empty
    bool cpu = false;      ///< It says itself that it is none
};

class CanvasChoice {
public:
    enum class Setting { Auto, Gpu, Cpu };

    CanvasBackend backend = CanvasBackend::Cpu;
    QString reason;        ///< Why the CPU, unless that was asked for. Not translated.

    /// This run's, without a look at SPEEDYNOTE_RENDERER. Decided by the first call.
    static const CanvasChoice& current();
    /// For tests and benchmarks: the CPU, and nothing is read or written.
    static void ignoreSettings(bool ignore = true);

    /// Whether this build has the GPU canvas.
    static bool gpuBuilt();
    /// Whether Auto is the GPU canvas on this platform, given a real GPU.
    static bool gpuByDefault();
    static Setting setting();
    /// For the next start. Also forgets a crash.
    static void setSetting(Setting setting);

    /// Frames per refresh of the screen. Two show newer input where the GPU has the
    /// time, and cost frames where it hasn't. Auto: two with Direct3D 12 and on Android (below 120 Hz), on Wayland
    /// when it turns out to go well (DoubleRate), one elsewhere.
    enum class Rate { Auto, Once, Twice };
    /// This run's: SPEEDYNOTE_FRAME_RATE=auto|once|twice if set, else the setting.
    static Rate rate();
    /// Whether the platform can show the second frame instead of the first.
    static bool canPaintTwice();
    static Rate rateSetting();
    static void setRateSetting(Rate rate);  ///< For the next start

    /// The GPU canvas crashed, and is not used until setSetting() or tryGpuAgain().
    static bool gpuCrashed();
    static void tryGpuAgain();
    /// Whether to tell the user of that crash. True once.
    static bool takeCrashNotice();

    /// The rules, without settings. @p device is asked for only if it matters.
    static CanvasChoice decide(Setting setting, bool gpuByDefault, bool crashed,
                               const std::function<GpuDevice()>& device);
    /// Empty for a real GPU, or what makes it slower than the CPU canvas.
    static QString notAGpu(const GpuDevice& device);
};

/**
 * @brief Leaves a mark in the settings while the GPU canvas is starting.
 *
 * Bad drivers crash with their first context or first frames. The next start then
 * finds the mark and uses the CPU, or the user could not even reach the setting.
 * The mark goes after some frames, or after a while without a crash: a page that
 * does not change draws only a few. It also goes with the app into the background,
 * where Android ends apps without a word.
 */
class GpuStartGuard : public QObject {
public:
    static constexpr int kGoodFrames = 60;
    static constexpr int kGoodMs = 5000;

    static GpuStartGuard& instance();

    /// The GPU is about to be used. Does nothing if SPEEDYNOTE_RENDERER chose it.
    void starting();
    /// A frame is about to be drawn, so the one before went well.
    void frame();
    /// It is not used after all.
    void clear();
    bool isMarked() const { return m_marked; }

    /// Whether the run before this one left its mark. Takes it away.
    static bool takeMark();

private:
    GpuStartGuard();
    void mark();

    QTimer m_timer;
    int m_frames = 0;
    bool m_marked = false;
    bool m_proven = false;
};
