// ============================================================================
// DocumentViewport - Implementation
// ============================================================================
// Part of the new SpeedyNote document architecture (Phase 1.3.1)
// ============================================================================

#include "DocumentViewport.h"
#include "../viewport/CanvasChoice.h"
#include "../viewport/QPainterCanvasRenderer.h"
#ifdef SPEEDYNOTE_GPU_CANVAS
#include "../viewport/gpu/GpuDevice.h"
#endif
#include "../viewport/tools/StrokeTiles.h"
#include "../viewport/tools/PanController.h"
#include "../viewport/tools/PenController.h"
#include "../viewport/tools/EraserController.h"
#include "../viewport/tools/LassoController.h"
#include "../viewport/tools/ObjectSelectController.h"
#include "../viewport/tools/TextBoxController.h"
#include "../viewport/tools/LinkController.h"
#include "../viewport/tools/HighlighterController.h"
#include "../viewport/tools/ObjectGeometry.h"
#include "DarkModeUtils.h"
#include "TouchGestureHandler.h"
// Note: ShortcutManager.h no longer needed here - all shortcuts handled by MainWindow
#include "../ui/MenuPopup.h"
#include "../layers/VectorLayer.h"
#include "../pdf/PdfProvider.h"     // Use abstract interface, not concrete impl
#include "../objects/ImageObject.h"
#include "../objects/LinkObject.h"
#include "../objects/OcrTextObject.h"  // Phase 1D: OCR text object deletion
#include "../objects/TextBoxObject.h"
#include "../ui/banners/MissingPdfBanner.h"  // Phase R.3: Missing PDF notification
#include "../ui/widgets/ActionBarButton.h"

#include <QPaintEvent>
#include <QPainter>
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
#include <cstdlib>    // For std::abort
#include <climits>    // For INT_MIN (Phase O3.5.5: affinity filtering)
#include <set>        // For touched-container tracking (Phase M.9)
#include <QUuid>      // For stroke IDs
#include <QSet>       // For efficient ID lookup in eraseAt
#include <QGuiApplication>
#include <QScreen>         // For refresh rate in the perf HUD context
#include <QElapsedTimer>
#include <QFile>
#include <QMimeData>      // For clipboard content type check (O2.4)
#include <QDragEnterEvent> // Plan D2: cross-document page-transfer drops
#include <QDragMoveEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include "PageTransferMime.h"

#include <QMenu>
#include "../ui/ThemeColors.h"

// ===== Constructor & Destructor =====

DocumentViewport::DocumentViewport(QWidget* parent)
    : QWidget(parent)
{
    // R1: the camera reads the widget's size on demand, so it is never stale
    // (a hidden widget's size changes without a resize event until shown).
    m_camera.setViewportSizeSource([this] { return QSizeF(size()); });
    // R1 Phase 3: paintEvent builds a CanvasScene, this draws it
    m_renderer = std::make_unique<QPainterCanvasRenderer>();
    // R1 Phases 4-6: tool controllers, and the text box and link controllers
    m_panTool = std::make_unique<PanController>(services());
    m_penTool = std::make_unique<PenController>(services());
    m_eraserTool = std::make_unique<EraserController>(services());
    m_lassoTool = std::make_unique<LassoController>(services());
    m_objectTool = std::make_unique<ObjectSelectController>(services(), objectHost());
    m_textBoxes = std::make_unique<TextBoxController>(services(), objectHost(), *m_objectTool);
    m_textBoxes->setDarkMode(m_isDarkMode);  // setDarkMode() skips the unchanged default
    m_links = std::make_unique<LinkController>(services(), objectHost(), *m_objectTool);
    m_links->setDarkMode(m_isDarkMode);
    m_highlighter = std::make_unique<HighlighterController>(services(), objectHost(),
                                                            *m_objectTool, *m_links);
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
        m_textBoxes->updateInlineTextEditorGeometry();
        m_textBoxes->updateTextBoxFormatBarGeometry();
        m_links->updateLinkObjectBarGeometry();
        updateAddPageButtonGeometry();
    });
    connect(this, &DocumentViewport::panChanged, this,
            [this]() {
        m_textBoxes->updateInlineTextEditorGeometry();
        m_textBoxes->updateTextBoxFormatBarGeometry();
        m_links->updateLinkObjectBarGeometry();
        updateAddPageButtonGeometry();
    });
    connect(this, &DocumentViewport::objectSelectionChanged,
            this, [this]() { m_textBoxes->syncTextBoxFormatBar(); });
    connect(this, &DocumentViewport::textBoxLayoutCommitted,
            this, [this]() { m_textBoxes->syncTextBoxFormatBar(); });
    connect(this, &DocumentViewport::objectSelectionChanged,
            this, [this]() { m_links->syncLinkObjectBar(); });
    // Slot contents can change without the selection changing (adding a URL or
    // markdown note, clearing a slot), so the buttons need this second trigger.
    connect(this, &DocumentViewport::linkSlotsChanged,
            this, [this]() { m_links->syncLinkObjectBar(); });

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
    m_coastTimer = new QTimer(this);
    m_coastTimer->setSingleShot(true);
    m_coastTimer->setTimerType(Qt::PreciseTimer);
    connect(m_coastTimer, &QTimer::timeout, this, [this] {
        if (m_gesture.coasting) {
            coast();
            update();
        }
    });
    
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

    createCanvasSurface();
}

DocumentViewport::~DocumentViewport()
{
    // First: its frame callback uses everything below.
    if (m_surface) {
        QWidget* surface = m_surface->widget();
        m_surface = nullptr;
        delete surface;
    }

    m_textBoxes->closeTextBoxFormatPopups(true);
    m_links->closeLinkObjectBarPopups(true);
    m_textBoxes->finishTextBoxFormatInteraction(true);
    m_textBoxes->commitInlineTextEdit();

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
    m_links->releaseCaches();
    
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
    m_lastPages = {0, -1};
    if (m_loader) {
        m_loader->clear();
    }

    m_textBoxes->closeTextBoxFormatPopups(true);
    m_links->closeLinkObjectBarPopups(true);
    m_textBoxes->finishTextBoxFormatInteraction(true);
    m_textBoxes->commitInlineTextEdit();
    // The session's target belongs to the outgoing document and the undo stacks
    // are cleared below, so there is nothing to commit into.
    m_highlighter->discardHighlightAdjust();
    // Same reasoning: a position link is intra-document, so its armed origin
    // means nothing once the document changes.
    m_links->clearPairing();
    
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
    
    m_readOnlyDismissed = false;
    if (isReadOnly()) {
        setCurrentTool(ToolType::Pan);
    }
    
    // Invalidate caches for new document. PDF tiles live in the app-wide
    // cache (keyed by file), so only the resolved pages and this viewport's
    // queued requests are dropped.
    m_pdfPageRefs.clear();
    if (PdfTileCache* cache = PdfTileCache::existingInstance()) {
        cache->bumpGeneration(pdfRequesterId());
    }
    // (The camera's layout was invalidated when it was bound to the document.)
    
    // Phase A: Clear text selection (refers to old document's text boxes)
    if (m_highlighter->dropTextSelection()) {
        emit textSelectionChanged(false);
    }
    m_highlighter->clearTextBoxCache();
    m_links->clearLinkCache();  // Phase D.1
    // Drop OCR block cache so hit-testing doesn't reuse stale rects from the
    // previous document (also resets the edgeless cache version so the next
    // edgeless press forces a fresh rebuild against the new document's
    // tileLoadVersion stream).
    m_highlighter->invalidateOcrBlockCache();
    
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
    m_textBoxes->syncTextBoxFormatBar();
    m_links->syncLinkObjectBar();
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
    if (isReadOnly() && !m_readOnlyDismissed) {
        w.visible = true;
        w.offersCopy = m_document->readOnly() != Document::ReadOnly::NewerVersion;
        switch (m_document->readOnly()) {
        case Document::ReadOnly::NewerVersion:
            w.readOnlyText = tr("Read only: a newer SpeedyNote has added something that this version would damage.");
            break;
        case Document::ReadOnly::OldCopy:
            w.readOnlyText = tr("Read only: this is the copy for SpeedyNote 1.x.");
            break;
        case Document::ReadOnly::NoPermission:
        case Document::ReadOnly::No:
            w.readOnlyText = tr("Read only: SpeedyNote may not write to this folder.");
            break;
        }
        return w;
    }
    w.visible = !m_pdfWarningSignature.isEmpty()
             && m_dismissedPdfWarningSignature != m_pdfWarningSignature;
    w.sourceCount = m_pdfWarningSourceCount;
    w.affectedPages = m_pdfWarningAffectedPages;
    w.singleSourceName = m_pdfWarningSingleName;
    return w;
}

bool DocumentViewport::isReadOnly() const
{
    return m_document && m_document->isReadOnly();
}

void DocumentViewport::readOnlyChanged()
{
    m_readOnlyDismissed = false;
    syncAddPageButton();
    refreshCursor();
    emit pdfWarningChanged();
    emit topBannerReserveChanged();
}

void DocumentViewport::dismissPdfSourceWarning()
{
    if (isReadOnly() && !m_readOnlyDismissed) {
        m_readOnlyDismissed = true;
        emit pdfWarningChanged();  // the one about PDFs may be next
        emit topBannerReserveChanged();
        return;
    }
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

    m_textBoxes->setDarkMode(dark);
    m_links->setDarkMode(dark);
    if (m_addPageButton)
        m_addPageButton->setDarkMode(dark);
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
    stopCoasting();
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
    if (isReadOnly()) {
        tool = ToolType::Pan;
    }
    if (m_currentTool == tool) {
        return;
    }

    m_textBoxes->commitInlineTextEdit();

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
    // too, since refreshCursor() below replaces it with the new
    // tool's and the next hover has to be free to claim it back.
    m_input.cancelOffPagePan();
    m_offPageHoverCursor = false;
    
    // Update cursor based on tool and page type
    refreshCursor();
    
    // Repaint for tool-specific visuals (eraser cursor, etc.)
    update();
    
    emit toolChanged(tool);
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
    // (straight lines only work with Pen and Marker). A full tool switch, so
    // the eraser closes its pass and drops a lasso in progress.
    if (enabled && m_currentTool == ToolType::Eraser) {
        setCurrentTool(ToolType::Pen);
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
    stopCoasting();
    // Clamp to valid range
    zoom = qBound(minZoom(), zoom, MAX_ZOOM);
    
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
    stopCoasting();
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
    stopCoasting();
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
    stopCoasting();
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
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[PositionHistory] Went back to:" << previousPos
             << "| tile:" << tileX << "," << tileY
             << "| Remaining history:" << m_edgelessPositionHistory.size();
#endif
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
    stopCoasting();
    setPanOffset(m_camera.pan() + delta, steppedScroll);
}

void DocumentViewport::zoomToFit()
{
    stopCoasting();  // the page it is on now counts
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
    stopCoasting();  // the page it is on now counts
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

void DocumentViewport::setHorizontalScrollFraction(qreal fraction)
{
    stopCoasting();
    if (m_camera.setHorizontalScrollFraction(fraction)) {
        emit panChanged(m_camera.pan());
        update();
        // SP1: scroll-bar route defers preload/evict to the settle timer too.
        onScrollActivity();
    }
}

void DocumentViewport::setVerticalScrollFraction(qreal fraction)
{
    stopCoasting();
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
    if (addPageBandHeight() <= 0.0 || isReadOnly()) {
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
    if (m_surface) {
        // The surface covers this widget and draws the canvas. Anything Qt
        // still asks for (a resize the surface has not caught up with) gets
        // the background colour.
        QPainter(this).fillRect(event->rect(), m_backgroundColor);
        return;
    }
    renderFrame(*m_renderer, RenderTarget::forPaintDevice(this), event->rect());
    coastOn();
}

void DocumentViewport::renderFrame(CanvasRenderer& renderer, const RenderTarget& target,
                                   const QRect& dirtyRect)
{
    // Perf instrumentation. Declared first on purpose: the renderer ends its
    // painter (flushing the work) before the sampler's destructor takes the
    // end timestamp, and recording from a destructor measures every path.
    ViewportPerfMonitor::FrameSampler perfSample(m_perf, dirtyRect, size(),
                                                 devicePixelRatioF());

    // Without snapshots a gesture frame is a normal frame of the view the
    // gesture shows. The camera itself moves when the gesture ends, so it is
    // only borrowed for this frame.
    const qreal zoom = m_camera.zoom();
    const QPointF pan = m_camera.pan();
    const bool liveGesture = m_gesture.isActive() && !renderer.supportsSnapshots();
    if (liveGesture) {
        m_camera.showGesture(m_gesture.view);
        m_liveGestureFrame = true;
    }

    // R1 Phase 3: describe the frame, then draw it. The scene refers to
    // pages, pixmaps and caches rather than copying them, so it is cleared
    // right after: no reference outlives the frame, and the next frame's
    // cache updates paint into unshared pixmaps.
    m_frameRenderer = &renderer;
    buildScene(m_scene, dirtyRect, perfSample);
    m_frameRenderer = nullptr;
    renderer.renderScene(m_scene, target);
#ifdef SPEEDYNOTE_BENCH
    m_benchPending = m_scene.pendingContainers + renderer.pendingLayers();
#endif
    m_scene.reset();

    if (liveGesture) {
        m_liveGestureFrame = false;
        m_camera.setZoom(zoom);
        m_camera.setPan(pan);
    }
}

const CanvasRenderer& DocumentViewport::activeRenderer() const
{
    return m_surface ? m_surface->renderer() : *m_renderer;
}

void DocumentViewport::createCanvasSurface()
{
    m_surface = CanvasSurface::create(requestedCanvasBackend(), this);
    if (!m_surface) {
        if (qEnvironmentVariableIsEmpty("SPEEDYNOTE_RENDERER")) {
            m_whyCpu = CanvasChoice::current().reason;
        }
        return;
    }
    m_loader = std::make_unique<ContentLoader>([this] {
        boundLoadedContent();
        update();
    });
    m_residency.setUsesStrokeCaches(false);
    m_surface->onFrame = [this](const RenderTarget& target) {
        GpuStartGuard::instance().frame();
#ifdef SPEEDYNOTE_GPU_CANVAS
        if (gpuFault("first-frame")) {
            std::abort();
        }
#endif
        coast();
        renderFrame(m_surface->renderer(), target, rect());
        coastOn();
    };
    m_surface->onFailed = [this](const QString& why) {
        // Reported from inside a paint: drop the surface once it is over.
        QTimer::singleShot(0, this, [this, why] {
            if (!m_surface) {
                return;
            }
            m_whyCpu = why;
            qWarning().noquote() << "DocumentViewport: the GPU canvas failed (" + why
                                        + "); using the CPU renderer";
            QWidget* surface = m_surface->widget();
            m_surface = nullptr;
            delete surface;
            m_loader.reset();
            m_residency.setUsesStrokeCaches(true);
            enforceMinZoom();  // this one can't be zoomed out as far
            update();
        });
    };
}

QString DocumentViewport::canvasRendererName() const
{
    if (m_surface) {
        return m_surface->backendName();
    }
    return m_whyCpu.isEmpty() ? QStringLiteral("CPU (QPainter)")
                              : QStringLiteral("CPU: ") + m_whyCpu;
}

void DocumentViewport::update()
{
    if (m_surface) {
        m_surface->requestFrame();
    } else {
        QWidget::update();
    }
}

void DocumentViewport::update(const QRect& viewportRect)
{
    if (m_surface) {
        m_surface->requestFrame();
    } else {
        QWidget::update(viewportRect);
    }
}

void DocumentViewport::update(const QRegion& viewportRegion)
{
    if (m_surface) {
        m_surface->requestFrame();
    } else {
        QWidget::update(viewportRegion);
    }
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
    if (!isReadOnly() && acceptablePageTransfer(event->mimeData(), m_document)) {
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
    const bool ok = !isReadOnly() && acceptablePageTransfer(event->mimeData(), m_document, &token, &uuids);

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
    if (m_surface) {
        m_surface->widget()->setGeometry(rect());
    }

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
        m_textBoxes->updateInlineTextEditorGeometry();
        m_textBoxes->updateTextBoxFormatBarGeometry();
        m_links->updateLinkObjectBarGeometry();
        updateAddPageButtonGeometry();
        update();
        emitScrollFractions();
        return;
    }
    
    // Keep the document point that was at the old centre at the new centre
    // (the camera clamps to the new bounds).
    m_camera.keepCenterAcrossResize(QSizeF(event->oldSize()));
    if (m_surface) {
        enforceMinZoom();  // a larger view would show more tiles
    }
    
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
    
    m_textBoxes->updateInlineTextEditorGeometry();
    m_textBoxes->updateTextBoxFormatBarGeometry();
    m_links->updateLinkObjectBarGeometry();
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

void DocumentViewport::dismissEditorsForCanvasPress()
{
    if (m_textBoxes->inlineEditActive())
        m_textBoxes->commitInlineTextEdit();
    else {
        m_textBoxes->closeTextBoxFormatPopups(true);
        m_textBoxes->finishTextBoxFormatInteraction(true);
    }
    m_links->closeLinkObjectBarPopups(true);
}

bool DocumentViewport::toolTakesAlternateButton(Qt::MouseButton button) const
{
    return controllerFor(m_currentTool)->takesAlternateButton(button);
}

bool DocumentViewport::toolTracksAlternateDrag(Qt::MouseButtons buttons) const
{
    return controllerFor(m_currentTool)->tracksAlternateDrag(buttons);
}

bool DocumentViewport::objectGestureButtonHeld() const
{
    return m_objectTool->gestureButton() != Qt::NoButton;
}

bool DocumentViewport::toolOwnsMouseGesture() const
{
    return controllerFor(m_currentTool)->ownsMouseGesture();
}

void DocumentViewport::afterAlternateButtonRelease()
{
    // The release just placed an inline editor under the cursor, either by
    // creating a text box or by opening an existing one. Windows raises the
    // context menu off this same release, so the brand-new editor would answer
    // it with its own menu.
    m_textBoxes->suppressNextEditorContextMenu();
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
            refreshCursor();
        }
    }

    // Tools whose cursor depends on what is under the pointer (PDF links,
    // refused drags) refresh it on every move; the transition above is too
    // coarse to catch that.
    if (!offPageHover) {
        controllerFor(m_currentTool)->hover(viewportPos);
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
    if (m_textBoxes->contextMenuTargetsInlineEditor()) {
        m_textBoxes->clearContextMenuTargetsInlineEditor();
        if (m_textBoxes->showEditorContextMenu(event->globalPos())) {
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

    if (controllerFor(m_currentTool)->contextMenu(event->pos(), event->globalPos())) {
        event->accept();
        return;
    }
    QWidget::contextMenuEvent(event);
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
    if (LinkObject* link = m_links->selectedLinkForBar()) {
        QAction* copyTextAction = menu.addAction(tr("Copy Text"));
        // Copying an annotation with no description is a silent no-op, which is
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
                m_textBoxes->startInlineTextEdit(static_cast<TextBoxObject*>(object), false);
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
    m_textBoxes->closeTextBoxFormatPopups(true);
    m_links->closeLinkObjectBarPopups(true);
    m_textBoxes->finishTextBoxFormatInteraction(true);
    if (m_textBoxes->inlineEditActive())
        m_textBoxes->commitInlineTextEdit();
    m_highlighter->commitHighlightAdjust();
    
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
    if (m_surface) {
        m_surface->renderer().trimToView();
    }
    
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
    m_textBoxes->syncTextBoxFormatBar();
    m_links->syncLinkObjectBar();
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
    stopCoasting();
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
    stopCoasting();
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
    stopCoasting();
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
    // The CPU canvas scales a picture and ends at the limit; what is drawn live
    // must not go past it, or it would have to load all that comes into view.
    ViewportCamera::updateZoomGesture(m_gesture.view, scaleFactor, centerPoint,
                                      m_surface ? minZoom() : MIN_ZOOM);
    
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
    
    // Clear gesture state BEFORE applying zoom (to avoid recursion in paintEvent)
    const ViewGesture finished = m_gesture.view;
    m_gesture.reset();
    
    // Apply the final zoom and pan: zoom kept around the centre plus the
    // centre's pan, then clamped.
    m_camera.applyGesture(finished, minZoom());
    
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

    // Zoomed out, there were many more pages or tiles in view
    if (m_loader) {
        preloadStrokeCaches();  // only evicts
        evictDistantTiles();
    }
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
    } else if (m_loader) {
        preloadStrokeCaches();  // only evicts: the pan itself loaded pages
    }
}

void DocumentViewport::coastPanGesture(QPointF velocity)
{
    if (m_gesture.view.type != ViewGesture::Pan) {
        return;  // Not in pan gesture
    }
    if (!m_gesture.momentum.start(velocity)) {
        endPanGesture();
        return;
    }
    m_gesture.coasting = true;
    m_coastClock.start();
    m_coastMs = 0.0;
    m_coastFrameMs = 0.0;
    update();
}

void DocumentViewport::stopCoasting()
{
    if (m_gesture.coasting) {
        endPanGesture();
    }
}

void DocumentViewport::coast()
{
    if (!m_gesture.momentum.active()) {
        return;
    }
    const qreal now = m_coastClock.nsecsElapsed() / 1.0e6;
    ViewportCamera::updatePanGesture(m_gesture.view, m_gesture.momentum.advance(now - m_coastMs));
    m_coastMs = now;
    m_gestureTimeoutTimer->start(GESTURE_TIMEOUT_MS);
}

void DocumentViewport::coastOn()
{
    if (!m_gesture.coasting) {
        return;
    }
    if (!m_gesture.momentum.active()) {
        // This frame showed the page at rest. Not from inside a paint: ending the
        // gesture tells the rest of the window.
        QTimer::singleShot(0, this, [this] {
            if (m_gesture.coasting && !m_gesture.momentum.active()) {
                endPanGesture();
            }
        });
        return;
    }
    if (m_surface) {
        update();  // comes when the display is ready for it
        return;
    }
    // Qt paints a raster window as often as it is asked to, so ask once per refresh
    if (m_coastTimer->isActive()) {
        return;  // a repaint in between
    }
    const qreal rate = screen() ? screen()->refreshRate() : 0.0;
    m_coastFrameMs += 1000.0 / (rate >= 20.0 && rate <= 500.0 ? rate : 60.0);
    const qreal now = m_coastClock.nsecsElapsed() / 1.0e6;
    m_coastFrameMs = qMax(m_coastFrameMs, now);  // late: not two in a row to catch up
    m_coastTimer->start(qRound(m_coastFrameMs - now));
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
        if (m_loader && m_document->pageNeedsFile(i)) {
            continue;  // not worth holding up the GUI for; the loader gets it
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
        if (m_loader && m_document->pageNeedsFile(pageIndex)) {
            continue;  // the loader has it, and asks for a frame when it is there
        }
        const PdfPageRef ref = pdfPageRefFor(m_document->page(pageIndex));
        if (ref.pdfPage == pdfPage && ref.pdfPath == pdfPath) {
            // Repaint just that page.
            const QPointF pos = pagePosition(pageIndex);
            const QSizeF size = m_document->pageSizeAt(pageIndex);
            update(QRectF((pos - m_camera.pan()) * m_camera.zoom(), size * m_camera.zoom())
                       .toAlignedRect().intersected(rect()));
        }
    }
    // For a page a pan may show next: a frame puts it on the GPU ahead of that
    if (const QVector<int> visible = visiblePages(); m_loader && !visible.isEmpty()) {
        for (int pageIndex : pagesBeside(visible.first(), visible.last())) {
            if (!m_document->isPageLoaded(pageIndex)) {
                continue;
            }
            const PdfPageRef ref = pdfPageRefFor(m_document->page(pageIndex));
            if (ref.pdfPage == pdfPage && ref.pdfPath == pdfPath) {
                update();
            }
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
    if (!visible.isEmpty()) {
        keepPagesAround(visible.first(), visible.last());
    }
}

void DocumentViewport::keepPagesAround(int first, int last)
{
    ContentResidency::PageHooks hooks;
    hooks.isPinned = [this](int pageIndex) {
        return !m_textBoxes->editedObjectOnPage(m_document, pageIndex).isEmpty();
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
    m_residency.updatePaged(m_document, first, last, m_camera.zoom(), devicePixelRatioF(), hooks);
}

void DocumentViewport::evictDistantTiles()
{
    // Edgeless with lazy loading only
    if (!m_document || !m_document->isEdgeless() || !m_document->isLazyLoadEnabled()) {
        return;
    }

    ContentResidency::TileHooks hooks;
    hooks.isPinned = [this](Document::TileCoord coord) {
        return !m_textBoxes->editedObjectInTile(m_document, coord).isEmpty();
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
    // The GPU canvas shows a gesture's view, not yet the camera's, and loads a ring
    // around the tiles it draws, which includes those that objects reach in from.
    const bool live = m_loader && m_gesture.isActive();
    const qreal reach = !m_loader ? 0.0
        : Document::EDGELESS_TILE_SIZE
            + qMax<qreal>(EDGELESS_STROKE_MARGIN, m_document->maxObjectExtent());
    if (m_residency.evictDistantTiles(m_document, live ? m_lastView : visibleRect(),
                                      m_camera.zoom(), devicePixelRatioF(), hooks, reach)) {
        emit objectSelectionChanged();
    }
}

void DocumentViewport::boundLoadedContent()
{
    if (!m_document) {
        return;
    }
    if (m_document->isEdgeless()) {
        if (m_document->tileCount() > ContentResidency::kMostTiles) {
            evictDistantTiles();
        }
    } else if (m_lastPages.second >= m_lastPages.first
               && m_document->loadedPageCount()
                   > m_lastPages.second - m_lastPages.first + 1 + ContentResidency::kMostPagesAround) {
        // Those of the last frame: the camera itself stays where a gesture began
        keepPagesAround(m_lastPages.first, m_lastPages.second);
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
        refreshCursor();
        update();
        return;
    }
    
    ToolController* controller = sequenceController();
    m_pointerOwner = nullptr;
    controller->release(pe);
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
    case ToolType::Highlighter:
        return m_highlighter.get();
    }
    Q_UNREACHABLE();
    return m_penTool.get();
}

ToolController* DocumentViewport::sequenceController() const
{
    // A sequence with no press (a test driving moves directly) goes to the
    // tool in effect.
    return m_pointerOwner ? m_pointerOwner : controllerFor(m_input.effectiveTool());
}

QVector<ToolController*> DocumentViewport::overlayControllers() const
{
    // Fixed order within each overlay slot: pen, lasso, objects, eraser (the
    // Highlighter's text selection is drawn per container, not as a tool overlay)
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
    case ViewportEvent::LinkSlotsChanged: emit linkSlotsChanged(); break;
    case ViewportEvent::TextSelectionChanged:
        emit textSelectionChanged(m_highlighter->hasTextSelection());
        break;
    case ViewportEvent::AutoHighlightStyleChanged:
        emit autoHighlightStyleChanged(m_highlighter->autoHighlightStyle());
        break;
    case ViewportEvent::HighlightOnReleaseChanged:
        emit highlightOnReleaseChanged(m_highlighter->highlightOnRelease());
        break;
    case ViewportEvent::HighlighterModeChanged:
        emit highlighterModeChanged(m_highlighter->highlighterMode());
        break;
    }
}

void DocumentViewport::markOcrDirtyPage(int pageIndex) { m_ocrDirtyPages.insert(pageIndex); }
void DocumentViewport::markOcrDirtyTile(Document::TileCoord tile) { m_ocrDirtyTiles.insert(tile); }
void DocumentViewport::requestRepaint() { update(); }
void DocumentViewport::requestRepaint(const QRect& viewportRect) { update(viewportRect); }
void DocumentViewport::requestRepaint(const QRegion& viewportRegion) { update(viewportRegion); }
void DocumentViewport::setToolCursor(const QCursor& cursor) { setCursor(cursor); }
void DocumentViewport::refreshCursor()
{
    // The current tool owns the cursor (the Pan hand, the Highlighter's I-beam
    // and link hand, ObjectSelect's refusal over an undraggable annotation)
    controllerFor(m_currentTool)->updateCursor();
}
bool DocumentViewport::overlaysAsGeometry() const
{
    return !(m_frameRenderer ? *m_frameRenderer : activeRenderer()).wantsOverlayPixmaps();
}
QPixmap DocumentViewport::grabViewport() { return grabOpaqueViewport(); }
int DocumentViewport::currentPage() const { return m_currentPageIndex; }
void DocumentViewport::selectTool(ToolType tool) { setCurrentTool(tool); }
const ObjectLocator& DocumentViewport::objectLocator() const { return m_objectLocator; }
QWidget* DocumentViewport::hostWidget() { return this; }

void DocumentViewport::abortPointerSequence()
{
    m_input.endPointer();
    m_eraserTool->cancelGesture();
}

// ----- ObjectHost (what the object tools still need from the viewport) -----
// Text boxes: TextBoxController (R1 Task 6.2)
bool DocumentViewport::inlineEditActive() const { return m_textBoxes->inlineEditActive(); }
QString DocumentViewport::inlineEditObjectId() const { return m_textBoxes->inlineEditObjectId(); }
void DocumentViewport::commitInlineTextEdit() { m_textBoxes->commitInlineTextEdit(); }
void DocumentViewport::startInlineTextEdit(TextBoxObject* textBox, bool newBox)
{
    m_textBoxes->startInlineTextEdit(textBox, newBox);
}
void DocumentViewport::endInlineTextEdit(bool commit, bool targetBeingDeleted)
{
    m_textBoxes->endInlineTextEdit(commit, targetBeingDeleted);
}
void DocumentViewport::closeTextBoxFormatPopups(bool acceptPreview)
{
    m_textBoxes->closeTextBoxFormatPopups(acceptPreview);
}
void DocumentViewport::finishTextBoxFormatInteraction(bool accept)
{
    m_textBoxes->finishTextBoxFormatInteraction(accept);
}
void DocumentViewport::updateTextBoxFormatBarGeometry() { m_textBoxes->updateTextBoxFormatBarGeometry(); }
void DocumentViewport::createTextBoxAtRect(int pageIndex, const QRectF& rect, const QPointF& viewportPos)
{
    m_textBoxes->createTextBoxAtRect(pageIndex, rect, viewportPos);
}
bool DocumentViewport::textBoxGeometryProposalAllowed(const TextBoxState& oldState,
                                                      const TextBoxState& proposedState,
                                                      int pageIndex) const
{
    return m_textBoxes->textBoxGeometryProposalAllowed(oldState, proposedState, pageIndex);
}
bool DocumentViewport::claimPressForInlineEditor(Qt::MouseButton button, QPointF viewportPos)
{
    return m_textBoxes->claimPressForInlineEditor(button, viewportPos);
}
bool DocumentViewport::inlineTextEditorHasFocus() const { return m_textBoxes->inlineTextEditorHasFocus(); }
bool DocumentViewport::textBoxFormatBarHasFocus() const { return m_textBoxes->textBoxFormatBarHasFocus(); }
// Links: LinkController (R1 Task 6.3)
bool DocumentViewport::positionPairingActive() const { return m_links->pairingActive(); }
QString DocumentViewport::positionPairingOriginId() const { return m_links->pairingOriginId(); }
void DocumentViewport::cancelPositionLinkPairing() { m_links->cancelPositionLinkPairing(); }
void DocumentViewport::closeLinkObjectBarPopups(bool acceptPreview) { m_links->closeLinkObjectBarPopups(acceptPreview); }
void DocumentViewport::updateLinkObjectBarGeometry() { m_links->updateLinkObjectBarGeometry(); }
void DocumentViewport::createLinkObjectAtPosition(int pageIndex, const QPointF& pagePos, const QPointF& viewportPos)
{
    m_links->createLinkObjectAtPosition(pageIndex, pagePos, viewportPos);
}
LinkObject* DocumentViewport::selectedLinkForBar() const { return m_links->selectedLinkForBar(); }
void DocumentViewport::copyAnnotationText() { m_links->copyAnnotationText(); }
bool DocumentViewport::linkObjectBarHasFocus() const { return m_links->linkObjectBarHasFocus(); }
void DocumentViewport::refreshLinkObjectBar() { m_links->refreshLinkObjectBar(); }
void DocumentViewport::activateLinkSlot(int slotIndex) { m_links->activateLinkSlot(slotIndex); }
bool DocumentViewport::isPairingPositionLink() const { return m_links->pairingActive(); }
QString DocumentViewport::pairingOriginDescription() const { return m_links->pairingOriginDescription(); }
void DocumentViewport::warnUser(const QString& message) { emit userWarning(message); }
void DocumentViewport::openMarkdownNote(const QString& noteId, const QString& linkObjectId)
{
    emit requestOpenMarkdownNote(noteId, linkObjectId);
}
void DocumentViewport::notifyLinkObjectAppearance(const QString& linkObjectId,
                                                  const QString& description,
                                                  const QColor& color)
{
    emit linkObjectAppearanceChanged(linkObjectId, description, color);
}
// Highlighter: HighlighterController (R1 Task 6.4)
QString DocumentViewport::highlightAdjustObjectId() const { return m_highlighter->adjustObjectId(); }
bool DocumentViewport::enteringAdjustMode() const { return m_highlighter->enteringAdjustMode(); }
void DocumentViewport::notifyTextSelected(const QString& text) { emit textSelected(text); }
bool DocumentViewport::inlineEditorClaimsContextMenu() const
{
    return m_textBoxes->contextMenuTargetsInlineEditor();
}
void DocumentViewport::commitHighlightAdjust() { m_highlighter->commitHighlightAdjust(); }
void DocumentViewport::discardHighlightAdjust() { m_highlighter->discardHighlightAdjust(); }
bool DocumentViewport::beginHighlightAdjust() { return m_highlighter->beginHighlightAdjust(); }
void DocumentViewport::invalidateOcrBlockCache(int pageIndex) { m_highlighter->invalidateOcrBlockCache(pageIndex); }
LinkObject* DocumentViewport::selectedHighlightForAppearance() const
{
    return m_highlighter->selectedHighlightForAppearance();
}
void DocumentViewport::finishRegionAppearanceChange(LinkObject* link, const HighlightRegion& oldRegion,
                                                    const QColor& oldIconColor)
{
    m_highlighter->finishRegionAppearanceChange(link, oldRegion, oldIconColor);
}
void DocumentViewport::setHighlighterColor(const QColor& color) { m_highlighter->setHighlighterColor(color); }
void DocumentViewport::setAutoHighlightStyle(HighlightStyle style) { m_highlighter->setAutoHighlightStyle(style); }
void DocumentViewport::setHighlightOnRelease(bool enabled) { m_highlighter->setHighlightOnRelease(enabled); }
void DocumentViewport::setHighlighterMode(HighlighterMode mode) { m_highlighter->setHighlighterMode(mode); }
QColor DocumentViewport::highlighterColor() const { return m_highlighter->highlighterColor(); }
DocumentViewport::HighlightStyle DocumentViewport::autoHighlightStyle() const { return m_highlighter->autoHighlightStyle(); }
bool DocumentViewport::highlightOnRelease() const { return m_highlighter->highlightOnRelease(); }
DocumentViewport::HighlighterMode DocumentViewport::highlighterMode() const { return m_highlighter->highlighterMode(); }
bool DocumentViewport::hasTextSelection() const { return m_highlighter->hasTextSelection(); }
bool DocumentViewport::isAdjustingHighlight() const { return m_highlighter->adjustActive(); }
// Objects: still the viewport's own
QColor DocumentViewport::newTextBoxColor() const { return m_penTool->penColor(); }
void DocumentViewport::requestOcrConversion(InsertedObject* obj) { emit convertOcrTextRequested(obj); }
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

    // An edit or format preview on the doomed object cannot commit into it
    m_textBoxes->objectGoingAway(objectId);

    // A pending link description edit, or a half-made position link starting
    // at it, has nowhere to land
    m_links->objectGoingAway(objectId);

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
    m_highlighter->invalidateOcrBlockCache(pageIndex);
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

// ===== Phase 2C: Text Box Creation =====

bool DocumentViewport::pointerOverViewportWidget(const QPointF& viewportPos) const
{
    // childAt() is the same hit test Qt uses to deliver the event in the first
    // place: deepest visible child, skipping anything transparent for mouse
    // events. Naming individual widgets here is what left the missing-PDF
    // banner unreachable with a stylus, so let the widget tree answer instead.
    const QWidget* child = childAt(viewportPos.toPoint());
    return child && child != this;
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
        return pdfPaperColor();
    }

    return page->backgroundColor;
}

QColor DocumentViewport::pdfPaperColor() const
{
    return (m_isDarkMode && m_pdfDarkModeEnabled)
        ? DarkModeUtils::invertColorLightness(QColor(Qt::white))
        : QColor(Qt::white);
}

bool DocumentViewport::handleEscapeKey()
{
    // Handle Escape key for cancelling selections/states.
    // Returns true if something was cancelled, false if nothing to cancel.
    // Called by MainWindow to determine whether to toggle to launcher.
    if (m_textBoxes->inlineEditActive()) {
        m_textBoxes->cancelInlineTextEdit();
        return true;
    }

    // Adjust ranks with the inline editor rather than with the plain text
    // selection below: it is a modal session over a real object, and Esc is the
    // only way to abandon a botched re-range without leaving an undo entry.
    if (m_highlighter->adjustActive()) {
        m_highlighter->cancelHighlightAdjust();
        return true;
    }
    
    // Priorities 1-2: the tool abandons a gesture in progress
    if (controllerFor(m_currentTool)->escapeGesture()) {
        return true;
    }
    
    // Priority 3: Abandon a half-made position link. Ranked above deselection
    // because it is the more specific state and is not tied to a tool, and
    // because deselecting is still one more Esc away.
    if (m_links->pairingActive()) {
        m_links->cancelPositionLinkPairing();
        return true;
    }

    // Priorities 4-5: the tool drops its selection
    if (controllerFor(m_currentTool)->escapeSelection()) {
        return true;
    }
    
    // Nothing to cancel
    return false;
}

// ===== Context-Dependent Shortcut Handlers =====
// Called by MainWindow's QShortcut system

void DocumentViewport::handleCopyAction()
{
    controllerFor(m_currentTool)->copy();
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
void DocumentViewport::pasteForObjectSelect()
{
    if (!isReadOnly()) {
        m_objectTool->pasteForObjectSelect();
    }
}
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

void DocumentViewport::handleOffPagePanTap(Qt::KeyboardModifiers modifiers)
{
    controllerFor(m_currentTool)->offPageTap(modifiers);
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

// ===== Viewport snapshot =====

QPixmap DocumentViewport::grabOpaqueViewport()
{
    // A null snapshot makes every caller draw its frames normally, which is
    // what a renderer without snapshots wants.
    if (width() <= 0 || height() <= 0 || !activeRenderer().supportsSnapshots()) {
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

    forgetObjects();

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

/// Before pages are removed: Document::removePage() frees their objects, and the
/// selection and the hover point to those.
void DocumentViewport::forgetObjects()
{
    if (hasSelectedObjects()) {
        m_objectTool->deselectAllObjects();
    }
    m_objectTool->clearHover();
}

void DocumentViewport::undo()
{
    m_textBoxes->closeTextBoxFormatPopups(true);
    m_links->closeLinkObjectBarPopups(true);
    m_textBoxes->finishTextBoxFormatInteraction(true);
    if (m_textBoxes->inlineEditActive())
        m_textBoxes->commitInlineTextEdit();
    // Land the session's own entry on the stack before popping, so the first
    // Ctrl+Z undoes the adjusting rather than whatever came before it.
    m_highlighter->commitHighlightAdjust();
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
        forgetObjects();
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
    m_textBoxes->closeTextBoxFormatPopups(true);
    m_links->closeLinkObjectBarPopups(true);
    m_textBoxes->finishTextBoxFormatInteraction(true);
    if (m_textBoxes->inlineEditActive())
        m_textBoxes->commitInlineTextEdit();
    // Committing pushes onto the undo stack, which clears the redo stack, so an
    // active session makes this redo a no-op by design.
    m_highlighter->commitHighlightAdjust();
    if (m_redoStack.isEmpty() || !m_document) return;

    UndoAction action = m_redoStack.pop();

    if (action.type == UndoAction::PageDelete) {
        // Re-remove pages in descending index order (Plan A2).
        forgetObjects();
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
qint64 DocumentViewport::benchmarkGpuBytes() const
{
    return m_surface ? m_surface->renderer().gpuBytes() : 0;
}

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
    
    ctx.inkVertices = activeRenderer().inkVertices();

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

qreal DocumentViewport::minZoom() const
{
    if (!m_document || !m_document->isEdgeless()) {
        return MIN_ZOOM;
    }
    // In logical pixels (Qt handles DPI automatically). A view n tiles across
    // touches n + 1 of them when it lies between two.
    const qreal most = m_residency.tilesAcross() * Document::EDGELESS_TILE_SIZE;
    return qMax(qMax(width(), height()) / most, MIN_ZOOM);
}

void DocumentViewport::enforceMinZoom()
{
    if (m_camera.zoom() < minZoom() && !qFuzzyCompare(m_camera.zoom(), minZoom())) {
        zoomAtPoint(minZoom(), QRectF(rect()).center());
    }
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
        
        // The tool may care (the Highlighter's cursor shows whether the page
        // has text to select)
        controllerFor(m_currentTool)->pageChanged();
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
