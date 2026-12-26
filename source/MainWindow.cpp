#include "MainWindow.h"
#include "app/Actions.h"
#include "app/AppState.h"
#include "app/Settings.h"
#include "app/ToolState.h"

#include <functional>               // Plan A2: std::function for outline walk
#include "core/AutoSave.h"
#include "core/NotebookFile.h"
#include "core/DocumentViewport.h"  // Phase 3.1: New viewport architecture
#include "viewport/CanvasChoice.h"
#include "core/Document.h"          // Phase 3.1: Document class
#include "core/Page.h"              // Phase P.4.6: For thumbnail rendering
#include "core/PageBackground.h"
#include "layers/VectorLayer.h"     // Phase P.4.6: For thumbnail rendering
#include <QPainter>                 // Phase P.4.6: For thumbnail rendering
#include "ui/sidebars/LayerPanel.h" // Phase S1: Moved to sidebars folder
#include "ui/sidebars/OutlinePanel.h" // Phase E.2: PDF outline panel
#include "ui/sidebars/LeftSidebarContainer.h" // Phase S3: Left sidebar container
#include "ui/sidebars/PagePanel.h" // Page Panel: Task 5.1
#include "ui/NotebookPreview.h"
#include "ui/DebugOverlay.h"        // Debug overlay (toggle with F12)
#include "ui/StyleLoader.h"         // QSS stylesheet loader
// Phase D: Subtoolbar includes
#include "ui/actionbars/ActionBarContainer.h"
#include "ui/actionbars/LassoActionBar.h"
#include "ui/actionbars/ObjectSelectActionBar.h"
#include "ui/actionbars/PagePanelActionBar.h"
#include "objects/LinkObject.h"  // For LinkSlot slot state access
#include "core/MarkdownNote.h"   // Phase M.3: For loading markdown notes
#include "core/NotebookLibrary.h" // Phase P.4.6: For saving thumbnails
#include "ui/dialogs/HistoryDialog.h"
#include "ui/dialogs/NotebookUpgradeDialog.h"
#include "ui/dialogs/PdfSourcesDialog.h"
#include "ui/dialogs/PageRangeSelectDialog.h"
#include "sharing/NotebookExporter.h" // Phase 1: Export notebooks as .snbx
#include "ui/widgets/PdfSearchBar.h"  // PDF text search bar
#include "app/Ocr.h"
#include "app/Search.h"
#include "pdf/PdfTileCache.h"         // R2: app-wide PDF tile cache
#include "objects/OcrTextObject.h"     // OCR text objects (Phase 1D)
#include "objects/TextBoxObject.h"
#include <QMetaObject>                 // OCR queued invocations
#include "ui/dialogs/BatchExportDialog.h"
#include "pdf/MuPdfExporter.h"                 // Phase 8: PDF export engine
#include <QClipboard>  // For clipboard signal connection
#include <algorithm>   // Phase M.4: For std::sort in searchMarkdownNotes
#include <cmath>       // For std::floor in renderEdgelessThumbnail
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QScreen>
#include <QApplication>
#ifdef Q_OS_WIN
#include <windows.h>  // For MSG struct in nativeEvent (theme change detection)
#endif
#include <QGuiApplication>
#include <QLineEdit>
#include <QTextBrowser>
#include <QTextEdit>
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QPointer>
#include "core/ToolType.h" // Include the header file where ToolType is defined
#include "ui/SplitViewManager.h"
#include "ui/TabManager.h"
#include "ui/MenuPopup.h"
#include "ui/TabBar.h"
#include <QFileDialog>
#include <QDateTime>
#include <QDir>
#include <QImage>
#include <QAbstractSpinBox>
#include <QSpinBox>
#include <QInputDialog>
#include <QStandardPaths>
#include <QRegularExpression>  // BUG-A002: For filename sanitization on Android
#include <QSettings>
#include <QMessageBox>
#include <QProgressDialog>
#include <QComboBox>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QLabel>
#include <QDialog>
#include <QDebug>
#include <QInputMethod>
#include <QPropertyAnimation>  // Phase P.4.5: Smooth window transitions
#include <QWindow>             // For windowHandle()->setWindowState() in transitions
#include <QInputMethodEvent>
#include <QLocale>
#include <QSet>
#include <QWheelEvent>
#include <QTimer>
#include <QSplitter>
#include <QShortcut>  // Phase doc-1: Application-wide keyboard shortcuts
#include "core/ShortcutManager.h"  // Keyboard shortcut hub
#include "compat/qt_compat.h"  // Qt5/Qt6 input device shims
#include <QColorDialog>  // Phase 3.1.8: For custom color picker
#include <QProcess>
#include <QLocalSocket>  // For single-instance server communication
#include <QFileInfo>
#include <QFile>
#include <QMimeData>
#include <QJsonDocument>  // Phase doc-1: JSON serialization
#include <QThread>

// Android JNI support for PDF file picking (BUG-A003)
#ifdef Q_OS_ANDROID
#include <QJniObject>
#include <QJniEnvironment>
#include <QCoreApplication>
#include <QEventLoop>
#include "ui/dialogs/SaveDocumentDialog.h"  // BUG-A002: Touch-friendly save dialog

// ============================================================================
// Android PDF File Picker (BUG-A003)
// ============================================================================
// Uses shared PdfPickerAndroid utility (source/android/PdfPickerAndroid.cpp)
// which wraps PdfFileHelper.java for proper SAF permission handling.
// ============================================================================

#include "android/PdfPickerAndroid.h"

#elif defined(Q_OS_IOS)
#include "ui/dialogs/SaveDocumentDialog.h"
#include "ios/PdfPickerIOS.h"
#include "ios/IOSShareHelper.h"
#include "ios/IOSPlatformHelper.h"

#endif // Q_OS_ANDROID / Q_OS_IOS

#ifdef Q_OS_HARMONY
#include "harmony/HarmonyEnvironment.h"
#include "harmony/HarmonyPdfImport.h"
#endif

#include "harmony/HarmonyWindowSwitch.h"

// ============================================================================
// Dialog options for .snb bundles
// ============================================================================
// HarmonyOS routes native file dialogs to the system DocumentViewPicker, which
// is file-oriented: asked to save, it creates an empty regular file at the
// chosen path and grants "secure access" to that one file. A .snb bundle is a
// directory, so the save then fails on the very file the picker just created,
// and Open cannot select a bundle at all. Qt's own widget dialog sidesteps both,
// and ohos.permission.READ_WRITE_DOCUMENTS_DIRECTORY lets us create the
// directory ourselves -- the arrangement HarmonyEnvironment probes for.
//
// Only bundle dialogs opt out. The PDF and plain-folder dialogs keep the native
// picker, since those really do operate on one file or one folder, which is what
// it is good at, and it grants access without needing any permission.
static QFileDialog::Options bundleDialogOptions()
{
#ifdef Q_OS_HARMONY
    return QFileDialog::DontUseNativeDialog;
#else
    return QFileDialog::Options();
#endif
}

#ifdef Q_OS_MACOS
#include "macos/MacPlatformHelper.h"
#endif
// #include "HandwritingLineEdit.h"
#include "ControlPanelDialog.h"  // Phase CP.1: Re-enabled with cleaned up tabs
#include "ui/dialogs/DocumentSettingsDialog.h"  // Per-document override panel
#include "ui/dialogs/CopyPagesToDocDialog.h"  // Plan D1: cross-document page copy
// #include "LauncherWindow.h" // Phase 3.1: Disconnected - LauncherWindow will be re-linked later


// Linux-specific includes for signal handling
#ifdef Q_OS_LINUX
#include <signal.h>
#include <sys/types.h>
#include <unistd.h>
#endif

// Static member definition for single instance
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
QSharedMemory *MainWindow::sharedMemory = nullptr;
#endif
// Phase 3.1: LauncherWindow disconnected - will be re-linked later
// LauncherWindow *MainWindow::sharedLauncher = nullptr;

// REMOVED Phase 3.1: Static flag for viewport architecture mode
// Always using new architecture now
// bool MainWindow::s_useNewViewport = false;

// Desktop Linux only. Q_OS_LINUX is also defined on Android and HarmonyOS, and
// neither wants this: the _exit(0) below would bypass the platform's own
// shutdown, and there is no shared memory or peer socket to release there.
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID) && !defined(Q_OS_HARMONY)
// Linux-specific signal handler for cleanup (not used on Android)
void linuxSignalHandler(int signal) {
    Q_UNUSED(signal);
    
    // Only do minimal cleanup in signal handler to avoid Qt conflicts
    // The main cleanup will happen in the destructor
    if (MainWindow::sharedMemory && MainWindow::sharedMemory->isAttached()) {
        MainWindow::sharedMemory->detach();
    }
    
    // Remove local server
    QLocalServer::removeServer("SpeedyNote_SingleInstance");
    
    // Exit immediately - don't call QApplication::quit() from signal handler
    // as it can interfere with Qt's event system
    _exit(0);
}

// Function to setup Linux signal handlers
void setupLinuxSignalHandlers() {
    // Only handle SIGTERM and SIGINT, avoid SIGHUP as it can interfere with Qt
    signal(SIGTERM, linuxSignalHandler);
    signal(SIGINT, linuxSignalHandler);
}
#endif

MainWindow::MainWindow(QWidget *parent) 
    : QMainWindow(parent), localServer(nullptr) {

    // R2: create the app-wide PDF tile cache up front (cheap: no threads start
    // until there is work), so the first notebook opened can already warm its
    // PDF on the tile workers (PdfTileCache::warmUp, called by Document).
    PdfTileCache::instance();

    // Initial fallback before widgets are wired; the canonical title comes
    // from updateWindowTitle() at the end of the ctor and on every active-
    // viewport / current-tab change thereafter.
    setWindowTitle(QStringLiteral("SpeedyNote"));

    // Before anything can realise this window: on HarmonyOS it has to be a
    // sub-window of the Launcher rather than an ability instance of its own, or
    // the switch between the two becomes unrecoverable. Done here rather than at
    // the four call sites that construct a MainWindow so that none of them can
    // forget. A no-op off HarmonyOS.
    HarmonyWindowSwitch::adoptAsLauncherSubWindow(this);

    // Also before the native window exists: a GPU canvas only works in a window
    // that was GPU-composited from the start.
    CanvasSurface::prepareWindow(this);

    // Phase 3.1: Always using new DocumentViewport architecture

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID) && !defined(Q_OS_HARMONY)
    // Setup signal handlers for proper cleanup on Linux (not Android)
    setupLinuxSignalHandlers();
#endif

#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    // On Android/iOS, auto-save all modified documents when app goes to background
    // This is critical because the app may be killed without closeEvent()
    // when user swipes from recents. Without this:
    // 1. Unsaved changes would be lost
    // 2. New documents wouldn't appear in Launcher
    // 
    // Note: This connect is set up early in constructor, but m_documentManager
    // is initialized just after. The lambda captures 'this' and checks for null.
    connect(qApp, &QGuiApplication::applicationStateChanged,
            this, [this](Qt::ApplicationState state) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[MainWindow] Application state changed to:" 
                 << (state == Qt::ApplicationActive ? "Active" :
                     state == Qt::ApplicationSuspended ? "Suspended" :
                     state == Qt::ApplicationInactive ? "Inactive" : "Hidden");
#endif
        if (state == Qt::ApplicationSuspended || state == Qt::ApplicationInactive) {
            // Fold in-progress inline text into the model first, otherwise its
            // page is not dirty and autosave persists the pre-edit text.
            commitAllInlineTextEdits();

            // Sync positions for all documents before auto-save
            // This ensures lastAccessedPage/edgeless position is saved
            keepAllPositions();
            
            if (m_documentManager) {
                // saveAll() also saves NotebookLibrary internally
#ifdef SPEEDYNOTE_DEBUG
                qDebug() << "[MainWindow] Triggering auto-save, document count:" << m_documentManager->documentCount();
#endif
                int saved = m_documentManager->saveAll();
#ifdef SPEEDYNOTE_DEBUG
                qDebug() << "[MainWindow] Auto-saved" << saved << "documents";
#endif
            } else {
#ifdef SPEEDYNOTE_DEBUG
                qDebug() << "[MainWindow] m_documentManager is null, only saving NotebookLibrary";
#endif
                // Fallback: save NotebookLibrary directly if DocumentManager not ready
                NotebookLibrary::instance()->save();
            }
        }
    });
#else
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state != Qt::ApplicationActive && m_documentManager) {
            m_documentManager->saveAllSoon();
        }
    });
#endif

    // Enable IME support for multi-language input
    setAttribute(Qt::WA_InputMethodEnabled, true);
    setFocusPolicy(Qt::StrongFocus);

#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
    setAcceptDrops(true);
#endif

    setWindowIcon(QIcon(":/resources/icons/mainicon.svg"));
    

    // ✅ Get screen size & adjust window size
    QScreen *screen = QGuiApplication::primaryScreen();
    if (screen) {
        QSize logicalSize = screen->availableGeometry().size() * 0.89;
        resize(logicalSize);
    }
    // Phase SV: SplitViewManager owns tab bars, viewport stacks, and TabManagers
    m_splitViewManager = new SplitViewManager(this);
    m_app = new AppState(this);
    m_app->setOtherView([this] { return m_splitViewManager->isSplit() ? m_splitViewManager->inactiveViewport() : nullptr; });
    connect(m_splitViewManager, &SplitViewManager::jumpToPageRequested,
            this, &MainWindow::showJumpToPageDialog);
    // The manager has already made the originating pane active, so this lands on
    // the document whose scroll handle the button was sitting next to.
    connect(m_splitViewManager, &SplitViewManager::searchRequested,
            this, &MainWindow::showPdfSearchBar);
    // The missing-PDF banners are per-pane and owned by the manager, so Review
    // Sources arrives here once with the viewport whose document to repair,
    // rather than needing a reconnect on every active-viewport change.
    connect(m_splitViewManager, &SplitViewManager::reviewPdfSourcesRequested,
            this, &MainWindow::showPdfSourcesDialog);
    connect(m_splitViewManager, &SplitViewManager::historyRequested, this, &MainWindow::showHistory);
    connect(m_splitViewManager, &SplitViewManager::saveCopyRequested, this, [this] {
        if (m_app->hasNotebook()
            && m_documentManager->autoSave()->problem(m_app->notebook()) == Document::SaveProblem::NoOldCopy) {
            saveDocument();  // offers to save without that copy
        } else {
            saveDocumentAs();
        }
    });
    // The search bar anchors to the active pane's top-right corner, so anything
    // that moves that corner has to move the bar with it.
    connect(m_splitViewManager, &SplitViewManager::activePaneChanged,
            this, [this](SplitViewManager::Pane) { updatePdfSearchBarPosition(); });
    connect(m_splitViewManager, &SplitViewManager::splitStateChanged,
            this, [this](bool) { updatePdfSearchBarPosition(); });
    if (QSplitter* splitter = m_splitViewManager->viewportSplitter()) {
        connect(splitter, &QSplitter::splitterMoved,
                this, [this](int, int) { updatePdfSearchBarPosition(); });
    }

    // Phase 3.1.1: Initialize DocumentManager
    m_documentManager = new DocumentManager(this);
    m_ocr = new Ocr(m_app, m_documentManager, this);
    m_ocr->setDark(isDarkMode());
    m_documentManager->setUpgradeHandler([this](Document* doc) {
        return NotebookUpgradeDialog::makeOldCopy(this, doc);
    });
    connect(m_documentManager, &DocumentManager::notebookUpgraded, this, [this](Document* doc) {
        // Later: it may be about to be closed, or the app to go to the background
        QTimer::singleShot(0, this, [this, name = doc->displayName(), copy = doc->oldCopy()] {
            NotebookUpgradeDialog::tellOnce(this, name, copy);
        });
    });
    // An asterisk only for what isn't saved in a moment anyway
    const auto markTabs = [this](Document* doc) {
        if (!m_splitViewManager) return;
        const bool unsaved = m_documentManager->showsUnsaved(doc);
        m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
            for (int i = 0; i < tm->tabCount(); ++i) {
                if (tm->documentAt(i) == doc) {
                    tm->markTabModified(i, unsaved);
                }
            }
        });
    };
    connect(m_documentManager, &DocumentManager::documentModified, this, markTabs);
    connect(m_documentManager, &DocumentManager::documentAutoSaved, this, markTabs);
    // Another device, or a sync program, had changed it as well
    const auto tellAboutOthers = [this](Document* doc) {
        if (!m_splitViewManager || doc->changedElsewhere() == 0) return;
        doc->forgetChangedElsewhere();
        m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
            for (int i = 0; i < tm->tabCount(); ++i) {
                if (tm->documentAt(i) == doc && tm->viewportAt(i)) {
                    tm->viewportAt(i)->setChangedElsewhere(true);
                }
            }
        });
    };
    connect(m_documentManager, &DocumentManager::documentAutoSaved, this, tellAboutOthers);
    connect(m_documentManager, &DocumentManager::documentSaved, this, tellAboutOthers);
    connect(m_documentManager->autoSave(), &AutoSave::problemChanged, this, [this, markTabs](Document* doc) {
        markTabs(doc);
        if (!m_splitViewManager) return;
        const QString text = saveProblemText(m_documentManager->autoSave()->problem(doc));
        m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
            for (int i = 0; i < tm->tabCount(); ++i) {
                if (tm->documentAt(i) == doc && tm->viewportAt(i)) {
                    tm->viewportAt(i)->setSaveProblem(text);
                }
            }
        });
    });
    // Saved at another place, a notebook that could only be read can be changed
    connect(m_documentManager, &DocumentManager::documentSaved, this, [this](Document* doc) {
        if (!m_splitViewManager) return;
        m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
            for (int i = 0; i < tm->tabCount(); ++i) {
                if (tm->documentAt(i) == doc && tm->viewportAt(i)) {
                    tm->viewportAt(i)->readOnlyChanged();
                }
            }
        });
        updateReadOnlyUi();
    });
    
    // Connect SplitViewManager signals (routes through active pane)
    connect(m_splitViewManager, &SplitViewManager::activeViewportChanged, this, [this](DocumentViewport* vp) {
        // Phase 6.1: Hide PDF search bar when switching tabs to prevent stale state
        if (m_pdfSearchBar && m_pdfSearchBar->isVisible()) {
            hidePdfSearchBar();
        }
        
        // Save/restore left sidebar tab selection per document tab
        // IMPORTANT: Must be FIRST, before updatePagePanelForViewport() which modifies sidebar tabs
        int newTabId = tabManager() ? tabManager()->currentTabId() : -1;
        if (m_leftSidebar && newTabId != m_previousTabId) {
            // Save current sidebar tab for previous document tab
            if (m_previousTabId >= 0) {
                m_sidebarTabStates[m_previousTabId] = m_leftSidebar->currentIndex();
            }
        }
        
        // Task 7.2: Save PagePanel scroll position for previous document tab
        // MUST be before updatePagePanelForViewport() which resets scroll via setDocument()
        if (m_pagePanel && m_previousTabId >= 0 && newTabId != m_previousTabId) {
            m_pagePanel->saveTabState(m_previousTabId);
        }
        
        m_app->setView(vp);
        showView(vp);
        // REMOVED MW7.2: updateDialDisplay removed - dial functionality deleted
        
        // Sync viewport dark mode with current theme
        if (vp) {
            vp->setDarkMode(isDarkMode());
            // Resolve per-document overrides (falls back to global QSettings).
            vp->setPdfDarkModeEnabled(resolvePdfDarkMode(vp->document()));
            vp->setSkipImageMasking(resolvePdfInvertIncludeImages(vp->document()));
        }
        
        // Phase 5.1 Task 4: Update LayerPanel when tab changes
        updateLayerPanelForViewport(vp);
        
        // Phase E.2: Update OutlinePanel for current document
        if (vp) {
            updateOutlinePanelForDocument(vp->document());
        }
        
        // Page Panel: Task 5.1: Update PagePanel when tab changes
        updatePagePanelForViewport(vp);
        
        // Update DebugOverlay with current viewport
        if (m_debugOverlay) {
            m_debugOverlay->setViewport(vp);
        }
        applyPerfHudToViewport(vp);
        
        // REMOVED E.1: straightLineToggleButton moved to Toolbar - no longer need to sync button state
        
        // TG.6: Apply touch gesture mode to new viewport
        if (vp) {
            TouchGestureMode effectiveMode = touchGestureMode;
#ifdef Q_OS_LINUX
            // If palm rejection is currently active, keep touch disabled on new viewport
            if (m_palmRejectionActive && effectiveMode != TouchGestureMode::Disabled) {
                effectiveMode = TouchGestureMode::Disabled;
            }
#endif
            vp->setTouchGestureMode(effectiveMode);
        }
        
        // Refresh OS window title + NavigationBar filename label from the
        // newly-active tab. updateWindowTitle() reads the active pane's
        // current viewport / document, so this covers both within-pane tab
        // switches and active-pane focus changes in split view.
        updateWindowTitle();
        
        // Restore left sidebar tab selection for new document tab
        // IMPORTANT: Must be AFTER updatePagePanelForViewport() which modifies sidebar tabs
        if (m_leftSidebar && newTabId != m_previousTabId) {
            if (m_sidebarTabStates.contains(newTabId)) {
                m_leftSidebar->setCurrentIndex(m_sidebarTabStates[newTabId]);
            }
        }
        
        // Task 7.2: Restore PagePanel scroll position for new document tab
        // MUST be after updatePagePanelForViewport() which sets the new document
        if (m_pagePanel && newTabId != m_previousTabId) {
            m_pagePanel->restoreTabState(newTabId);
        }
    });

    // Per-pane currentTabDisplayChanged -> updateWindowTitle wiring.
    // Qt::UniqueConnection makes this idempotent so we can safely re-run
    // it whenever a new TabManager appears (i.e. when split is toggled on).
    auto wireTabTitleSignals = [this]() {
        m_splitViewManager->forEachTabManager([this](TabManager* tm, SplitViewManager::Pane){
            connect(tm, &TabManager::currentTabDisplayChanged,
                    this, &MainWindow::updateWindowTitle,
                    Qt::UniqueConnection);
        });
    };

    // Plan D2: wire per-viewport page-transfer drop signals for BOTH panes
    // (including background/non-active viewports). Idempotent via UniqueConnection
    // so it can be re-run when the right pane's TabManager appears.
    auto wireViewportTransferSignals = [this]() {
        m_splitViewManager->forEachTabManager([this](TabManager* tm, SplitViewManager::Pane){
            connect(tm, &TabManager::viewportCreated,
                    this, &MainWindow::connectPerViewportSignals,
                    Qt::UniqueConnection);
            for (int i = 0; i < tm->tabCount(); ++i) {
                connectPerViewportSignals(tm->viewportAt(i));
            }
        });
    };

    // Smart tool auto-switch: clear override when split view closes.
    // Also wire the freshly-created right TabManager when split turns on
    // (split-off doesn't need a re-hook: left is already wired and the
    // post-merge title refresh comes from SplitViewManager's own
    // activeViewportChanged emit at the end of destroyRightPane()).
    connect(m_splitViewManager, &SplitViewManager::splitStateChanged, this,
            [this, wireTabTitleSignals, wireViewportTransferSignals](bool isSplit) {
        if (!isSplit) m_app->endLending(false);
        else { wireTabTitleSignals(); wireViewportTransferSignals(); }
    });

    // Initial hookup for the left TabManager (created in SplitViewManager's
    // ctor); right pane gets wired lazily via splitStateChanged above.
    wireTabTitleSignals();
    wireViewportTransferSignals();

    // Auto-hide the tab bar container when only one notebook is open.
    // The filename click in NavigationBar still toggles visibility as a
    // manual override (last interaction wins until the next count transition).
    if (QWidget* tbc = m_splitViewManager->tabBarContainer()) {
        tbc->setVisible(false);
    }
    connect(m_splitViewManager, &SplitViewManager::totalTabCountChanged, this, [this](int total) {
        if (QWidget* tbc = m_splitViewManager ? m_splitViewManager->tabBarContainer() : nullptr) {
            tbc->setVisible(total >= 2);
        }
    });

    // ML-1 FIX: Connect tabCloseRequested to clean up Document when tab closes
    // SplitViewManager forwards this from both panes with the unique tab ID
    connect(m_splitViewManager, &SplitViewManager::tabCloseRequested, this, [this](int tabId, DocumentViewport* vp, SplitViewManager::Pane) {
        // Phase 6.2: Cancel search if the document being closed has an active search
        if (vp && vp == m_search->view()) {
            hidePdfSearchBar();
        }

        // Task 7.2: Clean up PagePanel scroll state for closed tab
        if (m_pagePanel && tabId >= 0) {
            m_pagePanel->clearTabState(tabId);
        }
        
        // Clean up sidebar tab state for closed tab
        if (tabId >= 0) {
            m_sidebarTabStates.remove(tabId);
        }
        
        if (vp && m_documentManager) {
            Document* doc = vp->document();
            if (doc) {
                // Phase P.4.6: Save page-0 thumbnail to NotebookLibrary before closing
                // Only for paged documents that have been saved (have a bundle path)
                QString bundlePath = m_documentManager->documentPath(doc);
                if (!bundlePath.isEmpty()) {
                    QPixmap thumbnail;
                    if (doc->isEdgeless()) {
                        // Render edgeless thumbnail from last-viewed position
                        thumbnail = renderEdgelessThumbnail(doc);
                    } else if (doc->pageCount() > 0) {
                        // Try to get cached thumbnail from PagePanel first
                        if (m_pagePanel && m_pagePanel->document() == doc) {
                            thumbnail = m_pagePanel->thumbnailForPage(0);
                        }
                        // If no cached thumbnail, render one synchronously
                        if (thumbnail.isNull()) {
                            // THREAD SAFETY FIX: Cancel any background thumbnail rendering before
                            // accessing Document::page() directly. Background renders also call
                            // Document::page() which modifies m_loadedPages without synchronization.
                            if (m_pagePanel) {
                                m_pagePanel->cancelPendingRenders();
                            }
                            thumbnail = renderPage0Thumbnail(doc);
                        }
                    }
                    
                    // Save to NotebookLibrary
                    if (!thumbnail.isNull()) {
                        NotebookLibrary::instance()->saveThumbnail(bundlePath, thumbnail);
                    }
                }
                
                releaseDocument(vp, doc);
                m_documentManager->closeDocument(doc);
            }
        }
    });
    
    // ========== SAVE BEFORE CLOSING ==========
    // The tab is NOT automatically closed - we must call closeTab() explicitly.
    connect(m_splitViewManager, &SplitViewManager::tabCloseAttempted, this, [this](int tabId, DocumentViewport* vp, SplitViewManager::Pane pane) {
        Q_UNUSED(tabId);
        if (!vp || !m_documentManager) {
            return;
        }

        // Determine which TabManager owns this tab
        TabManager* tm = (pane == SplitViewManager::Left)
            ? m_splitViewManager->leftTabManager()
            : m_splitViewManager->rightTabManager();
        if (!tm) return;

        // Find the index of this viewport in its pane
        int index = -1;
        for (int i = 0; i < tm->tabCount(); ++i) {
            if (tm->viewportAt(i) == vp) { index = i; break; }
        }
        if (index < 0) return;
        
        // Prevent closing the last tab across all panes
        if (m_splitViewManager->totalTabCount() <= 1) {
            QMessageBox::information(this, tr("Notice"), 
                tr("At least one tab must remain open."));
            return;
        }
        
        Document* doc = vp->document();
        if (!doc) {
            tm->closeTab(index);
            return;
        }
        
        keepPosition(doc, vp);

        if (!saveBeforeClosing(doc)) {
            return;
        }
        
        tm->closeTab(index);

        // If split is active and either pane is now empty, collapse back
        // to a single-pane layout (avoids a blank left/right pane).
        // mergePanes() moves any remaining right-pane tabs to the left and
        // destroys the right pane, so it works for both "right empty" and
        // "left empty" cases.
        if (m_splitViewManager->isSplit()) {
            TabManager* leftTm  = m_splitViewManager->leftTabManager();
            TabManager* rightTm = m_splitViewManager->rightTabManager();
            const bool leftEmpty  = leftTm  && leftTm->tabCount()  == 0;
            const bool rightEmpty = rightTm && rightTm->tabCount() == 0;
            if (leftEmpty || rightEmpty) {
                m_splitViewManager->mergePanes();
            }
        }
    });
    // ===========================================================================
    
    setupUi();    // ✅ Move all UI setup here

    // toggleFullscreen(); // ✅ Toggle fullscreen to adjust layout

#ifdef Q_OS_LINUX
    // Palm rejection: install application-wide event filter to catch tablet proximity events.
    // This intercepts TabletEnterProximity/TabletLeaveProximity before any widget processes them.
    m_palmRejectionTimer = new QTimer(this);
    m_palmRejectionTimer->setSingleShot(true);
    connect(m_palmRejectionTimer, &QTimer::timeout, this, [this]() {
        if (m_palmRejectionActive) {
            m_palmRejectionActive = false;
            // Restore user's configured touch gesture mode
            if (DocumentViewport* vp = currentViewport()) {
                vp->setTouchGestureMode(touchGestureMode);
            }
        }
    });
#endif
    
    qApp->installEventFilter(this);
    
    loadUserSettings();


    // Force IME activation after a short delay to ensure proper initialization
    QTimer::singleShot(500, this, [this]() {
        QInputMethod *inputMethod = QGuiApplication::inputMethod();
        if (inputMethod) {
#ifndef Q_OS_ANDROID  // see setupUi(): show() on Android opens the soft keyboard
            inputMethod->show();
#endif
            inputMethod->reset();
        }
    });

    // Seed the window title + nav-bar filename from whatever state the
    // ctor ended in (typically: no tabs yet -> "SpeedyNote" / "Untitled").
    updateWindowTitle();
}


void MainWindow::setupUi() {
    
    // Ensure IME is properly enabled for the application
    QInputMethod *inputMethod = QGuiApplication::inputMethod();
    if (inputMethod) {
#ifndef Q_OS_ANDROID
        // Not on Android: there show() asks the system to open the soft keyboard
        // with nothing to type into. The keyboard then queries Qt's input
        // connection from the Android UI thread while this window gets its
        // first GL surface, and Qt 6.10/6.11 abort on that ("Failed to acquire
        // deadlock protector for QAndroidPlatformOpenGLWindow::eglSurface()
        // while already locked by QAndroidInputContext::runOnQtThread()").
        // Text fields still open the keyboard on focus (see eventFilter).
        inputMethod->show();
#endif
        inputMethod->reset();
    }
    
    // Create theme-aware button style
    bool darkMode = isDarkMode();
    // QString buttonStyle = createButtonStyle(darkMode);

    // REMOVED MW5.2+: Zoom buttons moved to NavigationBar/Toolbar

    // SB1: The overlay pan sliders were retired in favor of per-pane
    // ViewportScrollBar widgets owned by SplitViewManager. See
    // source/ui/widgets/ViewportScrollBar.* and SplitViewManager's scroll-bar
    // helpers. MainWindow no longer creates or drives scroll bars.

    // REMOVED MW7.5: PDF Outline Sidebar creation removed - outline sidebar deleted
    
    // REMOVED MW7.4: Bookmarks Sidebar creation removed - bookmark implementation deleted
    
    // 🌟 Phase S3: Left Sidebar Container (replaces floating tabs)
    // ---------------------------------------------------------------------------------------------------------
    m_leftSidebar = new LeftSidebarContainer(this);
    m_leftSidebar->setMinimumWidth(180);
    m_leftSidebar->setMaximumWidth(500);
    m_leftSidebar->setVisible(false);   // Hidden by default, toggled via NavigationBar
    m_layerPanel = m_leftSidebar->layerPanel();  // Get reference for signal connections
    m_pagePanel = m_leftSidebar->pagePanel();    // Page Panel: Task 5.1
    
    // =========================================================================
    // Phase 5.6.8: Simplified LayerPanel Signal Handlers
    // =========================================================================
    // LayerPanel now directly updates Document's manifest (for edgeless mode)
    // or Page (for paged mode). Document methods sync changes to all loaded tiles.
    // MainWindow just needs to handle viewport updates.
    
    // Active layer change → update drawing target for edgeless mode
    connect(m_layerPanel, &LayerPanel::activeLayerChanged, this, [this](int layerIndex) {
        if (DocumentViewport* vp = currentViewport()) {
            Document* doc = vp->document();
            if (doc && doc->isEdgeless()) {
                // LayerPanel already updated manifest, sync to viewport
                vp->setEdgelessActiveLayerIndex(layerIndex);
            }
            // Paged mode: Page::activeLayerIndex already updated by LayerPanel
        }
    });
    
    // The panel changed the page itself, or the canvas, which reports that.
    const auto layersChanged = [this] {
        DocumentViewport* vp = currentViewport();
        Document* doc = vp ? vp->document() : nullptr;
        if (!doc) {
            return;
        }
        if (const Page* page = m_layerPanel->currentPage(); page && !doc->isEdgeless()) {
            doc->markPageDirty(doc->pageIndexByUuid(page->uuid));
        }
        emit vp->documentModified();
        vp->update();
    };
    connect(m_layerPanel, &LayerPanel::layerVisibilityChanged, this, layersChanged);
    connect(m_layerPanel, &LayerPanel::layerAdded, this, layersChanged);
    connect(m_layerPanel, &LayerPanel::layerRemoved, this, layersChanged);
    connect(m_layerPanel, &LayerPanel::layerMoved, this, layersChanged);
    connect(m_layerPanel, &LayerPanel::layerRenamed, this, layersChanged);
    connect(m_layerPanel, &LayerPanel::layersMerged, this, layersChanged);
    connect(m_layerPanel, &LayerPanel::layerDuplicated, this, layersChanged);
    
    // 🌟 Markdown Notes Sidebar
    markdownNotesSidebar = new MarkdownNotesSidebar(this);
    markdownNotesSidebar->setMinimumWidth(220);
    markdownNotesSidebar->setMaximumWidth(600);
    markdownNotesSidebar->setVisible(false); // Hidden by default
    
    // Phase M.3: Connect new signals for LinkObject-based markdown notes
    
    // Handle note content changes - save to file
    connect(markdownNotesSidebar, &MarkdownNotesSidebar::noteContentSaved,
            this, [this](const QString& noteId, const QString& title, const QString& content) {
        if (!m_app->hasNotebook()) return;
        
        MarkdownNote note;
        note.id = noteId;
        note.title = title;
        note.content = content;
        m_app->notebook()->saveNote(note);
    });
    
    // Handle note deletion from sidebar - delete file and clear LinkSlot.
    // Phase M.8: search across ALL pages/tiles (not just the current page) so
    // edgeless mode and focused-L3 deletion both find the target LinkObject.
    connect(markdownNotesSidebar, &MarkdownNotesSidebar::noteDeletedWithLink,
            this, [this](const QString& noteId, const QString& linkObjectId) {
        DocumentViewport* vp = currentViewport();
        if (!vp || !vp->document()) return;

        Document* doc = vp->document();
        doc->deleteNoteFile(noteId);

        auto tryClearSlotIn = [&](Page* page, int pageIdxForDirty) -> bool {
            if (!page) return false;
            for (const auto& objPtr : page->objects) {
                LinkObject* link = dynamic_cast<LinkObject*>(objPtr.get());
                if (!link || link->id != linkObjectId) continue;
                for (int i = 0; i < LinkObject::SLOT_COUNT; ++i) {
                    if (link->linkSlots[i].type == LinkSlot::Type::Markdown &&
                        link->linkSlots[i].markdownNoteId == noteId) {
                        link->linkSlots[i].clear();
                        if (pageIdxForDirty >= 0) {
                            doc->markPageDirty(pageIdxForDirty);
                        }
                        return true;
                    }
                }
                return false;  // matched link but no slot — stop searching this container
            }
            return false;
        };

        bool found = false;
        const QVector<LinkOutlineEntry> outline = doc->enumerateLinkOutline();
        for (const LinkOutlineEntry& entry : outline) {
            if (entry.linkObjectId != linkObjectId) continue;
            if (doc->isEdgeless()) {
                found = tryClearSlotIn(doc->getTile(entry.tileX, entry.tileY), -1);
                if (found) {
                    doc->markTileDirty({entry.tileX, entry.tileY});
                }
            } else {
                found = tryClearSlotIn(doc->page(entry.pageIndex), entry.pageIndex);
            }
            break;
        }

        if (found) {
            vp->update();
            vp->refreshLinkObjectBar();
        }
        refreshNotesOutline();
    });
    
    // Handle jump to LinkObject
    connect(markdownNotesSidebar, &MarkdownNotesSidebar::linkObjectClicked,
            this, [this](const QString& linkObjectId) {
        navigateToLinkObject(linkObjectId);
    });
    
    // Phase M.4: Handle search requests
    connect(markdownNotesSidebar, &MarkdownNotesSidebar::searchRequested,
            this, [this](const QString& query, int fromPage, int toPage) {
        QList<NoteDisplayData> results = searchMarkdownNotes(query, fromPage, toPage);
        markdownNotesSidebar->displaySearchResults(results);
    });
    
    // Connect reload request from sidebar (when exiting search mode)
    connect(markdownNotesSidebar, &MarkdownNotesSidebar::reloadNotesRequested,
            this, [this]() {
        if (markdownNotesSidebar && markdownNotesSidebar->isVisible()) {
            refreshNotesOutline();
        }
    });
    
    // Phase C.1.5: Removed old m_tabWidget configuration - now using m_tabBar + m_viewportStack
    // Corner widgets (launcher button, add tab button) are now in NavigationBar
    
    // Phase 3.1: Old tabBarContainer kept but hidden (for reference, will be removed later)
    tabBarContainer = new QWidget(this);
    tabBarContainer->setObjectName("tabBarContainer");
    tabBarContainer->setVisible(false);  // Hidden - using m_tabBar now


    overflowMenu = new QMenu(this);
    overflowMenu->setObjectName("overflowMenu");

    m_pdfSourcesAction = overflowMenu->addAction(tr("PDF Sources..."));
    m_pdfSourcesAction->setVisible(false);
    connect(m_pdfSourcesAction, &QAction::triggered, this, [this]() {
        showPdfSourcesDialog(currentViewport());
    });
    connect(overflowMenu->addAction(tr("History...")), &QAction::triggered, this, &MainWindow::showHistory);
    
    overflowMenu->addSeparator();

    // Per-document override panel. Replaces the standalone "OCR Language..."
    // item; the OCR language override now lives in its Language tab. The macOS
    // menu still opens showOcrLanguageDialog() directly (see MacMenuBar).
    QAction *docSettingsAction = overflowMenu->addAction(tr("Current Document Settings..."));
    connect(docSettingsAction, &QAction::triggered, this, [this]() {
        DocumentSettingsDialog dlg(this, m_app->notebook(), this);
        dlg.exec();
    });

    // MAC.6: body extracted to MainWindow::lockAllOcrText() so the macOS OCR
    // menu (which can't access this private inline lambda) shares one
    // implementation with the overflow menu via QMetaObject::invokeMethod.
    QAction *lockAllOcrAction = overflowMenu->addAction(tr("Lock All OCR Text"));
    connect(lockAllOcrAction, &QAction::triggered, this, &MainWindow::lockAllOcrText);

#ifdef SPEEDYNOTE_DEBUG
    // Plan B temp test hook: deep-copy pages from another open document into the
    // active one. Replaced by the D1/D2 drag-and-drop UI later.
    overflowMenu->addSeparator();
    QAction *importPagesDebugAction = overflowMenu->addAction(tr("Import Pages from Other Doc (Debug)..."));
    connect(importPagesDebugAction, &QAction::triggered, this, &MainWindow::importPagesFromOtherDocDebug);
#endif

    QAction *openControlPanelAction = overflowMenu->addAction(tr("Settings"));
    connect(openControlPanelAction, &QAction::triggered, this, [this]() {
        showSettings();
    });
    
    // MW7.8: overflowMenuButton deleted - menu now shown via NavigationBar menuRequested signal



    // Create a container for the viewport stack and scrollbars with relative positioning
    m_canvasContainer = new QWidget;
    QWidget *canvasContainer = m_canvasContainer;  // Local alias for existing code
    QVBoxLayout *canvasLayout = new QVBoxLayout(canvasContainer);
    canvasLayout->setContentsMargins(0, 0, 0, 0);

    // Phase SV: Use SplitViewManager's splitter instead of single viewport stack
    canvasLayout->addWidget(m_splitViewManager->viewportSplitter());
    // ------------------ End of viewport stack layout ------------------

    // ========================================
    // Debug Overlay (development tool)
    // ========================================
    // Create the debug overlay as a child of canvasContainer so it floats above the viewport.
    // Toggle with F12 ("view.debug_overlay"); F10 ("view.perf_hud") turns on the
    // paint statistics and shows this overlay. Hidden by default in production.
    m_debugOverlay = new DebugOverlay(canvasContainer);
    m_debugOverlay->move(10, 10);  // Position at top-left
#ifdef SPEEDYNOTE_DEBUG
    m_debugOverlay->show();  // Show by default in debug builds
#else
    m_debugOverlay->hide();  // Hidden in release builds
#endif

    // Enable context menu for the workaround
    canvasContainer->setContextMenuPolicy(Qt::CustomContextMenu);
    
    // Handle scrollbar intersection
    connect(canvasContainer, &QWidget::customContextMenuRequested, this, [this]() {
        // This connection is just to make sure the container exists
        // and can receive signals - a workaround for some Qt versions
    });
    
    // SB1: canvasContainer resize repositions the floating action bar and
    // PDF search bar (see updateScrollbarPositions). The scroll bars
    // themselves are now per-pane children of the viewport stacks.
    canvasContainer->installEventFilter(this);
    
    // Position the floating overlays (action bar, PDF search bar) initially.
    QTimer::singleShot(0, this, [this]() {
        updateScrollbarPositions();
    });

    // MW2.2: Removed dial mode toolbar
    
    // MW2.2: Removed dial toolbar toggle

    // Main layout: navigation bar -> tab bar -> toolbar -> canvas (vertical stack)
    QWidget *container = new QWidget;
    container->setObjectName("container");
    QVBoxLayout *mainLayout = new QVBoxLayout(container);
    mainLayout->setContentsMargins(0, 0, 0, 0);  // ✅ Remove extra margins
    mainLayout->setSpacing(0); // ✅ Remove spacing between components

    // =========================================================================
    // Phase A: NavigationBar (Toolbar Extraction)
    // =========================================================================
    m_navigationBar = new NavigationBar(this);
    // Filename label is seeded by updateWindowTitle() at end of ctor.
    mainLayout->addWidget(m_navigationBar);
    
    // Connect NavigationBar signals
    connect(m_navigationBar, &NavigationBar::launcherClicked, this, &MainWindow::toggleLauncher);
    connect(m_navigationBar, &NavigationBar::leftSidebarToggled, this, &MainWindow::showLeftSidebar);
    connect(m_navigationBar, &NavigationBar::saveClicked, this, &MainWindow::saveDocument);
    connect(m_navigationBar, &NavigationBar::addClicked, this, [this]() {
        // Phase P.4.3: Show dropdown menu for new document options
        showAddMenu();
    });
    connect(m_navigationBar, &NavigationBar::filenameClicked, this, [this]() {
        // Toggle tab bar visibility
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "NavigationBar: Filename clicked - toggle tabs";
#endif
        if (m_splitViewManager && m_splitViewManager->tabBarContainer()) {
            QWidget* tbc = m_splitViewManager->tabBarContainer();
            tbc->setVisible(!tbc->isVisible());
        }
    });
    connect(m_navigationBar, &NavigationBar::fullscreenToggled, this, [this]() {
        toggleFullscreen();
    });
    connect(m_navigationBar, &NavigationBar::shareClicked,
            this, &MainWindow::showExportDialog);
    connect(m_navigationBar, &NavigationBar::rightSidebarToggled, this, [this](bool checked) {
        // Toggle markdown notes sidebar
        if (markdownNotesSidebar) {
            markdownNotesSidebar->setVisible(checked);
            markdownNotesSidebarVisible = checked;
            
            // Load notes when sidebar becomes visible
            if (checked) {
                refreshNotesOutline();
            }
            
            // Force layout update and reposition action bar
            if (centralWidget() && centralWidget()->layout()) {
                centralWidget()->layout()->invalidate();
                centralWidget()->layout()->activate();
            }
            QApplication::processEvents();
            updateActionBarPosition();
        }
    });
    connect(m_navigationBar, &NavigationBar::menuRequested, this, [this]() {
        // Show overflow menu at menu button position
        if (overflowMenu && m_navigationBar) {
            overflowMenu->popup(m_navigationBar->mapToGlobal(
                QPoint(m_navigationBar->width() - 10, m_navigationBar->height())));
        }
    });
    // ------------------ End of NavigationBar signal connections ------------------

    // =========================================================================
    // Phase C: TabBar (Toolbar Extraction)
    // =========================================================================
    mainLayout->addWidget(m_splitViewManager->tabBarContainer());

    // =========================================================================
    // Phase B: Toolbar (Toolbar Extraction)
    // =========================================================================
    m_toolbar = new Toolbar(this);
    m_toolbar->setOcr(m_ocr);
    mainLayout->addWidget(m_toolbar);
    
    // Connect Toolbar signals
    connect(m_toolbar, &Toolbar::toolSelected, m_app, &AppState::pickTool);
    m_app->act(m_toolbar, &Toolbar::objectInsertModeSelected, &DocumentViewport::setObjectInsertMode);
    m_app->act(m_toolbar, &Toolbar::straightLineToggled, &DocumentViewport::setStraightLineMode);
    m_app->act(m_toolbar, &Toolbar::undoClicked, &DocumentViewport::undo);
    m_app->act(m_toolbar, &Toolbar::redoClicked, &DocumentViewport::redo);
    connect(m_toolbar, &Toolbar::touchGestureModeChanged, this, [this](int mode) {
        // Touch gesture mode: 0=off, 1=y-axis, 2=full
        // Convert int to TouchGestureMode enum and apply
        TouchGestureMode gestureMode;
        switch (mode) {
            case 0: gestureMode = TouchGestureMode::Disabled; break;
            case 1: gestureMode = TouchGestureMode::YAxisOnly; break;
            case 2: gestureMode = TouchGestureMode::Full; break;
            default: gestureMode = TouchGestureMode::Full; break;
        }
        setTouchGestureMode(gestureMode);
        // qDebug() << "Toolbar: Touch gesture mode changed to" << mode;
    });
    // ------------------ End of Toolbar signal connections ------------------
    
    // Phase D: Setup subtoolbars
    connectSubToolbarSignals();
    
    // Setup action bars
    setupActionBars();
    
    // PDF Search: Setup search bar
    setupPdfSearch();
    
    // OCR: Setup worker thread and engine
    
    // Phase E.2: Setup outline panel connections
    setupOutlinePanelConnections();
    
    // Page Panel: Task 5.2: Setup page panel connections
    setupPagePanelConnections();

    // Add components in vertical order
    // Phase C.1.5: tabBarContainer hidden - buttons now in NavigationBar
    // mainLayout->addWidget(tabBarContainer);   // Old tab bar - now hidden
    // REMOVED MW5.1: controlBar layout removed - replaced by NavigationBar and Toolbar
    
    // Content area with sidebars and canvas
    QHBoxLayout *contentLayout = new QHBoxLayout;
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(0);
    
    // QSplitter for resizable left + right sidebars (markdownNotesSidebar is
    // the 3rd child so the same splitter gives us handles on both sides).
    m_contentSplitter = new QSplitter(Qt::Horizontal);
    m_contentSplitter->setChildrenCollapsible(false);
    m_contentSplitter->setHandleWidth(3);
    m_contentSplitter->addWidget(m_leftSidebar);
    m_contentSplitter->addWidget(canvasContainer);
    m_contentSplitter->addWidget(markdownNotesSidebar);
    m_contentSplitter->setStretchFactor(0, 0);  // Left sidebar: fixed
    m_contentSplitter->setStretchFactor(1, 1);  // Canvas: stretches
    m_contentSplitter->setStretchFactor(2, 0);  // Right sidebar: fixed

    // Restore persisted sidebar widths
    {
        int leftW  = qBound(180, Settings::get(Option::leftSidebarWidth), 500);
        int rightW = qBound(220, Settings::get(Option::rightSidebarWidth), 600);
        m_contentSplitter->setSizes({leftW, /*canvas=*/1, rightW});
    }

    // Debounce timer for saving sidebar widths (shared for both sides)
    m_sidebarWidthSaveTimer = new QTimer(this);
    m_sidebarWidthSaveTimer->setSingleShot(true);
    m_sidebarWidthSaveTimer->setInterval(300);
    connect(m_sidebarWidthSaveTimer, &QTimer::timeout, this, [this]() {
        // Guard against persisting a stale 0 when either panel is hidden
        // (QSplitter reports width 0 for hidden children).  With two splitter
        // handles, dragging the right handle also fires splitterMoved, which
        // would otherwise clobber the left width with 0 when it's hidden.
        if (m_leftSidebar && m_leftSidebar->isVisible()) {
            Settings::set(Option::leftSidebarWidth, m_leftSidebar->width());
        }
        if (markdownNotesSidebar && markdownNotesSidebar->isVisible()) {
            Settings::set(Option::rightSidebarWidth, markdownNotesSidebar->width());
        }
    });

    connect(m_contentSplitter, &QSplitter::splitterMoved, this, [this]() {
        m_sidebarWidthSaveTimer->start();
    });

    contentLayout->addWidget(m_contentSplitter, 1);
    
    QWidget *contentWidget = new QWidget;
    contentWidget->setLayout(contentLayout);
    mainLayout->addWidget(contentWidget, 1);

    setCentralWidget(container);

    QString tempDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/temp_session";
    QDir dir(tempDir);

    // Remove all contents (but keep the directory itself)
    if (dir.exists()) {
        dir.removeRecursively();  // Careful: this wipes everything inside
    }
    QDir().mkpath(tempDir);  // Recreate clean directory

    // NOTE: Do NOT call addNewTab() here!
    // When launched from Launcher, the FAB actions (createNewPaged, createNewEdgeless, etc.)
    // explicitly call the appropriate method to create a tab.
    // When launched with a file argument, openFileInNewTab() creates the tab.
    // Auto-creating a tab here would result in an unwanted extra tab.

    // Setup single instance server
    setupSingleInstanceServer();

    // REMOVED E.1: Layout functions removed - new components handle their own layout
    
    // Now that all UI components are created, update the color palette
    // REMOVED: updateColorPalette removed - color buttons deleted
    
    // Position add tab button and floating sidebar tabs initially
    QTimer::singleShot(100, this, [this]() {
        // REMOVED: updateTabSizes call removed - tab sizing functionality deleted
        // Phase S3: positionLeftSidebarTabs() removed - using LeftSidebarContainer
        // MW2.2: Removed positionDialToolbarTab()
        
        // Phase 5.1: Initialize LayerPanel for the first tab
        // currentViewportChanged may have been emitted before m_layerPanel was ready
        DocumentViewport* vp = currentViewport();
        updateLayerPanelForViewport(vp);
        
        // Page Panel: Task 5.1: Initialize PagePanel for the first tab
        updatePagePanelForViewport(vp);
        
        // Initialize DebugOverlay with the first viewport
        if (m_debugOverlay) {
            m_debugOverlay->setViewport(vp);
        }
        applyPerfHudToViewport(vp);
    });
    
    // =========================================================================
    // Keyboard Shortcut Hub: Setup managed shortcuts
    // All shortcuts now go through ShortcutManager for customization support
    // =========================================================================
    setupManagedShortcuts();
    followView();

    // MAC.1: Establish this window as the active one immediately, so shortcuts
    // used before it is first activated already find it.
    s_activeMainWindow = this;
    Actions::instance().setApp(m_app);
}

// ============================================================================
// Keyboard Shortcut Hub: Setup and Management
// ============================================================================

// What shortcuts, menus and buttons can do that needs this window. The rest is in
// Actions, which works on the view in use.
//
// For a new action:
//   1. Register its id, key and name in ShortcutManager::registerDefaults().
//   2. Say what it does: in Actions::addAll(), or here if it needs the window.
//   3. (Optional, macOS) Add it to a menu in source/macos/MacMenuBar.cpp.
void MainWindow::provideActions()
{
    const auto provide = [this](const char* id, std::function<void()> run, std::function<bool()> isOn = {}) {
        m_app->provide(QLatin1String(id), std::move(run), std::move(isOn));
    };

    // ----- Notebooks -----
    provide("file.save", [this] { saveDocument(); });
    provide("file.save_as", [this] { saveDocumentAs(); });
    provide("file.history", [this] { showHistory(); });
    provide("file.new_paged", [this] { addNewTab(); });
    provide("file.new_edgeless", [this] { addNewEdgelessTab(); });
    provide("file.open_pdf", [this] { openPdfDocument(); });
    provide("file.open_notebook", [this] { loadFolderDocument(); });
    provide("file.export", [this] { if (m_navigationBar) emit m_navigationBar->shareClicked(); });
    provide("file.export_pdf", [this] { showExportDialog(); });
    provide("file.close_tab", [this] {
        TabManager* tabs = tabManager();
        if (DocumentViewport* view = tabs ? tabs->currentViewport() : nullptr) {
            emit tabs->tabCloseAttempted(tabs->currentIndex(), view);
        }
    });

    provide("app.settings", [this] { showSettings(); });
    provide("app.keyboard_shortcuts", [this] { showSettings(true); });

    // ----- Search: next and previous only while the bar is open -----
    provide("app.find", [this] { showPdfSearchBar(); });
    const auto find = [this](void (PdfSearchBar::*which)(const QString&, bool, bool)) {
        if (m_pdfSearchBar && m_pdfSearchBar->isVisible() && !m_pdfSearchBar->searchText().isEmpty()) {
            emit (m_pdfSearchBar->*which)(m_pdfSearchBar->searchText(), m_pdfSearchBar->caseSensitive(),
                                          m_pdfSearchBar->wholeWord());
        }
    };
    provide("app.find_next", [find] { find(&PdfSearchBar::searchNextRequested); });
    provide("app.find_prev", [find] { find(&PdfSearchBar::searchPrevRequested); });

    // ----- Pages -----
    provide("document.add_page", [this] { addPageToDocument(); });
    provide("document.insert_page", [this] { insertPageInDocument(); });
    provide("document.delete_page", [this] { deletePageInDocument(); });
    provide("navigation.go_to_page", [this] { showJumpToPageDialog(); });

    // ----- The window -----
    provide("navigation.launcher", [this] { toggleLauncher(); });
    provide("navigation.next_tab", [this] { if (TabManager* tabs = tabManager()) tabs->switchToNextTab(); });
    provide("navigation.prev_tab", [this] { if (TabManager* tabs = tabManager()) tabs->switchToPrevTab(); });
    provide("view.left_sidebar", [this] { showLeftSidebar(!m_leftSidebar->isVisible()); },
            [this] { return m_leftSidebar->isVisible(); });
    provide("view.right_sidebar", [this] {
        const bool show = !markdownNotesSidebar->isVisible();
        markdownNotesSidebar->setVisible(show);
        markdownNotesSidebarVisible = show;
        m_navigationBar->setRightSidebarChecked(show);
    }, [this] { return markdownNotesSidebar->isVisible(); });
    provide("view.auto_layout", [this] { toggleAutoLayout(); },
            [this] { return m_app->view() && m_app->view()->autoLayoutEnabled(); });
    provide("view.split_right", [this] {
        TabManager* tabs = tabManager();
        if (tabs && tabs->tabCount() > 1) {
            m_splitViewManager->splitTab(tabs->currentIndex(), m_splitViewManager->activePane());
        }
    });
    provide("view.merge_panes", [this] { if (m_splitViewManager->isSplit()) m_splitViewManager->mergePanes(); });
    provide("view.focus_left_pane", [this] { m_splitViewManager->setActivePane(SplitViewManager::Left); });
    provide("view.focus_right_pane", [this] {
        if (m_splitViewManager->isSplit()) m_splitViewManager->setActivePane(SplitViewManager::Right);
    });
    provide("view.fullscreen", [this] { toggleFullscreen(); }, [this] { return isFullScreen(); });
    provide("view.debug_overlay", [this] { toggleDebugOverlay(); },
            [this] { return m_debugOverlay && m_debugOverlay->isOverlayVisible(); });
    provide("view.perf_hud", [this] { togglePerfHud(); }, [this] { return m_perfHudEnabled; });

    // ----- Handwriting recognition: as its buttons do -----
    Ocr* ocr = m_ocr;
    provide("ocr.scan_page", [ocr] { ocr->readPage(); });
    provide("ocr.scan_all", [ocr] { ocr->readAll(); });
    provide("ocr.auto_ocr", [ocr] { ocr->setAutomatic(!ocr->isAutomatic()); }, [ocr] { return ocr->isAutomatic(); });
    provide("ocr.show_text", [ocr] { ocr->setTextShown(!ocr->isTextShown()); }, [ocr] { return ocr->isTextShown(); });
    provide("ocr.snap_grid", [ocr] { ocr->setSnapped(!ocr->isSnapped()); }, [ocr] { return ocr->isSnapped(); });

    // ----- Layers -----
    provide("layer.new", [this] { m_layerPanel->addNewLayerAction(); });
    provide("layer.toggle_visibility", [this] { m_layerPanel->toggleActiveLayerVisibility(); });
    provide("layer.select_all", [this] { m_layerPanel->toggleSelectAllLayers(); });
    provide("layer.select_top", [this] { m_layerPanel->selectTopLayer(); });
    provide("layer.select_bottom", [this] { m_layerPanel->selectBottomLayer(); });
    provide("layer.merge", [this] { m_layerPanel->mergeSelectedLayers(); });
}

void MainWindow::showLeftSidebar(bool show)
{
    m_leftSidebar->setVisible(show);
    m_navigationBar->setLeftSidebarChecked(show);
    updatePagePanelActionBarVisibility();
    // Force layout update so canvas container resizes before we
    // recalculate action bar position.
    if (centralWidget() && centralWidget()->layout()) {
        centralWidget()->layout()->invalidate();
        centralWidget()->layout()->activate();
    }
    QApplication::processEvents();
    updateActionBarPosition();
}

void MainWindow::setupManagedShortcuts()
{
    auto* sm = ShortcutManager::instance();

    provideActions();
    // An action's key only works in windows that have the action.
    Actions::instance().setApp(m_app);
    for (const QString& id : sm->allActionIds()) {
        if (Actions::instance().exists(id)) {
            addAction(sm->action(id));
        }
    }

    // ===== Escape — multi-priority dismissal =====
    //
    // Kept out of Actions because:
    //  - it doesn't appear in any menu (modal-style dismissal, not a command);
    //  - its handler walks a per-window priority list (modal -> search bar ->
    //    viewport -> launcher);
    //  - it uses Qt::WindowShortcut (the actions use
    //    Qt::ApplicationShortcut), so each window must own its own QShortcut
    //    so Escape only dismisses things in the focused window.
    //
    // onShortcutChanged() updates m_escapeShortcut's key sequence when the
    // user remaps "navigation.escape" via Settings.
    {
        QKeySequence seq = sm->keySequenceForAction("navigation.escape");
        m_escapeShortcut = new QShortcut(seq, this);
        m_escapeShortcut->setContext(Qt::WindowShortcut);
        connect(m_escapeShortcut, &QShortcut::activated, this, [this]() {
            if (QApplication::activeModalWidget()) return;
            if (m_pdfSearchBar->isVisible()) {
                hidePdfSearchBar();
                return;
            }
            if (DocumentViewport* vp = currentViewport()) {
                if (vp->handleEscapeKey()) return;
            }
            toggleLauncher();
        });
    }

#ifdef Q_OS_MACOS
    // Alternate Cmd+K binding for Settings on macOS (per QA Q3.2 Option B).
    // The primary binding (Cmd+,) lives on the registry QAction app.settings;
    // this alternate is a hand-rolled QShortcut so users with cross-platform
    // muscle memory keep the Ctrl/Cmd+K binding. Not registered with the
    // registry: it has no display name, no remap support, and intentionally
    // shadows whatever the user binds Cmd+K to elsewhere (per the QA decision).
    {
        auto* alt = new QShortcut(QKeySequence("Ctrl+K"), this);
        alt->setContext(Qt::ApplicationShortcut);
        connect(alt, &QShortcut::activated, this, [this] { showSettings(); });
    }
#endif

    connect(sm, &ShortcutManager::shortcutChanged,
            this, &MainWindow::onShortcutChanged);
}

void MainWindow::onShortcutChanged(const QString& actionId, const QString& newShortcut)
{
    if (actionId == QLatin1String("navigation.escape") && m_escapeShortcut) {
        m_escapeShortcut->setKey(QKeySequence(newShortcut));
    }
}

MainWindow::~MainWindow() {
    // ✅ FIX: Disconnect TabManager signals BEFORE Qt deletes children
    // This prevents "signal during destruction" crash where TabManager emits
    // currentViewportChanged during child deletion, triggering updateDialDisplay
    // on a partially-destroyed MainWindow.
    if (m_splitViewManager) {
        disconnect(m_splitViewManager, nullptr, this, nullptr);
    }
    
    m_app->setView(nullptr);
    
    // Note: Do NOT manually delete canvas - it's a child of canvasStack
    // Qt will automatically delete all canvases when canvasStack is destroyed
    // Manual deletion here would cause double-delete and segfault!
    
    m_ocr->quit();
    
    // Phase 3.1: LauncherWindow disconnected
    // if (sharedLauncher) {
    //     sharedLauncher->deleteLater();
    //     sharedLauncher = nullptr;
    // }
    
    // Cleanup single instance resources
    if (localServer) {
        localServer->close();
        localServer = nullptr;
    }
    
    // Use static cleanup method for consistent cleanup
    cleanupSharedResources();
}

// MW1.5: Kept as stubs - still called from many places
void MainWindow::switchPage(int pageIndex) {
    // Phase S4: Main page switching function - everything goes through here
    // pageIndex is 0-based internally
    DocumentViewport* vp = currentViewport();
    if (!vp) return;
    
    vp->scrollToPage(pageIndex);
}

void MainWindow::updateActiveScrollBarMap()
{
    if (m_splitViewManager) {
        m_splitViewManager->updateScrollBarDocumentMap(currentViewport());
    }
}

// What the window does when something happens in the view in use. Connected once:
// the signals come from whichever view that is (AppState::follow).
void MainWindow::followView()
{
    using View = DocumentViewport;

    // ----- Tools -----
    m_app->follow(&View::toolChanged, m_toolbar, &Toolbar::setCurrentTool);
    m_app->follow(&View::toolChanged, m_actionBarContainer, &ActionBarContainer::onToolChanged);
    m_app->follow(&View::straightLineModeChanged, m_toolbar, &Toolbar::setStraightLineMode);
    m_app->follow(&View::objectInsertModeChanged, m_toolbar, &Toolbar::setObjectInsertMode);
    m_app->follow(&View::objectActionModeChanged, m_objectSelectActionBar, &ObjectSelectActionBar::setActionModeState);

    // ----- Selections and the clipboard show and hide the action bars -----
    m_app->follow(&View::lassoSelectionChanged, m_actionBarContainer, &ActionBarContainer::onLassoSelectionChanged);
    // The swatch starts with what the user is drawing with
    m_app->follow(&View::lassoSelectionChanged, this, [this](bool any) { if (any) syncLassoColor(); });
    m_app->follow(&View::objectSelectionChanged, this, [this] {
        syncObjectBar();
        m_actionBarContainer->onObjectSelectionChanged(m_app->hasObjectsSelected());
    });
    m_app->follow(&View::textSelectionChanged, m_actionBarContainer, &ActionBarContainer::onTextSelectionChanged);
    m_app->follow(&View::strokeClipboardChanged, m_actionBarContainer, &ActionBarContainer::onStrokeClipboardChanged);
    m_app->follow(&View::objectClipboardChanged, m_actionBarContainer, &ActionBarContainer::onObjectClipboardChanged);

    // ----- Text -----
    m_app->follow(&View::convertOcrTextRequested, this, &MainWindow::convertOcrTextToTextBox);

    // ----- Pages -----
    m_app->follow(&View::currentPageChanged, this, [this](int page) {
        if (m_app->isPaged()) updateLayerPanelForViewport(m_app->view());
        showCurrentPage(page);
    });
    // Thumbnails follow what is drawn, erased and pasted
    m_app->follow(&View::documentModified, this, [this] {
        if (!m_app->hasObjectsSelected()) {
            m_pagePanel->invalidateThumbnail(m_app->view()->currentPageIndex());
        }
    });
    m_app->follow(&View::pageModified, m_pagePanel, &PagePanel::invalidateThumbnail);
    m_app->follow(&View::pageStructureChangedByUndo, this, [this](int focusPageIndex) {
        DocumentViewport* view = m_app->view();
        Document* doc = view->document();
        if (!doc) return;
        const int page = qBound(0, focusPageIndex, doc->pageCount() - 1);
        view->scrollToPage(page);
        notifyPageStructureChanged(doc, page);
        // Pages from another notebook can bring a PDF source with them, or take
        // it away, so the outline is made anew.
        updateOutlinePanelForDocument(doc);
        updatePdfSourceUi(view);
    });

    // ----- Notes and links -----
    m_app->follow(&View::requestOpenMarkdownNote, this, [this](const QString& noteId, const QString& linkObjectId) {
        if (!markdownNotesSidebar->isVisible()) {
            toggleMarkdownNotesSidebar();  // also triggers refreshNotesOutline
        } else {
            refreshNotesOutline();
        }
        markdownNotesSidebar->openNoteById(linkObjectId, noteId);
    });
    m_app->follow(&View::linkObjectListMayHaveChanged, this, [this] {
        if (markdownNotesSidebar->isVisible()) refreshNotesOutline();
        updateActiveScrollBarMap();
    });
    m_app->follow(&View::documentIndexed, this, [this] {
        if (markdownNotesSidebar->isVisible()) refreshNotesOutline();
    });
    // Only one link looks different, so its row is changed in place: a new tree
    // would collapse what is expanded and lose the focus.
    m_app->follow(&View::linkObjectAppearanceChanged, this,
                  [this](const QString& linkObjectId, const QString& description, const QColor& color) {
        if (markdownNotesSidebar->isVisible()) {
            markdownNotesSidebar->updateLinkObject(linkObjectId, description, color);
        }
        updateActiveScrollBarMap();
    });
    // Whether a link has any content decides about its marker
    m_app->follow(&View::linkSlotsChanged, this, [this] { updateActiveScrollBarMap(); });

    m_app->follow(&View::userWarning, this, [this](const QString& message) {
        QMessageBox::warning(this, tr("Warning"), message);
    });
    m_app->follow(&View::topBannerReserveChanged, this, &MainWindow::updatePdfSearchBarPosition);
}

void MainWindow::syncObjectBar()
{
    const auto& selected = m_app->view()->selectedObjects();
    InsertedObject* only = selected.size() == 1 ? selected.first() : nullptr;
    const auto* image = dynamic_cast<ImageObject*>(only);
    const auto* text = dynamic_cast<OcrTextObject*>(only);
    m_objectSelectActionBar->updateImageSelection(image, image && image->maintainAspectRatio);
    m_objectSelectActionBar->updateOcrLockSelection(text, text && text->ocrLocked);
    m_objectSelectActionBar->updateLinkSelection(only && only->type() == QLatin1String("link"));
}

void MainWindow::showCurrentPage(int page)
{
    Document* doc = m_app->notebook();
    if (!doc) return;
    // OUT1: the page's own source and its page there. Pages without a PDF keep
    // the last highlight.
    QString source;
    int sourcePage = -1;
    if (doc->pdfBindingForNotebookPage(page, source, sourcePage)) {
        m_leftSidebar->outlinePanel()->highlightPage(source, sourcePage);
    }
    m_pagePanel->onCurrentPageChanged(page);
    m_pagePanelActionBar->setCurrentPage(page);
    if (!doc->isEdgeless()) {
        markdownNotesSidebar->setCurrentPageInfo(page, doc->pageCount());
        markdownNotesSidebar->highlightPage(page);
    }
}

/// Another view is in use: everything around it shows what that one is like.
void MainWindow::showView(DocumentViewport* view)
{
    // End an inline session before another pane/tab becomes active. This
    // prevents two viewport-owned editors from mutating the same object.
    if (m_shownView && m_shownView != view) {
        m_shownView->commitInlineTextEdit();
    }
    m_shownView = view;
    if (!view) {
        return;
    }

    m_toolbar->setStraightLineMode(view->straightLineMode());
    m_toolbar->setObjectInsertMode(view->objectInsertMode());
    m_toolbar->setCurrentTool(view->currentTool());

    // The bar's buttons first, as the container measures them
    m_objectSelectActionBar->setActionModeState(view->objectActionMode());
    syncObjectBar();
    m_actionBarContainer->onToolChanged(view->currentTool());
    m_actionBarContainer->onLassoSelectionChanged(m_app->hasStrokesSelected());
    m_actionBarContainer->onObjectSelectionChanged(m_app->hasObjectsSelected());
    m_actionBarContainer->onTextSelectionChanged(m_app->hasTextSelected());
    m_actionBarContainer->onStrokeClipboardChanged(m_app->canPasteStrokes());
    m_actionBarContainer->onObjectClipboardChanged(m_app->canPasteObjects());

    Document* doc = view->document();
    markdownNotesSidebar->setEdgelessMode(doc && doc->isEdgeless());
    if (doc) {
        m_pagePanelActionBar->setPageCount(doc->pageCount());
        m_pagePanelActionBar->setAutoLayoutEnabled(view->autoLayoutEnabled());
        showCurrentPage(view->currentPageIndex());
    }
    if (markdownNotesSidebar->isVisible()) {
        refreshNotesOutline();
    }

    updatePdfSourceUi(view);
    updateReadOnlyUi();
    // Unconditionally: this view's banner may never have changed, while the view
    // before had one.
    updatePdfSearchBarPosition();
}

void MainWindow::useToolsOf(DocumentViewport* viewport)
{
    ToolChoice* choice = viewport ? viewport->toolChoice() : nullptr;
    disconnect(m_toolChoiceConn);
    m_toolbar->setToolChoice(choice);
    if (choice) {
        choice->makeLast();
        m_toolChoiceConn = connect(choice, &ToolChoice::changed, this, &MainWindow::syncLassoColor);
        syncLassoColor();
    }
}

void MainWindow::syncLassoColor()
{
    const DocumentViewport* vp = currentViewport();
    if (vp && vp->toolChoice() && m_lassoActionBar) {
        m_lassoActionBar->setOverrideColor(vp->toolChoice()->color(Kit::Pen));
    }
}

void MainWindow::centerViewportContent(int tabIndex) {
    // Phase 3.3: One-time horizontal centering for new tabs
    // Sets initial pan X to a negative value so content appears centered
    // when it's narrower than the viewport.
    //
    // This is called ONCE when a tab is created. User can then pan freely.
    // The DocumentViewport debug overlay will show negative pan X values.
    
    if (!tabManager()) return;
    
    DocumentViewport* viewport = tabManager()->viewportAt(tabIndex);
    if (!viewport) return;
    
    // Get content and viewport dimensions in document units
    QSizeF contentSize = viewport->totalContentSize();
    qreal zoomLevel = viewport->zoomLevel();
    
    // Guard against zero zoom
    if (zoomLevel <= 0) zoomLevel = 1.0;
    
    qreal viewportWidth = viewport->width() / zoomLevel;
    
    // Only center if content is narrower than viewport
    if (contentSize.width() < viewportWidth) {
        // Calculate the offset needed to center content
        // Negative pan X shifts content to the right (toward center)
        qreal centeringOffset = (viewportWidth - contentSize.width()) / 2.0;
        
        // Set initial pan with negative X to center horizontally
        QPointF currentPan = viewport->panOffset();
        viewport->setPanOffset(QPointF(-centeringOffset, currentPan.y()));
        /*
        qDebug() << "centerViewportContent: tabIndex=" << tabIndex
                 << "contentWidth=" << contentSize.width()
                 << "viewportWidth=" << viewportWidth
                 << "centeringOffset=" << centeringOffset
                 << "newPanX=" << -centeringOffset;
        */
    }
}

// ============================================================================
// Phase 5.1: LayerPanel Integration
// ============================================================================

void MainWindow::updateLayerPanelForViewport(DocumentViewport* viewport) {
    if (!m_layerPanel) return;
    
    if (!viewport) {
        m_layerPanel->setCurrentPage(nullptr);
        return;
    }
    
    Document* doc = viewport->document();
    if (!doc) {
        m_layerPanel->setCurrentPage(nullptr);
        return;
    }
    
    // Phase 5.6.8: Use setEdgelessDocument for edgeless mode
    if (doc->isEdgeless()) {
        // Edgeless mode: LayerPanel reads from document's manifest
        m_layerPanel->setEdgelessDocument(doc);
    } else {
        // Paged mode: LayerPanel reads from current page
        Page* page = doc->page(viewport->currentPageIndex());
        // The page may have fewer layers than its number says
        if (page && page->activeLayerIndex >= page->layerCount()) {
            page->activeLayerIndex = qMax(0, page->layerCount() - 1);
        }
        m_layerPanel->setCurrentPage(page);
    }
}

void MainWindow::updatePdfSourceUi(DocumentViewport* viewport)
{
    Document* doc = viewport ? viewport->document() : nullptr;
    if (!doc) {
        if (m_pdfSourcesAction) m_pdfSourcesAction->setVisible(false);
        return;
    }

    const QVector<PdfSourceHealth> health = doc->pdfSourceHealthSnapshot();
    int repairCount = 0;
    int affectedPages = 0;
    QString singleName;
    QStringList signatureParts;
    for (const PdfSourceHealth& source : health) {
        if (!source.requiresRepair()) continue;
        ++repairCount;
        affectedPages += source.unavailablePages;
        singleName = source.title;
        signatureParts.append(
            QStringLiteral("%1:%2:%3")
                .arg(source.sourceId)
                .arg(static_cast<int>(source.status))
                .arg(source.unavailablePages));
    }

    if (m_pdfSourcesAction) {
        m_pdfSourcesAction->setVisible(!health.isEmpty());
        m_pdfSourcesAction->setEnabled(!health.isEmpty());
        m_pdfSourcesAction->setText(repairCount > 0
            ? tr("Repair PDF Sources... (%1)").arg(repairCount)
            : tr("PDF Sources..."));
    }

    if (repairCount > 0) {
        viewport->showPdfSourceWarning(
            repairCount, affectedPages,
            repairCount == 1 ? singleName : QString(),
            signatureParts.join(QLatin1Char('|')));
    } else {
        viewport->hidePdfSourceWarning();
    }
}

void MainWindow::showPdfSourcesDialog(DocumentViewport* viewport)
{
    if (!viewport || !viewport->document()) return;
    Document* doc = viewport->document();
    const QPointer<DocumentViewport> viewportGuard(viewport);
    PdfSourcesDialog dialog(doc, this);
    connect(viewport, &QObject::destroyed, &dialog, &QDialog::reject);
    connect(&dialog, &PdfSourcesDialog::sourcesAboutToChange, m_search, &Search::forget);
    connect(&dialog, &PdfSourcesDialog::sourcesChanged, this, [this, viewportGuard, doc]() {
        if (!viewportGuard || viewportGuard->document() != doc) return;
        // Every tab/pane showing this document caches resolved PDF page refs
        // and tiles of the old sources, not only the one that opened the dialog.
        bool notifiedGuard = false;
        if (m_splitViewManager) {
            m_splitViewManager->forEachTabManager([doc, &viewportGuard, &notifiedGuard](
                                                      TabManager* tm, SplitViewManager::Pane) {
                for (int i = 0; i < tm->tabCount(); ++i) {
                    DocumentViewport* vp = tm->viewportAt(i);
                    if (vp && vp->document() == doc) {
                        vp->notifyPdfChanged();
                        notifiedGuard |= (vp == viewportGuard);
                    }
                }
            });
        }
        if (!notifiedGuard) {
            viewportGuard->notifyPdfChanged();
        }
        updateOutlinePanelForDocument(doc);
        if (m_pagePanel) m_pagePanel->invalidateAllThumbnails();
        updatePdfSourceUi(viewportGuard);
        m_search->again(viewportGuard);
    });
    dialog.exec();
    if (viewportGuard && viewportGuard->document() == doc) {
        updatePdfSourceUi(viewportGuard);
    }
}

// ============================================================================
// Combined PDF / notebook-package export dialog
// ============================================================================

void MainWindow::showExportDialog()
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    const QString dialogTitle = tr("Share Notebook");
#else
    const QString dialogTitle = tr("Export Notebook");
#endif
    
    DocumentViewport* viewport = currentViewport();
    if (!viewport) {
        QMessageBox::warning(this, dialogTitle, 
                             tr("No document is currently open."));
        return;
    }
    
    Document* doc = viewport->document();
    if (!doc) {
        QMessageBox::warning(this, dialogTitle,
                             tr("No document is currently open."));
        return;
    }
    
    // Export reads the notebook from disk, so it has to be on disk first. Naming a
    // new one also moves it, so the path is only knowable after the save.
    doc->finishSaving();
    if (AutoSave::isOn() && !doc->isReadOnly()) {
        viewport->commitInlineTextEdit();
        if ((doc->bundlePath().isEmpty() || doc->modified) && !m_documentManager->saveInPlace(doc)) {
            reportFailedSave(saveProblemText(doc->saveProblem()));
            return;
        }
    } else if (doc->bundlePath().isEmpty() || doc->modified) {
        const QString savePrompt = doc->bundlePath().isEmpty()
            ? tr("This document has not been saved yet.\n"
                 "It must be saved before it can be exported.\n\n"
                 "Would you like to save now?")
            : tr("The document has unsaved changes.\n"
                 "Please save the document before exporting.\n\n"
                 "Would you like to save now?");
        if (QMessageBox::question(this, tr("Save Document First"), savePrompt,
                                  QMessageBox::Save | QMessageBox::Cancel)
            != QMessageBox::Save) {
            return;
        }
        saveDocument();
        // Either symptom means the user cancelled the save dialog or the save failed.
        if (doc->modified || doc->bundlePath().isEmpty()) {
            return;
        }
    }
    const QString bundlePath = doc->bundlePath();
    
    BatchExportDialog dialog(QStringList{bundlePath}, this);
    if (dialog.exec() == QDialog::Accepted) {
        if (dialog.selectedFormat() == BatchExportDialog::Snbx) {
            const QString outputDir = dialog.outputDirectory();
            QString outputPath = outputDir + "/" + doc->name + ".snbx";
            int counter = 1;
            while (QFile::exists(outputPath) && counter <= 1000) {
                outputPath = outputDir + "/" + doc->name
                    + QString(" (%1).snbx").arg(counter++);
            }
            if (counter > 1000) {
                QMessageBox::warning(
                    this, dialogTitle,
                    tr("Could not find a unique filename. Please choose a different location."));
                return;
            }

            NotebookExporter::ExportOptions options;
            options.includePdf = dialog.includePdf();
            options.destPath = outputPath;

            QApplication::setOverrideCursor(Qt::WaitCursor);
            m_search->stop();
            if (!m_documentManager->finalizeSources(doc)) {
                QApplication::restoreOverrideCursor();
                QMessageBox::warning(
                    this, tr("Export Failed"),
                    tr("PDF sources could not be finalized. Repair the unavailable "
                       "sources and try again."));
                return;
            }
            const auto result = NotebookExporter::exportPackage(doc, options);
            QApplication::restoreOverrideCursor();

            if (!result.success) {
                QMessageBox::warning(this, tr("Export Failed"), result.errorMessage);
                return;
            }
#ifdef Q_OS_ANDROID
            QJniObject activity = QNativeInterface::QAndroidApplication::context();
            QJniObject::callStaticMethod<void>(
                "org/speedynote/app/ShareHelper",
                "shareFile",
                "(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/String;)V",
                activity.object<jobject>(),
                QJniObject::fromString(outputPath).object<jstring>(),
                QJniObject::fromString("application/octet-stream").object<jstring>());
#elif defined(Q_OS_IOS)
            IOSShareHelper::shareFile(
                outputPath, "application/octet-stream", tr("Share Notebook Package"));
#else
            const double sizeMb =
                static_cast<double>(result.fileSize) / (1024.0 * 1024.0);
            QMessageBox::information(
                this, tr("Export Complete"),
                tr("Notebook exported successfully.\n\nFile: %1\nSize: %2 MB")
                    .arg(QFileInfo(outputPath).fileName())
                    .arg(sizeMb, 0, 'f', 1));
#endif
            return;
        }

        // Single-file export: use direct export for immediate feedback
        // (ExportQueueManager is for batch exports from Launcher)
        QString outputDir = dialog.outputDirectory();
        QString outputPath = outputDir + "/" + doc->name + ".pdf";
        
        // Auto-rename if file exists (with safety limit to prevent infinite loop)
        if (QFile::exists(outputPath)) {
            int counter = 1;
            QString baseName = doc->name;
            const int maxAttempts = 1000;  // Safety limit
            while (QFile::exists(outputPath) && counter <= maxAttempts) {
                outputPath = outputDir + "/" + baseName + QString(" (%1).pdf").arg(counter++);
            }
            if (counter > maxAttempts) {
                QMessageBox::warning(this, dialogTitle,
                    tr("Could not find a unique filename. Please choose a different location."));
                return;
            }
        }
        
        // Build PDF export options
        PdfExportOptions options;
        options.outputPath = outputPath;
        options.pageRange = dialog.pageRange();
        options.dpi = dialog.dpi();
        options.preserveMetadata = dialog.includeMetadata();
        options.preserveOutline = dialog.includeOutline();
        options.canvasLayout = dialog.canvasLayout();
        options.sheetSize = dialog.sheetSize();
        options.annotationsOnly = dialog.annotationsOnly();
        options.darkModeBackground = dialog.darkModeBackground();
        options.darkenStrokes = dialog.darkenStrokes();
        options.skipImageMasking = Settings::get(Option::skipImageMasking);
        
        // Create exporter and export
        MuPdfExporter exporter;
        exporter.setDocument(doc);
        
        QApplication::setOverrideCursor(Qt::WaitCursor);
        PdfExportResult result = exporter.exportPdf(options);
        QApplication::restoreOverrideCursor();
        
        if (result.success) {
#ifdef Q_OS_ANDROID
            // Android: Share the exported PDF via share sheet
            QJniObject activity = QNativeInterface::QAndroidApplication::context();
            QJniObject::callStaticMethod<void>(
                "org/speedynote/app/ShareHelper",
                "shareFileWithTitle",
                "(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V",
                activity.object<jobject>(),
                QJniObject::fromString(outputPath).object<jstring>(),
                QJniObject::fromString("application/pdf").object<jstring>(),
                QJniObject::fromString(tr("Share PDF")).object<jstring>()
            );
#elif defined(Q_OS_IOS)
            IOSShareHelper::shareFile(outputPath, "application/pdf", tr("Share PDF"));
#else
            // Desktop: Show success message
            QMessageBox::information(this, tr("Export Complete"),
                                     tr("PDF exported successfully!\n\n"
                                        "Pages exported: %1\n"
                                        "File size: %2 KB")
                                     .arg(result.pagesExported)
                                     .arg(result.fileSizeBytes / 1024)
                                     + (result.note().isEmpty() ? QString()
                                                                : QStringLiteral("\n\n") + result.note()));
#endif
        } else {
            QMessageBox::warning(this, tr("Export Failed"),
                                 tr("Failed to export PDF:\n%1").arg(result.errorMessage));
        }
    }
}

// ============================================================================
// Phase E.2: OutlinePanel Update for Document
// ============================================================================

void MainWindow::updateOutlinePanelForDocument(Document* doc)
{
    // SB2: the scroll-bar document map (per-source accents + link markers)
    // depends on the same source registry / structure this refresh reflects.
    if (m_splitViewManager) {
        m_splitViewManager->updateScrollBarDocumentMap(currentViewport());
    }

    if (!m_leftSidebar) {
        return;
    }
    
    OutlinePanel* outlinePanel = m_leftSidebar->outlinePanel();
    if (!outlinePanel) {
        return;
    }

    // OUT1: aggregate the outline across every contributing PDF source (primary
    // and imported). Works with or without a primary PDF.
    if (!doc) {
        m_leftSidebar->showOutlineTab(false);
        outlinePanel->clearOutline();
        return;
    }

    QVector<PdfOutlineItem> outline = doc->aggregatedOutline();
    if (outline.isEmpty()) {
        m_leftSidebar->showOutlineTab(false);
        outlinePanel->clearOutline();
        return;
    }

    // Build the sourceId -> palette-slot map, but only when more than one source
    // contributes so single-source outlines draw no accent chip (Q13.3).
    QHash<QString, int> sourceSlots;
    const QStringList order = doc->sourceDisplayOrder();
    QSet<QString> contributing;
    std::function<void(const QVector<PdfOutlineItem>&)> collect =
        [&](const QVector<PdfOutlineItem>& items) {
            for (const PdfOutlineItem& it : items) {
                contributing.insert(it.sourceId);
                if (!it.children.isEmpty()) collect(it.children);
            }
        };
    collect(outline);
    if (contributing.size() > 1) {
        // The palette slot IS the index in sourceDisplayOrder(); use the local
        // `order` directly instead of paletteSlotForSource() (which would rebuild
        // the order list for every source).
        for (int i = 0; i < order.size(); ++i) {
            sourceSlots.insert(order[i], i);
        }
    }

    // Reuse the outline we just built; computing availability from it avoids a
    // second (uncached) TOC parse of every PDF source.
    outlinePanel->setOutline(outline, sourceSlots, computeUnavailableOutlinePages(doc, outline));
    m_leftSidebar->showOutlineTab(true);
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "OUT1: Loaded aggregated outline with" << outline.size()
             << "top-level items from" << contributing.size() << "source(s)";
#endif
}

QSet<QString> MainWindow::computeUnavailableOutlinePages(Document* doc) const
{
    if (!doc) {
        return {};
    }
    return computeUnavailableOutlinePages(doc, doc->aggregatedOutline());
}

QSet<QString> MainWindow::computeUnavailableOutlinePages(Document* doc,
                                                         const QVector<PdfOutlineItem>& outline) const
{
    // OUT1: an outline entry is "unavailable" (greyed/inert) when its target
    // (sourceId, ORIGINAL page) is no longer present in the notebook. Keys are
    // OutlinePanel::keyFor(sourceId, originalPage).
    QSet<QString> unavailable;
    if (!doc || outline.isEmpty()) {
        return unavailable;
    }

    std::function<void(const QVector<PdfOutlineItem>&)> walk =
        [&](const QVector<PdfOutlineItem>& items) {
            for (const PdfOutlineItem& item : items) {
                if (item.targetPage >= 0 &&
                    doc->notebookPageIndexForSourcePage(item.sourceId, item.targetPage) < 0) {
                    unavailable.insert(OutlinePanel::keyFor(item.sourceId, item.targetPage));
                }
                if (!item.children.isEmpty()) {
                    walk(item.children);
                }
            }
        };
    walk(outline);
    return unavailable;
}

void MainWindow::refreshOutlineAvailability(Document* doc)
{
    if (!m_leftSidebar) {
        return;
    }
    OutlinePanel* outlinePanel = m_leftSidebar->outlinePanel();
    if (!outlinePanel || !outlinePanel->hasOutline()) {
        return;
    }
    outlinePanel->updateAvailability(computeUnavailableOutlinePages(doc));
}

// ============================================================================
// Page Panel: Task 5.1: Update PagePanel for Viewport
// ============================================================================

void MainWindow::updatePagePanelForViewport(DocumentViewport* viewport)
{
    if (!m_leftSidebar) {
        return;
    }
    
    PagePanel* pagePanel = m_leftSidebar->pagePanel();
    if (!pagePanel) {
        return;
    }
    
    // Case 1: No viewport or no document
    if (!viewport || !viewport->document()) {
        m_leftSidebar->showPagesTab(false);
        pagePanel->setDocument(nullptr);
        updatePagePanelActionBarVisibility();  // Task 5.4: Hide action bar
        return;
    }
    
    Document* doc = viewport->document();
    
    // Case 2: Edgeless document - hide Pages tab
    if (doc->isEdgeless()) {
        m_leftSidebar->showPagesTab(false);
        pagePanel->setDocument(nullptr);
        updatePagePanelActionBarVisibility();  // Task 5.4: Hide action bar
        return;
    }
    
    // Case 3: Paged document - show Pages tab
    pagePanel->setDocument(doc);
    pagePanel->setCurrentPageIndex(viewport->currentPageIndex());
    m_leftSidebar->showPagesTab(true);
    
    // Task 5.4: Update action bar visibility when viewport changes
    updatePagePanelActionBarVisibility();
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Page Panel: Updated for document with" << doc->pageCount() << "pages";
#endif
}

// ============================================================================
// Helper: Notify PagePanel and ActionBar after page structure change
// ============================================================================

void MainWindow::notifyPageStructureChanged(Document* doc, int currentPage)
{
    // Update PagePanel thumbnail model
    if (m_pagePanel) {
        m_pagePanel->onPageCountChanged();
    }
    
    // The page it shows may be gone, or have another index
    if (m_layerPanel && m_app->isPaged() && m_app->notebook() == doc) {
        m_layerPanel->setCurrentPage(doc->page(m_app->page()));
    }
    
    // Update action bar page count and optionally current page
    if (m_pagePanelActionBar && doc) {
        m_pagePanelActionBar->setPageCount(doc->pageCount());
        if (currentPage >= 0) {
            m_pagePanelActionBar->setCurrentPage(currentPage);
        }
    }

    // SB2: page add/remove/reorder shifts accent runs and marker positions.
    if (m_splitViewManager) {
        m_splitViewManager->updateScrollBarDocumentMap(currentViewport());
    }
}

// ============================================================================
// Helper: Save new document with dialog prompt (Android-aware)
// ============================================================================

void MainWindow::reportFailedSave(const QString& text)
{
    // Whoever called it off knows
    if (!m_documentManager->wasSaveCancelled()) {
        QMessageBox::critical(this, tr("Save Error"), text);
    }
}

QString MainWindow::saveProblemText(Document::SaveProblem problem)
{
    switch (problem) {
    case Document::SaveProblem::None:
        return {};
    case Document::SaveProblem::NoSpace:
        return tr("Not saved: the disk is full.");
    case Document::SaveProblem::FolderGone:
        return tr("Not saved: the notebook's folder isn't there any more.");
    case Document::SaveProblem::NoPermission:
        return tr("Not saved: SpeedyNote may not write to the notebook's folder.");
    case Document::SaveProblem::NoOldCopy:
        return tr("Not saved: the copy for SpeedyNote 1.x could not be made.");
    case Document::SaveProblem::Other:
        break;
    }
    return tr("Not saved: the files could not be written.");
}

bool MainWindow::saveBeforeClosing(Document* doc, QVector<Document*>* discarded,
                                   const std::function<void()>& show)
{
    doc->finishSaving();
    const bool unsaved = m_documentManager->hasUnsavedChanges(doc);
    const bool unnamed = m_documentManager->isUnnamed(doc);
    const auto discard = [&] {
        if (discarded) {
            discarded->append(doc);
        } else {
            m_documentManager->discardChanges(doc);
        }
        return true;
    };
    if (doc->isReadOnly() || (unnamed && doc->isBlank())) {
        return true;
    }
    if (!AutoSave::isOn()) {
        if (unsaved || m_documentManager->isOnlyTemporary(doc)) {
            if (show) show();
            const auto reply = QMessageBox::question(
                this, tr("Save Changes?"),
                tr("\"%1\" has unsaved changes. Do you want to save before closing?").arg(doc->displayName()),
                QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
            if (reply == QMessageBox::Discard) {
                return discard();
            }
            if (reply != QMessageBox::Save) {
                return false;
            }
            if (unnamed) {
                if (!saveNewDocumentWithDialog(doc)) {
                    return false;
                }
            } else if (!m_documentManager->saveDocument(doc)) {
                reportFailedSave(saveProblemText(doc->saveProblem()));
                return false;
            }
        }
    } else if (unsaved && !m_documentManager->saveInPlace(doc)) {
        if (show) show();
        QMessageBox box(QMessageBox::Warning, tr("Not Saved"),
                        saveProblemText(doc->saveProblem()), QMessageBox::Cancel, this);
        box.setInformativeText(tr("If you close \"%1\" now, the changes since the last save are lost.")
                                   .arg(doc->displayName()));
        QPushButton* elsewhere = box.addButton(tr("Save As..."), QMessageBox::AcceptRole);
        QPushButton* lose = box.addButton(tr("Close Without Saving"), QMessageBox::DestructiveRole);
        box.setDefaultButton(elsewhere);
        box.exec();
        if (box.clickedButton() == lose) {
            return discard();
        }
        if (box.clickedButton() != elsewhere || !saveNewDocumentWithDialog(doc)) {
            return false;
        }
    }
    // Pages of other PDFs become part of the notebook, so that it can be passed on
    if (!m_documentManager->documentPath(doc).isEmpty()) {
        m_search->stop();
        if (!m_documentManager->finalizeSources(doc)) {
            if (show) show();
            QMessageBox::critical(this, tr("Save Error"),
                tr("PDF sources could not be finalized. Repair the unavailable sources before closing."));
            return false;
        }
    }
    return true;
}

void MainWindow::updateReadOnlyUi()
{
    const bool readOnly = m_app->isReadOnly();
    if (m_toolbar) m_toolbar->setEnabled(!readOnly);
    if (m_layerPanel) m_layerPanel->setEnabled(!readOnly);
    if (markdownNotesSidebar) markdownNotesSidebar->setEnabled(!readOnly);
    if (m_pagePanelActionBar) m_pagePanelActionBar->setEnabled(!readOnly);
}

QString MainWindow::askWhereToSave(QWidget* parent, const QString& title, const QString& defaultName)
{
    QString filePath;
    
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    // Android/iOS: Save to app-private storage using touch-friendly dialog
    QString notebooksDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/notebooks";
    QDir().mkpath(notebooksDir);
    
    bool ok;
    QString docName = SaveDocumentDialog::getDocumentName(parent, title, defaultName, &ok);
    
    if (!ok || docName.isEmpty()) {
        return {};
    }
    
    filePath = notebooksDir + "/" + docName + ".snb";
    
    // Check if file exists and ask for overwrite confirmation
    if (QDir(filePath).exists()) {
        if (QMessageBox::question(parent, tr("Overwrite?"),
                tr("A document named '%1' already exists.\nDo you want to replace it?").arg(docName),
                QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes) {
            return {};
        }
    }
#else
    // Desktop: Use standard file dialog
    QString lastSaveDir = Settings::folder(Option::lastSaveFolder, QString());
    if (lastSaveDir.isEmpty()) {
#ifdef Q_OS_HARMONY
        // Not QDir::homePath(): see HarmonyEnvironment::writableDocumentsRoot().
        // It resolves to /storage/Users/<user> here, which is listable but not
        // writable unless the user granted the Documents permission, so it would
        // offer a default path that then fails to save.
        lastSaveDir = HarmonyEnvironment::writableDocumentsRoot();
#else
        lastSaveDir = QDir::homePath();
#endif
    }
    QString defaultPath = lastSaveDir + "/" + defaultName + ".snb";
    
    filePath = QFileDialog::getSaveFileName(
        parent,
        title,
        defaultPath,
        tr("SpeedyNote Bundle (*.snb)"),
        nullptr,
        bundleDialogOptions()
    );
    
    if (filePath.isEmpty()) {
        return {};
    }
    
    Settings::set(Option::lastSaveFolder, QFileInfo(filePath).absolutePath());
#endif
    
    // Ensure .snb extension
    if (!filePath.endsWith(".snb", Qt::CaseInsensitive)) {
        filePath += ".snb";
    }
    return filePath;
}

bool MainWindow::saveNewDocumentWithDialog(Document* doc)
{
    // Single source of truth for "Save As" functionality
    // Works correctly on both Android (app-private storage) and desktop (file dialog)
    
    if (!doc || !m_documentManager) {
        return false;
    }
    
    if (doc->readOnly() == Document::ReadOnly::NewerVersion) {
        QMessageBox::information(this, tr("Read Only"),
            tr("This notebook needs a newer version of SpeedyNote. A copy saved by this version would lose something."));
        return false;
    }
    
    bool isEdgeless = doc->isEdgeless();
    QString defaultName = doc->name.isEmpty() 
        ? (isEdgeless ? tr("Untitled Canvas") : tr("Untitled Document"))
        : doc->name;
    
    const QString filePath = askWhereToSave(this, isEdgeless ? tr("Save Canvas") : tr("Save Document"), defaultName);
    if (filePath.isEmpty()) {
        return false;  // User cancelled
    }
    
    // Update document name from file name
    QFileInfo fileInfo(filePath);
    doc->name = fileInfo.baseName();
    
    // Save using DocumentManager
    if (!m_documentManager->saveDocumentAs(doc, filePath)) {
        reportFailedSave(tr("Failed to save document to:\n%1").arg(filePath));
        return false;
    }
    
    // Phase P.4.6: Save thumbnail to NotebookLibrary
    {
        QPixmap thumbnail;
        if (isEdgeless) {
            thumbnail = renderEdgelessThumbnail(doc);
        } else if (doc->pageCount() > 0) {
            thumbnail = m_pagePanel ? m_pagePanel->thumbnailForPage(0) : QPixmap();
            if (thumbnail.isNull()) {
                // THREAD SAFETY FIX: Cancel any background thumbnail rendering before
                // accessing Document::page() directly. Background renders also call
                // Document::page() which modifies m_loadedPages without synchronization.
                if (m_pagePanel) {
                    m_pagePanel->cancelPendingRenders();
                }
                thumbnail = renderPage0Thumbnail(doc);
            }
        }
        if (!thumbnail.isNull()) {
            NotebookLibrary::instance()->saveThumbnail(filePath, thumbnail);
        }
    }
    
    // Register with NotebookLibrary
    NotebookLibrary::instance()->addToRecent(filePath);
    
#ifdef SPEEDYNOTE_DEBUG
    if (isEdgeless) {
        qDebug() << "saveNewDocumentWithDialog: Saved edgeless canvas to" << filePath;
    } else {
        qDebug() << "saveNewDocumentWithDialog: Saved" << doc->pageCount() << "pages to" << filePath;
    }
#endif
    
    return true;
}

// ============================================================================
// Phase doc-1: Document Operations
// ============================================================================

void MainWindow::saveDocument()
{
    // Phase doc-1.1: Save current document to file
    // Uses DocumentManager for proper document handling
    // All documents (paged and edgeless) are saved as .snb bundles
    // - If document has existing path: save in-place (no dialog)
    // - If new document: show Save As dialog
    
    if (!m_documentManager || !tabManager()) {
        #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "saveDocument: DocumentManager or TabManager not initialized";
        #endif
        return;
    }
    DocumentViewport* viewport = m_app->view();
    if (!viewport) {
        QMessageBox::warning(this, tr("Save Document"), 
            tr("No document is open."));
        return;
    }

    Document* doc = viewport->document();
    if (!doc) {
        QMessageBox::warning(this, tr("Save Document"), 
            tr("No document is open."));
                return;
            }
            
    viewport->commitInlineTextEdit();
    bool isEdgeless = doc->isEdgeless();
    
    QString existingPath = m_documentManager->documentPath(doc);
            
    // Sync position before saving (for restoring position on reload)
    syncDocumentPosition(doc, viewport);
            
    if (doc->isReadOnly()) {
        if (saveNewDocumentWithDialog(doc)) {
            tabManager()->setTabTitle(tabManager()->currentIndex(), doc->displayName());
        }
        return;
    }
    if (!m_documentManager->isUnnamed(doc)) {
        // ✅ Document was previously saved to permanent location - save in-place
        if (!m_documentManager->saveDocument(doc)) {
            reportFailedSave(tr("Failed to save document to:\n%1").arg(existingPath));
        return;
    }

        // Update tab title (clear modified flag)
        int currentIndex = tabManager()->currentIndex();
        if (currentIndex >= 0) {
            tabManager()->markTabModified(currentIndex, false);
        }
        
        // Phase P.4.6: Save thumbnail to NotebookLibrary
        {
            QPixmap thumbnail;
            if (isEdgeless) {
                thumbnail = renderEdgelessThumbnail(doc);
            } else if (doc->pageCount() > 0) {
                thumbnail = m_pagePanel ? m_pagePanel->thumbnailForPage(0) : QPixmap();
                if (thumbnail.isNull()) {
                    // THREAD SAFETY FIX: Cancel any background thumbnail rendering before
                    // accessing Document::page() directly. Background renders also call
                    // Document::page() which modifies m_loadedPages without synchronization.
                    if (m_pagePanel) {
                        m_pagePanel->cancelPendingRenders();
                    }
                    thumbnail = renderPage0Thumbnail(doc);
                }
            }
            if (!thumbnail.isNull()) {
                NotebookLibrary::instance()->saveThumbnail(existingPath, thumbnail);
            }
        }
        
        if (isEdgeless) {
#ifdef SPEEDYNOTE_DEBUG
            qDebug() << "saveDocument: Saved edgeless canvas with" 
                     << doc->tileIndexCount() << "tiles to" << existingPath;
#endif
        } else {
#ifdef SPEEDYNOTE_DEBUG
            qDebug() << "saveDocument: Saved" << doc->pageCount() << "pages to" << existingPath;
#endif
        }
                return;
            }
            
    // ✅ It has no name yet - use unified save dialog
    if (!saveNewDocumentWithDialog(doc)) {
        return;  // User cancelled or save failed
    }
    
    // Update tab title; NavigationBar + window title follow via the
    // currentTabDisplayChanged signal emitted by setTabTitle/markTabModified.
    int currentIndex = tabManager()->currentIndex();
    if (currentIndex >= 0) {
        tabManager()->setTabTitle(currentIndex, doc->name);
        tabManager()->markTabModified(currentIndex, false);
    }
}

// MAC.3: "Save As..." entry point. Always prompts for a new path even if the
// document already has one. Reuses saveNewDocumentWithDialog() which is the
// single source of truth for the file dialog + DocumentManager::saveDocumentAs
// pipeline.
//
// Mirrors saveDocument()'s post-save flow (sync position before save; refresh
// tab title + clear modified marker after success). NavigationBar filename
// and OS window title follow automatically via the currentTabDisplayChanged
// signal emitted by setTabTitle / markTabModified.
void MainWindow::saveDocumentAs()
{
    if (!m_documentManager || !tabManager()) {
        return;
    }
    DocumentViewport* vp = m_app->view();
    Document* doc = m_app->notebook();
    if (!doc) return;
    vp->commitInlineTextEdit();

    // Sync viewport position into the document model before save so the .snb
    // captures the user's current page / canvas position (matches saveDocument).
    syncDocumentPosition(doc, vp);

    if (!saveNewDocumentWithDialog(doc)) {
        return;  // User cancelled or save failed; saveNewDocumentWithDialog already reported errors.
    }

    // Post-save UI refresh — saveNewDocumentWithDialog has updated doc->name
    // to the chosen file's basename. Propagating it to the tab fires
    // currentTabDisplayChanged, which drives the nav-bar + window title.
    int currentIndex = tabManager()->currentIndex();
    if (currentIndex >= 0) {
        tabManager()->setTabTitle(currentIndex, doc->name);
        tabManager()->markTabModified(currentIndex, false);
    }
}

void MainWindow::loadDocument()
{
    // Phase doc-1.2: Load document from JSON file via file dialog
    // Uses DocumentManager for proper document ownership
    
    if (!m_documentManager || !tabManager()) {
        qWarning() << "loadDocument: DocumentManager or TabManager not initialized";
                return;
            }
    
    QString filePath;
    
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    // BUG-A002 Fix: On Android/iOS, show list of saved documents from app-private storage.
    // QFileDialog returns content:// URIs which don't work for .snb bundles (directories).
    QString notebooksDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/notebooks";
    QDir dir(notebooksDir);
    
    // Get list of .snb bundles (they are directories)
    QStringList notebooks = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    
    // Filter to only include .snb directories
    QStringList snbNotebooks;
    for (const QString& name : notebooks) {
        if (name.endsWith(".snb", Qt::CaseInsensitive)) {
            snbNotebooks << name;
        }
    }
    
    if (snbNotebooks.isEmpty()) {
        QMessageBox::information(this, tr("No Documents"),
            tr("No saved documents found.\n\nDocuments are saved to:\n%1").arg(notebooksDir));
        return;
    }
    
    // Show selection dialog
    bool ok;
    QString selected = QInputDialog::getItem(this, tr("Open Document"),
        tr("Select a document:"), snbNotebooks, 0, false, &ok);
    
    if (!ok || selected.isEmpty()) {
        return; // User cancelled
    }
    
    filePath = notebooksDir + "/" + selected;
#else
    // Open file dialog for file selection
    // Phase O1.7.6: Unified .snb bundle format
    QString lastOpenDir = Settings::folder(Option::lastOpenFolder, QString());
    if (lastOpenDir.isEmpty()) {
#ifdef Q_OS_HARMONY
        lastOpenDir = HarmonyEnvironment::writableDocumentsRoot();
#else
        lastOpenDir = QDir::homePath();
#endif
    }
    
    QString filter = tr("SpeedyNote Files (*.snb *.pdf);;SpeedyNote Bundle (*.snb);;PDF Documents (*.pdf);;All Files (*)");
    filePath = QFileDialog::getOpenFileName(
        this,
        tr("Open Document"),
        lastOpenDir,
        filter,
        nullptr,
        bundleDialogOptions()
    );
    
    if (filePath.isEmpty()) {
        // User cancelled
        return;
    }
    
    Settings::set(Option::lastOpenFolder, QFileInfo(filePath).absolutePath());
#endif
    
    // Use DocumentManager to load the document (handles ownership, PDF reloading, etc.)
    Document* doc = m_documentManager->loadDocument(filePath);
    if (!doc) {
        QMessageBox::critical(this, tr("Load Error"),
            tr("Failed to load document from:\n%1").arg(filePath));
        return;
    }
    
    // Get document name from file if not set
    if (doc->name.isEmpty()) {
        QFileInfo fileInfo(filePath);
        doc->name = fileInfo.baseName();
        }
        
    // Create new tab with the loaded document
    int tabIndex = tabManager()->createTab(doc, doc->displayName());
    
    if (tabIndex >= 0) {
        // Center the viewport content
        centerViewportContent(tabIndex);
        
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "loadDocument: Loaded" << doc->pageCount() << "pages from" << filePath;
#endif
    }
}

bool MainWindow::appendPageToViewport(DocumentViewport* viewport)
{
    if (!viewport) {
        return false;
    }
    Document* doc = viewport->document();
    if (!doc) {
        return false;
    }

    if (!viewport->session()->appendPage()) {
        return false;
    }
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "appendPageToViewport: Added page" << doc->pageCount()
             << "to document" << doc->name;
#endif

    // The page panel is bound to the active document, so it is only this
    // document's panel when this viewport is the active one.
    if (viewport == currentViewport()) {
        notifyPageStructureChanged(doc);
    }

    // The scroll bar's page map gained a row. Targeted at this viewport so it
    // refreshes even when it sits in the inactive pane.
    if (m_splitViewManager) {
        m_splitViewManager->updateScrollBarDocumentMap(viewport);
    }

    // No outline work, unlike a cross-document import: a blank appended page
    // introduces no PDF source and makes no absent outline target reachable.
    return true;
}

void MainWindow::addPageToDocument()
{
    // Phase doc-1.0: Add new page at end of document (Ctrl+Shift+A)
    if (!tabManager()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "addPageToDocument: No tab manager";
#endif
        return;
    }
    appendPageToViewport(tabManager()->currentViewport());
}

void MainWindow::handleAddPageRequest()
{
    // The button lives on a specific viewport, which in split view need not be
    // the active one, so the request is resolved from the sender rather than
    // from the active pane.
    appendPageToViewport(qobject_cast<DocumentViewport*>(sender()));
}

void MainWindow::insertPageInDocument()
{
    // Phase 3: Insert new page after current page
    // Works for both PDF and non-PDF documents (inserted page has no PDF background)
    
    if (!tabManager()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "insertPageInDocument: No tab manager";
#endif
        return;
        }
    
    DocumentViewport* viewport = tabManager()->currentViewport();
    if (!viewport) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "insertPageInDocument: No current viewport";
#endif
        return;
    }
    
    Document* doc = viewport->document();
    if (!doc) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "insertPageInDocument: No document in viewport";
#endif
        return;
    }

    // Get current page index and insert after it
    int currentPageIndex = viewport->currentPageIndex();
    int insertIndex = currentPageIndex + 1;
    
    // Insert page after current
    if (viewport->session()->insertPage(insertIndex)) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "insertPageInDocument: Inserted page at" << insertIndex
                 << "in document" << doc->name << "(now" << doc->pageCount() << "pages)";
#endif
        
        // Update PagePanel and action bar
        notifyPageStructureChanged(doc);
    }
}

void MainWindow::deletePageInDocument()
{
    // Phase 3B: Delete current page
    // - Non-PDF pages: delete entirely
    // - PDF pages: blocked (use external tool to modify PDF)
    
    if (!tabManager()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "deletePageInDocument: No tab manager";
#endif
        return;
    }

    DocumentViewport* viewport = tabManager()->currentViewport();
    if (!viewport) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "deletePageInDocument: No current viewport";
#endif
        return;
    }
    
    Document* doc = viewport->document();
    if (!doc) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "deletePageInDocument: No document in viewport";
#endif
        return;
                }
    
    // Guard 1: Cannot delete the last page
    if (doc->pageCount() <= 1) {
        QMessageBox::information(this, tr("Cannot Delete"),
            tr("Cannot delete the last remaining page."));
        return;
    }
    
    int currentPageIndex = viewport->currentPageIndex();
    Page* page = doc->page(currentPageIndex);
    if (!page) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "deletePageInDocument: Invalid page index" << currentPageIndex;
#endif
        return;
    }
    
    // Plan A2: PDF pages can now be deleted (undo-only safety net; one Ctrl+Z
    // restores the page). The single-PDF-era guard has been removed.
    (void)page;

    // Delete the page through the viewport so the deletion is undoable.
    if (!viewport->deletePagesWithUndo({currentPageIndex})) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "deletePageInDocument: Failed to delete page" << currentPageIndex;
#endif
        return;
    }
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "deletePageInDocument: Deleted page at" << currentPageIndex
             << "in document" << doc->name << "(now" << doc->pageCount() << "pages)";
#endif
    
    // Navigate to appropriate page (stay at same index or go to last page)
    int newPage = qMin(currentPageIndex, doc->pageCount() - 1);
    viewport->scrollToPage(newPage);
        
    // Update PagePanel and action bar
    notifyPageStructureChanged(doc, newPage);

    // Re-grey any outline entries whose PDF target page was just deleted.
    refreshOutlineAvailability(doc);
}

#ifdef SPEEDYNOTE_DEBUG
void MainWindow::importPagesFromOtherDocDebug()
{
    DocumentViewport* destVp = currentViewport();
    if (!destVp || !destVp->document()) {
        QMessageBox::information(this, tr("Page Import (Debug)"),
                                 tr("No document is open in the active pane."));
        return;
    }
    Document* destDoc = destVp->document();

    Document* srcDoc = nullptr;
    DocumentViewport* srcVp = nullptr;

    if (m_splitViewManager) {
        // Prefer the inactive split-pane viewport when split.
        if (DocumentViewport* inactive = m_splitViewManager->inactiveViewport()) {
            if (inactive->document() && inactive->document() != destDoc) {
                srcVp = inactive;
                srcDoc = inactive->document();
            }
        }
        // Otherwise scan all tabs in both panes for a different open document.
        if (!srcDoc) {
            m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
                if (srcDoc) {
                    return;
                }
                for (int i = 0; i < tm->tabCount(); ++i) {
                    DocumentViewport* vp = tm->viewportAt(i);
                    if (vp && vp->document() && vp->document() != destDoc) {
                        srcVp = vp;
                        srcDoc = vp->document();
                        return;
                    }
                }
            });
        }
    }

    if (!srcDoc || !srcVp) {
        QMessageBox::information(this, tr("Page Import (Debug)"),
                                 tr("Open a second document in another tab or split pane to import from."));
        return;
    }

    // Import the source's current page plus the next page (when present) to
    // exercise grouped multi-page undo in one action.
    QStringList srcUuids;
    const int srcPage = srcVp->currentPageIndex();
    if (srcPage >= 0 && srcPage < srcDoc->pageCount()) {
        srcUuids.append(srcDoc->pageUuidAt(srcPage));
        if (srcPage + 1 < srcDoc->pageCount()) {
            srcUuids.append(srcDoc->pageUuidAt(srcPage + 1));
        }
    }
    if (srcUuids.isEmpty()) {
        QMessageBox::information(this, tr("Page Import (Debug)"),
                                 tr("Source document has no pages to import."));
        return;
    }

    const int destIndex = qMin(destVp->currentPageIndex() + 1, destDoc->pageCount());

    if (!destVp->importPagesWithUndo(srcDoc, srcUuids, destIndex)) {
        QMessageBox::warning(this, tr("Page Import (Debug)"),
                             tr("Import failed."));
    }
}
#endif

void MainWindow::copyPagesToOtherDocument(const QList<int>& srcRows)
{
    if (srcRows.isEmpty()) {
        return;
    }

    DocumentViewport* srcVp = currentViewport();
    Document* srcDoc = srcVp ? srcVp->document() : nullptr;
    if (!srcVp || !srcDoc) {
        return;
    }

    // Resolve selected page indices to stable UUIDs (indices are momentary).
    QStringList srcUuids;
    for (int row : srcRows) {
        const QString uuid = srcDoc->pageUuidAt(row);
        if (!uuid.isEmpty()) {
            srcUuids.append(uuid);
        }
    }
    if (srcUuids.isEmpty()) {
        return;
    }

    // Enumerate every other open, paged document across both panes.
    struct Candidate {
        DocumentViewport* vp = nullptr;
        Document* doc = nullptr;
    };
    QVector<Candidate> candidates;
    QHash<QString, int> nameCounts;  // for disambiguating duplicate names
    if (m_splitViewManager) {
        m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
            for (int i = 0; i < tm->tabCount(); ++i) {
                DocumentViewport* vp = tm->viewportAt(i);
                Document* doc = vp ? vp->document() : nullptr;
                if (!doc || doc == srcDoc || doc->isEdgeless()) {
                    continue;
                }
                candidates.append({vp, doc});
                nameCounts[doc->displayName()]++;
            }
        });
    }

    if (candidates.isEmpty()) {
        QMessageBox::information(this, tr("Copy Pages"),
            tr("Open another document in a tab or split pane to copy pages into it."));
        return;
    }

    // Build display labels; disambiguate duplicate names with the bundle folder.
    QList<CopyPagesToDocDialog::DestEntry> entries;
    entries.reserve(candidates.size());
    for (const Candidate& c : candidates) {
        QString label = c.doc->displayName();
        if (nameCounts.value(label) > 1) {
            const QString folder = QFileInfo(c.doc->bundlePath()).fileName();
            if (!folder.isEmpty()) {
                label = tr("%1 (%2)").arg(label, folder);
            }
        }
        entries.append({label, c.doc->pageCount()});
    }

    CopyPagesToDocDialog dialog(entries, srcUuids.size(), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    const int chosen = dialog.selectedDocIndex();
    if (chosen < 0 || chosen >= candidates.size()) {
        return;
    }
    const Candidate& dest = candidates[chosen];
    const int destIndex = qBound(0, dialog.insertIndex(), dest.doc->pageCount());

    if (!dest.vp->importPagesWithUndo(srcDoc, srcUuids, destIndex)) {
        QMessageBox::warning(this, tr("Copy Pages"),
                             tr("Failed to copy the selected pages."));
        return;
    }

    // The destination is a different (non-active) viewport, so the
    // pageStructureChangedByUndo handler (wired only to the active viewport)
    // does not run. Refresh the destination manually.
    refreshDestinationAfterImport(dest.vp, destIndex);

    QMessageBox::information(this, tr("Copy Pages"),
        tr("Copied %n page(s) to \"%1\".", "", srcUuids.size())
            .arg(dest.doc->displayName()));
}

// ============================================================================
// Plan D2: cross-document page-transfer drag-and-drop
// ============================================================================

void MainWindow::connectPerViewportSignals(DocumentViewport* vp)
{
    if (!vp) {
        return;
    }
    // Idempotent: safe to call for viewports that are already wired.
    connect(vp, &DocumentViewport::pageTransferDropped,
            this, &MainWindow::handlePageTransferDrop,
            Qt::UniqueConnection);
    connect(vp, &DocumentViewport::addPageRequested,
            this, &MainWindow::handleAddPageRequest,
            Qt::UniqueConnection);
}

void MainWindow::refreshDestinationAfterImport(DocumentViewport* destVp, int destIndex)
{
    if (!destVp) {
        return;
    }
    Document* destDoc = destVp->document();
    if (!destDoc) {
        return;
    }

    destVp->scrollToPage(qBound(0, destIndex, qMax(0, destDoc->pageCount() - 1)));
    // OUT1: a cross-document import can add a new PDF source, so fully rebuild the
    // outline (new source roots appear) when the destination owns the panel;
    // otherwise a tab/viewport switch rebuilds it on activation.
    if (m_app->notebook() == destDoc) {
        updateOutlinePanelForDocument(destDoc);
    } else {
        refreshOutlineAvailability(destDoc);
    }

    // If the destination happens to be the active viewport, also refresh the
    // shared page panel (bound to the active document).
    if (destVp == currentViewport()) {
        notifyPageStructureChanged(destDoc, destVp->currentPageIndex());
    }

    // SB2: an import can add a PDF source and pages, changing accents/markers.
    // Target destVp explicitly so the map refreshes even when the destination
    // lives in the inactive pane.
    if (m_splitViewManager) {
        m_splitViewManager->updateScrollBarDocumentMap(destVp);
    }
}

void MainWindow::handlePageTransferDrop(const QString& srcToken,
                                        const QStringList& srcUuids, int destIndex)
{
    DocumentViewport* destVp = qobject_cast<DocumentViewport*>(sender());
    if (!destVp || !destVp->document() || srcUuids.isEmpty()) {
        return;
    }
    Document* destDoc = destVp->document();

    // Resolve the source token to a live open Document via its sessionId().
    Document* srcDoc = nullptr;
    if (m_splitViewManager) {
        m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
            if (srcDoc) {
                return;
            }
            for (int i = 0; i < tm->tabCount(); ++i) {
                DocumentViewport* vp = tm->viewportAt(i);
                Document* doc = vp ? vp->document() : nullptr;
                if (doc && doc->sessionId() == srcToken) {
                    srcDoc = doc;
                    return;
                }
            }
        });
    }

    // Guard: source no longer open, or same-document drop (defensive).
    if (!srcDoc || srcDoc == destDoc) {
        return;
    }

    const int clampedIndex = qBound(0, destIndex, destDoc->pageCount());
    if (!destVp->importPagesWithUndo(srcDoc, srcUuids, clampedIndex)) {
        return;
    }

    refreshDestinationAfterImport(destVp, clampedIndex);
}

void MainWindow::addPagesFromPdf(const QString& filePath,
                                 DocumentViewport* targetViewport)
{
    DocumentViewport* destination = targetViewport ? targetViewport : currentViewport();
    if (!destination || !destination->document()
        || destination->document()->isEdgeless()) {
        return;
    }
    const QPointer<DocumentViewport> destinationGuard(destination);
    Document* const destinationDocument = destination->document();

    QString pdfPath = filePath;
    if (pdfPath.isEmpty()) {
#ifdef Q_OS_ANDROID
        pdfPath = PdfPickerAndroid::pickPdfFile();
#elif defined(Q_OS_IOS)
        const QPointer<MainWindow> windowGuard(this);
        const QPointer<DocumentViewport> destinationGuard(destination);
        PdfPickerIOS::pickPdfFile([windowGuard, destinationGuard](const QString& picked) {
            if (windowGuard && destinationGuard && !picked.isEmpty()) {
                windowGuard->addPagesFromPdf(picked, destinationGuard);
            }
        });
        return;
#else
        const QString startDir = Settings::folder(Option::lastOpenFolder, QDir::homePath());
        pdfPath = QFileDialog::getOpenFileName(
            this, tr("Add Pages from PDF"), startDir,
            tr("PDF Files (*.pdf);;All Files (*)"));
        if (!pdfPath.isEmpty()) {
            Settings::set(Option::lastOpenFolder, QFileInfo(pdfPath).absolutePath());
        }
#ifdef Q_OS_HARMONY
        pdfPath = HarmonyPdfImport::ensureReachable(pdfPath);
#endif
#endif
    }
    if (pdfPath.isEmpty()) return;
    if (!destinationGuard || destinationGuard->document() != destinationDocument) return;

    std::unique_ptr<Document> source =
        Document::createForPdf(QFileInfo(pdfPath).completeBaseName(), pdfPath);
    if (!source || !source->isPdfLoaded() || source->pdfPageCount() <= 0) {
        QMessageBox::critical(
            this, tr("PDF Error"),
            tr("The selected PDF could not be opened:\n%1").arg(pdfPath));
        return;
    }

    PageRangeSelectDialog rangeDialog(
        source->pageCount(), this, tr("Add Pages from PDF"),
        QFileInfo(pdfPath).fileName(), QStringLiteral("all"));
    if (rangeDialog.exec() != QDialog::Accepted) return;
    if (!destinationGuard || destinationGuard->document() != destinationDocument) return;
    destination = destinationGuard.data();

    QStringList sourceUuids;
    for (int index : rangeDialog.selectedIndices()) {
        const QString uuid = source->pageUuidAt(index);
        if (!uuid.isEmpty()) sourceUuids.append(uuid);
    }
    if (sourceUuids.isEmpty()) return;

    const int insertIndex = qBound(
        0, destination->currentPageIndex() + 1,
        destinationDocument->pageCount());
    m_search->forget();
    if (!destination->importPagesWithUndo(source.get(), sourceUuids, insertIndex)) {
        QMessageBox::warning(
            this, tr("PDF Import"),
            tr("The selected PDF pages could not be added to this document."));
        m_search->again(destination);
        return;
    }

    refreshDestinationAfterImport(destination, insertIndex);
    destination->scrollToPage(insertIndex);
    updatePdfSourceUi(destination);
    if (currentViewport() != destination) {
        updatePdfSourceUi(currentViewport());
    }
    m_search->again(destination);
}

void MainWindow::openPdfDocument(const QString &filePath)
{
    // Phase doc-1.4: Open PDF file and create PDF-backed document
    // Uses DocumentManager for proper document ownership

    if (!m_documentManager || !tabManager()) {
        qWarning() << "openPdfDocument: DocumentManager or TabManager not initialized";
        return;
    }

    QString pdfPath = filePath;

    // If no file path provided, open file dialog for PDF selection
    if (pdfPath.isEmpty()) {
#ifdef Q_OS_ANDROID
        // BUG-A003: Use shared Android PDF picker that handles SAF permissions properly.
        // See source/android/PdfPickerAndroid.cpp for implementation.
        pdfPath = PdfPickerAndroid::pickPdfFile();
        
        if (pdfPath.isEmpty()) {
            // User cancelled or error
            return;
        }
#elif defined(Q_OS_IOS)
        // Async: UIDocumentPickerViewController is a remote VC whose result
        // is delivered via XPC — cannot be received in a nested QEventLoop.
        // Re-call openPdfDocument(path) once the user has picked a file.
        const QPointer<MainWindow> windowGuard(this);
        PdfPickerIOS::pickPdfFile([windowGuard](const QString& picked) {
            if (windowGuard && !picked.isEmpty()) {
                windowGuard->openPdfDocument(picked);
            }
        });
        return;
#else
        const QString lastPdfDir = Settings::folder(Option::lastOpenFolder, QDir::homePath());
        
        QString filter = tr("PDF Files (*.pdf);;All Files (*)");
        pdfPath = QFileDialog::getOpenFileName(
            this,
            tr("Open PDF"),
            lastPdfDir,
            filter
        );

        if (pdfPath.isEmpty()) {
            // User cancelled
            return;
        }
        
        Settings::set(Option::lastOpenFolder, QFileInfo(pdfPath).absolutePath());

#ifdef Q_OS_HARMONY
        // The picker's grant dies with the process, so a path from outside the
        // sandbox has to be copied in before the notebook records it.
        pdfPath = HarmonyPdfImport::ensureReachable(pdfPath);
#endif
#endif
    }
    
    // Use DocumentManager to load the PDF
    // DocumentManager::loadDocument() handles .pdf extension:
    // - Calls Document::createForPdf(baseName, path)
    // - Takes ownership of the document
    // - Adds to recent documents
    Document* doc = m_documentManager->loadDocument(pdfPath);
    if (!doc) {
        QMessageBox::critical(this, tr("PDF Error"),
            tr("Failed to open PDF file:\n%1").arg(pdfPath));
        return;
    }
    
    // Create new tab with the PDF document
    int tabIndex = tabManager()->createTab(doc, doc->displayName());
    
    if (tabIndex >= 0) {
        // Note: zoomToWidth() is called automatically by DocumentViewport::setDocument()
        // for new paged documents, which also handles horizontal centering.
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "openPdfDocument: Loaded PDF with" << doc->pageCount() 
                 << "pages from" << filePath;
#endif
    } else {
        qWarning() << "openPdfDocument: Failed to create tab for document";
    }
}

        
void MainWindow::forceUIRefresh() {
    setWindowState(Qt::WindowNoState);  // Restore first
    setWindowState(Qt::WindowMaximized);  // Maximize again
}

// REMOVED MW7.3: loadPdf function removed - old PDF loading function




    
void MainWindow::addNewTab() {
    // Phase 3.1.1: Simplified addNewTab using DocumentManager and TabManager
    if (!tabManager() || !m_documentManager) {
        qWarning() << "addNewTab: TabManager or DocumentManager not initialized";
        return;
    }
    
    // Create a new blank document
    Document* doc = m_documentManager->createDocument();
    if (!doc) {
        qWarning() << "addNewTab: Failed to create document";
        return;
    }
    
    // Apply default page size and background settings from user preferences
    {
        const Settings::Paper paper = Settings::paper(isDarkMode());
        const QSizeF defaultPageSize = paper.size;
        Page::BackgroundType defaultStyle = static_cast<Page::BackgroundType>(
            paper.type);
        
        // Update document defaults for future pages
        doc->defaultPageSize = defaultPageSize;
        doc->defaultBackgroundType = defaultStyle;
        doc->defaultBackgroundColor = paper.color;
        doc->defaultGridColor = paper.gridColor;
        doc->defaultGridSpacing = paper.gridSpacing;
        doc->defaultLineSpacing = paper.lineSpacing;
        
        // Also apply to the first page (already created by Document::createNew).
        // Use setPageSize() so both the Page object AND the layout metadata
        // (used by pageSizeAt() / viewport layout) are updated together.
        if (doc->pageCount() > 0) {
            doc->setPageSize(0, defaultPageSize);
            Page* firstPage = doc->page(0);
            if (firstPage) {
                firstPage->backgroundType = defaultStyle;
                firstPage->backgroundColor = paper.color;
                firstPage->gridColor = paper.gridColor;
                firstPage->gridSpacing = paper.gridSpacing;
                firstPage->lineSpacing = paper.lineSpacing;
            }
        }
    }
    
    // Create a new tab with DocumentViewport
    QString tabTitle = doc->displayName();
    int tabIndex = tabManager()->createTab(doc, tabTitle);
    
    // Note: zoomToWidth() is called automatically by DocumentViewport::setDocument()
    // for new paged documents, which also handles horizontal centering.
}

void MainWindow::addNewEdgelessTab()
{
    // Phase E7: Create a new edgeless (infinite canvas) document
    if (!tabManager() || !m_documentManager) {
        qWarning() << "addNewEdgelessTab: TabManager or DocumentManager not initialized";
        return;
    }
    
    // Create a new edgeless document
    Document* doc = m_documentManager->createEdgelessDocument();
    if (!doc) {
        qWarning() << "addNewEdgelessTab: Failed to create edgeless document";
        return;
    }
    
    // Apply default background settings from user preferences (dark-mode-aware defaults)
    // Default: Grid with 32px spacing (32 divides evenly into 1024px tiles)
    {
        const Settings::Paper paper = Settings::paper(isDarkMode());
        Page::BackgroundType defaultStyle = static_cast<Page::BackgroundType>(
            paper.type);
        
        // Update document defaults for tiles
        doc->defaultBackgroundType = defaultStyle;
        doc->defaultBackgroundColor = paper.color;
        doc->defaultGridColor = paper.gridColor;
        doc->defaultGridSpacing = paper.gridSpacing;
        doc->defaultLineSpacing = paper.lineSpacing;
    }
    
    // Create a new tab with DocumentViewport
    QString tabTitle = doc->displayName();
    int tabIndex = tabManager()->createTab(doc, tabTitle);
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Created new edgeless tab at index" << tabIndex << "with document:" << tabTitle;
#endif
    
    // For edgeless, center on origin (0,0)
    QTimer::singleShot(0, this, [this, tabIndex]() {
        if (tabManager()) {
            DocumentViewport* viewport = tabManager()->viewportAt(tabIndex);
            if (viewport) {
                // Center on origin - start with a small negative pan so origin is visible
                viewport->setPanOffset(QPointF(-100, -100));
            }
        }
    });
    
    // REMOVED MW7.2: updateDialDisplay removed - dial functionality deleted
}

void MainWindow::loadFolderDocument()
{
    // ==========================================================================
    // UI ENTRY POINT: Shows directory dialog, then delegates to openFileInNewTab
    // ==========================================================================
    // This function ONLY handles the UI dialog. All actual document loading
    // and setup is done by openFileInNewTab() - the single source of truth.
    //
    // Uses directory selection because .snb is a folder, not a single file.
    // TODO: Replace with unified file picker when .snb becomes a single file.
    // ==========================================================================
    
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    // On Android/iOS, just use the regular loadDocument() which shows a list dialog
    loadDocument();
    return;
#endif
    
    // Show directory dialog to select .snb bundle folder
    const QString lastBundleDir = Settings::folder(Option::lastOpenFolder, QDir::homePath());
    
    QString bundlePath = QFileDialog::getExistingDirectory(
        this,
        tr("Open SpeedyNote Bundle (.snb folder)"),
        lastBundleDir,
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks
    );
    
    if (bundlePath.isEmpty()) {
        // User cancelled
        return;
    }
    
    Settings::set(Option::lastOpenFolder, QFileInfo(bundlePath).absolutePath());
    
    if (!NotebookFile::exists(bundlePath)) {
        QMessageBox::critical(this, tr("Load Error"),
            tr("This folder is not a SpeedyNote notebook:\n%1").arg(bundlePath));
        return;
    }
    
    // Delegate to the single implementation
    openFileInNewTab(bundlePath);
}



void MainWindow::removeTabAt(int index) {
    // Phase 3.1.2: Use TabManager to remove tabs
    // Note: Document cleanup happens via tabCloseRequested signal handler (ML-1 fix)
    if (tabManager()) {
        tabManager()->closeTab(index);
    }
}

// Phase 3.1.4: New accessor for DocumentViewport
DocumentViewport* MainWindow::currentViewport() const {
    return m_splitViewManager ? m_splitViewManager->activeViewport() : nullptr;
}

// MAC.1: track the most recently focused MainWindow for action dispatch.
QPointer<MainWindow> MainWindow::s_activeMainWindow;

MainWindow* MainWindow::activeMainWindow() {
    return s_activeMainWindow.data();
}

void MainWindow::focusInEvent(QFocusEvent *event) {
    s_activeMainWindow = this;
    QMainWindow::focusInEvent(event);
}

void MainWindow::changeEvent(QEvent *event) {
    // focusInEvent only fires when the MainWindow itself is the focus widget,
    // which it hardly ever is. Without this, shortcuts and the menu bar of macOS
    // would stay with the window that was used before.
    if (event->type() == QEvent::ActivationChange && isActiveWindow()) {
        s_activeMainWindow = this;
        Actions::instance().setApp(m_app);
    }

    // Keep the nav bar's fullscreen toggle in sync with the actual window
    // state. Without this, exiting fullscreen via the macOS green traffic
    // light (or any other OS-level mechanism) leaves the toolbar button stuck
    // in its previous checked state. setFullscreenChecked() is signal-blocked
    // internally, so this won't recurse into toggleFullscreen().
    if (event->type() == QEvent::WindowStateChange && m_navigationBar) {
        m_navigationBar->setFullscreenChecked(isFullScreen());
    }
    QMainWindow::changeEvent(event);
}

int MainWindow::tabCount() const {
    return m_splitViewManager ? m_splitViewManager->totalTabCount() : 0;
}

void MainWindow::switchToTabIndex(int index) {
    if (tabManager() && index >= 0 && index < tabManager()->tabCount()) {
        TabBar* bar = (m_splitViewManager->activePane() == SplitViewManager::Left)
            ? m_splitViewManager->leftTabBar()
            : m_splitViewManager->rightTabBar();
        if (bar) bar->setCurrentIndex(index);
    }
}


void MainWindow::toggleFullscreen() {
    bool goingFullscreen = !isFullScreen();
    if (goingFullscreen) {
        showFullScreen();
    } else {
        showNormal();
    }
    if (m_navigationBar) {
        m_navigationBar->setFullscreenChecked(goingFullscreen);
    }
}

void MainWindow::showJumpToPageDialog() {
    DocumentViewport* vp = currentViewport();
    if (!vp || !vp->document()) return;
    
    // Edgeless documents have only one infinite canvas - no pages to jump to
    if (vp->document()->isEdgeless()) {
        return;
    }
    
    int currentPage = vp->currentPageIndex() + 1;
    int maxPage = vp->document()->pageCount();
    
    bool ok;
    int newPage = QInputDialog::getInt(this, tr("Jump to Page"), tr("Enter Page Number:"), 
                                       currentPage, 1, maxPage, 1, &ok);
    if (ok) {
        // Convert 1-based user input to 0-based index for switchPage()
        switchPage(newPage - 1);
    }
}




bool MainWindow::eventFilter(QObject *obj, QEvent *event) {
#ifdef Q_OS_LINUX
    // Palm rejection: catch tablet proximity events at application level.
    // These fire once when stylus enters/leaves the tablet's detection range.
    if (event->type() == QEvent::TabletEnterProximity) {
        onStylusProximityEnter();
        return false;  // Don't consume - let DocumentViewport handle it too
    }
    if (event->type() == QEvent::TabletLeaveProximity) {
        onStylusProximityLeave();
        return false;  // Don't consume
    }
#endif

    // Handle IME focus events for text input widgets
    QLineEdit *lineEdit = qobject_cast<QLineEdit*>(obj);
    if (lineEdit) {
        if (event->type() == QEvent::FocusIn) {
            // Ensure IME is enabled when text field gets focus
            lineEdit->setAttribute(Qt::WA_InputMethodEnabled, true);
            QInputMethod *inputMethod = QGuiApplication::inputMethod();
            if (inputMethod) {
                inputMethod->show();
            }
        }
        else if (event->type() == QEvent::FocusOut) {
            // Keep IME available but reset state
            QInputMethod *inputMethod = QGuiApplication::inputMethod();
            if (inputMethod) {
                inputMethod->reset();
            }
        }
    }

    // Handle resize events for canvas container
    // BUG-AB-001/UI-001 FIX: Use m_canvasContainer directly instead of m_viewportStack->parentWidget()
    // The event filter was installed on m_canvasContainer, so compare with that directly
    if (obj == m_canvasContainer && event->type() == QEvent::Resize) {
        updateScrollbarPositions();  // SB1: repositions the action bar + PDF search bar
        return false; // Let the event propagate
    }

    return QObject::eventFilter(obj, event);
}


// Static method to update Qt application palette based on Windows dark mode
void MainWindow::updateApplicationPalette() {
#ifdef Q_OS_WIN
    // Detect if Windows is in dark mode
    QSettings settings("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 
                       QSettings::NativeFormat);
    int appsUseLightTheme = settings.value("AppsUseLightTheme", 1).toInt();
    bool isDarkMode = (appsUseLightTheme == 0);
    
    if (isDarkMode) {
        // Switch to Fusion style on Windows for proper dark mode support
        // The default Windows style doesn't respect custom palettes properly
        QApplication::setStyle("Fusion");
        
        // Create a comprehensive dark palette for Qt widgets
        QPalette darkPalette;
        
        // Base colors
        QColor darkGray(53, 53, 53);
        QColor gray(128, 128, 128);
        QColor black(25, 25, 25);
        QColor blue("#316882");  // SpeedyNote default teal accent
        QColor lightGray(180, 180, 180);
        
        // Window colors (main background)
        darkPalette.setColor(QPalette::Window, QColor(45, 45, 45));
        darkPalette.setColor(QPalette::WindowText, Qt::white);
        
        // Base (text input background) colors
        darkPalette.setColor(QPalette::Base, QColor(35, 35, 35));
        darkPalette.setColor(QPalette::AlternateBase, darkGray);
        darkPalette.setColor(QPalette::Text, Qt::white);
        
        // Tooltip colors
        darkPalette.setColor(QPalette::ToolTipBase, QColor(60, 60, 60));
        darkPalette.setColor(QPalette::ToolTipText, Qt::white);
        
        // Button colors (critical for dialogs)
        darkPalette.setColor(QPalette::Button, darkGray);
        darkPalette.setColor(QPalette::ButtonText, Qt::white);
        
        // 3D effects and borders (critical for proper widget rendering)
        darkPalette.setColor(QPalette::Light, QColor(80, 80, 80));
        darkPalette.setColor(QPalette::Midlight, QColor(65, 65, 65));
        darkPalette.setColor(QPalette::Dark, QColor(35, 35, 35));
        darkPalette.setColor(QPalette::Mid, QColor(50, 50, 50));
        darkPalette.setColor(QPalette::Shadow, QColor(20, 20, 20));
        
        // Bright text
        darkPalette.setColor(QPalette::BrightText, Qt::red);
        
        // Link colors
        darkPalette.setColor(QPalette::Link, blue);
        darkPalette.setColor(QPalette::LinkVisited, QColor(blue).lighter());
        
        // Highlight colors (selection)
        darkPalette.setColor(QPalette::Highlight, blue);
        darkPalette.setColor(QPalette::HighlightedText, Qt::white);
        
        // Placeholder text (for line edits, spin boxes, etc.)
        darkPalette.setColor(QPalette::PlaceholderText, gray);
        
        // Disabled colors (all color groups)
        darkPalette.setColor(QPalette::Disabled, QPalette::WindowText, gray);
        darkPalette.setColor(QPalette::Disabled, QPalette::Text, gray);
        darkPalette.setColor(QPalette::Disabled, QPalette::ButtonText, gray);
        darkPalette.setColor(QPalette::Disabled, QPalette::Base, QColor(50, 50, 50));
        darkPalette.setColor(QPalette::Disabled, QPalette::Button, QColor(50, 50, 50));
        darkPalette.setColor(QPalette::Disabled, QPalette::Highlight, QColor(80, 80, 80));
        
        QApplication::setPalette(darkPalette);
    } else {
        // Use default Windows style and palette for light mode
        QApplication::setStyle("windowsvista");
        QApplication::setPalette(QPalette());
    }
#endif
    // On Linux, don't override palette - desktop environment handles it
}

// to support dark mode icon switching.
bool MainWindow::isDarkMode() {
#ifdef Q_OS_WIN
    // On Windows, read the registry to detect dark mode
    // This works on Windows 10 1809+ and Windows 11
    QSettings settings("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 
                       QSettings::NativeFormat);
    
    // AppsUseLightTheme: 0 = dark mode, 1 = light mode
    // If the key doesn't exist (older Windows), default to light mode
    int appsUseLightTheme = settings.value("AppsUseLightTheme", 1).toInt();
    return (appsUseLightTheme == 0);
#elif defined(Q_OS_ANDROID)
    // On Android, query the system via JNI
    // Calls SpeedyNoteActivity.isDarkMode() which checks Configuration.UI_MODE_NIGHT_MASK
    // callStaticMethod<jboolean> returns the primitive directly, not a QJniObject
    return QJniObject::callStaticMethod<jboolean>(
        "org/speedynote/app/SpeedyNoteActivity",
        "isDarkMode",
        "()Z"
    );
#elif defined(Q_OS_IOS)
    return IOSPlatformHelper::isDarkMode();
#elif defined(Q_OS_MACOS)
    // Ask AppKit rather than the palette: nothing forces a palette on macOS
    // (updateApplicationPalette and applyWindowsPalette are both Windows-only),
    // so the heuristic below only reports dark if the Qt build in use happens to
    // pick up the system appearance.
    return MacPlatformHelper::isDarkMode();
#else
    // On Linux and other platforms, use palette-based detection
    QColor bg = palette().color(QPalette::Window);
    return bg.lightness() < 128;  // Lightness scale: 0 (black) - 255 (white)
#endif
}

QColor MainWindow::getDefaultPenColor() {
    return isDarkMode() ? Qt::white : Qt::black;
}

bool MainWindow::resolvePdfDarkMode(Document* doc) const {
    if (doc && doc->pdfInvertDarkOverride >= 0)
        return doc->pdfInvertDarkOverride == 1;
    return Settings::get(Option::pdfDarkMode);
}

bool MainWindow::resolvePdfInvertIncludeImages(Document* doc) const {
    if (doc && doc->pdfInvertIncludeImagesOverride >= 0)
        return doc->pdfInvertIncludeImagesOverride == 1;
    return Settings::get(Option::skipImageMasking);
}

/// @p only: for one notebook, or if null for all
void MainWindow::refreshPdfDisplaySettingsForDocument(Document* only) {
    m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
        for (int i = 0; i < tm->tabCount(); ++i) {
            DocumentViewport* vp = tm->viewportAt(i);
            if (vp && vp->document() && (!only || vp->document() == only)) {
                vp->setPdfDarkModeEnabled(resolvePdfDarkMode(vp->document()));
                vp->setSkipImageMasking(resolvePdfInvertIncludeImages(vp->document()));
                vp->update();
            }
        }
    });
    // Keep the current-document thumbnails in sync when it's the active doc.
    // setPdfDarkMode only updates the renderer flag, so invalidate the cache to
    // force a re-render (otherwise thumbnails keep the old inversion until they
    // happen to regenerate).
    Document* shown = m_app->notebook();
    if (m_pagePanel && shown && (!only || shown == only)) {
        m_pagePanel->setPdfDarkMode(isDarkMode() && resolvePdfDarkMode(shown));
        m_pagePanel->invalidateAllThumbnails();
    }
}

QColor MainWindow::getAccentColor() const {
    if (Settings::get(Option::useCustomAccentColor)) {
        const QColor color(Settings::get(Option::customAccentColor));
        return color.isValid() ? color : QColor(Option::customAccentColor.fallback);
    }
    
    QPalette palette = QGuiApplication::palette();
    QColor systemHighlight = palette.highlight().color();
    
#if defined(Q_OS_ANDROID) || (defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID))
    // Qt's generic fallback Highlight is #0078d7 (Windows 10's blue), used when
    // the platform provides no real accent color (lightweight Linux DEs, Android).
    // Replace with SpeedyNote's own light/dark defaults.
    static const QColor qtFallbackBlue(0, 120, 215);
    if (systemHighlight == qtFallbackBlue) {
        QColor bg = palette.color(QPalette::Window);
        return (bg.lightness() < 128) ? QColor("#316882") : QColor("#cffff5");
    }
#endif
    
    return systemHighlight;
}

void MainWindow::applyBackgroundSettings(Page::BackgroundType type, const QColor& bgColor,
                                         const QColor& gridColor, int gridSpacing, int lineSpacing) {
    // Apply to current document
    DocumentViewport* viewport = currentViewport();
    if (!viewport) {
        return;
    }
    
    Document* doc = viewport->document();
    if (!doc) {
        return;
    }
    
    // Shows up if it takes longer. Modal: nothing else may change the notebook meanwhile.
    QProgressDialog dialog(tr("Changing the background of all pages..."), QString(), 0, 0, this);
    dialog.setWindowModality(Qt::ApplicationModal);
    dialog.setMinimumDuration(700);
    viewport->session()->setPaperOfAllPages(
        {type, bgColor, gridColor, gridSpacing, lineSpacing}, [&dialog](int done, int total) {
            dialog.setMaximum(total);
            dialog.setValue(done);
        });
    dialog.reset();

    // Refresh page panel thumbnails so they reflect the new colours
    if (m_pagePanel) {
        m_pagePanel->invalidateAllThumbnails();
    }
}

void MainWindow::updateTheme() {
    // Update control bar background color to match tab list brightness
    QColor accentColor = getAccentColor();
    bool darkMode = isDarkMode();
    
    // Phase A: Update NavigationBar theme
    if (m_navigationBar) {
        m_navigationBar->updateTheme(darkMode, accentColor);
    }
    
    // Phase B: Update Toolbar theme
    if (m_toolbar) {
        m_toolbar->updateTheme(darkMode);
    }
    
    // Phase SV: SplitViewManager handles theming for all tab bars (current + future)
    if (m_splitViewManager) {
        m_splitViewManager->updateTheme(darkMode, accentColor);
    }
    
    // Update all DocumentViewports across both panes (resolve per-document
    // PDF display overrides; falls back to global QSettings).
    if (m_splitViewManager) {
        m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
            for (int i = 0; i < tm->tabCount(); ++i) {
                if (DocumentViewport* vp = tm->viewportAt(i)) {
                    vp->setDarkMode(darkMode);
                    vp->setPdfDarkModeEnabled(resolvePdfDarkMode(vp->document()));
                    vp->setSkipImageMasking(resolvePdfInvertIncludeImages(vp->document()));
                }
            }
        });
    }
    
    m_ocr->setDark(darkMode);

    // Sync thumbnail renderer dark mode state (respect the current document's
    // PDF inversion override).
    if (m_pagePanel) {
        DocumentViewport* vp = currentViewport();
        bool pdfDarkMode = darkMode && resolvePdfDarkMode(vp ? vp->document() : nullptr);
        m_pagePanel->setPdfDarkMode(pdfDarkMode);
    }
    
    // REMOVED MW5.1: controlBar styling removed - replaced by NavigationBar and Toolbar
    
    // Unified gray colors: dark #2a2e32/#3a3e42/#4d4d4d, light #F5F5F5/#E8E8E8/#D0D0D0
    QString tabBgColor = darkMode ? "#2a2e32" : "#F5F5F5";
    QString tabHoverColor = darkMode ? "#3a3e42" : "#E8E8E8";
    QString tabBorderColor = darkMode ? "#4d4d4d" : "#D0D0D0";
    
    // MW2.2: Removed dial toolbar styling
    
    // Phase S3: Floating sidebar tab styling removed - using LeftSidebarContainer
    // Update left sidebar container theme
    if (m_leftSidebar) {
        m_leftSidebar->updateTheme(darkMode);
    }
    
    // Style the resizable sidebar splitter handle
    if (m_contentSplitter) {
        QString handleColor = darkMode ? "#4d4d4d" : "#D0D0D0";
        m_contentSplitter->setStyleSheet(QString(
            "QSplitter::handle:horizontal {"
            "  background-color: %1;"
            "  width: 3px;"
            "}"
        ).arg(handleColor));
    }
    
    // Update ActionBarContainer theme
    if (m_actionBarContainer) {
        m_actionBarContainer->setDarkMode(darkMode);
    }

    // Phase M.8: propagate theme into the right-hand markdown notes sidebar
    // (and through it to NotesTreePanel + NotesTreeDelegate).  Done last so
    // any stylesheet that depends on the global palette sees the final state.
    if (markdownNotesSidebar) {
        markdownNotesSidebar->setDarkMode(darkMode);
    }
}
    
TouchGestureMode MainWindow::getTouchGestureMode() const {
    return touchGestureMode;
}

void MainWindow::setTouchGestureMode(TouchGestureMode mode) {
    touchGestureMode = mode;
    
#ifdef Q_OS_LINUX
    // If user explicitly sets Disabled, palm rejection override is no longer needed.
    // If user changes to a non-Disabled mode while palm rejection is active (stylus in
    // proximity), save the preference but keep viewport at Disabled - the restore timer
    // will apply the new preference when the stylus leaves.
    if (m_palmRejectionActive) {
        if (mode == TouchGestureMode::Disabled) {
            // User disabled touch manually - clear palm rejection state entirely
            m_palmRejectionTimer->stop();
            m_palmRejectionActive = false;
        }
        // For non-Disabled modes: save preference (done below), but skip viewport
        // update to keep palm rejection override in effect.
    }
#endif
    
    // TG.6: Apply touch gesture mode to current DocumentViewport
    if (DocumentViewport* vp = currentViewport()) {
#ifdef Q_OS_LINUX
        // Don't override palm rejection - viewport stays Disabled until stylus leaves
        if (m_palmRejectionActive) {
            vp->setTouchGestureMode(TouchGestureMode::Disabled);
        } else
#endif
        vp->setTouchGestureMode(mode);
    }
    
    // Sync toolbar button state (prevents button from being out of sync after settings load)
    if (m_toolbar) {
        m_toolbar->setTouchGestureMode(static_cast<int>(mode));
    }
    
    // TODO: Apply to all viewports when TabManager supports iteration
    // For now, each new viewport gets the mode applied in openDocumentInNewTab()
    
    Settings::set(Option::touchGestureMode, static_cast<int>(mode));
}

void MainWindow::cycleTouchGestureMode() {
    // Cycle: Disabled -> YAxisOnly -> Full -> Disabled
    switch (touchGestureMode) {
        case TouchGestureMode::Disabled:
            setTouchGestureMode(TouchGestureMode::YAxisOnly);
            break;
        case TouchGestureMode::YAxisOnly:
            setTouchGestureMode(TouchGestureMode::Full);
            break;
        case TouchGestureMode::Full:
            setTouchGestureMode(TouchGestureMode::Disabled);
            break;
    }
}

void MainWindow::loadUserSettings() {
    touchGestureMode = static_cast<TouchGestureMode>(Settings::get(Option::touchGestureMode));
    setTouchGestureMode(touchGestureMode);
    
    const auto follow = [this](const auto& setting, auto apply) {
        Settings::instance().onChange(setting, this, apply);
    };
#ifdef Q_OS_LINUX
    const auto readPalmRejection = [this] {
        m_palmRejectionDelayMs = Settings::get(Option::palmRejectionDelayMs);
        m_palmRejectionEnabled = Settings::get(Option::palmRejection);
        if (!m_palmRejectionEnabled && m_palmRejectionActive) {
            m_palmRejectionTimer->stop();
            m_palmRejectionActive = false;
            if (DocumentViewport* view = m_app->view()) {
                view->setTouchGestureMode(touchGestureMode);
            }
        }
    };
    readPalmRejection();
    follow(Option::palmRejection, readPalmRejection);
    follow(Option::palmRejectionDelayMs, readPalmRejection);
#endif
    follow(Option::useCustomAccentColor, [this] { updateTheme(); });
    follow(Option::customAccentColor, [this] { updateTheme(); });
    follow(Option::pdfDarkMode, [this] { refreshPdfDisplaySettingsForDocument(nullptr); });
    follow(Option::skipImageMasking, [this] { refreshPdfDisplaySettingsForDocument(nullptr); });
    // The search bar makes room for a scroll bar at the top.
    follow(Option::scrollBarHorizontalEdge, [this] { updatePdfSearchBarPosition(); });

    updateTheme();
}

void MainWindow::showSettings(bool shortcuts)
{
    ControlPanelDialog dialog(m_ocr, m_app->view(), this);
    connect(&dialog, &ControlPanelDialog::paperChanged, this, [this](const Settings::Paper& paper) {
        applyBackgroundSettings(static_cast<Page::BackgroundType>(paper.type), paper.color, paper.gridColor,
                                paper.gridSpacing, paper.lineSpacing);
    });
    if (shortcuts) {
        dialog.switchToKeyboardShortcutsTab();
    }
    dialog.exec();
}

// ==================== Palm Rejection (Linux Only) ====================

#ifdef Q_OS_LINUX
void MainWindow::onStylusProximityEnter() {
    if (!m_palmRejectionEnabled) return;
    
    // Only affect active touch gesture modes (YAxisOnly and Full)
    if (touchGestureMode == TouchGestureMode::Disabled) return;
    
    // Cancel any pending restore (stylus came back before delay elapsed)
    m_palmRejectionTimer->stop();
    m_palmRejectionActive = true;
    
    // Directly disable touch on current viewport without changing the user's setting.
    // touchGestureMode remains unchanged so toolbar/settings stay correct.
    if (DocumentViewport* vp = currentViewport()) {
        vp->setTouchGestureMode(TouchGestureMode::Disabled);
    }
}

void MainWindow::onStylusProximityLeave() {
    if (!m_palmRejectionEnabled || !m_palmRejectionActive) return;
    
    // Start delay timer - touch gestures will be restored when it fires.
    // This delay prevents accidental palm touches immediately after lifting the stylus.
    m_palmRejectionTimer->start(m_palmRejectionDelayMs);
}
#endif

void MainWindow::wheelEvent(QWheelEvent *event) {
    // MW2.2: Forward to base class - dial wheel handling removed
    QMainWindow::wheelEvent(event);
}

// ==================== Floating overlay positioning ====================

void MainWindow::updateScrollbarPositions() {
    // SB1: The overlay scroll bars are now per-pane children of the viewport
    // stacks (owned by SplitViewManager), so this method only repositions the
    // remaining floating overlays that share the canvas container: the action
    // bar and the PDF search bar. The name is kept for its existing callers
    // (canvasContainer resize + initial layout).
    updateActionBarPosition();
    updatePdfSearchBarPosition();
}

// =========================================================================
// Subtoolbar Signal Wiring
// =========================================================================

void MainWindow::connectSubToolbarSignals()
{
    // Also when only the active pane changes (safety net in case tab IDs ever
    // collide, though globally unique IDs from Fix 3 prevent that).
    connect(m_splitViewManager, &SplitViewManager::activeViewportChanged, this, [this](DocumentViewport* vp) {
        int newTabId = tabManager() ? tabManager()->currentTabId() : -1;
        int newPaneId = m_splitViewManager ? static_cast<int>(m_splitViewManager->activePane()) : 0;
        bool paneChanged = (newPaneId != m_previousPaneId);

        if (newTabId != m_previousTabId || paneChanged) {
            useToolsOf(vp);
            if (vp) {
                ToolType currentTool = vp->currentTool();
                m_toolbar->setObjectInsertMode(vp->objectInsertMode());
                if (m_objectSelectActionBar)
                    m_objectSelectActionBar->setActionModeState(vp->objectActionMode());
                m_toolbar->setCurrentTool(currentTool);
            }
            m_previousTabId = newTabId;
            m_previousPaneId = newPaneId;
        }
    });

    // Buttons for the first viewport
    QTimer::singleShot(0, this, [this]() {
        if (DocumentViewport* vp = currentViewport()) {
            useToolsOf(vp);
            m_toolbar->setObjectInsertMode(vp->objectInsertMode());
            m_toolbar->setCurrentTool(vp->currentTool());
            if (m_objectSelectActionBar)
                m_objectSelectActionBar->setActionModeState(vp->objectActionMode());
        }
    });

}

void MainWindow::setupActionBars()
{
    if (!m_canvasContainer) {
        qWarning() << "setupActionBars: canvasContainer not yet created";
        return;
    }
    
    // Create action bar container as child of canvas container (floats over viewport)
    m_actionBarContainer = new ActionBarContainer(m_canvasContainer);
    
    // Create individual action bars
    m_lassoActionBar = new LassoActionBar();
    m_objectSelectActionBar = new ObjectSelectActionBar();
    
    // Register action bars with container
    m_actionBarContainer->setActionBar("lasso", m_lassoActionBar);
    m_actionBarContainer->setActionBar("objectSelect", m_objectSelectActionBar);
    
    // Connect clipboard changes from system clipboard
    connect(QApplication::clipboard(), &QClipboard::dataChanged,
            m_actionBarContainer, &ActionBarContainer::onClipboardChanged);
    
    // BUG-AB-001 FIX: Connect position update request signal
    // This ensures the container gets a fresh viewport rect before becoming visible
    connect(m_actionBarContainer, &ActionBarContainer::positionUpdateRequested,
            this, &MainWindow::updateActionBarPosition);
    
    // Connect LassoActionBar signals to viewport
    m_app->act(m_lassoActionBar, &LassoActionBar::copyRequested, &DocumentViewport::copyLassoSelection);
    m_app->act(m_lassoActionBar, &LassoActionBar::cutRequested, &DocumentViewport::cutLassoSelection);
    m_app->act(m_lassoActionBar, &LassoActionBar::pasteRequested, &DocumentViewport::pasteLassoSelection);
    connect(m_lassoActionBar, &LassoActionBar::pasteRequested, m_app, &AppState::pasted);
    m_app->act(m_lassoActionBar, &LassoActionBar::deleteRequested, &DocumentViewport::deleteLassoSelection);
    m_app->act(m_lassoActionBar, &LassoActionBar::recolorRequested, &DocumentViewport::recolorLassoSelection);
    connect(m_lassoActionBar, &LassoActionBar::recolorEditRequested,
            this, [this]() {
        if (!m_lassoActionBar) return;
        const QColor current = m_lassoActionBar->overrideColor();
        const QColor picked = QColorDialog::getColor(
            current.isValid() ? current : Qt::black,
            this,
            tr("Pick recolor target"),
            QColorDialog::ShowAlphaChannel);
        if (!picked.isValid()) return;     // user cancelled
        m_lassoActionBar->setOverrideColor(picked);
        // Re-apply to the still-active selection. The viewport ignores the
        // dialog's alpha and preserves each stroke's existing alpha.
        emit m_lassoActionBar->recolorRequested(picked);
    });
    
    // Connect ObjectSelectActionBar signals to viewport
    m_app->act(m_objectSelectActionBar, &ObjectSelectActionBar::actionModeChanged, &DocumentViewport::setObjectActionMode);
    // Copy and Delete go through the same policy functions as Ctrl+C and Delete,
    // so the button and the key can never disagree about what the selection means.
    m_app->act(m_objectSelectActionBar, &ObjectSelectActionBar::copyRequested, &DocumentViewport::handleCopyAction);
    m_app->act(m_objectSelectActionBar, &ObjectSelectActionBar::pasteRequested, &DocumentViewport::pasteForObjectSelect);
    connect(m_objectSelectActionBar, &ObjectSelectActionBar::pasteRequested, m_app, &AppState::pasted);
    m_app->act(m_objectSelectActionBar, &ObjectSelectActionBar::deleteRequested, &DocumentViewport::handleDeleteAction);
    m_app->act(m_objectSelectActionBar, &ObjectSelectActionBar::bringForwardRequested, &DocumentViewport::bringSelectedForward);
    m_app->act(m_objectSelectActionBar, &ObjectSelectActionBar::sendBackwardRequested, &DocumentViewport::sendSelectedBackward);
    m_app->act(m_objectSelectActionBar, &ObjectSelectActionBar::increaseAffinityRequested, &DocumentViewport::increaseSelectedAffinity);
    m_app->act(m_objectSelectActionBar, &ObjectSelectActionBar::decreaseAffinityRequested, &DocumentViewport::decreaseSelectedAffinity);
    m_app->act(m_objectSelectActionBar, &ObjectSelectActionBar::cancelRequested, &DocumentViewport::cancelObjectSelectAction);
    m_app->act(m_objectSelectActionBar, &ObjectSelectActionBar::aspectRatioLockRequested, &DocumentViewport::toggleImageAspectRatioLock);
    connect(m_objectSelectActionBar, &ObjectSelectActionBar::ocrLockToggleRequested, this, [this]() {
        m_ocr->toggleLock();
        syncObjectBar();
    });
    connect(m_objectSelectActionBar, &ObjectSelectActionBar::ocrConvertToTextBoxRequested, this, [this]() {
        const auto& selected = m_app->view()->selectedObjects();
        if (selected.size() == 1) {
            convertOcrTextToTextBox(selected.first());
        }
    });

    // Initial position update
    QTimer::singleShot(0, this, &MainWindow::updateActionBarPosition);
    
    // Page Panel: Task 5.3: Setup PagePanelActionBar
    setupPagePanelActionBar();
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Action bars initialized";
#endif
}

void MainWindow::updateActionBarPosition()
{
    if (!m_actionBarContainer || !m_canvasContainer) {
        return;
    }
    
    // Get canvas container geometry (the viewport area)
    // Note: ActionBarContainer is a child of m_canvasContainer, so coordinates
    // are relative to canvasContainer. The sidebars are siblings of
    // canvasContainer in the layout, so we should NOT add sidebar offset here.
    QRect viewportRect = m_canvasContainer->rect();
    
    // Update action bar container position
    m_actionBarContainer->updatePosition(viewportRect);
    
    // Ensure it's raised above viewport content
    m_actionBarContainer->raise();
}

// =========================================================================
// PDF Search Bar Setup and Positioning
// =========================================================================

void MainWindow::setupPdfSearch()
{
    if (!m_canvasContainer) {
        qWarning() << "setupPdfSearch: canvasContainer not yet created";
        return;
    }
    
    // Create search bar as child of canvas container (floats over viewport)
    m_pdfSearchBar = new PdfSearchBar(m_canvasContainer);
    m_pdfSearchBar->hide();  // Hidden by default
    
    m_search = new Search(m_app, this);
    connect(m_pdfSearchBar, &PdfSearchBar::searchTextChanged, this, [this](const QString& text) {
        m_search->look(text, m_pdfSearchBar->caseSensitive(), m_pdfSearchBar->wholeWord());
    });
    connect(m_pdfSearchBar, &PdfSearchBar::searchNextRequested, m_search, &Search::next);
    connect(m_pdfSearchBar, &PdfSearchBar::searchPrevRequested, m_search, &Search::previous);
    connect(m_pdfSearchBar, &PdfSearchBar::closed, this, &MainWindow::hidePdfSearchBar);
    connect(m_search, &Search::counted, this, [this] {
        const int count = m_search->count();
        m_pdfSearchBar->setStatus(count < 0    ? QString()
                                  : count == 0 ? tr("No results found")
                                               : tr("%n match(es)", "", count));
    });
    connect(m_search, &Search::marksChanged, this, [this] {
        m_splitViewManager->updateScrollBarSearchMarkers(m_search->view(), m_search->matches(),
                                                         m_search->page(), m_search->match());
    });
    connect(m_splitViewManager, &SplitViewManager::searchMarkerActivated, this,
            [this](DocumentViewport* view, int page, qreal y, int match) {
        if (view == m_search->view()) {
            m_search->goTo(page, y, match);
        }
    });
    
    // Position at bottom of viewport
    updatePdfSearchBarPosition();
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "PDF search bar initialized";
#endif
}

void MainWindow::updatePdfSearchBarPosition()
{
    if (!m_pdfSearchBar || !m_canvasContainer) {
        return;
    }

    // Floating card in the top-right corner, the way editors place Find. The
    // bottom edge is avoided because on tablets it is where the on-screen
    // keyboard comes up.
    const int margin = 8;

    // The corner that matters is the active pane's, not the window's: search
    // acts on the active viewport, and when split those two corners differ. The
    // bar is a child of the canvas container, so the pane rect comes back in
    // that container's coordinates.
    QRect paneRect = m_canvasContainer->rect();
    if (m_splitViewManager) {
        QWidget* pane = m_splitViewManager->activePaneContainer();
        if (pane && pane->isVisible() && m_canvasContainer->isAncestorOf(pane)) {
            paneRect = QRect(pane->mapTo(m_canvasContainer, QPoint(0, 0)),
                             pane->size());
        }
    }

    const int width = qMin(PdfSearchBar::PREFERRED_WIDTH,
                           qMax(0, paneRect.width() - margin * 2));

    // A top-docked cross-axis scroll bar and the missing-PDF banner both claim
    // the pane's top strip, and they overlap each other, so clearing the taller
    // of the two clears both. Without this the banner's Dismiss button ends up
    // buried.
    const int scrollBarReserve = m_splitViewManager
        ? m_splitViewManager->viewportTopReserve() : 0;
    DocumentViewport* vp = currentViewport();
    const int bannerReserve = vp ? vp->topBannerReserve() : 0;

    m_pdfSearchBar->setGeometry(paneRect.right() + 1 - width - margin,
                                paneRect.top() + qMax(scrollBarReserve, bannerReserve) + margin,
                                width, m_pdfSearchBar->height());

    // Ensure it's raised above viewport content
    m_pdfSearchBar->raise();
}

void MainWindow::showPdfSearchBar()
{
    if (!m_app->hasNotebook()) {
        return;
    }
    
    // Update position before showing
    updatePdfSearchBarPosition();
    
    // Show and focus the search bar
    m_pdfSearchBar->showAndFocus();
    
    // Sync dark mode
    m_pdfSearchBar->setDarkMode(isDarkMode());
}

void MainWindow::hidePdfSearchBar()
{
    m_search->close();
    m_pdfSearchBar->hide();
    if (DocumentViewport* view = currentViewport()) {
        view->setFocus();
    }
}

// Refresh both the OS window title (per-platform format with Qt's native
// [*] modified marker) and the NavigationBar filename label from the active
// pane's current tab. See the header comment for format details.
void MainWindow::updateWindowTitle()
{
    QString displayName;
    bool modified = false;
    QString filePath;

    if (auto* tm = tabManager()) {
        const int idx = tm->currentIndex();
        if (idx >= 0) {
            if (auto* vp = currentViewport()) {
                if (auto* doc = vp->document()) {
                    displayName = doc->displayName();
                    filePath = doc->bundlePath();
                }
            }
            modified = tm->isTabModified(idx);
        }
    }

    if (displayName.isEmpty()) {
        setWindowTitle(QStringLiteral("SpeedyNote"));
        setWindowModified(false);
    } else {
#ifdef Q_OS_MACOS
        // Apple HIG: title is just the document name; setWindowModified
        // drives the bullet edit-marker on the close button.
        setWindowTitle(tr("%1[*]").arg(displayName));
#else
        setWindowTitle(tr("%1[*] \xE2\x80\x94 SpeedyNote").arg(displayName));
#endif
        setWindowModified(modified);
    }

#ifdef Q_OS_MACOS
    // Empty path is a valid no-op (clears any existing proxy icon).
    setWindowFilePath(filePath);
#endif

    if (m_navigationBar) {
        m_navigationBar->setFilename(displayName.isEmpty() ? tr("Untitled") : displayName);
    }
}

void MainWindow::lockAllOcrText()
{
    m_ocr->lockAll();
}

void MainWindow::showOcrLanguageDialog()
{
    Document* doc = m_app->notebook();

    QDialog dlg(this);
    dlg.setWindowTitle(tr("OCR Language"));
    dlg.setMinimumWidth(380);

    auto* layout = new QVBoxLayout(&dlg);

    if (doc) {
        auto* docLabel = new QLabel(tr("Document: %1").arg(doc->name), &dlg);
        docLabel->setStyleSheet("font-weight: bold;");
        layout->addWidget(docLabel);
        layout->addSpacing(8);
    }

    auto* label = new QLabel(tr("Handwriting recognition language for this document:"), &dlg);
    label->setWordWrap(true);
    layout->addWidget(label);

    auto* combo = new QComboBox(&dlg);
    combo->addItem(tr("Use global setting"), QStringLiteral(""));
    combo->addItem(m_ocr->anyLanguageName(), QStringLiteral("auto"));
    combo->setItemData(combo->count() - 1, m_ocr->anyLanguageHint(), Qt::ToolTipRole);

    // Partition languages: common first, then the rest sorted by display name
    static const QStringList commonTags = {
        QStringLiteral("en-US"), QStringLiteral("en-GB"),
        QStringLiteral("zh-Hani-CN"), QStringLiteral("zh-Hani-TW"),
        QStringLiteral("ja"), QStringLiteral("ko"),
        QStringLiteral("es-ES"), QStringLiteral("fr-FR"),
        QStringLiteral("de-DE"), QStringLiteral("pt-BR"),
        QStringLiteral("it-IT"), QStringLiteral("ru"), QStringLiteral("ar"),
    };

    auto displayNameForTag = [](const QString& tag) -> QString {
        QLocale locale(QString(tag).replace(QLatin1Char('-'), QLatin1Char('_')));
        QString name = locale.nativeLanguageName();
        if (name.isEmpty() || name == QLatin1String("C"))
            return tag;
        return QStringLiteral("%1 (%2)").arg(name, tag);
    };

    QStringList common, rest;
    const QStringList languages = m_ocr->languages();
    for (const auto& lang : languages) {
        if (commonTags.contains(lang))
            common.append(lang);
        else
            rest.append(lang);
    }

    // Sort rest alphabetically by display name
    std::sort(rest.begin(), rest.end(), [&](const QString& a, const QString& b) {
        return displayNameForTag(a).toLower() < displayNameForTag(b).toLower();
    });

    // Preserve the order of commonTags for the common section
    for (const auto& tag : commonTags) {
        if (common.contains(tag))
            combo->addItem(displayNameForTag(tag), tag);
    }
    if (!common.isEmpty() && !rest.isEmpty())
        combo->insertSeparator(combo->count());
    for (const auto& tag : rest)
        combo->addItem(displayNameForTag(tag), tag);

    combo->setEditable(true);
    combo->setInsertPolicy(QComboBox::NoInsert);
    if (combo->completer())
        combo->completer()->setFilterMode(Qt::MatchContains);

    layout->addWidget(combo);

    // Pre-select current value
    if (doc) {
        int idx = combo->findData(doc->ocrLanguage);
        if (idx >= 0) combo->setCurrentIndex(idx);
    }

    layout->addSpacing(8);

    auto* globalNote = new QLabel(
        tr("\"Use global setting\" inherits from Settings > Language > Handwriting Recognition Language."),
        &dlg);
    globalNote->setWordWrap(true);
    globalNote->setStyleSheet("color: gray; font-size: 11px;");
    layout->addWidget(globalNote);

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);

    if (dlg.exec() != QDialog::Accepted)
        return;

    m_ocr->setLanguage(doc, combo->currentData().toString());
}

// =========================================================================
// OCR text conversion
// =========================================================================

void MainWindow::convertOcrTextToTextBox(InsertedObject* obj)
{
    auto* ocrObj = dynamic_cast<OcrTextObject*>(obj);
    if (!ocrObj)
        return;

    QPointer<DocumentViewport> viewport = currentViewport();
    if (!viewport)
        return;
    const QString objectId = ocrObj->id;

    auto result = QMessageBox::question(this, tr("Convert OCR Text"),
        tr("Convert this recognized text into an editable text box?\n\n"
           "The recognized block is removed and its ink is excluded from "
           "future scans."),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (result != QMessageBox::Yes || !viewport)
        return;

    // The dialog ran an event loop, so an OCR rescan may have replaced the
    // object in the meantime; resolve it again instead of trusting obj.
    auto* target =
        dynamic_cast<OcrTextObject*>(viewport->objectById(objectId));
    if (!target) {
        // The user said yes and nothing happened, so say why rather than
        // leaving them to wonder whether the click registered.
        QMessageBox::information(this, tr("Convert OCR Text"),
            tr("This recognized text is no longer available. "
               "A new scan may have replaced it."));
        return;
    }

    viewport->convertOcrTextToTextBox(target, true);
}

// =========================================================================
// Page Panel: Task 5.3: PagePanelActionBar Setup and Connections
// =========================================================================

void MainWindow::setupPagePanelActionBar()
{
    if (!m_actionBarContainer) {
        qWarning() << "setupPagePanelActionBar: ActionBarContainer not yet created";
        return;
    }
    
    // Create the PagePanelActionBar
    m_pagePanelActionBar = new PagePanelActionBar(m_actionBarContainer);
    m_actionBarContainer->setPagePanelActionBar(m_pagePanelActionBar);
    
    // -------------------------------------------------------------------------
    // Navigation signals
    // -------------------------------------------------------------------------
    
    // Page Up: Go to previous page
    connect(m_pagePanelActionBar, &PagePanelActionBar::pageUpClicked, this,
            [] { Actions::instance().run(QStringLiteral("navigation.prev_page")); });
    
    // Page Down: Go to next page
    connect(m_pagePanelActionBar, &PagePanelActionBar::pageDownClicked, this,
            [] { Actions::instance().run(QStringLiteral("navigation.next_page")); });
    
    // Wheel picker page selection: Navigate directly to page
    m_app->act(m_pagePanelActionBar, &PagePanelActionBar::pageSelected, &DocumentViewport::scrollToPage);
    connect(m_pagePanelActionBar, &PagePanelActionBar::jumpToPageRequested,
            this, &MainWindow::showJumpToPageDialog);
    
    // Layout toggle: Switch between 1-column and auto 1/2 column mode
    connect(m_pagePanelActionBar, &PagePanelActionBar::layoutToggleClicked, this, [this]() {
        toggleAutoLayout();
    });
    
    // Search: Toggle the PDF search bar (Ctrl+F)
    connect(m_pagePanelActionBar, &PagePanelActionBar::searchClicked, this, [this]() {
        showPdfSearchBar();
    });
    
    // -------------------------------------------------------------------------
    // Page management signals
    // -------------------------------------------------------------------------
    
    // Add Page: Add a new page at the end. Deliberately does not scroll there,
    // matching Ctrl+Shift+A: the user usually still wants the page they are on.
    connect(m_pagePanelActionBar, &PagePanelActionBar::addPageClicked, this, [this]() {
        appendPageToViewport(m_app->view());
    });
    
    // Insert Page: Insert a new page after the current page
    connect(m_pagePanelActionBar, &PagePanelActionBar::insertPageClicked, this, [this]() {
        if (m_app->isPaged()) {
            const int targetPage = m_app->page() + 1;
            insertPageInDocument();
            m_app->view()->scrollToPage(targetPage);
        }
    });

    connect(m_pagePanelActionBar, &PagePanelActionBar::addPdfPagesClicked,
            this, [this]() { addPagesFromPdf(); });
    
    // The page goes after some seconds in which the button takes it back. Meanwhile
    // the user may be in another notebook, or the page have another number.
    connect(m_pagePanelActionBar, &PagePanelActionBar::deletePageClicked, this, [this]() {
        if (m_app->pageCount() <= 1) {
            m_pagePanelActionBar->resetDeleteButton();
            return;
        }
        m_pageToDelete = {m_app->view(), m_app->notebook()->pageUuidAt(m_app->page())};
    });
    connect(m_pagePanelActionBar, &PagePanelActionBar::deleteConfirmed, this, [this]() {
        const auto [view, uuid] = std::exchange(m_pageToDelete, {});
        Document* doc = view ? view->document() : nullptr;
        const int page = doc ? doc->pageIndexByUuid(uuid) : -1;
        if (page < 0 || doc->pageCount() <= 1 || !view->deletePagesWithUndo({page})) {
            return;
        }
        const int newPage = qMin(page, doc->pageCount() - 1);
        view->scrollToPage(newPage);
        if (doc == m_app->notebook()) {
            notifyPageStructureChanged(doc, newPage);
            // Re-grey any outline entries whose PDF target page was just deleted.
            refreshOutlineAvailability(doc);
        }
        m_splitViewManager->updateScrollBarDocumentMap(view);
    });
    connect(m_pagePanelActionBar, &PagePanelActionBar::undoDeleteClicked, this, [this]() { m_pageToDelete = {}; });
    
    // -------------------------------------------------------------------------
    // Visibility: Show only when Pages tab is selected
    // -------------------------------------------------------------------------
    
    // Connect to left sidebar tab changes
    if (m_leftSidebar) {
        connect(m_leftSidebar, &QTabWidget::currentChanged, this, [this](int) {
            // Task 5.4: Use helper function for consistent visibility logic
            updatePagePanelActionBarVisibility();
        });
    }
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Page Panel: PagePanelActionBar connections initialized";
#endif
}

// =========================================================================
// Page Panel: Task 5.4: Action Bar Visibility Logic
// =========================================================================

void MainWindow::updatePagePanelActionBarVisibility()
{
    if (!m_pagePanelActionBar || !m_actionBarContainer) {
        return;
    }
    
    // Check if the current document supports pages (independent of UI state)
    const bool documentHasPages = m_app->isPaged();
    m_actionBarContainer->setPagePanelDocumentSupported(documentHasPages);
    
    // Check if the page panel UI is active (sidebar visible + pages tab selected)
    bool panelActive = false;
    if (documentHasPages && m_leftSidebar && m_leftSidebar->isVisible()
        && m_leftSidebar->hasPagesTab()) {
        int pagesTabIndex = m_leftSidebar->indexOf(m_leftSidebar->pagePanel());
        panelActive = (m_leftSidebar->currentIndex() == pagesTabIndex);
    }
    m_actionBarContainer->setPagePanelVisible(panelActive);
    
    // Update action bar position after visibility change to ensure correct placement
    updateActionBarPosition();
    
    // SP3: the page-panel action bar hosts its own page-wheel and docks on the
    // left; tell the split-view manager so it can suppress the floating page-wheel
    // when the vertical scroll bar is also on the left (avoids a duplicate/overlap).
    const bool actionBarShown =
        documentHasPages && (panelActive || m_pagePanelActionBar->isLocked());
    if (m_splitViewManager) {
        m_splitViewManager->setPagePanelActionBarShown(actionBarShown);
    }
    
    // Sync action bar state when bar will be shown
    if (documentHasPages && (panelActive || m_pagePanelActionBar->isLocked())) {
        m_pagePanelActionBar->setPageCount(m_app->pageCount());
        m_pagePanelActionBar->setCurrentPage(m_app->page());
        m_pagePanelActionBar->setAutoLayoutEnabled(m_app->view()->autoLayoutEnabled());
    }
}

// =========================================================================
// Phase E.2: PDF Outline Panel Connections
// =========================================================================

void MainWindow::setupOutlinePanelConnections()
{
    if (!m_leftSidebar) {
        qWarning() << "setupOutlinePanelConnections: m_leftSidebar not yet created";
        return;
    }
    
    OutlinePanel* outlinePanel = m_leftSidebar->outlinePanel();
    if (!outlinePanel) {
        qWarning() << "setupOutlinePanelConnections: OutlinePanel not available";
        return;
    }
    
    // Navigation: OutlinePanel → DocumentViewport (OUT1, source-aware).
    // The entry carries its source id and an ORIGINAL PDF page; resolve to the
    // notebook page that shows that source page (correct for partial/reordered
    // imports and documents without a primary PDF).
    connect(outlinePanel, &OutlinePanel::navigationRequested,
            this, [this](const QString& sourceId, int originalPage, QPointF position) {
        if (DocumentViewport* vp = currentViewport()) {
            Document* doc = vp->document();
            if (!doc) return;

            int notebookPageIndex = doc->notebookPageIndexForSourcePage(sourceId, originalPage);
            if (notebookPageIndex < 0) {
                qWarning() << "Outline navigation: source" << sourceId
                           << "page" << originalPage << "not found in notebook";
                return;
            }
            
            // Position values of -1 mean "not specified"
            if (position.x() >= 0 || position.y() >= 0) {
                // Scroll to exact position within the page (PDF provides normalized coords)
                vp->scrollToPositionOnPage(notebookPageIndex, position);
            } else {
                // No position specified - just scroll to the page top
                vp->scrollToPage(notebookPageIndex);
            }
        }
    });
    
}

// =========================================================================
// Page Panel: Task 5.2: Page Panel Connections
// =========================================================================

void MainWindow::setupPagePanelConnections()
{
    if (!m_leftSidebar) {
        qWarning() << "setupPagePanelConnections: m_leftSidebar not yet created";
        return;
    }
    
    PagePanel* pagePanel = m_leftSidebar->pagePanel();
    if (!pagePanel) {
        qWarning() << "setupPagePanelConnections: PagePanel not available";
        return;
    }
    
    // Navigation: PagePanel → DocumentViewport
    // When user clicks a page thumbnail, navigate to that page
    m_app->act(pagePanel, &PagePanel::pageClicked, &DocumentViewport::scrollToPage);
    
    // Drag-and-Drop: PagePanel → Document
    // When user drops a page to reorder, call Document::movePage()
    connect(pagePanel, &PagePanel::pageDropped, this, [this](int fromIndex, int toIndex) {
        if (DocumentViewport* vp = currentViewport()) {
            if (Document* doc = vp->document()) {
                if (vp->session()->movePage(fromIndex, toIndex)) {
                    // Update page panel to reflect new order
                    if (m_pagePanel) {
                        m_pagePanel->invalidateAllThumbnails();
                    }

                    // Outline targets are position-independent, but recompute
                    // greying defensively after any structure change (Plan A2).
                    refreshOutlineAvailability(doc);
                    
#ifdef SPEEDYNOTE_DEBUG
                    qDebug() << "Page Panel: Moved page" << fromIndex << "to" << toIndex;
#endif
                }
            }
        }
    });
    
    // -------------------------------------------------------------------------
    // Multi-select mode (Plan C)
    // -------------------------------------------------------------------------
    
    // Action-bar Select toggle → drive the panel's select mode.
    if (m_pagePanelActionBar) {
        connect(m_pagePanelActionBar, &PagePanelActionBar::selectModeToggled,
                this, [this](bool on) {
            if (m_pagePanel) {
                m_pagePanel->setSelectMode(on);
            }
        });
    }
    
    // Panel exits select mode internally (e.g. document switch) → resync toggle.
    connect(pagePanel, &PagePanel::selectModeChanged, this, [this](bool on) {
        if (m_pagePanelActionBar) {
            m_pagePanelActionBar->setSelectModeChecked(on);
        }
    });
    
    // Delete the selected pages as a single grouped-undo action.
    connect(pagePanel, &PagePanel::deleteSelectedRequested, this,
            [this](const QList<int>& indices) {
        DocumentViewport* vp = currentViewport();
        if (!vp) {
            return;
        }
        Document* doc = vp->document();
        if (!doc) {
            return;
        }
        // deletePagesWithUndo() already refuses to delete every page and dedups.
        if (vp->deletePagesWithUndo(indices)) {
            const int newPage = qBound(0, vp->currentPageIndex(), doc->pageCount() - 1);
            vp->scrollToPage(newPage);
            notifyPageStructureChanged(doc, newPage);
            refreshOutlineAvailability(doc);
        }
        // Selection indices are now stale regardless of success.
        if (m_pagePanel) {
            m_pagePanel->clearSelectionAfterDelete();
        }
    });
    
    // Copy the selected pages into another open document (Plan D1).
    connect(pagePanel, &PagePanel::copySelectedRequested, this,
            [this](const QList<int>& indices) {
        copyPagesToOtherDocument(indices);
    });
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Page Panel: Connections initialized";
#endif
}

// REMOVED MW1.4: handleEdgeProximity(InkCanvas*, QPoint&) - InkCanvas obsolete

TabManager* MainWindow::tabManager() const
{
    return m_splitViewManager ? m_splitViewManager->activeTabManager() : nullptr;
}

// Phase P.1: Extracted from LauncherWindow
MainWindow* MainWindow::findExistingMainWindow()
{
    // Find existing MainWindow among all top-level widgets
    for (QWidget *widget : QApplication::topLevelWidgets()) {
        MainWindow *mainWindow = qobject_cast<MainWindow*>(widget);
        if (mainWindow) {
            return mainWindow;
        }
    }
    return nullptr;
}

// Phase P.1: Extracted from LauncherWindow
void MainWindow::preserveWindowState(QWidget* sourceWindow, bool isExistingWindow)
{
    if (!sourceWindow) return;
    
    if (isExistingWindow) {
        // For existing windows, just show without changing size/position
        if (isMaximized()) {
            showMaximized();
        } else if (isFullScreen()) {
            showFullScreen();
        } else {
            show();
        }
    } else {
        // For new windows, apply source window's state
        const bool copyState = HarmonyWindowSwitch::copiesWindowState();
        if (copyState && sourceWindow->isMaximized()) {
            showMaximized();
        } else if (copyState && sourceWindow->isFullScreen()) {
            showFullScreen();
        } else {
            const QRect target = HarmonyWindowSwitch::targetGeometry(this, sourceWindow);
            if (target.isValid()) {
                resize(target.size());
                move(target.topLeft());
            }
            show();
        }
    }
}

// BUG-MISC-001 FIX: returnToLauncher() removed - obsolete placeholder
// The active implementation is toggleLauncher() which handles smooth fade transitions
// between MainWindow and Launcher. See line ~4052.

// ============================================================================
// Document Position Sync Helpers
// ============================================================================

bool MainWindow::syncDocumentPosition(Document* doc, DocumentViewport* vp)
{
    // Syncs viewport position to document WITHOUT marking modified.
    // Returns true if position was updated.
    // Caller decides whether to mark modified based on context.
    
    if (!doc || !vp) {
        return false;
    }
    
    if (doc->isEdgeless()) {
        // Edgeless: sync canvas position/zoom and report honestly whether
        // anything actually changed. Returning false for an untouched doc
        // lets autosavePositionOnlyChange skip a full bundle rewrite.
        return vp->syncPositionToDocument();
    } else {
        // Paged: update lastAccessedPage if changed
        int currentPage = vp->currentPageIndex();
        if (doc->lastAccessedPage != currentPage) {
            doc->lastAccessedPage = currentPage;
            return true;  // Position actually changed
        }
        return false;  // Position unchanged
    }
}

void MainWindow::keepAllPositions()
{
    if (!m_splitViewManager)
        return;
    
    m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
        for (int i = 0; i < tm->tabCount(); ++i) {
            keepPosition(tm->documentAt(i), tm->viewportAt(i));
        }
    });
}

void MainWindow::commitAllInlineTextEdits()
{
    if (!m_splitViewManager)
        return;

    m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
        if (!tm) return;
        for (int i = 0; i < tm->tabCount(); ++i) {
            if (DocumentViewport* vp = tm->viewportAt(i))
                vp->commitInlineTextEdit();
        }
    });
}

void MainWindow::releaseDocument(DocumentViewport* vp, Document* doc)
{
    // CR-L8: Clear LayerPanel's document pointer BEFORE deleting Document
    // to prevent dangling pointer if any code accesses LayerPanel during cleanup
    if (m_layerPanel && m_layerPanel->edgelessDocument() == doc) {
        m_layerPanel->setCurrentPage(nullptr);
    }
    
    // Phase P.4.6 FIX: Clear PagePanel's document pointer BEFORE deleting Document
    // This cancels any async thumbnail renders to prevent use-after-free.
    // ThumbnailRenderer::cancelAll() blocks until all active renders complete.
    if (m_pagePanel && m_pagePanel->document() == doc) {
        m_pagePanel->setDocument(nullptr);
    }
    
    // Drop this viewport's pending PDF tile work for the closing document.
    // Nothing waits: tile results go to the app-wide PdfTileCache, never
    // to the viewport, and workers open their own copy of the PDF.
    vp->cancelPdfTileRequests();
    
    // Clear viewport's document pointer BEFORE deleting Document.
    // This triggers cleanup of undo stacks and other document-related
    // data structures while the document is still valid.
    vp->setDocument(nullptr);
}

void MainWindow::showHistory()
{
    DocumentViewport* vp = currentViewport();
    Document* doc = vp ? vp->document() : nullptr;
    if (!doc) {
        return;
    }
    HistoryDialog::Notebook notebook;
    notebook.id = doc->id;
    notebook.path = m_documentManager->documentPath(doc);
    notebook.name = doc->displayName();
    notebook.mayRestore = !doc->isReadOnly();
    if (doc->isEdgeless()) {
        notebook.center = vp->visibleRect().center();
    } else {
        notebook.pageId = doc->pageUuidAt(vp->currentPageIndex());
    }
    // What is on the page right now is one of the versions as well
    doc->finishSaving();
    vp->setChangedElsewhere(false);
    HistoryDialog dialog(notebook, this);
    if (dialog.exec() == QDialog::Accepted) {
        restoreVersion(doc, dialog.chosenPoint(), dialog.chosenPage());
    }
}

bool MainWindow::restoreVersion(Document* doc, qint64 point, const QString& page)
{
    const QString id = doc->id;
    const QString path = m_documentManager->documentPath(doc);
    // What is there now becomes a version too, so all of it has to be in the files
    if (path.isEmpty()
        || (m_documentManager->hasUnsavedChanges(doc) && !m_documentManager->saveInPlace(doc))) {
        reportFailedSave(saveProblemText(doc->saveProblem()));
        return false;
    }
    if (m_pdfSearchBar && m_pdfSearchBar->isVisible()) {
        hidePdfSearchBar();
    }
    m_search->stop();
    std::vector<std::pair<TabManager*, DocumentViewport*>> views;
    m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
        for (int i = 0; i < tm->tabCount(); ++i) {
            if (tm->documentAt(i) == doc) {
                views.emplace_back(tm, tm->viewportAt(i));
            }
        }
    });
    DocumentViewport* current = currentViewport();
    if (current && current->document() == doc) {
        keepPosition(doc, current);
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    for (const auto& [tm, vp] : views) {
        releaseDocument(vp, doc);
    }
    emit m_splitViewManager->activeViewportChanged(current);  // everything lets go of it
    m_documentManager->closeDocument(doc);

    NotebookHistory history(id, path);
    const bool restored = page.isEmpty() ? history.restore(point) : history.restorePage(point, page);

    QString error;
    Document* again = m_documentManager->loadDocument(path, &error);
    for (const auto& [tm, vp] : views) {
        if (again) {
            vp->setDocument(again);
            for (int i = 0; i < tm->tabCount(); ++i) {
                if (tm->viewportAt(i) == vp) {
                    tm->setTabTitle(i, again->displayName());
                    tm->markTabModified(i, false);
                }
            }
        }
    }
    emit m_splitViewManager->activeViewportChanged(current);
    if (again && current && current->document() == again && !page.isEmpty()) {
        if (const int index = again->pageIndexByUuid(page); index >= 0) {
            current->scrollToPage(index);
        }
    }
    QApplication::restoreOverrideCursor();
    if (!again) {
        QMessageBox::critical(this, tr("Open Error"), tr("Failed to open file:\n%1").arg(path)
                                                          + QStringLiteral("\n\n") + error);
    } else if (!restored) {
        QMessageBox::warning(this, tr("Not Restored"),
                             tr("This version could not be restored. The notebook is as it was."));
    }
    return again && restored;
}

void MainWindow::keepPosition(Document* doc, DocumentViewport* vp)
{
    // Where the user is belongs to this device, not to the notebook (DeviceStore).
    // So it is no change to save or to ask about.
    if (doc && vp) {
        syncDocumentPosition(doc, vp);
        doc->saveView();
    }
}

// ============================================================================

static constexpr int kThumbnailWidth = 180;     // for the launcher
static constexpr qreal kThumbnailMaxDpr = 2.0;  // for a reasonable file size

QPixmap MainWindow::renderPage0Thumbnail(Document* doc)
{
    return !doc || doc->isEdgeless() || doc->pageCount() == 0
        ? QPixmap()
        : NotebookPreview::page(*doc, 0, kThumbnailWidth, qMin(devicePixelRatioF(), kThumbnailMaxDpr));
}

QPixmap MainWindow::renderEdgelessThumbnail(Document* doc)
{
    // One tile around where the user was: that keeps it legible
    return !doc || !doc->isEdgeless()
        ? QPixmap()
        : NotebookPreview::canvas(*doc, doc->edgelessLastPosition(), Document::EDGELESS_TILE_SIZE,
                                  kThumbnailWidth, qMin(devicePixelRatioF(), kThumbnailMaxDpr));
}

void MainWindow::toggleLauncher() {
    // Phase P.4.4: Toggle launcher visibility
    // Phase P.4.5: Smooth transition with fade animation
    
    // Find existing Launcher among top-level widgets
    QWidget* launcher = nullptr;
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (widget->inherits("Launcher")) {
            launcher = widget;
            break;
        }
    }
    
    if (!launcher) {
        // No launcher exists - can't toggle
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "MainWindow::toggleLauncher: No launcher window found";
#endif
        return;
    }
    
    if (HarmonyWindowSwitch::launcherInFront(launcher)) {
        // ========== LAUNCHER → MAINWINDOW ==========
        HarmonyWindowSwitch::switchTo(/*incoming*/this, /*outgoing*/launcher);
        
        // Sync fullscreen button with the actual window state
        if (m_navigationBar) {
            m_navigationBar->setFullscreenChecked(isFullScreen());
        }
    } else {
        // ========== MAINWINDOW → LAUNCHER ==========
        HarmonyWindowSwitch::switchTo(/*incoming*/launcher, /*outgoing*/this);
    }
}

void MainWindow::showAddMenu() {
    // Phase P.4.3: Show dropdown menu for new document options
    if (!m_navigationBar) {
        return;
    }
    
    QMenu menu(this);
    
    // New Edgeless Canvas
    QAction* newEdgelessAction = menu.addAction(tr("New Edgeless Canvas"));
    newEdgelessAction->setShortcut(ShortcutManager::instance()->keySequenceForAction("file.new_edgeless"));
    connect(newEdgelessAction, &QAction::triggered, this, &MainWindow::addNewEdgelessTab);
    
    // New Paged Notebook
    QAction* newPagedAction = menu.addAction(tr("New Paged Notebook"));
    newPagedAction->setShortcut(ShortcutManager::instance()->keySequenceForAction("file.new_paged"));
    connect(newPagedAction, &QAction::triggered, this, &MainWindow::addNewTab);
    
    // Separator
    menu.addSeparator();
    
    // Open PDF...
    QAction* openPdfAction = menu.addAction(tr("Open PDF..."));
    openPdfAction->setShortcut(ShortcutManager::instance()->keySequenceForAction("file.open_pdf"));
    connect(openPdfAction, &QAction::triggered, this, &MainWindow::showOpenPdfDialog);
    
    // Open Notebook...
    QAction* openNotebookAction = menu.addAction(tr("Open Notebook..."));
    openNotebookAction->setShortcut(ShortcutManager::instance()->keySequenceForAction("file.open_notebook"));
    connect(openNotebookAction, &QAction::triggered, this, &MainWindow::loadFolderDocument);
    
    // Position menu below the add button
    QWidget* addButton = m_navigationBar->addButton();
    const QPoint pos = addButton != nullptr
        ? addButton->mapToGlobal(QPoint(0, addButton->height()))
        : QCursor::pos();
    execMenuAt(menu, pos);
}

void MainWindow::resizeEvent(QResizeEvent *event) {
    QMainWindow::resizeEvent(event);
    
    // BUG-AB-001/UI-001 FIX: Update toolbar positions on window resize
    updateActionBarPosition();
    updatePdfSearchBarPosition();
}

void MainWindow::showEvent(QShowEvent *event) {
    QMainWindow::showEvent(event);
#ifdef Q_OS_IOS
    QTimer::singleShot(0, []{ IOSPlatformHelper::disableEditMenuOverlay(); });
#endif
    if (CanvasChoice::takeCrashNotice()) {
        QTimer::singleShot(0, this, &MainWindow::showCanvasCrashNotice);
    }
}

/// Last time the program ended while the GPU canvas was starting.
void MainWindow::showCanvasCrashNotice()
{
    auto *box = new QMessageBox(QMessageBox::Information, tr("Drawing without the GPU"),
                                tr("SpeedyNote ended unexpectedly last time, just as it began to "
                                   "draw with the graphics processor (GPU). It now uses the main "
                                   "processor (CPU) instead, which works everywhere but can be "
                                   "slower.\n\n"
                                   "You can change this in Settings, under Tools."),
                                QMessageBox::Ok, this);
    QPushButton *again = box->addButton(tr("Try again at the next start"), QMessageBox::ActionRole);
    // Not the button's own signal: it is silent where the system draws the dialog
    connect(box, &QMessageBox::buttonClicked, box, [again](QAbstractButton *clicked) {
        if (clicked == again) {
            CanvasChoice::tryGpuAgain();
        }
    });
    box->setDefaultButton(QMessageBox::Ok);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}


void MainWindow::keyPressEvent(QKeyEvent *event) {
    // Phase 3.1.8: Ctrl tracking for trackpad zoom stubbed
    // Track Ctrl key state for trackpad pinch-zoom detection
    // Windows sends pinch-zoom as Ctrl+Wheel, so we need to distinguish from real Ctrl+Wheel
    // TODO Phase 3.3: Track Ctrl state in DocumentViewport if needed
    
    // Don't intercept keyboard events when text input widgets have focus
    // This prevents conflicts with Windows TextInputFramework
    QWidget *focusWidget = QApplication::focusWidget();
    if (focusWidget) {
        bool isTextInputWidget = qobject_cast<QLineEdit*>(focusWidget) || 
                               qobject_cast<QSpinBox*>(focusWidget) || 
                               qobject_cast<QTextEdit*>(focusWidget) ||
                               qobject_cast<QPlainTextEdit*>(focusWidget) ||
                               qobject_cast<QComboBox*>(focusWidget);
        
        if (isTextInputWidget) {
            // Let text input widgets handle their own keyboard events
            QMainWindow::keyPressEvent(event);
            return;
        }
    }
    
    // REMOVED MW7.6: Keyboard mapping system deleted - pass all events to parent
    QMainWindow::keyPressEvent(event);
}

void MainWindow::keyReleaseEvent(QKeyEvent *event) {
    // Phase 3.1.8: Ctrl tracking for trackpad zoom stubbed
    // TODO Phase 3.3: Track Ctrl state in DocumentViewport if needed
    
    QMainWindow::keyReleaseEvent(event);
}



QString MainWindow::elideTabText(const QString &text, int maxWidth) {
    // Create a font metrics object using the default font
    QFontMetrics fontMetrics(QApplication::font());
    
    // Elide the text from the right (showing the beginning)
    return fontMetrics.elidedText(text, Qt::ElideRight, maxWidth);
}


void MainWindow::toggleDebugOverlay() {
    if (!m_debugOverlay) return;
    
    m_debugOverlay->toggle();
        
    // Connect to current viewport if shown
    if (m_debugOverlay->isOverlayVisible()) {
        m_debugOverlay->setViewport(currentViewport());
    }
}

void MainWindow::togglePerfHud() {
    m_perfHudEnabled = !m_perfHudEnabled;
    applyPerfHudToViewport(currentViewport());
    
    // There is no point collecting statistics the user cannot see.
    if (m_perfHudEnabled && m_debugOverlay && !m_debugOverlay->isOverlayVisible()) {
        m_debugOverlay->setViewport(currentViewport());
        m_debugOverlay->show();
    }
}

void MainWindow::applyPerfHudToViewport(DocumentViewport* viewport) {
    if (!viewport) return;
    
    // Instrumentation lives on the viewport, so switching tabs or panes has to
    // carry the setting across or the HUD would silently go blank.
    if (m_perfHudEnabled) {
        viewport->startBenchmark();
    } else {
        viewport->stopBenchmark();
    }
}

void MainWindow::toggleAutoLayout() {
    DocumentViewport* viewport = currentViewport();
    if (!viewport) return;
    
    Document* doc = viewport->document();
    if (!doc || doc->isEdgeless()) {
        // Auto layout only applies to paged documents
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "Auto layout not available for edgeless canvas";
#endif
        return;
    }
    
    bool newState = !viewport->autoLayoutEnabled();
    viewport->setAutoLayoutEnabled(newState);
    m_pagePanelActionBar->setAutoLayoutEnabled(newState);
    
    // Show status feedback via debug console
#ifdef SPEEDYNOTE_DEBUG
    if (newState) {
        qDebug() << "Auto layout enabled (1/2 columns)";
    } else {
        qDebug() << "Single column layout";
    }
#endif
}

// REMOVED MW7.4: onBookmarkItemClicked function removed - bookmark implementation deleted

// REMOVED MW7.4: loadBookmarks function removed - bookmark implementation deleted

// REMOVED MW7.4: saveBookmarks function removed - bookmark implementation deleted

// Markdown Notes Sidebar functionality
void MainWindow::toggleMarkdownNotesSidebar() {
    if (!markdownNotesSidebar) return;
    
    bool isVisible = markdownNotesSidebar->isVisible();
    bool makeVisible = !isVisible;

    // Note: Markdown notes sidebar (right side) is independent of 
    // outline/bookmarks sidebars (left side), so we don't hide them here.
    // The left sidebars are mutually exclusive with each other, but not with markdown notes.

    // When transitioning from hidden → visible, re-apply the persisted
    // width.  QSplitter would otherwise reopen the panel at whatever
    // size the splitter last computed for it (often the minimum, if the
    // canvas got narrow while the panel was hidden).
    if (makeVisible && m_contentSplitter) {
        int rightW = qBound(220, Settings::get(Option::rightSidebarWidth), 600);
        QList<int> sizes = m_contentSplitter->sizes();
        if (sizes.size() == 3) {
            const int total   = sizes[0] + sizes[1] + sizes[2];
            const int leftW   = sizes[0];
            const int canvasW = qMax(1, total - leftW - rightW);
            m_contentSplitter->setSizes({leftW, canvasW, rightW});
        }
    }

    markdownNotesSidebar->setVisible(makeVisible);
    markdownNotesSidebarVisible = makeVisible;
    
    // Sync NavigationBar button state when sidebar is toggled programmatically
    if (m_navigationBar) {
        m_navigationBar->setRightSidebarChecked(markdownNotesSidebarVisible);
    }
    
    // Phase M.3: Load notes when sidebar becomes visible
    if (markdownNotesSidebarVisible) {
        refreshNotesOutline();
    }
    
    // Force immediate layout update so canvas repositions correctly
    if (centralWidget() && centralWidget()->layout()) {
        centralWidget()->layout()->invalidate();
        centralWidget()->layout()->activate();
    }
    QApplication::processEvents(); // Process layout changes immediately
    
    // Update canvas position and scrollbars
    
    // Phase 3.1.9: Stubbed - DocumentViewport auto-updates
    if (DocumentViewport* vp = currentViewport()) {
        vp->update();
    }
    
    // Update action bar position after sidebar visibility change
    updateActionBarPosition();
    // Reposition floating tabs after layout settles
    QTimer::singleShot(0, this, [this]() {
        // REMOVED S1: positionLeftSidebarTabs() removed - floating tabs replaced by LeftSidebarContainer
        // MW2.2: Removed dial container positioning
    });
}

// Phase M.8: Rebuild right-sidebar outline tree (no .md file I/O).
// The sidebar stores a compact LinkOutlineEntry per markdown-bearing link;
// previews and full bodies are loaded lazily by NotesTreePanel.
void MainWindow::refreshNotesOutline()
{
    if (!markdownNotesSidebar) return;

    DocumentViewport* vp = currentViewport();
    if (!vp || !vp->document()) {
        markdownNotesSidebar->setNotesDir(QString());
        markdownNotesSidebar->setOutline({}, /*edgeless=*/false);
        return;
    }

    // Loads no pages or tiles. Right after opening, the notes of those that aren't
    // loaded may be missing; documentIndexed() brings them.
    Document* doc = vp->document();
    markdownNotesSidebar->setNotesDir(doc->notesPath());
    markdownNotesSidebar->setEdgelessMode(doc->isEdgeless());
    markdownNotesSidebar->setOutline(doc->enumerateLinkOutline(),
                                     doc->isEdgeless());
}

// Phase M.3: Navigate to and select a LinkObject
// Phase M.7.1: Added edgeless mode support
void MainWindow::navigateToLinkObject(const QString& linkObjectId)
{
    DocumentViewport* vp = currentViewport();
    if (!vp || !vp->document()) return;
    
    Document* doc = vp->document();
    InsertedObject* foundObject = nullptr;
    
    if (doc->isEdgeless()) {
        // Phase M.9: Resolve owning tile from the persistent outline
        // cache — works even when the tile is not currently resident.
        int foundTileX = 0;
        int foundTileY = 0;
        QPointF cachedDocPos;
        bool gotFromCache = false;

        const QVector<LinkOutlineEntry> outline = doc->enumerateLinkOutline();
        for (const auto& entry : outline) {
            if (entry.linkObjectId == linkObjectId) {
                foundTileX   = entry.tileX;
                foundTileY   = entry.tileY;
                cachedDocPos = entry.docPos;
                gotFromCache = true;
                break;
            }
        }

        if (!gotFromCache) {
            qWarning() << "navigateToLinkObject: LinkObject not found:" << linkObjectId;
            return;
        }

        // Lazy-load the owning tile (getTile materializes it if needed).
        Page* tile = doc->getTile(foundTileX, foundTileY);
        if (tile) {
            for (const auto& objPtr : tile->objects) {
                if (objPtr->id == linkObjectId) {
                    foundObject = objPtr.get();
                    break;
                }
            }
        }

        // Fallback target: cache position if the tile / object can't
        // be resolved (e.g. disk file moved).  Navigation still works;
        // only object selection is skipped.
        QPointF objectCenter;
        if (foundObject) {
            const QPointF tileOrigin(foundTileX * Document::EDGELESS_TILE_SIZE,
                                      foundTileY * Document::EDGELESS_TILE_SIZE);
            objectCenter = tileOrigin + foundObject->position +
                QPointF(foundObject->size.width() / 2.0,
                        foundObject->size.height() / 2.0);
        } else {
            objectCenter = cachedDocPos +
                QPointF(LinkObject::ICON_SIZE / 2.0,
                        LinkObject::ICON_SIZE / 2.0);
        }

        vp->navigateToEdgelessPosition(foundTileX, foundTileY, objectCenter);
        if (foundObject) vp->selectObject(foundObject);

    } else {
        // Resolve the owning page from the index, then load only that one.
        int currentPage = vp->currentPageIndex();
        int foundPageIndex = -1;

        const QVector<LinkOutlineEntry> outline = doc->enumerateLinkOutline();
        for (const auto& entry : outline) {
            if (entry.linkObjectId == linkObjectId) {
                foundPageIndex = entry.pageIndex;
                break;
            }
        }

        if (foundPageIndex >= 0) {
            Page* page = doc->page(foundPageIndex);
            if (page) {
                for (const auto& objPtr : page->objects) {
                    if (objPtr->id == linkObjectId) {
                        foundObject = objPtr.get();
                        break;
                    }
                }
            }
        }

        if (!foundObject) {
            qWarning() << "navigateToLinkObject: LinkObject not found:" << linkObjectId;
            return;
        }
        
        // Navigate to page if needed
        if (foundPageIndex != currentPage) {
            vp->scrollToPage(foundPageIndex);
        }
        
        // Calculate object center and convert to normalized coordinates for scrolling
        QSizeF pageSize = doc->pageSizeAt(foundPageIndex);
        if (pageSize.width() > 0 && pageSize.height() > 0) {
            QPointF objectCenter = foundObject->position + 
                QPointF(foundObject->size.width() / 2.0, foundObject->size.height() / 2.0);
            QPointF normalizedPos(
                objectCenter.x() / pageSize.width(),
                objectCenter.y() / pageSize.height()
            );
            vp->scrollToPositionOnPage(foundPageIndex, normalizedPos);
        }
        
        // Select the object (this will show slot buttons in subtoolbar)
        vp->selectObject(foundObject);
    }
}

// Phase M.4: Search markdown notes across pages
// Optimizations applied:
//   A. Two-tier search: check description first (in memory), load file only if needed
//   B. Result limiting: stop after MAX_SEARCH_RESULTS
//   C. (Future) Cancel flag for long searches
//   D. (Connected below) Background thread via QtConcurrent

static const int MAX_SEARCH_RESULTS = 100;  // Optimization B: Cap results

QList<NoteDisplayData> MainWindow::searchMarkdownNotes(const QString& query, int fromPage, int toPage)
{
    struct ScoredNote {
        NoteDisplayData data;
        int score;
    };
    
    QList<ScoredNote> results;
    
    DocumentViewport* vp = currentViewport();
    if (!vp || !vp->document()) return {};
    
    Document* doc = vp->document();
    QString notesDir = doc->notesPath();
    if (notesDir.isEmpty()) return {};
    
    int searched = 0;
    const QVector<LinkOutlineEntry> links = doc->enumerateLinkOutline();
    for (const LinkOutlineEntry& link : links) {
        // On a canvas there is no page range
        if (results.size() >= MAX_SEARCH_RESULTS) break;
        if (!doc->isEdgeless() && (link.pageIndex < fromPage || link.pageIndex > toPage)) continue;

        for (const LinkOutlineSlot& slot : link.markdownSlots) {
            if (results.size() >= MAX_SEARCH_RESULTS) break;
            if (++searched % 10 == 0) {
                QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            }
            const MarkdownNote note =
                MarkdownNote::loadFromFile(notesDir + "/" + slot.noteId + ".md");
            if (!note.isValid()) continue;

            // The description counts most, then the title, then the text
            const int score = (link.description.contains(query, Qt::CaseInsensitive) ? 100 : 0)
                + (note.title.contains(query, Qt::CaseInsensitive) ? 75 : 0)
                + (note.content.contains(query, Qt::CaseInsensitive) ? 50 : 0);
            if (score > 0) {
                NoteDisplayData data;
                data.noteId = note.id;
                data.title = note.title;
                data.content = note.content;
                data.linkObjectId = link.linkObjectId;
                data.color = link.iconColor;
                data.description = link.description;
                results.append({data, score});
            }
        }
    }
    
    // Sort by score descending
    std::sort(results.begin(), results.end(),
              [](const ScoredNote& a, const ScoredNote& b) {
                  return a.score > b.score;
              });
    
    // Extract sorted data
    QList<NoteDisplayData> output;
    output.reserve(results.size());
    for (const ScoredNote& item : results) {
        output.append(item.data);
    }
    return output;
}

// IME support for multi-language input
void MainWindow::inputMethodEvent(QInputMethodEvent *event) {
    // Forward IME events to the focused widget
    QWidget *focusWidget = QApplication::focusWidget();
    if (focusWidget && focusWidget != this) {
        QApplication::sendEvent(focusWidget, event);
        event->accept();
        return;
    }
    
    // Default handling
    QMainWindow::inputMethodEvent(event);
}

QVariant MainWindow::inputMethodQuery(Qt::InputMethodQuery query) const {
    // Forward IME queries to the focused widget
    QWidget *focusWidget = QApplication::focusWidget();
    if (focusWidget && focusWidget != this) {
        return focusWidget->inputMethodQuery(query);
    }
    
    // Default handling
    return QMainWindow::inputMethodQuery(query);
}



#ifdef Q_OS_WIN
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result) {
#else
bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, long *result) {
#endif
    // Detect Windows theme changes at runtime
    if (eventType == "windows_generic_MSG") {
        MSG *msg = static_cast<MSG *>(message);
        
        // WM_SETTINGCHANGE (0x001A) is sent when system settings change
        if (msg->message == 0x001A) {
            // Check if this is a theme-related setting change
            if (msg->lParam != 0) {
                const wchar_t *lparam = reinterpret_cast<const wchar_t *>(msg->lParam);
                if (lparam && wcscmp(lparam, L"ImmersiveColorSet") == 0) {
                    // Windows theme changed - update Qt palette and our UI
                    // Use a small delay to ensure registry has been updated
                    QTimer::singleShot(100, this, [this]() {
                        MainWindow::updateApplicationPalette(); // Update Qt's global palette
                        updateTheme(); // Update our custom theme
                    });
                }
            }
        }
    }
    
    return QMainWindow::nativeEvent(eventType, message, result);
}
#endif

#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)

static bool isSupportedDropFile(const QString& path)
{
    if (path.endsWith(".pdf", Qt::CaseInsensitive)) return true;
    if (path.endsWith(".snbx", Qt::CaseInsensitive)) return true;
    if (path.endsWith(".snb", Qt::CaseInsensitive) && QFileInfo(path).isDir()) return true;
    return false;
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls()) {
        const QList<QUrl> urls = event->mimeData()->urls();
        for (const QUrl& url : urls) {
            if (url.isLocalFile() && isSupportedDropFile(url.toLocalFile())) {
                event->acceptProposedAction();
                return;
            }
        }
    }
    event->ignore();
}

void MainWindow::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->mimeData()->hasUrls()) {
        const QList<QUrl> urls = event->mimeData()->urls();
        for (const QUrl& url : urls) {
            if (url.isLocalFile() && isSupportedDropFile(url.toLocalFile())) {
                event->acceptProposedAction();
                return;
            }
        }
    }
    event->ignore();
}

void MainWindow::dropEvent(QDropEvent *event)
{
    if (!event->mimeData()->hasUrls()) {
        event->ignore();
        return;
    }

    bool accepted = false;
    const QList<QUrl> urls = event->mimeData()->urls();

    for (const QUrl& url : urls) {
        if (!url.isLocalFile()) continue;
        QString filePath = url.toLocalFile();
        if (!isSupportedDropFile(filePath)) continue;

        accepted = true;
        openFileInNewTab(filePath);
    }

    if (accepted)
        event->acceptProposedAction();
    else
        event->ignore();
}

#endif // !Q_OS_ANDROID && !Q_OS_IOS

void MainWindow::saveSessionTabs()
{
    if (!m_splitViewManager || !m_documentManager || m_splitViewManager->totalTabCount() == 0) {
        Settings::remove(Option::lastOpenTabs);
        Settings::remove(Option::lastActiveTab);
        return;
    }

    QStringList paths;
    m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
        for (int i = 0; i < tm->tabCount(); ++i) {
            Document* doc = tm->documentAt(i);
            if (!doc) continue;

            QString docPath = m_documentManager->documentPath(doc);
            if (!docPath.isEmpty() && QFileInfo::exists(docPath)) {
                paths.append(QFileInfo(docPath).absoluteFilePath());
            } else if (!doc->pdfPath().isEmpty()) {
                paths.append(QFileInfo(doc->pdfPath()).absoluteFilePath());
            }
        }
    });

    if (paths.isEmpty()) {
        Settings::remove(Option::lastOpenTabs);
        Settings::remove(Option::lastActiveTab);
    } else {
        Settings::set(Option::lastOpenTabs, paths);

        int globalActiveIndex = 0;
        if (m_splitViewManager->activePane() == SplitViewManager::Right
            && m_splitViewManager->rightTabManager()) {
            globalActiveIndex = m_splitViewManager->leftTabManager()->tabCount()
                              + m_splitViewManager->rightTabManager()->currentIndex();
        } else if (m_splitViewManager->leftTabManager()) {
            globalActiveIndex = m_splitViewManager->leftTabManager()->currentIndex();
        }
        Settings::set(Option::lastActiveTab, globalActiveIndex);
    }
}

void MainWindow::closeEvent(QCloseEvent *event) {
    // ========== CHECK FOR UNSAVED DOCUMENTS ==========
    // The same as for closing a tab.
    if (m_splitViewManager && m_documentManager) {
        m_search->stop();
        QVector<Document*> discarded;
        auto checkPane = [&](TabManager* tm, TabBar* bar) -> bool {
            if (!tm) return true;
            for (int i = 0; i < tm->tabCount(); ++i) {
                Document* doc = tm->documentAt(i);
                if (!doc) continue;
                keepPosition(doc, tm->viewportAt(i));
                if (!discarded.contains(doc)
                    && !saveBeforeClosing(doc, &discarded, [bar, i] { if (bar) bar->setCurrentIndex(i); })) {
                    return false;
                }
            }
            return true;
        };

        if (!checkPane(m_splitViewManager->leftTabManager(), m_splitViewManager->leftTabBar())) {
            event->ignore();
            return;
        }
        if (!checkPane(m_splitViewManager->rightTabManager(), m_splitViewManager->rightTabBar())) {
            event->ignore();
            return;
        }
        // Only now, as quitting can be cancelled at the next notebook
        for (Document* doc : std::as_const(discarded)) {
            m_documentManager->discardChanges(doc);
        }
    }
    // ===========================================================
        
        // REMOVED MW7.4: Save bookmarks removed - bookmark implementation deleted
        // saveBookmarks();
    
    // Save session tabs for restore on next launch
    saveSessionTabs();

    // Flush NotebookLibrary to disk before exiting
    // This ensures any pending addToRecent() calls are persisted, even if
    // the debounced save timer hasn't fired yet. Critical for new documents
    // saved during closeEvent - without this, they won't appear in the Launcher.
    NotebookLibrary::instance()->save();
    
    // Accept the close event to allow the program to close
    event->accept();
}

// ========================================
// Single Instance Implementation
// ========================================

bool MainWindow::isInstanceRunning()
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || defined(Q_OS_HARMONY)
    // Android/iOS/HarmonyOS handle app lifecycle differently - always return false.
    //
    // On HarmonyOS this is not merely unnecessary but actively fatal, and it must
    // stay that way. The ability framework already guarantees one instance per
    // bundle, while the desktop mechanism below locks the app out permanently
    // after its first run:
    //
    //   - Qt for HarmonyOS backs QSharedMemory with POSIX shm, not System V
    //     (nativeIpcKey reads "posix:/qipc_sharedmemory_SpeedyNoteSingleInstance...").
    //   - A POSIX shm object outlives its creator until someone calls shm_unlink.
    //     When the ability framework tears the process down, nothing does, so the
    //     object leaks and every later create() returns AlreadyExists.
    //   - The stale-segment recovery below cannot clear it: attach()/detach() only
    //     unlinks in the creating process, and the last-resort cleanup shells out
    //     to ipcs/ipcrm, which do not exist on HarmonyOS and are System V tools
    //     that could not touch a POSIX object anyway.
    //   - Unlike the macOS path, the Linux path has no "assume we are alone"
    //     fallback, so it falls through to return true. main() then exits 0 before
    //     the event loop, the ability is destroyed, and because it is a clean exit
    //     there is no crash and no faultlog -- just an app that silently refuses
    //     to start until the device reboots.
    return false;
#else
    if (!sharedMemory) {
        sharedMemory = new QSharedMemory("SpeedyNote_SingleInstance");
    }
    
    // First, try to create shared memory segment
    if (sharedMemory->create(1)) {
        // Successfully created, we're the first instance
        return false;
    }
    
    // Creation failed, check why
    QSharedMemory::SharedMemoryError error = sharedMemory->error();
    
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS) || defined(Q_OS_MAC)
    // On Linux and macOS, handle stale shared memory by checking if server is actually responding
    if (error == QSharedMemory::AlreadyExists) {
        // Try to connect to the local server to see if instance is actually running
        QLocalSocket testSocket;
        testSocket.connectToServer("SpeedyNote_SingleInstance");
        
        // Wait briefly for connection - reduced timeout for faster response
        if (!testSocket.waitForConnected(500)) {
            // No server responding, definitely stale shared memory
            #ifdef Q_OS_MACOS
            // qDebug() << "Detected stale shared memory on macOS, attempting cleanup...";
            #else
            // qDebug() << "Detected stale shared memory on Linux, attempting cleanup...";
            #endif
            
            // Delete current shared memory object and create a fresh one
            delete sharedMemory;
            sharedMemory = new QSharedMemory("SpeedyNote_SingleInstance");
            
            // Try to attach to the existing segment and then detach to clean it up
            if (sharedMemory->attach()) {
                sharedMemory->detach();
                
                // Create a new shared memory object again after cleanup
                delete sharedMemory;
                sharedMemory = new QSharedMemory("SpeedyNote_SingleInstance");
                
                // Now try to create again
                if (sharedMemory->create(1)) {
                    // qDebug() << "Successfully cleaned up stale shared memory";
                    return false; // We're now the first instance
                }
            }
            
            #ifdef Q_OS_LINUX
            // If attach failed on Linux, try more aggressive cleanup
            // This handles the case where the segment exists but is corrupted
            delete sharedMemory;
            sharedMemory = nullptr;
            
            // Use system command to remove stale shared memory (last resort)
            // Run this asynchronously to avoid blocking the startup
            QProcess *cleanupProcess = new QProcess();
            cleanupProcess->start("sh", QStringList() << "-c" << "ipcs -m | grep $(whoami) | awk '/SpeedyNote/{print $2}' | xargs -r ipcrm -m");
            
            // Clean up the process when it finishes
            QObject::connect(cleanupProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                           cleanupProcess, &QProcess::deleteLater);
            
            // Create fresh shared memory object
            sharedMemory = new QSharedMemory("SpeedyNote_SingleInstance");
            if (sharedMemory->create(1)) {
                // qDebug() << "Cleaned up stale shared memory using system command";
                return false;
            }
            
            // If we still can't create, log the issue
            qWarning() << "Failed to clean up stale shared memory on Linux. Manual cleanup may be required.";
            #endif
            
            #ifdef Q_OS_MACOS
            // On macOS, if attach/detach didn't work, the memory is truly stale
            // Just force create by using a new instance
            delete sharedMemory;
            sharedMemory = new QSharedMemory("SpeedyNote_SingleInstance");
            if (sharedMemory->create(1)) {
                return false;
            }
            // If still failing, log but allow app to run anyway (better than locking out)
            qWarning() << "Failed to clean up stale shared memory on macOS";
            // Force it to work by assuming we're the only instance
            return false;
            #endif
        } else {
            // Server is responding, there's actually another instance running
            testSocket.disconnectFromServer();
        }
    }
#endif
    
    // Another instance is running (or cleanup failed)
    return true;
#endif // !Q_OS_ANDROID
}

bool MainWindow::sendToExistingInstance(const QString &filePath)
{
    QLocalSocket socket;
    socket.connectToServer("SpeedyNote_SingleInstance");
    
    if (!socket.waitForConnected(3000)) {
        return false; // Failed to connect to existing instance
    }
    
    // Send the file path to the existing instance
    QByteArray data = filePath.toUtf8();
    socket.write(data);
    socket.waitForBytesWritten(3000);
    socket.disconnectFromServer();
    
    return true;
}

void MainWindow::setupSingleInstanceServer()
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || defined(Q_OS_HARMONY)
    // No counterpart to isInstanceRunning() on these platforms, so there is
    // nothing for the peer socket to serve.
    return;
#else
    localServer = new QLocalServer(this);
    
    // Remove any existing server (in case of improper shutdown)
    QLocalServer::removeServer("SpeedyNote_SingleInstance");
    
    // Start listening for new connections
    if (!localServer->listen("SpeedyNote_SingleInstance")) {
        qWarning() << "Failed to start single instance server:" << localServer->errorString();
        return;
    }
    
    // Connect to handle new connections
    connect(localServer, &QLocalServer::newConnection, this, &MainWindow::onNewConnection);
#endif
}

void MainWindow::onNewConnection()
{
    QLocalSocket *clientSocket = localServer->nextPendingConnection();
    if (!clientSocket) return;
    
    // Set up the socket to auto-delete when disconnected
    clientSocket->setParent(this); // Ensure proper cleanup
    
    // Use QPointer for safe access in lambdas
    QPointer<QLocalSocket> socketPtr(clientSocket);
    
    // Handle data reception with improved error handling
    connect(clientSocket, &QLocalSocket::readyRead, this, [this, socketPtr]() {
        if (!socketPtr || socketPtr->state() != QLocalSocket::ConnectedState) {
            return; // Socket was deleted or disconnected
        }
        
        QByteArray data = socketPtr->readAll();
        QString command = QString::fromUtf8(data);
        
        if (!command.isEmpty()) {
            // Use QTimer::singleShot to defer processing to avoid signal/slot conflicts
            QTimer::singleShot(0, this, [this, command]() {
                // Bring window to front and focus (already on main thread)
                raise();
                activateWindow();
                
                // REMOVED MW5.6: .spn format deprecated - only handle regular file opening
                    openFileInNewTab(command);
            });
        }
        
        // Close the connection after processing with a small delay
        QTimer::singleShot(10, this, [socketPtr]() {
            if (socketPtr && socketPtr->state() == QLocalSocket::ConnectedState) {
                socketPtr->disconnectFromServer();
            }
        });
    });
    
    // Handle connection errors
    connect(clientSocket, QOverload<QLocalSocket::LocalSocketError>::of(&QLocalSocket::errorOccurred),
            this, [socketPtr](QLocalSocket::LocalSocketError error) {
        Q_UNUSED(error);
        if (socketPtr) {
            socketPtr->disconnectFromServer();
        }
    });
    
    // Clean up when disconnected
    connect(clientSocket, &QLocalSocket::disconnected, clientSocket, &QLocalSocket::deleteLater);
    
    // Set a reasonable timeout (3 seconds) with safe pointer
    QTimer::singleShot(3000, this, [socketPtr]() {
        if (socketPtr && socketPtr->state() != QLocalSocket::UnconnectedState) {
            socketPtr->disconnectFromServer();
        }
    });
}

// Static cleanup method for signal handlers and emergency cleanup
void MainWindow::cleanupSharedResources()
{
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
    // Minimal cleanup to avoid Qt conflicts
    if (sharedMemory) {
        if (sharedMemory->isAttached()) {
            sharedMemory->detach();
        }
        delete sharedMemory;
        sharedMemory = nullptr;
    }
    
    // Remove local server
    QLocalServer::removeServer("SpeedyNote_SingleInstance");
#endif
    
// Not on HarmonyOS: ipcs/ipcrm are absent there, and its QSharedMemory is POSIX
// rather than System V, so this would be a pointless subprocess at every exit.
#if defined(Q_OS_LINUX) && !defined(Q_OS_HARMONY)
    // On Linux, try to clean up stale shared memory segments
    // Use system() instead of QProcess to avoid Qt dependencies in cleanup
    int ret = system("ipcs -m | grep $(whoami) | awk '/SpeedyNote/{print $2}' | xargs -r ipcrm -m 2>/dev/null");
    (void)ret; // Explicitly ignore return value
#endif

#ifdef Q_OS_MACOS
    // On macOS, QSharedMemory uses POSIX shared memory which should auto-cleanup
    // but we can force removal of the underlying file just to be sure
    // QSharedMemory on macOS creates files in /var/tmp or similar
    // The removeServer above should handle the local socket cleanup
#endif
}

bool MainWindow::isOpenAs(const Document* doc, const QString& documentId,
                          const QString& bundlePath) const
{
    if (!doc || doc->id != documentId) {
        return false;
    }
    // Up to 2.0.0-alpha1, duplicated and imported notebooks kept the id. They are
    // two different ones as long as both folders exist.
    const QString openPath = m_documentManager ? m_documentManager->documentPath(const_cast<Document*>(doc))
                                               : QString();
    return bundlePath.isEmpty() || openPath.isEmpty() || !QFileInfo::exists(openPath)
        || QFileInfo(openPath).canonicalFilePath() == QFileInfo(bundlePath).canonicalFilePath();
}

bool MainWindow::closeDocumentById(const QString& documentId, bool discardChanges,
                                   const QString& bundlePath)
{
    if (!m_splitViewManager) return true;

    bool result = true;
    bool found = false;
    m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane) {
        if (found) return;
        for (int i = 0; i < tm->tabCount(); ++i) {
            Document* doc = tm->documentAt(i);
            if (isOpenAs(doc, documentId, bundlePath)) {
                found = true;
                if (!discardChanges && m_documentManager && !saveBeforeClosing(doc)) {
                    result = false;
                    return;
                }
                // Close the tab via the owning TabManager
                tm->closeTab(i);
                return;
            }
        }
    });
    
    return result;
}

void MainWindow::openFileInNewTab(const QString &filePath)
{
    // ==========================================================================
    // SINGLE SOURCE OF TRUTH for opening documents
    // ==========================================================================
    // This is THE implementation for opening any document type into a new tab.
    // All entry points (Launcher, "+" menu, shortcuts, command line) should
    // call this function to ensure consistent behavior.
    //
    // Handles: PDFs, .snb bundles
    // Performs: Load → Create Tab → Switch → Position (mode-specific)
    // ==========================================================================
    
    if (filePath.isEmpty()) {
        return;
    }
    
    if (!m_documentManager || !tabManager()) {
        qWarning() << "openFileInNewTab: DocumentManager or TabManager not initialized";
        return;
    }
    
    QFileInfo fileInfo(filePath);
    if (!fileInfo.exists()) {
        QMessageBox::warning(this, tr("File Not Found"),
            tr("The file does not exist:\n%1").arg(filePath));
        return;
    }
    
    // Step 0: Check for duplicate documents (by ID, not path) across both panes
    QString suffix = fileInfo.suffix().toLower();
    if (suffix == "pdf") {
        // What was written on it the last time is where the user expects it
        if (const QString notes = DocumentManager::unnamedNotebookOf(filePath); !notes.isEmpty()) {
            openFileInNewTab(notes);
            return;
        }
    }
    if (suffix == "snb" || fileInfo.isDir()) {
        QString docId = Document::peekBundleId(filePath);
        if (!docId.isEmpty() && m_splitViewManager) {
            bool found = false;
            m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane pane) {
                if (found) return;
                for (int i = 0; i < tm->tabCount(); ++i) {
                    Document* existingDoc = tm->documentAt(i);
                    if (isOpenAs(existingDoc, docId, filePath)) {
                        TabBar* bar = (pane == SplitViewManager::Left)
                            ? m_splitViewManager->leftTabBar()
                            : m_splitViewManager->rightTabBar();
                        if (bar) bar->setCurrentIndex(i);
                        m_splitViewManager->setActivePane(pane);
                        m_documentManager->setDocumentPath(existingDoc, filePath);
                        found = true;
                        return;
                    }
                }
            });
            if (found) return;
        }
    }
    
    // Step 1: Load document via DocumentManager
    // DocumentManager handles all file types and manages document lifecycle
    QString loadError;
    Document* doc = m_documentManager->loadDocument(filePath, &loadError);
    if (!doc) {
        QString text = tr("Failed to open file:\n%1").arg(filePath);
        if (!loadError.isEmpty()) {
            text += QStringLiteral("\n\n") + loadError;
        }
        QMessageBox::critical(this, tr("Open Error"), text);
        return;
    }
    
    // Step 2: Set document name from file/folder if not already set
    if (doc->name.isEmpty()) {
        doc->name = fileInfo.baseName();
        // Remove .snb suffix if present
        if (doc->name.endsWith(".snb", Qt::CaseInsensitive)) {
            doc->name.chop(4);
        }
    }
    
    // Step 3: Create new tab (TabManager creates DocumentViewport internally)
    int tabIndex = tabManager()->createTab(doc, doc->displayName());
    
    if (tabIndex < 0) {
        QMessageBox::critical(this, tr("Open Error"),
            tr("Failed to create tab for:\n%1").arg(filePath));
        return;
    }
    
    // Step 4: createTab already switches to the new tab
    
    if (const int recovered = doc->recoveredPageCount(); recovered > 0) {
        // Once the tab is visible, and not in the way of whoever called this
        QTimer::singleShot(0, this, [this, recovered] {
            QMessageBox::information(this, tr("Pages Recovered"),
                tr("SpeedyNote was closed unexpectedly before this notebook was saved.\n\n"
                   "%n page(s) were recovered and added at the end.", nullptr, recovered));
        });
    }
    
    if (const QString setAside = doc->setAsideFile(); !setAside.isEmpty()) {
        QTimer::singleShot(0, this, [this, setAside] {
            QMessageBox::information(this, tr("Also Changed by SpeedyNote 1.x"),
                tr("An older SpeedyNote has saved into this notebook after it was changed to the new format. "
                   "What it changed on pages is here. Its list of pages was kept in the notebook's folder as\n%1\n\n"
                   "Please use SpeedyNote 2 for this notebook on all your devices.").arg(setAside));
        });
    }
    
    // Step 5: Mode-specific initial positioning
    // Use QTimer::singleShot(0) to ensure viewport geometry is ready
    bool isEdgeless = doc->isEdgeless();
    if (isEdgeless) {
        // Edgeless: Only set default position if document has no saved position
        // Documents with saved positions will have their position restored by DocumentViewport
        if (doc->edgelessLastPosition().isNull()) {
            QTimer::singleShot(0, this, [this, tabIndex]() {
                if (tabManager()) {
                    DocumentViewport* viewport = tabManager()->viewportAt(tabIndex);
                    if (viewport) {
                        // New document: center on origin (offset by a small margin)
                        viewport->setPanOffset(QPointF(-100, -100));
                    }
                }
            });
        }
        // else: Document has saved position - DocumentViewport::showEvent/resizeEvent will restore it
    } else {
        // Paged: Center content horizontally within the viewport
        centerViewportContent(tabIndex);
    }
    /*
    // Step 6: Log success
    if (isEdgeless) {
        qDebug() << "openFileInNewTab: Opened edgeless canvas with" 
                 << doc->tileIndexCount() << "tiles indexed from" << filePath;
    } else {
        qDebug() << "openFileInNewTab: Opened paged document with" 
                 << doc->pageCount() << "pages from" << filePath;
    }
    */
}

void MainWindow::showOpenPdfDialog()
{
    // Phase P.4: Public wrapper for opening PDF via file dialog
    // Calls the internal openPdfDocument() which shows a file dialog
    openPdfDocument();
}

// ========== Phase P.4.2: Launcher Interface Methods ==========

bool MainWindow::hasOpenDocuments() const
{
    return m_splitViewManager && m_splitViewManager->totalTabCount() > 0;
}

bool MainWindow::switchToDocument(const QString& bundlePath)
{
    if (bundlePath.isEmpty() || !m_splitViewManager || !m_documentManager) {
        return false;
    }
    
    QString normalizedPath = QFileInfo(bundlePath).absoluteFilePath();
    
    // Search through all open tabs across both panes
    bool found = false;
    m_splitViewManager->forEachTabManager([&](TabManager* tm, SplitViewManager::Pane pane) {
        if (found) return;
        for (int i = 0; i < tm->tabCount(); ++i) {
            Document* doc = tm->documentAt(i);
            if (!doc) continue;
            
            QString docPath = m_documentManager->documentPath(doc);
            if (docPath.isEmpty()) continue;
            
            if (QFileInfo(docPath).absoluteFilePath() == normalizedPath) {
                TabBar* bar = (pane == SplitViewManager::Left)
                    ? m_splitViewManager->leftTabBar()
                    : m_splitViewManager->rightTabBar();
                if (bar) bar->setCurrentIndex(i);
                m_splitViewManager->setActivePane(pane);
#ifdef SPEEDYNOTE_DEBUG
                qDebug() << "MainWindow::switchToDocument: Switched to existing tab for" << bundlePath;
#endif
                found = true;
                return;
            }
        }
    });
    
    return found;
}

void MainWindow::bringToFront()
{
    // The canonical "MainWindow comes forward" entry point, so it is where the
    // switch direction is recorded for the paths that do not call switchTo().
    HarmonyWindowSwitch::setLauncherInFront(false);

    // Phase P.4.5: Fade in if window was hidden
    bool wasHidden = !isVisible();
    
    if (wasHidden) {
        // Start with opacity 0 and animate to 1
        setWindowOpacity(0.0);
    }
    
    show();
    raise();
    activateWindow();
    
    if (m_navigationBar) {
        m_navigationBar->setFullscreenChecked(isFullScreen());
    }
    
    if (wasHidden) {
        auto* fadeIn = new QPropertyAnimation(this, "windowOpacity");
        fadeIn->setDuration(150);
        fadeIn->setStartValue(0.0);
        fadeIn->setEndValue(1.0);
        fadeIn->setEasingCurve(QEasingCurve::OutCubic);
        fadeIn->start(QAbstractAnimation::DeleteWhenStopped);
    }
}

