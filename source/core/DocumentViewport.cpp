// ============================================================================
// DocumentViewport - Implementation
// ============================================================================
// Part of the new SpeedyNote document architecture (Phase 1.3.1)
// ============================================================================

#include "DocumentViewport.h"
#include "../viewport/QPainterCanvasRenderer.h"
#include "../viewport/tools/StrokeTiles.h"
#include "../viewport/tools/LegacyToolController.h"
#include "../viewport/tools/PanController.h"
#include "../viewport/tools/PenController.h"
#include "../viewport/tools/EraserController.h"
#include "../viewport/tools/LassoController.h"
#include "../viewport/tools/ObjectSelectController.h"
#include "DarkModeUtils.h"
#include "TouchGestureHandler.h"
// Note: ShortcutManager.h no longer needed here - all shortcuts handled by MainWindow
#include "MarkdownNote.h"           // Phase M.2: For markdown note creation
#include "../ui/MenuPopup.h"
#include "../layers/VectorLayer.h"
#include "../pdf/PdfProvider.h"     // Use abstract interface, not concrete impl
#include "../objects/ImageObject.h"
#include "../objects/LinkObject.h"
#include "../objects/OcrTextObject.h"  // Phase 1D: OCR text object deletion
#include "../objects/TextBoxObject.h"
#include "../ui/banners/MissingPdfBanner.h"  // Phase R.3: Missing PDF notification
#include "../ui/panels/InlineTextBoxEditor.h"
#include "../ui/panels/LinkObjectBar.h"
#include "../ui/panels/TextBoxFormatBar.h"
#include "../ui/widgets/ActionBarButton.h"
#include "../../markdown/qmarkdowntextedit.h"

#include <QPaintEvent>
#include <QRegion>
#include <QResizeEvent>
#include <QMouseEvent>
#include <QContextMenuEvent>
#include <QTabletEvent>
#include <QWheelEvent>
#include <QKeyEvent>
#include "../compat/qt_compat.h"  // Qt5/Qt6 event position shims
#include <QtMath>     // qSin/qCos/qDegreesToRadians for rotated objects
#include <cmath>      // For std::floor, std::ceil
#include <algorithm>  // For std::remove_if
#include <limits>
#include <climits>    // For INT_MIN (Phase O3.5.5: affinity filtering)
#include <set>        // For touched-container tracking (Phase M.9)
#include <QUuid>      // For stroke IDs
#include <QSet>       // For efficient ID lookup in eraseAt
#include <QClipboard>     // For clipboard access (O2.4)
#include <QGuiApplication> // For clipboard access (O2.4)
#include <QScreen>         // For refresh rate in the perf HUD context
#include <QApplication>    // For focusWidget() - text input focus check
#include <QLineEdit>       // For text input focus check
#include <QTextEdit>       // For text input focus check
#include <QPlainTextEdit>  // For text input focus check
#include <QSignalBlocker>
#include <QElapsedTimer>  // For double/triple click detection (Phase A)
#include <QFile>
#include <QMimeData>      // For clipboard content type check (O2.4)
#include <QDragEnterEvent> // Plan D2: cross-document page-transfer drops
#include <QDragMoveEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include "PageTransferMime.h"

#include <QDesktopServices>  // For opening URLs (Phase C.4.3)
#include <QUrl>              // For URL handling (Phase C.4.3)
#include <QTextDocument>
#include <QTextCursor>
#include <QAbstractTextDocumentLayout>
#include <QMenu>             // For addLinkToSlot menu (Phase C.5.3 - temporary)
#include "../ui/ThemeColors.h"
#include <QInputDialog>      // For URL input dialog (Phase C.5.3 - temporary)

// ===== Constants =====

// PDF uses 72 DPI, Page uses 96 DPI - scale factor for coordinate conversion
static constexpr qreal PAGE_TO_PDF_SCALE = 72.0 / 96.0;  // Page coords → PDF coords

// Note: eventMatchesAction() helper was removed - all keyboard shortcuts
// are now handled by MainWindow's QShortcut system for focus-independent operation.

// ===== Constructor & Destructor =====

DocumentViewport::DocumentViewport(QWidget* parent)
    : QWidget(parent)
{
    // R1: the camera reads the widget's size on demand, so it is never stale
    // (a hidden widget's size changes without a resize event until shown).
    m_camera.setViewportSizeSource([this] { return QSizeF(size()); });
    // R1 Phase 3: paintEvent builds a CanvasScene, this draws it
    m_renderer = std::make_unique<QPainterCanvasRenderer>();
    // R1 Phases 4-5: tool controllers. The tools not moved yet are in the
    // legacy controller.
    m_legacyTool = std::make_unique<LegacyToolController>(*this);
    m_panTool = std::make_unique<PanController>(services());
    m_penTool = std::make_unique<PenController>(services());
    m_eraserTool = std::make_unique<EraserController>(services());
    m_lassoTool = std::make_unique<LassoController>(services());
    m_objectTool = std::make_unique<ObjectSelectController>(services(), objectHost());
    // Space below the last page for the add-page button (see addPageBandHeight()).
    m_camera.setTrailingBandPixels(2 * ADD_PAGE_BUTTON_GAP + ActionBarButton::BUTTON_SIZE);

    // Enable mouse tracking for hover effects (future)
    setMouseTracking(true);
    
    // Accept tablet events
    setAttribute(Qt::WA_TabletTracking, true);
    
    // Enable touch events for touch gesture support (pan, zoom)
    // Note: Touch-synthesized mouse events are still rejected in mouse handlers
    // to prevent touch from triggering drawing (drawing is stylus/mouse only)
    setAttribute(Qt::WA_AcceptTouchEvents, true);
    
    // Plan D2: accept cross-document page-transfer drops onto the canvas.
    setAcceptDrops(true);
    
    // Set focus policy for keyboard shortcuts
    setFocusPolicy(Qt::StrongFocus);
    
    // This widget is a drawing canvas, not a text input field.
    // Explicitly disable input method so that setFocus() on Android doesn't
    // ping the InputMethodManager (which adds ~50-100ms latency on slow devices).
    setAttribute(Qt::WA_InputMethodEnabled, false);
    
    // Performance: we paint the entire widget ourselves (background + pages), so tell Qt
    // not to auto-erase before paintEvent. This eliminates a redundant full-screen fill
    // per frame, which matters on Android where each pixel write goes through an extra
    // buffer copy to the Surface.
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAutoFillBackground(false);
    
    // R2: PDF tiles are rendered and cached app-wide; repaint when ours arrive.
    connect(&PdfTileCache::instance(), &PdfTileCache::tilesReady,
            this, &DocumentViewport::onPdfTilesReady);

    connect(this, &DocumentViewport::zoomChanged, this,
            [this]() {
        updateInlineTextEditorGeometry();
        updateTextBoxFormatBarGeometry();
        updateLinkObjectBarGeometry();
        updateAddPageButtonGeometry();
    });
    connect(this, &DocumentViewport::panChanged, this,
            [this]() {
        updateInlineTextEditorGeometry();
        updateTextBoxFormatBarGeometry();
        updateLinkObjectBarGeometry();
        updateAddPageButtonGeometry();
    });
    connect(this, &DocumentViewport::objectSelectionChanged,
            this, &DocumentViewport::syncTextBoxFormatBar);
    connect(this, &DocumentViewport::textBoxLayoutCommitted,
            this, &DocumentViewport::syncTextBoxFormatBar);
    connect(this, &DocumentViewport::objectSelectionChanged,
            this, &DocumentViewport::syncLinkObjectBar);
    // Slot contents can change without the selection changing (adding a URL or
    // markdown note, clearing a slot), so the buttons need this second trigger.
    connect(this, &DocumentViewport::linkSlotsChanged,
            this, &DocumentViewport::syncLinkObjectBar);

    // Scroll-settle timer (SP1) - defers heavy housekeeping (preload/evict) until
    // the immediate-pan route (wheel/touchpad/scroll-bar) stops for a beat.
    m_scrollSettleTimer = new QTimer(this);
    m_scrollSettleTimer->setSingleShot(true);
    m_scrollSettleTimer->setInterval(SCROLL_SETTLE_MS);
    connect(m_scrollSettleTimer, &QTimer::timeout, this, &DocumentViewport::onScrollSettled);
    
    // Gesture timeout timer - fallback for detecting gesture end (zoom or pan)
    m_gestureTimeoutTimer = new QTimer(this);
    m_gestureTimeoutTimer->setSingleShot(true);
    connect(m_gestureTimeoutTimer, &QTimer::timeout, this, &DocumentViewport::onGestureTimeout);
    
    // Touch gesture handler (encapsulates pan/zoom/tap logic)
    m_touchHandler = new TouchGestureHandler(this, this);
    
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    // Handle app suspend/resume (screen lock, home button, etc.)
    // Resets touch state when app returns to foreground to fix gesture reliability
    connect(qApp, &QGuiApplication::applicationStateChanged,
            this, &DocumentViewport::onApplicationStateChanged);
#endif
    
    // Focus-cache rebuild debounce. When the user is panning or zooming we
    // skip Focus tier (cache-free Direct render) so we don't rebuild the
    // viewport-clipped pixmap every frame. After 150 ms of stillness we
    // clear the suspend flag and trigger one more paint that lets the focus
    // cache build (and stays built across subsequent stationary paints).
    m_focusRebuildTimer = new QTimer(this);
    m_focusRebuildTimer->setSingleShot(true);
    connect(m_focusRebuildTimer, &QTimer::timeout, this, [this]() {
        m_focusCacheSuspended = false;
        update();
    });

    // Tablet hover timer - detects when stylus leaves viewport by timeout
    // When stylus hovers to another widget, we stop receiving TabletMove events.
    // This timer fires if no tablet hover event received within the interval.
    m_tabletHoverTimer = new QTimer(this);
    m_tabletHoverTimer->setSingleShot(true);
    m_tabletHoverTimer->setInterval(100);  // 100ms - short enough to feel responsive
    connect(m_tabletHoverTimer, &QTimer::timeout, this, [this]() {
        // No tablet hover event received - stylus must have left
        if (m_pointerInViewport && !m_input.pointerActive()) {
            m_pointerInViewport = false;
            
            // Hide the eraser cursor
            m_eraserTool->pointerLeft();
        }
    });
    
}

DocumentViewport::~DocumentViewport()
{
    closeTextBoxFormatPopups(true);
    closeLinkObjectBarPopups(true);
    finishTextBoxFormatInteraction(true);
    commitInlineTextEdit();

    // Stop gesture timer
    if (m_gestureTimeoutTimer) {
        m_gestureTimeoutTimer->stop();
    }
    
    // Stop tablet hover timer (prevents lambda firing during destruction)
    if (m_tabletHoverTimer) {
        m_tabletHoverTimer->stop();
    }

    // Stop focus-cache rebuild debounce (prevents lambda from firing during
    // destruction and dereferencing this).
    if (m_focusRebuildTimer) {
        m_focusRebuildTimer->stop();
    }
    
    // Stop touch handler gestures (including inertia timer)
    // Must happen before m_gesture.reset() to avoid accessing stale gesture state
    if (m_touchHandler) {
        m_touchHandler->setMode(TouchGestureMode::Disabled);
    }
    
    // Drop this viewport's PDF tile requests and its share of the tile budget.
    // existingInstance(): never create the cache during shutdown.
    if (PdfTileCache* cache = PdfTileCache::existingInstance()) {
        cache->removeViewport(pdfRequesterId());
    }
    
    // Clear gesture cached frame (releases memory)
    m_gesture.reset();
    
    // ========== MEMORY FIX: Explicit cache cleanup ==========
    // While these should be cleaned up automatically by member destructors,
    // explicitly clearing them before destruction ensures:
    // 1. Qt's implicit sharing is broken before any other cleanup
    // 2. Large allocations are freed in a deterministic order
    // 3. Any circular references are broken
    
    // Clear stroke rendering caches (and the lasso's selection snapshot)
    m_lassoTool->releaseCaches();
    m_penTool->releaseCaches();
    
    // Clear text/link caches
    m_textBoxCache.clear();
    m_textBoxCache.squeeze();
    m_linkCache.clear();
    m_linkCache.squeeze();
    
    // Clear undo/redo stacks (can hold stroke data)
    m_undoStack.clear();
    m_redoStack.clear();
    
    // Unbind the camera before the document pointer goes away
    m_camera.setDocument(nullptr);
    m_objectLocator.setDocument(nullptr);
    
    // Clear document pointer to prevent any dangling access
    m_document = nullptr;
}

// ===== Document Management =====

void DocumentViewport::setDocument(Document* doc)
{
    if (m_document == doc) {
        return;
    }
    m_residency.clear();  // tracked pages belong to the outgoing document

    closeTextBoxFormatPopups(true);
    closeLinkObjectBarPopups(true);
    finishTextBoxFormatInteraction(true);
    commitInlineTextEdit();
    // The session's target belongs to the outgoing document and the undo stacks
    // are cleared below, so there is nothing to commit into.
    discardHighlightAdjust();
    // Same reasoning: a position link is intra-document, so its armed origin
    // means nothing once the document changes.
    m_positionPairing.clear();
    
    // End any active gesture (cached frame is from old document)
    if (m_gesture.isActive()) {
        m_gesture.reset();
        m_gestureTimeoutTimer->stop();
    }
    m_input.resetKeyTracking();  // Held keys belong to the old document
    
    // An eraser gesture refers to the outgoing document and the undo stacks
    // are cleared below, so drop it rather than commit into them.
    m_eraserTool->cancelGesture(false);

    // Cancel live object previews while their source objects are still valid,
    // then clear selection before changing m_document to avoid dangling access.
    m_objectTool->cancelObjectPointerGesture();
    bool hadSelection = m_objectTool->dropSelectionSilently();
    
    // Clear undo/redo stacks (actions refer to old document)
    bool hadUndo = canUndo();
    bool hadRedo = canRedo();
    m_undoStack.clear();
    m_redoStack.clear();
    
    m_document = doc;
    m_camera.setDocument(doc);
    m_objectLocator.setDocument(doc);
    
    // Emit selection changed signal after document change
    if (hadSelection) {
        emit objectSelectionChanged();
    }
    
    // Emit signals if undo/redo availability changed
    if (hadUndo) emit undoAvailableChanged(false);
    if (hadRedo) emit redoAvailableChanged(false);
    
    // Invalidate caches for new document. PDF tiles live in the app-wide
    // cache (keyed by file), so only the resolved pages and this viewport's
    // queued requests are dropped.
    m_pdfPageRefs.clear();
    if (PdfTileCache* cache = PdfTileCache::existingInstance()) {
        cache->bumpGeneration(pdfRequesterId());
    }
    // (The camera's layout was invalidated when it was bound to the document.)
    
    // Phase A: Clear text selection (refers to old document's text boxes)
    bool hadTextSelection = m_textSelection.isValid();
    m_textSelection.clear();
    if (hadTextSelection) {
        emit textSelectionChanged(false);
    }
    clearTextBoxCache();
    clearLinkCache();  // Phase D.1
    // Drop OCR block cache so hit-testing doesn't reuse stale rects from the
    // previous document (also resets m_ocrBlockCacheTileVersion so the next
    // edgeless press forces a fresh rebuild against the new document's
    // tileLoadVersion stream).
    invalidateOcrBlockCache();
    
    // Reset view state
    m_camera.setZoom(1.0);
    m_camera.setPan(QPointF(0, 0));
    m_currentPageIndex = 0;
    m_needsPositionRestore = false;  // Reset deferred restore flag for new document
    m_edgelessPositionHistory.clear();  // Clear old position history for new document
    
    // Track if we need to defer update for edgeless position restore
    bool deferUpdateForEdgeless = false;
    
    // If document exists, restore last accessed page/position or set initial view
    if (m_document) {
        if (m_document->isEdgeless()) {
            // Phase 4: Restore edgeless position from document
            QPointF lastPos = m_document->edgelessLastPosition();
            
            // If there's a saved position, defer update and restore in showEvent
            // This ensures the first paint uses the correct pan offset
            if (!lastPos.isNull()) {
                deferUpdateForEdgeless = true;
                // NOTE: We can't calculate the correct pan offset here because
                // width() and height() may not be valid yet. Just set the flag
                // and let showEvent do the proper restore.
            }
            
            // If widget is already visible with valid dimensions, restore now
            // Otherwise mark for restore in showEvent/resizeEvent
            if (isVisible() && width() > 0 && height() > 0) {
                // Widget is visible with valid dimensions - restore now
                applyRestoredEdgelessPosition();
                // Don't set flag - we already restored
            } else {
                // Widget not yet visible - restore in showEvent/resizeEvent
                m_needsPositionRestore = true;
            }
        } else if (m_document->lastAccessedPage > 0) {
            m_currentPageIndex = qMin(m_document->lastAccessedPage, 
                                       m_document->pageCount() - 1);
            
            // Defer scrollToPage to next event loop iteration
            // This ensures the widget has correct dimensions before calculating scroll position
            if (m_currentPageIndex > 0) {
                QTimer::singleShot(0, this, [this, pageToRestore = m_currentPageIndex]() {
                    if (m_document && pageToRestore < m_document->pageCount()) {
                        scrollToPage(pageToRestore);
#ifdef SPEEDYNOTE_DEBUG
                        qDebug() << "Restored last accessed page:" << pageToRestore;
#endif
                    }
                });
            }
        } else {
            // New paged document: zoom to fit page width
            // Deferred to ensure widget has correct dimensions
            QTimer::singleShot(0, this, [this]() {
                if (m_document && !m_document->isEdgeless()) {
                    zoomToWidth();
                }
            });
        }
    }
    
    // Trigger repaint (skip for edgeless with saved position - restore will trigger it)
    if (!deferUpdateForEdgeless) {
        update();
    }
    
    // Emit signals
    emit zoomChanged(m_camera.zoom());
    emit panChanged(m_camera.pan());
    emit currentPageChanged(m_currentPageIndex);
    emitScrollFractions();
    syncTextBoxFormatBar();
    syncLinkObjectBar();
    // Paged and edgeless documents disagree about whether the button exists at
    // all, so a document swap has to re-decide rather than just reposition.
    syncAddPageButton();
}

// ===== PDF source warning banner =====

void DocumentViewport::showPdfSourceWarning(int sourceCount, int affectedPages,
                                            const QString& singleSourceName,
                                            const QString& warningSignature)
{
    const int reserveBefore = topBannerReserve();

    m_pdfWarningSourceCount = sourceCount;
    m_pdfWarningAffectedPages = affectedPages;
    m_pdfWarningSingleName = singleSourceName;
    m_pdfWarningSignature = warningSignature;

    emit pdfWarningChanged();
    // Only when the strip genuinely appears or disappears. A re-show carrying
    // the same signature must not make top-anchored overlays jump.
    if (topBannerReserve() != reserveBefore) emit topBannerReserveChanged();
}

void DocumentViewport::hidePdfSourceWarning()
{
    const int reserveBefore = topBannerReserve();

    m_pdfWarningSignature.clear();
    m_dismissedPdfWarningSignature.clear();

    emit pdfWarningChanged();
    if (topBannerReserve() != reserveBefore) emit topBannerReserveChanged();
}

DocumentViewport::PdfWarning DocumentViewport::pdfWarning() const
{
    PdfWarning w;
    w.visible = !m_pdfWarningSignature.isEmpty()
             && m_dismissedPdfWarningSignature != m_pdfWarningSignature;
    w.sourceCount = m_pdfWarningSourceCount;
    w.affectedPages = m_pdfWarningAffectedPages;
    w.singleSourceName = m_pdfWarningSingleName;
    return w;
}

void DocumentViewport::dismissPdfSourceWarning()
{
    if (m_pdfWarningSignature.isEmpty()) return;
    if (m_dismissedPdfWarningSignature == m_pdfWarningSignature) return;

    m_dismissedPdfWarningSignature = m_pdfWarningSignature;

    emit pdfWarningChanged();
    emit topBannerReserveChanged();
}

int DocumentViewport::topBannerReserve() const
{
    // Derived from the state, not from the widget, which the viewport no longer
    // owns. Reporting a dismissed warning as gone while its slide-out is still
    // playing is deliberate: a top-anchored overlay settles in one move instead
    // of chasing the animation in either direction.
    return pdfWarning().visible ? MissingPdfBanner::BANNER_HEIGHT : 0;
}

// ===== Theme / Dark Mode =====

void DocumentViewport::setDarkMode(bool dark)
{
    if (m_isDarkMode == dark) {
        return;
    }
    
    m_isDarkMode = dark;
    
    // Cache background color to avoid recalculating on every paint
    // Dark mode: dark gray, Light mode: light gray
    // Unified gray colors: dark #4d4d4d (secondary), light #D0D0D0 (secondary)
    m_backgroundColor = dark ? QColor(0x4d, 0x4d, 0x4d) : QColor(0xD0, 0xD0, 0xD0);
    
    // Update palette for auto-fill background
    QPalette pal = palette();
    pal.setColor(QPalette::Window, m_backgroundColor);
    setPalette(pal);
    
    // PDF dark mode depends on overall dark mode. The tile style changes, so
    // new tiles are requested; old-style tiles stand in until they arrive.
    if (m_pdfDarkModeEnabled) {
        PdfTileCache::instance().bumpGeneration(pdfRequesterId());
    }

    if (m_textBoxFormatBar)
        m_textBoxFormatBar->setDarkMode(dark);
    if (m_linkObjectBar)
        m_linkObjectBar->setDarkMode(dark);
    if (m_addPageButton)
        m_addPageButton->setDarkMode(dark);
    if (m_inlineTextBoxEditor && m_inlineEditSession.active)
        updateInlineTextEditorGeometry();
    updateTextBoxFormatBarGeometry();
    updateLinkObjectBarGeometry();
    updateAddPageButtonGeometry();

    // Trigger repaint
    update();
}

void DocumentViewport::setPdfDarkModeEnabled(bool enabled)
{
    if (m_pdfDarkModeEnabled == enabled) {
        return;
    }
    m_pdfDarkModeEnabled = enabled;

    // New tile style: drop queued requests of the old one; old tiles stand in.
    PdfTileCache::instance().bumpGeneration(pdfRequesterId());
    update();
}

void DocumentViewport::setSkipImageMasking(bool skip)
{
    if (m_skipImageMasking == skip) {
        return;
    }
    m_skipImageMasking = skip;

    if (m_isDarkMode && m_pdfDarkModeEnabled) {
        PdfTileCache::instance().bumpGeneration(pdfRequesterId());
        update();
    }
}

// ===== Layout =====

void DocumentViewport::setLayoutMode(LayoutMode mode)
{
    if (m_camera.layoutMode() == mode) {
        return;
    }
    
    // Before switching: get the page currently at viewport center
    int currentPage = m_currentPageIndex;
    qreal oldPageY = 0;
    if (m_document && !m_document->isEdgeless() && currentPage >= 0) {
        oldPageY = pagePosition(currentPage).y();
    }
    
    LayoutMode oldMode = m_camera.layoutMode();
    m_camera.setLayoutMode(mode);  // invalidates the layout
    
    // After switching: adjust vertical offset to keep same page visible
    if (m_document && !m_document->isEdgeless() && currentPage >= 0) {
        qreal newPageY = pagePosition(currentPage).y();
        
        // Adjust pan offset to compensate for page position change
        // Keep the same relative position within the viewport
        qreal yDelta = newPageY - oldPageY;
        m_camera.setPanY(m_camera.pan().y() + yDelta);
        
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "Layout switch:" << (oldMode == LayoutMode::SingleColumn ? "1-col" : "2-col")
                 << "->" << (mode == LayoutMode::SingleColumn ? "1-col" : "2-col")
                 << "page" << currentPage << "yDelta" << yDelta;
#endif
    }
    
    // Recenter content horizontally for new layout width
    recenterHorizontally();
    
    // Recalculate layout and repaint
    clampPanOffset();
    // The button anchors to the last row, which is a different shape and place
    // in the other layout mode.
    updateAddPageButtonGeometry();
    update();
    emitScrollFractions();
}

void DocumentViewport::setPageGap(int gap)
{
    // The camera invalidates the layout: page positions depend on the gap.
    if (!m_camera.setPageGap(gap)) {
        return;
    }
    clampPanOffset();
    update();
    emitScrollFractions();
}

void DocumentViewport::setAutoLayoutEnabled(bool enabled)
{
    if (m_camera.autoLayoutEnabled() == enabled) {
        return;
    }
    
    m_camera.setAutoLayoutEnabled(enabled);
    
    if (enabled) {
        // Immediately check if layout should change
        checkAutoLayout();
    } else {
        // When disabling auto mode, revert to single column
        setLayoutMode(LayoutMode::SingleColumn);
    }
}

void DocumentViewport::checkAutoLayout()
{
    // Two columns when two page widths and the gap fit (auto-layout only).
    const LayoutMode target = m_camera.autoLayoutTarget();
    if (target != m_camera.layoutMode()) {
        setLayoutMode(target);
    }
}

void DocumentViewport::recenterHorizontally()
{
    if (m_camera.recenterHorizontally()) {
        emit panChanged(m_camera.pan());
    }
}

// ===== Document Change Notifications =====

void DocumentViewport::notifyDocumentStructureChanged(int firstChangedPage)
{
    // Page count or sizes changed from firstChangedPage on: the camera
    // rebuilds only that part of the layout on the next query.
    m_camera.invalidateLayoutFrom(firstChangedPage);
    
    // The last page moved, and the count may have crossed zero in either
    // direction, so re-decide rather than just reposition.
    syncAddPageButton();
    
    // Trigger repaint to show new/removed pages
    update();
    
    // Emit scroll signals (scroll range may have changed)
    emitScrollFractions();
}

void DocumentViewport::notifyPdfChanged()
{
    // A relinked or replaced file must never show tiles of its old content,
    // even if the new file has the same path.
    PdfTileCache& cache = PdfTileCache::instance();
    QSet<QString> paths;
    for (const PdfPageRef& ref : std::as_const(m_pdfPageRefs)) {
        if (!ref.pdfPath.isEmpty()) {
            paths.insert(ref.pdfPath);
        }
    }
    for (const QString& path : std::as_const(paths)) {
        cache.dropPdf(path);
    }
    m_pdfPageRefs.clear();
    cache.bumpGeneration(pdfRequesterId());
    update();
}

// ===== Tool State Management (Task 2.1) =====

void DocumentViewport::setCurrentTool(ToolType tool)
{
    if (m_currentTool == tool) {
        return;
    }

    commitInlineTextEdit();
    // Adjust lives inside the Highlighter, so leaving that tool ends the
    // session. Commit rather than discard: every gesture in the session was
    // already applied to the mark, so dropping them would silently revert
    // visible work.
    if (m_adjustSession.active && m_currentTool == ToolType::Highlighter
        && tool != ToolType::Highlighter) {
        commitHighlightAdjust();
    }

    ToolType previousTool = m_currentTool;
    m_currentTool = tool;
    
    // CR-2B-1: Disable straight line mode when switching to Eraser or Lasso
    // (straight lines only work with Pen and Marker)
    if ((tool == ToolType::Eraser || tool == ToolType::Lasso) && m_penTool->straightLineMode()) {
        m_penTool->setStraightLineMode(false);
        emit straightLineModeChanged(false);
    }
    
    // The previous tool's controller lets go of its state (selections,
    // gestures in flight)
    controllerFor(previousTool)->deactivate(previousTool, tool);
    
    // An off-page pan belongs to no tool in particular, so it has to end
    // whichever tool the user switches away from. The hover cursor is reset
    // too, since updateHighlighterCursor() below replaces it with the new
    // tool's and the next hover has to be free to claim it back.
    m_input.cancelOffPagePan();
    m_offPageHoverCursor = false;
    
    // Update cursor based on tool and page type
    updateHighlighterCursor();
    
    // Repaint for tool-specific visuals (eraser cursor, etc.)
    update();
    
    emit toolChanged(tool);
}

void DocumentViewport::legacyDeactivate(ToolType previousTool, ToolType tool)
{
    // Phase A: Clear text selection when switching away from Highlighter
    if (previousTool == ToolType::Highlighter && tool != ToolType::Highlighter) {
        bool hadTextSelection = m_textSelection.isValid();
        m_textSelection.clear();
        if (hadTextSelection) {
            emit textSelectionChanged(false);
        }
        clearTextBoxCache();
        clearLinkCache();  // Phase D.1
    }
}

void DocumentViewport::setPenColor(const QColor& color)
{
    m_penTool->setPenColor(color);
}

void DocumentViewport::setPenThickness(qreal thickness)
{
    m_penTool->setPenThickness(thickness);
}

void DocumentViewport::setPenMinStrokeWidth(qreal minWidth)
{
    m_penTool->setPenMinStrokeWidth(minWidth);
}

void DocumentViewport::setEraserSize(qreal size)
{
    // Clamp to the range the eraser UI offers. Keeping the bounds here (next to
    // the value they describe) is what makes the cursor circle, the hit test
    // and the preset button agree - they previously disagreed (2-100 vs 5-200),
    // so small presets were silently shown smaller than the real eraser.
    size = qBound(ERASER_MIN_SIZE_DOC_UNITS, size, ERASER_MAX_SIZE_DOC_UNITS);
    
    if (qFuzzyCompare(m_eraserTool->size(), size)) {
        return;
    }
    
    m_eraserTool->setSize(size);
}

// ===== Marker Tool (Task 2.8) =====

void DocumentViewport::setMarkerColor(const QColor& color)
{
    m_penTool->setMarkerColor(color);
}

void DocumentViewport::setMarkerThickness(qreal thickness)
{
    m_penTool->setMarkerThickness(thickness);
}

// ===== Straight Line Mode (Task 2.9) =====

void DocumentViewport::setStraightLineMode(bool enabled)
{
    if (m_penTool->straightLineMode() == enabled) {
        return;
    }
    
    // If disabling while drawing, cancel the current straight line
    if (!enabled && m_penTool->isDrawingStraightLine()) {
        m_penTool->cancelStraightLine();
        update();  // Clear the preview
    }
    
    // CR-2B-2: If enabling while on Eraser, switch to Pen first
    // (straight lines only work with Pen and Marker)
    if (enabled && m_currentTool == ToolType::Eraser) {
        m_currentTool = ToolType::Pen;
        emit toolChanged(ToolType::Pen);
    }
    
    m_penTool->setStraightLineMode(enabled);
    emit straightLineModeChanged(enabled);
}

// ===== Object Mode Setters (Phase D) =====

void DocumentViewport::setEraserMode(EraserMode mode)
{
    if (m_eraserTool->mode() == mode) {
        return;
    }
    m_eraserTool->setMode(mode);
    emit eraserModeChanged(mode);
    update();
}

// ===== View State Setters =====

void DocumentViewport::setZoomLevel(qreal zoom)
{
    // Apply mode-specific minimum zoom
    qreal minZ = (m_document && m_document->isEdgeless()) 
                 ? minZoomForEdgeless() 
                 : MIN_ZOOM;
    
    // Clamp to valid range
    zoom = qBound(minZ, zoom, MAX_ZOOM);
    
    if (qFuzzyCompare(m_camera.zoom(), zoom)) {
        return;
    }

    // Pan/zoom is in flight: suspend the focus cache so the next paint
    // takes the cache-free Direct tier instead of rebuilding a viewport-
    // clipped pixmap every frame. The 150 ms timer will re-enable Focus
    // tier and request one more paint when the user stops moving.
    if (m_focusRebuildTimer) {
        m_focusCacheSuspended = true;
        m_focusRebuildTimer->start(150);
    }

    m_camera.setZoom(zoom);

    // R2: nothing is invalidated -- tiles of the old scale stand in as
    // placeholders until the new scale's tiles arrive. Queued requests for
    // the old scale are dropped (nobody would see them).
    PdfTileCache::instance().bumpGeneration(pdfRequesterId());
    
    // Note: Stroke caches are zoom-aware and will rebuild automatically
    // when ensureStrokeCacheValid() is called with the new zoom level.
    // No explicit invalidation needed - just lazy rebuild on next paint.

    // If we just zoomed back below the divisor-one threshold, no page on
    // screen will pick the Focus tier this paint - so any allocated focus
    // pixmaps are dead weight. Eagerly release them to claw memory back
    // immediately rather than waiting for the next eviction sweep.
    releaseFocusCachesBelowThreshold();

    // Clamp pan offset (bounds change with zoom)
    clampPanOffset();
    
    update();
    emit zoomChanged(m_camera.zoom());
    emitScrollFractions();
}

void DocumentViewport::setPanOffset(QPointF offset, bool steppedScroll)
{
    // Pan in flight: suspend the focus cache (see setZoomLevel for rationale).
    if (m_focusRebuildTimer) {
        m_focusCacheSuspended = true;
        m_focusRebuildTimer->start(150);
    }

    m_camera.setPan(offset);
    clampPanOffset();
    
    updateCurrentPageIndex();
    
    update();
    emit panChanged(m_camera.pan());
    emitScrollFractions();
    
    // SP1: defer the heavy housekeeping (neighbour PDF bases, stroke-cache
    // preload, tile eviction) to onScrollSettled() so it runs once
    // ~SCROLL_SETTLE_MS after the user stops scrolling instead of on every
    // wheel/touchpad event.
    onScrollActivity(steppedScroll);
}

void DocumentViewport::onScrollActivity(bool steppedScroll)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // Qt6: while scrolling, PDF pages request only their base image
    // (RequestPolicy::BaseOnly); exact tiles follow at settle. The
    // discrete-step distinction below is Qt5-only.
    Q_UNUSED(steppedScroll);
    m_scrollActive = true;
#else
    // Qt5: a discrete mouse-wheel step does NOT mark the route active, so
    // paintEvent requests exact PDF tiles at once (RequestPolicy::Full, still
    // asynchronous) instead of waiting ~SCROLL_SETTLE_MS for the settle timer
    // after every notch. Continuous sources (scroll-bar drag, touchpad
    // pixel-delta) keep the base-only path. Heavy housekeeping stays deferred
    // either way.
    m_scrollActive = steppedScroll ? false : true;
#endif
    if (m_scrollSettleTimer) {
        m_scrollSettleTimer->start();
    }
}

void DocumentViewport::onScrollSettled()
{
    m_scrollActive = false;
    if (!m_document) {
        return;
    }

    // Visible pages may have changed while scrolling: queue the neighbours'
    // base images; the repaint below requests exact tiles for what is visible.
    requestNeighbourPdfBases();
    preloadStrokeCaches();
    evictDistantTiles();

    // Final repaint: with scrolling over, it requests the visible pages' exact
    // tiles and the prefetch ring (only base images were requested meanwhile).
    update();
}

void DocumentViewport::scrollToPage(int pageIndex)
{
    if (!m_document || m_document->pageCount() == 0) return;
    
    pageIndex = qBound(0, pageIndex, m_document->pageCount() - 1);
    
    // Get page position and scroll to show it at top of viewport
    QPointF pos = pagePosition(pageIndex);
    
    // Only change Y position (with margin), preserve X centering
    // This prevents the horizontal pan from resetting when navigating pages,
    // which would cause the page to shift when sidebars are toggled
    m_camera.setPanY(pos.y() - 10);
    
    // Re-center horizontally if content is narrower than viewport
    // If content is wider (user zoomed in), preserve their horizontal pan position
    recenterHorizontally();
    
    // Clamp to valid bounds and emit signal
    clampPanOffset();
    emit panChanged(m_camera.pan());
    
    m_currentPageIndex = pageIndex;
    emit currentPageChanged(m_currentPageIndex);
    
    update();
}

void DocumentViewport::scrollToPositionOnPage(int pageIndex, QPointF normalizedPosition)
{
    // Phase E.2: Scroll to a specific position within a page using normalized coordinates
    // Used by OutlinePanel for PDF outline navigation
    //
    // Normalized coordinates: 0-1 range where:
    //   X: 0 = left edge, 1 = right edge
    //   Y: 0 = top edge, 1 = bottom edge (ALREADY converted from PDF coords by MuPdfProvider)
    //   Values < 0 mean "not specified"
    
    if (!m_document || m_document->pageCount() == 0) return;
    
    pageIndex = qBound(0, pageIndex, m_document->pageCount() - 1);
    
    // Get page size and position in document coordinates
    QSizeF pageSz = m_document->pageSizeAt(pageIndex);
    QPointF pagePos = pagePosition(pageIndex);
    
    // Calculate target Y position within the page
    // Only adjust Y if specified; X is handled by centering
    qreal targetY = pagePos.y();
    
    if (normalizedPosition.y() >= 0) {
        // Normalized Y is already in our coordinate system (0 = top, 1 = bottom)
        // Position near top of viewport, not centered, so user sees content below
        targetY += normalizedPosition.y() * pageSz.height();
        // Add small offset so the target line isn't at the very top edge
        targetY -= 20;  // 20px margin from top
    }
    
    // Set pan to show target Y position near top of viewport
    // For Y: we want targetY to be near the top of the viewport, not centered
    QPointF newPan(
        m_camera.pan().x(),  // Keep current X (will recenter horizontally below)
        targetY
    );
    
    setPanOffset(newPan);
    
    // Re-center horizontally to keep pages properly centered
    // This ensures the document stays centered regardless of X position in outline
    recenterHorizontally();
    
    // Update current page index
    m_currentPageIndex = pageIndex;
    emit currentPageChanged(m_currentPageIndex);
    
    /*
    qDebug() << "scrollToPositionOnPage: page" << pageIndex 
             << "normalized" << normalizedPosition
             << "-> targetY" << targetY;
                 */
}

qreal DocumentViewport::searchMatchPageYFraction(const PdfSearchMatch& match) const
{
    // SBS1: page-local Y fraction of a match center, for reveal + scroll-bar ticks.
    if (!m_document || match.pageIndex < 0) {
        return -1.0;
    }
    // Tile/edgeless sources have no page-axis position.
    if (match.source == PdfSearchMatch::OcrTextTile ||
        match.source == PdfSearchMatch::TextBoxObjTile) {
        return -1.0;
    }

    const qreal pageHeight = m_document->pageSizeAt(match.pageIndex).height();
    if (pageHeight <= 0.0) {
        return -1.0;
    }

    // Convert the match rect to page coords exactly as addSearchMatchOverlays.
    QRectF pageRect = match.boundingRect;
    if (match.source == PdfSearchMatch::PdfText) {
        pageRect = QRectF(pageRect.x() * PDF_TO_PAGE_SCALE,
                          pageRect.y() * PDF_TO_PAGE_SCALE,
                          pageRect.width() * PDF_TO_PAGE_SCALE,
                          pageRect.height() * PDF_TO_PAGE_SCALE);
    }

    const qreal centerY = pageRect.y() + pageRect.height() / 2.0;
    return qBound(0.0, centerY / pageHeight, 1.0);
}

bool DocumentViewport::isPagePositionVisible(int pageIndex, qreal normY) const
{
    // SBS1: is the given page-local Y currently within the viewport (vertical)?
    if (!m_document || m_camera.zoom() <= 0.0) {
        return false;
    }
    pageIndex = qBound(0, pageIndex, m_document->pageCount() - 1);

    const qreal docY = pagePosition(pageIndex).y()
                     + qBound(0.0, normY, 1.0) * m_document->pageSizeAt(pageIndex).height();
    const qreal viewTop = m_camera.pan().y();
    const qreal viewBottom = viewTop + height() / m_camera.zoom();
    const qreal margin = 20.0 / m_camera.zoom();  // treat matches hugging an edge as off-screen
    return docY >= viewTop + margin && docY <= viewBottom - margin;
}

void DocumentViewport::navigateToPosition(QString pageUuid, QPointF position)
{
    // Phase C.5.1: Navigate to a specific page position (for LinkObject Position slots)
    if (!m_document || pageUuid.isEmpty()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "navigateToPosition: Invalid target";
#endif
        return;
    }
    
    int targetPageIndex = m_document->pageIndexByUuid(pageUuid);
    if (targetPageIndex < 0) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "navigateToPosition: Page not found for UUID" << pageUuid;
#endif
        emit userWarning(tr("Target page not found."));
        return;
    }
    
    // First scroll to bring the page into view
    scrollToPage(targetPageIndex);
    
    // Convert page-local position to document coordinates
    QPointF targetDocPos = pageToDocument(targetPageIndex, position);
    
    // Calculate pan offset to center this position in viewport
    QPointF viewportCenter(width() / 2.0, height() / 2.0);
    QPointF targetViewportPos = documentToViewport(targetDocPos);
    QPointF panDelta = viewportCenter - targetViewportPos;
    
    setPanOffset(m_camera.pan() + panDelta);
    
    // Re-center horizontally to ensure proper alignment
    recenterHorizontally();
    
    update();
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "navigateToPosition: Navigated to page" << targetPageIndex 
             << "position" << position;
#endif
}

void DocumentViewport::navigateToEdgelessPosition(int tileX, int tileY, QPointF docPosition)
{
    // Navigate to a specific position in an edgeless document
    if (!m_document || !m_document->isEdgeless()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "navigateToEdgelessPosition: Invalid target (not edgeless)";
#endif
        return;
    }
    
    // The tile coordinates are informational - we use docPosition directly
    Q_UNUSED(tileX);
    Q_UNUSED(tileY);
    
    // Calculate pan offset to center the target document position in viewport
    // Goal: documentToViewport(docPosition) should equal viewportCenter
    // documentToViewport(pos) = (pos - panOffset) * zoom
    // So: (docPosition - panOffset) * zoom = viewportCenter
    // Therefore: panOffset = docPosition - viewportCenter / zoom
    QPointF viewportCenter(width() / 2.0, height() / 2.0);
    QPointF newPanOffset = docPosition - viewportCenter / m_camera.zoom();
    
    // setPanOffset already calls update()
    setPanOffset(newPanOffset);
    
#ifdef SPEEDYNOTE_DEBUG
    // Verify: viewportCenter = (docCenter - panOffset) * zoom
    // So: docCenter = viewportCenter/zoom + panOffset
    QPointF actualCenter = viewportCenter / m_camera.zoom() + m_camera.pan();
    qDebug() << "navigateToEdgelessPosition: target docPosition =" << docPosition
             << "| new panOffset =" << m_camera.pan()
             << "| actual viewport center (doc coords) =" << actualCenter
             << "| difference =" << (actualCenter - docPosition);
#endif
}

// ============================================================================
// Edgeless Position History (Phase 4)
// ============================================================================

QPointF DocumentViewport::currentCenterPosition() const
{
    // Calculate the document position at the center of the viewport
    QPointF viewportCenter(width() / 2.0, height() / 2.0);
    return viewportCenter / m_camera.zoom() + m_camera.pan();
}

void DocumentViewport::pushPositionHistory()
{
    // Only applies to edgeless mode
    if (!m_document || !m_document->isEdgeless()) {
        return;
    }
    
    QPointF currentPos = currentCenterPosition();
    
    // Don't push if we're already at this position (avoid duplicates)
    if (!m_edgelessPositionHistory.isEmpty()) {
        QPointF lastPos = m_edgelessPositionHistory.last();
        // Consider positions within 10 pixels as "same"
        if ((currentPos - lastPos).manhattanLength() < 10.0) {
            return;
        }
    }
    
    // Trim history if at capacity - discard oldest entry
    if (m_edgelessPositionHistory.size() >= MAX_POSITION_HISTORY) {
        m_edgelessPositionHistory.removeFirst();
    }
    
    m_edgelessPositionHistory.append(currentPos);
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[PositionHistory] Pushed position:" << currentPos 
             << "| History size:" << m_edgelessPositionHistory.size();
#endif
}

void DocumentViewport::returnToOrigin()
{
    // Only applies to edgeless mode
    if (!m_document || !m_document->isEdgeless()) {
        return;
    }
    
    // Save current position before jumping
    pushPositionHistory();
    
    // Navigate to origin (0, 0)
    QPointF origin(0.0, 0.0);
    
    // Use the existing navigation method with tile (0, 0)
    navigateToEdgelessPosition(0, 0, origin);
    
    // BUG FIX: Mark document as modified so position history is saved
    // This ensures the * indicator shows on the tab
    emit documentModified();
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[PositionHistory] Returned to origin";
#endif
}

void DocumentViewport::goBackPosition()
{
    // Only applies to edgeless mode
    if (!m_document || !m_document->isEdgeless()) {
        return;
    }
    
    if (m_edgelessPositionHistory.isEmpty()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[PositionHistory] Go back: history empty";
#endif
        return;
    }
    
    QPointF previousPos = m_edgelessPositionHistory.takeLast();
    
    // Calculate tile coordinates from document position
    int tileX = static_cast<int>(std::floor(previousPos.x() / Document::EDGELESS_TILE_SIZE));
    int tileY = static_cast<int>(std::floor(previousPos.y() / Document::EDGELESS_TILE_SIZE));
    
    navigateToEdgelessPosition(tileX, tileY, previousPos);
    
    // BUG FIX: Mark document as modified so position history is saved
    // This ensures the * indicator shows on the tab
    emit documentModified();
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[PositionHistory] Went back to:" << previousPos
             << "| tile:" << tileX << "," << tileY
             << "| Remaining history:" << m_edgelessPositionHistory.size();
#endif
}

bool DocumentViewport::hasPositionHistory() const
{
    return !m_edgelessPositionHistory.isEmpty();
}

bool DocumentViewport::syncPositionToDocument()
{
    // Only applies to edgeless mode
    if (!m_document || !m_document->isEdgeless()) {
        return false;
    }

    // currentCenterPosition() is deterministic w.r.t. the camera's pan and zoom,
    // and applyRestoredEdgelessPosition() initialises the pan from
    // lastPosition with the inverse math, so an untouched doc compares byte-
    // for-byte equal here. That lets close-time autosave skip a full bundle
    // rewrite when the user opens and closes without panning.
    const QPointF currentPos = currentCenterPosition();
    QVector<QPointF> historyVec(m_edgelessPositionHistory.cbegin(),
                                m_edgelessPositionHistory.cend());

    bool changed = false;
    if (m_document->edgelessLastPosition() != currentPos) {
        m_document->setEdgelessLastPosition(currentPos);
        changed = true;
    }
    if (m_document->edgelessPositionHistory() != historyVec) {
        m_document->setEdgelessPositionHistory(historyVec);
        changed = true;
    }

#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[PositionHistory] Synced to document: lastPos =" << currentPos
             << "| history size =" << historyVec.size()
             << "| changed =" << changed;
#endif

    return changed;
}

bool DocumentViewport::applyRestoredEdgelessPosition()
{
    // Only applies to edgeless mode with valid dimensions
    if (!m_document || !m_document->isEdgeless()) {
        return false;
    }
    
    if (width() <= 0 || height() <= 0) {
        return false;  // Can't calculate pan offset without valid dimensions
    }
    
    // Restore position history from Document (already in oldest-to-newest order)
    const QVector<QPointF>& savedHistory = m_document->edgelessPositionHistory();
    m_edgelessPositionHistory = QList<QPointF>(savedHistory.cbegin(), savedHistory.cend());
    
    // Calculate pan offset to center the saved position
    QPointF lastPos = m_document->edgelessLastPosition();
    if (lastPos.isNull()) {
        return false;  // No saved position
    }
    
    QPointF viewportCenter(width() / 2.0, height() / 2.0);
    m_camera.setPan(lastPos - viewportCenter / m_camera.zoom());
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[PositionHistory] Applied restored position: lastPos =" << lastPos
             << "| panOffset =" << m_camera.pan()
             << "| history size =" << m_edgelessPositionHistory.size();
#endif
    
    return true;
}

void DocumentViewport::scrollBy(QPointF delta, bool steppedScroll)
{
    setPanOffset(m_camera.pan() + delta, steppedScroll);
}

void DocumentViewport::zoomToFit()
{
    if (!m_document || m_document->pageCount() == 0) {
        setZoomLevel(1.0);
        return;
    }
    
    // Get current page size
    const Page* page = m_document->page(m_currentPageIndex);
    if (!page) {
        setZoomLevel(1.0);
        return;
    }
    
    QSizeF pageSize = page->size;
    
    // Guard against zero-size pages
    if (pageSize.width() <= 0 || pageSize.height() <= 0) {
        setZoomLevel(1.0);
        return;
    }
    
    // Calculate zoom to fit page in viewport with some margin
    qreal marginFraction = 0.05;  // 5% margin on each side
    qreal availWidth = width() * (1.0 - 2 * marginFraction);
    qreal availHeight = height() * (1.0 - 2 * marginFraction);
    
    qreal zoomX = availWidth / pageSize.width();
    qreal zoomY = availHeight / pageSize.height();
    
    // Use the smaller zoom to fit both dimensions
    qreal newZoom = qMin(zoomX, zoomY);
    newZoom = qBound(MIN_ZOOM, newZoom, MAX_ZOOM);
    
    // Set zoom and center on current page
    setZoomLevel(newZoom);
    
    // Center the page in viewport
    QPointF pagePos = pagePosition(m_currentPageIndex);
    QPointF pageCenter = pagePos + QPointF(pageSize.width() / 2, pageSize.height() / 2);
    
    // Calculate pan offset to center the page
    qreal viewWidth = width() / m_camera.zoom();
    qreal viewHeight = height() / m_camera.zoom();
    m_camera.setPan(pageCenter - QPointF(viewWidth / 2, viewHeight / 2));
    
    clampPanOffset();
    update();
    emit panChanged(m_camera.pan());
}

void DocumentViewport::zoomToWidth()
{
    if (!m_document || m_document->pageCount() == 0) {
        setZoomLevel(1.0);
        return;
    }
    
    // Get current page size
    const Page* page = m_document->page(m_currentPageIndex);
    if (!page) {
        setZoomLevel(1.0);
        return;
    }
    
    QSizeF pageSize = page->size;
    
    // Guard against zero-width pages
    if (pageSize.width() <= 0) {
        setZoomLevel(1.0);
        return;
    }
    
    // Calculate zoom to fit page width with some margin
    qreal marginFraction = 0.02;  // 2% margin on each side
    qreal availWidth = width() * (1.0 - 2 * marginFraction);
    
    qreal newZoom = availWidth / pageSize.width();
    newZoom = qBound(MIN_ZOOM, newZoom, MAX_ZOOM);
    
    // Set zoom and adjust pan to keep current page visible
    setZoomLevel(newZoom);
    
    // Center horizontally on current page
    QPointF pagePos = pagePosition(m_currentPageIndex);
    qreal viewWidth = width() / m_camera.zoom();
    m_camera.setPanX(pagePos.x() + pageSize.width() / 2 - viewWidth / 2);
    
    clampPanOffset();
    update();
    emit panChanged(m_camera.pan());
}

void DocumentViewport::zoomIn()
{
    // Zoom step factor (1.25x = 25% increase per step)
    static constexpr qreal ZOOM_STEP = 1.25;
    
    qreal newZoom = m_camera.zoom() * ZOOM_STEP;
    newZoom = qBound(MIN_ZOOM, newZoom, MAX_ZOOM);
    setZoomLevel(newZoom);
    
    // Recenter content for paged documents (no-op for edgeless)
    recenterHorizontally();
}

void DocumentViewport::zoomOut()
{
    // Zoom step factor (1/1.25 = 20% decrease per step)
    static constexpr qreal ZOOM_STEP = 1.25;
    
    qreal newZoom = m_camera.zoom() / ZOOM_STEP;
    newZoom = qBound(MIN_ZOOM, newZoom, MAX_ZOOM);
    setZoomLevel(newZoom);
    
    // Recenter content for paged documents (no-op for edgeless)
    recenterHorizontally();
}

void DocumentViewport::zoomToActualSize()
{
    setZoomLevel(1.0);
    
    // Recenter content for paged documents (no-op for edgeless)
    recenterHorizontally();
}

void DocumentViewport::scrollToHome()
{
    setPanOffset(QPointF(0, 0));
    m_currentPageIndex = 0;
    emit currentPageChanged(m_currentPageIndex);
}

void DocumentViewport::setHorizontalScrollFraction(qreal fraction)
{
    if (m_camera.setHorizontalScrollFraction(fraction)) {
        emit panChanged(m_camera.pan());
        update();
        // SP1: scroll-bar route defers preload/evict to the settle timer too.
        onScrollActivity();
    }
}

void DocumentViewport::setVerticalScrollFraction(qreal fraction)
{
    if (m_camera.setVerticalScrollFraction(fraction)) {
        updateCurrentPageIndex();
        emit panChanged(m_camera.pan());
        update();
        // SP1: scroll-bar route defers preload/evict to the settle timer too.
        onScrollActivity();
    }
}

// ===== Layout Engine (Task 1.3.2) =====

QPointF DocumentViewport::pagePosition(int pageIndex) const
{
    return m_camera.pagePosition(pageIndex);
}

QRectF DocumentViewport::pageRect(int pageIndex) const
{
    return m_camera.pageRect(pageIndex);
}

qreal DocumentViewport::addPageBandHeight() const
{
    // Returning zero when there is no affordance keeps the reserved space and
    // the button itself from ever disagreeing about whether they exist:
    // syncAddPageButton() shows the button on exactly this condition. The
    // camera divides the button's on-screen footprint by the zoom, so the band
    // fits the button at every zoom level.
    return m_camera.trailingBand();
}

QSizeF DocumentViewport::totalContentSize() const
{
    return m_camera.contentSize();
}

qreal DocumentViewport::pageTrackFraction(int pageIndex) const
{
    return m_camera.pageTrackFraction(pageIndex);
}

int DocumentViewport::pageAtPoint(QPointF documentPt) const
{
    return m_camera.pageAtPoint(documentPt);
}

int DocumentViewport::pageWithNearestCenterY(qreal documentY) const
{
    return m_camera.pageWithNearestCenterY(documentY);
}

int DocumentViewport::nearestPageToPoint(QPointF documentPt) const
{
    return m_camera.nearestPageToPoint(documentPt);
}

QVector<int> DocumentViewport::loadedPagesNear(const QPointF& docPoint, int excludePageIndex) const
{
    // An object can only overhang its page by its own extent, so only pages
    // adjacent to the point are plausible owners. Ordered nearest-first, and
    // limited to loaded pages so hover never triggers lazy page loading.
    const int SEARCH_RADIUS = 2;
    
    QVector<int> result;
    if (!m_document || m_document->isEdgeless()) {
        return result;
    }
    
    int anchor = nearestPageToPoint(docPoint);
    if (anchor < 0) {
        return result;
    }
    
    result.reserve(2 * SEARCH_RADIUS + 1);
    const int pageCount = m_document->pageCount();
    
    auto consider = [&](int index) {
        if (index < 0 || index >= pageCount) return;
        if (index == excludePageIndex) return;
        if (!m_document->isPageLoaded(index)) return;
        result.append(index);
    };
    
    consider(anchor);
    for (int offset = 1; offset <= SEARCH_RADIUS; ++offset) {
        consider(anchor - offset);
        consider(anchor + offset);
    }
    
    return result;
}

InsertedObject* DocumentViewport::objectAtPoint(const QPointF& docPoint) const
{
    if (!m_document) {
        return nullptr;
    }
    
    // Phase O3.5.5: Affinity filtering (Option A - Strict)
    // Only select objects where affinity == activeLayerIndex - 1
    // This ensures users can only select objects "tied to" the current layer.
    int affinityFilter = INT_MIN;  // Default: no filtering (for safety)
    
    if (m_document->isEdgeless()) {
        // Edgeless mode: use viewport-level active layer index
        affinityFilter = m_edgelessActiveLayerIndex - 1;
        
        // Objects are anchored in tile-local coordinates but may extend past
        // their own tile, so a point can be covered by an object anchored up to
        // maxObjectExtent away - and only by those. Walking every loaded tile
        // made hit-testing proportional to canvas size on every pointer move,
        // which the object tools do while merely hovering.
        const int tileSize = Document::EDGELESS_TILE_SIZE;
        const qreal reach = m_document->maxObjectExtent();
        const int minTx = static_cast<int>(std::floor((docPoint.x() - reach) / tileSize));
        const int maxTx = static_cast<int>(std::floor((docPoint.x() + reach) / tileSize));
        const int minTy = static_cast<int>(std::floor((docPoint.y() - reach) / tileSize));
        const int maxTy = static_cast<int>(std::floor((docPoint.y() + reach) / tileSize));
        
        for (int tx = minTx; tx <= maxTx; ++tx) {
            for (int ty = minTy; ty <= maxTy; ++ty) {
                Page* tile = m_document->getTile(tx, ty);
                if (!tile) continue;
                
                const QPointF tileLocal =
                    docPoint - QPointF(tx * tileSize, ty * tileSize);
                if (InsertedObject* obj = tile->objectAtPoint(tileLocal, affinityFilter)) {
                    return obj;
                }
            }
        }
    } else {
        // Paged mode: check the page at the point
        int pageIdx = pageAtPoint(docPoint);
        if (pageIdx >= 0) {
            Page* page = m_document->page(pageIdx);
            if (page) {
                // Paged mode: use page-level active layer index
                affinityFilter = page->activeLayerIndex - 1;
                
                // Convert to page-local coordinates
                QPointF pageLocal = docPoint - pagePosition(pageIdx);
                if (InsertedObject* obj = page->objectAtPoint(pageLocal, affinityFilter)) {
                    return obj;
                }
            }
        }
        
        // Fallback for objects sitting outside their page: current builds keep
        // objects contained, but documents saved before that could not. Without
        // this sweep such an object is visible yet impossible to select, since
        // the point it occupies belongs to no page (or to a different one).
        // Skipped entirely for documents that hold no objects at all, which is
        // the common case for a pointer move that hit nothing.
        if (m_document->maxObjectExtent() <= 0) {
            return nullptr;
        }
        
        for (int neighbour : loadedPagesNear(docPoint, pageIdx)) {
            Page* page = m_document->page(neighbour);
            if (!page) continue;
            
            InsertedObject* obj = page->objectAtPoint(docPoint - pagePosition(neighbour),
                                                      page->activeLayerIndex - 1);
            if (obj) {
                return obj;
            }
        }
    }
    
    return nullptr;
}

// ===== Add-page affordance =====
//
// A round button anchored under the last page, so appending a page does not
// require opening the page panel or having a keyboard attached. Built as a
// viewport-owned child widget rather than painted canvas chrome, following
// TextBoxFormatBar and LinkObjectBar: a widget receives its own clicks, so the
// press pipeline, the per-tool dispatch and off-page pan arming are untouched.
//
// The viewport only asks for a page. MainWindow owns the append itself, since
// that also has to mark the owning tab modified and refresh the page panel.

QRectF DocumentViewport::lastRowRect() const
{
    if (!m_document || m_document->isEdgeless()) {
        return QRectF();
    }
    const int count = m_document->pageCount();
    if (count <= 0) {
        return QRectF();
    }
    QRectF row = pageRect(count - 1);
    // An odd index in two-column mode means the last page is the right half of
    // a full row, so the row spans its left partner too. An even index means it
    // sits alone and the row is just that page.
    if (m_camera.layoutMode() == LayoutMode::TwoColumn && (count - 1) % 2 == 1) {
        const QRectF partner = pageRect(count - 2);
        if (!partner.isEmpty()) {
            row = row.united(partner);
        }
    }
    return row;
}

void DocumentViewport::ensureAddPageButton()
{
    if (m_addPageButton)
        return;

    m_addPageButton = new ActionBarButton(this);
    m_addPageButton->setIconName(QStringLiteral("addtab"));
    // Same string as PagePanelActionBar's button, so the two share a translation.
    m_addPageButton->setToolTip(tr("Add Page at End"));
    m_addPageButton->setDarkMode(m_isDarkMode);
    m_addPageButton->hide();

    connect(m_addPageButton, &ActionBarButton::clicked,
            this, &DocumentViewport::addPageRequested);
}

void DocumentViewport::syncAddPageButton()
{
    // Same predicate as the reserved band, so the button never appears without
    // room to scroll to it and the band is never reserved for nothing.
    if (addPageBandHeight() <= 0.0) {
        if (m_addPageButton)
            m_addPageButton->hide();
        return;
    }

    ensureAddPageButton();
    m_addPageButton->show();
    updateAddPageButtonGeometry();
    m_addPageButton->raise();
}

void DocumentViewport::updateAddPageButtonGeometry()
{
    if (!m_addPageButton || m_addPageButton->isHidden())
        return;

    const QRectF row = lastRowRect();
    if (row.isEmpty()) {
        m_addPageButton->hide();
        return;
    }

    // Deliberately not clamped into the viewport the way placeFloatingBar()
    // clamps the object bars: this button belongs to the document's end and
    // should scroll away with it. Qt clips it to the viewport on its own.
    const QPointF anchor = documentToViewport(QPointF(row.center().x(), row.bottom()));
    const int size = ActionBarButton::BUTTON_SIZE;
    m_addPageButton->setGeometry(qRound(anchor.x()) - size / 2,
                                 qRound(anchor.y()) + ADD_PAGE_BUTTON_GAP,
                                 size, size);
}

// ===== Object Resize (Phase O3.1) =====

QRectF DocumentViewport::visibleRect() const
{
    return m_camera.visibleRect();
}

QVector<int> DocumentViewport::visiblePages() const
{
    return m_camera.visiblePages();
}

// ===== Qt Event Overrides =====

void DocumentViewport::paintEvent(QPaintEvent* event)
{
    // Perf instrumentation. Declared first on purpose: the renderer ends its
    // painter (flushing the work) before the sampler's destructor takes the
    // end timestamp, and recording from a destructor measures every path.
    ViewportPerfMonitor::FrameSampler perfSample(m_perf, event->rect(), size(),
                                                 devicePixelRatioF());

    // R1 Phase 3: describe the frame, then draw it. The scene refers to
    // pages, pixmaps and caches rather than copying them, so it is cleared
    // right after: no reference outlives the frame, and the next frame's
    // cache updates paint into unshared pixmaps.
    buildScene(m_scene, event->rect(), perfSample);
    m_renderer->renderScene(m_scene, this);
    m_scene.reset();
}

// ============================================================================
// Plan D2: cross-document page-transfer drop target
// ============================================================================

// Decode the payload and reject same-document / edgeless / empty drags.
static bool acceptablePageTransfer(const QMimeData* mime, const Document* destDoc,
                                   QString* outToken = nullptr,
                                   QStringList* outUuids = nullptr)
{
    if (!mime || !destDoc || destDoc->isEdgeless()) {
        return false;
    }
    if (!mime->hasFormat(PageTransfer::mimeType())) {
        return false;
    }
    QString token;
    QStringList uuids;
    if (!PageTransfer::decode(mime->data(PageTransfer::mimeType()), token, uuids)) {
        return false;
    }
    // Defensive: two viewports should never show the same document, but reject
    // a same-document drop to avoid accidental self-duplication.
    if (token == destDoc->sessionId()) {
        return false;
    }
    if (outToken) *outToken = token;
    if (outUuids) *outUuids = uuids;
    return true;
}

void DocumentViewport::dragEnterEvent(QDragEnterEvent* event)
{
    if (acceptablePageTransfer(event->mimeData(), m_document)) {
        m_dropIndicatorActive = true;
        event->setDropAction(Qt::CopyAction);
        event->acceptProposedAction();
        return;
    }
    m_dropIndicatorActive = false;
    event->ignore();
}

void DocumentViewport::dragMoveEvent(QDragMoveEvent* event)
{
    if (!acceptablePageTransfer(event->mimeData(), m_document)) {
        event->ignore();
        return;
    }
    QLineF line;
    m_dropInsertIndex = dropInsertIndexAt(SN_DRAG_POS(event), line);
    m_dropIndicatorLine = line;
    m_dropIndicatorActive = true;
    event->setDropAction(Qt::CopyAction);
    event->acceptProposedAction();
    update();
}

void DocumentViewport::dragLeaveEvent(QDragLeaveEvent* event)
{
    Q_UNUSED(event);
    if (m_dropIndicatorActive) {
        m_dropIndicatorActive = false;
        m_dropInsertIndex = -1;
        m_dropIndicatorLine = QLineF();
        update();
    }
}

void DocumentViewport::dropEvent(QDropEvent* event)
{
    QString token;
    QStringList uuids;
    const bool ok = acceptablePageTransfer(event->mimeData(), m_document, &token, &uuids);

    // Clear indicator regardless of outcome.
    const int destIndex = m_dropInsertIndex >= 0
        ? m_dropInsertIndex
        : (m_document ? m_document->pageCount() : 0);
    m_dropIndicatorActive = false;
    m_dropInsertIndex = -1;
    m_dropIndicatorLine = QLineF();
    update();

    if (!ok) {
        event->ignore();
        return;
    }

    event->setDropAction(Qt::CopyAction);
    event->acceptProposedAction();
    emit pageTransferDropped(token, uuids, destIndex);
}

int DocumentViewport::dropInsertIndexAt(const QPointF& viewportPos, QLineF& outLineViewport) const
{
    outLineViewport = QLineF();
    if (!m_document) {
        return 0;
    }
    const int pageCount = m_document->pageCount();
    if (pageCount == 0) {
        return 0;
    }

    const QPointF docPt = viewportToDocument(viewportPos);
    const qreal contentWidth = totalContentSize().width();

    // Helper to build a horizontal indicator line (viewport coords) at a
    // document-space Y spanning the content width.
    auto horizontalLine = [&](qreal docY) {
        const QPointF a = documentToViewport(QPointF(0, docY));
        const QPointF b = documentToViewport(QPointF(contentWidth, docY));
        return QLineF(a, b);
    };

    if (m_camera.layoutMode() == LayoutMode::SingleColumn) {
        // Binary search (O(log n)) for the last page whose top Y is at or above
        // docPt.y(), mirroring pageAtPoint()'s approach for large PDFs. The
        // insertion point is before that page if the point is in its upper half,
        // otherwise after it.
        const int cand = m_camera.lastPageWithTopAtOrAbove(docPt.y());

        int index;
        if (cand < 0) {
            index = 0;
        } else if (docPt.y() <= pageRect(cand).center().y()) {
            index = cand;
        } else {
            index = cand + 1;
        }
        index = qBound(0, index, pageCount);

        qreal boundaryY;
        if (index == 0) {
            boundaryY = pageRect(0).top();
        } else if (index >= pageCount) {
            boundaryY = pageRect(pageCount - 1).bottom();
        } else {
            boundaryY = (pageRect(index - 1).bottom() + pageRect(index).top()) / 2.0;
        }
        outLineViewport = horizontalLine(boundaryY);
        return index;
    }

    // TwoColumn: rows of two pages (left = even index, right = odd index).
    const int numRows = (pageCount + 1) / 2;

    // Find the row whose vertical span contains docPt.y(), else the nearest.
    int row = -1;
    for (int r = 0; r < numRows; ++r) {
        const int leftIdx = r * 2;
        QRectF leftRect = pageRect(leftIdx);
        const int rightIdx = leftIdx + 1;
        qreal rowTop = leftRect.top();
        qreal rowBottom = leftRect.bottom();
        if (rightIdx < pageCount) {
            QRectF rightRect = pageRect(rightIdx);
            rowTop = qMin(rowTop, rightRect.top());
            rowBottom = qMax(rowBottom, rightRect.bottom());
        }
        if (docPt.y() < rowTop) {
            // Above this row -> insert before the row (horizontal indicator).
            outLineViewport = horizontalLine(rowTop);
            return qBound(0, leftIdx, pageCount);
        }
        if (docPt.y() <= rowBottom) {
            row = r;
            break;
        }
    }

    if (row < 0) {
        // Below the last row -> append at end.
        const int lastIdx = pageCount - 1;
        outLineViewport = horizontalLine(pageRect(lastIdx).bottom());
        return pageCount;
    }

    const int leftIdx = row * 2;
    const int rightIdx = leftIdx + 1;
    const QRectF leftRect = pageRect(leftIdx);

    // Vertical indicator line spanning the row's page height at a given docX.
    auto verticalLine = [&](qreal docX, const QRectF& rect) {
        const QPointF a = documentToViewport(QPointF(docX, rect.top()));
        const QPointF b = documentToViewport(QPointF(docX, rect.bottom()));
        return QLineF(a, b);
    };

    if (rightIdx >= pageCount) {
        // Only a left page in this (last) row: before or after it.
        if (docPt.x() < leftRect.center().x()) {
            outLineViewport = verticalLine(leftRect.left(), leftRect);
            return qBound(0, leftIdx, pageCount);
        }
        outLineViewport = verticalLine(leftRect.right(), leftRect);
        return qBound(0, leftIdx + 1, pageCount);
    }

    const QRectF rightRect = pageRect(rightIdx);
    if (docPt.x() < leftRect.center().x()) {
        // Before the left page.
        outLineViewport = verticalLine(leftRect.left(), leftRect);
        return qBound(0, leftIdx, pageCount);
    }
    if (docPt.x() < rightRect.center().x()) {
        // Between the two pages.
        const qreal midX = (leftRect.right() + rightRect.left()) / 2.0;
        outLineViewport = verticalLine(midX, leftRect);
        return qBound(0, rightIdx, pageCount);
    }
    // After the right page.
    outLineViewport = verticalLine(rightRect.right(), rightRect);
    return qBound(0, rightIdx + 1, pageCount);
}

void DocumentViewport::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);

    // The PDF tile budget scales with the largest viewport (Q2.2).
    const qreal dpr = devicePixelRatioF();
    PdfTileCache::instance().setViewportSize(
        pdfRequesterId(), QSize(qRound(width() * dpr), qRound(height() * dpr)));
    
    // End any gesture if active (cached frame size no longer matches)
    if (m_gesture.isActive()) {
        if (m_gesture.view.type == ViewGesture::Zoom) {
            endZoomGesture();
        } else if (m_gesture.view.type == ViewGesture::Pan) {
            endPanGesture();
        }
    }
    
    // Keep the same document point at viewport center after resize
    // This ensures content doesn't jump around during window resize or rotation
    
    if (!m_document || event->oldSize().isEmpty()) {
        // No document or first resize
        
        // BUG FIX: If edgeless position restore is pending (showEvent couldn't do it
        // because widget had zero dimensions), do it now that we have valid size
        if (m_document && m_document->isEdgeless() && m_needsPositionRestore) {
            if (applyRestoredEdgelessPosition()) {
                m_needsPositionRestore = false;
            }
        }
        
        clampPanOffset();
        updateInlineTextEditorGeometry();
        updateTextBoxFormatBarGeometry();
        updateLinkObjectBarGeometry();
        updateAddPageButtonGeometry();
        update();
        emitScrollFractions();
        return;
    }
    
    // Keep the document point that was at the old centre at the new centre
    // (the camera clamps to the new bounds).
    m_camera.keepCenterAcrossResize(QSizeF(event->oldSize()));
    
    // Re-center horizontally if content is narrower than viewport
    // This fixes the issue where sidebar toggle causes page shift:
    // - Sidebar opens → viewport shrinks → page switch centers for narrow viewport
    // - Sidebar closes → viewport expands → we need to recenter for wider viewport
    // Only recenter when content is narrower than viewport (not when user has zoomed in)
    QSizeF contentSize = totalContentSize();
    qreal viewportWidth = width() / m_camera.zoom();
    if (contentSize.width() < viewportWidth) {
        recenterHorizontally();
    }
    
    // Update current page index (visible area changed)
    updateCurrentPageIndex();
    
    // Check if auto-layout should switch modes based on new viewport width
    checkAutoLayout();
    
    // Emit signals and repaint
    emit panChanged(m_camera.pan());
    emitScrollFractions();
    update();
    
    updateInlineTextEditorGeometry();
    updateTextBoxFormatBarGeometry();
    updateLinkObjectBarGeometry();
    updateAddPageButtonGeometry();
}

// ===== Qt input events =====
// Normalisation and routing live in InputRouter (R1 Phase 2). The overrides
// delegate; the hooks below are the tool-specific parts the router asks for.

void DocumentViewport::mousePressEvent(QMouseEvent* event)
{
    m_input.mousePress(event);
}

void DocumentViewport::mouseMoveEvent(QMouseEvent* event)
{
    m_input.mouseMove(event);
}

void DocumentViewport::mouseReleaseEvent(QMouseEvent* event)
{
    m_input.mouseRelease(event);
}

bool DocumentViewport::claimPressForInlineEditor(Qt::MouseButton button, QPointF viewportPos)
{
    m_objectTool->clearContextMenuObjectId();

    // A right-press on the box being edited is asking for that editor's text
    // menu. It has to be recognised before the outside-click commit, which
    // would otherwise dismiss the editor the menu belongs to. The editor
    // widget covers only the text area, so these are the presses that land on
    // the box's padding ring or border.
    m_contextMenuTargetsInlineEditor =
        m_currentTool == ToolType::ObjectSelect
        && button == Qt::RightButton
        && inlineEditTargetContains(viewportPos);
    return m_contextMenuTargetsInlineEditor;
}

void DocumentViewport::dismissEditorsForCanvasPress()
{
    if (m_inlineEditSession.active)
        commitInlineTextEdit();
    else {
        closeTextBoxFormatPopups(true);
        finishTextBoxFormatInteraction(true);
    }
    closeLinkObjectBarPopups(true);
}

bool DocumentViewport::toolTakesAlternateButton(Qt::MouseButton button) const
{
    return m_currentTool == ToolType::ObjectSelect && button == Qt::RightButton;
}

bool DocumentViewport::toolTracksAlternateDrag(Qt::MouseButtons buttons) const
{
    return m_currentTool == ToolType::ObjectSelect
        && (buttons & Qt::RightButton)
        && !m_contextMenuTargetsInlineEditor;
}

bool DocumentViewport::objectGestureButtonHeld() const
{
    return m_objectTool->gestureButton() != Qt::NoButton;
}

bool DocumentViewport::objectGestureOwnsMouse() const
{
    return m_currentTool == ToolType::ObjectSelect && objectGestureButtonHeld();
}

void DocumentViewport::afterAlternateButtonRelease()
{
    // The release just placed an inline editor under the cursor, either by
    // creating a text box or by opening an existing one. Windows raises the
    // context menu off this same release, so the brand-new editor would answer
    // it with its own menu.
    if (m_inlineEditSession.active && m_inlineTextBoxEditor) {
        m_inlineTextBoxEditor->suppressNextContextMenu();
    }
}

bool DocumentViewport::toolGestureInFlight() const
{
    return m_penTool->gestureInFlight() || m_lassoTool->gestureInFlight()
        || m_eraserTool->isDrawingLasso() || m_objectTool->gestureInFlight();
}

void DocumentViewport::onMouseHover(QPointF viewportPos)
{
    // Track position for eraser cursor even when not pressing (hover)
    const QPointF oldPos = m_input.trackPointer(viewportPos);

    // The eraser cursor follows (Eraser tool only)
    m_eraserTool->hoverMoved(oldPos, viewportPos);

    // Advertise the empty space around the pages as a pan target. This
    // takes precedence over the tool cursors while hovering there, and the
    // tool cursor is restored on the way back onto a page.
    const bool offPageHover =
        s_panOutsidePagesEnabled && m_document && !m_document->isEdgeless()
        && !m_panTool->isDragging()
        && isPointOutsideAllPages(viewportPos);
    if (offPageHover != m_offPageHoverCursor) {
        m_offPageHoverCursor = offPageHover;
        if (offPageHover) {
            setCursor(Qt::OpenHandCursor);
        } else {
            updateHighlighterCursor();
        }
    }

    // Phase D.1: Update cursor for PDF link hover in Highlighter tool
    if (!offPageHover && m_currentTool == ToolType::Highlighter) {
        updateLinkCursor(viewportPos);
    }

    // ObjectSelect needs the same per-move refresh: whether a drag would be
    // refused depends on which object is under the pointer, so the
    // transition above is too coarse to catch it.
    if (!offPageHover && m_currentTool == ToolType::ObjectSelect) {
        updateHighlighterCursor();
    }
}

void DocumentViewport::onTabletHover(QPointF viewportPos, bool eraserEnd)
{
    // Check if stylus is within widget bounds
    // Unlike mouse, tablet doesn't trigger leaveEvent when stylus moves outside
    m_pointerInViewport = rect().contains(viewportPos.toPoint());

    // Restart hover timer - if no tablet event for 100ms, stylus left
    // This handles the case where stylus hovers to another widget
    // (we stop receiving events, timer fires, cursor hidden)
    if (m_tabletHoverTimer) {
        m_tabletHoverTimer->start();
    }

    // The eraser cursor follows the pen (Eraser tool, or the eraser end)
    m_eraserTool->stylusHover(viewportPos, eraserEnd);
}

void DocumentViewport::contextMenuEvent(QContextMenuEvent* event)
{
    if (m_contextMenuTargetsInlineEditor) {
        m_contextMenuTargetsInlineEditor = false;
        if (m_inlineTextBoxEditor && m_inlineEditSession.active) {
            m_inlineTextBoxEditor->showTextContextMenu(event->globalPos());
            event->accept();
            return;
        }
    }

    // Right-clicking an overlay child is not a request for canvas actions.
    // Unlike the pointer handlers this needs no gesture check: a menu request
    // is never part of one.
    if (pointerOverViewportWidget(event->pos())) {
        event->ignore();
        return;
    }

    if (m_currentTool == ToolType::ObjectSelect) {
        const QString target = m_objectTool->contextMenuObjectId();
        m_objectTool->clearContextMenuObjectId();
        // Only a right-press that landed on an object opens a menu. Pressing
        // bare page is how a new object gets created, and that must not be
        // interrupted by one.
        if (!target.isEmpty() && objectById(target))
            showObjectContextMenu(event->globalPos());
        event->accept();
        return;
    }
    if (m_currentTool == ToolType::Highlighter) {
        // No press-time arming here: the Highlighter drops the right button
        // before handlePointerEvent() so a right-press cannot start a selection
        // drag, which means the target has to be resolved now. Selecting it
        // first is what makes the menu's entries act on it, exactly as the
        // action bar's do.
        if (prepareAnnotationContextMenu(event->pos())) {
            showObjectContextMenu(event->globalPos());
            event->accept();
            return;
        }
        // The ignored right-press is also why a live text selection is still
        // here to copy. A bare tap on text leaves a zero-length selection that
        // is technically valid and must not offer Copy.
        if (m_textSelection.isValid() && !m_textSelection.selectedText.isEmpty()) {
            showTextSelectionContextMenu(event->globalPos());
            event->accept();
            return;
        }
    }
    QWidget::contextMenuEvent(event);
}

LinkObject* DocumentViewport::prepareAnnotationContextMenu(const QPoint& viewportPos)
{
    InsertedObject* under = objectAtPoint(viewportToDocument(QPointF(viewportPos)));
    auto* annotation = dynamic_cast<LinkObject*>(under);
    // An icon-only link is not selectable by a tap under this tool either, so
    // offering it a menu would be the odd case out.
    if (!annotation || annotation->region.isEmpty())
        return nullptr;

    selectAnnotation(annotation);
    return annotation;
}

void DocumentViewport::selectAnnotation(LinkObject* annotation)
{
    if (!annotation)
        return;

    // Announce the drop: a select-only drag leaves a valid selection behind,
    // and without this the action bar container would keep believing it is
    // still there.
    const bool hadTextSelection = m_textSelection.isValid();
    m_textSelection.clear();
    if (hadTextSelection) emit textSelectionChanged(false);

    m_objectTool->selectObject(annotation, false);
    update();
}

void DocumentViewport::showObjectContextMenu(const QPoint& globalPos)
{
    QMenu menu(this);
    ThemeColors::styleMenu(&menu, m_isDarkMode);
    populateObjectContextMenu(menu);
    execMenuAt(menu, globalPos);
}

void DocumentViewport::populateObjectContextMenu(QMenu& menu)
{
    // A link object's copyable content is its text, and its slots mean nothing
    // at a second location, so it gets its own menu rather than the object
    // clipboard one. Same reasoning as the action bar's Copy.
    if (LinkObject* link = selectedLinkForBar()) {
        QAction* copyTextAction = menu.addAction(tr("Copy Text"));
        // copyAnnotationText() is a silent no-op with no description, which is
        // worse to click than a greyed entry.
        copyTextAction->setEnabled(!link->description.isEmpty());
        connect(copyTextAction, &QAction::triggered,
                this, &DocumentViewport::handleCopyAction);

        menu.addSeparator();

        QAction* deleteLinkAction = menu.addAction(tr("Delete"));
        connect(deleteLinkAction, &QAction::triggered,
                this, &DocumentViewport::handleDeleteAction);
        return;
    }

    const bool hasSelection = !m_objectTool->selectedObjects().isEmpty();

    // Copy and Delete go through the policy functions rather than straight to
    // the object clipboard, so this menu, the action bar and Ctrl+C / Delete
    // cannot disagree about what the selection means.
    QAction* cutAction = menu.addAction(tr("Cut"));
    cutAction->setEnabled(hasSelection);
    connect(cutAction, &QAction::triggered, this, [this]() {
        handleCopyAction();
        handleDeleteAction();
    });

    QAction* copyAction = menu.addAction(tr("Copy"));
    copyAction->setEnabled(hasSelection);
    connect(copyAction, &QAction::triggered,
            this, &DocumentViewport::handleCopyAction);

    QAction* pasteAction = menu.addAction(tr("Paste"));
    connect(pasteAction, &QAction::triggered,
            this, &DocumentViewport::pasteForObjectSelect);

    menu.addSeparator();

    if (m_objectTool->selectedObjects().size() == 1
        && m_objectTool->selectedObjects().first()->type() == QLatin1String("textbox")) {
        const QString textBoxId = m_objectTool->selectedObjects().first()->id;
        QAction* editAction = menu.addAction(tr("Edit Text"));
        connect(editAction, &QAction::triggered, this, [this, textBoxId]() {
            InsertedObject* object = objectById(textBoxId);
            if (object && object->type() == QLatin1String("textbox"))
                startInlineTextEdit(static_cast<TextBoxObject*>(object), false);
        });
        menu.addSeparator();
    }

    QAction* deleteAction = menu.addAction(tr("Delete"));
    deleteAction->setEnabled(hasSelection);
    connect(deleteAction, &QAction::triggered,
            this, &DocumentViewport::handleDeleteAction);
}

void DocumentViewport::showTextSelectionContextMenu(const QPoint& globalPos)
{
    QMenu menu(this);
    ThemeColors::styleMenu(&menu, m_isDarkMode);
    populateTextSelectionContextMenu(menu);
    execMenuAt(menu, globalPos);
}

void DocumentViewport::populateTextSelectionContextMenu(QMenu& menu)
{
    QAction* copyAction = menu.addAction(tr("Copy"));
    connect(copyAction, &QAction::triggered,
            this, &DocumentViewport::handleCopyAction);
}

void DocumentViewport::wheelEvent(QWheelEvent* event)
{
    m_input.wheel(event);
}

void DocumentViewport::keyPressEvent(QKeyEvent* event)
{
    // Gesture keys (backtick pan) are the router's.
    if (m_input.keyPress(event)) {
        return;
    }
    
    // ===== Note: Most keyboard shortcuts moved to MainWindow =====
    // The following shortcuts are now handled by MainWindow's QShortcut system
    // so they work regardless of which widget has focus:
    // - Tool shortcuts (B, E, L, T, M, V)
    // - Edit shortcuts (Undo, Redo, Copy, Cut, Paste, Delete)
    // - Object manipulation (Z-order, Affinity, Mode switching, Link slots)
    // - Edgeless navigation (Home, Backspace)
    // - PDF/Highlighter features (Auto-highlight)
    //
    // Escape key handling is done via handleEscapeKey() called from MainWindow.
    
    // ===== Note: Tool/Edit/Edgeless shortcuts moved to MainWindow =====
    // Tool shortcuts (B, E, L, T, M, V), Undo/Redo, and Edgeless navigation
    // are now handled by MainWindow's QShortcut system so they work 
    // regardless of which widget has focus.
    
    // ===== Note: perf HUD toggle moved to MainWindow =====
    // The paint instrumentation toggle is registered as "view.perf_hud" in
    // ShortcutManager so it works in release builds, is remappable, and does
    // not require the viewport to hold keyboard focus.
    
    // Pass unhandled keys to parent
    QWidget::keyPressEvent(event);
}

void DocumentViewport::keyReleaseEvent(QKeyEvent* event)
{
    // Modifier and backtick releases end deferred view gestures.
    if (m_input.keyRelease(event)) {
        return;
    }
    
    // Pass unhandled keys to parent
    QWidget::keyReleaseEvent(event);
}

void DocumentViewport::focusOutEvent(QFocusEvent* event)
{
    // Held keys, deferred view gestures and an off-page pan all wait for
    // releases that can no longer arrive.
    m_input.focusLost();
    m_panTool->forgetDrag();

    if (m_objectTool->hasActiveObjectPointerGesture()) {
        m_objectTool->cancelObjectPointerGesture();
    }
    
    QWidget::focusOutEvent(event);
}

void DocumentViewport::hideEvent(QHideEvent* event)
{
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[DocumentViewport] hideEvent - clearing gesture state"
             << "wasActive:" << m_gesture.isActive();
#endif
    closeTextBoxFormatPopups(true);
    closeLinkObjectBarPopups(true);
    finishTextBoxFormatInteraction(true);
    if (m_inlineEditSession.active)
        commitInlineTextEdit();
    commitHighlightAdjust();
    
    // BUG-A005 v4 FIX: Clear gesture state when viewport is hidden
    // When user goes to launcher and comes back, any stale gesture state
    // would block new gestures (beginZoomGesture returns early if isActive())
    if (m_gesture.isActive()) {
        m_gesture.reset();
        m_gestureTimeoutTimer->stop();
    }
    
    m_input.viewportHidden();
    m_panTool->forgetDrag();
    
    // Also reset touch handler state including inertia
    // This prevents inertia callbacks from accessing invalid widget state
    if (m_touchHandler) {
        m_touchHandler->reset();
    }

    if (m_objectTool->hasActiveObjectPointerGesture()) {
        m_objectTool->cancelObjectPointerGesture();
    }
    
    // Release stroke cache when hidden (reclaim memory while not visible)
    m_penTool->releaseCaches();
    
    QWidget::hideEvent(event);
}

void DocumentViewport::showEvent(QShowEvent* event)
{
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[DocumentViewport] showEvent - starting touch cooldown";
#endif
    
    // Start touch cooldown period
    // After sleep/wake or tab switching, Android may send stale touch events
    // that can crash Qt's touch event processing. Reject all touch events
    // for a brief period to let the system stabilize.
    m_input.startTouchCooldown();
    
    // Also ensure touch handler is reset
    if (m_touchHandler) {
        m_touchHandler->reset();
    }
    
    // BUG FIX: For edgeless documents with saved position, set pan offset NOW
    // BEFORE the base class processes showEvent (which may trigger a paint).
    // This ensures the first paint uses the correct pan offset.
    if (m_document && m_document->isEdgeless() && m_needsPositionRestore) {
        if (applyRestoredEdgelessPosition()) {
            m_needsPositionRestore = false;
        }
        // If restore failed (invalid dimensions), resizeEvent will handle it
    }
    
    QWidget::showEvent(event);
    syncTextBoxFormatBar();
    syncLinkObjectBar();
}

#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
void DocumentViewport::onApplicationStateChanged(Qt::ApplicationState state)
{
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[DocumentViewport] Application state changed to:" 
             << (state == Qt::ApplicationActive ? "Active" :
                 state == Qt::ApplicationSuspended ? "Suspended" :
                 state == Qt::ApplicationInactive ? "Inactive" : "Hidden");
#endif
    
    if (state == Qt::ApplicationActive) {
        // App returning to foreground - reset ALL touch state
        // This is critical for Android where Qt's touch tracking gets corrupted
        // after screen lock/unlock or app switching
        if (m_touchHandler) {
            m_touchHandler->reset();
        }
        if (m_gesture.isActive()) {
            m_gesture.reset();
            m_gestureTimeoutTimer->stop();
        }
        
        // Start touch cooldown - reject touches briefly to let system stabilize
        m_input.startTouchCooldown();
    }
}
#endif

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
void DocumentViewport::enterEvent(QEnterEvent* event)
#else
void DocumentViewport::enterEvent(QEvent* event)
#endif
{
    m_pointerInViewport = true;
    QWidget::enterEvent(event);
}

void DocumentViewport::leaveEvent(QEvent* event)
{
    m_pointerInViewport = false;
    
    // Hide the eraser cursor when the pointer leaves the viewport
    m_eraserTool->pointerLeft();
    
    QWidget::leaveEvent(event);
}

void DocumentViewport::tabletEvent(QTabletEvent* event)
{
    m_input.tablet(event);
}

// ===== Coordinate Transforms (Task 1.3.5) =====

QPointF DocumentViewport::viewportToDocument(QPointF viewportPt) const
{
    return m_camera.viewportToDocument(viewportPt);
}

QPointF DocumentViewport::documentToViewport(QPointF docPt) const
{
    return m_camera.documentToViewport(docPt);
}

QPointF DocumentViewport::viewportCenterInDocument() const
{
    return m_camera.viewportCenterInDocument();
}

PageHit DocumentViewport::viewportToPage(QPointF viewportPt) const
{
    return m_camera.viewportToPage(viewportPt);
}

QPointF DocumentViewport::pageToViewport(int pageIndex, QPointF pagePt) const
{
    return m_camera.pageToViewport(pageIndex, pagePt);
}

QPointF DocumentViewport::pageToDocument(int pageIndex, QPointF pagePt) const
{
    return m_camera.pageToDocument(pageIndex, pagePt);
}

PageHit DocumentViewport::documentToPage(QPointF docPt) const
{
    return m_camera.documentToPage(docPt);
}

// ===== Pan & Zoom Helpers (Task 1.3.4) =====

QPointF DocumentViewport::viewportCenter() const
{
    return m_camera.viewportCenterInDocument();
}

void DocumentViewport::zoomAtPoint(qreal newZoom, QPointF viewportPt)
{
    // The camera keeps the document point under viewportPt fixed and clamps.
    const qreal oldZoom = m_camera.zoom();
    if (!m_camera.zoomAt(newZoom, viewportPt)) {
        return;
    }
    
    updateCurrentPageIndex();
    
    // Check if auto-layout should switch modes
    checkAutoLayout();
    
    if (!qFuzzyCompare(oldZoom, m_camera.zoom())) {
        emit zoomChanged(m_camera.zoom());
    }
    emit panChanged(m_camera.pan());
    emitScrollFractions();
    
    update();
}

// ===== Deferred Zoom Gesture (Task 2.3 - Zoom Optimization) =====

void DocumentViewport::beginZoomGesture(QPointF centerPoint)
{
    if (m_gesture.isActive()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[DocumentViewport] beginZoomGesture BLOCKED - already active!"
                 << "type:" << m_gesture.view.type;
#endif
        return;  // Already in gesture
    }
    
    // Safety check: don't start gesture if widget is not in a valid state
    if (!isVisible() || !isEnabled()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[DocumentViewport] beginZoomGesture BLOCKED - widget not visible/enabled";
#endif
        return;
    }
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[DocumentViewport] beginZoomGesture STARTED";
#endif
    // The camera tracks the gesture's math (zoom around the centre, panning
    // with it for gallery-style 2-finger gestures).
    m_gesture.view = m_camera.beginGesture(ViewGesture::Zoom, centerPoint);
    
    // Capture current viewport as cached frame for fast scaling
    m_gesture.cachedFrame = grabOpaqueViewport();
    // Store device pixel ratio for correct scaling on high-DPI displays
    m_gesture.frameDevicePixelRatio = m_gesture.cachedFrame.devicePixelRatio();
    
    // Grab keyboard focus to receive keyReleaseEvent when modifier is released
    setFocus(Qt::OtherFocusReason);
    
    // Start timeout timer (fallback for gesture end detection)
    m_gestureTimeoutTimer->start(GESTURE_TIMEOUT_MS);
}

void DocumentViewport::updateZoomGesture(qreal scaleFactor, QPointF centerPoint)
{
    // Auto-begin gesture if not already active
    if (!m_gesture.isActive()) {
        beginZoomGesture(centerPoint);
    }
    
#ifdef SPEEDYNOTE_DEBUG
    static int updateCount = 0;
    updateCount++;
    if (updateCount % 10 == 1) {  // Log every 10th update to avoid spam
        qDebug() << "[DocumentViewport] updateZoomGesture"
                 << "scale:" << scaleFactor
                 << "targetZoom:" << m_gesture.view.targetZoom * scaleFactor;
    }
#endif
    
    // Accumulate zoom and pan with the centre's movement
    ViewportCamera::updateZoomGesture(m_gesture.view, scaleFactor, centerPoint);
    
    // Restart timeout timer (each event resets the timeout)
    m_gestureTimeoutTimer->start(GESTURE_TIMEOUT_MS);
    
    // Trigger repaint (will use fast cached frame scaling)
    update();
}

void DocumentViewport::endZoomGesture()
{
    if (m_gesture.view.type != ViewGesture::Zoom) {
        return;  // Not in zoom gesture
    }
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[DocumentViewport] endZoomGesture"
             << "finalZoom:" << m_gesture.view.targetZoom;
#endif
    
    // Stop timeout timer
    m_gestureTimeoutTimer->stop();
    
    // Get final zoom level with mode-specific min zoom
    qreal minZ = (m_document && m_document->isEdgeless()) 
                 ? minZoomForEdgeless() 
                 : MIN_ZOOM;
    // Clear gesture state BEFORE applying zoom (to avoid recursion in paintEvent)
    const ViewGesture finished = m_gesture.view;
    m_gesture.reset();
    
    // Apply the final zoom and pan: zoom kept around the centre plus the
    // centre's pan, then clamped.
    m_camera.applyGesture(finished, minZ);
    
    // R2: no cache clear (the old path re-rendered every page here, even when
    // the pinch ended at the starting zoom). Old-scale tiles stand in until
    // the new ones arrive; stale queued requests are dropped.
    PdfTileCache::instance().bumpGeneration(pdfRequesterId());
    
    // Emit signals
    updateCurrentPageIndex();
    
    emit zoomChanged(m_camera.zoom());
    emit panChanged(m_camera.pan());
    emitScrollFractions();
    
    // Trigger full re-render at new DPI
    update();
    
    // Check if auto-layout should switch modes (zoom level changed)
    checkAutoLayout();
    
    // Visible pages may have changed: queue the neighbours' base images.
    requestNeighbourPdfBases();
}

void DocumentViewport::beginPanGesture()
{
    if (m_gesture.isActive()) {
        return;  // Already in gesture
    }
    
    // Safety check: don't start gesture if widget is not in a valid state
    if (!isVisible() || !isEnabled()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[DocumentViewport] beginPanGesture BLOCKED - widget not visible/enabled";
#endif
        return;
    }
    
    m_gesture.view = m_camera.beginGesture(ViewGesture::Pan);
    
    // Capture current viewport as cached frame for fast shifting
    m_gesture.cachedFrame = grabOpaqueViewport();
    // Store device pixel ratio for correct positioning on high-DPI displays
    m_gesture.frameDevicePixelRatio = m_gesture.cachedFrame.devicePixelRatio();
    
    // Grab keyboard focus to receive keyReleaseEvent when modifier is released
    setFocus(Qt::OtherFocusReason);
    
    // Start timeout timer (fallback for gesture end detection)
    m_gestureTimeoutTimer->start(GESTURE_TIMEOUT_MS);
}

void DocumentViewport::updatePanGesture(QPointF panDelta)
{
    // Auto-begin gesture if not already active
    if (!m_gesture.isActive()) {
        beginPanGesture();
    }
    
    // Accumulate pan offset (additive). Unclamped here so the visual
    // feedback shows the raw pan; the end of the gesture clamps.
    ViewportCamera::updatePanGesture(m_gesture.view, panDelta);
    
    // Restart timeout timer (each event resets the timeout)
    m_gestureTimeoutTimer->start(GESTURE_TIMEOUT_MS);
    
    // Trigger repaint (will use fast cached frame shifting)
    update();
}

void DocumentViewport::endPanGesture()
{
    if (m_gesture.view.type != ViewGesture::Pan) {
        return;  // Not in pan gesture
    }
    
    // Stop timeout timer
    m_gestureTimeoutTimer->stop();
    
    // Clear gesture state BEFORE applying pan (to avoid recursion in paintEvent)
    const ViewGesture finished = m_gesture.view;
    m_gesture.reset();
    
    // Apply the final pan (clamped)
    m_camera.applyGesture(finished, MIN_ZOOM);
    
    // Emit signals
    updateCurrentPageIndex();
    
    emit panChanged(m_camera.pan());
    emitScrollFractions();
    
    // Trigger full re-render
    update();
    
    // Visible pages may have changed: queue the neighbours' base images.
    requestNeighbourPdfBases();
    
    // Evict distant tiles if in edgeless mode
    if (m_document && m_document->isEdgeless()) {
        evictDistantTiles();
    }
}

void DocumentViewport::onGestureTimeout()
{
    // Timeout reached - end the active gesture
    if (m_gesture.view.type == ViewGesture::Zoom) {
        endZoomGesture();  // This now calls checkAutoLayout() internally
    } else if (m_gesture.view.type == ViewGesture::Pan) {
        endPanGesture();   // No checkAutoLayout() needed - zoom unchanged
    }
}

// ===== Touch Gesture Mode (Task TG.1) =====

void DocumentViewport::setTouchGestureMode(TouchGestureMode mode)
{
    if (m_touchHandler) {
        m_touchHandler->setMode(mode);
    }
}

TouchGestureMode DocumentViewport::touchGestureMode() const
{
    if (m_touchHandler) {
        return m_touchHandler->mode();
    }
    return TouchGestureMode::Disabled;
}

bool DocumentViewport::event(QEvent* event)
{
    // R2 Task 4.4: moved to a screen with another DPR. Paint already uses the
    // live DPR (new tile scale, old tiles as placeholders); keep the tile
    // budget in step too, since no resize may follow.
    if (event->type() == QEvent::ScreenChangeInternal
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        || event->type() == QEvent::DevicePixelRatioChange
#endif
    ) {
        const qreal dpr = devicePixelRatioF();
        PdfTileCache::instance().setViewportSize(
            pdfRequesterId(), QSize(qRound(width() * dpr), qRound(height() * dpr)));
        update();
    }

    // ===== Tablet Proximity Events =====
    // These are sent when the stylus enters or leaves the detection range of the tablet.
    // Used to hide eraser cursor when pen is lifted away from the tablet surface.
    if (event->type() == QEvent::TabletEnterProximity) {
        m_pointerInViewport = true;
        return true;
    }
    
    if (event->type() == QEvent::TabletLeaveProximity) {
        m_pointerInViewport = false;
        
        // Stop hover timer - no need to wait for timeout, we know stylus left
        if (m_tabletHoverTimer) {
            m_tabletHoverTimer->stop();
        }
        
        // Hide the eraser cursor when the pen leaves proximity
        m_eraserTool->pointerLeft();
        return true;
    }
    
    // Touch (to TouchGestureHandler) and trackpad pinch.
    if (m_input.gestureEvent(event)) {
        return true;
    }
    
    return QWidget::event(event);
}

// ===== PDF Tiles (R2: docs/private/R2_PDF_TILES_SUBPLAN.md) =====
//
// The viewport never renders PDF content. For each visible page it asks the
// app-wide PdfTileCache what to draw (base image, older placeholders, exact
// tiles) and the cache queues whatever is missing for its worker threads.

quint8 DocumentViewport::pdfTileStyle() const
{
    return PdfTileStyle::from(m_isDarkMode && m_pdfDarkModeEnabled, !m_skipImageMasking);
}

PdfPageRef DocumentViewport::pdfPageRefFor(const Page* page) const
{
    if (!m_document || !page || page->backgroundType != Page::BackgroundType::PDF
        || page->pdfPageNumber < 0) {
        return PdfPageRef();
    }
    const QPair<QString, int> key(page->pdfSourceId, page->pdfPageNumber);
    auto it = m_pdfPageRefs.find(key);
    if (it != m_pdfPageRefs.end() && !it->pending) {
        return it.value();
    }

    PdfPageRef ref;
    if (it != m_pdfPageRefs.end()) {
        ref = it.value();  // path and page resolved earlier, size still pending
    } else {
        // A page whose original number its source cannot serve (e.g. a
        // bundled source without the original PDF) stays invalid and draws
        // blank. pdfPathForSource() also drops the document's cached provider
        // when the file changed on disk.
        const QString path = m_document->pdfPathForSource(page->pdfSourceId);
        const int resolved =
            m_document->resolveSourcePageIndex(page->pdfSourceId, page->pdfPageNumber);
        if (path.isEmpty() || resolved < 0) {
            m_pdfPageRefs.insert(key, ref);  // invalid, cached: not retried every paint
            return ref;
        }
        ref.pdfPath = path;
        ref.pdfPage = resolved;
    }

    // R1 Phase 3: the size comes from the tile workers, never from a page-map
    // build on the GUI thread. While pending, the ref carries path and page
    // (tilesReady matches on them) but is not valid. Unavailable results are
    // cached as invalid too; relinking clears the cache.
    QSizeF sizePt;
    switch (PdfTileCache::instance().pageSizePt(ref.pdfPath, ref.pdfPage, &sizePt)) {
    case PdfTileCache::PageSize::Known:
        ref.pageSizePt = sizePt;
        ref.pending = false;
        break;
    case PdfTileCache::PageSize::Pending:
        ref.pending = true;
        break;
    case PdfTileCache::PageSize::Unavailable:
        ref = PdfPageRef();
        break;
    }
    m_pdfPageRefs.insert(key, ref);
    return ref;
}

bool DocumentViewport::pdfPlanInputs(const Page* page, int pageIndex, PdfPageRef* ref,
                                     qreal* scale, QRectF* visibleDevice,
                                     qreal* deviceScale) const
{
    *ref = pdfPageRefFor(page);
    if (!ref->isValid() || page->size.width() <= 0.0 || m_camera.zoom() <= 0.0) {
        return false;
    }
    // Page-local device pixels per logical pixel, and device pixels per PDF
    // point through the page/PDF size ratio (Q3.8; normally 96/72).
    const qreal deviceScalePx = m_camera.zoom() * devicePixelRatioF();
    *deviceScale = deviceScalePx;
    *scale = deviceScalePx * page->size.width() / ref->pageSizePt.width();

    const QPointF pos = pagePosition(pageIndex);
    const QRectF viewDoc(m_camera.pan(), QSizeF(width() / m_camera.zoom(), height() / m_camera.zoom()));
    const QRectF visibleDoc = viewDoc.intersected(QRectF(pos, page->size));
    *visibleDevice = QRectF((visibleDoc.left() - pos.x()) * deviceScalePx,
                            (visibleDoc.top() - pos.y()) * deviceScalePx,
                            visibleDoc.width() * deviceScalePx,
                            visibleDoc.height() * deviceScalePx);
    return true;
}

void DocumentViewport::requestNeighbourPdfBases()
{
    if (!m_document || m_document->isEdgeless()) {
        return;
    }
    const QVector<int> visible = visiblePages();
    if (visible.isEmpty()) {
        return;
    }
    // Q1.4: visible +-2 pages (+-4 in two-column, i.e. a row above and below).
    const int range = (m_camera.layoutMode() == LayoutMode::TwoColumn) ? 4 : 2;
    const int first = std::max(0, visible.first() - range);
    const int last = std::min(m_document->pageCount() - 1, visible.last() + range);
    const quint8 style = pdfTileStyle();
    PdfTileCache& cache = PdfTileCache::instance();
    for (int i = first; i <= last; ++i) {
        if (visible.contains(i)) {
            continue;  // visible pages request their base while painting
        }
        const PdfPageRef ref = pdfPageRefFor(m_document->page(i));
        if (ref.isValid()) {
            cache.requestBase(pdfRequesterId(), ref, style, std::abs(i - m_currentPageIndex));
        }
    }
}

void DocumentViewport::onPdfTilesReady(const QString& pdfPath, int pdfPage)
{
    if (!m_document || m_document->isEdgeless()) {
        return;
    }
    for (int pageIndex : visiblePages()) {
        const PdfPageRef ref = pdfPageRefFor(m_document->page(pageIndex));
        if (ref.pdfPage == pdfPage && ref.pdfPath == pdfPath) {
            // Repaint just that page.
            const QPointF pos = pagePosition(pageIndex);
            const QSizeF size = m_document->pageSizeAt(pageIndex);
            update(QRectF((pos - m_camera.pan()) * m_camera.zoom(), size * m_camera.zoom())
                       .toAlignedRect().intersected(rect()));
        }
    }
}

void DocumentViewport::cancelPdfTileRequests()
{
    // Results go to the app-wide cache, never to this viewport, so there is
    // nothing to wait for: just drop this viewport's queued/in-flight work.
    if (PdfTileCache* cache = PdfTileCache::existingInstance()) {
        cache->bumpGeneration(pdfRequesterId());
    }
}

// ===== Stroke Cache Helpers (Task 1.3.7) =====

void DocumentViewport::preloadStrokeCaches()
{
    // Edgeless uses tile-based loading (evictDistantTiles)
    if (!m_document || m_document->isEdgeless()) {
        return;
    }
    const QVector<int> visible = visiblePages();
    if (visible.isEmpty()) {
        return;
    }

    ContentResidency::PageHooks hooks;
    hooks.isPinned = [this](int pageIndex) {
        return m_inlineEditSession.active
            && m_inlineEditSession.document == m_document
            && m_inlineEditSession.pageIndex == pageIndex;
    };
    // CR-O1: no dangling pointers in the selection or hover after eviction
    hooks.willEvict = [this](Page* page) {
        if (page->objects.empty()) {
            return;
        }
        bool selectionChanged = false;
        for (const auto& obj : page->objects) {
            if (m_objectTool->releaseObject(obj.get())) {
                selectionChanged = true;
            }
        }
        if (selectionChanged) {
            emit objectSelectionChanged();
        }
    };
    m_residency.updatePaged(m_document, visible.first(), visible.last(),
                            m_camera.zoom(), devicePixelRatioF(), hooks);
}

void DocumentViewport::evictDistantTiles()
{
    // Edgeless with lazy loading only
    if (!m_document || !m_document->isEdgeless() || !m_document->isLazyLoadEnabled()) {
        return;
    }

    ContentResidency::TileHooks hooks;
    hooks.isPinned = [this](Document::TileCoord coord) {
        return m_inlineEditSession.active
            && m_inlineEditSession.document == m_document
            && m_inlineEditSession.tileCoord == coord;
    };
    // CR-O1: no dangling pointers in the selection or hover after eviction
    hooks.willEvict = [this](Page* tile) {
        bool selectionChanged = false;
        for (const auto& obj : tile->objects) {
            if (m_objectTool->releaseObject(obj.get())) {
                selectionChanged = true;
            }
        }
        return selectionChanged;
    };
    if (m_residency.evictDistantTiles(m_document, visibleRect(), m_camera.zoom(),
                                      devicePixelRatioF(), hooks)) {
        emit objectSelectionChanged();
    }
}

void DocumentViewport::releaseFocusCachesBelowThreshold()
{
    if (!m_document) return;
    ContentResidency::releaseFocusCaches(
        m_document, m_document->isEdgeless() ? QVector<int>() : visiblePages(),
        m_camera.zoom(), devicePixelRatioF());
}

// ===== Input Routing (Task 1.3.8) =====

void DocumentViewport::handlePointerEvent(const PointerEvent& pe)
{
    switch (pe.type) {
        case PointerEvent::Press:
            handlePointerPress(pe);
            break;
        case PointerEvent::Move:
            handlePointerMove(pe);
            break;
        case PointerEvent::Release:
            handlePointerRelease(pe);
            break;
    }
}

void DocumentViewport::handlePointerPress(const PointerEvent& pe)
{
    if (!m_document) return;
    
    // Ensure keyboard focus for shortcuts (stylus events don't auto-focus like mouse)
    if (!hasFocus()) {
        setFocus(Qt::OtherFocusReason);
    }
    
    // Start the pointer sequence (active, source, position, eraser end)
    m_input.beginPointer(pe);
    
    // Determine which page to draw on
    if (pe.pageHit.valid()) {
        m_activeDrawingPage = pe.pageHit.pageIndex;
    } else {
        // Pointer is not on any page (in gap or outside content)
        m_activeDrawingPage = -1;
    }
    
    // Two-column UX: Update current page when touching a page with an editing tool
    // This ensures undo/redo operates on the page the user is actually editing,
    // not just the page at viewport center (which may be incorrect in 2-column mode)
    if (!m_document->isEdgeless() && pe.pageHit.valid()) {
        int touchedPage = pe.pageHit.pageIndex;
        if (touchedPage != m_currentPageIndex) {
            m_currentPageIndex = touchedPage;
            emit currentPageChanged(m_currentPageIndex);
            emit undoAvailableChanged(canUndo());
            emit redoAvailableChanged(canRedo());
        }
    }
    
    // Empty space around the pages acts as the Pan tool, so a stylus user can
    // move the view without reaching for the keyboard or a touchscreen. Only
    // armed here: the gesture becomes a pan on the first move past the slop, so
    // a tap costs no viewport grab and still reaches handleOffPagePanTap().
    m_pointerOwner = nullptr;
    if (m_input.armOffPagePan(pe)) {
        return;
    }
    
    // R1 Phase 4: the sequence belongs to the controller of the tool it
    // starts with (the eraser end selects the eraser), until its release.
    m_pointerOwner = controllerFor(m_input.effectiveTool());
    m_pointerOwner->press(pe);
}

void DocumentViewport::legacyPointerPress(const PointerEvent& pe)
{
    // Handle tool-specific actions (the tools still in the legacy controller)
    if (m_currentTool == ToolType::Highlighter) {
        // Phase A: Text selection / highlighter tool
        handlePointerPress_Highlighter(pe);
    }
}

void DocumentViewport::handlePointerMove(const PointerEvent& pe)
{
    if (!m_document || !m_input.pointerActive()) return;
    
    // Record the position; the previous one is for the eraser cursor repaint
    m_input.trackPointer(pe.viewportPos);
    
    // Off-page pan runs ahead of every tool branch, the eraser included: a
    // hardware eraser press is latched before dispatch, so checking this later
    // would pan and erase at the same time.
    if (m_input.routeOffPagePanMove(pe)) {
        return;
    }
    
    // CRITICAL: Some tablet drivers don't report eraser on Press but DO report it on Move.
    // If ANY event in the stroke has isEraser, treat the whole stroke as eraser.
    // This is the same pattern used in InkCanvas.
    m_input.latchHardwareEraser(pe.isEraser);
    
    // R1 Phase 4: moves go to the sequence's controller - except once the
    // eraser end is latched, when they erase whatever the sequence started as.
    ToolController* controller = (m_input.effectiveTool() == ToolType::Eraser)
        ? controllerFor(ToolType::Eraser)
        : sequenceController();
    controller->move(pe);
}

void DocumentViewport::legacyPointerMove(const PointerEvent& pe)
{
    // Phase A: Highlighter tool - update text selection
    if (m_currentTool == ToolType::Highlighter && m_textSelection.isSelecting) {
        handlePointerMove_Highlighter(pe);
        return;
    }
    
}

void DocumentViewport::handlePointerRelease(const PointerEvent& pe)
{
    if (!m_document) return;
    
    // Close the eraser's undo batch before any branch can return: the release
    // itself never erases, so this is the end of the pass.
    m_eraserTool->commitGesture();
    
    // Off-page pan: either finish the pan, or treat a press that never moved as
    // the tap that used to clear the selection. Ends the pointer sequence.
    if (m_input.finishOffPagePan(pe)) {
        m_pointerOwner = nullptr;
        m_activeDrawingPage = -1;
        updateHighlighterCursor();
        update();
        return;
    }
    
    ToolController* controller = sequenceController();
    m_pointerOwner = nullptr;
    controller->release(pe);
}

void DocumentViewport::legacyPointerRelease(const PointerEvent& pe)
{
    // Phase A: Highlighter tool - finalize text selection
    if (m_currentTool == ToolType::Highlighter) {
        handlePointerRelease_Highlighter(pe);
        return;
    }
    
    Q_UNUSED(pe);
    finishPointerSequence();
}

// ===== Tool controllers and viewport services (R1 Phase 4) =====

ToolController* DocumentViewport::controllerFor(ToolType tool) const
{
    switch (tool) {
    case ToolType::Pen:
    case ToolType::Marker:
        return m_penTool.get();
    case ToolType::Pan:
        return m_panTool.get();
    case ToolType::Eraser:
        return m_eraserTool.get();
    case ToolType::Lasso:
        return m_lassoTool.get();
    case ToolType::ObjectSelect:
        return m_objectTool.get();
    default:
        return m_legacyTool.get();
    }
}

ToolController* DocumentViewport::sequenceController() const
{
    // A sequence with no press (a test driving moves directly) goes to the
    // tool in effect.
    return m_pointerOwner ? m_pointerOwner : controllerFor(m_input.effectiveTool());
}

QVector<ToolController*> DocumentViewport::overlayControllers() const
{
    // Fixed order within each overlay slot: pen, lasso, objects, eraser. The
    // tools left in the legacy controller draw no tool overlays.
    QVector<ToolController*> out;
    for (ToolController* c : {controllerFor(ToolType::Pen),
                              controllerFor(ToolType::Lasso),
                              controllerFor(ToolType::ObjectSelect),
                              controllerFor(ToolType::Eraser)}) {
        if (c && !out.contains(c)) {
            out.append(c);
        }
    }
    return out;
}

const ViewportCamera& DocumentViewport::camera() const { return m_camera; }
InputRouter& DocumentViewport::input() { return m_input; }
QRect DocumentViewport::viewportRect() const { return rect(); }
qreal DocumentViewport::viewportDpr() const { return devicePixelRatioF(); }
int DocumentViewport::activeDrawingPage() const { return m_activeDrawingPage; }
void DocumentViewport::setActiveDrawingPage(int pageIndex) { m_activeDrawingPage = pageIndex; }
int DocumentViewport::edgelessActiveLayer() const { return m_edgelessActiveLayerIndex; }
UndoSink& DocumentViewport::undoSink() { return *this; }

void DocumentViewport::notify(ViewportEvent event, int pageIndex)
{
    switch (event) {
    case ViewportEvent::DocumentModified: emit documentModified(); break;
    case ViewportEvent::StrokesChanged: emit strokesChanged(); break;
    case ViewportEvent::PageModified: emit pageModified(pageIndex); break;
    case ViewportEvent::LassoSelectionChanged:
        emit lassoSelectionChanged(m_lassoTool->hasSelection());
        break;
    case ViewportEvent::StrokeClipboardChanged:
        emit strokeClipboardChanged(LassoController::clipboardHasContent());
        break;
    case ViewportEvent::ObjectSelectionChanged: emit objectSelectionChanged(); break;
    case ViewportEvent::ObjectInsertModeChanged:
        emit objectInsertModeChanged(m_objectTool->insertMode());
        break;
    case ViewportEvent::ObjectActionModeChanged:
        emit objectActionModeChanged(m_objectTool->actionMode());
        break;
    case ViewportEvent::ObjectClipboardChanged:
        emit objectClipboardChanged(ObjectSelectController::clipboardHasObjects());
        break;
    case ViewportEvent::TextBoxLayoutCommitted: emit textBoxLayoutCommitted(); break;
    case ViewportEvent::LinkObjectListMayHaveChanged: emit linkObjectListMayHaveChanged(); break;
    }
}

void DocumentViewport::markOcrDirtyPage(int pageIndex) { m_ocrDirtyPages.insert(pageIndex); }
void DocumentViewport::markOcrDirtyTile(Document::TileCoord tile) { m_ocrDirtyTiles.insert(tile); }
void DocumentViewport::requestRepaint() { update(); }
void DocumentViewport::requestRepaint(const QRect& viewportRect) { update(viewportRect); }
void DocumentViewport::requestRepaint(const QRegion& viewportRegion) { update(viewportRegion); }
void DocumentViewport::setToolCursor(const QCursor& cursor) { setCursor(cursor); }
void DocumentViewport::refreshCursor() { updateHighlighterCursor(); }
QPixmap DocumentViewport::grabViewport() { return grabOpaqueViewport(); }
int DocumentViewport::currentPage() const { return m_currentPageIndex; }
const ObjectLocator& DocumentViewport::objectLocator() const { return m_objectLocator; }
QWidget* DocumentViewport::hostWidget() { return this; }

void DocumentViewport::abortPointerSequence()
{
    m_input.endPointer();
    m_eraserTool->cancelGesture();
}

// ----- ObjectHost (what the object tools still need from the viewport) -----
bool DocumentViewport::inlineEditActive() const { return m_inlineEditSession.active; }
QString DocumentViewport::inlineEditObjectId() const { return m_inlineEditSession.objectId; }
QColor DocumentViewport::newTextBoxColor() const { return m_penTool->penColor(); }
void DocumentViewport::requestOcrConversion(InsertedObject* obj) { emit convertOcrTextRequested(obj); }
bool DocumentViewport::positionPairingActive() const { return m_positionPairing.active; }
QString DocumentViewport::positionPairingOriginId() const { return m_positionPairing.originObjectId; }
bool DocumentViewport::enteringAdjustMode() const { return m_enteringAdjustMode; }
bool DocumentViewport::pointerInViewport() const { return m_pointerInViewport; }

void DocumentViewport::finishPointerSequence()
{
    m_input.endPointer();
    m_activeDrawingPage = -1;
    // The next press starts a fresh sweep; never bridge two separate contacts.
    m_eraserTool->invalidateSweep();

    // Pre-load stroke caches after interaction. Neighbour PDF bases are
    // requested on scroll/zoom settle, not here (no churn during rapid strokes).
    preloadStrokeCaches();

    update();
}

void DocumentViewport::push(const UndoAction& action) { pushUndoAction(action); }

void DocumentViewport::pushPageStroke(int pageIndex, UndoAction::Type type,
                                      const VectorStroke& stroke, int layerIndex)
{
    pushPageStrokeUndo(pageIndex, type, stroke, layerIndex);
}

// =============================================================================
// Object Selection Tool Handlers (Phase O2)
// =============================================================================

int DocumentViewport::pageIndexForObject(InsertedObject* obj) const
{
    if (!m_document || !obj || m_document->isEdgeless()) {
        return -1;
    }
    
    // Resolved by ownership: callers use this after relocation, when a page
    // index cached elsewhere may be stale. The locator checks its answer
    // against the page, and never loads one.
    return m_objectLocator.locate(obj->id, m_currentPageIndex).pageIndex;
}

// ===== OCR to text box conversion =====

Page* DocumentViewport::locateObjectContainer(
    const QString& objectId, int& pageIndex,
    Document::TileCoord& tileCoord) const
{
    pageIndex = -1;
    tileCoord = {0, 0};
    if (!m_document || objectId.isEmpty())
        return nullptr;

    const ObjectLocator::Location located = m_objectLocator.locate(objectId, m_currentPageIndex);
    pageIndex = located.pageIndex;
    tileCoord = located.tile;
    return located.container;
}

InsertedObject* DocumentViewport::objectById(const QString& objectId) const
{
    int pageIndex = -1;
    Document::TileCoord tileCoord = {0, 0};
    Page* container = locateObjectContainer(objectId, pageIndex, tileCoord);
    return container ? container->objectById(objectId) : nullptr;
}

void DocumentViewport::forgetObject(const QString& objectId)
{
    if (objectId.isEmpty())
        return;
    m_objectLocator.forget(objectId);

    if (m_inlineEditSession.active
        && m_inlineEditSession.objectId == objectId) {
        // The object is already doomed, so the session cannot commit into it.
        endInlineTextEdit(false, true);
    }

    if (m_textBoxFormatTransaction.active
        && m_textBoxFormatTransaction.objectId == objectId) {
        closeTextBoxFormatPopups(false);
        finishTextBoxFormatInteraction(false);
    }

    // The object is being destroyed, so a pending description edit has nowhere
    // to land.
    closeLinkObjectBarPopups(false);

    // A half-made position link whose origin is being deleted has no other end
    // left to write, so drop it rather than let it strand.
    if (m_positionPairing.active
        && m_positionPairing.originObjectId == objectId) {
        cancelPositionLinkPairing();
    }

    if (m_objectTool->hoveredObject() && m_objectTool->hoveredObject()->id == objectId)
        m_objectTool->clearHover();

    m_objectTool->deselectObjectById(objectId);
}

void DocumentViewport::persistOcrSidecar(Page* container, int pageIndex,
                                         Document::TileCoord tileCoord)
{
    if (!m_document || !container)
        return;

    if (m_document->isEdgeless()) {
        m_document->markTileDirty(tileCoord);
        m_document->saveTileOcr(tileCoord);
    } else {
        if (pageIndex >= 0)
            m_document->markPageDirty(pageIndex);
        m_document->savePageOcr(container->uuid, container);
    }
    invalidateOcrBlockCache(pageIndex);
}

void DocumentViewport::applyOcrConversion(const UndoAction& action)
{
    if (!m_document)
        return;

    // The container may have been evicted since the action was recorded, so
    // reload it the way the other object undo paths do.
    Page* container = m_document->isEdgeless()
        ? m_document->getOrCreateTile(action.objectTileCoord.first,
                                      action.objectTileCoord.second)
        : m_document->page(action.objectPageIndex);
    if (!container)
        return;

    const QString ocrId =
        action.ocrSourceObjectData.value(QStringLiteral("id")).toString();

    for (const auto& strokeId : action.ocrSuppressedStrokeIdsAdded)
        container->suppressedStrokeIds.insert(strokeId);
    if (!action.ocrDismissedBlockKeyAdded.isEmpty()) {
        container->dismissedOcrBlockKeys.insert(
            action.ocrDismissedBlockKeyAdded);
    }

    for (int i = container->ocrTextBlocks.size() - 1; i >= 0; --i) {
        if (container->ocrTextBlocks[i].id == ocrId) {
            container->ocrTextBlocks.removeAt(i);
            break;
        }
    }

    if (!ocrId.isEmpty()) {
        forgetObject(ocrId);
        container->removeObject(ocrId);
    }

    auto textBox = InsertedObject::fromJson(action.objectData);
    if (textBox) {
        m_document->updateMaxObjectExtent(textBox.get());
        container->addObject(std::move(textBox));
    }

    m_document->recalculateMaxObjectExtent();
    persistOcrSidecar(container, action.objectPageIndex,
                      action.objectTileCoord);
}

void DocumentViewport::revertOcrConversion(const UndoAction& action)
{
    if (!m_document)
        return;

    Page* container = m_document->isEdgeless()
        ? m_document->getOrCreateTile(action.objectTileCoord.first,
                                      action.objectTileCoord.second)
        : m_document->page(action.objectPageIndex);
    if (!container)
        return;

    forgetObject(action.objectId);
    container->removeObject(action.objectId);

    // Only the ids this conversion added: a stroke suppressed by an earlier
    // OCR deletion must stay suppressed.
    for (const auto& strokeId : action.ocrSuppressedStrokeIdsAdded)
        container->suppressedStrokeIds.remove(strokeId);
    if (!action.ocrDismissedBlockKeyAdded.isEmpty()) {
        container->dismissedOcrBlockKeys.remove(
            action.ocrDismissedBlockKeyAdded);
    }

    if (action.ocrSourceBlockValid) {
        const int index = qBound(0, action.ocrSourceBlockIndex,
                                 container->ocrTextBlocks.size());
        container->ocrTextBlocks.insert(
            index, OcrTextBlock::fromJson(action.ocrSourceBlock));
    }

    auto ocrObject = InsertedObject::fromJson(action.ocrSourceObjectData);
    if (auto* restored = dynamic_cast<OcrTextObject*>(ocrObject.get())) {
        restored->showConfidence = action.ocrSourceObjectData
            .value(QStringLiteral("uiShowConfidence")).toBool(false);
        restored->ocrSnapEnabled = action.ocrSourceObjectData
            .value(QStringLiteral("uiSnapEnabled")).toBool(false);
        restored->ocrCjkGridMode = action.ocrSourceObjectData
            .value(QStringLiteral("uiCjkGridMode")).toBool(false);
        restored->ocrGridSpacing = action.ocrSourceObjectData
            .value(QStringLiteral("uiGridSpacing")).toInt(32);
    }
    if (ocrObject) {
        m_document->updateMaxObjectExtent(ocrObject.get());
        container->addObject(std::move(ocrObject));
    }

    m_document->recalculateMaxObjectExtent();
    persistOcrSidecar(container, action.objectPageIndex,
                      action.objectTileCoord);
}

// ===== LinkObject Creation (Phase C.3.2 & C.4.5) =====

// The badge is a 24x24 icon in the margin, so it cannot carry the mark's own
// 50%-alpha tint and stay legible on a white page. Both the creation path and
// the post-hoc recolour derive it here so the two cannot drift apart.
static QColor badgeTintForHighlight(const QColor& regionColor)
{
    QColor tint = regionColor;
    tint.setRed(tint.red() * 0.5);
    tint.setGreen(tint.green() * 0.5);
    tint.setBlue(tint.blue() * 0.5);
    tint.setAlpha(255);
    return tint;
}

HighlightRegion::SourceRange
DocumentViewport::buildHighlightSourceRange(int pageIndex) const
{
    HighlightRegion::SourceRange range;
    range.source = static_cast<HighlightRegion::Source>(m_textSelection.source);
    range.startBoxIndex = m_textSelection.startBoxIndex;
    range.startCharIndex = m_textSelection.startCharIndex;
    range.endBoxIndex = m_textSelection.endBoxIndex;
    range.endCharIndex = m_textSelection.endCharIndex;

    // Paged only: the page is identified by UUID, never by index, so the range
    // survives page reordering. Edgeless addresses its OCR cache by tile and
    // has no page UUID to record.
    if (m_document && !m_document->isEdgeless()) {
        if (const Page* page = m_document->page(pageIndex)) {
            range.pageUuid = page->uuid;
        }
    }
    return range;
}

LinkObject* DocumentViewport::createLinkObjectForHighlight(
    int pageIndex, const QVector<QRectF>& regionRects)
{
    if (!m_document || regionRects.isEmpty()) {
        return nullptr;
    }

    const bool edgeless = m_document->isEdgeless();

    auto linkObj = std::make_unique<LinkObject>();
    // Auto-derived from the selection, so descriptionUserEdited stays false and
    // the annotation counts as "nothing worth opening" until the user acts.
    linkObj->description = m_textSelection.selectedText;

    linkObj->iconColor = badgeTintForHighlight(m_highlighterColor);

    linkObj->region.style =
        static_cast<HighlightRegion::Style>(m_autoHighlightStyle);
    linkObj->region.color = m_highlighterColor;
    linkObj->region.sourceRange = buildHighlightSourceRange(pageIndex);

    if (edgeless) {
        // Positions are stored tile-local, so rebase the document-space rects
        // onto the tile that owns the region's top-left corner. The region may
        // extend past that tile; objects render unclipped and both the render
        // and hit-test paths widen their tile query by maxObjectExtent(), which
        // the updateMaxObjectExtent() call below keeps current.
        QRectF bounds;
        for (const QRectF& r : regionRects) {
            bounds = bounds.isNull() ? r : bounds.united(r);
        }

        auto coord = m_document->tileCoordForPoint(bounds.topLeft());
        Page* targetTile = m_document->getOrCreateTile(coord.first, coord.second);
        if (!targetTile) {
            return nullptr;
        }

        const QPointF tileOrigin(coord.first * Document::EDGELESS_TILE_SIZE,
                                 coord.second * Document::EDGELESS_TILE_SIZE);
        QVector<QRectF> tileRects;
        tileRects.reserve(regionRects.size());
        for (const QRectF& r : regionRects) {
            tileRects.append(r.translated(-tileOrigin));
        }
        linkObj->setRegionFromPageRects(tileRects);

        int activeLayer = m_edgelessActiveLayerIndex;
        int defaultAffinity = activeLayer - 1;
        linkObj->setLayerAffinity(defaultAffinity);
        linkObj->zOrder = m_objectTool->getNextZOrderForAffinity(targetTile, defaultAffinity);

        LinkObject* rawPtr = linkObj.get();
        targetTile->addObject(std::move(linkObj));
        m_document->markTileDirty(coord);
        m_document->updateMaxObjectExtent(rawPtr);

        pushObjectInsertUndo(rawPtr, pageIndex, coord);

        // Surface the annotation's controls straight away, without making the
        // user switch to ObjectSelect and hunt for a badge.
        m_objectTool->selectObject(rawPtr, false);

#ifdef QT_DEBUG
        qDebug() << "Created highlight annotation on edgeless tile"
                 << coord.first << coord.second
                 << "rects:" << rawPtr->region.rects.size()
                 << "description:" << rawPtr->description.left(30);
#endif
        return rawPtr;
    }

    // ---------- Paged path ----------
    Page* page = m_document->page(pageIndex);
    if (!page) {
        return nullptr;
    }

    // Deliberately NOT clamped to the page. ObjectConstraints::clampAxis()
    // centres anything wider than the page and otherwise shifts it inward,
    // either of which would drag the mark off the text it annotates. The rects
    // come from text inside the page, so only the badge overhangs, and
    // objectAtPoint()'s neighbour-page sweep already reaches overhanging
    // objects.
    linkObj->setRegionFromPageRects(regionRects);

    int activeLayer = page->activeLayerIndex;
    int defaultAffinity = activeLayer - 1;
    linkObj->setLayerAffinity(defaultAffinity);
    linkObj->zOrder = m_objectTool->getNextZOrderForAffinity(page, defaultAffinity);

    LinkObject* rawPtr = linkObj.get();
    page->addObject(std::move(linkObj));
    m_document->markPageDirty(pageIndex);
    m_document->updateMaxObjectExtent(rawPtr);

    pushObjectInsertUndo(rawPtr, pageIndex, {});

    // SB2: keep the outline cache current and notify listeners (scroll bar +
    // notes sidebar). A brand-new highlight has no filled slot and no
    // user-written description, so the marker filter drops it until it does.
    m_document->refreshLinkOutlineFor(pageIndex);
    emit linkObjectListMayHaveChanged();

    // Surface the annotation's controls straight away, without making the user
    // switch to ObjectSelect and hunt for a badge.
    m_objectTool->selectObject(rawPtr, false);

#ifdef QT_DEBUG
    qDebug() << "Created highlight annotation on page" << pageIndex
             << "rects:" << rawPtr->region.rects.size()
             << "description:" << rawPtr->description.left(30);
#endif
    return rawPtr;
}

void DocumentViewport::createLinkObjectAtPosition(int pageIndex, const QPointF& pagePos, const QPointF& viewportPos)
{
    // Phase C.4.5: Create empty LinkObject at specified position
    if (!m_document) return;
    
    auto linkObj = std::make_unique<LinkObject>();
    linkObj->position = pagePos;
    linkObj->description = QString();  // Empty for manual creation
    
    // Store raw pointer BEFORE std::move
    LinkObject* rawPtr = linkObj.get();
    
    // Track tile coord for undo (edgeless mode)
    Document::TileCoord insertedTileCoord = {0, 0};
    
    if (m_document->isEdgeless()) {
        // Edgeless mode: pagePos is already tile-local from ObjectSelectController::press
        // BUG FIX: Use viewportPos from the input event to determine tile coordinate.
        // Previously used QCursor::pos() which gives wrong results for tablet/stylus input
        // (cursor position can differ from tablet event position, causing objects to be
        // placed on the wrong tile - typically 1 tile to the right on leftmost tiles).
        QPointF docPos = viewportToDocument(viewportPos);
        auto coord = m_document->tileCoordForPoint(docPos);
        
        Page* targetTile = m_document->getOrCreateTile(coord.first, coord.second);
        if (!targetTile) {
            qWarning() << "createLinkObjectAtPosition: Failed to get/create tile";
            return;
        }
        
        // Default affinity based on active layer
        int activeLayer = m_edgelessActiveLayerIndex;
        int defaultAffinity = activeLayer - 1;
        linkObj->setLayerAffinity(defaultAffinity);
        
        // Set zOrder so new object appears on top of existing objects with same affinity
        linkObj->zOrder = m_objectTool->getNextZOrderForAffinity(targetTile, defaultAffinity);
        
        targetTile->addObject(std::move(linkObj));
        m_document->markTileDirty(coord);
        insertedTileCoord = coord;
    } else {
        // Paged mode
        Page* page = m_document->page(pageIndex);
        if (!page) {
            qWarning() << "createLinkObjectAtPosition: No page at index" << pageIndex;
            return;
        }
        
        // Default affinity based on active layer
        int activeLayer = page->activeLayerIndex;
        int defaultAffinity = activeLayer - 1;
        linkObj->setLayerAffinity(defaultAffinity);
        
        // Set zOrder so new object appears on top of existing objects with same affinity
        linkObj->zOrder = m_objectTool->getNextZOrderForAffinity(page, defaultAffinity);
        
        // A click near the right/bottom edge would otherwise leave part of the
        // 24pt icon hanging off the page
        linkObj->position = m_objectTool->clampObjectPositionToPage(pageIndex, linkObj->position, linkObj->size);
        
        page->addObject(std::move(linkObj));
        m_document->markPageDirty(pageIndex);
    }
    
    // Push undo action
    pushObjectInsertUndo(rawPtr, pageIndex, insertedTileCoord);
    
    // Select the new object
    m_objectTool->deselectAllObjects();
    m_objectTool->selectObject(rawPtr, false);
    
    emit documentModified();
    // SB2: a brand-new LinkObject adds a scroll-bar marker. Refresh the outline
    // cache for the owning container and notify listeners (scroll bar + notes).
    markLinkContainerDirtyAndRefreshOutline(rawPtr);
    emit linkObjectListMayHaveChanged();
    update();
    
#ifdef SPEEDYNOTE_DEBUG
    if (m_document && m_document->isEdgeless()) {
        QPointF docPos = viewportToDocument(viewportPos);
        auto coord = m_document->tileCoordForPoint(docPos);
        QPointF tileOrigin(coord.first * Document::EDGELESS_TILE_SIZE,
                           coord.second * Document::EDGELESS_TILE_SIZE);
        qDebug() << "createLinkObjectAtPosition (edgeless): "
                 << "pagePos (stored as position) =" << pagePos
                 << "tile =" << coord.first << "," << coord.second
                 << "docPos from viewportPos =" << docPos
                 << "tileOrigin =" << tileOrigin;
    } else {
    qDebug() << "createLinkObjectAtPosition: Created LinkObject at" << pagePos;
    }
#endif
}

// ===== Phase 2C: Text Box Creation =====

bool DocumentViewport::hasActiveInlineTextEdit() const
{
    return m_inlineEditSession.active;
}

bool DocumentViewport::inlineEditTargetContains(
    const QPointF& viewportPos) const
{
    if (!m_inlineEditSession.active || !m_inlineTextBoxEditor)
        return false;
    if (m_inlineTextBoxEditor->isVisible()
        && m_inlineTextBoxEditor->geometry().contains(
               viewportPos.toPoint())) {
        return true;
    }
    TextBoxObject* textBox = resolveInlineTextBox();
    return textBox
        && m_objectTool->objectBoundsInViewport(textBox).contains(viewportPos);
}

bool DocumentViewport::inlineTextEditorHasFocus() const
{
    return m_inlineTextBoxEditor && m_inlineEditSession.active
        && (m_inlineTextBoxEditor->hasFocus()
            || m_inlineTextBoxEditor->isAncestorOf(
                QApplication::focusWidget()));
}

bool DocumentViewport::textBoxFormatBarHasFocus() const
{
    return m_textBoxFormatBar && m_textBoxFormatBar->controlHasFocus();
}

TextBoxObject* DocumentViewport::selectedTextBoxForFormatting() const
{
    if (!m_document || m_objectTool->selectedObjects().size() != 1)
        return nullptr;
    InsertedObject* selected = m_objectTool->selectedObjects().first();
    if (!selected || selected->type() != QLatin1String("textbox"))
        return nullptr;
    auto* textBox = static_cast<TextBoxObject*>(selected);
    int pageIndex = -1;
    Document::TileCoord tileCoord = {0, 0};
    return locateTextBoxObject(textBox, pageIndex, tileCoord)
        ? textBox : nullptr;
}

bool DocumentViewport::locateTextBoxObject(
    TextBoxObject* textBox, int& pageIndex,
    Document::TileCoord& tileCoord) const
{
    pageIndex = -1;
    tileCoord = {0, 0};
    if (!m_document || !textBox)
        return false;

    if (m_document->isEdgeless()) {
        if (const ObjectLocator::Location located = m_objectLocator.locate(textBox)) {
            tileCoord = located.tile;
            return true;
        }
        return false;
    }

    pageIndex = pageIndexForObject(textBox);
    return pageIndex >= 0 && pageIndex < m_document->pageCount();
}

TextBoxObject* DocumentViewport::resolveTextBoxFormatTarget() const
{
    if (!m_textBoxFormatTransaction.active || !m_document
        || m_textBoxFormatTransaction.document != m_document) {
        return nullptr;
    }

    Page* container = nullptr;
    if (m_document->isEdgeless()) {
        const auto coord = m_textBoxFormatTransaction.tileCoord;
        container = m_document->getTile(coord.first, coord.second);
    } else if (m_textBoxFormatTransaction.pageIndex >= 0
               && m_textBoxFormatTransaction.pageIndex
                    < m_document->pageCount()) {
        container = m_document->page(
            m_textBoxFormatTransaction.pageIndex);
    }
    InsertedObject* object = container
        ? container->objectById(m_textBoxFormatTransaction.objectId)
        : nullptr;
    if (!object) {
        // The transaction pins the page/tile it started on, but an edgeless
        // object can relocate mid-preview. Losing the target here would strand
        // the preview mutations with no undo record and no way to roll back,
        // so fall back to an id search across everything loaded.
        object = objectById(m_textBoxFormatTransaction.objectId);
    }
    if (!object || object->type() != QLatin1String("textbox"))
        return nullptr;
    return static_cast<TextBoxObject*>(object);
}

void DocumentViewport::ensureTextBoxFormatBar()
{
    if (m_textBoxFormatBar)
        return;

    m_textBoxFormatBar = new TextBoxFormatBar(this);
    m_textBoxFormatBar->setDarkMode(m_isDarkMode);
    m_textBoxFormatBar->hide();

    connect(m_textBoxFormatBar,
            &TextBoxFormatBar::interactionStarted,
            this, &DocumentViewport::beginTextBoxFormatInteraction);
    connect(m_textBoxFormatBar,
            &TextBoxFormatBar::fontSizePreviewRequested,
            this, [this](qreal value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::FontSize, value);
    });
    connect(m_textBoxFormatBar,
            &TextBoxFormatBar::fontFamilyPreviewRequested,
            this, [this](const QString& value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::FontFamily, value);
    });
    connect(m_textBoxFormatBar,
            &TextBoxFormatBar::alignmentPreviewRequested,
            this, [this](TextAlignment value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::Alignment,
            static_cast<int>(value));
    });
    connect(m_textBoxFormatBar,
            &TextBoxFormatBar::fontColorPreviewRequested,
            this, [this](const QColor& value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::FontColor, value);
    });
    connect(m_textBoxFormatBar,
            &TextBoxFormatBar::backgroundColorPreviewRequested,
            this, [this](const QColor& value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::BackgroundColor, value);
    });
    connect(m_textBoxFormatBar,
            &TextBoxFormatBar::backgroundOpacityPreviewRequested,
            this, [this](int value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::BackgroundOpacity, value);
    });
    connect(m_textBoxFormatBar,
            &TextBoxFormatBar::borderPreviewRequested,
            this, [this](bool value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::Border, value);
    });
    connect(m_textBoxFormatBar,
            &TextBoxFormatBar::interactionFinished,
            this, &DocumentViewport::finishTextBoxFormatInteraction);
    connect(m_textBoxFormatBar,
            &TextBoxFormatBar::cancelInlineEditRequested,
            this, &DocumentViewport::cancelInlineTextEdit);
    connect(m_textBoxFormatBar,
            &TextBoxFormatBar::commitInlineEditRequested,
            this, &DocumentViewport::commitInlineTextEdit);
}

void DocumentViewport::syncTextBoxFormatBar()
{
    TextBoxObject* textBox = selectedTextBoxForFormatting();
    if (!textBox) {
        closeTextBoxFormatPopups(true);
        finishTextBoxFormatInteraction(true);
        if (m_textBoxFormatBar)
            m_textBoxFormatBar->hide();
        return;
    }

    ensureTextBoxFormatBar();
    if (!m_textBoxFormatTransaction.active)
        m_textBoxFormatBar->setValues(textBox->captureState());
    m_textBoxFormatBar->show();
    updateTextBoxFormatBarGeometry();
    m_textBoxFormatBar->raise();
}

bool DocumentViewport::pointerOverViewportWidget(const QPointF& viewportPos) const
{
    // childAt() is the same hit test Qt uses to deliver the event in the first
    // place: deepest visible child, skipping anything transparent for mouse
    // events. Naming individual widgets here is what left the missing-PDF
    // banner unreachable with a stylus, so let the widget tree answer instead.
    const QWidget* child = childAt(viewportPos.toPoint());
    return child && child != this;
}

/**
 * @brief Axis-aligned bounds of @p rect after rotating it about @p center.
 *
 * Object bounds are stored unrotated, so anything that positions a widget
 * beside a rotated object has to expand to the rotated hull first or it will
 * anchor to an edge the user cannot see.
 */
static QRectF rotatedViewportBounds(const QRectF& rect, const QPointF& center,
                                    qreal degrees)
{
    if (qFuzzyIsNull(degrees))
        return rect;

    const qreal radians = qDegreesToRadians(degrees);
    const qreal cosine = qCos(radians);
    const qreal sine = qSin(radians);
    auto rotate = [&](const QPointF& point) {
        const QPointF delta = point - center;
        return center + QPointF(delta.x() * cosine - delta.y() * sine,
                                delta.x() * sine + delta.y() * cosine);
    };

    QPolygonF corners;
    corners << rotate(rect.topLeft()) << rotate(rect.topRight())
            << rotate(rect.bottomRight()) << rotate(rect.bottomLeft());
    return corners.boundingRect();
}

void DocumentViewport::updateTextBoxFormatBarGeometry()
{
    if (!m_textBoxFormatBar || m_textBoxFormatBar->isHidden())
        return;
    TextBoxObject* textBox = selectedTextBoxForFormatting();
    if (!textBox) {
        m_textBoxFormatBar->hide();
        return;
    }

    const QRectF unrotated = m_objectTool->objectBoundsInViewport(textBox);
    if (unrotated.isEmpty())
        return;
    const QRectF objectRect = rotatedViewportBounds(
        unrotated, unrotated.center(), textBox->rotation);

    placeFloatingBar(m_textBoxFormatBar, objectRect);
}

void DocumentViewport::placeFloatingBar(QWidget* bar, const QRectF& anchorRect)
{
    if (!bar || anchorRect.isEmpty())
        return;

    const int inset = 8;
    const qreal gap = 8.0;
    const QRectF available = QRectF(rect()).adjusted(
        inset, inset, -inset, -inset);
    QSize size = bar->sizeHint();
    size.setWidth(qMin(size.width(),
                       qMax(1, available.toAlignedRect().width())));
    size.setHeight(qMin(size.height(),
                        qMax(1, available.toAlignedRect().height())));

    const qreal centeredX = anchorRect.center().x()
        - size.width() / 2.0;
    const qreal centeredY = anchorRect.center().y()
        - size.height() / 2.0;
    const QVector<QRectF> candidates = {
        QRectF(centeredX, anchorRect.top() - gap - size.height(),
               size.width(), size.height()),
        QRectF(centeredX, anchorRect.bottom() + gap,
               size.width(), size.height()),
        QRectF(anchorRect.right() + gap, centeredY,
               size.width(), size.height()),
        QRectF(anchorRect.left() - gap - size.width(), centeredY,
               size.width(), size.height())
    };

    QRectF chosen;
    for (const QRectF& candidate : candidates) {
        if (available.contains(candidate)) {
            chosen = candidate;
            break;
        }
    }
    if (chosen.isEmpty()) {
        auto overflowScore = [&available](const QRectF& candidate) {
            return qMax<qreal>(0.0, available.left() - candidate.left())
                + qMax<qreal>(0.0, candidate.right() - available.right())
                + qMax<qreal>(0.0, available.top() - candidate.top())
                + qMax<qreal>(0.0, candidate.bottom()
                              - available.bottom());
        };
        chosen = candidates.first();
        qreal bestScore = overflowScore(chosen);
        for (int i = 1; i < candidates.size(); ++i) {
            const qreal score = overflowScore(candidates.at(i));
            if (score < bestScore) {
                chosen = candidates.at(i);
                bestScore = score;
            }
        }
        chosen.moveLeft(qBound(available.left(), chosen.left(),
                               available.right() - chosen.width()));
        chosen.moveTop(qBound(available.top(), chosen.top(),
                              available.bottom() - chosen.height()));
    }

    bar->setGeometry(chosen.toAlignedRect());
    bar->raise();
}

// ===== LinkObject floating controls =====

bool DocumentViewport::linkObjectBarHasFocus() const
{
    return m_linkObjectBar && m_linkObjectBar->controlHasFocus();
}

LinkObject* DocumentViewport::selectedLinkForBar() const
{
    if (!m_document || m_objectTool->selectedObjects().size() != 1)
        return nullptr;
    InsertedObject* selected = m_objectTool->selectedObjects().first();
    if (!selected || selected->type() != QLatin1String("link"))
        return nullptr;
    return static_cast<LinkObject*>(selected);
}

void DocumentViewport::ensureLinkObjectBar()
{
    if (m_linkObjectBar)
        return;

    m_linkObjectBar = new LinkObjectBar(this);
    m_linkObjectBar->setDarkMode(m_isDarkMode);
    m_linkObjectBar->hide();

    connect(m_linkObjectBar, &LinkObjectBar::slotActivated,
            this, &DocumentViewport::activateLinkSlot);
    connect(m_linkObjectBar, &LinkObjectBar::slotCleared,
            this, &DocumentViewport::clearLinkSlot);
    connect(m_linkObjectBar, &LinkObjectBar::pairingCancelRequested,
            this, &DocumentViewport::cancelPositionLinkPairing);
    connect(m_linkObjectBar, &LinkObjectBar::linkObjectColorChanged,
            this, &DocumentViewport::setSelectedLinkColor);
    connect(m_linkObjectBar, &LinkObjectBar::regionColorChanged,
            this, &DocumentViewport::setSelectedLinkRegionColor);
    connect(m_linkObjectBar, &LinkObjectBar::regionStyleChanged,
            this, &DocumentViewport::setSelectedLinkRegionStyle);
    connect(m_linkObjectBar, &LinkObjectBar::linkObjectDescriptionChanged,
            this, &DocumentViewport::setSelectedLinkDescription);
    connect(m_linkObjectBar, &LinkObjectBar::adjustToggled,
            this, [this](bool adjusting) {
        if (adjusting) {
            if (!beginHighlightAdjust()) {
                // Nothing to adjust; put the toggle back rather than leaving it
                // stuck on with no session behind it.
                syncLinkObjectBar();
            }
        } else {
            commitHighlightAdjust();
        }
    });
}

void DocumentViewport::syncLinkObjectBar()
{
    LinkObject* link = selectedLinkForBar();
    if (!link) {
        // Discard rather than commit: the selection has already moved on by the
        // time this runs, so confirming here would write the text onto whatever
        // object is selected now. The selection-mutating call sites commit
        // first, while the correct object is still selected.
        closeLinkObjectBarPopups(false);
        if (m_linkObjectBar)
            m_linkObjectBar->hide();
        return;
    }

    ensureLinkObjectBar();

    LinkSlotState states[LinkObject::SLOT_COUNT];
    for (int i = 0; i < LinkObject::SLOT_COUNT; ++i) {
        switch (link->linkSlots[i].type) {
            case LinkSlot::Type::Empty:    states[i] = LinkSlotState::Empty; break;
            case LinkSlot::Type::Position: states[i] = LinkSlotState::Position; break;
            case LinkSlot::Type::Url:      states[i] = LinkSlotState::Url; break;
            case LinkSlot::Type::Markdown: states[i] = LinkSlotState::Markdown; break;
        }
    }

    // An armed slot is still Empty on disk, so the pending look is applied here
    // rather than being derivable from the slot's type.
    int armedSlot = -1;
    if (isPairingOrigin(link, &armedSlot)
        && armedSlot >= 0 && armedSlot < LinkObject::SLOT_COUNT
        && states[armedSlot] == LinkSlotState::Empty) {
        states[armedSlot] = LinkSlotState::PendingOrigin;
    }

    // Which slots would take a second slot with them if cleared. Read straight
    // off the slot rather than resolving the partner, so selecting an
    // annotation never loads another page just to build its bar; the clear
    // itself does the real verification.
    bool paired[LinkObject::SLOT_COUNT];
    for (int i = 0; i < LinkObject::SLOT_COUNT; ++i) {
        const LinkSlot& s = link->linkSlots[i];
        paired[i] = s.type == LinkSlot::Type::Position
                    && !s.targetObjectId.isEmpty()
                    && s.targetSlotIndex >= 0;
    }
    m_linkObjectBar->setSlotPaired(paired);

    // hasRegion drives which colour the single swatch edits and whether the
    // style dropdown shows; regionAdjustable additionally requires the object
    // to be unlocked, since Adjust moves the region's bounding box.
    const bool hasRegion = !link->region.isEmpty();
    m_linkObjectBar->setValues(states, link->iconColor, link->description,
                               hasRegion && !link->locked,
                               m_adjustSession.active
                                   && m_adjustSession.objectId == link->id,
                               hasRegion,
                               link->region.color,
                               static_cast<int>(link->region.style));
    m_linkObjectBar->show();
    updateLinkObjectBarGeometry();
    m_linkObjectBar->raise();
}

void DocumentViewport::updateLinkObjectBarGeometry()
{
    if (!m_linkObjectBar || m_linkObjectBar->isHidden())
        return;
    LinkObject* link = selectedLinkForBar();
    if (!link) {
        m_linkObjectBar->hide();
        return;
    }

    const QRectF unrotated = m_objectTool->objectBoundsInViewport(link);
    if (unrotated.isEmpty())
        return;
    placeFloatingBar(m_linkObjectBar,
                     rotatedViewportBounds(unrotated, unrotated.center(),
                                           link->rotation));
}

void DocumentViewport::closeLinkObjectBarPopups(bool acceptPreview)
{
    if (m_linkObjectBar)
        m_linkObjectBar->closePopups(acceptPreview);
}

void DocumentViewport::refreshLinkObjectBar()
{
    syncLinkObjectBar();
}

void DocumentViewport::setSelectedLinkColor(const QColor& color)
{
    LinkObject* link = selectedLinkForBar();
    if (!link || !color.isValid() || link->iconColor == color)
        return;

    link->iconColor = color;
    // Keeps the marker cache in sync so the scroll-bar tick colour survives
    // this page being evicted later.
    markLinkContainerDirtyAndRefreshOutline(link);

    emit documentModified();
    emit linkObjectAppearanceChanged(link->id, link->description, color);
    update();
}

LinkObject* DocumentViewport::selectedHighlightForAppearance() const
{
    // No `locked` check on purpose: the flag means "cannot be moved/resized/
    // deleted" (InsertedObject.h), and recolouring is none of the three. The
    // icon-tint path has never checked it either. Adjust does gate on it,
    // because re-ranging moves the object.
    LinkObject* link = selectedLinkForBar();
    if (!link || link->region.isEmpty())
        return nullptr;
    return link;
}

void DocumentViewport::finishRegionAppearanceChange(LinkObject* link,
                                                    const HighlightRegion& oldRegion,
                                                    const QColor& oldIconColor)
{
    // The badge is derived from the mark at creation, so it keeps following it:
    // a green highlight wearing the badge of the yellow it used to be reads as
    // a bug.
    link->iconColor = badgeTintForHighlight(link->region.color);

    markLinkContainerDirtyAndRefreshOutline(link);

    // Inside an Adjust session every gesture writes straight into the object
    // and one entry is pushed at the end, so an appearance change made
    // mid-session rides along rather than interleaving an entry of its own.
    const bool inSession =
        m_adjustSession.active && m_adjustSession.objectId == link->id;
    if (!inSession) {
        int pageIndex = -1;
        Document::TileCoord tileCoord{};
        resolveRegionContainer(link, &pageIndex, nullptr, &tileCoord);
        // Geometry is untouched, so the object cannot have changed tile and
        // neither maxObjectExtent nor the tile margin can need recomputing.
        pushObjectRegionChangeUndo(link, oldRegion, link->position, link->size,
                                   oldIconColor, pageIndex, tileCoord, tileCoord);
        if (!m_document->isEdgeless() && pageIndex >= 0) {
            m_objectTool->markThumbnailDirty(pageIndex);
            emit pageModified(pageIndex);
        }
    }

    emit documentModified();
    // Appearance only: the set of annotations is unchanged, so rebuilding the
    // notes sidebar would collapse its expanded subtrees for nothing.
    emit linkObjectAppearanceChanged(link->id, link->description, link->iconColor);
    update();
}

void DocumentViewport::setSelectedLinkRegionColor(const QColor& color)
{
    LinkObject* link = selectedHighlightForAppearance();
    if (!link || !color.isValid())
        return;

    QColor stored = color;
    stored.setAlpha(HighlightRegion::DEFAULT_OPACITY);
    if (link->region.color == stored)
        return;

    const HighlightRegion oldRegion = link->region;
    const QColor oldIconColor = link->iconColor;
    link->region.color = stored;
    finishRegionAppearanceChange(link, oldRegion, oldIconColor);
}

void DocumentViewport::setSelectedLinkRegionStyle(int style)
{
    if (style < static_cast<int>(HighlightRegion::Style::None)
        || style > static_cast<int>(HighlightRegion::Style::DottedUnderline)) {
        return;
    }

    LinkObject* link = selectedHighlightForAppearance();
    if (!link)
        return;

    const auto newStyle = static_cast<HighlightRegion::Style>(style);
    if (link->region.style == newStyle)
        return;

    const HighlightRegion oldRegion = link->region;
    const QColor oldIconColor = link->iconColor;
    link->region.style = newStyle;
    finishRegionAppearanceChange(link, oldRegion, oldIconColor);
}

void DocumentViewport::setSelectedLinkDescription(const QString& description)
{
    LinkObject* link = selectedLinkForBar();
    if (!link || link->description == description)
        return;

    link->description = description;
    // This is the only path a user can type a description through, so it is
    // also where the auto-derived / hand-written distinction is recorded.
    // Clearing the text back to empty gives up the claim again.
    link->descriptionUserEdited = !description.isEmpty();
    markLinkContainerDirtyAndRefreshOutline(link);

    emit documentModified();
    emit linkObjectAppearanceChanged(link->id, description, link->iconColor);
    update();
}

void DocumentViewport::beginTextBoxFormatInteraction()
{
    if (m_textBoxFormatTransaction.active)
        return;
    TextBoxObject* textBox = selectedTextBoxForFormatting();
    if (!textBox)
        return;

    TextBoxFormatTransaction transaction;
    transaction.document = m_document;
    transaction.objectId = textBox->id;
    transaction.startState = textBox->captureState();
    if (!locateTextBoxObject(textBox, transaction.pageIndex,
                             transaction.tileCoord)) {
        return;
    }
    transaction.attachedToInlineEdit =
        m_inlineEditSession.active
        && m_inlineEditSession.document == m_document
        && m_inlineEditSession.objectId == textBox->id;

    if (textBox->usesLegacyLayout())
        textBox->upgradeToCurrentLayout();
    transaction.lastAcceptedState = textBox->captureState();
    transaction.dirtyViewport = m_objectTool->objectBoundsInViewport(textBox);
    transaction.active = true;
    m_textBoxFormatTransaction = transaction;
    if (m_textBoxFormatBar)
        m_textBoxFormatBar->setValues(transaction.lastAcceptedState);
}

void DocumentViewport::preserveTextBoxTopAnchor(
    const TextBoxState& previous, TextBoxState& candidate)
{
    auto rotatedPoint = [](const TextBoxState& state,
                           const QPointF& localPoint) {
        const QPointF center(
            state.size.width() / 2.0, state.size.height() / 2.0);
        const QPointF delta = localPoint - center;
        const qreal radians = qDegreesToRadians(state.rotation);
        return state.position + center + QPointF(
            delta.x() * qCos(radians) - delta.y() * qSin(radians),
            delta.x() * qSin(radians) + delta.y() * qCos(radians));
    };
    const QPointF anchoredTopLeft =
        rotatedPoint(previous, QPointF(0.0, 0.0));
    const QPointF candidateCenter(
        candidate.size.width() / 2.0,
        candidate.size.height() / 2.0);
    const QPointF candidateDelta = -candidateCenter;
    const qreal radians = qDegreesToRadians(candidate.rotation);
    const QPointF rotatedCandidateDelta(
        candidateDelta.x() * qCos(radians)
            - candidateDelta.y() * qSin(radians),
        candidateDelta.x() * qSin(radians)
            + candidateDelta.y() * qCos(radians));
    candidate.position =
        anchoredTopLeft - candidateCenter - rotatedCandidateDelta;
}

void DocumentViewport::applyTextBoxFormatPreview(
    TextBoxFormatChange change, const QVariant& value)
{
    if (!m_textBoxFormatTransaction.active)
        beginTextBoxFormatInteraction();
    TextBoxObject* textBox = resolveTextBoxFormatTarget();
    if (!textBox)
        return;

    const TextBoxState previous =
        m_textBoxFormatTransaction.lastAcceptedState;
    const QRectF oldBounds = m_objectTool->objectBoundsInViewport(textBox);
    textBox->applyState(previous);

    switch (change) {
        case TextBoxFormatChange::FontSize:
            textBox->fontSize = qMax<qreal>(1.0, value.toReal());
            break;
        case TextBoxFormatChange::FontFamily:
            textBox->fontFamily = value.toString();
            break;
        case TextBoxFormatChange::Alignment:
            textBox->alignment =
                static_cast<TextAlignment>(value.toInt());
            break;
        case TextBoxFormatChange::FontColor:
            textBox->fontColor = value.value<QColor>();
            break;
        case TextBoxFormatChange::BackgroundColor:
            textBox->backgroundColor = value.value<QColor>();
            break;
        case TextBoxFormatChange::BackgroundOpacity: {
            QColor color = textBox->backgroundColor;
            color.setAlpha(qBound(0, value.toInt(), 255));
            textBox->backgroundColor = color;
            break;
        }
        case TextBoxFormatChange::Border:
            textBox->showBorder = value.toBool();
            break;
    }

    textBox->reflowToWidth(previous.size.width());
    TextBoxState candidate = textBox->captureState();
    preserveTextBoxTopAnchor(previous, candidate);

    if (!textBoxGeometryProposalAllowed(
            m_textBoxFormatTransaction.startState, candidate,
            m_textBoxFormatTransaction.pageIndex)) {
        textBox->applyState(previous);
        if (m_textBoxFormatBar)
            m_textBoxFormatBar->setValues(previous);
        m_objectTool->showObjectGeometryFeedback(
            tr("Text box cannot grow beyond the page"), oldBounds);
        updateInlineTextEditorGeometry();
        updateTextBoxFormatBarGeometry();
        return;
    }

    textBox->applyState(candidate);
    m_textBoxFormatTransaction.lastAcceptedState = candidate;
    if (m_textBoxFormatTransaction.attachedToInlineEdit)
        m_inlineEditSession.lastAcceptedState = candidate;
    m_textBoxFormatTransaction.dirtyViewport =
        m_textBoxFormatTransaction.dirtyViewport
            .united(oldBounds)
            .united(m_objectTool->objectBoundsInViewport(textBox));
    updateInlineTextEditorGeometry();
    updateTextBoxFormatBarGeometry();
    update(m_textBoxFormatTransaction.dirtyViewport
               .adjusted(-10.0, -10.0, 10.0, 10.0)
               .toAlignedRect());
}

void DocumentViewport::markTextBoxFormatCommitted(
    int pageIndex, Document::TileCoord tileCoord)
{
    if (!m_document)
        return;
    if (m_document->isEdgeless()) {
        m_document->markTileDirty(tileCoord);
    } else if (pageIndex >= 0) {
        m_document->markPageDirty(pageIndex);
        m_objectTool->markThumbnailDirty(pageIndex);
        emit pageModified(pageIndex);
    }
    emit documentModified();
    emit textBoxLayoutCommitted();
}

void DocumentViewport::finishTextBoxFormatInteraction(bool accept)
{
    if (!m_textBoxFormatTransaction.active)
        return;

    TextBoxObject* textBox = resolveTextBoxFormatTarget();
    const TextBoxFormatTransaction transaction =
        m_textBoxFormatTransaction;
    m_textBoxFormatTransaction.clear();
    if (!textBox) {
        syncTextBoxFormatBar();
        return;
    }

    if (!accept) {
        textBox->applyState(transaction.startState);
        if (transaction.attachedToInlineEdit)
            m_inlineEditSession.lastAcceptedState =
                transaction.startState;
    } else if (transaction.attachedToInlineEdit) {
        m_inlineEditSession.lastAcceptedState =
            textBox->captureState();
    } else if (!textBoxStatesEqual(
                   transaction.startState,
                   textBox->captureState())) {
        const Document::TileCoord oldTile = transaction.tileCoord;
        Document::TileCoord newTile = oldTile;
        if (m_document->isEdgeless()) {
            m_objectTool->relocateObjectsToCorrectTiles();
            int ignoredPage = -1;
            locateTextBoxObject(textBox, ignoredPage, newTile);
        }
        pushObjectTextEditUndo(
            textBox, transaction.startState, textBox->captureState(),
            transaction.pageIndex, oldTile, newTile);
        if (m_document->isEdgeless() && oldTile != newTile)
            m_document->markTileDirty(oldTile);
        markTextBoxFormatCommitted(
            transaction.pageIndex, newTile);
    }

    if (m_textBoxFormatBar)
        m_textBoxFormatBar->setValues(textBox->captureState());
    updateInlineTextEditorGeometry();
    updateTextBoxFormatBarGeometry();
    const QRectF dirty = transaction.dirtyViewport
        .united(m_objectTool->objectBoundsInViewport(textBox))
        .adjusted(-10.0, -10.0, 10.0, 10.0);
    update(dirty.toAlignedRect());
}

void DocumentViewport::closeTextBoxFormatPopups(bool acceptPreview)
{
    if (m_textBoxFormatBar)
        m_textBoxFormatBar->closePopups(acceptPreview);
}

bool DocumentViewport::textBoxStatesEqual(const TextBoxState& lhs,
                                          const TextBoxState& rhs)
{
    return lhs.text == rhs.text
        && lhs.fontFamily == rhs.fontFamily
        && qAbs(lhs.fontSize - rhs.fontSize) < 0.001
        && lhs.fontColor == rhs.fontColor
        && lhs.backgroundColor == rhs.backgroundColor
        && lhs.alignment == rhs.alignment
        && lhs.showBorder == rhs.showBorder
        && lhs.textLayoutVersion == rhs.textLayoutVersion
        && QLineF(lhs.position, rhs.position).length() < 0.001
        && qAbs(lhs.size.width() - rhs.size.width()) < 0.001
        && qAbs(lhs.size.height() - rhs.size.height()) < 0.001
        && qAbs(lhs.rotation - rhs.rotation) < 0.001;
}

TextBoxObject* DocumentViewport::resolveInlineTextBox() const
{
    if (!m_inlineEditSession.active || !m_document
        || m_inlineEditSession.document != m_document) {
        return nullptr;
    }

    Page* container = nullptr;
    if (m_document->isEdgeless()) {
        container = m_document->getTile(
            m_inlineEditSession.tileCoord.first,
            m_inlineEditSession.tileCoord.second);
    } else if (m_inlineEditSession.pageIndex >= 0
               && m_inlineEditSession.pageIndex
                    < m_document->pageCount()) {
        container = m_document->page(m_inlineEditSession.pageIndex);
    }
    if (!container)
        return nullptr;

    InsertedObject* object =
        container->objectById(m_inlineEditSession.objectId);
    if (!object || object->type() != QLatin1String("textbox"))
        return nullptr;
    return static_cast<TextBoxObject*>(object);
}

QRectF DocumentViewport::inlineTextEditorRect(TextBoxObject* textBox) const
{
    if (!textBox)
        return QRectF();

    const QRectF outer = m_objectTool->objectBoundsInViewport(textBox);
    if (outer.isEmpty())
        return QRectF();

    const qreal padding =
        TextBoxObject::CONTENT_PADDING * m_camera.zoom();
    QRectF content = outer.adjusted(
        padding, padding, -padding, -padding);
    if (content.width() < 4.0)
        content.setWidth(4.0);
    if (content.height() < 4.0)
        content.setHeight(4.0);

    return rotatedViewportBounds(content, outer.center(),
                                 textBox->rotation);
}

void DocumentViewport::updateInlineTextEditorGeometry()
{
    if (!m_inlineTextBoxEditor || !m_inlineEditSession.active)
        return;

    TextBoxObject* textBox = resolveInlineTextBox();
    if (!textBox) {
        m_inlineTextBoxEditor->hide();
        m_inlineEditSession.clear();
        const bool hadSelection = m_objectTool->dropSelectionSilently();
        if (hadSelection)
            emit objectSelectionChanged();
        update();
        return;
    }

    m_inlineTextBoxEditor->configure(
        textBox->captureState(), m_camera.zoom(), m_isDarkMode);
    QRect geometry = inlineTextEditorRect(textBox)
        .adjusted(-1.0, -1.0, 1.0, 1.0).toAlignedRect();
    geometry.setWidth(qMax(8, geometry.width()));
    geometry.setHeight(qMax(8, geometry.height()));
    m_inlineTextBoxEditor->setGeometry(geometry);
    m_inlineTextBoxEditor->raise();
}

void DocumentViewport::startInlineTextEdit(TextBoxObject* textBox,
                                           bool newBox)
{
    if (!textBox || !m_document
        || textBox->type() != QLatin1String("textbox")) {
        return;
    }

    if (m_inlineEditSession.active) {
        if (m_inlineEditSession.objectId == textBox->id)
            return;
        commitInlineTextEdit();
    }
    if (!m_objectTool->selectedObjects().contains(textBox)) {
        m_objectTool->deselectAllObjects();
        m_objectTool->selectObject(textBox, false);
    }

    InlineTextEditSession session;
    session.document = m_document;
    session.objectId = textBox->id;
    session.newBox = newBox;
    session.startState = textBox->captureState();

    if (m_document->isEdgeless()) {
        bool found = false;
        if (const ObjectLocator::Location located = m_objectLocator.locate(textBox->id)) {
            session.tileCoord = located.tile;
            found = true;
        }
        if (!found)
            return;
    } else {
        session.pageIndex = pageIndexForObject(textBox);
        if (session.pageIndex < 0)
            return;
    }

    if (textBox->usesLegacyLayout())
        textBox->upgradeToCurrentLayout();
    session.lastAcceptedState = textBox->captureState();
    session.active = true;
    m_inlineEditSession = session;
    syncTextBoxFormatBar();

    if (!m_inlineTextBoxEditor) {
        m_inlineTextBoxEditor = new InlineTextBoxEditor(this);
        connect(m_inlineTextBoxEditor,
                &InlineTextBoxEditor::sourceChanged,
                this, &DocumentViewport::handleInlineTextSourceChanged);
        connect(m_inlineTextBoxEditor,
                &InlineTextBoxEditor::commitRequested,
                this, &DocumentViewport::commitInlineTextEdit);
        connect(m_inlineTextBoxEditor,
                &InlineTextBoxEditor::cancelRequested,
                this, &DocumentViewport::cancelInlineTextEdit);
    }

    m_inlineTextBoxEditor->configure(
        session.lastAcceptedState, m_camera.zoom(), m_isDarkMode);
    m_inlineTextBoxEditor->setText(session.lastAcceptedState.text);
    updateInlineTextEditorGeometry();
    m_inlineTextBoxEditor->show();
    m_inlineTextBoxEditor->raise();
    m_inlineTextBoxEditor->editor()->setFocus(Qt::OtherFocusReason);
    updateTextBoxFormatBarGeometry();
    update();
}

void DocumentViewport::handleInlineTextSourceChanged(
    const QString& source)
{
    if (m_revertingInlineText || !m_inlineEditSession.active
        || !m_inlineTextBoxEditor) {
        return;
    }

    TextBoxObject* textBox = resolveInlineTextBox();
    if (!textBox) {
        m_inlineTextBoxEditor->hide();
        m_inlineEditSession.clear();
        const bool hadSelection = m_objectTool->dropSelectionSilently();
        if (hadSelection)
            emit objectSelectionChanged();
        update();
        return;
    }

    const QTextCursor cursorBeforeChange =
        m_inlineTextBoxEditor->takeCursorBeforeLastChange();
    const QRectF oldBounds = m_objectTool->objectBoundsInViewport(textBox);
    const TextBoxState previous =
        m_inlineEditSession.lastAcceptedState;

    textBox->applyState(previous);
    textBox->text = source;
    textBox->reflowToWidth(previous.size.width());
    TextBoxState candidate = textBox->captureState();

    // Preserve the local top-left point in world/container coordinates while
    // content-derived height changes around the object's rotation center.
    preserveTextBoxTopAnchor(previous, candidate);

    if (!textBoxGeometryProposalAllowed(
            previous, candidate, m_inlineEditSession.pageIndex)) {
        textBox->applyState(previous);
        m_revertingInlineText = true;
        const int documentLength = previous.text.size();
        QTextCursor restored(
            m_inlineTextBoxEditor->editor()->document());
        const int anchor =
            qBound(0, cursorBeforeChange.anchor(), documentLength);
        const int position =
            qBound(0, cursorBeforeChange.position(), documentLength);
        restored.setPosition(anchor);
        restored.setPosition(position, QTextCursor::KeepAnchor);
        m_inlineTextBoxEditor->setText(previous.text, &restored);
        m_revertingInlineText = false;
        m_objectTool->showObjectGeometryFeedback(
            tr("Text box cannot grow beyond the page"),
            oldBounds);
        updateInlineTextEditorGeometry();
        return;
    }

    textBox->applyState(candidate);
    m_inlineEditSession.lastAcceptedState = candidate;
    updateInlineTextEditorGeometry();
    updateTextBoxFormatBarGeometry();
    const QRectF dirty = oldBounds.united(
        m_objectTool->objectBoundsInViewport(textBox))
        .adjusted(-8.0, -8.0, 8.0, 8.0);
    update(dirty.toAlignedRect());
}

void DocumentViewport::markInlineTextEditCommitted()
{
    if (!m_document || !m_inlineEditSession.active)
        return;

    if (m_document->isEdgeless()) {
        m_document->markTileDirty(m_inlineEditSession.tileCoord);
    } else if (m_inlineEditSession.pageIndex >= 0) {
        m_document->markPageDirty(m_inlineEditSession.pageIndex);
        m_objectTool->markThumbnailDirty(
            m_inlineEditSession.pageIndex);
        emit pageModified(m_inlineEditSession.pageIndex);
    }
    emit documentModified();
    emit textBoxLayoutCommitted();
}

void DocumentViewport::removeUncommittedInlineTextBox()
{
    if (!m_document || !m_inlineEditSession.active)
        return;

    TextBoxObject* textBox = resolveInlineTextBox();
    const QRectF dirty = textBox
        ? m_objectTool->objectBoundsInViewport(textBox)
            .adjusted(-12.0, -12.0, 12.0, 12.0)
        : QRectF();
    const QString objectId = m_inlineEditSession.objectId;
    m_objectTool->releaseObject(textBox);

    if (m_document->isEdgeless()) {
        Page* tile = m_document->getTile(
            m_inlineEditSession.tileCoord.first,
            m_inlineEditSession.tileCoord.second);
        if (tile)
            tile->removeObject(objectId);
        m_document->removeTileIfEmpty(
            m_inlineEditSession.tileCoord.first,
            m_inlineEditSession.tileCoord.second);
    } else if (m_inlineEditSession.pageIndex >= 0) {
        Page* page = m_document->page(
            m_inlineEditSession.pageIndex);
        if (page)
            page->removeObject(objectId);
    }
    emit objectSelectionChanged();
    if (!dirty.isEmpty())
        update(dirty.toAlignedRect());
    else
        update();
}

void DocumentViewport::endInlineTextEdit(bool commit,
                                         bool targetBeingDeleted)
{
    if (!m_inlineEditSession.active)
        return;

    TextBoxObject* textBox = resolveInlineTextBox();
    if (!textBox) {
        if (m_inlineTextBoxEditor)
            m_inlineTextBoxEditor->hide();
        m_inlineEditSession.clear();
        const bool hadSelection = m_objectTool->dropSelectionSilently();
        if (hadSelection)
            emit objectSelectionChanged();
        update();
        return;
    }

    const bool removeEmptyNew =
        m_inlineEditSession.newBox
        && textBox->text.trimmed().isEmpty();
    if (targetBeingDeleted && m_inlineEditSession.newBox) {
        removeUncommittedInlineTextBox();
    } else if (targetBeingDeleted) {
        // The delete action snapshots the current accepted object state.
    } else if (!commit) {
        textBox->applyState(m_inlineEditSession.startState);
        if (m_inlineEditSession.newBox)
            removeUncommittedInlineTextBox();
    } else if (removeEmptyNew) {
        removeUncommittedInlineTextBox();
    } else {
        const Document::TileCoord oldTile =
            m_inlineEditSession.tileCoord;
        Document::TileCoord newTile = oldTile;
        if (m_document->isEdgeless()) {
            m_objectTool->relocateObjectsToCorrectTiles();
            if (const ObjectLocator::Location located =
                    m_objectLocator.locate(textBox->id)) {
                newTile = located.tile;
            }
        }

        if (m_inlineEditSession.newBox) {
            m_inlineEditSession.tileCoord = newTile;
            pushObjectInsertUndo(
                textBox, m_inlineEditSession.pageIndex,
                m_inlineEditSession.tileCoord);
            markInlineTextEditCommitted();
        } else if (!textBoxStatesEqual(
                       m_inlineEditSession.startState,
                       textBox->captureState())) {
            pushObjectTextEditUndo(
                textBox, m_inlineEditSession.startState,
                textBox->captureState(),
                m_inlineEditSession.pageIndex,
                oldTile, newTile);
            m_inlineEditSession.tileCoord = newTile;
            markInlineTextEditCommitted();
        }
    }

    if (m_inlineTextBoxEditor)
        m_inlineTextBoxEditor->hide();
    m_inlineEditSession.clear();
    update();
}

void DocumentViewport::commitInlineTextEdit()
{
    closeTextBoxFormatPopups(true);
    finishTextBoxFormatInteraction(true);
    endInlineTextEdit(true);
    syncTextBoxFormatBar();
}

void DocumentViewport::cancelInlineTextEdit()
{
    closeTextBoxFormatPopups(false);
    finishTextBoxFormatInteraction(false);
    endInlineTextEdit(false);
    syncTextBoxFormatBar();
}

bool DocumentViewport::textBoxGeometryProposalAllowed(
    const TextBoxState& oldState, const TextBoxState& proposedState,
    int pageIndex) const
{
    if (!m_document || m_document->isEdgeless() || pageIndex < 0)
        return true;

    const QSizeF pageSize = m_document->pageSizeAt(pageIndex);
    auto overflow = [&pageSize](const TextBoxState& state) {
        const QRectF rect(state.position, state.size);
        return QVector<qreal>{
            qMax<qreal>(0.0, -rect.left()),
            qMax<qreal>(0.0, -rect.top()),
            qMax<qreal>(0.0, rect.right() - pageSize.width()),
            qMax<qreal>(0.0, rect.bottom() - pageSize.height())
        };
    };

    const QVector<qreal> oldOverflow = overflow(oldState);
    const QVector<qreal> proposedOverflow = overflow(proposedState);
    for (int i = 0; i < proposedOverflow.size(); ++i) {
        if (proposedOverflow[i] > oldOverflow[i] + 0.01)
            return false;
    }
    return true;
}

QColor DocumentViewport::textBackdropForPage(const Page* page) const
{
    // PDF paper is whatever the renderer makes of it, not what the page color
    // says, so the inversion setting decides for those pages.
    if (page && page->backgroundType == Page::BackgroundType::PDF)
        return TextBoxObject::defaultBackgroundColor(
            m_isDarkMode && m_pdfDarkModeEnabled);

    QColor paper;
    if (page)
        paper = page->backgroundColor;
    else if (m_document)
        paper = m_document->defaultBackgroundColor;

    const bool darkPaper = paper.isValid() && paper.alpha() > 0
        ? paper.lightness() < 128
        : m_isDarkMode;
    return TextBoxObject::defaultBackgroundColor(darkPaper);
}

QColor DocumentViewport::paperColorForPage(const Page* page) const
{
    if (!page) return m_backgroundColor;

    if (page->backgroundType == Page::BackgroundType::PDF) {
        // MuPdfProvider clears every page to white before drawing it, so the
        // PDF's paper is white no matter what page->backgroundColor holds -
        // applyBackgroundSettings() used to stamp the notebook paper onto PDF
        // pages too, and saved bundles still carry that. Run the same transform
        // the raster gets so the fill and the page that lands on it agree.
        return (m_isDarkMode && m_pdfDarkModeEnabled)
            ? DarkModeUtils::invertColorLightness(QColor(Qt::white))
            : QColor(Qt::white);
    }

    return page->backgroundColor;
}

void DocumentViewport::createTextBoxAtRect(int pageIndex, const QRectF& rect, const QPointF& viewportPos)
{
    if (!m_document) return;
    Q_UNUSED(viewportPos);

    auto textObj = std::make_unique<TextBoxObject>();
    textObj->position = rect.topLeft();
    textObj->size = QSizeF(qMax<qreal>(1.0, rect.width()), 1.0);
    textObj->text = QString();
    textObj->fontSize = TextBoxObject::DEFAULT_BASE_FONT_SIZE;
    textObj->textLayoutVersion =
        TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
    textObj->showBorder = true;
    textObj->visible = true;
    textObj->fontColor = m_penTool->penColor();
    textObj->reflowToWidth(textObj->size.width());

    TextBoxObject* rawPtr = textObj.get();

    if (m_document->isEdgeless()) {
        auto coord = m_document->tileCoordForPoint(rect.topLeft());

        Page* targetTile = m_document->getOrCreateTile(coord.first, coord.second);
        if (!targetTile) {
            qWarning() << "createTextBoxAtRect: Failed to get/create tile";
            return;
        }

        QPointF tileOrigin(coord.first * Document::EDGELESS_TILE_SIZE,
                           coord.second * Document::EDGELESS_TILE_SIZE);
        textObj->position = rect.topLeft() - tileOrigin;
        textObj->backgroundColor = textBackdropForPage(targetTile);

        int activeLayer = m_edgelessActiveLayerIndex;
        int defaultAffinity = activeLayer - 1;
        textObj->setLayerAffinity(defaultAffinity);
        textObj->zOrder = m_objectTool->getNextZOrderForAffinity(targetTile, defaultAffinity);

        targetTile->addObject(std::move(textObj));
    } else {
        Page* page = m_document->page(pageIndex);
        if (!page) {
            qWarning() << "createTextBoxAtRect: No page at index" << pageIndex;
            return;
        }
        textObj->backgroundColor = textBackdropForPage(page);

        int activeLayer = page->activeLayerIndex;
        int defaultAffinity = activeLayer - 1;
        textObj->setLayerAffinity(defaultAffinity);
        textObj->zOrder = m_objectTool->getNextZOrderForAffinity(page, defaultAffinity);

        const qreal pageWidth = qMax<qreal>(1.0, page->size.width());
        if (textObj->size.width() > pageWidth)
            textObj->reflowToWidth(pageWidth);
        textObj->position = m_objectTool->clampObjectPositionToPage(
            pageIndex, textObj->position, textObj->size);

        page->addObject(std::move(textObj));
    }

    m_objectTool->deselectAllObjects();
    m_objectTool->selectObject(rawPtr, false);

    update();
    startInlineTextEdit(rawPtr, true);
}

// ===== Link Slot Activation (Phase C.4.3) =====

void DocumentViewport::activateLinkSlot(int slotIndex)
{
    if (slotIndex < 0 || slotIndex >= LinkObject::SLOT_COUNT) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "activateLinkSlot: Invalid slot index" << slotIndex;
        #endif
        return;
    }
    
    // Must have exactly one LinkObject selected
    if (m_objectTool->selectedObjects().size() != 1) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "activateLinkSlot: Need exactly one object selected";
        #endif
        return;
    }
    
    LinkObject* link = dynamic_cast<LinkObject*>(m_objectTool->selectedObjects()[0]);
    if (!link) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "activateLinkSlot: Selected object is not a LinkObject";
        #endif
        return;
    }
    
    const LinkSlot& slot = link->linkSlots[slotIndex];
    
    if (slot.isEmpty()) {
        // Empty slot - show menu to add link (Phase C.5.3)
        addLinkToSlot(slotIndex);
        return;
    }
    
    // Activate the slot based on type
    switch (slot.type) {
        case LinkSlot::Type::Position:
            followPositionLink(link, slotIndex);
            break;
            
        case LinkSlot::Type::Url:
#ifdef SPEEDYNOTE_DEBUG
            qDebug() << "activateLinkSlot: Opening URL" << slot.url;
#endif
            QDesktopServices::openUrl(QUrl(slot.url));
            break;
            
        case LinkSlot::Type::Markdown:
        {
            // Phase M.2: Open markdown note in sidebar
            QString noteId = slot.markdownNoteId;
            QString notePath = m_document->notesPath() + "/" + noteId + ".md";
            
            if (!QFile::exists(notePath)) {
                qWarning() << "activateLinkSlot: Markdown note file not found, clearing broken reference:" << notePath;
                link->linkSlots[slotIndex].clear();

                // Mark page/tile dirty and refresh the outline cache so the
                // right sidebar drops the now-broken slot reference.
                markLinkContainerDirtyAndRefreshOutline(link);

                emit documentModified();
                emit linkObjectListMayHaveChanged();   // M.7.3: refresh the right sidebar
                emit linkSlotsChanged();
                update();
                // TODO: Notify user that note was missing
                return;
            }
            
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "activateLinkSlot: Opening markdown note" << noteId;
            #endif
            emit requestOpenMarkdownNote(noteId, link->id);
            break;
        }
            
        default:
            break;
    }
}

void DocumentViewport::addLinkToSlot(int slotIndex)
{
    // Phase C.5.3 (TEMPORARY): Simple menu UI for adding links to slots
    // This will be replaced with a proper subtoolbar in the future
    
    if (m_objectTool->selectedObjects().size() != 1) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "addLinkToSlot: Need exactly one object selected";
        #endif
        return;
    }
    
    LinkObject* link = dynamic_cast<LinkObject*>(m_objectTool->selectedObjects()[0]);
    if (!link) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "addLinkToSlot: Selected object is not a LinkObject";
        #endif
        return;
    }
    
    if (slotIndex < 0 || slotIndex >= LinkObject::SLOT_COUNT) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "addLinkToSlot: Invalid slot index" << slotIndex;
        #endif
        return;
    }
    
    // Simple context menu (TEMPORARY UI)
    QMenu menu(this);
    ThemeColors::styleMenu(&menu, m_isDarkMode);

    // The position entry depends on whether a link is already half-made, and on
    // whether this is the annotation it was started from. Only one of start /
    // finish is ever offered, so there is no way to link an object to itself.
    const bool pairing = m_positionPairing.active;
    const bool isOrigin = isPairingOrigin(link);

    QAction* startAction = nullptr;
    QAction* finishAction = nullptr;
    QAction* cancelPairAction = nullptr;

    if (!pairing) {
        startAction = menu.addAction(tr("Start position link"));
    } else {
        if (!isOrigin) {
            const QString from = m_positionPairing.originDescription.trimmed();
            finishAction = menu.addAction(
                from.isEmpty()
                    ? tr("Finish position link here")
                    : tr("Finish position link from \"%1\"")
                          .arg(from.left(40)));
        }
        cancelPairAction = menu.addAction(tr("Cancel position link"));
    }

    QAction* urlAction = menu.addAction(tr("Add URL Link"));
    QAction* mdAction = menu.addAction(tr("Add Markdown Note"));
    
    QAction* selected = execMenuAt(menu, QCursor::pos());
    
    if (selected && selected == startAction) {
        beginPositionLinkPairing(link, slotIndex);
    } else if (selected && selected == finishAction) {
        completePositionLinkPairing(link, slotIndex);
    } else if (selected && selected == cancelPairAction) {
        cancelPositionLinkPairing();
    } else if (selected == urlAction) {
        QString url = QInputDialog::getText(this, tr("Add URL"), tr("Enter URL:"));
        if (!url.isEmpty()) {
            link->linkSlots[slotIndex].type = LinkSlot::Type::Url;
            link->linkSlots[slotIndex].url = url;
            
            // Marks the container dirty and refreshes the outline cache, so
            // filling the first slot on a highlight makes its scroll-bar
            // marker appear rather than waiting for a reload.
            markLinkContainerDirtyAndRefreshOutline(link);
            
            emit documentModified();
            emit linkSlotsChanged();
            update();
            
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "addLinkToSlot: Added URL link to slot" << slotIndex << ":" << url;
            #endif
        }
    } else if (selected == mdAction) {
        // Phase M.2: Create markdown note for this slot
        createMarkdownNoteForSlot(slotIndex);
    }
}

// ============================================================================
// Position link navigation
// ============================================================================

void DocumentViewport::followPositionLink(LinkObject* source, int slotIndex)
{
    if (!source || !m_document) return;
    if (slotIndex < 0 || slotIndex >= LinkObject::SLOT_COUNT) return;

    // Copied out before navigating: bringing the destination into view can
    // evict the source's page, which would leave `source` dangling. The
    // container is recorded for the same reason, so the repair below can find
    // its way back without assuming the source is still on the current page.
    const LinkSlot slot = source->linkSlots[slotIndex];
    const QString sourceId = source->id;
    int sourcePageIndex = -1;
    Document::TileCoord sourceTile{};
    locateObjectContainer(sourceId, sourcePageIndex, sourceTile);

    if (slot.isEdgelessTarget) {
        // Save current position before jumping (Phase 4)
        pushPositionHistory();
        navigateToEdgelessPosition(slot.edgelessTileX, slot.edgelessTileY,
                                   slot.targetPosition);
    } else {
        navigateToPosition(slot.targetPageUuid, slot.targetPosition);
    }

    // A bare coordinate, which is every link written before pairing existed and
    // every back-link made by copying an annotation. Nothing to correct against.
    if (slot.targetObjectId.isEmpty()) return;

    Page* targetContainer = nullptr;
    Document::TileCoord targetTile{};
    int targetPageIndex = -1;
    if (slot.isEdgelessTarget) {
        targetTile = {slot.edgelessTileX, slot.edgelessTileY};
        targetContainer = m_document->getTile(targetTile.first, targetTile.second);
        targetPageIndex = 0;
    } else {
        targetPageIndex = m_document->pageIndexByUuid(slot.targetPageUuid);
        if (targetPageIndex >= 0) targetContainer = m_document->page(targetPageIndex);
    }
    if (!targetContainer) return;

    auto* target =
        dynamic_cast<LinkObject*>(targetContainer->objectById(slot.targetObjectId));
    if (!target) return;  // Deleted, or moved off this container.

    // Where the target is now, in the space the slot stores.
    QPointF centre = target->position + QPointF(target->size.width() / 2.0,
                                                target->size.height() / 2.0);
    if (slot.isEdgelessTarget) {
        centre += QPointF(targetTile.first * Document::EDGELESS_TILE_SIZE,
                          targetTile.second * Document::EDGELESS_TILE_SIZE);
    }

    if (QLineF(centre, slot.targetPosition).length() > POSITION_LINK_DRIFT_SLOP) {
        // Re-aim, then repair the slot so the drift is not re-measured on every
        // future jump. Writing during activation follows the markdown branch
        // above, which likewise clears a broken reference as it is followed.
        if (slot.isEdgelessTarget) {
            navigateToEdgelessPosition(targetTile.first, targetTile.second, centre);
        } else {
            navigateToPosition(slot.targetPageUuid, centre);
        }

        Page* sourceContainer =
            m_document->isEdgeless()
                ? m_document->getTile(sourceTile.first, sourceTile.second)
                : (sourcePageIndex >= 0 ? m_document->page(sourcePageIndex) : nullptr);
        auto* freshSource = sourceContainer
            ? dynamic_cast<LinkObject*>(sourceContainer->objectById(sourceId))
            : nullptr;
        if (freshSource) {
            freshSource->linkSlots[slotIndex].targetPosition = centre;
            markLinkContainerDirty(sourcePageIndex, sourceTile);
            emit documentModified();
        }
    }

    // Selecting the destination surfaces its bar with the return slot on it, so
    // the pairing is visible and the way back is one click.
    m_objectTool->selectObject(target, false);
}

// ============================================================================
// Position link pairing
// ============================================================================

bool DocumentViewport::isPairingOrigin(const LinkObject* link, int* slotIndex) const
{
    if (!m_positionPairing.active || !link) return false;
    if (link->id != m_positionPairing.originObjectId) return false;
    if (slotIndex) *slotIndex = m_positionPairing.originSlotIndex;
    return true;
}

void DocumentViewport::beginPositionLinkPairing(LinkObject* origin, int slotIndex)
{
    if (!origin || !m_document) return;
    if (slotIndex < 0 || slotIndex >= LinkObject::SLOT_COUNT) return;
    if (!origin->linkSlots[slotIndex].isEmpty()) return;

    int pageIndex = -1;
    Document::TileCoord tileCoord{};
    Page* container = locateObjectContainer(origin->id, pageIndex, tileCoord);
    if (!container) {
        // With nowhere recorded to come back to, arming would strand the link.
        emit userWarning(tr("Cannot start a position link from this annotation."));
        return;
    }

    m_positionPairing.clear();
    m_positionPairing.originObjectId = origin->id;
    m_positionPairing.originSlotIndex = slotIndex;
    m_positionPairing.originIsEdgeless = m_document->isEdgeless();
    if (!m_positionPairing.originIsEdgeless) {
        m_positionPairing.originPageUuid = container->uuid;
    }
    m_positionPairing.originTileCoord = tileCoord;
    m_positionPairing.originDescription = origin->description;
    m_positionPairing.active = true;

    // Repaints the armed slot in its accent colour, which is the only standing
    // sign that a link is half-made.
    syncLinkObjectBar();
    update();
}

void DocumentViewport::cancelPositionLinkPairing()
{
    if (!m_positionPairing.active) return;

    m_positionPairing.clear();
    syncLinkObjectBar();
    update();
}

LinkObject* DocumentViewport::resolvePairingOrigin(int* pageIndex,
                                                  Document::TileCoord* tileCoord)
{
    if (!m_positionPairing.active || !m_document) return nullptr;

    Page* container = nullptr;
    if (m_positionPairing.originIsEdgeless) {
        container = m_document->getTile(m_positionPairing.originTileCoord.first,
                                       m_positionPairing.originTileCoord.second);
        if (pageIndex) *pageIndex = 0;
        if (tileCoord) *tileCoord = m_positionPairing.originTileCoord;
    } else {
        const int idx =
            m_document->pageIndexByUuid(m_positionPairing.originPageUuid);
        if (idx < 0) return nullptr;
        // Lazily reloads the page: the user had to navigate away to find the
        // other end, which normally evicted it.
        container = m_document->page(idx);
        if (pageIndex) *pageIndex = idx;
        if (tileCoord) *tileCoord = {0, 0};
    }
    if (!container) return nullptr;

    return dynamic_cast<LinkObject*>(
        container->objectById(m_positionPairing.originObjectId));
}

void DocumentViewport::setPositionTarget(LinkSlot& slot, const LinkObject* target,
                                         int targetSlotIndex,
                                         const QString& pageUuid,
                                         Document::TileCoord tileCoord) const
{
    if (!target) return;

    slot.type = LinkSlot::Type::Position;
    slot.targetObjectId = target->id;
    slot.targetSlotIndex = targetSlotIndex;

    const QPointF centre =
        target->position + QPointF(target->size.width() / 2.0,
                                   target->size.height() / 2.0);

    if (m_document && m_document->isEdgeless()) {
        slot.isEdgelessTarget = true;
        slot.edgelessTileX = tileCoord.first;
        slot.edgelessTileY = tileCoord.second;
        // Object positions are tile-local but edgeless navigation takes
        // document space, so the tile origin has to be folded in.
        slot.targetPosition =
            centre + QPointF(tileCoord.first * Document::EDGELESS_TILE_SIZE,
                             tileCoord.second * Document::EDGELESS_TILE_SIZE);
    } else {
        slot.isEdgelessTarget = false;
        slot.targetPageUuid = pageUuid;
        slot.targetPosition = centre;
    }
}

LinkObject* DocumentViewport::resolvePositionLinkPartner(
    const LinkObject* source, int slotIndex, int* partnerSlotIndex,
    int* partnerPageIndex, Document::TileCoord* partnerTile)
{
    if (!source || !m_document) return nullptr;
    if (slotIndex < 0 || slotIndex >= LinkObject::SLOT_COUNT) return nullptr;

    const LinkSlot& slot = source->linkSlots[slotIndex];
    if (slot.type != LinkSlot::Type::Position) return nullptr;
    if (slot.targetObjectId.isEmpty()) return nullptr;
    if (slot.targetSlotIndex < 0 || slot.targetSlotIndex >= LinkObject::SLOT_COUNT)
        return nullptr;

    // The slot records where its target lives, so the partner is reachable even
    // when its page is not currently loaded.
    Page* container = nullptr;
    int pageIndex = -1;
    Document::TileCoord tileCoord{};
    if (slot.isEdgelessTarget) {
        tileCoord = {slot.edgelessTileX, slot.edgelessTileY};
        container = m_document->getTile(tileCoord.first, tileCoord.second);
        pageIndex = 0;
    } else {
        pageIndex = m_document->pageIndexByUuid(slot.targetPageUuid);
        if (pageIndex >= 0) container = m_document->page(pageIndex);
    }
    if (!container) return nullptr;

    auto* partner =
        dynamic_cast<LinkObject*>(container->objectById(slot.targetObjectId));
    if (!partner) return nullptr;

    // The agreement has to hold in the other direction too. Without this a slot
    // the user re-pointed by hand, or a stale half left by an earlier teardown,
    // would be cleared as though it were still part of this pair.
    const LinkSlot& back = partner->linkSlots[slot.targetSlotIndex];
    if (back.type != LinkSlot::Type::Position
        || back.targetObjectId != source->id
        || back.targetSlotIndex != slotIndex) {
        return nullptr;
    }

    if (partnerSlotIndex) *partnerSlotIndex = slot.targetSlotIndex;
    if (partnerPageIndex) *partnerPageIndex = pageIndex;
    if (partnerTile) *partnerTile = tileCoord;
    return partner;
}

void DocumentViewport::completePositionLinkPairing(LinkObject* target,
                                                   int targetSlotIndex)
{
    if (!m_positionPairing.active || !target || !m_document) return;
    if (targetSlotIndex < 0 || targetSlotIndex >= LinkObject::SLOT_COUNT) return;

    // A link from an object to itself would navigate nowhere. The menu never
    // offers it; this guards the programmatic path.
    if (target->id == m_positionPairing.originObjectId) return;

    int originPageIndex = -1;
    Document::TileCoord originTile{};
    LinkObject* origin = resolvePairingOrigin(&originPageIndex, &originTile);
    if (!origin) {
        emit userWarning(tr("The other end of this link no longer exists."));
        cancelPositionLinkPairing();
        return;
    }

    const int originSlotIndex = m_positionPairing.originSlotIndex;
    if (originSlotIndex < 0 || originSlotIndex >= LinkObject::SLOT_COUNT
        || !origin->linkSlots[originSlotIndex].isEmpty()
        || !target->linkSlots[targetSlotIndex].isEmpty()) {
        emit userWarning(tr("That link slot is no longer free."));
        cancelPositionLinkPairing();
        return;
    }

    int targetPageIndex = -1;
    Document::TileCoord targetTile{};
    Page* targetContainer =
        locateObjectContainer(target->id, targetPageIndex, targetTile);
    if (!targetContainer) {
        emit userWarning(tr("Cannot finish the position link here."));
        return;
    }

    // Each end names the other by object and by slot, so either one navigates
    // to its partner and either one can release the pair.
    setPositionTarget(origin->linkSlots[originSlotIndex], target, targetSlotIndex,
                      targetContainer->uuid, targetTile);
    setPositionTarget(target->linkSlots[targetSlotIndex], origin, originSlotIndex,
                      m_positionPairing.originPageUuid,
                      m_positionPairing.originTileCoord);

    // Two objects that can sit on two different pages, so both containers have
    // to be marked; the pointer-based helper would resolve both to the current
    // page and quietly lose the origin's edit.
    markLinkContainerDirty(originPageIndex, originTile);
    markLinkContainerDirty(targetPageIndex, targetTile);

    m_positionPairing.clear();

    emit documentModified();
    emit linkObjectListMayHaveChanged();
    emit linkSlotsChanged();
    update();
}

void DocumentViewport::clearLinkSlot(int slotIndex)
{
    // Phase D: Clear a LinkObject slot content (called from LinkObjectBar)
    
    if (m_objectTool->selectedObjects().size() != 1) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "clearLinkSlot: Need exactly one object selected";
        #endif
        return;
    }
    
    LinkObject* link = dynamic_cast<LinkObject*>(m_objectTool->selectedObjects()[0]);
    if (!link) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "clearLinkSlot: Selected object is not a LinkObject";
        #endif
        return;
    }
    
    if (slotIndex < 0 || slotIndex >= LinkObject::SLOT_COUNT) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "clearLinkSlot: Invalid slot index" << slotIndex;
        #endif
        return;
    }
    
    // Check if slot is already empty
    if (link->linkSlots[slotIndex].isEmpty()) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "clearLinkSlot: Slot" << slotIndex << "is already empty";
        #endif
        return;
    }
    
    LinkSlot& slot = link->linkSlots[slotIndex];
    LinkSlot::Type oldType = slot.type;

    // A pairing spends a slot at each end, so releasing one end releases the
    // other: leaving the far half behind would strand a slot on a page the user
    // is not looking at and may not remember. Resolved before the local clear,
    // since it reads this slot's target fields. Loading the partner's page
    // cannot evict this one -- Document::page() only ever loads on demand.
    int partnerSlotIndex = -1;
    int partnerPageIndex = -1;
    Document::TileCoord partnerTile{};
    LinkObject* partner = resolvePositionLinkPartner(
        link, slotIndex, &partnerSlotIndex, &partnerPageIndex, &partnerTile);

    // Phase M.2: If markdown slot, delete the note file
    if (slot.type == LinkSlot::Type::Markdown) {
        QString noteId = slot.markdownNoteId;
        if (!noteId.isEmpty()) {
            m_document->deleteNoteFile(noteId);
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "clearLinkSlot: Deleted markdown note file" << noteId;
            #endif
        }
    }
    
    // Clear the slot using LinkSlot::clear() which resets to default state
    slot.clear();

    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "clearLinkSlot: Cleared slot" << slotIndex
             << "(was type" << static_cast<int>(oldType) << ")";
    #endif
    // Mark page/tile dirty and refresh the outline cache so the right
    // sidebar drops the cleared slot instead of rendering it as
    // "(missing note)" on its next lazy populate.
    markLinkContainerDirtyAndRefreshOutline(link);

    if (partner) {
        partner->linkSlots[partnerSlotIndex].clear();
        // The partner's own container, not the pointer-based helper: the two
        // ends can sit on different pages, and that helper would resolve this
        // one to the current page and lose the edit.
        markLinkContainerDirty(partnerPageIndex, partnerTile);

        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "clearLinkSlot: Also released partner slot"
                 << partnerSlotIndex << "on" << partner->id;
        #endif
    }

    emit documentModified();
    emit linkObjectListMayHaveChanged();   // M.7.3: refresh the right sidebar
    emit linkSlotsChanged();
    update();
}

void DocumentViewport::createMarkdownNoteForSlot(int slotIndex)
{
    // Phase M.2: Create a new markdown note for an empty LinkSlot
    
    // Validate selection - need exactly one LinkObject selected
    if (m_objectTool->selectedObjects().size() != 1) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "createMarkdownNoteForSlot: Need exactly one object selected";
        #endif
        return;
    }
    
    LinkObject* link = dynamic_cast<LinkObject*>(m_objectTool->selectedObjects()[0]);
    if (!link) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "createMarkdownNoteForSlot: Selected object is not a LinkObject";
        #endif
        return;
    }
    
    // Validate slot index
    if (slotIndex < 0 || slotIndex >= LinkObject::SLOT_COUNT) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "createMarkdownNoteForSlot: Invalid slot index" << slotIndex;
        #endif
        return;
    }
    
    // Check slot is empty
    if (!link->linkSlots[slotIndex].isEmpty()) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "createMarkdownNoteForSlot: Slot" << slotIndex << "is not empty";
        #endif
        return;
    }
    
    // Check document is saved (needed for file path)
    QString notesDir = m_document->notesPath();
    if (notesDir.isEmpty()) {
        qWarning() << "createMarkdownNoteForSlot: Cannot create note - document not saved";
        emit userWarning(tr("Cannot create note: please save the document first."));
        return;
    }
    
    // Generate note ID
    QString noteId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    
    // Create note with default title from LinkObject description
    MarkdownNote note;
    note.id = noteId;
    note.title = link->description.isEmpty() 
        ? tr("Untitled Note") 
        : link->description.left(50);
    note.content = "";
    
    // Save note file
    QString filePath = notesDir + "/" + noteId + ".md";
    if (!note.saveToFile(filePath)) {
        qWarning() << "createMarkdownNoteForSlot: Failed to create note file:" << filePath;
        emit userWarning(tr("Failed to create note file. Check disk space and permissions."));
        return;
    }
    
    // Update slot
    link->linkSlots[slotIndex].type = LinkSlot::Type::Markdown;
    link->linkSlots[slotIndex].markdownNoteId = noteId;
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "createMarkdownNoteForSlot: Created note" << noteId 
             << "for slot" << slotIndex << "title:" << note.title;
    #endif
    // Phase M.9: this link just gained a markdown slot, so its container's
    // outline contribution changed — mark the container dirty and refresh
    // the outline cache entry for that container before refreshNotesOutline
    // runs.
    markLinkContainerDirtyAndRefreshOutline(link);

    emit documentModified();
    // Emitted before requestOpenMarkdownNote so the slot buttons are already
    // correct if the sidebar handler spins a nested event loop.
    emit linkSlotsChanged();
    emit requestOpenMarkdownNote(noteId, link->id);
    
    update();
}

bool DocumentViewport::handleEscapeKey()
{
    // Handle Escape key for cancelling selections/states.
    // Returns true if something was cancelled, false if nothing to cancel.
    // Called by MainWindow to determine whether to toggle to launcher.
    if (m_inlineEditSession.active) {
        cancelInlineTextEdit();
        return true;
    }

    // Adjust ranks with the inline editor rather than with the plain text
    // selection below: it is a modal session over a real object, and Esc is the
    // only way to abandon a botched re-range without leaving an undo entry.
    if (m_adjustSession.active) {
        cancelHighlightAdjust();
        return true;
    }
    
    // Priorities 1-2: the tool abandons a gesture in progress
    if (controllerFor(m_currentTool)->escapeGesture()) {
        return true;
    }
    
    // Priority 3: Abandon a half-made position link. Ranked above deselection
    // because it is the more specific state and is not tied to a tool, and
    // because deselecting is still one more Esc away.
    if (m_positionPairing.active) {
        cancelPositionLinkPairing();
        return true;
    }

    // Priorities 4-5: the tool drops its selection
    if (controllerFor(m_currentTool)->escapeSelection()) {
        return true;
    }
    
    // Nothing to cancel
    return false;
}

bool DocumentViewport::legacyEscapeSelection()
{
    // Priority 4 (objects) is ObjectSelectController::escapeSelection().
    // Priority 5: Cancel text selection (Highlighter tool only)
    // Note: Text selection is cleared when switching away from Highlighter tool.
    if (m_currentTool == ToolType::Highlighter) {
        if (m_textSelection.isValid() || m_textSelection.isSelecting) {
            bool hadValidSelection = m_textSelection.isValid();
            m_textSelection.clear();
            if (hadValidSelection) {
                emit textSelectionChanged(false);
            }
            update();
            return true;
        }
    }
    
    return false;
}

// ===== Context-Dependent Shortcut Handlers =====
// Called by MainWindow's QShortcut system

void DocumentViewport::handleCopyAction()
{
    controllerFor(m_currentTool)->copy();
}

void DocumentViewport::legacyCopy()
{
    // Copy behavior depends on current tool and selection state
    switch (m_currentTool) {
        case ToolType::Highlighter:
            // Tap-to-select clears the text selection, so these two are
            // normally exclusive; the annotation wins if an Adjust session has
            // both live at once.
            if (selectedLinkForBar()) {
                copyAnnotationText();
            } else if (m_textSelection.isValid()) {
                copySelectedTextToClipboard();
            }
            break;
            
        default:
            // No copy action for other tools
            break;
    }
}

void DocumentViewport::handleCutAction()
{
    controllerFor(m_currentTool)->cut();
}

void DocumentViewport::handlePasteAction()
{
    controllerFor(m_currentTool)->paste();
}

void DocumentViewport::handleDeleteAction()
{
    controllerFor(m_currentTool)->deleteSelection();
}

void DocumentViewport::legacyDelete()
{
    // Delete behavior depends on current tool and selection state
    switch (m_currentTool) {
        case ToolType::Highlighter:
            // An annotation selected by tapping its highlight is deletable here,
            // the same as it would be under ObjectSelect. With no annotation
            // selected there is nothing to delete: PDF text is not ours to
            // remove, and Escape is what drops a text selection.
            if (hasSelectedObjects()) {
                m_objectTool->deleteSelectedObjects();
            }
            break;
            
        default:
            break;
    }
}

// ----- Object selection API (ObjectSelectController, R1 Task 6.1) -----

const QList<InsertedObject*>& DocumentViewport::selectedObjects() const { return m_objectTool->selectedObjects(); }
bool DocumentViewport::hasSelectedObjects() const { return m_objectTool->hasSelectedObjects(); }
bool DocumentViewport::hasObjectsInClipboard() const { return ObjectSelectController::clipboardHasObjects(); }
DocumentViewport::ObjectInsertMode DocumentViewport::objectInsertMode() const { return m_objectTool->insertMode(); }
DocumentViewport::ObjectActionMode DocumentViewport::objectActionMode() const { return m_objectTool->actionMode(); }
void DocumentViewport::setObjectInsertMode(ObjectInsertMode mode) { m_objectTool->setObjectInsertMode(mode); }
void DocumentViewport::setObjectActionMode(ObjectActionMode mode) { m_objectTool->setObjectActionMode(mode); }
void DocumentViewport::selectObject(InsertedObject* obj, bool addToSelection) { m_objectTool->selectObject(obj, addToSelection); }
void DocumentViewport::cancelObjectSelectAction() { m_objectTool->cancelObjectSelectAction(); }
void DocumentViewport::pasteForObjectSelect() { m_objectTool->pasteForObjectSelect(); }
void DocumentViewport::bringSelectedToFront() { m_objectTool->bringSelectedToFront(); }
void DocumentViewport::sendSelectedToBack() { m_objectTool->sendSelectedToBack(); }
void DocumentViewport::bringSelectedForward() { m_objectTool->bringSelectedForward(); }
void DocumentViewport::sendSelectedBackward() { m_objectTool->sendSelectedBackward(); }
void DocumentViewport::increaseSelectedAffinity() { m_objectTool->increaseSelectedAffinity(); }
void DocumentViewport::decreaseSelectedAffinity() { m_objectTool->decreaseSelectedAffinity(); }
void DocumentViewport::toggleImageAspectRatioLock() { m_objectTool->toggleImageAspectRatioLock(); }
void DocumentViewport::sendSelectedToBackground() { m_objectTool->sendSelectedToBackground(); }
bool DocumentViewport::convertOcrTextToTextBox(OcrTextObject* ocr, bool startEditing)
{
    return m_objectTool->convertOcrTextToTextBox(ocr, startEditing);
}

// =========================================================================
// Public Clipboard Operations (Action Bar support)
// =========================================================================

bool DocumentViewport::hasLassoSelection() const
{
    return m_lassoTool->hasSelection();
}

bool DocumentViewport::hasStrokesInClipboard() const
{
    return LassoController::clipboardHasContent();
}

void DocumentViewport::copyLassoSelection()
{
    m_lassoTool->copy();
}

void DocumentViewport::cutLassoSelection()
{
    m_lassoTool->cut();
}

void DocumentViewport::pasteLassoSelection()
{
    m_lassoTool->paste();
}

void DocumentViewport::deleteLassoSelection()
{
    m_lassoTool->deleteSelection();
}

void DocumentViewport::recolorLassoSelection(const QColor& newColor)
{
    m_lassoTool->recolorSelection(newColor);
}

void DocumentViewport::copyAnnotationText()
{
    LinkObject* link = selectedLinkForBar();
    if (!link || link->description.isEmpty()) {
        // An icon-only annotation with no note typed has nothing to copy.
        return;
    }
    QGuiApplication::clipboard()->setText(link->description);
}

// ===== Highlighter Tool Methods (Phase A) =====

// Note: PDF_TO_PAGE_SCALE and PAGE_TO_PDF_SCALE defined in Constants section at top of file

void DocumentViewport::loadTextBoxesForPage(int pageIndex)
{
    // Already cached?
    if (pageIndex == m_textBoxCachePageIndex && !m_textBoxCache.isEmpty()) {
        return;
    }
    
    m_textBoxCache.clear();
    m_textBoxCachePageIndex = -1;
    
    if (!m_document || pageIndex < 0 || pageIndex >= m_document->pageCount()) {
        return;
    }
    
    // Check if page has PDF background
    Page* page = m_document->page(pageIndex);
    if (!page || page->backgroundType != Page::BackgroundType::PDF) {
        return;
    }
    
    // Resolve the page's own PDF source (empty id = primary), so text selection
    // works for imported/non-primary PDF-backed pages, not just the primary PDF.
    // Mirrors PdfSearchEngine::searchPage and the page-rendering path.
    QString srcId;
    int pdfPageIdx = -1;
    if (!m_document->pdfBindingForNotebookPage(pageIndex, srcId, pdfPageIdx)) {
        return;
    }
    // Resolve first: it may drop a provider whose PDF changed on disk.
    const int providerPage = m_document->resolveSourcePageIndex(srcId, pdfPageIdx);
    const PdfProvider* pdf = m_document->providerForSource(srcId);
    if (!pdf || !pdf->supportsTextExtraction() || providerPage < 0) {
        return;
    }

    m_textBoxCache = pdf->textBoxes(providerPage);
    m_textBoxCachePageIndex = pageIndex;
}

void DocumentViewport::clearTextBoxCache()
{
    m_textBoxCache.clear();
    m_textBoxCachePageIndex = -1;
    m_lastHitBoxIndex = -1;  // Reset locality hint
}

// ============================================================================
// PDF Link Support (Phase D.1)
// ============================================================================

void DocumentViewport::loadLinksForPage(int pageIndex)
{
    // Already cached? (check both index and non-empty, consistent with loadTextBoxesForPage)
    // Note: empty cache with valid index means the page has no links, which is valid
    if (pageIndex == m_linkCachePageIndex && pageIndex >= 0) {
        return;
    }
    
    m_linkCache.clear();
    m_linkCachePageIndex = -1;
    
    if (!m_document || pageIndex < 0 || pageIndex >= m_document->pageCount()) {
        return;
    }
    
    Page* page = m_document->page(pageIndex);
    if (!page || page->backgroundType != Page::BackgroundType::PDF) {
        return;
    }
    
    // Resolve the page's own PDF source (empty id = primary) so links resolve for
    // imported/non-primary PDF-backed pages too. providerPage is in provider-document
    // space (original page for external files, mini-PDF index for bundled sources).
    QString srcId;
    int pdfPageIdx = -1;
    if (!m_document->pdfBindingForNotebookPage(pageIndex, srcId, pdfPageIdx)) {
        return;
    }
    // Resolve first: it may drop a provider whose PDF changed on disk.
    const int providerPage = m_document->resolveSourcePageIndex(srcId, pdfPageIdx);
    const PdfProvider* pdf = m_document->providerForSource(srcId);
    if (!pdf || !pdf->supportsLinks() || providerPage < 0) {
        return;
    }

    m_linkCache = pdf->links(providerPage);
    m_linkCachePageIndex = pageIndex;
}

void DocumentViewport::clearLinkCache()
{
    m_linkCache.clear();
    m_linkCachePageIndex = -1;
}

const PdfLink* DocumentViewport::findLinkAtPoint(const QPointF& pagePos, int pageIndex)
{
    loadLinksForPage(pageIndex);
    
    if (m_linkCache.isEmpty()) return nullptr;
    
    // Page was already validated in loadLinksForPage, use cached page size
    // Link cache is only populated if page exists and is PDF, so this is safe
    Page* page = m_document->page(pageIndex);
    if (!page) return nullptr;  // Defensive check (shouldn't happen if cache is populated)
    
    // Link areas are normalized (0-1), convert pagePos to normalized coords
    const QSizeF& pageSize = page->size;
    const qreal normX = pagePos.x() / pageSize.width();
    const qreal normY = pagePos.y() / pageSize.height();
    
    for (const PdfLink& link : m_linkCache) {
        if (link.area.contains(QPointF(normX, normY))) {
            return &link;
        }
    }
    return nullptr;
}

void DocumentViewport::activatePdfLink(const PdfLink& link, int fromPageIndex)
{
    switch (link.type) {
        case PdfLinkType::Goto:
            {
                // Resolve the destination within the SAME source as the clicked page.
                // link.targetPage is in provider-document space; convert it back to an
                // original page number, then find the notebook page showing that
                // (source, original page). Unresolved -> no-op (e.g. the destination
                // page was not imported into this document).
                QString srcId;
                int fromPdfPage = -1;
                int notebookPageIndex = -1;
                if (m_document->pdfBindingForNotebookPage(fromPageIndex, srcId, fromPdfPage)) {
                    const int origTarget = m_document->originalPageForProviderIndex(srcId, link.targetPage);
                    if (origTarget >= 0) {
                        notebookPageIndex = m_document->notebookPageIndexForSourcePage(srcId, origTarget);
                    }
                }
                if (notebookPageIndex >= 0) {
                    #ifdef SPEEDYNOTE_DEBUG
                    qDebug() << "PDF link: navigating to PDF page" << link.targetPage 
                             << "(notebook page" << notebookPageIndex << ")";
                    #endif
                    scrollToPage(notebookPageIndex);
                } else {
                    qWarning() << "PDF link: target PDF page" << link.targetPage 
                               << "not found in notebook";
                }
            }
            break;
        case PdfLinkType::Uri:
            if (!link.uri.isEmpty()) {
                #ifdef SPEEDYNOTE_DEBUG
                qDebug() << "PDF link: opening URL" << link.uri;
                #endif
                QDesktopServices::openUrl(QUrl(link.uri));
            }
            break;
        default:
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "PDF link: unsupported type" << static_cast<int>(link.type);
            #endif
            break;
    }
}

void DocumentViewport::updateLinkCursor(const QPointF& viewportPos)
{
    if (m_currentTool != ToolType::Highlighter) return;
    if (!m_document) {
        setCursor(Qt::ArrowCursor);
        return;
    }

    const bool ocrMode = (m_highlighterMode == HighlighterMode::Ocr);

    // Edgeless: no PDF pages, and hit testing is done against tiles.
    // OCR mode is always available (blocks may live on any tile), PDF mode
    // is not applicable.
    if (m_document->isEdgeless()) {
        setCursor(ocrMode ? Qt::IBeamCursor : Qt::ForbiddenCursor);
        return;
    }

    PageHit hit = viewportToPage(viewportPos);
    if (!hit.valid()) {
        setCursor(Qt::ArrowCursor);
        return;
    }

    Page* page = m_document->page(hit.pageIndex);
    if (!page) {
        setCursor(Qt::ArrowCursor);
        return;
    }

    // OCR mode works on any page; PDF mode needs a PDF background.
    if (!ocrMode && page->backgroundType != Page::BackgroundType::PDF) {
        setCursor(Qt::ForbiddenCursor);
        return;
    }

    // PDF links are only relevant in PDF mode.
    if (!ocrMode) {
        const PdfLink* link = findLinkAtPoint(hit.pagePoint, hit.pageIndex);
        if (link && link->type != PdfLinkType::None) {
            setCursor(Qt::PointingHandCursor);
            return;
        }
    }

    setCursor(Qt::IBeamCursor);  // Text selection cursor
}

bool DocumentViewport::isHighlighterEnabled() const
{
    if (!m_document) return false;
    // In OCR mode the highlighter is always enabled (OCR blocks can exist on
    // any background type / tile). In PDF mode it only applies to PDF pages,
    // which don't exist in edgeless documents.
    if (m_highlighterMode == HighlighterMode::Ocr) {
        return true;
    }
    if (m_document->isEdgeless()) {
        return false;  // No PDF background in edgeless mode
    }
    Page* page = m_document->page(m_currentPageIndex);
    return page && page->backgroundType == Page::BackgroundType::PDF;
}

void DocumentViewport::setAutoHighlightStyle(HighlightStyle style)
{
    if (m_autoHighlightStyle == style) {
        return;
    }

    m_autoHighlightStyle = style;
    emit autoHighlightStyleChanged(style);
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Auto-highlight style:" << static_cast<int>(style);
    #endif
}

void DocumentViewport::setHighlightOnRelease(bool enabled)
{
    if (m_highlightOnRelease == enabled) {
        return;
    }

    m_highlightOnRelease = enabled;
    emit highlightOnReleaseChanged(enabled);
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Highlight on release:" << enabled;
    #endif
}

void DocumentViewport::setHighlighterMode(HighlighterMode mode)
{
    if (m_highlighterMode == mode) {
        return;
    }

    m_highlighterMode = mode;

    // Clear any in-flight selection because its cache reference is about to
    // point at the "wrong" cache. Signal listeners so action bar / UI updates.
    bool hadSelection = m_textSelection.isValid();
    m_textSelection.clear();
    m_lastHitBoxIndex = -1;
    m_lastOcrHitBlockIndex = -1;
    if (hadSelection) {
        emit textSelectionChanged(false);
    }

    emit highlighterModeChanged(mode);
    update();

    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Highlighter selection source:"
             << (mode == HighlighterMode::Pdf ? "PDF" : "OCR");
    #endif
}

// ============================================================================
// OCR Highlighter Cache
// ============================================================================

void DocumentViewport::loadOcrBlocksForPage(int pageIndex)
{
    if (!m_document) {
        m_ocrBlockCache.clear();
        m_ocrBlockCachePageIndex = -1;
        m_lastOcrHitBlockIndex = -1;
        return;
    }

    // Shared block-to-OcrBlockRef builder. Fills per-character rects from the
    // engine's real per-character geometry (wordSegments[].charBoundingBoxes,
    // flattened to block.text length); when that geometry is unavailable it
    // falls back to a proportional split of the block's bounding rect. The same
    // source/fallback policy is used by PdfSearchEngine::searchOcrBlocks so that
    // text-selection highlights line up with search highlights. Returns false if
    // the block is empty or has an invalid bounding rect (caller should skip).
    auto buildRef = [](const OcrTextBlock& block, QPointF originOffset,
                       OcrBlockRef& outRef) -> bool {
        if (block.text.isEmpty() || !block.boundingRect.isValid()) return false;
        outRef.text = block.text;
        outRef.blockRect = originOffset.isNull()
            ? block.boundingRect
            : block.boundingRect.translated(originOffset);

        const int n = outRef.text.length();
        if (n > 0) {
            outRef.charRects.resize(n);
            const QVector<QRectF> flat = flattenOcrBlockCharRects(block);
            if (flat.size() == n) {
                // Real per-character boxes (canvas space); shift into document
                // space for edgeless tiles via originOffset.
                for (int i = 0; i < n; ++i) {
                    outRef.charRects[i] = originOffset.isNull()
                        ? flat[i]
                        : flat[i].translated(originOffset);
                }
            } else {
                // Fallback: proportional split of the block bounding rect.
                const qreal charW = outRef.blockRect.width() / n;
                const qreal top = outRef.blockRect.top();
                const qreal left = outRef.blockRect.left();
                const qreal height = outRef.blockRect.height();
                for (int i = 0; i < n; ++i) {
                    outRef.charRects[i] = QRectF(left + i * charW, top, charW, height);
                }
            }
        }
        return true;
    };

    // Edgeless mode: tiles can be loaded/unloaded as the user pans, so we
    // cache against Document::tileLoadVersion() rather than a page index.
    // All block rects are converted to DOCUMENT-space coordinates (by adding
    // each tile's origin) so hit testing & rendering line up with the
    // edgeless view transform. Callers pass pageIndex == 0 in edgeless mode
    // (since pagePosition(0) == (0,0) in edgeless).
    if (m_document->isEdgeless()) {
        const quint64 currentVersion = m_document->tileLoadVersion();
        if (m_ocrBlockCachePageIndex == 0 &&
            m_ocrBlockCacheTileVersion == currentVersion) {
            return;  // Cache still valid: loaded tile set unchanged since last build.
        }

        m_ocrBlockCache.clear();
        m_lastOcrHitBlockIndex = -1;

        const int tileSize = Document::EDGELESS_TILE_SIZE;
        const QVector<Document::TileCoord> loadedTiles = m_document->allLoadedTileCoords();

        // Stage blocks from every loaded tile in a single pass, remembering
        // each tile's document-space origin. This lets us pre-size
        // m_ocrBlockCache exactly while calling ocrBlocksForSearch() at most
        // once per tile (it can be O(n) to copy when a page is ocrDirty).
        struct StagedTile {
            QPointF origin;
            QVector<OcrTextBlock> blocks;
        };
        QVector<StagedTile> staged;
        staged.reserve(loadedTiles.size());
        int estimated = 0;
        for (const auto& coord : loadedTiles) {
            Page* tile = m_document->getTile(coord.first, coord.second);
            if (!tile) continue;
            QVector<OcrTextBlock> blocks = tile->ocrBlocksForSearch();
            if (blocks.isEmpty()) continue;
            estimated += blocks.size();
            staged.append({QPointF(coord.first * tileSize,
                                   coord.second * tileSize),
                           std::move(blocks)});
        }
        m_ocrBlockCache.reserve(estimated);

        for (const StagedTile& s : staged) {
            for (const OcrTextBlock& block : s.blocks) {
                OcrBlockRef ref;
                if (buildRef(block, s.origin, ref)) {
                    m_ocrBlockCache.append(std::move(ref));
                }
            }
        }

        // Sort in reading order (top-to-bottom, then left-to-right) so
        // drag-selection across tile boundaries produces sensible ranges.
        std::sort(m_ocrBlockCache.begin(), m_ocrBlockCache.end(),
                  [](const OcrBlockRef& a, const OcrBlockRef& b) {
                      constexpr qreal lineThreshold = 8.0;
                      const qreal ay = a.blockRect.center().y();
                      const qreal by = b.blockRect.center().y();
                      if (qAbs(ay - by) > lineThreshold) return ay < by;
                      return a.blockRect.left() < b.blockRect.left();
                  });

        // pageIndex == 0 in edgeless means "loaded"; a negative index (as
        // sent by invalidateOcrBlockCache) will clear the cache normally.
        m_ocrBlockCachePageIndex = 0;
        m_ocrBlockCacheTileVersion = currentVersion;
        return;
    }

    // --- Paged mode ---
    if (pageIndex == m_ocrBlockCachePageIndex) {
        return;  // Already cached (may legitimately be empty)
    }

    m_ocrBlockCache.clear();
    m_ocrBlockCachePageIndex = -1;
    m_lastOcrHitBlockIndex = -1;

    if (pageIndex < 0 || pageIndex >= m_document->pageCount()) {
        return;
    }

    Page* page = m_document->page(pageIndex);
    if (!page) {
        return;
    }

    // Use "search"-quality blocks (excludes dirty / stale ones). Unlike the
    // PDF text cache, OCR data is available on any background type.
    const QVector<OcrTextBlock> blocks = page->ocrBlocksForSearch();
    m_ocrBlockCache.reserve(blocks.size());

    for (const OcrTextBlock& block : blocks) {
        OcrBlockRef ref;
        if (buildRef(block, QPointF(), ref)) {
            m_ocrBlockCache.append(std::move(ref));
        }
    }

    m_ocrBlockCachePageIndex = pageIndex;
}

void DocumentViewport::invalidateOcrBlockCache(int pageIndex)
{
    // pageIndex < 0 means "invalidate unconditionally"; otherwise only if the
    // cache currently refers to that page.
    if (pageIndex < 0 || pageIndex == m_ocrBlockCachePageIndex) {
        m_ocrBlockCache.clear();
        m_ocrBlockCachePageIndex = -1;
        // Force edgeless rebuilds on the next press even if the loaded tile
        // set happens to be unchanged (OCR content itself was invalidated).
        m_ocrBlockCacheTileVersion = 0;
        m_lastOcrHitBlockIndex = -1;
    }
}

DocumentViewport::CharacterPosition DocumentViewport::findOcrCharAtPoint(const QPointF& pagePoint) const
{
    CharacterPosition result;

    if (m_ocrBlockCache.isEmpty()) {
        return result;
    }

    auto checkBlock = [&](int blockIdx) -> bool {
        const OcrBlockRef& ref = m_ocrBlockCache[blockIdx];
        if (!ref.blockRect.contains(pagePoint)) {
            return false;
        }
        if (ref.charRects.isEmpty()) {
            result.boxIndex = blockIdx;
            result.charIndex = 0;
            m_lastOcrHitBlockIndex = blockIdx;
            return true;
        }

        // Exact hit first.
        for (int c = 0; c < ref.charRects.size(); ++c) {
            if (ref.charRects[c].contains(pagePoint)) {
                result.boxIndex = blockIdx;
                result.charIndex = c;
                m_lastOcrHitBlockIndex = blockIdx;
                return true;
            }
        }

        // In block but between chars: pick the char whose horizontal center
        // is closest to the pointer (matches PDF behavior).
        qreal bestDist = std::numeric_limits<qreal>::max();
        int bestIdx = 0;
        for (int c = 0; c < ref.charRects.size(); ++c) {
            qreal d = qAbs(pagePoint.x() - ref.charRects[c].center().x());
            if (d < bestDist) {
                bestDist = d;
                bestIdx = c;
            }
        }
        result.boxIndex = blockIdx;
        result.charIndex = bestIdx;
        m_lastOcrHitBlockIndex = blockIdx;
        return true;
    };

    // Locality hint: last hit block first, then its neighbors.
    if (m_lastOcrHitBlockIndex >= 0 && m_lastOcrHitBlockIndex < m_ocrBlockCache.size()) {
        if (checkBlock(m_lastOcrHitBlockIndex)) return result;
        if (m_lastOcrHitBlockIndex + 1 < m_ocrBlockCache.size() &&
            checkBlock(m_lastOcrHitBlockIndex + 1)) return result;
        if (m_lastOcrHitBlockIndex > 0 &&
            checkBlock(m_lastOcrHitBlockIndex - 1)) return result;
    }

    for (int i = 0; i < m_ocrBlockCache.size(); ++i) {
        if (m_lastOcrHitBlockIndex >= 0 &&
            (i == m_lastOcrHitBlockIndex ||
             i == m_lastOcrHitBlockIndex + 1 ||
             i == m_lastOcrHitBlockIndex - 1)) {
            continue;
        }
        if (checkBlock(i)) return result;
    }

    return result;
}

void DocumentViewport::setHighlighterColor(const QColor& color)
{
    m_highlighterColor = color;
}

void DocumentViewport::updateHighlighterCursor()
{
    controllerFor(m_currentTool)->updateCursor();
}

void DocumentViewport::legacyUpdateCursor()
{
    if (m_currentTool != ToolType::Highlighter) {
        setCursor(Qt::ArrowCursor);
        return;
    }
    
    // Phase D.1: Use link-aware cursor update (hand on links, I-beam otherwise)
    // Get CURRENT mouse position (not cached) since view may have changed
    QPointF currentPos = mapFromGlobal(QCursor::pos());
    updateLinkCursor(currentPos);
}

void DocumentViewport::handlePointerPress_Highlighter(const PointerEvent& pe)
{
    if (!m_document) {
        return;
    }

    const bool ocrMode = (m_highlighterMode == HighlighterMode::Ocr);
    const bool edgeless = m_document->isEdgeless();

    // Shared bail-out: drop any in-flight selection, notify listeners once,
    // and release the pointer so hover updates still work.
    auto bailOut = [this]() {
        bool hadSelection = m_textSelection.isValid();
        m_textSelection.clear();
        if (hadSelection) emit textSelectionChanged(false);
        m_input.setPointerActive(false);
    };

    // Compute a PageHit in a way that works uniformly for paged and edgeless:
    // - Paged: viewportToPage() gives a real page index + page-local point.
    // - Edgeless: there are no PDF pages, so synthesize pageIndex = 0 with
    //   the document-space coordinate as "page point". (pagePosition(0) is
    //   always (0,0) in edgeless, so this is the natural equivalent.)
    PageHit hit;
    if (edgeless) {
        if (!ocrMode) {
            // PDF text selection is not applicable to edgeless documents.
            bailOut();
            return;
        }
        hit.pageIndex = 0;
        hit.pagePoint = viewportToDocument(pe.viewportPos);
    } else {
        hit = viewportToPage(pe.viewportPos);
        if (!hit.valid()) {
            bailOut();
            return;
        }

        Page* page = m_document->page(hit.pageIndex);
        if (!page) {
            bailOut();
            return;
        }

        // PDF mode requires a PDF background page; OCR mode works on any
        // page (the underlying OCR blocks are attached to the page
        // regardless of background type, and don't require the "show
        // recognized text" overlay).
        if (!ocrMode && page->backgroundType != Page::BackgroundType::PDF) {
            bailOut();
            return;
        }
    }

    // PDF links are a PDF-only concept; skip the lookup when selecting OCR text.
    if (!ocrMode) {
        const PdfLink* link = findLinkAtPoint(hit.pagePoint, hit.pageIndex);
        if (link && link->type != PdfLinkType::None) {
            activatePdfLink(*link, hit.pageIndex);
            m_input.setPointerActive(false);
            updateHighlighterCursor();
            return;
        }
    }

    const bool adjusting = m_adjustSession.active;

    if (!adjusting) {
        // Tapping an existing highlight selects its annotation, so its slots and
        // description are reachable without leaving the Highlighter. A tap on
        // plain text already produced a zero-length selection that goes nowhere,
        // so this costs no existing gesture.
        //
        // objectAtPoint() applies the layer-affinity filter, which is the
        // agreed behaviour: a highlight is selectable only from the layer it was
        // made on, consistent with every other InsertedObject.
        InsertedObject* under = objectAtPoint(viewportToDocument(pe.viewportPos));
        if (auto* annotation = dynamic_cast<LinkObject*>(under)) {
            if (!annotation->region.isEmpty()) {
                // Shared with the right-click path, so the two cannot drift
                // over which state a selected annotation implies.
                selectAnnotation(annotation);
                m_input.setPointerActive(false);
                updateHighlighterCursor();
                return;
            }
        }

        // A previous highlight leaves its annotation selected so its controls are
        // reachable. Drop that selection now, or the bar would hover over the drag
        // that is about to start.
        if (!m_objectTool->selectedObjects().isEmpty()) {
            m_objectTool->deselectAllObjects();
        }
    }

    // Load the appropriate cache for this page.
    if (ocrMode) {
        loadOcrBlocksForPage(hit.pageIndex);
    } else {
        loadTextBoxesForPage(hit.pageIndex);
    }

    if (adjusting) {
        // Inside Adjust a tap is the trim gesture, so the multi-click paths below
        // must not fire: both replace m_textSelection wholesale and finalize it,
        // which would drop the session's anchor mid-gesture.
        m_adjustGestureStart = pe.viewportPos;
        m_adjustGestureIsTap = true;
        m_textSelection.isSelecting = true;
        update();
        return;
    }

    // Check for double-click (word selection) and triple-click (line selection)
    // Using static variables for timing - thread-safe for single UI thread
    // Note: QElapsedTimer::isValid() returns false until first restart(), which
    // correctly handles the first click (clickCount becomes 1, timer starts)
    static QElapsedTimer lastClickTimer;
    static QPointF lastClickPos;
    static int clickCount = 0;
    
    const qreal doubleClickDistance = 5.0;  // pixels
    const int doubleClickTime = 400;  // ms
    
    if (lastClickTimer.isValid() && 
        lastClickTimer.elapsed() < doubleClickTime &&
        QLineF(lastClickPos, pe.viewportPos).length() < doubleClickDistance) {
        clickCount++;
    } else {
        clickCount = 1;
    }
    lastClickTimer.restart();
    lastClickPos = pe.viewportPos;
    
    if (clickCount == 2) {
        // Double-click: select word
        selectWordAtPoint(hit.pagePoint, hit.pageIndex);
        return;
    } else if (clickCount >= 3) {
        // Triple-click: select line
        selectLineAtPoint(hit.pagePoint, hit.pageIndex);
        clickCount = 0;  // Reset
        return;
    }

    // Single click: start text-flow selection at character position.
    CharacterPosition charPos;
    if (ocrMode) {
        charPos = findOcrCharAtPoint(hit.pagePoint);
    } else {
        QPointF pdfPos(hit.pagePoint.x() * PAGE_TO_PDF_SCALE,
                       hit.pagePoint.y() * PAGE_TO_PDF_SCALE);
        charPos = findCharacterAtPoint(pdfPos);
    }

    m_textSelection.clear();
    m_textSelection.source = ocrMode ? TextSelection::Source::Ocr
                                     : TextSelection::Source::Pdf;
    m_textSelection.pageIndex = hit.pageIndex;
    
    if (charPos.isValid()) {
        // Start selection at this character
        m_textSelection.startBoxIndex = charPos.boxIndex;
        m_textSelection.startCharIndex = charPos.charIndex;
        m_textSelection.endBoxIndex = charPos.boxIndex;
        m_textSelection.endCharIndex = charPos.charIndex;
    } else {
        // Clicked outside text - try to find nearest character
        // For now, just mark selection as started but without valid position
        m_textSelection.startBoxIndex = -1;
        m_textSelection.startCharIndex = -1;
        m_textSelection.endBoxIndex = -1;
        m_textSelection.endCharIndex = -1;
    }
    
    m_textSelection.isSelecting = true;
    update();
}

void DocumentViewport::handlePointerMove_Highlighter(const PointerEvent& pe)
{
    if (!m_textSelection.isSelecting) {
        return;
    }
    if (!m_document) {
        return;
    }

    PageHit hit;
    if (m_document->isEdgeless()) {
        // Edgeless: selection spans the whole document canvas. Synthesize
        // pageIndex=0 with a document-space coordinate.
        hit.pageIndex = 0;
        hit.pagePoint = viewportToDocument(pe.viewportPos);
    } else {
        hit = viewportToPage(pe.viewportPos);
        if (!hit.valid() || hit.pageIndex != m_textSelection.pageIndex) {
            // Moved off the page - for now, just ignore moves outside the page
            return;
        }
    }

    CharacterPosition charPos;
    if (m_textSelection.source == TextSelection::Source::Ocr) {
        charPos = findOcrCharAtPoint(hit.pagePoint);
    } else {
        QPointF pdfPos(hit.pagePoint.x() * PAGE_TO_PDF_SCALE,
                       hit.pagePoint.y() * PAGE_TO_PDF_SCALE);
        charPos = findCharacterAtPoint(pdfPos);
    }

    if (m_adjustSession.active && m_adjustGestureIsTap) {
        // Decide tap versus drag once, at the moment the pointer leaves the
        // press point. Crossing the threshold means drag-redefine, so the range
        // is re-anchored at the press point and the code below extends it as
        // usual; staying put keeps the session's range for tap-moves-the-edge.
        if (QLineF(m_adjustGestureStart, pe.viewportPos).length()
            <= ADJUST_TAP_SLOP) {
            return;
        }
        m_adjustGestureIsTap = false;

        CharacterPosition anchor;
        if (m_document->isEdgeless()) {
            anchor = findOcrCharAtPoint(viewportToDocument(m_adjustGestureStart));
        } else {
            const PageHit start = viewportToPage(m_adjustGestureStart);
            if (start.valid()) {
                if (m_textSelection.source == TextSelection::Source::Ocr) {
                    anchor = findOcrCharAtPoint(start.pagePoint);
                } else {
                    anchor = findCharacterAtPoint(
                        QPointF(start.pagePoint.x() * PAGE_TO_PDF_SCALE,
                                start.pagePoint.y() * PAGE_TO_PDF_SCALE));
                }
            }
        }
        if (!anchor.isValid()) {
            // The drag began off the text layer, so there is nothing to anchor
            // to; keep the existing range rather than collapsing it.
            return;
        }
        m_textSelection.startBoxIndex = anchor.boxIndex;
        m_textSelection.startCharIndex = anchor.charIndex;
        m_textSelection.endBoxIndex = anchor.boxIndex;
        m_textSelection.endCharIndex = anchor.charIndex;
    }

    if (charPos.isValid()) {
        // PERF: Only update if position actually changed
        // This avoids expensive string/rect rebuilding on every mouse move
        bool positionChanged = (charPos.boxIndex != m_textSelection.endBoxIndex ||
                                charPos.charIndex != m_textSelection.endCharIndex);
        
        // If start wasn't valid (clicked outside text initially), set it now
        if (m_textSelection.startBoxIndex < 0) {
            m_textSelection.startBoxIndex = charPos.boxIndex;
            m_textSelection.startCharIndex = charPos.charIndex;
            positionChanged = true;  // Force update on first valid hit
        }
        
        if (positionChanged) {
            // Update end position (start stays anchored)
            m_textSelection.endBoxIndex = charPos.boxIndex;
            m_textSelection.endCharIndex = charPos.charIndex;
            
            // Recompute selected text and highlight rectangles
            updateSelectedTextAndRects();
            
            // Only repaint when selection actually changed
            update();
        }
    }
    // Note: No update() if position unchanged or charPos invalid
}

void DocumentViewport::handlePointerRelease_Highlighter(const PointerEvent& pe)
{
    if (!m_textSelection.isSelecting) {
        // Phase D.1: Still need to clear pointer state and update cursor
        m_input.setPointerActive(false);
        updateHighlighterCursor();
        return;
    }
    
    m_textSelection.isSelecting = false;

    if (m_adjustSession.active) {
        finishAdjustGesture(pe.viewportPos);
        m_input.setPointerActive(false);
        updateHighlighterCursor();
        update();
        return;
    }
    
    // Finalize selection
    if (m_textSelection.isValid()) {
        finalizeTextSelection();
        
        // Commit as a highlight annotation, unless the tool is in select-only
        // mode, where the finalized selection is deliberately left up so the
        // action bar's Copy button stays reachable.
        if (m_highlightOnRelease) {
            commitHighlightAnnotation();
            // Note: commitHighlightAnnotation() already clears m_textSelection
        }
    }
    
    // Phase D.1: Clear pointer state so hover code works again
    m_input.setPointerActive(false);
    updateHighlighterCursor();
    
    update();
}

void DocumentViewport::finishAdjustGesture(const QPointF& viewportPos)
{
    if (!m_adjustSession.active || !m_document) {
        return;
    }

    const bool ocr = (m_textSelection.source == TextSelection::Source::Ocr);

    // Resolve the release point into the same cache the session is selecting in.
    CharacterPosition hitPos;
    if (m_document->isEdgeless()) {
        hitPos = findOcrCharAtPoint(viewportToDocument(viewportPos));
    } else {
        const PageHit hit = viewportToPage(viewportPos);
        if (hit.valid() && hit.pageIndex == m_textSelection.pageIndex) {
            if (ocr) {
                hitPos = findOcrCharAtPoint(hit.pagePoint);
            } else {
                hitPos = findCharacterAtPoint(
                    QPointF(hit.pagePoint.x() * PAGE_TO_PDF_SCALE,
                            hit.pagePoint.y() * PAGE_TO_PDF_SCALE));
            }
        }
    }

    if (m_adjustGestureIsTap) {
        // Tap moves the *near* endpoint and anchors the far one, so trimming is
        // one tap instead of re-dragging the whole passage. The anchor is always
        // the far end, so there is no hidden state to remember.
        if (!hitPos.isValid() || !m_adjustSession.endpointsResolved
            || !m_textSelection.isValid()) {
            return;
        }

        const bool nearIsStart = tapIsNearerToSelectionStart(hitPos);
        if (nearIsStart) {
            m_textSelection.startBoxIndex = hitPos.boxIndex;
            m_textSelection.startCharIndex = hitPos.charIndex;
        } else {
            m_textSelection.endBoxIndex = hitPos.boxIndex;
            m_textSelection.endCharIndex = hitPos.charIndex;
        }
    } else if (!m_textSelection.isValid()) {
        return;
    }

    snapSelectionToWords();
    updateSelectedTextAndRects();
    applyAdjustedRangeToRegion();
}

bool DocumentViewport::tapIsNearerToSelectionStart(
    const CharacterPosition& tapPos) const
{
    // Compare in flattened (box, char) order rather than by pixel distance: the
    // endpoints of a multi-line mark can be vertically far apart while being
    // only a few characters away in reading order, which is what "near" means
    // for a text range.
    auto flatten = [](int boxIndex, int charIndex) {
        return static_cast<qint64>(boxIndex) * 4096 + charIndex;
    };

    const qint64 tap = flatten(tapPos.boxIndex, tapPos.charIndex);
    const qint64 start = flatten(m_textSelection.startBoxIndex,
                                 m_textSelection.startCharIndex);
    const qint64 end = flatten(m_textSelection.endBoxIndex,
                               m_textSelection.endCharIndex);

    const qint64 lo = qMin(start, end);
    const qint64 hi = qMax(start, end);
    const bool loIsStart = (lo == start);

    const bool nearerToLo = qAbs(tap - lo) <= qAbs(tap - hi);
    return nearerToLo ? loIsStart : !loIsStart;
}

void DocumentViewport::snapSelectionToWords()
{
    if (!m_textSelection.isValid()) {
        return;
    }

    // Snap each endpoint outward, so a coarse stylus still produces whole words.
    // "Outward" depends on which endpoint is textually first, which is not
    // necessarily the anchor: a backwards drag puts end before start.
    auto flatten = [](int boxIndex, int charIndex) {
        return static_cast<qint64>(boxIndex) * 4096 + charIndex;
    };
    const bool startIsFirst =
        flatten(m_textSelection.startBoxIndex, m_textSelection.startCharIndex)
        <= flatten(m_textSelection.endBoxIndex, m_textSelection.endCharIndex);

    snapEndpointToWord(m_textSelection.source, m_textSelection.startBoxIndex,
                       m_textSelection.startCharIndex, startIsFirst);
    snapEndpointToWord(m_textSelection.source, m_textSelection.endBoxIndex,
                       m_textSelection.endCharIndex, !startIsFirst);
}

// =============================================================================
// Off-Page Pan
// =============================================================================

bool DocumentViewport::isPointOutsideAllPages(const QPointF& viewportPos) const
{
    if (!m_document || m_document->isEdgeless() || m_document->pageCount() == 0) {
        return false;
    }

    const QPointF docPt = viewportToDocument(viewportPos);
    const int nearest = nearestPageToPoint(docPt);
    if (nearest < 0) {
        return false;
    }

    // The tolerance is a viewport distance, so it has to be unzoomed before it
    // can grow a document-space rect.
    const qreal margin = OFF_PAGE_EDGE_TOLERANCE_PX / qMax(m_camera.zoom(), 0.01);
    const QRectF tolerant =
        pageRect(nearest).adjusted(-margin, -margin, margin, margin);
    return !tolerant.contains(docPt);
}

bool DocumentViewport::toolClaimsOffPagePress(const PointerEvent& pe) const
{
    return controllerFor(m_currentTool)->claimsOffPagePress(pe);
}

bool DocumentViewport::legacyClaimsOffPagePress(const PointerEvent& pe) const
{
    switch (m_currentTool) {
        case ToolType::Highlighter:
            return objectAtPoint(viewportToDocument(pe.viewportPos)) != nullptr;

        default:
            return false;
    }
}

void DocumentViewport::handleOffPagePanTap(Qt::KeyboardModifiers modifiers)
{
    controllerFor(m_currentTool)->offPageTap(modifiers);
}

void DocumentViewport::legacyOffPageTap(Qt::KeyboardModifiers modifiers)
{
    Q_UNUSED(modifiers);
    switch (m_currentTool) {
        case ToolType::Highlighter: {
            const bool hadTextSelection = m_textSelection.isValid();
            m_textSelection.clear();
            if (hadTextSelection) emit textSelectionChanged(false);
            if (!m_objectTool->selectedObjects().isEmpty()) {
                m_objectTool->deselectAllObjects();
            }
            break;
        }

        default:
            break;
    }
}

// =============================================================================

DocumentViewport::CharacterPosition DocumentViewport::findCharacterAtPoint(const QPointF& pdfPos) const
{
    CharacterPosition result;
    
    if (m_textBoxCache.isEmpty()) {
        return result;
    }
    
    // Helper lambda to check a single box and return character position
    auto checkBox = [&](int boxIdx) -> bool {
        const PdfTextBox& box = m_textBoxCache[boxIdx];
        
        // Quick bounding box check first
        if (!box.boundingBox.contains(pdfPos)) {
            return false;
        }
        
        // Check character-level bounding boxes for precision
        if (!box.charBoundingBoxes.isEmpty()) {
            for (int charIdx = 0; charIdx < box.charBoundingBoxes.size(); ++charIdx) {
                if (box.charBoundingBoxes[charIdx].contains(pdfPos)) {
                    result.boxIndex = boxIdx;
                    result.charIndex = charIdx;
                    m_lastHitBoxIndex = boxIdx;  // Update locality hint
                    return true;
                }
            }
            // Point is in box but not in any char rect - find nearest char
            // Use the char whose horizontal center is closest to the point
            qreal minDist = std::numeric_limits<qreal>::max();
            int bestCharIdx = 0;
            for (int charIdx = 0; charIdx < box.charBoundingBoxes.size(); ++charIdx) {
                qreal charCenterX = box.charBoundingBoxes[charIdx].center().x();
                qreal dist = qAbs(pdfPos.x() - charCenterX);
                if (dist < minDist) {
                    minDist = dist;
                    bestCharIdx = charIdx;
                }
            }
            result.boxIndex = boxIdx;
            result.charIndex = bestCharIdx;
            m_lastHitBoxIndex = boxIdx;  // Update locality hint
            return true;
        } else {
            // No character boxes - return the whole word (char 0)
            result.boxIndex = boxIdx;
            result.charIndex = 0;
            m_lastHitBoxIndex = boxIdx;  // Update locality hint
            return true;
        }
    };
    
    // PERF: Spatial locality optimization
    // Check last hit box and its neighbors first (cursor usually stays nearby)
    if (m_lastHitBoxIndex >= 0 && m_lastHitBoxIndex < m_textBoxCache.size()) {
        // Check last hit box
        if (checkBox(m_lastHitBoxIndex)) {
            return result;
        }
        // Check neighbors (next and previous boxes in reading order)
        if (m_lastHitBoxIndex + 1 < m_textBoxCache.size() && checkBox(m_lastHitBoxIndex + 1)) {
            return result;
        }
        if (m_lastHitBoxIndex > 0 && checkBox(m_lastHitBoxIndex - 1)) {
            return result;
        }
    }
    
    // Fallback: Full linear scan (skip already-checked boxes)
    for (int boxIdx = 0; boxIdx < m_textBoxCache.size(); ++boxIdx) {
        // Skip boxes we already checked in the locality optimization
        if (m_lastHitBoxIndex >= 0 && 
            (boxIdx == m_lastHitBoxIndex || 
             boxIdx == m_lastHitBoxIndex + 1 || 
             boxIdx == m_lastHitBoxIndex - 1)) {
            continue;
        }
        if (checkBox(boxIdx)) {
            return result;
        }
    }
    
    return result;  // Invalid - point not in any text box
}

void DocumentViewport::updateSelectedTextAndRects()
{
    if (m_textSelection.source == TextSelection::Source::Ocr) {
        updateSelectedTextAndRects_Ocr();
    } else {
        updateSelectedTextAndRects_Pdf();
    }
}

void DocumentViewport::updateSelectedTextAndRects_Pdf()
{
    m_textSelection.selectedText.clear();
    m_textSelection.highlightRects.clear();
    
    if (m_textBoxCache.isEmpty() || 
        m_textSelection.startBoxIndex < 0 || 
        m_textSelection.endBoxIndex < 0) {
        return;
    }
    
    // Determine selection direction (forward or backward)
    int fromBox, fromChar, toBox, toChar;
    if (m_textSelection.startBoxIndex < m_textSelection.endBoxIndex ||
        (m_textSelection.startBoxIndex == m_textSelection.endBoxIndex && 
         m_textSelection.startCharIndex <= m_textSelection.endCharIndex)) {
        // Forward selection
        fromBox = m_textSelection.startBoxIndex;
        fromChar = m_textSelection.startCharIndex;
        toBox = m_textSelection.endBoxIndex;
        toChar = m_textSelection.endCharIndex;
    } else {
        // Backward selection (user dragged left/up)
        fromBox = m_textSelection.endBoxIndex;
        fromChar = m_textSelection.endCharIndex;
        toBox = m_textSelection.startBoxIndex;
        toChar = m_textSelection.startCharIndex;
    }
    
    // Build selected text and highlight rectangles
    QString selectedText;
    const qreal lineThreshold = 5.0;  // PDF points - boxes on same line
    
    // Group consecutive boxes by line for highlight rect generation
    qreal currentLineY = -1;
    QRectF currentLineRect;
    
    for (int boxIdx = fromBox; boxIdx <= toBox && boxIdx < m_textBoxCache.size(); ++boxIdx) {
        const PdfTextBox& box = m_textBoxCache[boxIdx];
        
        // Skip empty text boxes (safety check)
        if (box.text.isEmpty()) {
            continue;
        }
        
        // Determine character range for this box
        int startChar = (boxIdx == fromBox) ? fromChar : 0;
        int endChar = (boxIdx == toBox) ? toChar : static_cast<int>(box.text.length() - 1);
        
        // Clamp to valid range (now safe since we checked for empty text)
        int maxCharIdx = static_cast<int>(box.text.length()) - 1;
        startChar = qBound(0, startChar, maxCharIdx);
        endChar = qBound(0, endChar, maxCharIdx);
        
        if (startChar > endChar) {
            continue;  // Invalid range
        }
        
        // Extract text for this range
        QString boxText = box.text.mid(startChar, endChar - startChar + 1);
        if (!selectedText.isEmpty() && !boxText.isEmpty()) {
            // CJK-aware separator: MuPdfProvider emits one PdfTextBox per
            // CJK glyph, so a hard-coded space would turn copied "中文"
            // into "中 文" in the clipboard. Mirrors the same predicate used
            // by PdfSearchEngine::searchPage and the OCR text-join below.
            QChar prevTrailing = selectedText.at(selectedText.length() - 1);
            QChar nextLeading  = boxText.at(0);
            if (!isCjkLikeChar(prevTrailing) && !isCjkLikeChar(nextLeading)) {
                selectedText += QLatin1Char(' ');
            }
        }
        selectedText += boxText;
        
        // Compute highlight rect for this box's selected characters
        QRectF charRect;
        if (!box.charBoundingBoxes.isEmpty()) {
            for (int c = startChar; c <= endChar && c < box.charBoundingBoxes.size(); ++c) {
                if (charRect.isNull()) {
                    charRect = box.charBoundingBoxes[c];
                } else {
                    charRect = charRect.united(box.charBoundingBoxes[c]);
                }
            }
        } else {
            // No char boxes - use whole word box
            charRect = box.boundingBox;
        }
        
        if (charRect.isNull()) {
            continue;
        }
        
        // Check if this box is on the same line as current line rect
        qreal boxCenterY = charRect.center().y();
        if (currentLineY < 0 || qAbs(boxCenterY - currentLineY) > lineThreshold) {
            // New line - save previous line rect and start new one
            if (!currentLineRect.isNull()) {
                m_textSelection.highlightRects.append(currentLineRect);
            }
            currentLineRect = charRect;
            currentLineY = boxCenterY;
        } else {
            // Same line - extend the rect
            currentLineRect = currentLineRect.united(charRect);
        }
    }
    
    // Don't forget the last line
    if (!currentLineRect.isNull()) {
        m_textSelection.highlightRects.append(currentLineRect);
    }
    
    m_textSelection.selectedText = selectedText;
}

void DocumentViewport::updateSelectedTextAndRects_Ocr()
{
    m_textSelection.selectedText.clear();
    m_textSelection.highlightRects.clear();

    if (m_ocrBlockCache.isEmpty() ||
        m_textSelection.startBoxIndex < 0 ||
        m_textSelection.endBoxIndex < 0) {
        return;
    }

    // Normalize selection direction.
    int fromBlock, fromChar, toBlock, toChar;
    if (m_textSelection.startBoxIndex < m_textSelection.endBoxIndex ||
        (m_textSelection.startBoxIndex == m_textSelection.endBoxIndex &&
         m_textSelection.startCharIndex <= m_textSelection.endCharIndex)) {
        fromBlock = m_textSelection.startBoxIndex;
        fromChar  = m_textSelection.startCharIndex;
        toBlock   = m_textSelection.endBoxIndex;
        toChar    = m_textSelection.endCharIndex;
    } else {
        fromBlock = m_textSelection.endBoxIndex;
        fromChar  = m_textSelection.endCharIndex;
        toBlock   = m_textSelection.startBoxIndex;
        toChar    = m_textSelection.startCharIndex;
    }

    // Line-grouping threshold in PAGE coordinates (px). OCR blocks are usually
    // short (single word / phrase), so we regroup consecutive blocks within
    // the same horizontal band into one highlight rect.
    const qreal lineThreshold = 8.0;

    QString selectedText;
    qreal currentLineY = -1;
    QRectF currentLineRect;
    QChar prevTrailingChar;
    bool hasPrevChar = false;

    for (int bIdx = fromBlock; bIdx <= toBlock && bIdx < m_ocrBlockCache.size(); ++bIdx) {
        const OcrBlockRef& ref = m_ocrBlockCache[bIdx];
        if (ref.text.isEmpty()) {
            continue;
        }

        const int maxCharIdx = ref.text.length() - 1;
        int startChar = (bIdx == fromBlock) ? fromChar : 0;
        int endChar   = (bIdx == toBlock)   ? toChar   : maxCharIdx;
        startChar = qBound(0, startChar, maxCharIdx);
        endChar   = qBound(0, endChar,   maxCharIdx);
        if (startChar > endChar) {
            continue;
        }

        // Text joining with CJK-aware spacing between blocks.
        QString blockText = ref.text.mid(startChar, endChar - startChar + 1);
        if (!blockText.isEmpty()) {
            if (hasPrevChar) {
                QChar leadChar = blockText.at(0);
                if (!isCjkLikeChar(prevTrailingChar) && !isCjkLikeChar(leadChar)) {
                    selectedText += QLatin1Char(' ');
                }
            }
            selectedText += blockText;
            prevTrailingChar = blockText.at(blockText.length() - 1);
            hasPrevChar = true;
        }

        // Build the per-character rect for this block's selection range.
        QRectF charRect;
        if (!ref.charRects.isEmpty()) {
            for (int c = startChar; c <= endChar && c < ref.charRects.size(); ++c) {
                if (charRect.isNull()) charRect = ref.charRects[c];
                else                   charRect = charRect.united(ref.charRects[c]);
            }
        } else {
            charRect = ref.blockRect;
        }
        if (charRect.isNull()) {
            continue;
        }

        qreal boxCenterY = charRect.center().y();
        if (currentLineY < 0 || qAbs(boxCenterY - currentLineY) > lineThreshold) {
            if (!currentLineRect.isNull()) {
                m_textSelection.highlightRects.append(currentLineRect);
            }
            currentLineRect = charRect;
            currentLineY = boxCenterY;
        } else {
            currentLineRect = currentLineRect.united(charRect);
        }
    }

    if (!currentLineRect.isNull()) {
        m_textSelection.highlightRects.append(currentLineRect);
    }

    m_textSelection.selectedText = selectedText;
}

void DocumentViewport::finalizeTextSelection()
{
    if (!m_textSelection.isValid()) {
        return;
    }
    
    // Emit signal for UI feedback
    emit textSelected(m_textSelection.selectedText);
    
    // Action Bar: Notify that text selection now exists
    emit textSelectionChanged(true);
    
    // qDebug() << "Text selected:" << m_textSelection.selectedText.left(50) 
             // << (m_textSelection.selectedText.length() > 50 ? "..." : "");
}

// ============================================================================
// PDF Search Highlighting
// ============================================================================

void DocumentViewport::setSearchMatches(const QVector<PdfSearchMatch>& matches, 
                                         int currentIndex, int pageIndex)
{
    m_searchMatches = matches;
    m_currentSearchMatchIndex = currentIndex;
    m_searchMatchPageIndex = pageIndex;
    
    // Trigger repaint to show highlights
    update();
}

void DocumentViewport::clearSearchMatches()
{
    m_searchMatches.clear();
    m_currentSearchMatchIndex = -1;
    m_searchMatchPageIndex = -1;
    
    // Trigger repaint to remove highlights
    update();
}

void DocumentViewport::selectWordAtPoint(const QPointF& pagePos, int pageIndex)
{
    const bool ocrMode = (m_highlighterMode == HighlighterMode::Ocr);

    if (ocrMode) {
        loadOcrBlocksForPage(pageIndex);
        for (int bIdx = 0; bIdx < m_ocrBlockCache.size(); ++bIdx) {
            const OcrBlockRef& ref = m_ocrBlockCache[bIdx];
            if (ref.text.isEmpty()) continue;
            if (!ref.blockRect.contains(pagePos)) continue;

            m_textSelection.clear();
            m_textSelection.source = TextSelection::Source::Ocr;
            m_textSelection.pageIndex = pageIndex;
            m_textSelection.startBoxIndex = bIdx;
            m_textSelection.startCharIndex = 0;
            m_textSelection.endBoxIndex = bIdx;
            m_textSelection.endCharIndex = ref.text.length() - 1;

            updateSelectedTextAndRects();
            finalizeTextSelection();
            update();
            return;
        }
        return;
    }

    // PDF mode (original implementation)
    loadTextBoxesForPage(pageIndex);
    QPointF pdfPos(pagePos.x() * PAGE_TO_PDF_SCALE, pagePos.y() * PAGE_TO_PDF_SCALE);
    
    for (int boxIdx = 0; boxIdx < m_textBoxCache.size(); ++boxIdx) {
        const PdfTextBox& box = m_textBoxCache[boxIdx];
        if (box.boundingBox.contains(pdfPos)) {
            if (box.text.isEmpty()) {
                continue;
            }
            
            m_textSelection.clear();
            m_textSelection.source = TextSelection::Source::Pdf;
            m_textSelection.pageIndex = pageIndex;
            
            m_textSelection.startBoxIndex = boxIdx;
            m_textSelection.startCharIndex = 0;
            m_textSelection.endBoxIndex = boxIdx;
            m_textSelection.endCharIndex = static_cast<int>(box.text.length()) - 1;
            
            updateSelectedTextAndRects();
            finalizeTextSelection();
            update();
            return;
        }
    }
}

void DocumentViewport::selectLineAtPoint(const QPointF& pagePos, int pageIndex)
{
    const bool ocrMode = (m_highlighterMode == HighlighterMode::Ocr);

    if (ocrMode) {
        loadOcrBlocksForPage(pageIndex);
        int clickedIdx = -1;
        for (int i = 0; i < m_ocrBlockCache.size(); ++i) {
            if (m_ocrBlockCache[i].blockRect.contains(pagePos)) {
                clickedIdx = i;
                break;
            }
        }
        if (clickedIdx < 0) {
            return;
        }

        // Page-coord threshold ≈ slightly larger than PDF one because OCR
        // block Y-centers can be noisier than embedded PDF text.
        const qreal lineThreshold = 10.0;
        qreal targetY = m_ocrBlockCache[clickedIdx].blockRect.center().y();

        int firstOnLine = clickedIdx;
        int lastOnLine  = clickedIdx;
        for (int i = 0; i < m_ocrBlockCache.size(); ++i) {
            qreal y = m_ocrBlockCache[i].blockRect.center().y();
            if (qAbs(y - targetY) <= lineThreshold) {
                if (i < firstOnLine) firstOnLine = i;
                if (i > lastOnLine)  lastOnLine  = i;
            }
        }

        m_textSelection.clear();
        m_textSelection.source = TextSelection::Source::Ocr;
        m_textSelection.pageIndex = pageIndex;
        m_textSelection.startBoxIndex = firstOnLine;
        m_textSelection.startCharIndex = 0;
        m_textSelection.endBoxIndex = lastOnLine;

        const OcrBlockRef& lastRef = m_ocrBlockCache[lastOnLine];
        m_textSelection.endCharIndex = lastRef.text.isEmpty() ? 0 : lastRef.text.length() - 1;

        updateSelectedTextAndRects();
        finalizeTextSelection();
        update();
        return;
    }

    // PDF mode (original implementation)
    loadTextBoxesForPage(pageIndex);
    QPointF pdfPos(pagePos.x() * PAGE_TO_PDF_SCALE, pagePos.y() * PAGE_TO_PDF_SCALE);
    
    int clickedBoxIdx = -1;
    for (int i = 0; i < m_textBoxCache.size(); ++i) {
        if (m_textBoxCache[i].boundingBox.contains(pdfPos)) {
            clickedBoxIdx = i;
            break;
        }
    }
    
    if (clickedBoxIdx < 0) {
        return;
    }
    
    const qreal lineThreshold = 5.0;  // PDF points
    qreal targetY = m_textBoxCache[clickedBoxIdx].boundingBox.center().y();
    
    int firstBoxOnLine = clickedBoxIdx;
    int lastBoxOnLine = clickedBoxIdx;
    
    for (int i = 0; i < m_textBoxCache.size(); ++i) {
        qreal boxY = m_textBoxCache[i].boundingBox.center().y();
        if (qAbs(boxY - targetY) <= lineThreshold) {
            if (i < firstBoxOnLine) firstBoxOnLine = i;
            if (i > lastBoxOnLine) lastBoxOnLine = i;
        }
    }
    
    m_textSelection.clear();
    m_textSelection.source = TextSelection::Source::Pdf;
    m_textSelection.pageIndex = pageIndex;
    m_textSelection.startBoxIndex = firstBoxOnLine;
    m_textSelection.startCharIndex = 0;
    m_textSelection.endBoxIndex = lastBoxOnLine;
    
    const PdfTextBox& lastBox = m_textBoxCache[lastBoxOnLine];
    m_textSelection.endCharIndex = lastBox.text.isEmpty() ? 0 : static_cast<int>(lastBox.text.length() - 1);
    
    updateSelectedTextAndRects();
    finalizeTextSelection();
    update();
}

// ============================================================================
// Text Selection Rendering
// ============================================================================

LinkObject* DocumentViewport::commitHighlightAnnotation()
{
    // Validate selection
    if (!m_textSelection.isValid() || m_textSelection.highlightRects.isEmpty()) {
        return nullptr;
    }

    if (!m_document) {
        return nullptr;
    }

    // Nothing to do in select-only mode, or if the style somehow reads None
    // (defensive; the release handler guards both, but we stay safe for future
    // call sites).
    if (!m_highlightOnRelease || m_autoHighlightStyle == HighlightStyle::None) {
        m_textSelection.clear();
        return nullptr;
    }

    const bool ocrSelection = (m_textSelection.source == TextSelection::Source::Ocr);
    const bool edgeless     = m_document->isEdgeless();
    const int pageIndex     = m_textSelection.pageIndex;

    // Only OCR selections reach here in edgeless (PDF mode is disabled).
    if (edgeless && !ocrSelection) {
        m_textSelection.clear();
        return nullptr;
    }

    if (!edgeless && !m_document->page(pageIndex)) {
        return nullptr;
    }

    const QVector<QRectF> regionRects = selectionRectsInContainerSpace();

    if (regionRects.isEmpty()) {
        m_textSelection.clear();
        return nullptr;
    }

    // No ink is emitted: the annotation owns the geometry, so the entire commit
    // is one ObjectInsert entry and undo can never leave half a highlight
    // behind.
    LinkObject* annotation = createLinkObjectForHighlight(pageIndex, regionRects);

    // Clear the text selection
    m_textSelection.clear();

    if (annotation) {
        emit documentModified();
        update();
    }

#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Committed highlight annotation with" << regionRects.size()
             << "rects on page" << pageIndex;
#endif

    return annotation;
}

// ============================================================================
// Stage 3: Adjust mode - geometry helpers
// ============================================================================

QVector<QRectF> DocumentViewport::selectionRectsInContainerSpace() const
{
    // The space the annotation stores its region in: page coordinates when
    // paged, document coordinates when edgeless. PDF text rects are 72 DPI and
    // need scaling; OCR rects already match their container (see
    // loadOcrBlocksForPage).
    const bool ocrSelection =
        (m_textSelection.source == TextSelection::Source::Ocr);

    QVector<QRectF> out;
    out.reserve(m_textSelection.highlightRects.size());
    for (const QRectF& srcRect : m_textSelection.highlightRects) {
        if (srcRect.width() < 0.1 || srcRect.height() < 0.1) {
            continue;
        }
        if (ocrSelection) {
            out.append(srcRect);
        } else {
            out.append(QRectF(srcRect.x() * PDF_TO_PAGE_SCALE,
                              srcRect.y() * PDF_TO_PAGE_SCALE,
                              srcRect.width() * PDF_TO_PAGE_SCALE,
                              srcRect.height() * PDF_TO_PAGE_SCALE));
        }
    }
    return out;
}

bool DocumentViewport::resolveRegionContainer(LinkObject* link, int* pageIndex,
                                              QPointF* containerOrigin,
                                              Document::TileCoord* tileCoordOut)
{
    if (!link || !m_document) {
        return false;
    }

    Document::TileCoord tileCoord{};
    Page* page = findPageContainingObject(link, &tileCoord);
    if (!page) {
        return false;
    }
    if (tileCoordOut) *tileCoordOut = tileCoord;

    if (m_document->isEdgeless()) {
        // The OCR cache is built in document space, but the annotation's rects
        // are tile-local, so callers need the tile origin to bridge them.
        if (pageIndex) *pageIndex = 0;
        if (containerOrigin) {
            *containerOrigin =
                QPointF(tileCoord.first * Document::EDGELESS_TILE_SIZE,
                        tileCoord.second * Document::EDGELESS_TILE_SIZE);
        }
        return true;
    }

    const int idx = m_document->pageIndexByUuid(page->uuid);
    if (idx < 0) {
        return false;
    }
    if (pageIndex) *pageIndex = idx;
    if (containerOrigin) *containerOrigin = QPointF();
    return true;
}

bool DocumentViewport::deriveRegionEndpoints(LinkObject* link,
                                             TextSelection& out)
{
    if (!link || link->region.isEmpty() || !m_document) {
        return false;
    }

    int pageIndex = -1;
    QPointF containerOrigin;
    if (!resolveRegionContainer(link, &pageIndex, &containerOrigin)) {
        return false;
    }

    // Edgeless never had a PDF text layer to select from, so an edgeless region
    // is OCR-sourced regardless of what an imported range claims.
    const bool ocr = m_document->isEdgeless()
                     || link->region.sourceRange.source
                            == HighlightRegion::Source::Ocr;

    out.clear();
    out.source = ocr ? TextSelection::Source::Ocr : TextSelection::Source::Pdf;
    out.pageIndex = pageIndex;

    if (ocr) {
        loadOcrBlocksForPage(pageIndex);
    } else {
        loadTextBoxesForPage(pageIndex);
    }

    // Probe the region's own geometry rather than trusting the stored indices.
    // Box indices address a lazily rebuilt cache, and in edgeless the OCR cache
    // is re-sorted across whichever tiles happen to be loaded, so a stored
    // index can silently mean a different block than it did at commit time.
    const QVector<QRectF> pageRects = link->regionRectsInPageSpace();
    if (!pageRects.isEmpty()) {
        auto probe = [&](const QRectF& rect, bool leftEdge) -> CharacterPosition {
            QRectF r = rect.translated(containerOrigin);
            // Nudge inward so the probe lands on a glyph rather than on the
            // boundary between two of them.
            const qreal inset = qMin(2.0, r.width() * 0.25);
            const QPointF pt(leftEdge ? r.left() + inset : r.right() - inset,
                             r.center().y());
            if (ocr) {
                return findOcrCharAtPoint(pt);
            }
            return findCharacterAtPoint(QPointF(pt.x() * PAGE_TO_PDF_SCALE,
                                                pt.y() * PAGE_TO_PDF_SCALE));
        };

        const CharacterPosition first = probe(pageRects.first(), true);
        const CharacterPosition last = probe(pageRects.last(), false);
        if (first.isValid() && last.isValid()) {
            out.startBoxIndex = first.boxIndex;
            out.startCharIndex = first.charIndex;
            out.endBoxIndex = last.boxIndex;
            out.endCharIndex = last.charIndex;
            return true;
        }
    }

    // Geometry could not be resolved (missing PDF, OCR not run on this page,
    // tiles not loaded). The stored range is the only remaining lead.
    const HighlightRegion::SourceRange& stored = link->region.sourceRange;
    if (stored.isUsable()) {
        out.startBoxIndex = stored.startBoxIndex;
        out.startCharIndex = stored.startCharIndex;
        out.endBoxIndex = stored.endBoxIndex;
        out.endCharIndex = stored.endCharIndex;
        return true;
    }

    out.clear();
    return false;
}

void DocumentViewport::snapEndpointToWord(TextSelection::Source source,
                                          int boxIndex, int& charIndex,
                                          bool toStart) const
{
    if (source == TextSelection::Source::Pdf) {
        // MuPdfProvider emits one PdfTextBox per word, so the box *is* the word
        // and snapping is just picking the right end of it.
        if (boxIndex < 0 || boxIndex >= m_textBoxCache.size()) {
            return;
        }
        const int len = m_textBoxCache[boxIndex].text.length();
        if (len <= 0) {
            return;
        }
        charIndex = toStart ? 0 : len - 1;
        return;
    }

    // An OCR block is a whole paragraph, so word boundaries have to be found
    // inside its text.
    if (boxIndex < 0 || boxIndex >= m_ocrBlockCache.size()) {
        return;
    }
    const QString& text = m_ocrBlockCache[boxIndex].text;
    if (text.isEmpty()) {
        return;
    }

    int i = qBound(0, charIndex, text.length() - 1);
    // CJK is not space-separated: every glyph is its own word, so snapping
    // outward would swallow the rest of the sentence.
    if (isCjkLikeChar(text.at(i))) {
        charIndex = i;
        return;
    }

    auto isBoundary = [](QChar c) { return c.isSpace() || isCjkLikeChar(c); };
    if (toStart) {
        while (i > 0 && !isBoundary(text.at(i - 1))) --i;
    } else {
        while (i + 1 < text.length() && !isBoundary(text.at(i + 1))) ++i;
    }
    charIndex = i;
}

// ============================================================================
// Stage 3: Adjust mode - session lifecycle
// ============================================================================

LinkObject* DocumentViewport::resolveAdjustTarget() const
{
    if (!m_adjustSession.active || !m_document) {
        return nullptr;
    }

    Page* container = nullptr;
    if (m_document->isEdgeless()) {
        container = m_document->getTile(m_adjustSession.tileCoord.first,
                                        m_adjustSession.tileCoord.second);
    } else if (m_adjustSession.pageIndex >= 0
               && m_adjustSession.pageIndex < m_document->pageCount()) {
        container = m_document->page(m_adjustSession.pageIndex);
    }
    if (!container) {
        return nullptr;
    }

    InsertedObject* object = container->objectById(m_adjustSession.objectId);
    if (!object || object->type() != QLatin1String("link")) {
        return nullptr;
    }
    return static_cast<LinkObject*>(object);
}

bool DocumentViewport::beginHighlightAdjust()
{
    if (m_adjustSession.active) {
        return true;
    }

    LinkObject* link = selectedLinkForBar();
    if (!link || link->region.isEmpty() || !m_document) {
        return false;
    }
    if (link->locked) {
        return false;
    }

    int pageIndex = -1;
    Document::TileCoord tileCoord{};
    if (!resolveRegionContainer(link, &pageIndex, nullptr, &tileCoord)) {
        return false;
    }

    // Adjust is a text-range operation and needs the Highlighter's character
    // caches and selection machinery, so it owns the mode. The guard keeps
    // setCurrentTool()'s leave-ObjectSelect deselect from dropping our target.
    if (m_currentTool != ToolType::Highlighter) {
        m_enteringAdjustMode = true;
        setCurrentTool(ToolType::Highlighter);
        m_enteringAdjustMode = false;
    }

    m_adjustSession.clear();
    m_adjustSession.objectId = link->id;
    m_adjustSession.pageIndex = pageIndex;
    m_adjustSession.tileCoord = tileCoord;
    m_adjustSession.startRegion = link->region;
    m_adjustSession.startPosition = link->position;
    m_adjustSession.startSize = link->size;
    m_adjustSession.startIconColor = link->iconColor;
    m_adjustSession.active = true;

    TextSelection derived;
    if (deriveRegionEndpoints(link, derived)) {
        m_textSelection = derived;
        updateSelectedTextAndRects();
        m_adjustSession.endpointsResolved =
            !m_textSelection.highlightRects.isEmpty();
    }
    if (!m_adjustSession.endpointsResolved) {
        // No live range recovered: there is no anchor for tap-moves-the-near-
        // edge to hold, so only drag-redefine remains (the degradation path the
        // design already specifies).
        m_textSelection.clear();
    }

    syncLinkObjectBar();
    updateHighlighterCursor();
    update();
    return true;
}

bool DocumentViewport::applyAdjustedRangeToRegion()
{
    LinkObject* link = resolveAdjustTarget();
    if (!link || !m_document || !m_textSelection.isValid()) {
        return false;
    }

    QVector<QRectF> rects = selectionRectsInContainerSpace();
    if (rects.isEmpty()) {
        return false;
    }

    if (m_document->isEdgeless()) {
        // Region rects are stored tile-local, and the tile is fixed for the
        // whole session; re-homing happens once at commit.
        const QPointF tileOrigin(
            m_adjustSession.tileCoord.first * Document::EDGELESS_TILE_SIZE,
            m_adjustSession.tileCoord.second * Document::EDGELESS_TILE_SIZE);
        for (QRectF& r : rects) {
            r.translate(-tileOrigin);
        }
    }

    const HighlightRegion::Style style = link->region.style;
    const QColor color = link->region.color;
    link->setRegionFromPageRects(rects);
    link->region.style = style;
    link->region.color = color;
    link->region.sourceRange = buildHighlightSourceRange(
        m_document->isEdgeless() ? 0 : m_adjustSession.pageIndex);

    m_document->updateMaxObjectExtent(link);
    if (m_document->isEdgeless()) {
        m_document->markTileDirty(m_adjustSession.tileCoord);
    } else if (m_adjustSession.pageIndex >= 0) {
        m_document->markPageDirty(m_adjustSession.pageIndex);
    }

    updateLinkObjectBarGeometry();
    return true;
}

void DocumentViewport::commitHighlightAdjust()
{
    if (!m_adjustSession.active) {
        return;
    }

    LinkObject* link = resolveAdjustTarget();
    const AdjustSession session = m_adjustSession;
    m_adjustSession.clear();

    if (link && m_document) {
        // Appearance counts too: a recolour or restyle made mid-session folds
        // into this one entry rather than pushing its own.
        const bool changed =
            link->region.rects != session.startRegion.rects
            || link->region.style != session.startRegion.style
            || link->region.color != session.startRegion.color
            || link->position != session.startPosition
            || link->size != session.startSize;

        if (changed) {
            Document::TileCoord newTile = session.tileCoord;
            if (m_document->isEdgeless()) {
                // Re-ranging moves the bounding box, which is the object's
                // position, so the mark may now belong to a different tile.
                m_objectTool->relocateObjectsToCorrectTiles();
                if (const ObjectLocator::Location located = m_objectLocator.locate(link->id)) {
                    newTile = located.tile;
                }
            }

            pushObjectRegionChangeUndo(link, session.startRegion,
                                       session.startPosition, session.startSize,
                                       session.startIconColor,
                                       session.pageIndex, session.tileCoord,
                                       newTile);
            markLinkContainerDirtyAndRefreshOutline(link);
            emit documentModified();
            if (!m_document->isEdgeless() && session.pageIndex >= 0) {
                m_objectTool->markThumbnailDirty(session.pageIndex);
                emit pageModified(session.pageIndex);
            }
        }
    }

    if (m_textSelection.isValid()) {
        m_textSelection.clear();
        emit textSelectionChanged(false);
    }

    syncLinkObjectBar();
    updateHighlighterCursor();
    update();
}

void DocumentViewport::discardHighlightAdjust()
{
    if (!m_adjustSession.active) {
        return;
    }

    // Neither commit nor revert: used when the target or the whole document is
    // going away, where a region-change undo entry would be stray noise ahead
    // of the delete and reverting would fight the delete's own snapshot.
    m_adjustSession.clear();
    if (m_textSelection.isValid()) {
        m_textSelection.clear();
        emit textSelectionChanged(false);
    }
}

void DocumentViewport::cancelHighlightAdjust()
{
    if (!m_adjustSession.active) {
        return;
    }

    LinkObject* link = resolveAdjustTarget();
    const AdjustSession session = m_adjustSession;
    m_adjustSession.clear();

    if (link && m_document) {
        const bool tintReverted = session.startIconColor.isValid()
                                  && link->iconColor != session.startIconColor;

        link->region = session.startRegion;
        link->position = session.startPosition;
        link->size = session.startSize;
        if (session.startIconColor.isValid())
            link->iconColor = session.startIconColor;
        m_document->updateMaxObjectExtent(link);
        if (m_document->isEdgeless()) {
            m_document->markTileDirty(session.tileCoord);
        } else if (session.pageIndex >= 0) {
            m_document->markPageDirty(session.pageIndex);
        }

        if (tintReverted) {
            // A recolour mid-session already pushed the new tint into the
            // outline cache and the notes sidebar; both have to come back with
            // it. Only the appearance signal fires: the set of annotations is
            // unchanged, so rebuilding the sidebar would collapse its subtrees
            // for nothing.
            markLinkContainerDirtyAndRefreshOutline(link);
            emit linkObjectAppearanceChanged(link->id, link->description,
                                             link->iconColor);
        }
    }

    if (m_textSelection.isValid()) {
        m_textSelection.clear();
        emit textSelectionChanged(false);
    }

    syncLinkObjectBar();
    updateHighlighterCursor();
    update();
}

void DocumentViewport::copySelectedTextToClipboard()
{
    if (!m_textSelection.isValid() || m_textSelection.selectedText.isEmpty()) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "copySelectedTextToClipboard: No text selected";
        #endif
        return;
    }
    
    QClipboard* clipboard = QGuiApplication::clipboard();
    clipboard->setText(m_textSelection.selectedText);
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Copied to clipboard:" << m_textSelection.selectedText.left(50)
             << (m_textSelection.selectedText.length() > 50 ? "..." : "");
    #endif
}

// ===== Eraser Tool (Task 2.4) =====

QPixmap DocumentViewport::grabOpaqueViewport()
{
    if (width() <= 0 || height() <= 0) {
        return QPixmap();
    }
    
    // Mirrors what grab() does, differing in the format it renders into and in
    // leaving the child widgets out. Callers all blit this frame translated or
    // scaled while the overlay children stay live at their fixed positions, so
    // an included child would show up a second time as a ghost alongside the
    // real one. render() draws children by default; the flags below say not to.
    const qreal dpr = devicePixelRatioF();
    QImage frame(QSize(qRound(width() * dpr), qRound(height() * dpr)),
                 QImage::Format_RGB32);
    if (frame.isNull()) {
        // Allocation failed; the slower snapshot beats none at all. Not grab(),
        // which takes no flags and would bake the overlays back in.
        QPixmap fallback(QSize(qRound(width() * dpr), qRound(height() * dpr)));
        fallback.setDevicePixelRatio(dpr);
        fallback.fill(m_backgroundColor);
        render(&fallback, QPoint(), QRegion(), QWidget::DrawWindowBackground);
        return fallback;
    }
    frame.setDevicePixelRatio(dpr);
    
    // RGB32 has no transparency to start from, so any pixel render() leaves
    // untouched would show uninitialized memory rather than blank canvas.
    frame.fill(m_backgroundColor);
    render(&frame, QPoint(), QRegion(), QWidget::DrawWindowBackground);
    
    QPixmap snapshot = QPixmap::fromImage(std::move(frame));
    // fromImage() may or may not carry the ratio across; callers scale by it.
    snapshot.setDevicePixelRatio(dpr);
    return snapshot;
}

// ===== Undo/Redo System (unified) =====

void DocumentViewport::pushUndoAction(const UndoAction& action)
{
    m_undoStack.push(action);
    trimUndoStack();
    m_redoStack.clear();
    emit undoAvailableChanged(canUndo());
    emit redoAvailableChanged(false);
}

std::set<Document::TileCoord> DocumentViewport::takeOcrDirtyTiles()
{
    std::set<Document::TileCoord> result;
    result.swap(m_ocrDirtyTiles);
    return result;
}

std::set<int> DocumentViewport::takeOcrDirtyPages()
{
    std::set<int> result;
    result.swap(m_ocrDirtyPages);
    return result;
}

void DocumentViewport::pushPageStrokeUndo(int pageIndex, UndoAction::Type type, const VectorStroke& stroke, int layerIndex)
{
    UndoAction action;
    action.type = type;
    action.layerIndex = layerIndex;
    UndoAction::StrokeSegment seg;
    seg.pageIndex = pageIndex;
    seg.stroke = stroke;
    action.segments.append(seg);
    pushUndoAction(action);
    if (!m_document->isEdgeless()) {
        emit pageModified(pageIndex);
        m_ocrDirtyPages.insert(pageIndex);
    }
    emit strokesChanged();
}

void DocumentViewport::pushPageStrokesUndo(int pageIndex, UndoAction::Type type, const QVector<VectorStroke>& strokes, int layerIndex)
{
    UndoAction action;
    action.type = type;
    action.layerIndex = layerIndex;
    for (const auto& s : strokes) {
        UndoAction::StrokeSegment seg;
        seg.pageIndex = pageIndex;
        seg.stroke = s;
        action.segments.append(seg);
    }
    pushUndoAction(action);
    if (!m_document->isEdgeless()) {
        emit pageModified(pageIndex);
        m_ocrDirtyPages.insert(pageIndex);
    }
    emit strokesChanged();
}

void DocumentViewport::clearUndoStacksFrom(int pageIndex)
{
    bool hadUndo = canUndo();
    bool hadRedo = canRedo();
    
    auto referencesPage = [pageIndex](const UndoAction& a) {
        for (const auto& seg : a.segments)
            if (seg.pageIndex >= pageIndex) return true;
        for (const auto& seg : a.removedSegments)
            if (seg.pageIndex >= pageIndex) return true;
        for (const auto& seg : a.addedSegments)
            if (seg.pageIndex >= pageIndex) return true;
        if (a.objectPageIndex >= pageIndex) return true;
        if (a.objectOldPageIndex >= pageIndex) return true;
        if (a.objectNewPageIndex >= pageIndex) return true;
        return false;
    };
    
    QStack<UndoAction> kept;
    for (const auto& a : m_undoStack)
        if (!referencesPage(a)) kept.push(a);
    m_undoStack = kept;
    
    QStack<UndoAction> keptRedo;
    for (const auto& a : m_redoStack)
        if (!referencesPage(a)) keptRedo.push(a);
    m_redoStack = keptRedo;
    
    if (hadUndo && !canUndo()) emit undoAvailableChanged(false);
    if (hadRedo && !canRedo()) emit redoAvailableChanged(false);

    // Pages at/after pageIndex are shifting, so any pending OCR dirty indices in
    // that range now point at the wrong page. Drop them (same reasoning as the
    // undo-stack purge above); the affected pages re-mark themselves dirty on the
    // next edit.
    m_ocrDirtyPages.erase(m_ocrDirtyPages.lower_bound(pageIndex), m_ocrDirtyPages.end());
}

bool DocumentViewport::deletePagesWithUndo(const QList<int>& indices)
{
    if (!m_document || indices.isEmpty()) {
        return false;
    }

    // Collect valid, unique indices.
    QList<int> targets;
    for (int i : indices) {
        if (i >= 0 && i < m_document->pageCount() && !targets.contains(i)) {
            targets.append(i);
        }
    }
    if (targets.isEmpty()) {
        return false;
    }

    // Respect the document's minimum-page guard: never delete every page.
    if (targets.size() >= m_document->pageCount()) {
        return false;
    }

    // Clear any object selection first: removePage() frees the page's objects,
    // and the object selection holds raw pointers into them that would otherwise
    // dangle (crash on the next paint / selection query).
    if (hasSelectedObjects()) {
        m_objectTool->deselectAllObjects();
    }

    // Remove in descending index order so earlier removals don't shift the
    // indices of pages we have yet to remove.
    std::sort(targets.begin(), targets.end(), [](int a, int b) { return a > b; });
    const int minIndex = targets.last();  // smallest index (sorted descending)

    UndoAction action;
    action.type = UndoAction::PageDelete;

    for (int idx : targets) {
        Page* page = m_document->page(idx);  // ensures the page is loaded
        if (!page) {
            continue;
        }
        UndoAction::DeletedPageSnapshot snap;
        snap.index = idx;
        snap.pageJson = page->toJson();
        if (m_document->removePage(idx)) {
            action.deletedPages.append(snap);
        }
    }

    if (action.deletedPages.isEmpty()) {
        return false;
    }

    action.focusPageIndex = qBound(0, minIndex, m_document->pageCount() - 1);

    // Drop now-stale stroke/object undo history for shifted pages, then push the
    // grouped PageDelete on top so one Ctrl+Z restores the whole set. Pushing
    // AFTER the purge prevents the action from clearing itself.
    clearUndoStacksFrom(minIndex);
    pushUndoAction(action);

    return true;
}

bool DocumentViewport::importPagesWithUndo(Document* srcDoc, const QStringList& srcPageUuids, int destIndex)
{
    if (!m_document || !srcDoc || srcPageUuids.isEmpty()) {
        return false;
    }

    PageImportResult result = m_document->importPagesFrom(srcDoc, srcPageUuids, destIndex);
    if (result.insertedPageJson.isEmpty()) {
        return false;
    }

    UndoAction action;
    action.type = UndoAction::PageInsert;
    QSet<QString> retainedSourceIds;
    for (int k = 0; k < result.insertedPageJson.size(); ++k) {
        UndoAction::DeletedPageSnapshot snap;
        snap.index = result.destStartIndex + k;
        snap.pageJson = result.insertedPageJson[k];
        action.deletedPages.append(snap);

        const QString sourceId = snap.pageJson.value(QStringLiteral("pdfSourceId")).toString();
        if (!sourceId.isEmpty()) retainedSourceIds.insert(sourceId);
    }
    for (const QString& sourceId : retainedSourceIds) {
        m_document->retainPdfSourceForUndo(sourceId);
    }

    const int focusIndex = result.destStartIndex >= 0 ? result.destStartIndex : destIndex;
    action.focusPageIndex = qBound(0, focusIndex, m_document->pageCount() - 1);

    clearUndoStacksFrom(focusIndex);
    pushUndoAction(action);

    emit pageStructureChangedByUndo(action.focusPageIndex);
    return true;
}

// ============================================================================
// Layer Management (Phase 5)
// ============================================================================

void DocumentViewport::setEdgelessActiveLayerIndex(int layerIndex)
{
    if (layerIndex < 0) layerIndex = 0;
    m_edgelessActiveLayerIndex = layerIndex;
}

void DocumentViewport::trimUndoStack()
{
    while (m_undoStack.size() > MAX_UNDO_ACTIONS) {
        m_undoStack.remove(0);
    }

    // Count limits alone are unsafe for image history: 100 clipboard 4K
    // snapshots can retain several GiB. Preserve the newest action while
    // evicting older history until recovery payloads fit a platform budget.
    const qint64 imageRecoveryBudget = sizeof(void*) >= 8
        ? 512LL * 1024 * 1024
        : 128LL * 1024 * 1024;
    auto recoveryBytes = [](const UndoAction& action) {
        return static_cast<qint64>(action.objectImageEncodedData.size())
            + (action.objectImageSnapshot.isNull()
                   ? 0
                   : static_cast<qint64>(
                         action.objectImageSnapshot.sizeInBytes()));
    };
    qint64 retainedBytes = 0;
    for (const UndoAction& action : m_undoStack) {
        retainedBytes += recoveryBytes(action);
    }
    while (m_undoStack.size() > 1 && retainedBytes > imageRecoveryBudget) {
        retainedBytes -= recoveryBytes(m_undoStack.first());
        m_undoStack.remove(0);
    }
}

// (undoEdgeless/redoEdgeless/clearEdgelessRedoStack/trimEdgelessUndoStack removed --
//  all undo/redo is now handled by the unified undo() and redo() below)

// ============================================================================
// Unified undo/redo helpers
// ============================================================================

static Page* getContainer(Document* doc, const UndoAction::StrokeSegment& seg, bool create)
{
    if (doc->isEdgeless()) {
        return create
            ? doc->getOrCreateTile(seg.tileCoord.first, seg.tileCoord.second)
            : doc->getTile(seg.tileCoord.first, seg.tileCoord.second);
    }
    return doc->page(seg.pageIndex);
}

/// Layer a segment belongs to: its own when it names one, else the action's.
static int segmentLayerIndex(const UndoAction& action, const UndoAction::StrokeSegment& seg)
{
    return seg.layerIndex >= 0 ? seg.layerIndex : action.layerIndex;
}

/// Segments ordered by ascending draw-order slot (stable, so segments without
/// a slot keep their recorded order). Re-inserting in this order reproduces the
/// layer exactly: each insertion lands at an index no later insertion shifts.
static QVector<UndoAction::StrokeSegment> inDrawOrder(const QVector<UndoAction::StrokeSegment>& segs)
{
    QVector<UndoAction::StrokeSegment> sorted = segs;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const UndoAction::StrokeSegment& a, const UndoAction::StrokeSegment& b) {
                         return a.zIndex < b.zIndex;
                     });
    return sorted;
}

/// Put a stroke back in a layer: at its recorded slot when it has one,
/// otherwise on top (the historical behaviour for other action types).
static void restoreStroke(VectorLayer* layer, const UndoAction::StrokeSegment& seg)
{
    if (seg.zIndex >= 0) {
        layer->insertStroke(seg.zIndex, seg.stroke);
    } else {
        layer->addStroke(seg.stroke);
    }
}

static void markSegDirty(Document* doc, const UndoAction::StrokeSegment& seg)
{
    if (doc->isEdgeless())
        doc->markTileDirty(seg.tileCoord);
    else
        doc->markPageDirty(seg.pageIndex);
}

static void tryRemoveEmptyTile(Document* doc, const UndoAction::StrokeSegment& seg)
{
    if (doc->isEdgeless())
        doc->removeTileIfEmpty(seg.tileCoord.first, seg.tileCoord.second);
}

static Page* getObjContainer(Document* doc, const UndoAction& a, bool create)
{
    if (doc->isEdgeless()) {
        return create
            ? doc->getOrCreateTile(a.objectTileCoord.first, a.objectTileCoord.second)
            : doc->getTile(a.objectTileCoord.first, a.objectTileCoord.second);
    }
    return doc->page(a.objectPageIndex);
}

static void markObjDirty(Document* doc, const UndoAction& a)
{
    if (doc->isEdgeless())
        doc->markTileDirty(a.objectTileCoord);
    else
        doc->markPageDirty(a.objectPageIndex);
}

/**
 * @brief Apply one side of an ObjectRegionChange to its annotation.
 * @param toOld true to restore the pre-Adjust snapshot, false for the new one.
 *
 * Re-ranging moves the region's bounding box, which is the object's position,
 * so in edgeless mode an Adjust can push the annotation into a different tile.
 * That is why this mirrors ObjectTextEdit's extract-and-rehome shape rather
 * than mutating in place: the object has to physically leave its old tile.
 */
static void applyObjectRegionChange(Document* doc, const UndoAction& a, bool toOld)
{
    const HighlightRegion& region = toOld ? a.objectOldRegion : a.objectNewRegion;
    const QPointF& pos = toOld ? a.objectOldPosition : a.objectNewPosition;
    const QSizeF& size = toOld ? a.objectOldSize : a.objectNewSize;
    const QColor& tint = toOld ? a.objectOldIconColor : a.objectNewIconColor;

    auto assign = [](InsertedObject* obj, const HighlightRegion& r,
                     const QPointF& p, const QSizeF& s, const QColor& t) {
        if (auto* link = dynamic_cast<LinkObject*>(obj)) {
            link->region = r;
            link->position = p;
            link->size = s;
            if (t.isValid())
                link->iconColor = t;
        }
    };

    // Tile the object currently sits in is the one it was moved *to* by the
    // direction being reversed, so undo pulls from newTile and redo from oldTile.
    const Document::TileCoord from = toOld ? a.objectNewTile : a.objectOldTile;
    const Document::TileCoord to = toOld ? a.objectOldTile : a.objectNewTile;

    if (doc->isEdgeless() && from != to) {
        Page* source = doc->getTile(from.first, from.second);
        std::unique_ptr<InsertedObject> moved =
            source ? source->extractObject(a.objectId) : nullptr;
        if (!moved)
            return;
        assign(moved.get(), region, pos, size, tint);
        if (Page* target = doc->getOrCreateTile(to.first, to.second)) {
            target->addObject(std::move(moved));
            doc->markTileDirty(to);
            doc->markTileDirty(from);
            // Both tiles' cached outlines are now wrong: the annotation left one
            // and arrived in the other.
            doc->refreshLinkOutlineFor(to);
            doc->refreshLinkOutlineFor(from);
            doc->removeTileIfEmpty(from.first, from.second);
        } else if (source) {
            // Target tile could not be created; roll the object back into its
            // old tile with the state it arrived with rather than dropping it.
            assign(moved.get(),
                   toOld ? a.objectNewRegion : a.objectOldRegion,
                   toOld ? a.objectNewPosition : a.objectOldPosition,
                   toOld ? a.objectNewSize : a.objectOldSize,
                   toOld ? a.objectNewIconColor : a.objectOldIconColor);
            source->addObject(std::move(moved));
        }
        return;
    }

    if (Page* c = getObjContainer(doc, a, false)) {
        assign(c->objectById(a.objectId), region, pos, size, tint);
        markObjDirty(doc, a);
        // Re-ranging can change which annotation is topmost on the container,
        // which is what pageLinkMarkers() reports, so the cache has to follow.
        if (doc->isEdgeless())
            doc->refreshLinkOutlineFor(a.objectTileCoord);
        else if (a.objectPageIndex >= 0)
            doc->refreshLinkOutlineFor(a.objectPageIndex);
    }
}

static QSet<int> collectAffectedPages(const UndoAction& action)
{
    QSet<int> pages;
    for (const auto& s : action.segments) if (s.pageIndex >= 0) pages.insert(s.pageIndex);
    for (const auto& s : action.removedSegments) if (s.pageIndex >= 0) pages.insert(s.pageIndex);
    for (const auto& s : action.addedSegments) if (s.pageIndex >= 0) pages.insert(s.pageIndex);
    if (action.objectPageIndex >= 0) pages.insert(action.objectPageIndex);
    if (action.objectOldPageIndex >= 0) pages.insert(action.objectOldPageIndex);
    if (action.objectNewPageIndex >= 0) pages.insert(action.objectNewPageIndex);
    return pages;
}

void DocumentViewport::undo()
{
    closeTextBoxFormatPopups(true);
    closeLinkObjectBarPopups(true);
    finishTextBoxFormatInteraction(true);
    if (m_inlineEditSession.active)
        commitInlineTextEdit();
    // Land the session's own entry on the stack before popping, so the first
    // Ctrl+Z undoes the adjusting rather than whatever came before it.
    commitHighlightAdjust();
    if (m_undoStack.isEmpty() || !m_document) return;

    UndoAction action = m_undoStack.pop();

    if (action.type == UndoAction::PageDelete) {
        // Restore removed pages in ascending index order (Plan A2).
        QVector<UndoAction::DeletedPageSnapshot> snaps = action.deletedPages;
        std::sort(snaps.begin(), snaps.end(),
                  [](const UndoAction::DeletedPageSnapshot& a,
                     const UndoAction::DeletedPageSnapshot& b) { return a.index < b.index; });
        for (const auto& snap : snaps) {
            m_document->restorePageFromSnapshot(snap.index, snap.pageJson);
        }
        m_redoStack.push(action);
        emit undoAvailableChanged(canUndo());
        emit redoAvailableChanged(canRedo());
        int focus = snaps.isEmpty() ? action.focusPageIndex : snaps.first().index;
        emit pageStructureChangedByUndo(qBound(0, focus, m_document->pageCount() - 1));
        return;
    }

    if (action.type == UndoAction::PageInsert) {
        // Remove imported pages in descending index order (Plan B).
        if (hasSelectedObjects()) {
            m_objectTool->deselectAllObjects();
        }
        QVector<UndoAction::DeletedPageSnapshot> snaps = action.deletedPages;
        std::sort(snaps.begin(), snaps.end(),
                  [](const UndoAction::DeletedPageSnapshot& a,
                     const UndoAction::DeletedPageSnapshot& b) { return a.index > b.index; });
        for (const auto& snap : snaps) {
            m_document->removePage(snap.index);
        }
        m_redoStack.push(action);
        emit undoAvailableChanged(canUndo());
        emit redoAvailableChanged(canRedo());
        emit pageStructureChangedByUndo(qBound(0, action.focusPageIndex, m_document->pageCount() - 1));
        return;
    }

    bool isObjectAction = (action.type == UndoAction::ObjectInsert ||
                           action.type == UndoAction::ObjectDelete ||
                           action.type == UndoAction::ObjectMove ||
                           action.type == UndoAction::ObjectAffinityChange ||
                           action.type == UndoAction::ObjectResize ||
                           action.type == UndoAction::ObjectTextEdit ||
                           action.type == UndoAction::ObjectRegionChange ||
                           action.type == UndoAction::OcrLockChange ||
                           action.type == UndoAction::OcrConvertToTextBox);

    if (isObjectAction) {
        switch (action.type) {
            case UndoAction::OcrConvertToTextBox: {
                revertOcrConversion(action);
                break;
            }
            case UndoAction::ObjectInsert: {
                m_objectTool->deselectObjectById(action.objectId);
                Page* c = getObjContainer(m_document, action, false);
                if (c) {
                    c->removeObject(action.objectId);
                    markObjDirty(m_document, action);
                    if (m_document->isEdgeless())
                        m_document->removeTileIfEmpty(action.objectTileCoord.first,
                                                      action.objectTileCoord.second);
                }
                m_document->recalculateMaxObjectExtent();
                break;
            }
            case UndoAction::ObjectDelete: {
                Page* c = getObjContainer(m_document, action, true);
                if (c) {
                    auto obj = InsertedObject::fromJson(action.objectData);
                    if (obj) {
                        if (dynamic_cast<ImageObject*>(obj.get())
                            && action.objectImageSnapshot.isNull()
                            && action.objectImageEncodedData.isEmpty()) {
                            m_document->flushPendingImageWrites();
                        }
                        const bool assetLoaded = obj->loadAssets(m_document->bundlePath());
                        if (!assetLoaded) {
                            if (auto* image = dynamic_cast<ImageObject*>(obj.get())) {
                                QImage recovery = action.objectImageSnapshot;
                                if (recovery.isNull() && !action.objectImageEncodedData.isEmpty()) {
                                    recovery.loadFromData(action.objectImageEncodedData);
                                }
                                if (!recovery.isNull()) {
                                    image->setSourceImage(recovery,
                                                          action.objectImageEncodedData,
                                                          action.objectImageFormat);
                                }
                            }
                        }
                        m_document->updateMaxObjectExtent(obj.get());
                        c->addObject(std::move(obj));
                        markObjDirty(m_document, action);
                    }
                }
                break;
            }
            case UndoAction::ObjectMove: {
                bool crossContainer = m_document->isEdgeless()
                    ? (action.objectOldTile != action.objectNewTile)
                    : (action.objectOldPageIndex != action.objectNewPageIndex
                       && action.objectOldPageIndex >= 0 && action.objectNewPageIndex >= 0);
                if (crossContainer) {
                    Page* newC = m_document->isEdgeless()
                        ? m_document->getTile(action.objectNewTile.first, action.objectNewTile.second)
                        : m_document->page(action.objectNewPageIndex);
                    if (newC) {
                        auto obj = newC->extractObject(action.objectId);
                        if (obj) {
                            obj->position = action.objectOldPosition;
                            Page* oldC = m_document->isEdgeless()
                                ? m_document->getOrCreateTile(action.objectOldTile.first, action.objectOldTile.second)
                                : m_document->page(action.objectOldPageIndex);
                            if (oldC) {
                                oldC->addObject(std::move(obj));
                                if (m_document->isEdgeless())
                                    m_document->markTileDirty(action.objectOldTile);
                                else
                                    m_document->markPageDirty(action.objectOldPageIndex);
                            }
                            if (m_document->isEdgeless()) {
                                m_document->markTileDirty(action.objectNewTile);
                                m_document->removeTileIfEmpty(action.objectNewTile.first,
                                                              action.objectNewTile.second);
                            } else {
                                m_document->markPageDirty(action.objectNewPageIndex);
                            }
                        }
                    }
                } else {
                    Page* c = getObjContainer(m_document, action, false);
                    if (c) {
                        InsertedObject* obj = c->objectById(action.objectId);
                        if (obj) obj->position = action.objectOldPosition;
                        markObjDirty(m_document, action);
                    }
                }
                break;
            }
            case UndoAction::ObjectAffinityChange: {
                Page* c = getObjContainer(m_document, action, false);
                if (c) {
                    c->updateObjectAffinity(action.objectId, action.objectOldAffinity);
                    markObjDirty(m_document, action);
                }
                break;
            }
            case UndoAction::ObjectResize: {
                Page* c = nullptr;
                const bool crossTile = m_document->isEdgeless()
                    && action.objectOldTile != action.objectNewTile;
                std::unique_ptr<InsertedObject> movedObject;
                Page* sourceTile = nullptr;
                if (crossTile) {
                    sourceTile = m_document->getTile(
                        action.objectNewTile.first,
                        action.objectNewTile.second);
                    if (sourceTile)
                        movedObject =
                            sourceTile->extractObject(action.objectId);
                } else {
                    c = getObjContainer(m_document, action, false);
                }
                InsertedObject* obj = movedObject
                    ? movedObject.get()
                    : (c ? c->objectById(action.objectId) : nullptr);
                if (obj) {
                    if (action.objectHasTextBoxState) {
                        if (auto* textBox =
                                dynamic_cast<TextBoxObject*>(obj)) {
                            textBox->applyState(
                                action.objectOldTextBoxState);
                        }
                    } else {
                        obj->position = action.objectOldPosition;
                        obj->size = action.objectOldSize;
                        obj->rotation = action.objectOldRotation;
                    }
                    if (obj->type() == "image") {
                        if (auto* img = dynamic_cast<ImageObject*>(obj))
                            img->maintainAspectRatio =
                                action.objectOldAspectLock;
                    }
                }
                if (movedObject) {
                    Page* oldTile = m_document->getOrCreateTile(
                        action.objectOldTile.first,
                        action.objectOldTile.second);
                    if (oldTile) {
                        oldTile->addObject(std::move(movedObject));
                        m_document->markTileDirty(action.objectOldTile);
                        m_document->markTileDirty(action.objectNewTile);
                        m_document->removeTileIfEmpty(
                            action.objectNewTile.first,
                            action.objectNewTile.second);
                    } else if (sourceTile) {
                        if (action.objectHasTextBoxState) {
                            if (auto* textBox =
                                    dynamic_cast<TextBoxObject*>(
                                        movedObject.get())) {
                                textBox->applyState(
                                    action.objectNewTextBoxState);
                            }
                        } else {
                            movedObject->position =
                                action.objectNewPosition;
                            movedObject->size = action.objectNewSize;
                            movedObject->rotation =
                                action.objectNewRotation;
                        }
                        sourceTile->addObject(std::move(movedObject));
                    }
                } else if (c) {
                    markObjDirty(m_document, action);
                }
                break;
            }
            case UndoAction::ObjectTextEdit: {
                if (m_document->isEdgeless()
                    && action.objectOldTile != action.objectNewTile) {
                    Page* source = m_document->getTile(
                        action.objectNewTile.first,
                        action.objectNewTile.second);
                    std::unique_ptr<InsertedObject> moved =
                        source ? source->extractObject(action.objectId)
                               : nullptr;
                    if (moved) {
                        if (auto* textBox =
                                dynamic_cast<TextBoxObject*>(moved.get())) {
                            textBox->applyState(
                                action.objectOldTextBoxState);
                        }
                        Page* target = m_document->getOrCreateTile(
                            action.objectOldTile.first,
                            action.objectOldTile.second);
                        if (target) {
                            target->addObject(std::move(moved));
                            m_document->markTileDirty(
                                action.objectOldTile);
                            m_document->markTileDirty(
                                action.objectNewTile);
                            m_document->removeTileIfEmpty(
                                action.objectNewTile.first,
                                action.objectNewTile.second);
                        } else {
                            if (auto* textBox =
                                    dynamic_cast<TextBoxObject*>(
                                        moved.get())) {
                                textBox->applyState(
                                    action.objectNewTextBoxState);
                            }
                            source->addObject(std::move(moved));
                        }
                    }
                } else {
                    Page* c = getObjContainer(
                        m_document, action, false);
                    if (c) {
                        InsertedObject* obj =
                            c->objectById(action.objectId);
                        if (auto* tbox =
                                dynamic_cast<TextBoxObject*>(obj)) {
                            tbox->applyState(
                                action.objectOldTextBoxState);
                        }
                        markObjDirty(m_document, action);
                    }
                }
                break;
            }
            case UndoAction::ObjectRegionChange: {
                applyObjectRegionChange(m_document, action, true);
                m_document->recalculateMaxObjectExtent();
                break;
            }
            case UndoAction::OcrLockChange: {
                if (m_document->isEdgeless()) {
                    for (const auto& coord : m_document->allLoadedTileCoords()) {
                        Page* tile = m_document->getTile(coord.first, coord.second);
                        if (!tile) continue;
                        bool modified = false;
                        for (const auto& oid : action.ocrLockObjectIds) {
                            InsertedObject* obj = tile->objectById(oid);
                            if (auto* ocr = dynamic_cast<OcrTextObject*>(obj)) {
                                ocr->ocrLocked = !action.ocrLockNewState;
                                modified = true;
                            }
                        }
                        if (modified)
                            m_document->markTileDirty(coord);
                    }
                } else {
                    Page* c = m_document->page(action.objectPageIndex);
                    if (c) {
                        for (const auto& oid : action.ocrLockObjectIds) {
                            InsertedObject* obj = c->objectById(oid);
                            if (auto* ocr = dynamic_cast<OcrTextObject*>(obj))
                                ocr->ocrLocked = !action.ocrLockNewState;
                        }
                        m_document->markPageDirty(action.objectPageIndex);
                    }
                }
                break;
            }
            default: break;
        }
    } else if (action.type == UndoAction::TransformSelection
               || action.type == UndoAction::ErasePartial) {
        // ErasePartial carries the same payload as TransformSelection (originals
        // in removedSegments, replacements in addedSegments), so one branch
        // serves both.
        // Remove added strokes
        for (const auto& seg : action.addedSegments) {
            Page* c = getContainer(m_document, seg, false);
            if (!c) continue;
            VectorLayer* layer = c->layer(segmentLayerIndex(action, seg));
            if (layer) layer->removeStroke(seg.stroke.id);
            markSegDirty(m_document, seg);
            tryRemoveEmptyTile(m_document, seg);
        }
        // Restore removed strokes (at their old draw-order slot when recorded)
        for (const auto& seg : inDrawOrder(action.removedSegments)) {
            Page* c = getContainer(m_document, seg, true);
            if (!c) continue;
            const int layerIndex = segmentLayerIndex(action, seg);
            while (c->layerCount() <= layerIndex)
                c->addLayer(QString("Layer %1").arg(c->layerCount() + 1));
            VectorLayer* layer = c->layer(layerIndex);
            if (layer) restoreStroke(layer, seg);
            markSegDirty(m_document, seg);
        }
    } else if (action.type == UndoAction::RecolorStrokes) {
        // In-place restore of each stroke's OLD color (the snapshot in
        // seg.stroke carries the pre-recolor color verbatim, alpha included).
        for (const auto& seg : action.segments) {
            Page* c = getContainer(m_document, seg, /*createIfMissing*/false);
            if (!c) continue;
            VectorLayer* layer = c->layer(action.layerIndex);
            if (!layer) continue;
            QVector<VectorStroke>& strokes = layer->strokes();
            for (VectorStroke& s : strokes) {
                if (s.id == seg.stroke.id) {
                    s.color = seg.stroke.color;
                    break;
                }
            }
            layer->invalidateStrokeCache();
            markSegDirty(m_document, seg);
        }
        // Keep the lasso selection overlay in sync with the layer. The
        // recolor flow intentionally leaves the selection alive (so the user
        // can re-recolor / transform), which means its cached stroke copies
        // and rasterized overlay would otherwise still paint the post-recolor
        // color even after undo restored the underlying layer to OLD colors.
        if (m_lassoTool->hasSelection()) {
            QHash<QString, QColor> oldById;
            oldById.reserve(action.segments.size());
            for (const auto& seg : action.segments)
                oldById.insert(seg.stroke.id, seg.stroke.color);
            m_lassoTool->patchSelectedStrokes([&oldById](VectorStroke& s) {
                auto it = oldById.constFind(s.id);
                if (it == oldById.constEnd()) return false;
                s.color = it.value();
                return true;
            });
        }
    } else {
        for (const auto& seg : action.segments) {
            Page* c = getContainer(m_document, seg,
                                   action.type != UndoAction::AddStroke);
            if (!c) continue;
            const int layerIndex = segmentLayerIndex(action, seg);
            while (c->layerCount() <= layerIndex)
                c->addLayer(QString("Layer %1").arg(c->layerCount() + 1));
            VectorLayer* layer = c->layer(layerIndex);
            if (!layer) continue;

            switch (action.type) {
                case UndoAction::AddStroke:
                    layer->removeStroke(seg.stroke.id);
                    markSegDirty(m_document, seg);
                    tryRemoveEmptyTile(m_document, seg);
                    break;
                case UndoAction::RemoveStroke:
                case UndoAction::RemoveMultiple:
                    layer->addStroke(seg.stroke);
                    markSegDirty(m_document, seg);
                    break;
                default: break;
            }
        }
    }

    // Auto-navigate if the action's page differs from current view (paged mode)
    if (!m_document->isEdgeless()) {
        int actionPage = -1;
        if (!action.segments.isEmpty())
            actionPage = action.segments.first().pageIndex;
        else if (!action.removedSegments.isEmpty())
            actionPage = action.removedSegments.first().pageIndex;
        else if (action.objectPageIndex >= 0)
            actionPage = action.objectPageIndex;
        else if (action.objectOldPageIndex >= 0)
            actionPage = action.objectOldPageIndex;
        if (actionPage >= 0 && !visiblePages().contains(actionPage))
            scrollToPage(actionPage);
    }

    m_redoStack.push(action);
    emit undoAvailableChanged(canUndo());
    emit redoAvailableChanged(canRedo());
    emit documentModified();
    if (UndoAction::affectsTextLayout(action.type)) {
        emit textBoxLayoutCommitted();
    }
    if (action.type == UndoAction::ObjectInsert || action.type == UndoAction::ObjectDelete) {
        // Phase M.9: refresh the single container this action touches.
        if (m_document->isEdgeless()) {
            m_document->refreshLinkOutlineFor(action.objectTileCoord);
        } else if (action.objectPageIndex >= 0) {
            m_document->refreshLinkOutlineFor(action.objectPageIndex);
        }
        emit linkObjectListMayHaveChanged();
    }
    if (action.type == UndoAction::AddStroke || action.type == UndoAction::RemoveStroke ||
        action.type == UndoAction::RemoveMultiple || action.type == UndoAction::TransformSelection ||
        action.type == UndoAction::ErasePartial ||
        action.type == UndoAction::RecolorStrokes) {
        // RecolorStrokes leaves the stroke set unchanged (only colours move),
        // so it gets the strokesChanged repaint but skips OCR dirty-marking
        // (text content is unaffected by colour).
        if (action.type != UndoAction::RecolorStrokes) {
            markOcrDirtyTiles(action);
            if (!m_document->isEdgeless())
                for (int p : collectAffectedPages(action)) m_ocrDirtyPages.insert(p);
        }
        emit strokesChanged();
    }
    if (!m_document->isEdgeless())
        for (int p : collectAffectedPages(action)) emit pageModified(p);
    update();
}

void DocumentViewport::redo()
{
    closeTextBoxFormatPopups(true);
    closeLinkObjectBarPopups(true);
    finishTextBoxFormatInteraction(true);
    if (m_inlineEditSession.active)
        commitInlineTextEdit();
    // Committing pushes onto the undo stack, which clears the redo stack, so an
    // active session makes this redo a no-op by design.
    commitHighlightAdjust();
    if (m_redoStack.isEmpty() || !m_document) return;

    UndoAction action = m_redoStack.pop();

    if (action.type == UndoAction::PageDelete) {
        // Re-remove pages in descending index order (Plan A2).
        QVector<UndoAction::DeletedPageSnapshot> snaps = action.deletedPages;
        std::sort(snaps.begin(), snaps.end(),
                  [](const UndoAction::DeletedPageSnapshot& a,
                     const UndoAction::DeletedPageSnapshot& b) { return a.index > b.index; });
        for (const auto& snap : snaps) {
            m_document->removePage(snap.index);
        }
        m_undoStack.push(action);
        emit undoAvailableChanged(canUndo());
        emit redoAvailableChanged(canRedo());
        emit pageStructureChangedByUndo(qBound(0, action.focusPageIndex, m_document->pageCount() - 1));
        return;
    }

    if (action.type == UndoAction::PageInsert) {
        // Re-insert imported pages in ascending index order (Plan B).
        QVector<UndoAction::DeletedPageSnapshot> snaps = action.deletedPages;
        std::sort(snaps.begin(), snaps.end(),
                  [](const UndoAction::DeletedPageSnapshot& a,
                     const UndoAction::DeletedPageSnapshot& b) { return a.index < b.index; });
        for (const auto& snap : snaps) {
            m_document->restorePageFromSnapshot(snap.index, snap.pageJson);
        }
        m_undoStack.push(action);
        emit undoAvailableChanged(canUndo());
        emit redoAvailableChanged(canRedo());
        int focus = snaps.isEmpty() ? action.focusPageIndex : snaps.first().index;
        emit pageStructureChangedByUndo(qBound(0, focus, m_document->pageCount() - 1));
        return;
    }

    bool isObjectAction = (action.type == UndoAction::ObjectInsert ||
                           action.type == UndoAction::ObjectDelete ||
                           action.type == UndoAction::ObjectMove ||
                           action.type == UndoAction::ObjectAffinityChange ||
                           action.type == UndoAction::ObjectResize ||
                           action.type == UndoAction::ObjectTextEdit ||
                           action.type == UndoAction::ObjectRegionChange ||
                           action.type == UndoAction::OcrLockChange ||
                           action.type == UndoAction::OcrConvertToTextBox);

    if (isObjectAction) {
        switch (action.type) {
            case UndoAction::OcrConvertToTextBox: {
                applyOcrConversion(action);
                break;
            }
            case UndoAction::ObjectInsert: {
                Page* c = getObjContainer(m_document, action, true);
                if (c) {
                    auto obj = InsertedObject::fromJson(action.objectData);
                    if (obj) {
                        if (dynamic_cast<ImageObject*>(obj.get())
                            && action.objectImageSnapshot.isNull()
                            && action.objectImageEncodedData.isEmpty()) {
                            m_document->flushPendingImageWrites();
                        }
                        const bool assetLoaded = obj->loadAssets(m_document->bundlePath());
                        if (!assetLoaded) {
                            if (auto* image = dynamic_cast<ImageObject*>(obj.get())) {
                                QImage recovery = action.objectImageSnapshot;
                                if (recovery.isNull() && !action.objectImageEncodedData.isEmpty()) {
                                    recovery.loadFromData(action.objectImageEncodedData);
                                }
                                if (!recovery.isNull()) {
                                    image->setSourceImage(recovery,
                                                          action.objectImageEncodedData,
                                                          action.objectImageFormat);
                                }
                            }
                        }
                        m_document->updateMaxObjectExtent(obj.get());
                        c->addObject(std::move(obj));
                        markObjDirty(m_document, action);
                    }
                }
                break;
            }
            case UndoAction::ObjectDelete: {
                m_objectTool->deselectObjectById(action.objectId);
                if (m_objectTool->hoveredObject() && m_objectTool->hoveredObject()->id == action.objectId) {
                    m_objectTool->clearHover();
                }
                Page* c = getObjContainer(m_document, action, false);
                if (c) {
                    c->removeObject(action.objectId);
                    markObjDirty(m_document, action);
                    if (m_document->isEdgeless())
                        m_document->removeTileIfEmpty(action.objectTileCoord.first,
                                                      action.objectTileCoord.second);
                }
                m_document->recalculateMaxObjectExtent();
                break;
            }
            case UndoAction::ObjectMove: {
                bool crossContainer = m_document->isEdgeless()
                    ? (action.objectOldTile != action.objectNewTile)
                    : (action.objectOldPageIndex != action.objectNewPageIndex
                       && action.objectOldPageIndex >= 0 && action.objectNewPageIndex >= 0);
                if (crossContainer) {
                    Page* oldC = m_document->isEdgeless()
                        ? m_document->getTile(action.objectOldTile.first, action.objectOldTile.second)
                        : m_document->page(action.objectOldPageIndex);
                    if (oldC) {
                        auto obj = oldC->extractObject(action.objectId);
                        if (obj) {
                            obj->position = action.objectNewPosition;
                            Page* newC = m_document->isEdgeless()
                                ? m_document->getOrCreateTile(action.objectNewTile.first, action.objectNewTile.second)
                                : m_document->page(action.objectNewPageIndex);
                            if (newC) {
                                newC->addObject(std::move(obj));
                                if (m_document->isEdgeless())
                                    m_document->markTileDirty(action.objectNewTile);
                                else
                                    m_document->markPageDirty(action.objectNewPageIndex);
                            }
                            if (m_document->isEdgeless()) {
                                m_document->markTileDirty(action.objectOldTile);
                                m_document->removeTileIfEmpty(action.objectOldTile.first,
                                                              action.objectOldTile.second);
                            } else {
                                m_document->markPageDirty(action.objectOldPageIndex);
                            }
                        }
                    }
                } else {
                    Page* c = getObjContainer(m_document, action, false);
                    if (c) {
                        InsertedObject* obj = c->objectById(action.objectId);
                        if (obj) obj->position = action.objectNewPosition;
                        markObjDirty(m_document, action);
                    }
                }
                break;
            }
            case UndoAction::ObjectAffinityChange: {
                Page* c = getObjContainer(m_document, action, false);
                if (c) {
                    c->updateObjectAffinity(action.objectId, action.objectNewAffinity);
                    markObjDirty(m_document, action);
                }
                break;
            }
            case UndoAction::ObjectResize: {
                Page* c = nullptr;
                const bool crossTile = m_document->isEdgeless()
                    && action.objectOldTile != action.objectNewTile;
                std::unique_ptr<InsertedObject> movedObject;
                Page* sourceTile = nullptr;
                if (crossTile) {
                    sourceTile = m_document->getTile(
                        action.objectOldTile.first,
                        action.objectOldTile.second);
                    if (sourceTile)
                        movedObject =
                            sourceTile->extractObject(action.objectId);
                } else {
                    c = getObjContainer(m_document, action, false);
                }
                InsertedObject* obj = movedObject
                    ? movedObject.get()
                    : (c ? c->objectById(action.objectId) : nullptr);
                if (obj) {
                    if (action.objectHasTextBoxState) {
                        if (auto* textBox =
                                dynamic_cast<TextBoxObject*>(obj)) {
                            textBox->applyState(
                                action.objectNewTextBoxState);
                        }
                    } else {
                        obj->position = action.objectNewPosition;
                        obj->size = action.objectNewSize;
                        obj->rotation = action.objectNewRotation;
                    }
                    if (obj->type() == "image") {
                        if (auto* img = dynamic_cast<ImageObject*>(obj))
                            img->maintainAspectRatio =
                                action.objectNewAspectLock;
                    }
                }
                if (movedObject) {
                    Page* newTile = m_document->getOrCreateTile(
                        action.objectNewTile.first,
                        action.objectNewTile.second);
                    if (newTile) {
                        newTile->addObject(std::move(movedObject));
                        m_document->markTileDirty(action.objectOldTile);
                        m_document->markTileDirty(action.objectNewTile);
                        m_document->removeTileIfEmpty(
                            action.objectOldTile.first,
                            action.objectOldTile.second);
                    } else if (sourceTile) {
                        if (action.objectHasTextBoxState) {
                            if (auto* textBox =
                                    dynamic_cast<TextBoxObject*>(
                                        movedObject.get())) {
                                textBox->applyState(
                                    action.objectOldTextBoxState);
                            }
                        } else {
                            movedObject->position =
                                action.objectOldPosition;
                            movedObject->size = action.objectOldSize;
                            movedObject->rotation =
                                action.objectOldRotation;
                        }
                        sourceTile->addObject(std::move(movedObject));
                    }
                } else if (c) {
                    markObjDirty(m_document, action);
                }
                break;
            }
            case UndoAction::ObjectTextEdit: {
                if (m_document->isEdgeless()
                    && action.objectOldTile != action.objectNewTile) {
                    Page* source = m_document->getTile(
                        action.objectOldTile.first,
                        action.objectOldTile.second);
                    std::unique_ptr<InsertedObject> moved =
                        source ? source->extractObject(action.objectId)
                               : nullptr;
                    if (moved) {
                        if (auto* textBox =
                                dynamic_cast<TextBoxObject*>(moved.get())) {
                            textBox->applyState(
                                action.objectNewTextBoxState);
                        }
                        Page* target = m_document->getOrCreateTile(
                            action.objectNewTile.first,
                            action.objectNewTile.second);
                        if (target) {
                            target->addObject(std::move(moved));
                            m_document->markTileDirty(
                                action.objectOldTile);
                            m_document->markTileDirty(
                                action.objectNewTile);
                            m_document->removeTileIfEmpty(
                                action.objectOldTile.first,
                                action.objectOldTile.second);
                        } else {
                            if (auto* textBox =
                                    dynamic_cast<TextBoxObject*>(
                                        moved.get())) {
                                textBox->applyState(
                                    action.objectOldTextBoxState);
                            }
                            source->addObject(std::move(moved));
                        }
                    }
                } else {
                    Page* c = getObjContainer(
                        m_document, action, false);
                    if (c) {
                        InsertedObject* obj =
                            c->objectById(action.objectId);
                        if (auto* tbox =
                                dynamic_cast<TextBoxObject*>(obj)) {
                            tbox->applyState(
                                action.objectNewTextBoxState);
                        }
                        markObjDirty(m_document, action);
                    }
                }
                break;
            }
            case UndoAction::ObjectRegionChange: {
                applyObjectRegionChange(m_document, action, false);
                m_document->recalculateMaxObjectExtent();
                break;
            }
            case UndoAction::OcrLockChange: {
                if (m_document->isEdgeless()) {
                    for (const auto& coord : m_document->allLoadedTileCoords()) {
                        Page* tile = m_document->getTile(coord.first, coord.second);
                        if (!tile) continue;
                        bool modified = false;
                        for (const auto& oid : action.ocrLockObjectIds) {
                            InsertedObject* obj = tile->objectById(oid);
                            if (auto* ocr = dynamic_cast<OcrTextObject*>(obj)) {
                                ocr->ocrLocked = action.ocrLockNewState;
                                modified = true;
                            }
                        }
                        if (modified)
                            m_document->markTileDirty(coord);
                    }
                } else {
                    Page* c = m_document->page(action.objectPageIndex);
                    if (c) {
                        for (const auto& oid : action.ocrLockObjectIds) {
                            InsertedObject* obj = c->objectById(oid);
                            if (auto* ocr = dynamic_cast<OcrTextObject*>(obj))
                                ocr->ocrLocked = action.ocrLockNewState;
                        }
                        m_document->markPageDirty(action.objectPageIndex);
                    }
                }
                break;
            }
            default: break;
        }
    } else if (action.type == UndoAction::TransformSelection
               || action.type == UndoAction::ErasePartial) {
        // Same payload as TransformSelection; see the undo branch.
        // Remove original strokes (redo the remove)
        for (const auto& seg : action.removedSegments) {
            Page* c = getContainer(m_document, seg, false);
            if (!c) continue;
            VectorLayer* layer = c->layer(segmentLayerIndex(action, seg));
            if (layer) layer->removeStroke(seg.stroke.id);
            markSegDirty(m_document, seg);
            tryRemoveEmptyTile(m_document, seg);
        }
        // Add transformed strokes (redo the add), at their recorded slot if any
        for (const auto& seg : inDrawOrder(action.addedSegments)) {
            Page* c = getContainer(m_document, seg, true);
            if (!c) continue;
            const int layerIndex = segmentLayerIndex(action, seg);
            while (c->layerCount() <= layerIndex)
                c->addLayer(QString("Layer %1").arg(c->layerCount() + 1));
            VectorLayer* layer = c->layer(layerIndex);
            if (layer) restoreStroke(layer, seg);
            markSegDirty(m_document, seg);
        }
    } else if (action.type == UndoAction::RecolorStrokes) {
        // In-place re-apply of the stored target color, preserving each
        // stroke's existing alpha (matches recolorLassoSelection's policy).
        QSet<QString> actionIds;
        actionIds.reserve(action.segments.size());
        for (const auto& seg : action.segments) {
            actionIds.insert(seg.stroke.id);
            Page* c = getContainer(m_document, seg, /*createIfMissing*/false);
            if (!c) continue;
            VectorLayer* layer = c->layer(action.layerIndex);
            if (!layer) continue;
            QVector<VectorStroke>& strokes = layer->strokes();
            for (VectorStroke& s : strokes) {
                if (s.id == seg.stroke.id) {
                    QColor cnew = action.recolorNewColor;
                    cnew.setAlpha(s.color.alpha());
                    s.color = cnew;
                    break;
                }
            }
            layer->invalidateStrokeCache();
            markSegDirty(m_document, seg);
        }
        // Mirror the layer patch into the lasso selection overlay (see undo()
        // for the full rationale). Single colour source here, alpha kept per-
        // stroke to preserve marker / highlighter opacity.
        if (m_lassoTool->hasSelection()) {
            m_lassoTool->patchSelectedStrokes([&](VectorStroke& s) {
                if (!actionIds.contains(s.id)) return false;
                QColor cnew = action.recolorNewColor;
                cnew.setAlpha(s.color.alpha());
                s.color = cnew;
                return true;
            });
        }
    } else {
        for (const auto& seg : action.segments) {
            Page* c = getContainer(m_document, seg,
                                   action.type == UndoAction::AddStroke);
            if (!c) continue;
            const int layerIndex = segmentLayerIndex(action, seg);
            while (c->layerCount() <= layerIndex)
                c->addLayer(QString("Layer %1").arg(c->layerCount() + 1));
            VectorLayer* layer = c->layer(layerIndex);
            if (!layer) continue;

            switch (action.type) {
                case UndoAction::AddStroke:
                    layer->addStroke(seg.stroke);
                    markSegDirty(m_document, seg);
                    break;
                case UndoAction::RemoveStroke:
                case UndoAction::RemoveMultiple:
                    layer->removeStroke(seg.stroke.id);
                    markSegDirty(m_document, seg);
                    tryRemoveEmptyTile(m_document, seg);
                    break;
                default: break;
            }
        }
    }

    // Auto-navigate if the action's page differs from current view (paged mode)
    if (!m_document->isEdgeless()) {
        int actionPage = -1;
        if (!action.segments.isEmpty())
            actionPage = action.segments.first().pageIndex;
        else if (!action.addedSegments.isEmpty())
            actionPage = action.addedSegments.first().pageIndex;
        else if (action.objectPageIndex >= 0)
            actionPage = action.objectPageIndex;
        else if (action.objectNewPageIndex >= 0)
            actionPage = action.objectNewPageIndex;
        if (actionPage >= 0 && !visiblePages().contains(actionPage))
            scrollToPage(actionPage);
    }

    m_undoStack.push(action);
    emit undoAvailableChanged(canUndo());
    emit redoAvailableChanged(canRedo());
    emit documentModified();
    if (UndoAction::affectsTextLayout(action.type)) {
        emit textBoxLayoutCommitted();
    }
    if (action.type == UndoAction::ObjectInsert || action.type == UndoAction::ObjectDelete) {
        // Phase M.9: refresh the single container this action touches.
        if (m_document->isEdgeless()) {
            m_document->refreshLinkOutlineFor(action.objectTileCoord);
        } else if (action.objectPageIndex >= 0) {
            m_document->refreshLinkOutlineFor(action.objectPageIndex);
        }
        emit linkObjectListMayHaveChanged();
    }
    if (action.type == UndoAction::AddStroke || action.type == UndoAction::RemoveStroke ||
        action.type == UndoAction::RemoveMultiple || action.type == UndoAction::TransformSelection ||
        action.type == UndoAction::ErasePartial ||
        action.type == UndoAction::RecolorStrokes) {
        // RecolorStrokes leaves the stroke set unchanged (only colours move),
        // so it gets the strokesChanged repaint but skips OCR dirty-marking
        // (text content is unaffected by colour).
        if (action.type != UndoAction::RecolorStrokes) {
            markOcrDirtyTiles(action);
            if (!m_document->isEdgeless())
                for (int p : collectAffectedPages(action)) m_ocrDirtyPages.insert(p);
        }
        emit strokesChanged();
    }
    if (!m_document->isEdgeless())
        for (int p : collectAffectedPages(action)) emit pageModified(p);
    update();
}

bool DocumentViewport::canUndo() const
{
    return !m_undoStack.isEmpty();
}

bool DocumentViewport::canRedo() const
{
    return !m_redoStack.isEmpty();
}

// ===== Object Undo Helpers (unified) =====

void DocumentViewport::pushObjectInsertUndo(InsertedObject* obj, int pageIndex,
                                            Document::TileCoord tileCoord)
{
    if (!obj) return;

    UndoAction action;
    action.type = UndoAction::ObjectInsert;
    if (auto* image = dynamic_cast<ImageObject*>(obj)) {
        action.objectData = image->toJsonWithoutRecoveryData();
        action.objectImageEncodedData = image->encodedAssetData();
        action.objectImageFormat = image->assetFormat();
        if (action.objectImageEncodedData.isEmpty()) {
            action.objectImageSnapshot = image->pixmap().toImage();
        }
    } else {
        action.objectData = obj->toJson();
    }
    action.objectId = obj->id;
    if (m_document && m_document->isEdgeless()) {
        action.objectTileCoord = tileCoord;
    } else {
        action.objectPageIndex = (pageIndex >= 0) ? pageIndex : m_currentPageIndex;
    }
    pushUndoAction(action);
}

void DocumentViewport::pushObjectTextEditUndo(
    TextBoxObject* obj, const TextBoxState& oldState,
    const TextBoxState& newState, int pageIndex,
    Document::TileCoord oldTile, Document::TileCoord newTile)
{
    if (!obj)
        return;

    UndoAction action;
    action.type = UndoAction::ObjectTextEdit;
    action.objectId = obj->id;
    action.objectData = obj->toJson();
    action.objectHasTextBoxState = true;
    action.objectOldTextBoxState = oldState;
    action.objectNewTextBoxState = newState;
    action.objectPageIndex = pageIndex;
    action.objectOldTile = oldTile;
    action.objectNewTile = newTile;
    action.objectTileCoord = newTile;
    pushUndoAction(action);
}

void DocumentViewport::pushObjectRegionChangeUndo(
    LinkObject* obj,
    const HighlightRegion& oldRegion, const QPointF& oldPosition,
    const QSizeF& oldSize, const QColor& oldIconColor, int pageIndex,
    Document::TileCoord oldTile, Document::TileCoord newTile)
{
    if (!obj)
        return;

    UndoAction action;
    action.type = UndoAction::ObjectRegionChange;
    action.objectId = obj->id;
    action.objectOldRegion = oldRegion;
    action.objectNewRegion = obj->region;
    action.objectOldIconColor = oldIconColor;
    action.objectNewIconColor = obj->iconColor;
    action.objectOldPosition = oldPosition;
    action.objectNewPosition = obj->position;
    action.objectOldSize = oldSize;
    action.objectNewSize = obj->size;
    action.objectPageIndex = pageIndex;
    action.objectOldTile = oldTile;
    action.objectNewTile = newTile;
    action.objectTileCoord = newTile;
    pushUndoAction(action);
}

void DocumentViewport::pushOcrLockUndo(const QVector<QString>& objectIds, bool newState)
{
    if (objectIds.isEmpty()) return;

    UndoAction action;
    action.type = UndoAction::OcrLockChange;
    action.ocrLockObjectIds = objectIds;
    action.ocrLockNewState = newState;
    if (m_document && m_document->isEdgeless()) {
        if (const ObjectLocator::Location located = m_objectLocator.locate(objectIds.first())) {
            action.objectTileCoord = located.tile;
        }
    } else {
        action.objectPageIndex = m_currentPageIndex;
    }
    pushUndoAction(action);
    emit documentModified();
}

// -----------------------------------------------------------------------------
// findPageContainingObject - Phase O3.5.3
// Helper to find the Page (or tile) containing a given object.
// -----------------------------------------------------------------------------
Page* DocumentViewport::findPageContainingObject(InsertedObject* obj, Document::TileCoord* outTileCoord)
{
    if (!m_document || !obj) return nullptr;
    
    if (m_document->isEdgeless()) {
        const ObjectLocator::Location located = m_objectLocator.locate(obj->id);
        if (located && outTileCoord) *outTileCoord = located.tile;
        return located.container;
    } else {
        // Paged mode: object should be on current page
        if (outTileCoord) *outTileCoord = {0, 0};
        return m_document->page(m_currentPageIndex);
    }
}

// -----------------------------------------------------------------------------
// markLinkContainerDirtyAndRefreshOutline
// Centralised dirty-mark + outline-cache-refresh used by every code path that
// mutates a LinkObject's markdown slots. Keeping this in one helper prevents
// the "(missing note)" sidebar drift that previously occurred when one path
// (clearLinkSlot) forgot to refresh the outline cache after the others did.
// -----------------------------------------------------------------------------
void DocumentViewport::markLinkContainerDirtyAndRefreshOutline(LinkObject* link)
{
    if (!link || !m_document) return;

    Document::TileCoord tileCoord{};
    Page* page = findPageContainingObject(link, &tileCoord);
    if (!page) return;

    if (m_document->isEdgeless()) {
        markLinkContainerDirty(0, tileCoord);
    } else {
        // Use cached UUID→index lookup (O(1) from Phase C.0.2)
        markLinkContainerDirty(m_document->pageIndexByUuid(page->uuid), tileCoord);
    }
}

void DocumentViewport::markLinkContainerDirty(int pageIndex,
                                              Document::TileCoord tileCoord)
{
    if (!m_document) return;

    if (m_document->isEdgeless()) {
        m_document->markTileDirty(tileCoord);
        m_document->refreshLinkOutlineFor(tileCoord);
    } else if (pageIndex >= 0) {
        m_document->markPageDirty(pageIndex);
        m_document->refreshLinkOutlineFor(pageIndex);
    }
}

// ===== Performance Instrumentation =====

void DocumentViewport::startBenchmark()
{
    m_perf.setEnabled(true);
}

void DocumentViewport::stopBenchmark()
{
    m_perf.setEnabled(false);
}

#ifdef SPEEDYNOTE_BENCH
bool DocumentViewport::benchmarkPdfVisibleReady() const
{
    // R2 tiles: a visible PDF page is final once its plan is complete (every
    // visible exact tile resident, or the base image final when zoomed out).
    // Lookup only: RequestPolicy::None never queues work.
    if (!m_document) {
        return false;
    }
    for (int pageIndex : visiblePages()) {
        const Page* page = m_document->page(pageIndex);
        PdfPageRef ref;
        qreal scale = 0.0;
        qreal deviceScale = 0.0;
        QRectF visible;
        if (!pdfPlanInputs(page, pageIndex, &ref, &scale, &visible, &deviceScale)) {
            if (ref.pending) {
                return false;  // its size is still being read
            }
            continue;  // no PDF on this page
        }
        if (!PdfTileCache::instance().planPage(pdfRequesterId(), ref, scale, pdfTileStyle(),
                                                visible, PdfTileCache::RequestPolicy::None)
                 .complete) {
            return false;
        }
    }
    return true;
}

namespace {
qint64 benchNowNs()
{
    static QElapsedTimer clock;
    if (!clock.isValid()) {
        clock.start();
    }
    return clock.nsecsElapsed();
}
} // namespace

void DocumentViewport::benchNotePdfCoverage(int pageIndex, const PdfTileCache::DrawPlan& plan,
                                            int policy, qreal scaleOverBase)
{
    const bool covered = !plan.base.isNull() || plan.complete;
    const bool anyDrawn = !plan.base.isNull() || !plan.exact.isEmpty() || !plan.placeholders.isEmpty();
    const qint64 now = benchNowNs();
    auto it = m_benchBlankOpen.find(pageIndex);
    if (covered) {
        if (it != m_benchBlankOpen.end()) {
            BlankEpisode e = it.value();
            e.ms = (now - e.startNs) / 1.0e6;
            e.endedByBase = !plan.base.isNull();
            m_benchBlankDone.append(e);
            m_benchBlankOpen.erase(it);
        }
        return;
    }
    if (it == m_benchBlankOpen.end()) {
        BlankEpisode e;
        e.startNs = now;
        e.page = pageIndex;
        e.zoom = m_camera.zoom();
        e.scaleOverBase = scaleOverBase;
        e.policy = policy;
        e.tag = m_benchTag;
        const PdfTileCache::Stats st = PdfTileCache::instance().stats();
        e.queued = st.queued;
        e.inFlight = st.inFlight;
        it = m_benchBlankOpen.insert(pageIndex, e);
    }
    if (anyDrawn && it->firstContentMs < 0.0) {
        it->firstContentMs = (now - it->startNs) / 1.0e6;
    }
    it->cells = plan.exact.size() + plan.missing.size();
    it->exactAtEnd = plan.exact.size();
}

DocumentViewport::BlankEpisodes DocumentViewport::benchmarkTakeBlankEpisodes()
{
    BlankEpisodes result;
    result.finished = std::exchange(m_benchBlankDone, {});
    for (const BlankEpisode& e : result.finished) {
        result.finishedMs.append(e.ms);
    }
    const qint64 now = benchNowNs();
    for (auto it = m_benchBlankOpen.cbegin(); it != m_benchBlankOpen.cend(); ++it) {
        result.openMs.append((now - it->startNs) / 1.0e6);
    }
    m_benchBlankOpen.clear();
    return result;
}
#endif

int DocumentViewport::getPaintRate() const
{
    return m_perf.stats(ViewportPerfMonitor::Bucket::All).frames;
}

DocumentViewport::PerfContext DocumentViewport::perfContext() const
{
    PerfContext ctx;
    
    const qreal dpr = devicePixelRatioF();
    ctx.viewportLogical = size();
    ctx.viewportPhysical = QSize(qRound(width() * dpr), qRound(height() * dpr));
    ctx.devicePixelRatio = dpr;
    
    if (const QScreen* s = screen()) {
        ctx.screenRefreshRate = s->refreshRate();
    }
    
    ctx.strokeCacheTier = QStringLiteral("n/a");
    if (!m_document) {
        return ctx;
    }
    
    // Reproduce the tier the scene build would pick for the content
    // the user is currently looking at.
    QSizeF tileSize;
    QPointF tileOrigin;
    bool haveTile = false;
    
    if (m_document->isEdgeless()) {
        const int tilePx = Document::EDGELESS_TILE_SIZE;
        const QPointF center = visibleRect().center();
        tileOrigin = QPointF(std::floor(center.x() / tilePx) * tilePx,
                             std::floor(center.y() / tilePx) * tilePx);
        tileSize = QSizeF(tilePx, tilePx);
        haveTile = true;
    } else if (Page* page = m_document->page(currentPageIndex())) {
        tileOrigin = pagePosition(currentPageIndex());
        tileSize = page->size;
        haveTile = true;
    }
    
    if (haveTile) {
        switch (chooseRenderTier(tileSize, visibleRect().translated(-tileOrigin), nullptr)) {
        case VectorLayer::RenderTier::Capped:
            ctx.strokeCacheTier = QStringLiteral("Capped");
            break;
        case VectorLayer::RenderTier::Focus:
            ctx.strokeCacheTier = QStringLiteral("Focus");
            break;
        case VectorLayer::RenderTier::Direct:
            ctx.strokeCacheTier = QStringLiteral("Direct");
            break;
        }
    }
    
    return ctx;
}

// ===== Rendering Helpers (Task 1.3.3) =====

VectorLayer::RenderTier
DocumentViewport::chooseRenderTier(const QSizeF& tileSize,
                                   const QRectF& tileLocalViewport,
                                   QRectF* outFocusRect) const
{
    using Tier = VectorLayer::RenderTier;
    // Effective scale = how many physical screen pixels one logical unit
    // produces. The capped pixmap cache hits the divisor when the long
    // side at this scale exceeds MAX_STROKE_CACHE_DIM.
    const qreal effScale = m_camera.zoom() * devicePixelRatioF();
    const qreal pageMaxDim = qMax(tileSize.width(), tileSize.height());
    const bool wouldBeBlurred =
        effScale * pageMaxDim > VectorLayer::MAX_STROKE_CACHE_DIM;

    const QRectF tileBounds(QPointF(0, 0), tileSize);
    // If the cap would not kick in at the current zoom, the legacy capped
    // pixmap is sharp and small; nothing to gain from the focus cache.
    // If the tile is entirely off-screen, the user can't see the blur, so
    // keep the capped cache (also: focus rect would be empty here).
    if (!wouldBeBlurred || !tileLocalViewport.intersects(tileBounds)) {
        return Tier::Capped;
    }

    if (outFocusRect) {
        *outFocusRect = tileLocalViewport.intersected(tileBounds);
    }
    return m_focusCacheSuspended ? Tier::Direct : Tier::Focus;
}

qreal DocumentViewport::minZoomForEdgeless() const
{
    // ========== EDGELESS MIN ZOOM CALCULATION ==========
    // With 1024x1024 tiles, a 1920x1080 viewport can show up to:
    //   - Best case (aligned): 2x2 = 4 tiles
    //   - Worst case (straddling): 3x3 = 9 tiles
    //
    // This limit prevents zooming out so far that too many tiles are visible.
    // We allow ~2 tiles worth of document space per viewport dimension.
    // At worst case (pan straddling tile boundaries), this means up to 9 tiles.
    //
    // Memory: 9 tiles × ~4MB each = ~36MB stroke cache at zoom 1.0, DPR 1.0
    
    constexpr qreal maxVisibleSize = 2.0 * Document::EDGELESS_TILE_SIZE;  // 2048
    
    // Use logical pixels (Qt handles DPI automatically)
    qreal minZoomX = static_cast<qreal>(width()) / maxVisibleSize;
    qreal minZoomY = static_cast<qreal>(height()) / maxVisibleSize;
    
    // Take the larger (more restrictive) value, with 10% floor
    return qMax(qMax(minZoomX, minZoomY), 0.1);
}


// ===== Private Methods =====

void DocumentViewport::clampPanOffset()
{
    m_camera.clampPan();
}

void DocumentViewport::updateCurrentPageIndex()
{
    if (!m_document || m_document->pageCount() == 0) {
        m_currentPageIndex = 0;
        return;
    }
    
    // For edgeless documents, always page 0
    if (m_document->isEdgeless()) {
        m_currentPageIndex = 0;
        return;
    }
    
    int oldIndex = m_currentPageIndex;
    
    // The page under the viewport centre, else the nearest one
    m_currentPageIndex = m_camera.currentPageForView();
    
    if (m_currentPageIndex != oldIndex) {
        emit currentPageChanged(m_currentPageIndex);
        // Undo/redo availability may change when page changes
        emit undoAvailableChanged(canUndo());
        emit redoAvailableChanged(canRedo());
        
        // Update cursor if Highlighter tool is active (may toggle enabled/disabled)
        if (m_currentTool == ToolType::Highlighter) {
            updateHighlighterCursor();
        }
    }
}

void DocumentViewport::emitScrollFractions()
{
    const ScrollFractions fractions = m_camera.scrollFractions();
    emit horizontalScrollChanged(fractions.horizontal);
    emit verticalScrollChanged(fractions.vertical);
}

// ===== Pen settings (R1 Phase 4: owned by PenController) =====

QColor DocumentViewport::penColor() const { return m_penTool->penColor(); }
qreal DocumentViewport::penThickness() const { return m_penTool->penThickness(); }
qreal DocumentViewport::penMinStrokeWidth() const { return m_penTool->penMinStrokeWidth(); }
QColor DocumentViewport::markerColor() const { return m_penTool->markerColor(); }
qreal DocumentViewport::markerThickness() const { return m_penTool->markerThickness(); }
bool DocumentViewport::straightLineMode() const { return m_penTool->straightLineMode(); }

// ===== Eraser settings (R1 Phase 4: owned by EraserController) =====

qreal DocumentViewport::eraserSize() const { return m_eraserTool->size(); }
DocumentViewport::EraserMode DocumentViewport::eraserMode() const { return m_eraserTool->mode(); }

void DocumentViewport::setEraserUndoGrouping(EraserUndoGrouping grouping)
{
    EraserController::setUndoGrouping(grouping);
}

DocumentViewport::EraserUndoGrouping DocumentViewport::eraserUndoGrouping()
{
    return EraserController::undoGrouping();
}
