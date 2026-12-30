#pragma once

// ============================================================================
// CanvasChoiceTests - which canvas is chosen, and what a crash changes (R6)
// ============================================================================
// Run with: speedynote --test-canvas-choice (debug-output builds)
//
// The rules first. Then, with a GPU canvas in the build and a display, this program
// starts itself again as a small window with a canvas and lets that crash in its
// first GPU frame (SPEEDYNOTE_GPU_FAULT), to see what the next starts do. All
// settings are in a temporary folder.
// ============================================================================

#include "CanvasChoice.h"
#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#ifdef SPEEDYNOTE_QUICK
#include "../quick/CanvasItem.h"
#include "../quick/QuickWindow.h"

#include <QQuickWindow>
#endif

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>
#include <memory>

class CanvasChoiceTests {
public:
    static bool runAllTests()
    {
        if (qEnvironmentVariableIsSet(kChild)) {
            return runChild();
        }
        printf("\n=== Which canvas ===\n");
        s_failures = 0;
        testRules();
        testDevices();
        testStarts();
        printf("%s\n", s_failures ? "=== Which canvas: FAILED ===" : "=== Which canvas: PASSED ===");
        return s_failures == 0;
    }

private:
    static constexpr const char* kChild = "SPEEDYNOTE_TEST_CANVAS_CHILD";
    static constexpr const char* kFolder = "SPEEDYNOTE_TEST_SETTINGS_DIR";
    static inline int s_failures = 0;

    static void check(bool ok, const QString& what)
    {
        printf("  %s %s\n", ok ? "PASS" : "FAIL", qPrintable(what));
        fflush(stdout);
        s_failures += ok ? 0 : 1;
    }

    static void testRules()
    {
        printf(" the rules\n");
        using Setting = CanvasChoice::Setting;
        int asked = 0;
        const auto choose = [&](Setting setting, bool byDefault, bool crashed, GpuDevice device) {
            asked = 0;
            return CanvasChoice::decide(setting, byDefault, crashed, [&] {
                ++asked;
                return device;
            });
        };
        const GpuDevice real{true, QStringLiteral("Mali-T860"), false};
        const GpuDevice software{true, QStringLiteral("Mesa llvmpipe (LLVM 23)"), false};
        const auto gpu = [](const CanvasChoice& c) {
            return c.backend == CanvasBackend::Gpu && c.reason.isEmpty();
        };
        const auto cpu = [](const CanvasChoice& c, bool why) {
            return c.backend == CanvasBackend::Cpu && c.reason.isEmpty() == !why;
        };
        check(cpu(choose(Setting::Cpu, true, true, real), false) && asked == 0,
              "CPU is the CPU, and nobody looks for a GPU");
        check(gpu(choose(Setting::Gpu, false, false, software)) && asked == 0,
              "GPU is the GPU, whatever it is");
        check(cpu(choose(Setting::Gpu, true, true, real), true), "but not after a crash");
        check(gpu(choose(Setting::Auto, true, false, real)) && asked == 1, "automatic: a real GPU");
        check(cpu(choose(Setting::Auto, true, false, software), true), "not a software one");
        check(cpu(choose(Setting::Auto, true, false, {}), true), "not without a graphics API");
        check(cpu(choose(Setting::Auto, true, true, real), true) && asked == 0,
              "not after a crash, and the driver is left alone");
        check(cpu(choose(Setting::Auto, false, false, real), false) && asked == 0,
              "not where it is not the default");
    }

    static void testDevices()
    {
        printf(" devices\n");
        for (const char* name :
             {"Mesa llvmpipe (LLVM 23.1.7, 256 bits) 4.6", "llvmpipe (LLVM 15.0.7, 128 bits)",
              "Mesa softpipe 3.3", "Google SwiftShader 4.1.0.7", "Microsoft Basic Render Driver",
              "Microsoft Corporation GDI Generic 1.1.0", "VMware, Inc. SVGA3D; build: RELEASE;",
              "VMware SVGA 3D", "VirtualBox Graphics Adapter (WDDM)"}) {
            check(!CanvasChoice::notAGpu({true, QLatin1String(name), false}).isEmpty(),
                  QStringLiteral("no GPU: %1").arg(QLatin1String(name)));
        }
        check(!CanvasChoice::notAGpu({true, QStringLiteral("Anything"), true}).isEmpty(),
              "no GPU: what says so itself");
        for (const char* name :
             {"ARM Mali-400 MP OpenGL ES 2.0", "Mesa Mali-T860 (Panfrost) 3.1 Mesa 26.0",
              "Intel Mesa Intel(R) UHD Graphics 600 (GLK 2) 4.6", "Qualcomm(R) Adreno(TM) 630 GPU",
              "NVIDIA GeForce RTX 4070/PCIe/SSE2 4.6.0", "AMD Radeon 780M Graphics (radeonsi)",
              "Red Hat virgl (AMD Radeon) 4.3", "Google (NVIDIA) Android Emulator OpenGL ES Translator",
              ""}) {
            const QString why = CanvasChoice::notAGpu({true, QLatin1String(name), false});
            check(why.isEmpty(), QStringLiteral("a GPU: %1 %2").arg(QLatin1String(name), why));
        }
    }

    // ----- Starts -----

    struct Run {
        bool crashed = false;
        QString canvas;   ///< At the end
        bool marked = false, markedAtEnd = true, notice = false;
    };

    static Run start(const QString& folder, const char* child, const char* fault = nullptr)
    {
        QProcess process;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.remove(QStringLiteral("SPEEDYNOTE_RENDERER"));
        env.insert(QLatin1String(kChild), QLatin1String(child));
        env.insert(QLatin1String(kFolder), folder);
        if (fault) {
            env.insert(QStringLiteral("SPEEDYNOTE_GPU_FAULT"), QLatin1String(fault));
        }
        process.setProcessEnvironment(env);
        process.setProcessChannelMode(QProcess::MergedChannels);
        process.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--test-canvas-choice")});
        process.waitForFinished(60'000);
        const QString out = QString::fromUtf8(process.readAll());
        Run run;
        run.crashed = process.exitStatus() == QProcess::CrashExit || process.exitCode() != 0;
        for (const QString& line : out.split(QLatin1Char('\n'))) {
            const QString value = line.section(QLatin1Char('='), 1).trimmed();
            if (line.startsWith(QLatin1String("canvas="))) {
                run.canvas = value;
            } else if (line.startsWith(QLatin1String("marked="))) {
                run.marked = value == QLatin1String("1");
            } else if (line.startsWith(QLatin1String("marked at the end="))) {
                run.markedAtEnd = value == QLatin1String("1");
            } else if (line.startsWith(QLatin1String("notice="))) {
                run.notice = value == QLatin1String("1");
            }
        }
        printf("       %-8s %s%s\n", child, qPrintable(run.canvas.left(60)),
               run.crashed ? "crashed" : "");
        return run;
    }

    static void testStarts()
    {
        printf(" starts\n");
#ifndef Q_OS_LINUX
        const bool separate = !qEnvironmentVariableIsEmpty("SPEEDYNOTE_ISOLATED");
#else
        const bool separate = true;  // the folder is enough
#endif
        const QString platform = QGuiApplication::platformName();
        if (!CanvasChoice::gpuBuilt() || !separate || platform == QLatin1String("offscreen")
            || platform == QLatin1String("minimal")) {
            printf("       skipped: needs the GPU canvas, a display and settings of its own\n");
            return;
        }
        QTemporaryDir folder;
        const auto isGpu = [](const Run& r) {
            return !r.crashed && r.canvas.startsWith(QLatin1String("GPU"));
        };
        const auto isCpu = [](const Run& r) {
            return !r.crashed && r.canvas.startsWith(QLatin1String("CPU"));
        };

        Run run = start(folder.path(), "auto");
        if (!CanvasChoice::gpuByDefault()) {
            check(isCpu(run) && !run.marked, "automatic is the CPU here");
        } else {  // see the line above for which it was
            check(isGpu(run) ? run.marked
                             : isCpu(run) && !run.marked && run.canvas.contains(QLatin1String("GPU")),
                  "automatic is the GPU, or the CPU where there is no real one");
        }
        run = start(folder.path(), "gpu");
        check(isGpu(run) && run.marked, "with the setting on GPU it starts there, marked");
        check(!run.markedAtEnd && !run.notice, "and the mark is gone after 60 frames");
        run = start(folder.path(), "few");
        check(isGpu(run) && run.marked, "a short start is still marked when it ends");
        run = start(folder.path(), "quiet");
        check(isGpu(run) && !run.markedAtEnd && !run.notice,
              "which was no crash; a page at rest loses the mark in time");

        run = start(folder.path(), "few", "create");
        check(isCpu(run) && run.canvas.size() > 5, "without a graphics API it goes on with the CPU");
        run = start(folder.path(), "few");
        check(isGpu(run) && !run.notice, "and tries the GPU again next time");

        run = start(folder.path(), "few", "first-frame");
        check(run.crashed, "a crash in the first frame");
        run = start(folder.path(), "few");
        check(isCpu(run) && run.canvas.contains(QLatin1String("crashed")) && !run.marked,
              "the next start is on the CPU, and says why");
        check(run.notice, "and tells the user");
        run = start(folder.path(), "few");
        check(isCpu(run) && !run.notice, "so is the one after, without telling again");
        run = start(folder.path(), "again");
        check(isGpu(run), "until the user asks for the GPU again");

        // How often it paints
        using Rate = CanvasChoice::Rate;
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, folder.path());
        bool kept = CanvasChoice::rateSetting() == Rate::Auto;
        for (Rate rate : {Rate::Once, Rate::Twice, Rate::Auto}) {
            CanvasChoice::setRateSetting(rate);
            kept = kept && CanvasChoice::rateSetting() == rate;
        }
        check(kept, "the drawing rate is automatic unless the user chooses one");
    }

    /// One start: a window with a canvas, as the app makes it.
    static bool runChild()
    {
#ifdef SPEEDYNOTE_QUICK
        const QByteArray child = qgetenv(kChild);
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope,
                           qEnvironmentVariable(kFolder));
        CanvasChoice::ignoreSettings(false);
        if (child == "gpu") {
            CanvasChoice::setSetting(CanvasChoice::Setting::Gpu);
        } else if (child == "auto") {
            CanvasChoice::setSetting(CanvasChoice::Setting::Auto);
        } else if (child == "again") {
            CanvasChoice::tryGpuAgain();
        }
        QuickWindow window;
        const std::unique_ptr<Document> doc = Document::createNew(QStringLiteral("CanvasChoice"));
        auto* canvas = new CanvasItem;
        canvas->setParent(window.content());
        window.setItem(canvas);
        DocumentViewport& view = canvas->viewport();
        view.setDocument(doc.get());
        window.frame()->resize(500, 400);
        window.show();

        const auto frames = [&](int count, int ms) {
            QElapsedTimer time;
            time.start();
            while (time.elapsed() < ms && count-- > 0) {
                view.update();
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(5);
            }
        };
        const auto wait = [](int ms) {
            QElapsedTimer time;
            time.start();
            while (time.elapsed() < ms) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(5);
            }
        };
        const bool notice = CanvasChoice::takeCrashNotice();
        frames(10, 1000);
        printf("marked=%d\n", GpuStartGuard::instance().isMarked());
        if (child == "gpu") {
            frames(400, 4000);  // in less time than would do without any
        } else if (child == "quiet") {
            wait(GpuStartGuard::kGoodMs + 500);
        }
        printf("marked at the end=%d\nnotice=%d\ncanvas=%s\n",
               GpuStartGuard::instance().isMarked(), notice, qPrintable(view.canvasRendererName()));
        fflush(stdout);
        // As when the user closes the last window
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
        QCoreApplication::exec();
#endif
        return true;
    }
};
