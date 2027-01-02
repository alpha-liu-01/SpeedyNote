// ============================================================================
// SpeedyNote - Main Entry Point
// ============================================================================

#include <functional>
#include <QApplication>
#include <QTranslator>
#include <QLocale>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QLibraryInfo>

#include "core/DeviceStore.h"
#include "app/Back.h"
#include "app/OneInstance.h"
#include "app/Settings.h"
#include <QDir>
#include "core/StorageCare.h"
#include "core/DocumentManager.h"
#include "pdf/PdfTileCache.h"
#ifdef SPEEDYNOTE_QUICK
#include "library/NotebookMover.h"
#include "library/NotesFolders.h"
#include "library/PlaceNames.h"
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
#include "objects/LinkObjectTests.h"
#include "objects/ObjectPictureTests.h"
#include "objects/TextBoxObjectTests.h"
#include "text/StyledTextTests.h"
#include "pdf/MuPdfExporterTests.h"
#include "strokes/StrokeOutlineTests.h"
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include "input/InputRecordingTests.h"
#include "core/RandomEditsTests.h"
#include "ocr/InkTextTests.h"
#include "ocr/InkRemakeTests.h"
#include "ocr/ThoroughTests.h"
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
#endif
#ifdef SPEEDYNOTE_QUICK
#include "viewport/gpu/GpuHostTests.h"
#include "quick/QuickHostTests.h"
#include "quick/ui/AppShellTests.h"
#include "quick/ui/PaneTests.h"
#include "quick/ui/AppWindowTests.h"
#include "quick/ui/LauncherTests.h"
#include "quick/ui/NotebookPageTests.h"
#include "quick/ui/AppDutiesTests.h"
#endif
#include "viewport/ViewportCameraTests.h"
#include "viewport/InputRouterTests.h"
#include "viewport/CanvasSceneTests.h"
#include "viewport/CanvasChoiceTests.h"
#include "viewport/PageLayoutTests.h"
#include "core/DarkPaperTests.h"
#include "strokes/ShapeTests.h"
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
#include "app/DownloadTests.h"
#include "app/ModelTests.h"
#include "viewport/ObjectLocatorTests.h"
#include "ocr/OcrRasterTests.h"
#include "ocr/LineReaderTests.h"
#include "ocr/OcrGoldenTests.h"
#include "ocr/OcrBench.h"
#include "ocr/InkLinesTests.h"
#ifdef SPEEDYNOTE_HAS_VISION_OCR
#include "ocr/OcrVisionTests.h"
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

#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
#define SPEEDYNOTE_CAN_ISOLATE
/// Keeps a benchmark, a test or a try-out away from an installed SpeedyNote's settings and
/// notebooks when SPEEDYNOTE_ISOLATED=1, or any other word: each has settings of its own.
/// Linux has XDG_CONFIG_HOME for this. The registry is the user's, and so are the settings
/// macOS keeps, whatever $HOME says. In every build: one that ignored it would use the real ones.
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
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    QDir().mkpath(folder);
    const QString path = folder + QStringLiteral("/%1.ini").arg(name);
    if (!QFile::exists(path)) {
        // Until beta1 they were in the registry
        const QSettings before(QStringLiteral("HKEY_CURRENT_USER\\Software\\%1\\Software\\SpeedyNote\\App").arg(name),
                               QSettings::NativeFormat);
        QSettings now(path, QSettings::IniFormat);
        for (const QString& key : before.allKeys()) {
            now.setValue(key, before.value(key));
        }
        now.sync();
    }
    Settings::useFile(path);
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
    } else if (testType == "gpu-golden") {
#ifdef SPEEDYNOTE_GPU_CANVAS
        success = GpuGoldenTests::runAllTests();
#else
        printf("This build has no GPU canvas (SPEEDYNOTE_GPU_CANVAS)\n");
#endif
    } else if (testType == "app-window" || testType == "app-shell" || testType == "app-launcher" || testType == "app-notebook" || testType == "app-panes" || testType == "app-duties") {
#ifdef SPEEDYNOTE_QUICK
        success = testType == "app-shell"      ? AppShellTests::runAllTests()
                  : testType == "app-panes"    ? PaneTests::runAllTests()
                  : testType == "app-duties"   ? AppDutiesTests::runAllTests()
                  : testType == "app-launcher" ? LauncherTests::runAllTests()
                  : testType == "app-notebook" ? NotebookPageTests::runAllTests()
                                               : AppWindowTests::runAllTests();
#else
        printf("This build has no canvas for Qt Quick (SPEEDYNOTE_QUICK)\n");
#endif
    } else if (testType == "quick-host" || testType == "gpu-host") {
#ifdef SPEEDYNOTE_QUICK
        success = testType == "gpu-host" ? GpuHostTests::runAllTests() : QuickHostTests::runAllTests();
#else
        printf("This build has no canvas for Qt Quick (SPEEDYNOTE_QUICK)\n");
#endif
    } else if (testType == "viewport-camera") {
        success = ViewportCameraTests::runAllTests();
    } else if (testType == "input-router") {
        success = InputRouterTests::runAllTests();
    } else if (testType == "canvas-scene") {
        success = CanvasSceneTests::runAllTests();
    } else if (testType == "shapes") {
        success = ShapeTests::runAllTests();
    } else if (testType == "dark-paper") {
        success = DarkPaperTests::runAllTests();
    } else if (testType == "page-layouts") {
        success = PageLayoutTests::runAllTests();
    } else if (testType == "pen-tools") {
        success = PenToolsTests::runAllTests();
    } else if (testType == "canvas-choice") {
        success = CanvasChoiceTests::runAllTests();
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
    } else if (testType == "models") {
        success = ModelTests::runAllTests();
    } else if (testType == "download") {
        success = DownloadTests::runAllTests();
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
    } else if (testType == "ink-remake") {
        success = InkRemakeTests::runAll();
    } else if (testType == "ink-text") {
        success = InkTextTests::runAll();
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
    } else if (testType == "ink-lines") {
        success = InkLinesTests::runAllTests();
    } else if (testType == "thorough") {
        success = ThoroughTests::runAll();
    } else if (testType == "line-reader") {
        success = LineReaderTests::runAllTests();
    } else if (testType == "ocr-raster") {
        success = OcrRasterTests::runAllTests();
    } else if (testType == "ocr-golden") {
        success = OcrGoldenTests::runAllTests();
#ifdef SPEEDYNOTE_HAS_VISION_OCR
    } else if (testType == "ocr-vision") {
        success = OcrVisionTests::runAllTests();
#endif
    }

    // What is to be deleted later isn't a leak, though there is no later here
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    return success ? 0 : 1;
}
#endif

#ifdef SPEEDYNOTE_QUICK

#if defined(Q_OS_MACOS) || defined(Q_OS_IOS)
/// Files the system wants to be opened go here while there is a window.
static std::function<void(const QString& path, bool temporary)> s_openFile;
#endif

// ============================================================================
// macOS: files from the Finder. iOS doesn't send this event.
// ============================================================================
#if defined(Q_OS_MACOS)
#include <QFileOpenEvent>

class FileOpenEventFilter : public QObject
{
protected:
    bool eventFilter(QObject* obj, QEvent* event) override
    {
        if (event->type() != QEvent::FileOpen) {
            return QObject::eventFilter(obj, event);
        }
        const QString path = static_cast<QFileOpenEvent*>(event)->file();
        if (!path.isEmpty() && s_openFile) {
            s_openFile(path, false);
        }
        return true;
    }
};
#endif

// ============================================================================
// iOS: Inbox directory watcher
// ============================================================================
// Qt's iOS plugin does NOT deliver QFileOpenEvent. Instead it tries
// QPlatformServices::openDocument() which is unimplemented. However iOS
// correctly copies incoming files to Documents/Inbox/. We watch that
// directory and process new arrivals.
#if defined(Q_OS_IOS)
#include <QFileSystemWatcher>
#include <QSet>
#include <QTimer>

class IOSInboxWatcher : public QObject
{
public:
    IOSInboxWatcher()
        : m_inboxPath(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                      + QStringLiteral("/Inbox"))
    {
        QDir().mkpath(m_inboxPath);
        m_watcher.addPath(m_inboxPath);
        connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this,
                [this] { QTimer::singleShot(400, this, &IOSInboxWatcher::processInbox); });

        // Process anything already sitting in Inbox at launch
        QTimer::singleShot(800, this, &IOSInboxWatcher::processInbox);
    }

private:
    static QString copyPdfToPermanentStorage(const QString& inboxPath)
    {
        const QString pdfsDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                                + QStringLiteral("/pdfs");
        QDir().mkpath(pdfsDir);
        const QFileInfo fi(inboxPath);
        QString destPath = pdfsDir + QLatin1Char('/') + fi.fileName();
        for (int counter = 1; QFile::exists(destPath); ++counter) {
            destPath = QStringLiteral("%1/%2_%3.%4").arg(pdfsDir, fi.completeBaseName(),
                                                         QString::number(counter), fi.suffix());
        }
        return QFile::copy(inboxPath, destPath) ? destPath : QString();
    }

    void processInbox()
    {
        if (!s_openFile) {
            return;
        }
        m_given.removeIf([](const QString& path) { return !QFileInfo::exists(path); });
        const QFileInfoList entries = QDir(m_inboxPath).entryInfoList(
            QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QFileInfo& fi : entries) {
            const QString ext = fi.suffix().toLower();
            const QString path = fi.absoluteFilePath();
            if (ext == QLatin1String("snbx")) {
                if (!m_given.contains(path)) {  // else it is still being unpacked
                    m_given.insert(path);
                    s_openFile(path, true);
                }
            } else if (fi.isDir() && ext == QLatin1String("snb")) {
                // The Inbox is for what comes in: the system may clear it
                QDir().mkpath(NotesFolders::main());
                const QString kept = PlaceNames::freePath(NotesFolders::main(), fi.completeBaseName());
                s_openFile(QDir().rename(path, kept) ? kept : path, false);
            } else if (ext == QLatin1String("pdf")) {
                const QString permanentPath = copyPdfToPermanentStorage(path);
                if (!permanentPath.isEmpty()) {
                    s_openFile(permanentPath, false);
                    QFile::remove(path);
                }
            }
        }

        // Re-add the path in case QFileSystemWatcher dropped it
        if (!m_watcher.directories().contains(m_inboxPath)) {
            m_watcher.addPath(m_inboxPath);
        }
    }

    QFileSystemWatcher m_watcher;
    QString m_inboxPath;
    QSet<QString> m_given;  ///< To the window, which deletes them when it is done
};
#endif // Q_OS_IOS

// ============================================================================
// The app
// ============================================================================
/// @p files: to open. @return what the app ends with.
static int runApp(QApplication& app, const QStringList& files)
{
#if defined(Q_OS_MACOS)
    FileOpenEventFilter fileOpenFilter;
    app.installEventFilter(&fileOpenFilter);
#endif
    AppWindow::registerTypes();
    NotebookMover::recover();  // before anything looks at notebooks
    DocumentManager::recoverLeftovers();
    DocumentManager::findUnnamed();
    int exitCode = 1;
    {
        AppWindow window;
        if (!window.start()) {
            return exitCode;
        }
#if defined(Q_OS_MACOS)
        MacMenuBar::create();
#endif
        Back::setHandler([&window] { return window.back(); });
        OneInstance::listen(&window, [&window](const QStringList& paths) {
            window.raise();
            for (const QString& path : paths) {
                window.openFile(path);
            }
        });
        window.restoreTabs();
        for (const QString& file : files) {
            window.openFile(QFileInfo(file).absoluteFilePath());
        }
        PlatformServices::instance().takeFiles();
#if defined(Q_OS_MACOS) || defined(Q_OS_IOS)
        s_openFile = [&window](const QString& path, bool temporary) {
            window.raise();
            window.openFile(path, temporary);
        };
#endif
#if defined(Q_OS_IOS)
        IOSInboxWatcher inboxWatcher;
#endif
        StorageCare::start();
        exitCode = app.exec();
#if defined(Q_OS_MACOS) || defined(Q_OS_IOS)
        s_openFile = nullptr;
#endif
        Back::setHandler(nullptr);
    }
    // Stop the PDF tile workers and free the tile pixmaps while the GUI
    // platform still exists: as a child of the application, the cache would
    // otherwise die in ~QObject, after ~QGuiApplication has torn it down.
    delete PdfTileCache::existingInstance();
    return exitCode;
}
#endif

// ============================================================================
// Main Entry Point
// ============================================================================

int main(int argc, char* argv[])
{
#ifdef SPEEDYNOTE_DEBUG
    if (const bool devices = argc > 1 && qstrcmp(argv[1], "--devices") == 0;
        qEnvironmentVariableIsSet("SN_FAKE_THOROUGH") && argc > 1 && (devices || qstrcmp(argv[1], qgetenv("SN_FAKE_THOROUGH")) == 0)) {
        return ThoroughTests::fake(devices);
    }
#endif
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
#if defined(Q_OS_LINUX)
        if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM") && qEnvironmentVariableIsEmpty("DISPLAY")
            && qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) {
            qputenv("QT_QPA_PLATFORM", "offscreen");  // over SSH, or from a script at night
        }
#endif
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
    // As Qt has them: on Windows, argv lacks what the language of the system can't write
    const QStringList args = QCoreApplication::arguments();
    QStringList inputFiles;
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
    bool runViewportTests = false;
#endif

    for (int i = 1; i < args.size(); ++i) {
        const QString& arg = args[i];

        if (arg == "--create-new" && i + 1 < args.size()) {
            inputFiles += args[++i];
        }
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && defined(SPEEDYNOTE_DEBUG)
        else if (arg == "--test-page") {
            testToRun = "page";
        } else if (arg == "--test-document") {
            testToRun = "document";
        } else if (arg == "--test-bundle-save") {
            testToRun = "bundle-save";
        } else if (arg == "--test-bundle-save-victim" && i + 2 < args.size()) {
            const QCoreApplication victim(argc, argv);
            return BundleSaveTests::runVictim(args[i + 1],
                                              args[i + 2]);
        } else if (arg == "--test-autosave-victim" && i + 1 < args.size()) {
            const QCoreApplication victim(argc, argv);
            return AutoSaveTests::runVictim(args[i + 1]);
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
        } else if (arg == "--test-app-duties") {
            testToRun = "app-duties";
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
        } else if (arg == "--test-shapes") {
            testToRun = "shapes";
        } else if (arg == "--test-dark-paper") {
            testToRun = "dark-paper";
        } else if (arg == "--test-page-layouts") {
            testToRun = "page-layouts";
        } else if (arg == "--test-pen-tools") {
            testToRun = "pen-tools";
        } else if (arg == "--test-canvas-choice") {
            testToRun = "canvas-choice";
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
        } else if (arg == "--test-download") {
            testToRun = "download";
        } else if (arg == "--test-models") {
            testToRun = "models";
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
        } else if (arg == "--pdf-corpus" && i + 1 < args.size()) {
            // Directory of real-world PDFs for --test-pdf-tiles (never committed).
            qputenv("SPEEDYNOTE_TEST_PDF_DIR", QFile::encodeName(args[++i]));
        } else if (arg == "--test-ink-remake") {
            testToRun = QStringLiteral("ink-remake");
        } else if (arg == "--test-ink-text") {
            testToRun = QStringLiteral("ink-text");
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
        } else if (arg == "--play-input" && i + 1 < args.size()) {
            const QString recordings = args[++i];
            const bool accept = i + 1 < args.size() && args[i + 1] == QLatin1String("--accept");
            return InputPlayer::run(recordings, accept);
#endif
        } else if (arg == "--bench-ocr" && i + 1 < args.size()) {
            const QString pages = args[++i];
            return OcrBench::run(pages, i + 1 < args.size() ? args[i + 1] : QString());
        } else if (arg == "--test-ink-lines") {
            testToRun = "ink-lines";
        } else if (arg == "--test-thorough") {
            testToRun = "thorough";
        } else if (arg == "--test-line-reader") {
            testToRun = "line-reader";
        } else if (arg == "--test-ocr-raster") {
            testToRun = "ocr-raster";
        } else if (arg == "--test-ocr-golden") {
            testToRun = "ocr-golden";
        } else if (arg == "--test-ocr-vision") {
            testToRun = "ocr-vision";
        }
#endif
#ifdef SPEEDYNOTE_BENCH
        else if (arg == "--bench-pdf" && i + 1 < args.size()) {
            benchPdf = args[++i];
        } else if (arg == "--bench-out" && i + 1 < args.size()) {
            benchOut = args[++i];
        } else if (arg == "--bench-label" && i + 1 < args.size()) {
            benchLabel = args[++i];
        } else if (arg == "--bench-soak" && i + 1 < args.size()) {
            benchSoakSeconds = args[++i].toInt();
        } else if (arg == "--bench-scaling") {
            benchScaling = true;
        } else if (arg == "--bench-autosave") {
            benchAutoSave = true;
        } else if (arg == "--bench-live") {
            benchLive = true;
        } else if (arg == "--bench-pan" && i + 1 < args.size()) {
            benchPan = args[++i];
        } else if (arg == "--bench-ink") {
            benchInk = true;
        }
#endif
        else if (!arg.startsWith("--") && !arg.isEmpty()) {
            inputFiles += arg;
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
#endif

#ifdef SPEEDYNOTE_QUICK
    // ========== Single Instance Check ==========
    if (OneInstance::isRunning()) {
        // The other one may have been started in another folder
        for (QString& file : inputFiles) {
            file = QFileInfo(file).absoluteFilePath();
        }
        OneInstance::send(inputFiles);
        return 0;
    }
    const int exitCode = runApp(app, inputFiles);
    OneInstance::leave();
    return exitCode;
#else
    fprintf(stderr, "This SpeedyNote was built without its user interface. "
                    "Its commands work: speedynote --help\n");
    return 1;
#endif
}
