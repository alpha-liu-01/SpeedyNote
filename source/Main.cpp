// ============================================================================
// SpeedyNote - Main Entry Point
// ============================================================================

#include <functional>
#include <QApplication>
#include <QElapsedTimer>
#include <QThread>
#include <QTimer>
#include <QTranslator>
#include <QLocale>
#include <QFileInfo>
#include <QMessageBox>
#include <QSettings>
#include <QStandardPaths>
#include <optional>
#include <QLibraryInfo>
#include <algorithm>

#include "core/DeviceStore.h"
#include "app/Back.h"
#include "app/Settings.h"
#include <QDir>
#include "core/StorageCare.h"
#include "core/DocumentManager.h"
#include "MainWindow.h"
#include "pdf/PdfTileCache.h"
#include "ui/launcher/Launcher.h"
#ifdef SPEEDYNOTE_QUICK
#include "library/NotebookMover.h"
#include "quick/ui/AppWindow.h"
#endif
#include "platform/PlatformServices.h"
#include "theme/ThemeManager.h"
#include "platform/SystemNotification.h"
#include "core/DocumentViewport.h"
#include "viewport/CanvasChoice.h"
// CLI support (Desktop only). Excluded on HarmonyOS as well: Qt builds the app
// as a shared module loaded by an ArkTS host there, so there is no argv-taking
// executable for a command line to attach to.
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(Q_OS_HARMONY)
#include <QGuiApplication>
#include "cli/CliParser.h"
#endif

// Platform-specific includes
#ifdef Q_OS_WIN
#include <windows.h>
#include <shlobj.h>
#endif

#ifdef Q_OS_MACOS
#include "macos/MacMenuBar.h"
#endif

#include "harmony/HarmonyWindowSwitch.h"

// Test includes (desktop debug builds only)
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && defined(SPEEDYNOTE_DEBUG)
// windows.h defines these as (empty) macros; the tests use them as names.
#undef near
#undef far
#include "core/PageTests.h"
#include "core/BundleSaveTests.h"
#include "core/FutureNotebookTests.h"
#include "core/NotebookFormatTests.h"
#include "core/DocumentTests.h"
#include "core/NotebookLibraryTests.h"
#include "core/SandboxPdfOwnershipTests.h"
#include "core/DocumentViewportTests.h"
#include "ui/ToolbarButtonTests.h"
#include "objects/LinkObjectTests.h"
#include "objects/ObjectPictureTests.h"
#include "objects/TextBoxObjectTests.h"
#include "text/StyledTextTests.h"
#include "pdf/MuPdfExporterTests.h"
#include "strokes/StrokeOutlineTests.h"
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include "input/InputRecordingTests.h"
#include "core/RandomEditsTests.h"
#include "library/NotesFolderTests.h"
#include "sync/MergeTests.h"
#include "sync/SyncTests.h"
#include "sync/ServerSyncTests.h"
#include "sync/MergeRandomTests.h"
#endif
#include "pdf/PdfTileTests.h"
#include "pdf/PdfSearchEngineTests.h"
#include "core/ViewportGoldenTests.h"
#ifdef SPEEDYNOTE_GPU_CANVAS
#include "viewport/gpu/GpuGoldenTests.h"
#include "viewport/gpu/GpuHostTests.h"
#endif
#ifdef SPEEDYNOTE_QUICK
#include "quick/QuickHostTests.h"
#include "quick/ui/AppShellTests.h"
#include "quick/ui/PaneTests.h"
#include "quick/ui/AppWindowTests.h"
#include "quick/ui/LauncherTests.h"
#include "quick/ui/NotebookPageTests.h"
#endif
#include "viewport/ViewportCameraTests.h"
#include "viewport/InputRouterTests.h"
#include "viewport/CanvasSceneTests.h"
#include "viewport/CanvasWidgetsTests.h"
#include "viewport/CanvasChoiceTests.h"
#include "viewport/PageLayoutTests.h"
#include "viewport/PenToolsTests.h"
#include "viewport/EdgelessBorderTests.h"
#include "core/NotebookIndexTests.h"
#include "core/DocumentSessionTests.h"
#include "core/AutoSaveTests.h"
#include "core/NotebookHistoryTests.h"
#include "core/AnnotationTests.h"
#include "viewport/ToolControllerTests.h"
#include "app/SettingsTests.h"
#include "theme/ThemeTests.h"
#include "app/ActionsTests.h"
#include "app/WindowTests.h"
#include "viewport/ObjectLocatorTests.h"
#include "ui/actionbars/ActionBarContainerTests.h"
#include "ui/ToolbarButtonTestWidget.h"
#include "ocr/OcrRasterTests.h"
#include "ocr/OcrGoldenTests.h"
#ifdef SPEEDYNOTE_HAS_VISION_OCR
#include "ocr/OcrVisionTests.h"
#endif
#ifdef SPEEDYNOTE_HAS_PADDLE_OCR
#include "ocr/OcrPaddleTests.h"
#endif
#endif

#ifdef SPEEDYNOTE_BENCH
#include "bench/ViewportBenchmark.h"
#endif
#ifdef SPEEDYNOTE_INPUT_RECORDER
#include "input/InputRecorder.h"
#endif

// ============================================================================
// Platform Helpers
// ============================================================================

#ifdef Q_OS_WIN
static void enableDebugConsole()
{
#ifdef SPEEDYNOTE_DEBUG
    // Only attach a console when stdout has nowhere to go. Reopening the
    // standard streams on CONOUT$ points them at the console device, which
    // would discard any pipe or file redirection the caller set up, making
    // test-suite output impossible to capture.
    const HANDLE existingStdOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (existingStdOut == nullptr || existingStdOut == INVALID_HANDLE_VALUE) {
        AllocConsole();
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
    }
#else
    FreeConsole();
#endif
}

#endif // Q_OS_WIN

#if (defined(Q_OS_WIN) || defined(Q_OS_MACOS)) \
    && (defined(SPEEDYNOTE_BENCH) || defined(SPEEDYNOTE_DEBUG) || defined(SPEEDYNOTE_INPUT_RECORDER))
#define SPEEDYNOTE_CAN_ISOLATE
/// Keeps a benchmark or test build away from an installed SpeedyNote's settings
/// when SPEEDYNOTE_ISOLATED=1, or any other word: each has settings of its own.
/// Linux has XDG_CONFIG_HOME for this. The registry is the user's, and so are the
/// settings macOS keeps, whatever $HOME says.
static void isolateSettings()
{
    const QString word = qEnvironmentVariable("SPEEDYNOTE_ISOLATED");
    if (word.isEmpty() || word == QLatin1String("0")) {
        return;
    }
    const QString name = QStringLiteral("SpeedyNote-bench")
        + (word == QLatin1String("1") ? QString() : QLatin1Char('-') + word);
#ifdef Q_OS_WIN
    QStandardPaths::setTestModeEnabled(true);
    const std::wstring path = (QStringLiteral("Software\\") + name).toStdWString();
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr,
                        &key, nullptr) != ERROR_SUCCESS
        || RegOverridePredefKey(HKEY_CURRENT_USER, key) != ERROR_SUCCESS) {
        fprintf(stderr, "Could not isolate the settings\n");
        exit(1);
    }
    RegCloseKey(key);
#else
    Settings::useFile(QDir::homePath() + QStringLiteral("/Library/Preferences/%1.ini").arg(name));
#endif
}
#endif

// ============================================================================
// Translation Loading
// ============================================================================

static void loadTranslations(QApplication& app, QTranslator& translator)
{
    const bool useSystemLanguage = Settings::get(Option::useSystemLanguage);

    // Preserve the full BCP-47 / region-tagged code when in system mode so the
    // QTranslator::load(QLocale, ...) overload below can probe regional Qt
    // catalogs (e.g. qtbase_zh_CN.qm exists; qtbase_zh.qm does not).
    QString fullLocale;
    QString langCode;
    if (useSystemLanguage) {
        fullLocale = QLocale::system().name();
        langCode   = fullLocale.section('_', 0, 0);
    } else {
        langCode   = Settings::get(Option::language);
        fullLocale = langCode;
    }
    QLocale uiLocale(fullLocale);

    // Common search paths for Qt's own catalog. Order matters:
    //   1. Deployed/install layouts (so a packaged build never accidentally
    //      picks up a translation from the build machine's Qt prefix).
    //   2. ":/qt-translations" - embedded fallback populated on mobile by
    //      CMakeLists.txt's qt_translations.qrc generation. Universal, so
    //      desktop also benefits if the on-disk paths are unreadable for
    //      any reason.
    //   3. QLibraryInfo::TranslationsPath - dev convenience for running
    //      out of the build tree against a system Qt.
    QStringList qtSearchPaths;
    qtSearchPaths
        << QCoreApplication::applicationDirPath() + "/translations"
        << QCoreApplication::applicationDirPath()
        << "/usr/share/speedynote/translations"
        << "/usr/local/share/speedynote/translations"
        << QStringLiteral(":/qt-translations");
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    qtSearchPaths << QLibraryInfo::path(QLibraryInfo::TranslationsPath);
#else
    qtSearchPaths << QLibraryInfo::location(QLibraryInfo::TranslationsPath);
#endif

    // Load Qt's base translations (Save / Discard / Cancel / Open / Yes / No
    // and other QMessageBox / QFileDialog standard strings).
    // QTranslator::load(QLocale, ...) probes the full regional fallback chain
    // (e.g. qtbase_zh_CN -> qtbase_zh -> qtbase), so we don't need a manual
    // langCode -> region map. We try `qtbase` first (the Qt 6 catalog that
    // actually carries the widget strings) and fall back to `qt` for
    // dev/Qt 5 setups and for the legacy aggregated catalog that
    // windeployqt6 still ships.
    //
    // qtBaseTranslator is static so it survives the function return; the
    // QApplication translator stack holds a non-owning pointer. Each load()
    // discards the previous catalog, so repeated calls (e.g. after a
    // hypothetical hot language switch) stay leak-free.
    static QTranslator qtBaseTranslator;
    bool qtLoaded = false;
    for (const QString& path : qtSearchPaths) {
        if (path.isEmpty()) continue;
        if (qtBaseTranslator.load(uiLocale, "qtbase", "_", path) ||
            qtBaseTranslator.load(uiLocale, "qt",     "_", path)) {
            app.installTranslator(&qtBaseTranslator);
            qtLoaded = true;
            break;
        }
    }
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[i18n] Qt base translator loaded:" << qtLoaded
             << "| locale =" << uiLocale.name() << "| langCode =" << langCode;
#else
    Q_UNUSED(qtLoaded);
#endif

    // Load SpeedyNote's translations. Same QLocale-aware overload so a user
    // whose system locale is e.g. de_AT still picks up app_de.qm.
    // ":/resources/translations" is the universal embedded fallback baked
    // into the binary via resources.qrc - works on every platform.
    QStringList translationPaths = {
        QCoreApplication::applicationDirPath(),
        QCoreApplication::applicationDirPath() + "/translations",
        "/usr/share/speedynote/translations",
        "/usr/local/share/speedynote/translations",
        QStandardPaths::locate(QStandardPaths::GenericDataLocation,
                               "speedynote/translations", QStandardPaths::LocateDirectory),
        QStringLiteral(":/resources/translations")
    };

    // Below the other language: it knows "1 page" from "2 pages", for texts that
    // are not translated yet as well.
    static QTranslator english;
    if (english.load(QStringLiteral(":/resources/translations/app_en.qm"))) {
        app.installTranslator(&english);
    }
    bool appLoaded = false;
    for (const QString& path : translationPaths) {
        if (path.isEmpty()) continue;
        if (translator.load(uiLocale, "app", "_", path)) {
            app.installTranslator(&translator);
            appLoaded = true;
            break;
        }
    }
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[i18n] App translator loaded:" << appLoaded
             << "| locale =" << uiLocale.name() << "| langCode =" << langCode;
#else
    Q_UNUSED(appLoaded);
#endif
}

// ============================================================================
// Launcher Setup
// ============================================================================

static void connectLauncherSignals(Launcher* launcher)
{
    // Helper to get or create MainWindow
    auto getMainWindow = [](Launcher* l) -> std::pair<MainWindow*, bool> {
        MainWindow* w = MainWindow::findExistingMainWindow();
        bool existing = (w != nullptr);
        if (!w) {
            w = new MainWindow();
            w->setAttribute(Qt::WA_DeleteOnClose);
        }
        w->preserveWindowState(l, existing);
        w->bringToFront();
        return {w, existing};
    };

    QObject::connect(launcher, &Launcher::notebookSelected, [=](const QString& bundlePath) {
        auto [w, _] = getMainWindow(launcher);
        if (!w->switchToDocument(bundlePath)) {
            w->openFileInNewTab(bundlePath);
        }
        launcher->hideWithAnimation();
    });

    QObject::connect(launcher, &Launcher::createNewEdgeless, [=]() {
        auto [w, _] = getMainWindow(launcher);
        w->addNewEdgelessTab();
        launcher->hideWithAnimation();
    });

    QObject::connect(launcher, &Launcher::createNewPaged, [=]() {
        auto [w, _] = getMainWindow(launcher);
        w->addNewTab();
        launcher->hideWithAnimation();
    });

    QObject::connect(launcher, &Launcher::openPdfRequested, [=]() {
        auto [w, _] = getMainWindow(launcher);
        w->showOpenPdfDialog();
        launcher->hideWithAnimation();
    });

    QObject::connect(launcher, &Launcher::openNotebookRequested, [=]() {
        auto [w, _] = getMainWindow(launcher);
        w->loadFolderDocument();
        launcher->hideWithAnimation();
    });
    
    // Handle Escape/return to MainWindow request
    // Only return if MainWindow exists and has open tabs
    QObject::connect(launcher, &Launcher::returnToMainWindowRequested, [=]() {
        MainWindow* w = MainWindow::findExistingMainWindow();
        if (w && w->tabCount() > 0) {
            // MainWindow exists with open tabs - toggle back to it
            w->preserveWindowState(launcher, true);
            w->bringToFront();
            launcher->hideWithAnimation();
        }
        // Otherwise, do nothing (stay on Launcher)
    });
}

// Pre-create the Launcher used for the entire app lifetime. On macOS,
// also show() it immediately and run one event-loop tick so NSApp
// transitions to .regular activation before the heavyweight MainWindow
// is shown on top. Without this priming, on macOS 26 NSApp stays in a
// half-active state where QMenu popups (Add / Overflow), the fullscreen
// toggle, and the back-to-Launcher button all misbehave until the user
// manually activates the app via the dock icon.
//
// On Windows / Linux / iOS / Android this is a no-op (Launcher created
// but not shown), preserving today's behavior on those platforms.
static Launcher* createLauncherForColdStart()
{
    auto* launcher = new Launcher();
    launcher->setAttribute(Qt::WA_DeleteOnClose);
    connectLauncherSignals(launcher);
#if defined(Q_OS_MACOS) || defined(Q_OS_HARMONY)
    launcher->show();
    // Exclude user-input events: at this point in main() the only events we
    // want to process are the ones that realize the native window (and on
    // macOS activate NSApp). We don't want the launcher to spuriously react
    // to a stray mouse or key event delivered during the priming tick.
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
#endif

#ifdef Q_OS_HARMONY
    // One tick is not always enough, and every rect used for the rest of the cold
    // start is measured against this window. The platform sizes it asynchronously,
    // and until it does, geometry() reads as QWidget's default 640x480 -- a rect
    // nothing treats as suspect, so the session prompt centred on it lands in the
    // top-left quadrant and a MainWindow given it comes up small. It depends purely
    // on whether the resize arrived in time, which is why it showed up as an
    // intermittent misplacement on roughly the first launch after a cold start.
    //
    // Filling the display's width is what says the platform has had its say. The
    // wait is bounded because a window manager that gives the Launcher less than the
    // full width -- PC mode does -- would never satisfy that, and a mispositioned
    // dialog is a far better outcome than a startup that hangs.
    if (const QScreen* screen = launcher->screen()) {
        QElapsedTimer settling;
        settling.start();
        while (launcher->width() < screen->geometry().width() && settling.elapsed() < 500) {
            QApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 50);
        }
    }
#endif

    return launcher;
}

// Show MainWindow at cold start. On macOS this routes through the
// already-visible Launcher using the exact sequence that the proven-
// working Launcher::notebookSelected click uses (preserveWindowState +
// bringToFront + launcher->hide()). On other platforms it just calls
// show().
static void showMainWindowAtColdStart(MainWindow* w, Launcher* launcher)
{
#ifdef Q_OS_MACOS
    w->preserveWindowState(launcher, /*existing*/false);
    w->bringToFront();
    launcher->hide();
#elif defined(Q_OS_HARMONY)
    // The launcher is already visible here (see createLauncherForColdStart) and
    // stays that way: hide() would minimise its ability instance, and the paired
    // restore() is broken, so the user's first toggle back to the Launcher would
    // find nothing to restore. Raising the MainWindow over it is the whole
    // dismissal. See HarmonyWindowSwitch.
    HarmonyWindowSwitch::switchTo(/*incoming*/w, /*outgoing*/launcher);
#else
    (void)launcher;
    w->show();
#endif
}

// Make Launcher visible at cold start for branches that want to land on
// the Launcher. On macOS and HarmonyOS the Launcher is already visible from
// createLauncherForColdStart(), so this is a no-op there.
static void showLauncherAtColdStart(Launcher* launcher)
{
#if !defined(Q_OS_MACOS) && !defined(Q_OS_HARMONY)
    launcher->show();
#else
    (void)launcher;
#endif
}

// ============================================================================
// Test Runners (Desktop Debug Builds Only)
// ============================================================================

#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && defined(SPEEDYNOTE_DEBUG)
static int runTests(const QString& testType)
{
    // Windows console setup already happened in enableDebugConsole().

    bool success = false;

    if (testType == "page") {
        success = PageTests::runAllTests();
    } else if (testType == "document") {
        success = DocumentTests::runAllTests();
    } else if (testType == "bundle-save") {
        success = BundleSaveTests::runAllTests();
    } else if (testType == "future-notebook") {
        success = FutureNotebookTests::runAllTests();
    } else if (testType == "notebook-format") {
        success = NotebookFormatTests::runAllTests();
    } else if (testType == "notebooklibrary") {
        success = NotebookLibraryTests::runAllTests();
    } else if (testType == "sandboxpdf") {
        success = SandboxPdfOwnershipTests::runAllTests();
    } else if (testType == "viewport-unit") {
        success = DocumentViewportTests::runUnitTests();
    } else if (testType == "linkobject") {
        success = LinkObjectTests::runAllTests();
    } else if (testType == "objectpicture") {
        success = ObjectPictureTests::runAllTests();
    } else if (testType == "textboxobject") {
        success = TextBoxObjectTests::runAllTests();
    } else if (testType == "styled-text") {
        success = StyledTextTests::runAllTests();
    } else if (testType == "stroke-outline") {
        success = StrokeOutlineTests::runAllTests();
    } else if (testType == "pdfexporter") {
        success = MuPdfExporterTests::runAllTests();
    } else if (testType == "viewport-golden") {
        success = ViewportGoldenTests::runAllTests();
    } else if (testType == "gpu-golden" || testType == "gpu-host") {
#ifdef SPEEDYNOTE_GPU_CANVAS
        success = testType == "gpu-golden" ? GpuGoldenTests::runAllTests()
                                           : GpuHostTests::runAllTests();
#else
        printf("This build has no GPU canvas (SPEEDYNOTE_GPU_CANVAS)\n");
#endif
    } else if (testType == "app-window" || testType == "app-shell" || testType == "app-launcher" || testType == "app-notebook" || testType == "app-panes") {
#ifdef SPEEDYNOTE_QUICK
        success = testType == "app-shell"      ? AppShellTests::runAllTests()
                  : testType == "app-panes"    ? PaneTests::runAllTests()
                  : testType == "app-launcher" ? LauncherTests::runAllTests()
                  : testType == "app-notebook" ? NotebookPageTests::runAllTests()
                                               : AppWindowTests::runAllTests();
#else
        printf("This build has no canvas for Qt Quick (SPEEDYNOTE_QUICK)\n");
#endif
    } else if (testType == "quick-host") {
#ifdef SPEEDYNOTE_QUICK
        success = QuickHostTests::runAllTests();
#else
        printf("This build has no canvas for Qt Quick (SPEEDYNOTE_QUICK)\n");
#endif
    } else if (testType == "viewport-camera") {
        success = ViewportCameraTests::runAllTests();
    } else if (testType == "input-router") {
        success = InputRouterTests::runAllTests();
    } else if (testType == "canvas-scene") {
        success = CanvasSceneTests::runAllTests();
    } else if (testType == "page-layouts") {
        success = PageLayoutTests::runAllTests();
    } else if (testType == "pen-tools") {
        success = PenToolsTests::runAllTests();
    } else if (testType == "canvas-choice") {
        success = CanvasChoiceTests::runAllTests();
    } else if (testType == "canvas-widgets") {
        success = CanvasWidgetsTests::runAllTests();
    } else if (testType == "autosave") {
        success = AutoSaveTests::runAllTests();
    } else if (testType == "notebook-history") {
        success = NotebookHistoryTests::runAllTests();
    } else if (testType == "annotations") {
        success = AnnotationTests::runAllTests();
    } else if (testType == "document-session") {
        success = DocumentSessionTests::runAllTests();
    } else if (testType == "notebook-index") {
        success = NotebookIndexTests::runAllTests();
    } else if (testType == "settings") {
        success = SettingsTests::runAllTests();
    } else if (testType == "theme") {
        success = ThemeTests::runAllTests();
    } else if (testType == "window") {
        success = WindowTests::runAllTests();
    } else if (testType == "actions") {
        success = ActionsTests::runAllTests();
    } else if (testType == "tool-state") {
        success = ToolStateTests::runAllTests();
    } else if (testType == "edgeless-borders") {
        success = EdgelessBorderTests::runAllTests();
    } else if (testType == "tool-controllers") {
        success = ToolControllerTests::runAllTests();
    } else if (testType == "object-locator") {
        success = ObjectLocatorTests::runAllTests();
    } else if (testType == "pdfsearch") {
        success = PdfSearchEngineTests::runAllTests();
    } else if (testType == "pdf-tiles") {
        success = PdfTileTests::runAllTests();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    } else if (testType == "input-recordings") {
        success = InputRecordingTests::runAllTests();
    } else if (testType == "random-edits") {
        success = RandomEditsTests::runAllTests();
    } else if (testType == "merge") {
        success = MergeTests::runAllTests();
    } else if (testType == "notes-folder") {
        success = NotesFolderTests::runAllTests();
    } else if (testType == "sync") {
        success = SyncTests::runAllTests();
    } else if (testType == "server-sync") {
        success = ServerSyncTests::runAllTests();
    } else if (testType == "merge-random") {
        success = MergeRandomTests::runAllTests();
#endif
    } else if (testType == "actionbars") {
        success = ActionBarContainerTests::runAllTests();
    } else if (testType == "ocr-raster") {
        success = OcrRasterTests::runAllTests();
    } else if (testType == "ocr-golden") {
        success = OcrGoldenTests::runAllTests();
#ifdef SPEEDYNOTE_HAS_VISION_OCR
    } else if (testType == "ocr-vision") {
        success = OcrVisionTests::runAllTests();
#endif
#ifdef SPEEDYNOTE_HAS_PADDLE_OCR
    } else if (testType == "ocr-paddle") {
        success = OcrPaddleTests::runAllTests();
#endif
    } else if (testType == "buttons") {
        ToolbarButtonTests tests;
        return QTest::qExec(&tests);
    }

    // What is to be deleted later isn't a leak, though there is no later here
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    return success ? 0 : 1;
}
#endif

#if defined(Q_OS_MACOS) || defined(Q_OS_IOS)
/// Files the system wants to be opened go here while the new UI runs.
static std::function<void(const QString& path, bool temporary)> s_openInNewUi;
#endif

// ============================================================================
// macOS: QFileOpenEvent handler (works on macOS, NOT on iOS)
// ============================================================================
#if defined(Q_OS_MACOS)
#include <QFileOpenEvent>
#include <QFileInfo>
#include <QDir>

class FileOpenEventFilter : public QObject
{
public:
    using QObject::QObject;

    void setLauncher(Launcher *l) { m_launcher = l; }
    void setMainWindow(MainWindow *w) { m_mainWindow = w; }

protected:
    bool eventFilter(QObject *obj, QEvent *event) override
    {
        if (event->type() != QEvent::FileOpen)
            return QObject::eventFilter(obj, event);

        auto *foe = static_cast<QFileOpenEvent *>(event);
        QString path = foe->file();
        if (path.isEmpty())
            return true;
        #ifdef SPEEDYNOTE_DEBUG
        fprintf(stderr, "[FileOpen] received: %s\n", qPrintable(path));
        #endif

        if (s_openInNewUi) {
            s_openInNewUi(path, false);
            return true;
        }

        QFileInfo fi(path);
        QString ext = fi.suffix().toLower();

        if (ext == "snbx") {
            if (m_launcher) {
                m_launcher->importFiles(QStringList{path});
            }
        } else if (ext == "pdf" || (fi.isDir() && path.endsWith(".snb"))) {
            MainWindow *w = m_mainWindow
                ? m_mainWindow
                : MainWindow::findExistingMainWindow();
            if (w) {
                w->openFileInNewTab(path);
            }
        }
        return true;
    }

private:
    Launcher *m_launcher = nullptr;
    MainWindow *m_mainWindow = nullptr;
};
#endif // Q_OS_MACOS

// ============================================================================
// iOS: Inbox directory watcher
// ============================================================================
// Qt's iOS plugin does NOT deliver QFileOpenEvent. Instead it tries
// QPlatformServices::openDocument() which is unimplemented. However iOS
// correctly copies incoming files to Documents/Inbox/. We watch that
// directory and process new arrivals.
#if defined(Q_OS_IOS)
#include <QFileSystemWatcher>
#include <QTimer>
#include <QFileInfo>
#include <QDir>
#include <QPointer>

class IOSInboxWatcher : public QObject
{
public:
    explicit IOSInboxWatcher(QObject *parent = nullptr)
        : QObject(parent)
    {
        m_inboxPath = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                      + QStringLiteral("/Inbox");
        QDir().mkpath(m_inboxPath);

        m_watcher.addPath(m_inboxPath);
        connect(&m_watcher, &QFileSystemWatcher::directoryChanged,
                this, &IOSInboxWatcher::onDirectoryChanged);

        // Process anything already sitting in Inbox at launch
        QTimer::singleShot(800, this, &IOSInboxWatcher::processInbox);
    }

    void setLauncher(Launcher *l) { m_launcher = l; }
    void setMainWindow(MainWindow *w) { m_mainWindow = w; }

private:
    void onDirectoryChanged(const QString &)
    {
        if (m_processing)
            return;
        QTimer::singleShot(400, this, &IOSInboxWatcher::processInbox);
    }

    QString copyPdfToPermanentStorage(const QString &inboxPath)
    {
        QString pdfsDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                          + QStringLiteral("/pdfs");
        QDir().mkpath(pdfsDir);

        QFileInfo fi(inboxPath);
        QString destPath = pdfsDir + "/" + fi.fileName();

        if (QFile::exists(destPath)) {
            QString baseName = fi.completeBaseName();
            QString ext = fi.suffix();
            int counter = 1;
            do {
                destPath = pdfsDir + "/" + baseName
                           + QString("_%1.").arg(counter++) + ext;
            } while (QFile::exists(destPath));
        }

        if (QFile::copy(inboxPath, destPath))
            return destPath;
        return QString();
    }

    MainWindow* getOrCreateMainWindow()
    {
        MainWindow *w = m_mainWindow
            ? m_mainWindow.data()
            : MainWindow::findExistingMainWindow();
        if (w)
            return w;

        w = new MainWindow();
        w->setAttribute(Qt::WA_DeleteOnClose);
        if (m_launcher) {
            w->preserveWindowState(m_launcher, false);
            m_launcher->hideWithAnimation();
        }
        w->show();
        m_mainWindow = w;
        return w;
    }

    void processInbox()
    {
        if (m_processing)
            return;
        m_processing = true;

        QDir inbox(m_inboxPath);
        const QFileInfoList entries = inbox.entryInfoList(
            QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);

        QStringList snbxFiles;
        m_given.removeIf([](const QString& path) { return !QFileInfo::exists(path); });

        for (const QFileInfo &fi : entries) {
            QString ext = fi.suffix().toLower();
            QString path = fi.absoluteFilePath();

            if (s_openInNewUi && ext == "snbx") {
                if (m_given.contains(path)) {
                    continue;  // still being unpacked
                }
                m_given.insert(path);
                s_openInNewUi(path, true);
            } else if (s_openInNewUi && fi.isDir() && ext == "snb") {
                s_openInNewUi(path, false);
            } else if (ext == "snbx") {
                snbxFiles.append(path);
            } else if (ext == "pdf") {
                QString permanentPath = copyPdfToPermanentStorage(path);
                if (!permanentPath.isEmpty() && s_openInNewUi) {
                    s_openInNewUi(permanentPath, false);
                } else if (!permanentPath.isEmpty()) {
                    MainWindow *w = getOrCreateMainWindow();
                    if (w)
                        w->openFileInNewTab(permanentPath);
                }
                QFile::remove(path);
            } else if (fi.isDir() && path.endsWith(QStringLiteral(".snb"))) {
                MainWindow *w = getOrCreateMainWindow();
                if (w)
                    w->openFileInNewTab(path);
            }
        }

        // performBatchImport handles Inbox cleanup internally, no need to
        // remove snbx files here (it would be a harmless double-delete).
        if (!snbxFiles.isEmpty() && m_launcher) {
            m_launcher->importFiles(snbxFiles);
        }

        // Re-add the path in case QFileSystemWatcher dropped it
        if (!m_watcher.directories().contains(m_inboxPath)) {
            m_watcher.addPath(m_inboxPath);
        }

        m_processing = false;
    }

    QFileSystemWatcher m_watcher;
    QString m_inboxPath;
    QSet<QString> m_given;  ///< To the new UI, which deletes them when it is done
    QPointer<Launcher> m_launcher;
    QPointer<MainWindow> m_mainWindow;
    bool m_processing = false;
};
#endif // Q_OS_IOS

// ============================================================================
// The new UI (alpha3), behind a switch
// ============================================================================
#ifdef SPEEDYNOTE_QUICK
/// @return what the app ends with, or nothing if the new UI can't be shown here.
static std::optional<int> runNewUi(QApplication& app, const QString& file)
{
    AppWindow::registerTypes();
    NotebookMover::recover();  // before anything looks at notebooks
    DocumentManager::recoverLeftovers();
    DocumentManager::findUnnamed();
    int exitCode = 0;
    {
        AppWindow window;
        if (!window.start()) {
            return std::nullopt;
        }
        Back::setHandler([&window] { return window.back(); });
        MainWindow::listenToOthers(&window, [&window](const QString& path) {
            window.raise();
            if (!path.isEmpty()) {
                window.openFile(path);
            }
        });
        window.restoreTabs();
        if (!file.isEmpty()) {
            window.openFile(QFileInfo(file).absoluteFilePath());
        }
        PlatformServices::instance().takeFiles();
#if defined(Q_OS_MACOS) || defined(Q_OS_IOS)
        s_openInNewUi = [&window](const QString& path, bool temporary) {
            window.raise();
            window.openFile(path, temporary);
        };
#endif
        StorageCare::start();
        exitCode = app.exec();
#if defined(Q_OS_MACOS) || defined(Q_OS_IOS)
        s_openInNewUi = nullptr;
#endif
        Back::setHandler(nullptr);
    }
    delete PdfTileCache::existingInstance();
    return exitCode;
}
#endif

// ============================================================================
// Main Entry Point
// ============================================================================

int main(int argc, char* argv[])
{
    // ========== CLI Mode Detection (Desktop Only) ==========
    // Check for CLI commands before creating QApplication to avoid full GUI overhead.
    // CLI mode uses QGuiApplication (not QCoreApplication) because:
    // - PDF export needs to render ImageObjects which use QPixmap
    // - QPixmap requires a GUI application context (platform plugin)
    // - QGuiApplication is lightweight and doesn't create any windows
    //
    // IMPORTANT: This must happen BEFORE enableDebugConsole() on Windows.
    // In release builds, enableDebugConsole() calls FreeConsole() to hide the
    // console window in GUI mode, but that would also disconnect stdout/stderr
    // for CLI mode, causing all terminal output to be silently lost.
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(Q_OS_HARMONY)
    if (Cli::isCliMode(argc, argv)) {
#ifdef SPEEDYNOTE_CAN_ISOLATE
        isolateSettings();
#endif
        if (Cli::parseCommand(argc, argv) == Cli::Command::Sync) {
            // Draws nothing, and runs from scripts where there may be no screen
            QCoreApplication app(argc, argv);
            app.setOrganizationName("SpeedyNote");
            app.setApplicationName("App");
            return Cli::run(app, argc, argv);
        }
        QGuiApplication app(argc, argv);
        app.setOrganizationName("SpeedyNote");
        app.setApplicationName("App");
        return Cli::run(app, argc, argv);
    }
#endif

#ifdef Q_OS_WIN
    enableDebugConsole();
#endif
#ifdef SPEEDYNOTE_CAN_ISOLATE
    isolateSettings();
#endif

    // ========== GUI Mode ==========
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    QApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
#endif
#endif

    QApplication app(argc, argv);
    app.setOrganizationName("SpeedyNote");
    app.setApplicationName("App");

    PlatformServices::instance().start(app);
    ThemeManager::instance().start();
    QObject::connect(&PlatformServices::instance(), &PlatformServices::backPressed, &app, [] { Back::go(); });

    QTranslator translator;
    loadTranslations(app, translator);

    // ========== Those who listen to settings by themselves ==========
    DocumentViewport::followSettings();
    Settings::instance().onChange(Option::canvasRenderer, qApp, [] { CanvasChoice::tryGpuAgain(); });

    // ========== Initialize System Notifications ==========
    // Step 3.11: Initialize notification system for export/import completion
    // On Android: Creates notification channel (required for Android 8.0+)
    // On Linux: Initializes DBus connection for desktop notifications
    SystemNotification::initialize();
    
    // Request notification permission on Android 13+
    // This shows the permission dialog if not already granted
    if (!SystemNotification::hasPermission()) {
        SystemNotification::requestPermission();
    }

#ifdef SPEEDYNOTE_INPUT_RECORDER
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return InputRecorder::run(QString());  // nobody can pass arguments there
#else
    const QStringList arguments = QCoreApplication::arguments();
    if (const auto at = arguments.indexOf(QStringLiteral("--record-input")); at >= 0) {
        return InputRecorder::run(arguments.value(at + 1));
    }
#endif
#endif

    // ========== Parse Command Line Arguments ==========
    QString inputFile;
    bool createNewPackage = false;
#ifdef SPEEDYNOTE_QUICK
    bool newUi = Settings::get(Option::newUi);
#endif
#ifdef SPEEDYNOTE_BENCH
    QString benchPdf;
    QString benchOut;
    QString benchLabel = QStringLiteral("bench");
    int benchSoakSeconds = 0;
    bool benchScaling = false;
    bool benchAutoSave = false;
    QString benchPan;
    bool benchLive = false;
    bool benchInk = false;
#endif

#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && defined(SPEEDYNOTE_DEBUG)
    QString testToRun;
    bool runButtonVisualTest = false;
    bool runViewportTests = false;
#endif

    for (int i = 1; i < argc; ++i) {
        QString arg = QString::fromLocal8Bit(argv[i]);

        if (arg == "--create-new" && i + 1 < argc) {
            createNewPackage = true;
            inputFile = QString::fromLocal8Bit(argv[++i]);
        }
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && defined(SPEEDYNOTE_DEBUG)
        else if (arg == "--test-page") {
            testToRun = "page";
        } else if (arg == "--test-document") {
            testToRun = "document";
        } else if (arg == "--test-bundle-save") {
            testToRun = "bundle-save";
        } else if (arg == "--test-bundle-save-victim" && i + 2 < argc) {
            const QCoreApplication victim(argc, argv);
            return BundleSaveTests::runVictim(QString::fromLocal8Bit(argv[i + 1]),
                                              QString::fromLatin1(argv[i + 2]));
        } else if (arg == "--test-autosave-victim" && i + 1 < argc) {
            const QCoreApplication victim(argc, argv);
            return AutoSaveTests::runVictim(QString::fromLocal8Bit(argv[i + 1]));
        } else if (arg == "--test-future-notebook") {
            testToRun = "future-notebook";
        } else if (arg == "--test-notebook-format") {
            testToRun = "notebook-format";
        } else if (arg == "--test-notebooklibrary") {
            testToRun = "notebooklibrary";
        } else if (arg == "--test-sandboxpdf") {
            testToRun = "sandboxpdf";
        } else if (arg == "--test-viewport-unit") {
            testToRun = "viewport-unit";
        } else if (arg == "--test-viewport") {
            runViewportTests = true;
        } else if (arg == "--test-buttons") {
            testToRun = "buttons";
        } else if (arg == "--test-buttons-visual") {
            runButtonVisualTest = true;
        } else if (arg == "--test-linkobject") {
            testToRun = "linkobject";
        } else if (arg == "--test-objectpicture") {
            testToRun = "objectpicture";
        } else if (arg == "--test-textboxobject") {
            testToRun = "textboxobject";
        } else if (arg == "--test-styled-text") {
            testToRun = "styled-text";
        } else if (arg == "--test-stroke-outline") {
            testToRun = "stroke-outline";
        } else if (arg == "--test-pdfexporter") {
            testToRun = "pdfexporter";
        } else if (arg == "--test-viewport-golden") {
            testToRun = "viewport-golden";
        } else if (arg == "--test-gpu-golden") {
            testToRun = "gpu-golden";
        } else if (arg == "--test-gpu-host") {
            testToRun = "gpu-host";
        } else if (arg == "--test-app-panes") {
            testToRun = "app-panes";
        } else if (arg == "--test-app-shell") {
            testToRun = "app-shell";
        } else if (arg == "--test-app-launcher") {
            testToRun = "app-launcher";
        } else if (arg == "--test-app-notebook") {
            testToRun = "app-notebook";
        } else if (arg == "--test-app-window") {
            testToRun = "app-window";
        } else if (arg == "--test-quick-host") {
            testToRun = "quick-host";
        } else if (arg == "--test-viewport-camera") {
            testToRun = "viewport-camera";
        } else if (arg == "--test-input-router") {
            testToRun = "input-router";
        } else if (arg == "--test-canvas-scene") {
            testToRun = "canvas-scene";
        } else if (arg == "--test-page-layouts") {
            testToRun = "page-layouts";
        } else if (arg == "--test-pen-tools") {
            testToRun = "pen-tools";
        } else if (arg == "--test-canvas-choice") {
            testToRun = "canvas-choice";
        } else if (arg == "--test-canvas-widgets") {
            testToRun = "canvas-widgets";
        } else if (arg == "--test-notebook-history") {
            testToRun = "notebook-history";
        } else if (arg == "--test-annotations") {
            testToRun = "annotations";
        } else if (arg == "--test-autosave") {
            testToRun = "autosave";
        } else if (arg == "--test-document-session") {
            testToRun = "document-session";
        } else if (arg == "--test-notebook-index") {
            testToRun = "notebook-index";
        } else if (arg == "--test-edgeless-borders") {
            testToRun = "edgeless-borders";
        } else if (arg == "--test-theme") {
            testToRun = "theme";
        } else if (arg == "--test-settings") {
            testToRun = "settings";
        } else if (arg == "--test-window") {
            testToRun = "window";
        } else if (arg == "--test-actions") {
            testToRun = "actions";
        } else if (arg == "--test-tool-state") {
            testToRun = "tool-state";
        } else if (arg == "--test-tool-controllers") {
            testToRun = "tool-controllers";
        } else if (arg == "--test-object-locator") {
            testToRun = "object-locator";
        } else if (arg == "--test-pdfsearch") {
            testToRun = "pdfsearch";
        } else if (arg == "--test-pdf-tiles") {
            testToRun = "pdf-tiles";
        } else if (arg == "--pdf-corpus" && i + 1 < argc) {
            // Directory of real-world PDFs for --test-pdf-tiles (never committed).
            qputenv("SPEEDYNOTE_TEST_PDF_DIR", QByteArray(argv[++i]));
        } else if (arg == "--test-random-edits") {
            testToRun = QStringLiteral("random-edits");
        } else if (arg == "--test-notes-folder") {
            testToRun = QStringLiteral("notes-folder");
        } else if (arg == "--test-merge") {
            testToRun = QStringLiteral("merge");
        } else if (arg == "--test-sync") {
            testToRun = QStringLiteral("sync");
        } else if (arg == "--test-server-sync") {
            testToRun = QStringLiteral("server-sync");
        } else if (arg == "--test-merge-random") {
            testToRun = QStringLiteral("merge-random");
        } else if (arg == "--test-input-recordings") {
            testToRun = QStringLiteral("input-recordings");
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        } else if (arg == "--play-input" && i + 1 < argc) {
            const QString recordings = QString::fromLocal8Bit(argv[++i]);
            const bool accept = i + 1 < argc && qstrcmp(argv[i + 1], "--accept") == 0;
            return InputPlayer::run(recordings, accept);
#endif
        } else if (arg == "--test-actionbars") {
            testToRun = "actionbars";
        } else if (arg == "--test-ocr-raster") {
            testToRun = "ocr-raster";
        } else if (arg == "--test-ocr-golden") {
            testToRun = "ocr-golden";
        } else if (arg == "--test-ocr-vision") {
            testToRun = "ocr-vision";
        } else if (arg == "--test-ocr-paddle") {
            testToRun = "ocr-paddle";
        }
#endif
#ifdef SPEEDYNOTE_BENCH
        else if (arg == "--bench-pdf" && i + 1 < argc) {
            benchPdf = QString::fromLocal8Bit(argv[++i]);
        } else if (arg == "--bench-out" && i + 1 < argc) {
            benchOut = QString::fromLocal8Bit(argv[++i]);
        } else if (arg == "--bench-label" && i + 1 < argc) {
            benchLabel = QString::fromLocal8Bit(argv[++i]);
        } else if (arg == "--bench-soak" && i + 1 < argc) {
            benchSoakSeconds = QString::fromLocal8Bit(argv[++i]).toInt();
        } else if (arg == "--bench-scaling") {
            benchScaling = true;
        } else if (arg == "--bench-autosave") {
            benchAutoSave = true;
        } else if (arg == "--bench-live") {
            benchLive = true;
        } else if (arg == "--bench-pan" && i + 1 < argc) {
            benchPan = QString::fromLocal8Bit(argv[++i]);
        } else if (arg == "--bench-ink") {
            benchInk = true;
        }
#endif
#ifdef SPEEDYNOTE_QUICK
        else if (arg == "--new-ui" || arg == "--old-ui") {
            newUi = arg == "--new-ui";
        }
#endif
        else if (!arg.startsWith("--") && inputFile.isEmpty()) {
            inputFile = arg;
        }
    }

#ifdef SPEEDYNOTE_BENCH
    // Scripted canvas benchmark (ENABLE_BENCHMARK builds): runs before the
    // single-instance check so an installed SpeedyNote cannot swallow it.
    if (benchScaling || benchAutoSave || benchInk || benchLive || !benchPan.isEmpty() || !benchPdf.isEmpty()) {
        CanvasChoice::ignoreSettings();  // SPEEDYNOTE_RENDERER alone decides
    }
    if (benchAutoSave) {
        return ViewportBenchmark::runAutoSave(benchOut);
    }
    if (benchScaling) {
        return ViewportBenchmark::runScaling(benchOut, benchLabel);
    }
    if (benchInk) {
#ifdef SPEEDYNOTE_GPU_CANVAS
        return ViewportBenchmark::runInk(benchOut, benchLabel);
#else
        printf("--bench-ink needs a build with the GPU canvas\n");
        return 1;
#endif
    }
    if (benchLive) {
        return ViewportBenchmark::runLive();
    }
    if (!benchPan.isEmpty()) {
        return ViewportBenchmark::runPan(benchPan, benchOut, benchLabel);
    }
    if (!benchPdf.isEmpty() && benchSoakSeconds > 0) {
        return ViewportBenchmark::runSoak(benchPdf, benchOut, benchLabel, benchSoakSeconds);
    }
    if (!benchPdf.isEmpty()) {
        return ViewportBenchmark::run(benchPdf, benchOut, benchLabel);
    }
#endif

#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && defined(SPEEDYNOTE_DEBUG)
    // Handle test commands
    if (!testToRun.isEmpty()) {
        // Nothing of what the tests do is to be found next to the user's notebooks
        const QTemporaryDir deviceStore;
        DeviceStore::setRoot(deviceStore.path());
        Document::checkMainFile = true;
        CanvasChoice::ignoreSettings();
        return runTests(testToRun);
    }

    if (runViewportTests) {
        int result = DocumentViewportTests::runVisualTest();
        return result;
    }

    if (runButtonVisualTest) {
        auto* testWidget = new ToolbarButtonTestWidget();
        testWidget->setAttribute(Qt::WA_DeleteOnClose);
        testWidget->show();
        int result = app.exec();
        return result;
    }
#endif

    // ========== Single Instance Check ==========
    if (MainWindow::isInstanceRunning()) {
        // The other one may have been started in another folder
        const QString path = inputFile.isEmpty() ? QString() : QFileInfo(inputFile).absoluteFilePath();
        MainWindow::sendToExistingInstance(createNewPackage ? QString("--create-new|%1").arg(path) : path);
        return 0;
    }

    // ========== macOS File Open Handler ==========
#if defined(Q_OS_MACOS)
    // MAC.2: Instantiate the global system menu bar before any MainWindow.
    // The QMenuBar inside MacMenuBar is parent-less so it stays alive for
    // the QApplication's lifetime and remains visible when no window is open.
    MacMenuBar::instance();

    FileOpenEventFilter fileOpenFilter;
    app.installEventFilter(&fileOpenFilter);
#endif

    // ========== iOS Inbox Watcher ==========
#if defined(Q_OS_IOS)
    IOSInboxWatcher inboxWatcher;
#endif

#ifdef SPEEDYNOTE_QUICK
    if (newUi) {
        if (const auto exitCode = runNewUi(app, inputFile)) {
            return *exitCode;
        }
    }
#endif

    // ========== Session Restore ==========
    QStringList sessionTabs = Settings::get(Option::lastOpenTabs);
    int sessionActiveIndex = Settings::get(Option::lastActiveTab);

    // Clear immediately so a crash during restore doesn't loop
    Settings::remove(Option::lastOpenTabs);
    Settings::remove(Option::lastActiveTab);
    Settings::sync();

    // Filter out files that no longer exist
    sessionTabs.erase(std::remove_if(sessionTabs.begin(), sessionTabs.end(),
        [](const QString& p) { return !QFileInfo::exists(p); }), sessionTabs.end());

    // If launching with a file argument, remove it from session list to avoid duplicate
    bool inputFileWasInSession = false;
    if (!inputFile.isEmpty() && !sessionTabs.isEmpty()) {
        QString normalizedInput = QFileInfo(inputFile).absoluteFilePath();
        int sizeBefore = sessionTabs.size();
        sessionTabs.erase(std::remove_if(sessionTabs.begin(), sessionTabs.end(),
            [&normalizedInput](const QString& p) {
                return QFileInfo(p).absoluteFilePath() == normalizedInput;
            }), sessionTabs.end());
        inputFileWasInSession = (sessionTabs.size() < sizeBefore);
    }

    DocumentManager::recoverLeftovers();
    DocumentManager::findUnnamed();

    // ========== Launch Application ==========
    // Always create the Launcher upfront. On macOS this also show()s it
    // briefly to prime NSApp activation; on other platforms it's hidden
    // until a branch decides to surface it. See createLauncherForColdStart.
    auto* launcher = createLauncherForColdStart();

    // Local helpers fold the per-branch platform-conditional registration
    // into one place. fileOpenFilter / inboxWatcher are local-to-main and
    // platform-conditional themselves, hence the lambdas (a free function
    // would force ifdef'd parameters).
    auto registerMainWindowWithPlatform = [&](MainWindow* w) {
#if defined(Q_OS_MACOS)
        fileOpenFilter.setMainWindow(w);
#elif defined(Q_OS_IOS)
        inboxWatcher.setMainWindow(w);
#endif
        (void)w;
    };
    auto registerLauncherWithPlatform = [&](Launcher* l) {
#if defined(Q_OS_MACOS)
        fileOpenFilter.setLauncher(l);
#elif defined(Q_OS_IOS)
        inboxWatcher.setLauncher(l);
#endif
        (void)l;
    };

    // Parent for the session-restore prompt in the no-file branch.
    // On macOS the launcher is visible (priming pass), so we get a real
    // sheet/window-modal dialog. On other platforms the launcher is
    // hidden, so a hidden parent would weaken modality - keep nullptr
    // (preserves the original application-modal behavior).
    //
    // HarmonyOS has no choice in the matter: a parentless prompt here is fatal,
    // not merely less modal. Every top-level Qt window is backed by an ability
    // instance, and starting one requires the app to be in the foreground --
    // which it stops being the moment it has no window at all. So a prompt shown
    // before any window exists would take the app to the background when it
    // closed, and the show() immediately after would abort inside libqohos.so
    // with "Failed to start the Ability with instance id: 1", killing the app
    // whichever button was pressed. The launcher is therefore shown up front
    // (see createLauncherForColdStart) and owns this dialog, which also suits a
    // platform that downgrades Qt::ApplicationModal to WindowModal anyway.
#if defined(Q_OS_MACOS) || defined(Q_OS_HARMONY)
    QWidget* sessionPromptParent = launcher;
#else
    QWidget* sessionPromptParent = nullptr;
#endif

    if (!inputFile.isEmpty()) {
        // File argument provided - open in MainWindow.
        auto* w = new MainWindow();
        w->setAttribute(Qt::WA_DeleteOnClose);
        showMainWindowAtColdStart(w, launcher);
        w->openFileInNewTab(inputFile);

        if (!sessionTabs.isEmpty()) {
            auto reply = QMessageBox::question(w,
                QObject::tr("Restore Previous Session"),
                QObject::tr("You had %1 other tab(s) open last time. Restore them?")
                    .arg(sessionTabs.size()),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
            if (reply == QMessageBox::Yes) {
                for (const QString& path : sessionTabs)
                    w->openFileInNewTab(path);
                int adjustedIndex = inputFileWasInSession
                    ? sessionActiveIndex : sessionActiveIndex + 1;
                if (adjustedIndex >= 0 && adjustedIndex < w->tabCount())
                    w->switchToTabIndex(adjustedIndex);
            }
        }

        registerMainWindowWithPlatform(w);
    } else if (!sessionTabs.isEmpty()) {
        // No file, but previous session exists - ask to restore.
        auto reply = QMessageBox::question(sessionPromptParent,
            QObject::tr("Restore Previous Session"),
            QObject::tr("You had %1 tab(s) open last time. Restore them?")
                .arg(sessionTabs.size()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);

        if (reply == QMessageBox::Yes) {
            auto* w = new MainWindow();
            w->setAttribute(Qt::WA_DeleteOnClose);
            showMainWindowAtColdStart(w, launcher);
            for (const QString& path : sessionTabs)
                w->openFileInNewTab(path);
            if (sessionActiveIndex >= 0 && sessionActiveIndex < w->tabCount())
                w->switchToTabIndex(sessionActiveIndex);

            registerMainWindowWithPlatform(w);
        } else {
            // User declined - land on the Launcher.
            showLauncherAtColdStart(launcher);
            registerLauncherWithPlatform(launcher);
        }
    } else {
        // No file, no session - land on the Launcher.
        showLauncherAtColdStart(launcher);
        registerLauncherWithPlatform(launcher);
    }

    StorageCare::start();

    int exitCode = app.exec();

    // Stop the PDF tile workers and free the tile pixmaps while the GUI
    // platform still exists: as a child of the application, the cache would
    // otherwise die in ~QObject, after ~QGuiApplication has torn it down.
    delete PdfTileCache::existingInstance();

    return exitCode;
}
