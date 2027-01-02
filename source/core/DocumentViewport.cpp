// ============================================================================
// DocumentViewport - Implementation
// ============================================================================
// Part of the new SpeedyNote document architecture (Phase 1.3.1)
// ============================================================================

#include "DocumentViewport.h"
#include "../app/Settings.h"
#include "../app/ToolState.h"
#include "../viewport/PenNearby.h"
#include "../viewport/CanvasChoice.h"
#include "../viewport/QPainterCanvasRenderer.h"
#ifdef SPEEDYNOTE_GPU_CANVAS
#include "../viewport/gpu/GpuDevice.h"
#endif
#include "../viewport/tools/StrokeTiles.h"
#include "../viewport/tools/PanController.h"
#include "../platform/PlatformServices.h"
#include "../viewport/InputSystem.h"
#include "../viewport/tools/PenController.h"
#include "../viewport/tools/EraserController.h"
#include "../viewport/tools/LaserController.h"
#include "../viewport/tools/LassoController.h"
#include "../viewport/tools/SelectionHandles.h"
#include "../viewport/tools/ObjectSelectController.h"
#include "../viewport/tools/TextBoxController.h"
#include "../viewport/tools/LinkController.h"
#include "../viewport/tools/HighlighterController.h"
#include "../viewport/tools/ObjectGeometry.h"
#include "DarkModeUtils.h"
#include "../layers/VectorLayer.h"
#include "../pdf/PdfProvider.h"     // Use abstract interface, not concrete impl
#include "../objects/ImageObject.h"
#include "../ocr/InkCorrection.h"
#include "../objects/LinkObject.h"
#include "../objects/TextBoxObject.h"

#include <QPainter>
#include <QRegion>
#include <QPixmap>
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
#include <utility>
#include <cstdlib>    // For std::abort
#include <QEasingCurve>
#include <QVariantAnimation>
#include <climits>    // For INT_MIN (Phase O3.5.5: affinity filtering)
#include <set>        // For touched-container tracking (Phase M.9)
#include <QUuid>      // For stroke IDs
#include <QSet>       // For efficient ID lookup in eraseAt
#include <QGuiApplication>
#include <QScreen>         // For refresh rate in the perf HUD context
#include <QElapsedTimer>
#include <QFile>
#include <QPointer>
#include <QMimeData>      // For clipboard content type check (O2.4)
#include <QDropEvent>


// ===== Constructor & Destructor =====

DocumentViewport::DocumentViewport(CanvasHost& host, QObject* parent)
    : QObject(parent)
    , m_host(host)
{
    // R1: the camera reads the host's size on demand, so it is never stale
    // (a hidden widget's size changes without a resize event until shown).
    m_camera.setViewportSizeSource([this] { return QSizeF(size()); });
    // R1 Phase 3: renderFrame() builds a CanvasScene, this draws it
    m_renderer = std::make_unique<QPainterCanvasRenderer>();
    // R1 Phases 4-6: tool controllers, and the text box and link controllers
    m_panTool = std::make_unique<PanController>(services());
    m_penTool = std::make_unique<PenController>(services());
    m_eraserTool = std::make_unique<EraserController>(services());
    m_laserTool = std::make_unique<LaserController>(services());
    m_lassoTool = std::make_unique<LassoController>(services());
    m_objectTool = std::make_unique<ObjectSelectController>(services(), objectHost());
    m_textBoxes = std::make_unique<TextBoxController>(services(), objectHost(), *m_objectTool);
    m_links = std::make_unique<LinkController>(services(), objectHost(), *m_objectTool);
    m_links->setDarkMode(m_isDarkMode);
    m_highlighter = std::make_unique<HighlighterController>(services(), objectHost(),
                                                            *m_objectTool, *m_links);
    // Space below the last page for the add-page button (see addPageBandHeight()).
    m_camera.setTrailingBandPixels(2 * ADD_PAGE_BUTTON_GAP + ADD_PAGE_BUTTON_SIZE);

    // R2: PDF tiles are rendered and cached app-wide; repaint when ours arrive.
    connect(&PdfTileCache::instance(), &PdfTileCache::tilesReady,
            this, &DocumentViewport::onPdfTilesReady);

    connect(this, &DocumentViewport::zoomChanged, this,
            [this]() {
        if (m_currentTool == ToolType::Pen || m_currentTool == ToolType::Marker) {
            updateToolCursor();  // as large as the line
        }
        m_textBoxes->updateInlineTextEditorGeometry();
    });
    connect(this, &DocumentViewport::panChanged, this,
            [this]() {
        m_textBoxes->updateInlineTextEditorGeometry();
    });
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
            setHovered(false);
        }
    });

    createCanvasSurface();
}

DocumentViewport::~DocumentViewport()
{
    // First: its frame callback uses everything below.
    delete std::exchange(m_surface, nullptr);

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
    
    // Before m_gesture.reset(): it ends what the fingers are doing
    m_input.setTouchMode(TouchGestureMode::Disabled);
    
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
    
    if (m_session) {
        m_session->removeView(this);
        m_session.reset();
    }
    
    // Unbind the camera before the document pointer goes away
    m_camera.setDocument(nullptr);
    m_objectLocator.setDocument(nullptr);
    
    // Clear document pointer to prevent any dangling access
    m_document = nullptr;
}

// ===== Document Management =====

/// How the zoom begins. None: 100 %, as it was before fitting could stay.
static PageFit startingFit(const Document& document, const PageLayout& layout)
{
    if (document.pageFit != PageFit::None || document.pageLayout) {
        return document.pageFit;  // as the user left it
    }
    return layout.flow == PageLayout::Flow::Down ? PageFit::None : PageFit::Page;
}

void DocumentViewport::setDocument(Document* doc)
{
    if (m_document == doc) {
        return;
    }
    m_residency.clear();  // tracked pages belong to the outgoing document
    m_layersShown.clear();
    m_layersLeft.clear();
    m_lastPages = {0, -1};
    if (m_loader) {
        m_loader->clear();
    }
    if (m_map) {
        m_map->setDocument(nullptr);
        m_map.reset();
    }
    if (m_flight) {
        m_flight->stop();
    }
    m_wasMap = false;
    m_zoomBeforeMap = 1.0;
    m_beforeAll = {};

    m_textBoxes->commitInlineTextEdit();
    // The adjusted highlight belongs to the outgoing document.
    m_highlighter->discardHighlightAdjust();
    // Same reasoning: a position link is intra-document, so its armed origin
    // means nothing once the document changes.
    m_links->clearPairing();
    
    // End any active gesture (cached frame is from old document)
    if (m_gesture.isActive()) {
        m_gesture.reset();
        m_gestureTimeoutTimer->stop();
        m_camera.setTurning(false);
    }
    m_input.resetKeyTracking();  // Held keys belong to the old document
    
    // An eraser gesture refers to the outgoing document, so drop it.
    m_eraserTool->cancelGesture(false);
    m_laserTool->clear();

    // Cancel live object previews while their source objects are still valid,
    // then clear selection before changing m_document to avoid dangling access.
    m_objectTool->cancelObjectPointerGesture();
    bool hadSelection = m_objectTool->dropSelectionSilently();
    
    const bool hadUndo = canUndo();
    const bool hadRedo = canRedo();
    if (m_session) {
        m_session->removeView(this);
    }
    m_session = DocumentSession::of(doc);  // with its history, if it is open already
    
    m_document = doc;
    m_camera.setDocument(doc);
    m_objectLocator.setDocument(doc);
    
    // Emit selection changed signal after document change
    if (hadSelection) {
        emit objectSelectionChanged();
    }
    
    // Emit signals if undo/redo availability changed
    if (hadUndo != canUndo()) emit undoAvailableChanged(canUndo());
    if (hadRedo != canRedo()) emit redoAvailableChanged(canRedo());
    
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
    m_highlighter->inkTextChanged();
    
    // Reset view state
    m_camera.setCenterLocked(false);
    m_zoomLocked = doc && doc->lockedZoom > 0.0;
    m_camera.setZoom(m_zoomLocked ? qBound(minZoom(), doc->lockedZoom, MAX_ZOOM) : 1.0);
    m_camera.setPan(QPointF(0, 0));
    m_fit = PageFit::None;
    m_currentPageIndex = 0;
    m_pagesKnown = m_document ? m_document->pageOrder() : QStringList();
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
        } else {
            m_rightToLeft = m_document->rightToLeft;
            m_camera.setPageLayout(m_document->pageLayout ? *m_document->pageLayout
                                       : PageLayout::fromString(Settings::get(Option::pageLayout)));
            m_camera.setCenterLocked(m_document->centerLocked);
            if (m_zoomLocked) {
                checkPagesAcross();
                recenterAcross();
            }
        }
        if (!m_document->isEdgeless() && m_document->lastAccessedPage > 0) {
            m_currentPageIndex = qMin(m_document->lastAccessedPage, 
                                       m_document->pageCount() - 1);
            
            // Defer scrollToPage to next event loop iteration
            // This ensures the widget has correct dimensions before calculating scroll position
            if (m_currentPageIndex > 0) {
                QTimer::singleShot(0, this, [this, pageToRestore = m_currentPageIndex]() {
                    if (m_document && pageToRestore < m_document->pageCount()) {
                        setPageFit(startingFit(*m_document, pageLayout()));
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
                    const PageFit fit = startingFit(*m_document, pageLayout());
                    setPageFit(fit != PageFit::None ? fit
                               : flowAxis() == Qt::Vertical ? PageFit::Width : PageFit::Page);
                    prepareNeighbours();
                }
            });
        }
    }
    
    if (m_session) {
        m_session->addView(this);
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
}

bool DocumentViewport::isReadOnly() const
{
    return m_document && m_document->isReadOnly();
}

void DocumentViewport::readOnlyChanged()
{
    update();  // with or without the button for a new page
    refreshCursor();
}

// ===== Theme / Dark Mode =====

void DocumentViewport::setAroundColor(const QColor& color)
{
    if (m_aroundColor != color) {
        m_aroundColor = color;
        applyAroundColor();
        update();
    }
}

void DocumentViewport::applyAroundColor()
{
    m_backgroundColor = m_aroundColor.isValid() ? m_aroundColor
                        : m_isDarkMode          ? QColor(64, 64, 64)
                                                : QColor(0xD0, 0xD0, 0xD0);
    m_host.setCanvasColor(m_backgroundColor);
}

void DocumentViewport::setDarkMode(bool dark)
{
    if (m_isDarkMode == dark) {
        return;
    }
    m_textBoxes->commitInlineTextEdit();  // its colours are those that were seen
    
    m_isDarkMode = dark;
    
    applyAroundColor();
    
    // PDF dark mode depends on overall dark mode. The tile style changes, so
    // new tiles are requested; old-style tiles stand in until they arrive.
    if (m_pdfDarkModeEnabled) {
        PdfTileCache::instance().bumpGeneration(pdfRequesterId());
    }

    m_links->setDarkMode(dark);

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

void DocumentViewport::setPaperDarkModeEnabled(bool enabled)
{
    if (m_paperDarkModeEnabled != enabled) {
        m_textBoxes->commitInlineTextEdit();
        m_paperDarkModeEnabled = enabled;
        update();
    }
}

PaperLook DocumentViewport::lookOfPage(const Page* page) const
{
    return page ? PaperLook::of(*page, darkMode())
        : PaperLook::ofPaper(m_document ? m_document->defaultBackgroundColor : QColor(Qt::white), darkMode());
}

PaperLook DocumentViewport::lookOf(int pageIndex, Document::TileCoord tile) const
{
    if (!m_document) {
        return lookOfPage(nullptr);
    }
    if (m_document->isEdgeless()) {
        return lookOfPage(m_document->isTileLoaded(tile) ? m_document->getTile(tile.first, tile.second) : nullptr);
    }
    if (m_document->isPageLoaded(pageIndex)) {
        return lookOfPage(m_document->page(pageIndex));
    }
    return m_document->isPdfPageAt(pageIndex) ? PaperLook::ofPdf(darkMode()) : lookOfPage(nullptr);
}

PaperLook DocumentViewport::lookOfObject(const InsertedObject* object) const { return m_objectTool->lookOf(object); }

PaperLook DocumentViewport::look() const
{
    return m_document && !m_document->isEdgeless() ? lookOf(m_currentPageIndex, {}) : lookOfPage(nullptr);
}

void DocumentViewport::noteLook()
{
    if (const PaperLook now = look(); now != m_look) {
        m_look = now;
        QMetaObject::invokeMethod(this, [this] {
            updateToolCursor();
            emit lookChanged();
        }, Qt::QueuedConnection);
    }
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

void DocumentViewport::setPageLayout(const PageLayout& layout)
{
    stopCoasting();
    if (m_camera.pageLayout() == layout) {
        return;
    }
    const int page = m_currentPageIndex;
    const QPointF at = documentToViewport(pageRect(page).topLeft());
    const Qt::Orientation axis = m_camera.flowAxis();
    m_camera.setPageLayout(layout);
    checkPagesAcross();
    // Down and down again: the page stays at its height. Otherwise it is shown anew.
    if (axis == Qt::Vertical && m_camera.flowAxis() == Qt::Vertical) {
        putPageBack(page, at);
    } else if (m_document && !m_document->isEdgeless()) {
        scrollToPage(page);
    }
    update();
    emitScrollFractions();
    emit pageLayoutChanged();
}

void DocumentViewport::choosePageLayout(const PageLayout& layout)
{
    const bool wasDown = flowAxis() == Qt::Vertical;
    setPageLayout(layout);
    Settings::set(Option::pageLayout, layout.toString());
    if (m_fit != PageFit::None) {
        const bool down = flowAxis() == Qt::Vertical;
        setPageFit(down == wasDown ? m_fit : down ? PageFit::Width : PageFit::Page);
    }
}

void DocumentViewport::setRightToLeft(bool on)
{
    if (m_document && !isReadOnly() && m_document->rightToLeft != on) {
        m_document->rightToLeft = on;
        m_document->markModified();  // tells all views, this one too
        readingDirectionChanged();
    }
}

void DocumentViewport::readingDirectionChanged()
{
    if (!m_document || m_rightToLeft == m_document->rightToLeft) {
        return;
    }
    stopCoasting();
    m_rightToLeft = m_document->rightToLeft;
    if (!m_document->isEdgeless()) {
        if (m_camera.flowAxis() == Qt::Horizontal || m_camera.pagesAcross() > 1) {
            scrollToPage(m_currentPageIndex);  // it is somewhere else now
        }
        emitScrollFractions();
        emit pageLayoutChanged();
    }
}

void DocumentViewport::putPageBack(int pageIndex, QPointF at)
{
    if (!m_document || m_document->isEdgeless() || pageIndex < 0) {
        return;
    }
    m_camera.setGroup(m_camera.groupOf(pageIndex));
    m_camera.setPan(pageRect(pageIndex).topLeft() - at / m_camera.zoom());
    recenterAcross();
    clampPanOffset();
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

void DocumentViewport::checkPagesAcross()
{
    if (pageLayout().across != PageLayout::Across::WhatFits || !m_document
        || m_document->isEdgeless()) {
        return;
    }
    // If the zoom follows the view, the question is whether a second page fits
    // beside one that is as large as it could be alone.
    const qreal zoom = m_fit == PageFit::None ? m_camera.zoom()
                                              : m_camera.fitZoom(m_fit, m_currentPageIndex, 1);
    const int page = m_currentPageIndex;
    const QPointF at = documentToViewport(pageRect(page).topLeft());
    if (m_camera.setTwoAcross(m_camera.twoFitAcross(zoom))) {
        putPageBack(page, at);
        update();
        emit panChanged(m_camera.pan());
        emitScrollFractions();
    }
}

void DocumentViewport::setZoomLocked(bool locked)
{
    if (m_zoomLocked == locked) {
        return;
    }
    // Commit the visible frame before freezing its scale, even mid-pinch.
    onGestureTimeout();
    stopCoasting();
    if (locked) {
        m_fit = PageFit::None;
    }
    m_zoomLocked = locked;
}

bool DocumentViewport::refusesZoom()
{
    if (m_zoomLocked) {
        emit zoomRefused();
    }
    return m_zoomLocked;
}

void DocumentViewport::setCenterLocked(bool locked)
{
    if (centerLocked() == locked || !m_document || m_document->isEdgeless()) {
        return;
    }
    onGestureTimeout();
    stopCoasting();
    m_camera.setCenterLocked(locked);
    updateCurrentPageIndex();
    emit panChanged(m_camera.pan());
    emitScrollFractions();
    update();
}

void DocumentViewport::setPageFit(PageFit fit)
{
    if (fit == PageFit::Width) {
        zoomToWidth();
    } else if (fit == PageFit::Page) {
        zoomToFit();
    } else {
        m_fit = fit;
    }
}

bool DocumentViewport::refit(qreal top)
{
    if (m_fit == PageFit::None || !m_document || m_document->isEdgeless()) {
        return false;
    }
    // Not under the user's hands. The keyboard of a tablet makes the view smaller
    // while a text box is being typed in.
    if (isTyping() || toolGestureInFlight()) {
        return false;
    }
    checkPagesAcross();
    const qreal zoom = m_camera.fitZoom(m_fit, m_currentPageIndex);
    if (zoom <= 0 || qFuzzyCompare(zoom, m_camera.zoom())) {
        return true;
    }
    // Relative to the page: with one at a time, where it is depends on the zoom
    const QPointF middle = viewportCenter() - pagePosition(m_currentPageIndex);
    applyZoom(zoom);
    const QSizeF view = visibleRect().size();
    QPointF pan = middle - QPointF(view.width(), view.height()) / 2.0;
    if (m_fit == PageFit::Width) {
        pan.setY(top);  // of a page that goes on below, the line at the top stays
    }
    m_camera.setPan(pagePosition(m_currentPageIndex) + pan);
    clampPanOffset();
    recenterAcross();
    if (!centerLocked() && !m_camera.isSingle() && m_camera.flowAxis() == Qt::Vertical) {
        // It is this page that fits. A wider one elsewhere would have moved it to the side.
        m_camera.setPanX(m_camera.groupRect(m_camera.groupOf(m_currentPageIndex)).center().x() - view.width() / 2.0);
    }
    updateCurrentPageIndex();
    return true;
}

void DocumentViewport::recenterAcross()
{
    if (m_camera.recenterAcross()) {
        emit panChanged(m_camera.pan());
    }
}

// ===== Document Change Notifications =====

void DocumentViewport::notifyDocumentStructureChanged(int firstChangedPage)
{
    // Page count or sizes changed from firstChangedPage on: the camera
    // rebuilds only that part of the layout on the next query.
    m_camera.invalidateLayoutFrom(firstChangedPage);
    if (m_camera.isSingle() || centerLocked()) {
        clampPanOffset();  // the page it is on may be elsewhere
    }
    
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
    if (isReadOnly() && tool != ToolType::Laser) {  // which changes nothing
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
    if ((tool == ToolType::Eraser || tool == ToolType::Lasso) && shapeKind() != Shape::Kind::None) {
        m_penTool->cancelStraightLine();  // or what is pulled open would become a line
        m_penTool->setShapeKind(Shape::Kind::None);
        emit shapeKindChanged();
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
    m_addPageCursor = false;
    
    // Update cursor based on tool and page type
    refreshCursor();
    
    // Repaint for tool-specific visuals (eraser cursor, etc.)
    update();
    
    emit toolChanged(tool);
}

void DocumentViewport::followTools()
{
    static_assert(ToolState::kMinEraser == ERASER_MIN_SIZE_DOC_UNITS
                  && ToolState::kMaxEraser == ERASER_MAX_SIZE_DOC_UNITS);
    if (m_toolChoice) {
        return;
    }
    m_toolChoice = new ToolChoice(this);
    const auto follow = [this] {
        const ToolState& tools = ToolState::instance();
        const ToolState::Width pen = m_toolChoice->width(Kit::Pen);
        const auto colors = [this](Kit kit) { return std::pair(m_toolChoice->seen(kit, false), m_toolChoice->seen(kit, true)); };
        const auto [penOnLight, penOnDark] = colors(Kit::Pen);
        m_penTool->setPenColors(penOnLight, penOnDark);
        setPenThickness(pen.width);
        setPenMinStrokeWidth(pen.min);
        const auto [markerOnLight, markerOnDark] = colors(Kit::Marker);
        m_penTool->setMarkerColors(markerOnLight, markerOnDark);
        setMarkerThickness(m_toolChoice->width(Kit::Marker).width);
        const auto [highlighterOnLight, highlighterOnDark] = colors(Kit::Highlighter);
        m_highlighter->setHighlighterColors(highlighterOnLight, highlighterOnDark);
        setAutoHighlightStyle(tools.highlightStyle());
        setHighlightOnRelease(tools.highlightOnRelease());
        setEraserMode(tools.eraserMode());
        if (const auto eraser = ToolState::kitFor(ToolType::Eraser, tools.eraserMode())) {
            setEraserSize(m_toolChoice->width(*eraser).width);
        }
        m_laserTool->setColor(m_toolChoice->color(Kit::Laser));
        updateToolCursor();
    };
    connect(m_toolChoice, &ToolChoice::changed, this, follow);
    follow();
    const auto soften = [this] { m_penTool->setSoftStart(Settings::get(Option::softStart)); };
    Settings::instance().onChange(Option::softStart, this, soften);
    const auto hold = [this] { m_penTool->setHoldMakesShapes(Settings::get(Option::holdMakesShapes)); };
    Settings::instance().onChange(Option::holdMakesShapes, this, hold);
    hold();
    soften();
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
    if (straightLineMode() != enabled) {
        setShapeKind(enabled ? Shape::Kind::Line : Shape::Kind::None);
    }
}

Shape::Kind DocumentViewport::shapeKind() const { return m_penTool->shapeKind(); }

void DocumentViewport::setShapeKind(Shape::Kind kind)
{
    if (m_penTool->shapeKind() == kind) {
        return;
    }
    
    // If changing while drawing, cancel the current one
    if (m_penTool->isDrawingStraightLine()) {
        m_penTool->cancelStraightLine();
        update();  // Clear the preview
    }
    
    // CR-2B-2: If enabling while on Eraser, switch to Pen first
    // (shapes only work with Pen and Marker). A full tool switch, so
    // the eraser closes its pass and drops a lasso in progress.
    if (kind != Shape::Kind::None && m_currentTool == ToolType::Eraser) {
        setCurrentTool(ToolType::Pen);
    }
    
    m_penTool->setShapeKind(kind);
    emit shapeKindChanged();
}

Shape::Kind DocumentViewport::selectedShape() const { return m_lassoTool->selectedShape().kind; }
qreal DocumentViewport::selectedShapeWidth() const { return m_lassoTool->selectedShapeWidth(); }
void DocumentViewport::setSelectedShapeWidth(qreal width) { m_lassoTool->setSelectedShapeWidth(width); }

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
    if (zoomLocked()) {
        return;
    }
    m_fit = PageFit::None;
    applyZoom(zoom);
}

void DocumentViewport::applyZoom(qreal zoom)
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
    noteMap();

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
    
    // Its beginning at that of the view, with a small margin. Across the flow what
    // is narrower than the view is centred, and what is wider stays where the user
    // had it: the page must not shift when sidebars are toggled.
    const QRectF page = pageRect(pageIndex);
    if (m_camera.isSingle()) {
        const int group = m_camera.groupOf(pageIndex);
        const QPointF pan = m_turner.startOn(group, false, m_camera.pan());
        m_camera.setGroup(group);
        m_camera.setPan(pan);
        prepareNeighbours();
    } else if (m_camera.flowAxis() == Qt::Vertical) {
        m_camera.setPanY(page.top() - qMax(10.0, m_coveredAtTop / m_camera.zoom()));
    } else {
        const qreal view = visibleRect().width();
        m_camera.setPanX(page.width() <= view ? page.center().x() - view / 2.0
                         : m_camera.isMirrored() ? page.right() + 10 - view : page.left() - 10);
    }
    recenterAcross();
    
    // Clamp to valid bounds and emit signal
    clampPanOffset();
    emit panChanged(m_camera.pan());
    
    m_currentPageIndex = pageIndex;
    if (m_camera.isSingle()) {
        refit(topOnPage());  // it may be of another size
    }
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
    
    if (m_camera.flowAxis() == Qt::Horizontal) {
        scrollToPage(pageIndex);  // sideways; what is below is up and down on the page
    }

    // Get page size and position in document coordinates
    QSizeF pageSz = m_document->pageSizeAt(pageIndex);
    QPointF pagePos = pagePosition(pageIndex);
    
    // Calculate target Y position within the page
    // Only adjust Y if specified; X is handled by centering
    qreal targetY = pagePos.y() - m_coveredAtTop / m_camera.zoom();
    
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
    recenterAcross();
    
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
    if (match.onTile()) {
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
    if (m_camera.flowAxis() == Qt::Horizontal && !visiblePages().contains(pageIndex)) {
        return false;
    }
    return docY >= viewTop + m_coveredAtTop / m_camera.zoom() + margin && docY <= viewBottom - margin;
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
    
    // It goes to the middle
    setPanOffset(targetDocPos - QPointF(width(), height()) / (2.0 * m_camera.zoom()));
    
    // Re-center horizontally to ensure proper alignment
    recenterAcross();
    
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
    if (zoomLocked()) {
        return;
    }
    stopCoasting();  // the page it is on now counts
    if (!m_document || m_document->pageCount() == 0) {
        setZoomLevel(1.0);
        return;
    }
    
    if (m_document->isEdgeless()) {
        fitEdgeless(true);
        return;
    }
    m_fit = PageFit::Page;
    checkPagesAcross();
    const qreal zoom = m_camera.fitZoom(PageFit::Page, m_currentPageIndex);
    if (zoom <= 0) {
        setZoomLevel(1.0);
        return;
    }
    applyZoom(zoom);

    // Its pages in the middle of the view
    m_camera.setGroup(m_camera.groupOf(m_currentPageIndex));
    const QSizeF view = visibleRect().size();
    m_camera.setPan(m_camera.groupRect(m_camera.groupOf(m_currentPageIndex)).center()
                    - QPointF(view.width(), view.height()) / 2.0);
    clampPanOffset();
    update();
    emit panChanged(m_camera.pan());
    emitScrollFractions();
}

void DocumentViewport::fitEdgeless(bool whole)
{
    const QRectF all = contentBounds();
    if (all.isEmpty()) {
        flyTo(1.0, QRectF(QPointF(), QSizeF(width(), height())).center());
        return;
    }
    const qreal margin = whole ? 0.05 : 0.02;  // on each side
    qreal zoom = width() * (1.0 - 2 * margin) / all.width();
    if (whole) {
        zoom = qMin(zoom, height() * (1.0 - 2 * margin) / all.height());
    }
    // A single word doesn't have to fill the screen
    zoom = qBound(minZoom(), zoom, whole ? 1.0 : MAX_ZOOM);
    flyTo(zoom, whole ? all.center() : QPointF(all.center().x(), visibleRect().center().y()));
}

// ===== A canvas from far away =====

bool DocumentViewport::isMap() const
{
    return m_document && m_document->isEdgeless() && m_camera.zoom() < nearZoom() * 0.999;
}

/// Going out that far, nothing is held any more; coming back needs to know from where.
void DocumentViewport::noteMap()
{
    const bool map = isMap();
    if (!map && m_document && m_document->isEdgeless()) {
        m_zoomBeforeMap = m_camera.zoom();
    }
    if (std::exchange(m_wasMap, map) != map) {
        if (map) {
            putDownSelection();
        }
        refreshCursor();
        emit mapChanged(map);
    }
}

QRectF DocumentViewport::contentBounds() const
{
    if (!m_document || !m_document->isEdgeless()) {
        return QRectF();
    }
    // Those at the outside say where it ends. If they are many, their borders do.
    constexpr int kMostRead = 24;
    constexpr qreal size = Document::EDGELESS_TILE_SIZE;
    const QRectF all = m_document->tilesRect();
    const QVector<Document::TileCoord> tiles = m_document->allKnownTileCoords();
    int left = INT_MAX, top = INT_MAX, right = INT_MIN, bottom = INT_MIN;
    for (const auto& [x, y] : tiles) {
        left = qMin(left, x), right = qMax(right, x), top = qMin(top, y), bottom = qMax(bottom, y);
    }
    const auto isOutside = [&](const Document::TileCoord& c) {
        return c.first == left || c.first == right || c.second == top || c.second == bottom;
    };
    if (std::count_if(tiles.cbegin(), tiles.cend(), isOutside) > kMostRead) {
        return all;
    }
    QRectF bounds;
    for (const Document::TileCoord& c : tiles) {
        const QPointF at(c.first * size, c.second * size);
        const Page* tile = isOutside(c) ? m_document->getTile(c.first, c.second) : nullptr;
        bounds |= tile ? tile->contentBounds().translated(at) : QRectF(at, QSizeF(size, size));
    }
    return bounds;
}

/// Goes there in a moment, so that one sees where that is.
void DocumentViewport::flyTo(qreal zoom, const QPointF& center)
{
    if (zoomLocked()) {
        zoom = zoomLevel();
    }
    if (!m_flight) {
        m_flight = new QVariantAnimation(this);
        m_flight->setDuration(260);
        m_flight->setEasingCurve(QEasingCurve::InOutCubic);
        connect(m_flight, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
            const qreal part = value.toReal();
            const qreal zoom = m_flightFrom.first * std::pow(m_flightTo.first / m_flightFrom.first, part);
            // Zooming in, what one goes to stays where it is on the screen
            const qreal a = 1.0 / m_flightFrom.first, b = 1.0 / m_flightTo.first;
            const qreal way = qAbs(a - b) < 1e-9 * a ? part : (a - 1.0 / zoom) / (a - b);
            showAt(part >= 1.0 ? m_flightTo.first : zoom, m_flightFrom.second + (m_flightTo.second - m_flightFrom.second) * way);
        });
        connect(m_flight, &QVariantAnimation::finished, this, &DocumentViewport::onScrollSettled);
    }
    stopCoasting();
    m_fit = PageFit::None;
    m_flightFrom = {m_camera.zoom(), visibleRect().center()};
    m_flightTo = {qBound(minZoom(), zoom, MAX_ZOOM), center};
    m_flight->setStartValue(0.0);
    m_flight->setEndValue(1.0);
    m_flight->start();
}

void DocumentViewport::showAt(qreal zoom, const QPointF& center)
{
    m_camera.setZoom(zoom);
    m_camera.setPan(center - QPointF(width(), height()) / 2.0 / m_camera.zoom());
    noteMap();
    update();
    emit zoomChanged(m_camera.zoom());
    emit panChanged(m_camera.pan());
    emitScrollFractions();
}

void DocumentViewport::showAll()
{
    if (!m_document || !m_document->isEdgeless()) {
        if (!refusesZoom()) {
            zoomToFit();
        }
        return;
    }
    const std::pair<qreal, QPointF> now = {m_camera.zoom(), visibleRect().center()};
    fitEdgeless(true);
    // Already there: back to where one was
    const bool there = qAbs(m_flightTo.first / now.first - 1.0) < 0.02
        && QLineF(m_flightTo.second, now.second).length() * now.first < 20.0;
    if (there && m_beforeAll.first > 0.0) {
        flyTo(m_beforeAll.first, m_beforeAll.second);
        m_beforeAll = {};
    } else if (!there) {
        m_beforeAll = now;
    }
}

void DocumentViewport::leaveMapAt(const QPointF& pos)
{
    const QPointF there = viewportToDocument(pos);
    flyTo(qMax(m_zoomBeforeMap, qMin(1.0, 2.0 * nearZoom())), there);
}

std::optional<QPointF> DocumentViewport::wayToContent() const
{
    if (!m_document || !m_document->isEdgeless()) {
        return std::nullopt;
    }
    const QRectF view = visibleRect();
    constexpr qreal size = Document::EDGELESS_TILE_SIZE;
    std::optional<QPointF> nearest;
    qreal best = 0.0;
    for (const Document::TileCoord& c : m_document->allKnownTileCoords()) {
        QRectF area(c.first * size, c.second * size, size, size);
        // A tile can be nearly empty. One that is loaded says what it has.
        const Page* tile = m_document->isTileLoaded(c) ? m_document->getTile(c.first, c.second) : nullptr;
        if (tile) {
            const QRectF content = tile->contentBounds();
            if (content.isEmpty()) {
                continue;
            }
            area = content.translated(area.topLeft());
        }
        if (area.intersects(view)) {
            return std::nullopt;
        }
        const qreal way = QLineF(area.center(), view.center()).length();
        if (!nearest || way < best) {
            best = way;
            nearest = area.center();
        }
    }
    return nearest;
}

void DocumentViewport::goToContent()
{
    if (const std::optional<QPointF> there = wayToContent()) {
        flyTo(qBound(qMin(0.5, 1.5 * nearZoom()), m_camera.zoom(), 1.0), *there);
    }
}

void DocumentViewport::zoomToWidth()
{
    if (zoomLocked()) {
        return;
    }
    stopCoasting();  // the page it is on now counts
    if (!m_document || m_document->pageCount() == 0) {
        setZoomLevel(1.0);
        return;
    }
    if (m_document->isEdgeless()) {
        fitEdgeless(false);
        return;
    }
    m_fit = PageFit::Width;
    checkPagesAcross();
    const qreal zoom = m_camera.fitZoom(PageFit::Width, m_currentPageIndex);
    if (zoom <= 0) {
        setZoomLevel(1.0);
        return;
    }
    // The height the view is at stays
    applyZoom(zoom);

    // Center horizontally on the current page
    const int group = m_camera.groupOf(m_currentPageIndex);
    m_camera.setGroup(group);
    m_camera.setPanX(m_camera.groupRect(group).center().x() - visibleRect().width() / 2);
    clampPanOffset();
    update();
    emit panChanged(m_camera.pan());
    emitScrollFractions();
}

void DocumentViewport::zoomIn()
{
    if (refusesZoom()) {
        return;
    }
    // Zoom step factor (1.25x = 25% increase per step)
    static constexpr qreal ZOOM_STEP = 1.25;
    
    qreal newZoom = m_camera.zoom() * ZOOM_STEP;
    setZoomLevel(newZoom);
    
    // Recenter content for paged documents (no-op for edgeless)
    recenterAcross();
}

void DocumentViewport::zoomOut()
{
    if (refusesZoom()) {
        return;
    }
    // Zoom step factor (1/1.25 = 20% decrease per step)
    static constexpr qreal ZOOM_STEP = 1.25;
    
    qreal newZoom = m_camera.zoom() / ZOOM_STEP;
    setZoomLevel(newZoom);
    
    // Recenter content for paged documents (no-op for edgeless)
    recenterAcross();
}

void DocumentViewport::zoomToActualSize()
{
    if (refusesZoom()) {
        return;
    }
    setZoomLevel(1.0);
    
    // Recenter content for paged documents (no-op for edgeless)
    recenterAcross();
}

void DocumentViewport::setHorizontalScrollFraction(qreal fraction)
{
    stopCoasting();
    if (m_camera.setHorizontalScrollFraction(fraction)) {
        updateCurrentPageIndex();
        if (m_camera.isSingle()) {
            refit(topOnPage());  // another page, maybe of another size
        }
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
    // addPageButtonRect() has the button on exactly this condition (one page at a
    // time there is nothing to reserve, it finds a place of its own). The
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

void DocumentViewport::setLayersShown(const QHash<QString, bool>& shown)
{
    if (m_layersShown != shown) {
        m_layersShown = shown;
        if (shown.isEmpty()) {
            m_layersLeft.clear();
        }
        update();
        emit layersShownChanged();
    }
}

void DocumentViewport::leaveHiddenLayers()
{
    if (!m_document || m_layersShown.isEmpty()) {
        return;
    }
    // First below. The same one if there is none
    const auto nearest = [](int from, int count, const auto& shows) {
        for (int away = 0; away < count; ++away) {
            for (const int other : {from - away, from + away}) {
                if (other >= 0 && other < count && shows(other)) {
                    return other;
                }
            }
        }
        return from;
    };
    bool moved = false;
    if (m_document->isEdgeless()) {
        const auto& layers = m_document->edgelessLayers();
        const int to = nearest(m_edgelessActiveLayerIndex, int(layers.size()), [&](int i) { return showsLayer(layers[size_t(i)]); });
        if (to != m_edgelessActiveLayerIndex) {
            m_document->setEdgelessActiveLayerIndex(to);
            setEdgelessActiveLayerIndex(to);
            moved = true;
        }
    } else {
        QVector<int> pages = visiblePages();
        if (!pages.contains(m_currentPageIndex)) {
            pages += m_currentPageIndex;
        }
        for (const int index : pages) {
            Page* const on = m_document->isPageLoaded(index) ? m_document->page(index) : nullptr;
            const VectorLayer* const before = on ? on->activeLayer() : nullptr;
            if (!before) {
                continue;
            }
            const int to = nearest(on->activeLayerIndex, on->layerCount(), [&](int i) { return showsLayer(*on->layer(i)); });
            if (to != on->activeLayerIndex) {
                if (!m_layersLeft.contains(on->uuid)) {
                    m_layersLeft.insert(on->uuid, before->id);
                }
                on->activeLayerIndex = to;
                moved = true;
            }
        }
    }
    if (moved) {
        emit layerInUseChanged();
    }
}

void DocumentViewport::returnToLayers()
{
    const QHash<QString, QString> left = std::exchange(m_layersLeft, {});
    for (auto it = left.cbegin(); it != left.cend(); ++it) {
        const int index = m_document->pageIndexByUuid(it.key());
        Page* const on = index >= 0 && m_document->isPageLoaded(index) ? m_document->page(index) : nullptr;
        for (int i = 0; on && i < on->layerCount(); ++i) {
            if (on->layer(i)->id == *it) {
                on->activeLayerIndex = i;
            }
        }
    }
}

bool DocumentViewport::showsObject(const Page& on, const InsertedObject& object) const
{
    const VectorLayer* layer = on.layer(qMax(0, object.layerAffinity + 1));
    return !layer || showsLayer(*layer);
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
        
        // The object may belong to another tile than the one at the point. The one
        // on top counts, so in the opposite order of drawing.
        constexpr qreal margin = TileReach::kMargin;
        const QRectF at(docPoint, QSizeF(0, 0));
        QVector<Document::TileCoord> tiles =
            m_document->tilesInRect(at.adjusted(-margin, -margin, margin, margin));
        tiles += m_document->tilesReachingInto(at);
        std::sort(tiles.begin(), tiles.end(), Document::inDrawingOrder);
        for (auto it = tiles.crbegin(); it != tiles.crend(); ++it) {
            Page* tile = m_document->getTile(it->first, it->second);
            if (!tile) continue;
            
            const QPointF origin = StrokeTiles::tileOrigin(*it);
            if (InsertedObject* obj = tile->objectAtPoint(docPoint - origin, affinityFilter); obj && showsObject(*tile, *obj)) {
                return obj;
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
                if (InsertedObject* obj = page->objectAtPoint(pageLocal, affinityFilter); obj && showsObject(*page, *obj)) {
                    return obj;
                }
            }
        }
        
        // Fallback for objects sitting outside their page: current builds keep
        // objects contained, but documents saved before that could not. Without
        // this sweep such an object is visible yet impossible to select, since
        // the point it occupies belongs to no page (or to a different one).
        for (int neighbour : loadedPagesNear(docPoint, pageIdx)) {
            Page* page = m_document->page(neighbour);
            if (!page) continue;
            
            InsertedObject* obj = page->objectAtPoint(docPoint - pagePosition(neighbour),
                                                      page->activeLayerIndex - 1);
            if (obj && showsObject(*page, *obj)) {
                return obj;
            }
        }
    }
    
    return nullptr;
}

// ===== Add-page affordance =====
//
// A round button at the last page, so appending a page does not require opening the
// page panel or having a keyboard attached. It is painted with the pages: a widget
// had to be moved after them, and stood still while a gesture moved the page.
// InputRouter has the presses.
//
// The viewport only asks for a page. The window owns the append itself, since
// that also has to mark the owning tab modified and refresh the page panel.

QRectF DocumentViewport::lastRowRect() const
{
    if (!m_document || m_document->isEdgeless()) {
        return QRectF();
    }
    return m_camera.groupRect(m_camera.groupCount() - 1);
}

QRectF DocumentViewport::addPageButtonRect() const
{
    const QRectF pages = lastRowRect();
    if (pages.isEmpty() || isReadOnly()) {
        return QRectF();
    }
    const bool single = m_camera.isSingle();
    if (single && !m_camera.isTurning() && m_camera.group() != m_camera.groupCount() - 1) {
        return QRectF();
    }

    // Deliberately not kept inside the view the way placeFloatingBar() keeps the
    // object bars: this button belongs to the document's end and goes away with it.
    constexpr qreal size = ADD_PAGE_BUTTON_SIZE;
    const QRectF row(documentToViewport(pages.topLeft()), documentToViewport(pages.bottomRight()));
    bool beside = m_camera.flowAxis() == Qt::Horizontal;
    qreal gap = ADD_PAGE_BUTTON_GAP;
    if (single && row.height() > height() + 0.5) {
        beside = false;  // at the end of what is scrolled through
    } else if (single) {
        // Nothing to scroll to, so it has to be seen beside or below the page at
        // rest. If there is no room at all, it lies on the page's edge.
        constexpr qreal least = 4.0;
        const qreal sideways = (width() - row.width()) / 2.0;
        const qreal below = (height() - row.height()) / 2.0;
        beside = sideways >= size + 2 * least || sideways >= below;
        gap = qMin(gap, (beside ? sideways : below) - size - least);
    }

    QPointF at(row.center().x() - size / 2.0, row.bottom() + gap);
    if (beside) {
        at = QPointF(m_camera.isMirrored() ? row.left() - gap - size : row.right() + gap,
                     row.center().y() - size / 2.0);
    }
    const qreal dpr = devicePixelRatioF();
    return QRectF(std::round(at.x() * dpr) / dpr, std::round(at.y() * dpr) / dpr, size, size);
}

bool DocumentViewport::addPageButtonAt(QPointF viewportPos, qreal around) const
{
    const QRectF place = addPageButtonRect();
    return !place.isEmpty()
        && QLineF(place.center(), viewportPos).length() <= place.width() / 2.0 + around;
}

void DocumentViewport::contributeAddPageButton(OverlayList& overlays) const
{
    const QRectF place = addPageButtonRect();
    if (!place.intersects(QRectF(rect()))) {
        return;
    }
    // Looks like an ActionBarButton
    QColor ground = m_isDarkMode ? QColor(60, 60, 60) : QColor(220, 220, 220);
    if (m_addPageLook == ButtonLook::Pressed) {
        ground = ground.darker(120);
    } else if (m_addPageLook == ButtonLook::Hovered) {
        ground = ground.lighter(110);
    }
    const QPointF middle = place.center();
    overlays << Overlay::ellipse(middle, place.width() / 2.0, place.height() / 2.0, QPen(Qt::NoPen), ground);
    const QPen plus(m_isDarkMode ? QColor(Qt::white) : QColor(40, 40, 40), 2.0, Qt::SolidLine, Qt::FlatCap);
    constexpr qreal arm = 8.0;
    overlays << Overlay::line(QLineF(middle - QPointF(arm, 0), middle + QPointF(arm, 0)), plus)
             << Overlay::line(QLineF(middle - QPointF(0, arm), middle + QPointF(0, arm)), plus);
}

void DocumentViewport::setAddPageLook(ButtonLook look)
{
    if (m_addPageLook != look) {
        m_addPageLook = look;
        update();
    }
}

void DocumentViewport::requestNewPage()
{
    const int groups = m_camera.groupCount();
    const QPointer<DocumentViewport> self(this);
    emit addPageRequested();
    // One at a time, the new page would be out of sight
    if (self && m_camera.isSingle() && m_camera.groupCount() > groups) {
        turnPage(1);
    }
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

// ===== The host =====

QSize DocumentViewport::size() const { return m_host.canvasSize(); }
qreal DocumentViewport::devicePixelRatioF() const { return m_host.canvasDpr(); }
bool DocumentViewport::isVisible() const { return m_host.canvasVisible(); }
bool DocumentViewport::hasFocus() const { return m_host.canvasHasFocus(); }
void DocumentViewport::setFocus() { m_host.focusCanvas(); }

bool DocumentViewport::hostEvent(QEvent* event)
{
    switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
            m_input.mousePress(static_cast<QMouseEvent*>(event));
            return true;
        case QEvent::MouseMove:
            m_input.mouseMove(static_cast<QMouseEvent*>(event));
            return true;
        case QEvent::MouseButtonRelease:
            m_input.mouseRelease(static_cast<QMouseEvent*>(event));
            return true;
        case QEvent::TabletPress:
        case QEvent::TabletMove:
        case QEvent::TabletRelease:
            m_input.tablet(static_cast<QTabletEvent*>(event));
            return true;
        case QEvent::Wheel:
            m_input.wheel(static_cast<QWheelEvent*>(event));
            return true;
        // Of the keys only those that move the view. The shortcuts are the window's.
        case QEvent::KeyPress:
            return m_input.keyPress(static_cast<QKeyEvent*>(event));
        case QEvent::KeyRelease:
            return m_input.keyRelease(static_cast<QKeyEvent*>(event));
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
        case QEvent::TouchCancel:
        case QEvent::NativeGesture:
            return m_input.gestureEvent(event);

        case QEvent::Enter:
            m_pointerInViewport = true;
            return true;
        case QEvent::Leave:
            m_pointerInViewport = false;
            m_eraserTool->pointerLeft();
            setHovered(false);
            setAddPageLook(ButtonLook::Rests);
            return true;
        case QEvent::TabletEnterProximity:
            m_pointerInViewport = true;
            return true;
        case QEvent::TabletLeaveProximity:
            m_pointerInViewport = false;
            m_tabletHoverTimer->stop();  // no need to wait for it
            m_eraserTool->pointerLeft();
            setHovered(false);
            return true;

        case QEvent::FocusIn:
            if (m_session) {
                m_session->setActiveView(this);
            }
            return false;
        case QEvent::FocusOut:
            focusLost();
            return true;
        case QEvent::Show:
            shown();
            return true;
        case QEvent::Hide:
            hidden();
            return true;
        case QEvent::Resize:
            resized(static_cast<QResizeEvent*>(event)->oldSize());
            return true;
        case QEvent::ScreenChangeInternal:
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        case QEvent::DevicePixelRatioChange:
#endif
            // R2 Task 4.4: a screen with another DPR. Paint already uses the live
            // DPR (new tile scale, old tiles as placeholders); keep the tile budget
            // in step too, since no resize may follow.
            tellTileCacheSize();
            update();
            return false;

        case QEvent::ContextMenu:
            return contextMenu(static_cast<QContextMenuEvent*>(event));
        case QEvent::DragEnter:
        case QEvent::DragMove:
            dragged(static_cast<QDropEvent*>(event));
            return true;
        case QEvent::Drop:
            drop(static_cast<QDropEvent*>(event));
            return true;
        default:
            return false;
    }
}

void DocumentViewport::paint(QPaintDevice* device, const QRect& dirtyRect)
{
    renderFrame(*m_renderer, RenderTarget::forPaintDevice(device), dirtyRect);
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
    m_surface = m_host.createCanvasSurface();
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
        if (!std::exchange(m_coasted, false)) {
            coast();
        }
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
            delete std::exchange(m_surface, nullptr);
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
        m_host.requestPaint(rect());
    }
}

void DocumentViewport::update(const QRect& viewportRect)
{
    if (m_surface) {
        m_surface->requestFrame();
    } else {
        m_host.requestPaint(viewportRect);
    }
}

void DocumentViewport::update(const QRegion& viewportRegion)
{
    if (m_surface) {
        m_surface->requestFrame();
    } else {
        m_host.requestPaint(viewportRegion);
    }
}

// ============================================================================
// Pictures that are dragged here from another app
// ============================================================================

void DocumentViewport::dragged(QDropEvent* event)
{
    const bool takes = m_document && !isReadOnly() && ObjectSelectController::hasPictures(event->mimeData());
    event->setDropAction(Qt::CopyAction);  // or a file manager would think that it has to remove the file
    event->setAccepted(takes);
}

void DocumentViewport::drop(QDropEvent* event)
{
    dragged(event);
    if (event->isAccepted()) {
        putDownSelection();
        m_objectTool->insertPictures(event->mimeData(), SN_DRAG_POS(event));
    }
}

/// The PDF tile budget scales with what is seen of pages at once (Q2.2).
void DocumentViewport::tellTileCacheSize()
{
    const qreal dpr = devicePixelRatioF();
    PdfTileCache::instance().setViewportSize(
        pdfRequesterId(), QSize(qRound(width() * dpr), qRound(height() * dpr)), isVisible());
}

/// Centre what is narrower than the view, so that toggling a sidebar twice brings the
/// page back to where it was. Not what the user has zoomed into.
void DocumentViewport::recenterIfNarrow()
{
    const bool down = m_camera.flowAxis() == Qt::Vertical;
    const QSizeF content = totalContentSize();
    const QSizeF view = visibleRect().size();
    if (down ? content.width() < view.width() : content.height() < view.height()) {
        recenterAcross();
    }
}

void DocumentViewport::resized(const QSize& oldSize)
{
    tellTileCacheSize();
    // A widget that was hidden meanwhile gets to know of it only now
    const QSize last = std::exchange(m_lastSize, QSize(width(), height()));
    const bool wasHidden = oldSize.isEmpty() && !last.isEmpty() && last != m_lastSize;
    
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
    
    if (!m_document || oldSize.isEmpty()) {
        // No document or first resize
        
        // BUG FIX: If edgeless position restore is pending (showEvent couldn't do it
        // because widget had zero dimensions), do it now that we have valid size
        if (m_document && m_document->isEdgeless() && m_needsPositionRestore) {
            if (applyRestoredEdgelessPosition()) {
                m_needsPositionRestore = false;
            }
        }
        
        clampPanOffset();
        if (wasHidden && m_document && !m_document->isEdgeless()) {
            // It stays where it is, as it may have been sent there since
            checkPagesAcross();
            if (!refit(topOnPage())) {
                recenterIfNarrow();
            }
            updateCurrentPageIndex();
        }
        m_textBoxes->updateInlineTextEditorGeometry();
        update();
        emitScrollFractions();
        return;
    }
    
    // Keep the document point that was at the old centre at the new centre
    // (the camera clamps to the new bounds).
    const qreal top = topOnPage();
    m_camera.keepCenterAcrossResize(QSizeF(oldSize));
    if (m_surface) {
        enforceMinZoom();  // a larger view would show more tiles
    }
    
    // One page or two, and the zoom if it follows the view
    checkPagesAcross();
    if (!refit(top)) {
        recenterIfNarrow();
    }
    
    // Update current page index (visible area changed)
    updateCurrentPageIndex();
    
    // Emit signals and repaint
    emit panChanged(m_camera.pan());
    emitScrollFractions();
    update();
    
    m_textBoxes->updateInlineTextEditorGeometry();
}

// ===== Qt input events =====
// Normalisation and routing live in InputRouter (R1 Phase 2), see hostEvent().
// The hooks below are the tool-specific parts the router asks for.

bool DocumentViewport::dismissEditorsForCanvasPress()
{
    // In the new UI a click beside the text only ends typing: with the tool for text in the
    // hand it would begin another one there. Who writes with the pen goes on at once.
    const bool onlyThat = m_selectsAnything && isTyping() && m_currentTool == ToolType::ObjectSelect;
    if (isTyping())
        m_textBoxes->commitInlineTextEdit();
    return onlyThat;
}

void DocumentViewport::fingerTap(const QPointF& pos)
{
    if (!m_document || PenNearby::instance().isNear()) {
        return;  // a palm
    }
    if (isTyping()) {
        if (m_textBoxes->wordsAreLent() || !m_textBoxes->inlineEditTargetContains(pos)) {
            m_textBoxes->commitInlineTextEdit();
        }
        return;
    }
    if (isMap()) {
        leaveMapAt(pos);
        return;
    }
    if ((toolTakesFinger() && !(fingerDraws() && fingerGrabber(pos))) || addPageButtonAt(pos)) {
        return;
    }
    const QPointF docPoint = viewportToDocument(pos);
    InsertedObject* there = objectAtPoint(docPoint);
    for (int i = 0; !there && i < 4; ++i) {
        // A line of text is lower than a finger is thick
        constexpr qreal slack = SelectionHandles::kFingerSlack;
        const QPointF beside[] = {{0, -slack}, {0, slack}, {-slack, 0}, {slack, 0}};
        there = objectAtPoint(viewportToDocument(pos + beside[i]));
        there = there && there->type() == QLatin1String("textbox") ? there : nullptr;
    }
    if (there && there->type() == QLatin1String("textbox")) {
        auto* text = static_cast<TextBoxObject*>(there);
        if (m_textBoxes->useTextAt(text, docPoint, true) || isReadOnly()) {
            return;
        }
        if (selectedObjects() == QList<InsertedObject*>{there}) {
            m_textBoxes->startInlineTextEdit(text, false);
        } else {
            putDownSelection();
            m_objectTool->selectObject(there);
            update();
        }
        return;
    }
    if (isReadOnly()) {
        return;
    }
    if (hasSelectedObjects() || hasLassoSelection()) {
        putDownSelection();
        update();
    } else if (m_currentTool == ToolType::ObjectSelect && objectInsertMode() == ObjectInsertMode::Text
               && objectActionMode() == ObjectActionMode::Create) {
        m_objectTool->createTextAt(pos);
    }
}

bool DocumentViewport::fingerHold(const QPointF& pos)
{
    if (!m_selectsAnything || !m_document || isMap() || isReadOnly() || isTyping() || toolTakesFinger()
        || PenNearby::instance().isNear()) {
        return false;
    }
    if (!fingerGrabber(pos)) {
        InsertedObject* there = objectAtPoint(viewportToDocument(pos));
        if (!there) {
            return false;
        }
        putDownSelection();
        m_objectTool->selectObject(there);
        update();
        if (LinkObject::isAnnotation(there)) {
            return true;  // it stays on its text
        }
    }
    return m_input.grabWithFinger(pos);
}

void DocumentViewport::editSelectedText()
{
    TextBoxObject* text = isReadOnly() ? nullptr : m_textBoxes->selectedTextBoxForFormatting();
    if (text && !m_textBoxes->inlineEditActive()) {
        m_textBoxes->startInlineTextEdit(text, false);
    }
}

namespace {
/// In pixels. A sign is as large as 24 units of the page.
constexpr qreal kSignSlack = 4.0;
constexpr qreal kTouchTarget = 44.0;
}

bool DocumentViewport::isTyping() const { return m_textBoxes->inlineEditActive() || m_textBoxes->wordsAreLent(); }

LinkObject* DocumentViewport::linkForTap(const QPointF& pos, bool finger) const
{
    finger = finger && !fingerDraws();  // then it is a pen
    if (!m_document || (finger && (PenNearby::instance().isNear() || toolTakesFinger() || addPageButtonAt(pos)))
        || (!finger && m_currentTool == ToolType::ObjectSelect)) {
        return nullptr;  // that one selects and moves
    }
    const auto at = [&](const QPointF& off) { return dynamic_cast<LinkObject*>(objectAtPoint(viewportToDocument(pos + off))); };
    // Of what the pen or the mouse touches only the sign counts: one also writes on what is marked.
    const auto isSign = [&](const LinkObject* link) {
        int page = -1;
        Document::TileCoord tile;
        const Page* in = link && link->shouldShowIcon() ? locateObjectContainer(link->id, page, tile) : nullptr;
        if (!in) {
            return false;
        }
        const QPointF origin = m_document->isEdgeless() ? QPointF(tile.first, tile.second) * Document::EDGELESS_TILE_SIZE
                                                        : pagePosition(page);
        const qreal less = kSignSlack / m_camera.zoom();
        return link->iconRect().translated(origin).adjusted(-less, -less, less, less).contains(viewportToDocument(pos));
    };
    LinkObject* link = at({});
    if (link && (finger || isSign(link))) {
        return link;
    }
    // A sign is smaller than a finger
    const qreal slack = finger ? qMax(kSignSlack, (kTouchTarget - LinkObject::ICON_SIZE * m_camera.zoom()) / 2.0) : kSignSlack;
    for (const QPointF& off : {QPointF(-slack, 0), QPointF(slack, 0), QPointF(0, -slack), QPointF(0, slack),
                               QPointF(-slack, -slack), QPointF(slack, slack), QPointF(-slack, slack), QPointF(slack, -slack)}) {
        link = at(off);
        if (link && link->shouldShowIcon() && (finger || isSign(link))) {
            return link;
        }
    }
    return nullptr;
}

void DocumentViewport::selectOnly(InsertedObject* object)
{
    putDownSelection();
    m_objectTool->selectObject(object);
    update();
}

LinkObject* DocumentViewport::insertLink(std::unique_ptr<LinkObject> link, const QPointF& docPoint,
                                         const QVector<UndoAction::ChangedNote>& notes)
{
    return m_links->insertLink(std::move(link), docPoint, notes);
}

LinkObject* DocumentViewport::selectedLink() const { return m_links->selectedLinkForBar(); }
void DocumentViewport::setHighlightColor(const QColor& color) { m_links->setSelectedLinkRegionColor(color); }
void DocumentViewport::setHighlightStyle(int style) { m_links->setSelectedLinkRegionStyle(style); }
LinkObject* DocumentViewport::highlightSelection() { return m_highlighter->commitHighlightAnnotation(true); }

CanvasWordEditor* DocumentViewport::lendWords(std::function<void()> changed, std::function<void()> keep, std::function<void()> end)
{
    putDownSelection();
    return m_textBoxes->lendWords({std::move(changed), std::move(keep), std::move(end)});
}

void DocumentViewport::openLink(const QString& link) { m_textBoxes->openLink(link); }

void DocumentViewport::setBeside(qreal left, qreal right)
{
    if (m_camera.setBeside(left, right) && m_document) {
        if (!isTyping()) {
            recenterIfNarrow();
        }
        clampPanOffset();
        emit panChanged(m_camera.pan());
        emitScrollFractions();
        update();
    }
}

QString DocumentViewport::linkToSelection() const
{
    if (!m_document || !m_objectTool->hasSelectedObjects()) {
        return {};
    }
    const QPointF at = viewportToDocument(selectedObjectsBounds().center());
    const auto place = [](const QPointF& p) { return QStringLiteral("?x=%1&y=%2").arg(qRound(p.x())).arg(qRound(p.y())); };
    if (m_document->isEdgeless()) {
        return QStringLiteral("speedynote:canvas") + place(at);
    }
    const int page = pageAtPoint(at);
    return page < 0 ? QString()
                    : QStringLiteral("speedynote:page/") + m_document->pageUuidAt(page) + place(at - pagePosition(page));
}

void DocumentViewport::keepInlineTextEdit(bool settled) { m_textBoxes->keepInlineTextEdit(settled); }

void DocumentViewport::changeSelectedTextBox(TextBoxFormatChange change, const QVariant& value)
{
    if (!isReadOnly() && m_textBoxes->selectedTextBoxForFormatting()) {
        m_textBoxes->changeSelectedTextBox(change, value);
    }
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

bool DocumentViewport::toolGestureInFlight() const
{
    return m_penTool->gestureInFlight() || m_lassoTool->gestureInFlight()
        || m_eraserTool->isDrawingLasso() || m_objectTool->gestureInFlight();
}

void DocumentViewport::onMouseHover(QPointF viewportPos)
{
    setHovered(true);
    if (InputSystem::penIsEraser()) {
        // On Android a hovering pen is a mouse, and nobody says when it has left
        m_pointerInViewport = true;
        m_eraserIsMouse = true;
        m_tabletHoverTimer->start();
        setEraserHovers(true);
    } else if (m_eraserIsMouse || !m_tabletHoverTimer->isActive()) {  // or it is a pen that is a mouse, too
        m_eraserIsMouse = false;
        setEraserHovers(false);
    }

    // Track position for eraser cursor even when not pressing (hover)
    const QPointF oldPos = m_input.trackPointer(viewportPos);

    // The eraser cursor follows (Eraser tool only)
    m_eraserTool->hoverMoved(oldPos, viewportPos);

    // The canvas draws this one, so the canvas has to say that it is a button.
    const bool onButton = addPageButtonAt(viewportPos);
    setAddPageLook(onButton ? ButtonLook::Hovered : ButtonLook::Rests);
    if (onButton != m_addPageCursor) {
        m_addPageCursor = onButton;
        m_offPageHoverCursor = false;
        if (onButton) {
            showCursor(Qt::PointingHandCursor);
        } else {
            refreshCursor();
        }
    }
    if (onButton) {
        return;
    }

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
            showCursor(Qt::OpenHandCursor);
        } else {
            refreshCursor();
        }
    }

    // Tools whose cursor depends on what is under the pointer (PDF links,
    // refused drags) refresh it on every move; the transition above is too
    // coarse to catch that.
    if (!offPageHover) {
        controllerFor(m_input.effectiveTool())->hover(viewportPos);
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

    setHovered(m_pointerInViewport);
    setEraserHovers(m_pointerInViewport && eraserEnd);

    // The eraser cursor follows the pen (Eraser tool, or the eraser end)
    m_eraserTool->stylusHover(viewportPos, eraserEnd);
}

bool DocumentViewport::contextMenu(QContextMenuEvent* event)
{
    m_textBoxes->clearContextMenuTargetsInlineEditor();

    // Right-clicking something on the canvas is not a request for canvas actions.
    // Unlike the pointer handlers this needs no gesture check: a menu request
    // is never part of one.
    if (m_host.uiAt(event->pos())) {
        event->ignore();
        return true;
    }

    if (controllerFor(m_currentTool)->contextMenu(event->pos(), event->globalPos())) {
        event->accept();
        return true;
    }
    return false;
}

void DocumentViewport::showObjectContextMenu(const QPoint& globalPos)
{
    m_host.showMenu(objectContextMenu(), globalPos, m_isDarkMode);
}

CanvasMenu DocumentViewport::objectContextMenu()
{
    // Copy and Delete go through the policy functions rather than straight to
    // the object clipboard, so this menu, the action bar and Ctrl+C / Delete
    // cannot disagree about what the selection means.
    const auto copy = [this] { handleCopyAction(); };
    const auto remove = [this] { handleDeleteAction(); };
    CanvasMenu menu;

    // A link object's copyable content is its text, and its slots mean nothing
    // at a second location, so it gets its own menu rather than the object
    // clipboard one. Same reasoning as the action bar's Copy.
    if (LinkObject* link = m_links->selectedLinkForBar()) {
        // Copying an annotation with no description is a silent no-op, which is
        // worse to click than a greyed entry.
        menu.add(tr("Copy Text"), copy, !link->description.isEmpty());
        menu.addSeparator();
        menu.add(tr("Delete"), remove);
        return menu;
    }

    const QList<InsertedObject*>& selected = m_objectTool->selectedObjects();
    menu.add(tr("Cut"), [copy, remove] { copy(); remove(); }, !selected.isEmpty());
    menu.add(tr("Copy"), copy, !selected.isEmpty());
    menu.add(tr("Paste"), [this] { pasteForObjectSelect(); });
    menu.addSeparator();
    if (selected.size() == 1 && selected.first()->type() == QLatin1String("textbox")) {
        menu.add(tr("Edit Text"), [this, id = selected.first()->id] {
            InsertedObject* object = objectById(id);
            if (object && object->type() == QLatin1String("textbox"))
                m_textBoxes->startInlineTextEdit(static_cast<TextBoxObject*>(object), false);
        });
        menu.addSeparator();
    }
    menu.add(tr("Delete"), remove, !selected.isEmpty());
    return menu;
}

void DocumentViewport::showTextSelectionContextMenu(const QPoint& globalPos)
{
    m_host.showMenu(textSelectionContextMenu(), globalPos, m_isDarkMode);
}

CanvasMenu DocumentViewport::textSelectionContextMenu()
{
    CanvasMenu menu;
    menu.add(tr("Copy"), [this] { handleCopyAction(); });
    return menu;
}

void DocumentViewport::focusLost()
{
    // Held keys, deferred view gestures and an off-page pan all wait for
    // releases that can no longer arrive.
    m_input.focusLost();
    m_panTool->forgetDrag();

    if (m_objectTool->hasActiveObjectPointerGesture()) {
        m_objectTool->cancelObjectPointerGesture();
    }
}

void DocumentViewport::hidden()
{
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[DocumentViewport] hidden - clearing gesture state"
             << "wasActive:" << m_gesture.isActive();
#endif
    if (isTyping())
        m_textBoxes->commitInlineTextEdit();
    m_highlighter->commitHighlightAdjust();
    stopCoasting();  // a page that slides into place is there now
    
    // BUG-A005 v4 FIX: Clear gesture state when viewport is hidden
    // When user goes to launcher and comes back, any stale gesture state
    // would block new gestures (beginZoomGesture returns early if isActive())
    if (m_gesture.isActive()) {
        m_gesture.reset();
        m_gestureTimeoutTimer->stop();
        m_camera.setTurning(false);
    }
    
    m_input.viewportHidden();
    m_panTool->forgetDrag();
    m_laserTool->clear();
    setHovered(false);

    if (m_objectTool->hasActiveObjectPointerGesture()) {
        m_objectTool->cancelObjectPointerGesture();
    }
    
    // Release stroke cache when hidden (reclaim memory while not visible)
    m_penTool->releaseCaches();
    if (m_surface) {
        m_surface->renderer().trimToView();
    }
    tellTileCacheSize();
}

void DocumentViewport::shown()
{
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[DocumentViewport] shown - starting touch cooldown";
#endif
    
    // Start touch cooldown period
    // After sleep/wake or tab switching, Android may send stale touch events
    // that can crash Qt's touch event processing. Reject all touch events
    // for a brief period to let the system stabilize.
    m_input.startTouchCooldown();
    tellTileCacheSize();
    
    // BUG FIX: For edgeless documents with saved position, set pan offset NOW
    // before the first paint.
    if (m_document && m_document->isEdgeless() && m_needsPositionRestore) {
        if (applyRestoredEdgelessPosition()) {
            m_needsPositionRestore = false;
        }
        // If restore failed (invalid dimensions), resizeEvent will handle it
    }
    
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
        stopCoasting();
        if (m_gesture.isActive()) {
            m_gesture.reset();
            m_gestureTimeoutTimer->stop();
            m_camera.setTurning(false);
        }
        
        // Start touch cooldown - reject touches briefly to let system stabilize
        m_input.startTouchCooldown();
    }
}
#endif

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
    if (zoomLocked() && zoomLevel() >= minZoom()) {
        return;
    }
    stopCoasting();
    // The camera keeps the document point under viewportPt fixed and clamps.
    m_fit = PageFit::None;
    const qreal oldZoom = m_camera.zoom();
    if (!m_camera.zoomAt(newZoom, viewportPt, qMin(minZoom(), MIN_ZOOM))) {
        return;
    }
    
    updateCurrentPageIndex();
    
    checkPagesAcross();
    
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
    if (!isVisible() || !m_host.canvasEnabled()) {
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
    setFocus();
    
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
    // The centroid still moves the page with two fingers when scaling is off.
    m_camera.updateZoomGesture(m_gesture.view, zoomLocked() ? 1.0 : scaleFactor, centerPoint,
                               m_surface ? minZoom() : qMin(minZoom(), MIN_ZOOM));
    
    // Two fingers that move the page never keep quite the same distance. More than that is meant.
    if (m_zoomLocked && m_gesture.refused > 0.0) {
        m_gesture.refused *= scaleFactor;
        if (m_gesture.refused > 1.25 || m_gesture.refused < 0.8) {
            m_gesture.refused = 0.0;
            emit zoomRefused();
        }
    }
    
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
    if (!qFuzzyCompare(finished.targetZoom, finished.startZoom)) {
        m_fit = PageFit::None;
    }
    // One page at a time it comes to rest where it belongs, and slides there
    QPointF letGo;
    if (m_camera.isSingle()) {
        m_camera.showGesture(finished);
        letGo = m_camera.pan() - m_camera.groupRect(m_camera.group()).topLeft();
        m_camera.setZoom(finished.startZoom);
        m_camera.setPan(finished.startPan);
    }
    m_camera.applyGesture(finished, minZoom());
    noteMap();
    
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
    
    checkPagesAcross();  // the zoom has changed
    if (m_camera.isSingle()) {
        const QPointF rest = m_camera.pan();
        const QPointF from = m_camera.groupRect(m_camera.group()).topLeft() + letGo;
        if (QLineF(from, rest).length() * m_camera.zoom() > 2.0) {
            m_camera.setPan(from);
            slideTo(m_camera.group(), rest);
        }
    }
    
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
    if (startPan()) {
        // Grab keyboard focus to receive keyReleaseEvent when modifier is released
        setFocus();
    }
}

bool DocumentViewport::startPan()
{
    if (m_gesture.isActive()) {
        return false;  // Already in gesture
    }
    
    // Safety check: don't start gesture if widget is not in a valid state
    if (!isVisible() || !m_host.canvasEnabled()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[DocumentViewport] beginPanGesture BLOCKED - widget not visible/enabled";
#endif
        return false;
    }
    
    // Capture current viewport as cached frame for fast shifting
    QPixmap frame = grabOpaqueViewport();
    m_gesture.view = m_camera.beginGesture(ViewGesture::Pan);
    m_gesture.cachedFrame = frame;
    // Store device pixel ratio for correct positioning on high-DPI displays
    m_gesture.frameDevicePixelRatio = m_gesture.cachedFrame.devicePixelRatio();
    if (m_camera.isSingle()) {
        m_turner.beginDrag();
        m_camera.setTurning(true);
    }
    
    // Start timeout timer (fallback for gesture end detection)
    m_gestureTimeoutTimer->start(GESTURE_TIMEOUT_MS);
    return true;
}

void DocumentViewport::updatePanGesture(QPointF panDelta)
{
    // Auto-begin gesture if not already active
    if (!m_gesture.isActive()) {
        beginPanGesture();
    }
    
    // Accumulate pan offset (additive). Unclamped here so the visual
    // feedback shows the raw pan; the end of the gesture clamps.
    if (m_camera.isTurning() && !m_gesture.coasting) {
        m_gesture.view.targetPan = m_turner.drag(panDelta);
        grabPageBeside();
    } else {
        m_camera.updatePanGesture(m_gesture.view, panDelta);
    }
    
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
    const bool turned = m_camera.isTurning();
    m_camera.setTurning(false);
    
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
    } else if (m_loader || turned) {
        preloadStrokeCaches();  // only evicts: the pan itself loaded pages
    }
    if (turned) {
        refit(topOnPage());  // the page may be of another size
    }
}

void DocumentViewport::coastPanGesture(QPointF velocity)
{
    if (m_gesture.view.type != ViewGesture::Pan) {
        return;  // Not in pan gesture
    }
    if (m_gesture.glide.active()) {
        return;  // on its way already, as after a pinch of which the second finger lifts now
    }
    if (m_camera.isTurning() && !m_gesture.coasting) {
        const QPointF pan = m_gesture.view.targetPan;
        const int group = m_turner.release(pan, velocity);
        const QPointF rest = m_camera.restingPan(group, pan);
        if (group != m_camera.group() || rest != pan) {
            m_camera.setGroup(group);
            glide(pan, rest);
            return;
        }
    }
    if (!m_gesture.momentum.start(velocity)) {
        endPanGesture();
        return;
    }
    startCoasting();
}

void DocumentViewport::startCoasting()
{
    m_gesture.coasting = true;
    m_coastStart = InputSystem::nowNs();
    m_coastMs = 0.0;
    m_coastFrameMs = 0.0;
    update();
}

void DocumentViewport::glide(QPointF from, QPointF to)
{
    m_gesture.view.targetPan = from;
    m_gesture.glide.start(from, to, m_turner.slideMs(from, to));
    startCoasting();
}

void DocumentViewport::slideTo(int group, QPointF pan)
{
    const QPointF from = m_camera.pan();
    if (!startPan()) {
        m_camera.setGroup(group);
        setPanOffset(pan);
        return;
    }
    grabPageBeside(group, pan);
    m_camera.setGroup(group);
    glide(from, pan);
}

bool DocumentViewport::turnPage(int by)
{
    stopCoasting();
    if (!m_document || m_document->isEdgeless() || m_document->pageCount() == 0) {
        return false;
    }
    const int group = m_camera.groupOf(m_currentPageIndex) + by;
    if (group < 0 || group >= m_camera.groupCount()) {
        return false;
    }
    if (m_camera.isSingle()) {
        slideTo(group, m_turner.startOn(group, false, m_camera.pan()));
    } else {
        scrollToPage(m_camera.firstPageOf(group));
        emitScrollFractions();
    }
    return true;
}

bool DocumentViewport::fitsBesideCards() const
{
    return m_camera.hasBeside() && m_camera.contentRect().width() <= visibleRect().width() + 1.0;
}

bool DocumentViewport::fitsAcross() const
{
    constexpr int kPhone = 600;
    if (!m_selectsAnything || !m_document || !m_document->isEdgeless() || width() >= kPhone) {
        return false;
    }
    const QRectF view = visibleRect();
    const qreal slack = 2.0 / zoomLevel();
    const Document::TileCoord first = m_document->tileCoordForPoint(view.topLeft());
    const Document::TileCoord last = m_document->tileCoordForPoint(view.bottomRight());
    constexpr int kMostTiles = 64;  // far out it is a map, not a notepad
    if ((last.first - first.first + 3) * (last.second - first.second + 3) > kMostTiles) {
        return false;
    }
    for (int x = first.first - 1; x <= last.first + 1; ++x) {
        for (int y = first.second - 1; y <= last.second + 1; ++y) {
            if (!m_document->isTileLoaded({x, y})) {
                if (m_document->tileExistsOnDisk({x, y})) {
                    return false;  // it isn't known yet
                }
                continue;
            }
            const Page* tile = m_document->getTile(x, y);
            const qreal left = qreal(x) * Document::EDGELESS_TILE_SIZE;
            const auto fits = [&](const QRectF& what) {
                return what.isEmpty() || (left + what.left() >= view.left() - slack && left + what.right() <= view.right() + slack);
            };
            for (const auto& layer : tile->vectorLayers) {
                if (showsLayer(*layer) && !fits(layer->boundingBox())) {
                    return false;
                }
            }
            for (const auto& object : tile->objects) {
                if (!fits(object->boundingRect())) {
                    return false;
                }
            }
        }
    }
    return true;
}

QPointF DocumentViewport::alongPages(QPointF delta) const
{
    if (m_camera.isSingle()) {
        return delta;  // sideways it turns, and up and down it stays on the page
    }
    if (m_camera.flowAxis() == Qt::Vertical) {
        delta.setX(0);
    } else if (totalContentSize().height() <= visibleRect().height()) {
        delta.setY(0);
    }
    return delta;
}

bool DocumentViewport::wheelTurns(PageTurner::Wheel& event)
{
    if (!m_document || m_document->isEdgeless() || m_camera.flowAxis() == Qt::Vertical) {
        return false;
    }
    if (!m_camera.isSingle()) {
        // A row that is no higher than the view: up and down is back and on
        if (std::abs(event.delta.y()) > std::abs(event.delta.x())
            && totalContentSize().height() <= visibleRect().height()) {
            const qreal on = m_camera.isMirrored() ? -event.delta.y() : event.delta.y();
            event.delta = QPointF(on, 0);
        }
        return false;
    }
    if (m_turner.padSetsOut(event)) {
        stopCoasting();
    }
    const PageTurner::Pad pad = m_turner.pad(event);
    if (pad == PageTurner::Pad::Grabs) {
        if (startPan()) {
            letPanTurnPages();
            updatePanGesture(event.delta);
        }
        return true;
    }
    // Something else may have ended the gesture, or have the page
    if (pad == PageTurner::Pad::Drags || pad == PageTurner::Pad::LetsGo) {
        if (!isPanGestureActive() || m_gesture.coasting) {
            return true;
        }
        if (pad == PageTurner::Pad::Drags) {
            updatePanGesture(event.delta);
        } else {
            coastPanGesture(m_turner.padVelocity(event.ms));
        }
        return true;
    }
    if (pad == PageTurner::Pad::Waits || event.delta.isNull()) {
        return true;
    }
    if (m_gesture.isActive() && !m_gesture.coasting) {
        return true;  // a finger has the page
    }
    if (m_gesture.glide.active() && std::abs(event.steps) < 0.99) {
        // The rest of a movement that has turned the page. Only another full step of
        // a wheel is quicker than the slide.
        m_turner.wheelWhileSliding(event.ms);
        return true;
    }
    stopCoasting();
    const PageTurner::Move move = m_turner.wheel(event);
    if (move.turn == 0) {
        if (move.pan != m_camera.pan()) {
            setPanOffset(move.pan);
        }
        return true;
    }
    const int group = m_camera.group() + move.turn;
    if (group >= 0 && group < m_camera.groupCount()) {
        slideTo(group, m_turner.startOn(group, move.turn < 0, m_camera.pan()));
    }
    return true;
}

void DocumentViewport::prepareNeighbours()
{
    if (m_camera.isSingle()) {
        requestNeighbourPdfBases();
        preloadStrokeCaches();
    }
}

void DocumentViewport::grabPageBeside()
{
    if (m_gesture.cachedFrame.isNull()) {
        return;  // drawn live
    }
    const int group = m_turner.groupBeside(m_gesture.view.targetPan);
    if (group >= 0) {
        grabPageBeside(group, m_camera.restingPan(group, m_gesture.view.targetPan));
    }
}

void DocumentViewport::grabPageBeside(int group, QPointF pan)
{
    if (m_gesture.cachedFrame.isNull() || group == m_gesture.besideGroup || group == m_camera.group()) {
        return;
    }
    takePageBeside(group, pan);
}

void DocumentViewport::takePageBeside(int group, QPointF pan)
{
    // A normal frame of that page, as if the view were there already
    const ViewGesture gesture = std::exchange(m_gesture.view, ViewGesture());
    const int here = m_camera.group();
    const QPointF from = m_camera.pan();
    m_camera.setTurning(false);
    m_camera.setGroup(group);
    m_camera.setPan(pan);
    m_gesture.besideFrame = grabOpaqueViewport();
    m_gesture.besideGroup = group;
    m_gesture.besidePan = pan;
    m_gesture.besideIsOld = false;
    m_camera.setPan(from);
    m_camera.setGroup(here);
    m_camera.setTurning(true);
    m_gesture.view = gesture;
}

void DocumentViewport::stopCoasting()
{
    if (m_flight) {
        m_flight->stop();
    }
    if (m_gesture.coasting) {
        endPanGesture();
    }
}

void DocumentViewport::coast()
{
    if (!m_gesture.moves()) {
        return;
    }
    const qreal now = (InputSystem::nowNs() - m_coastStart) / 1.0e6;
    const qreal ms = now - m_coastMs;
    if (m_gesture.glide.active()) {
        m_gesture.view.targetPan = m_gesture.glide.advance(ms);
    } else {
        m_camera.updatePanGesture(m_gesture.view, m_gesture.momentum.advance(ms));
        if (m_camera.isTurning()) {
            // Up to the edge of the page, and no further by itself
            m_gesture.view.targetPan = m_camera.restingPan(m_camera.group(), m_gesture.view.targetPan);
        }
    }
    m_coastMs = now;
    m_gestureTimeoutTimer->start(GESTURE_TIMEOUT_MS);
}

DocumentViewport::ShownView DocumentViewport::shownView() const
{
    const ViewGesture& gesture = m_gesture.view;
    if (!m_gesture.isActive() || gesture.startZoom <= 0 || gesture.targetZoom <= 0) {
        return {m_camera.zoom(), m_camera.pan()};
    }
    return {gesture.targetZoom, ViewportCamera::gesturePan(gesture)};
}

void DocumentViewport::beginFrame()
{
    if (m_surface) {  // without, m_coastTimer moves it between the frames
        coast();
        m_coasted = true;
    }
}

void DocumentViewport::coastOn()
{
    if (!m_gesture.coasting) {
        return;
    }
    if (!m_gesture.moves()) {
        // This frame showed the page at rest. Not from inside a paint: ending the
        // gesture tells the rest of the window.
        QTimer::singleShot(0, this, [this] {
            if (m_gesture.coasting && !m_gesture.moves()) {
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
    const qreal rate = m_host.canvasScreen() ? m_host.canvasScreen()->refreshRate() : 0.0;
    m_coastFrameMs += 1000.0 / (rate >= 20.0 && rate <= 500.0 ? rate : 60.0);
    const qreal now = (InputSystem::nowNs() - m_coastStart) / 1.0e6;
    m_coastFrameMs = qMax(m_coastFrameMs, now);  // late: not two in a row to catch up
    m_coastTimer->start(qRound(m_coastFrameMs - now));
}

void DocumentViewport::onGestureTimeout()
{
    // Timeout reached - end the active gesture
    if (m_gesture.view.type == ViewGesture::Zoom) {
        endZoomGesture();
    } else if (m_gesture.view.type == ViewGesture::Pan) {
        endPanGesture();
    }
}

// ===== Touch Gesture Mode (Task TG.1) =====

void DocumentViewport::setTouchGestureMode(TouchGestureMode mode)
{
    m_input.setTouchMode(mode);
}

TouchGestureMode DocumentViewport::touchGestureMode() const
{
    return m_input.touchMode();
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
    // Q1.4: visible +-2 pages (+-4 with two side by side).
    const int range = 2 * m_camera.pagesAcross();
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
    // For the page that is being turned to: its picture was taken without this
    if (const int beside = m_gesture.besideGroup; beside >= 0 && !m_gesture.cachedFrame.isNull()) {
        for (int pageIndex = m_camera.firstPageOf(beside); pageIndex <= m_camera.lastPageOf(beside); ++pageIndex) {
            const PdfPageRef ref = pdfPageRefFor(m_document->page(pageIndex));
            if (ref.pdfPage != pdfPage || ref.pdfPath != pdfPath) {
                continue;
            }
            // Once for all tiles that come now: each time it is a whole frame
            if (!std::exchange(m_gesture.besideIsOld, true)) {
                QTimer::singleShot(40, this, [this] {
                    if (m_gesture.besideIsOld && m_gesture.besideGroup >= 0 && !m_gesture.cachedFrame.isNull()) {
                        takePageBeside(m_gesture.besideGroup, m_gesture.besidePan);
                        update();
                    }
                });
            }
            break;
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
    m_residency.updatePaged(m_document, first, last, m_camera.zoom(), devicePixelRatioF());
}

void DocumentViewport::evictDistantTiles()
{
    // Edgeless with lazy loading only
    if (!m_document || !m_document->isEdgeless() || !m_document->isLazyLoadEnabled()) {
        return;
    }

    // The GPU canvas shows a gesture's view, not yet the camera's, and loads a ring
    // around the tiles it draws.
    const bool live = m_loader && m_gesture.isActive();
    QRectF view = live ? m_lastView : visibleRect();
    if (const qreal most = m_residency.tilesAcross() * Document::EDGELESS_TILE_SIZE; view.width() > most || view.height() > most) {
        // From far away: what one would come back to
        const QPointF middle = view.center();
        view = QRectF(middle - QPointF(most, most) / 4.0, QSizeF(most, most) / 2.0);
    }
    const qreal reach = !m_loader ? 0.0 : Document::EDGELESS_TILE_SIZE + EDGELESS_STROKE_MARGIN;
    m_residency.evictDistantTiles(m_document, view, m_camera.zoom(), devicePixelRatioF(), reach);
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

bool DocumentViewport::isInUse() const
{
    return m_input.pointerActive();
}

QVector<Document::TileCoord> DocumentViewport::visibleTiles() const
{
    QVector<Document::TileCoord> tiles;
    if (m_document && m_document->isEdgeless() && !isMap()) {
        const QVector<Document::TileCoord> all = m_document->tilesInRect(m_camera.visibleRect());
        std::copy_if(all.cbegin(), all.cend(), std::back_inserter(tiles), [this](const Document::TileCoord& tile) { return m_document->isTileLoaded(tile); });
    }
    return tiles;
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
        setFocus();
    }
    m_session->setActiveView(this);
    
    // Start the pointer sequence (active, source, position, eraser end)
    m_input.beginPointer(pe);
    emit useBegins();
    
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
    if (m_input.armOffPagePan(pe) || isMap()) {
        return;
    }
    leaveHiddenLayers();
    
    // R1 Phase 4: the sequence belongs to the controller of the tool it
    // starts with (the eraser end selects the eraser), until its release.
    // A finger that takes hold of something selected does so with any tool.
    ToolController* const grabs = pe.source == PointerEvent::Touch && (m_input.isFingerGrabbing() || !toolTakesFinger()) ? fingerGrabber(pe.viewportPos) : nullptr;
    m_pointerOwner = grabs ? grabs : controllerFor(m_input.effectiveTool());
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
    case ToolType::Laser:
        return m_laserTool.get();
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
    // Fixed order within each overlay slot: pen, lasso, objects, eraser, laser (the
    // Highlighter's text selection is drawn per container, not as a tool overlay)
    QVector<ToolController*> out;
    for (ToolController* c : {controllerFor(ToolType::Pen),
                              controllerFor(ToolType::Lasso),
                              controllerFor(ToolType::ObjectSelect),
                              controllerFor(ToolType::Eraser),
                              controllerFor(ToolType::Laser)}) {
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
    case ViewportEvent::DocumentModified: noteModified(); break;
    case ViewportEvent::StrokesChanged: emit strokesChanged(); break;
    case ViewportEvent::PageModified: emit pageModified(pageIndex); break;
    case ViewportEvent::LassoSelectionChanged:
        emit lassoSelectionChanged(m_lassoTool->hasSelection());
        break;
    case ViewportEvent::LassoFoundNoStrokes:
        if (m_selectsAnything) {
            selectObjectsIn(m_lassoTool->lastPath());
        }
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
    }
}

void DocumentViewport::noteModified()
{
    if (m_document && !m_document->modified) {
        m_document->markModified();
    }
    emit documentModified();
}

void DocumentViewport::removeObject(Page* container, const QString& objectId)
{
    m_session->removeObject(container, objectId);
}
void DocumentViewport::requestRepaint() { update(); }
void DocumentViewport::requestRepaint(const QRect& viewportRect) { update(viewportRect); }
void DocumentViewport::requestRepaint(const QRegion& viewportRegion) { update(viewportRegion); }
void DocumentViewport::setToolCursor(const QCursor& cursor) { showCursor(cursor); }
void DocumentViewport::showCursor(const QCursor& cursor)
{
    m_cursor = cursor;
    m_host.setCanvasCursor(cursor);
    if (m_hovered) {
        PlatformServices::instance().setPointer(&m_cursor);
    }
}
void DocumentViewport::setEraserHovers(bool hovers)
{
    if (m_input.setEraserHovers(hovers)) {
        updateToolCursor();
        update();  // its circle
    }
}
void DocumentViewport::setHovered(bool hovers)
{
    if (!hovers) {
        setEraserHovers(false);
    }
    if (m_hovered != hovers) {
        m_hovered = hovers;
        PlatformServices::instance().setPointer(hovers ? &m_cursor : nullptr);
    }
}
void DocumentViewport::updateToolCursor()
{
    if (!m_offPageHoverCursor && !m_addPageCursor) {
        refreshCursor();
    }
}
void DocumentViewport::refreshCursor()
{
    // The current tool owns the cursor (the Pan hand, the Highlighter's I-beam
    // and link hand, ObjectSelect's refusal over an undraggable annotation)
    controllerFor(m_input.effectiveTool())->updateCursor();
}
bool DocumentViewport::overlaysAsGeometry() const
{
    return !(m_frameRenderer ? *m_frameRenderer : activeRenderer()).wantsOverlayPixmaps();
}
QPixmap DocumentViewport::grabViewport() { return grabOpaqueViewport(); }
int DocumentViewport::currentPage() const { return m_currentPageIndex; }
void DocumentViewport::selectTool(ToolType tool) { setCurrentTool(tool); }
const ObjectLocator& DocumentViewport::objectLocator() const { return m_objectLocator; }
CanvasHost& DocumentViewport::canvasHost() { return m_host; }
QObject* DocumentViewport::context() { return this; }

bool DocumentViewport::toolTakesFinger() const
{
    if (m_selectsAnything && isTyping()) {
        return false;  // while typing, fingers move the page
    }
    return controllerFor(m_currentTool)->takesFinger() || fingerDraws();
}

void DocumentViewport::setFingerDraws(bool on)
{
    if (m_fingerDraws != on) {
        m_input.endFinger();
        m_fingerDraws = on;
    }
}

bool DocumentViewport::fingerDraws() const
{
    if (!m_fingerDraws || !m_document || isReadOnly() || isMap() || isTyping()) {
        return false;
    }
    switch (m_currentTool) {
    case ToolType::Pen:
    case ToolType::Marker:
    case ToolType::Eraser:
    case ToolType::Highlighter:
    case ToolType::Lasso:
        return true;
    default:
        return false;
    }
}

ToolController* DocumentViewport::fingerGrabber(const QPointF& pos) const
{
    if (!m_selectsAnything || !m_document || isReadOnly() || isTyping()) {
        return nullptr;
    }
    if (m_objectTool->fingerGrabs(pos)) {
        return m_objectTool.get();
    }
    return m_currentTool == ToolType::Lasso && m_lassoTool->fingerGrabs(pos) ? m_lassoTool.get() : nullptr;
}

void DocumentViewport::abandonToolSequence()
{
    if (ToolController* owner = std::exchange(m_pointerOwner, nullptr)) {
        owner->abandon();
    }
    m_activeDrawingPage = -1;
    abortPointerSequence();
}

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
// Links: LinkController (R1 Task 6.3)
bool DocumentViewport::positionPairingActive() const { return m_links->pairingActive(); }
QString DocumentViewport::positionPairingOriginId() const { return m_links->pairingOriginId(); }
void DocumentViewport::cancelPositionLinkPairing() { m_links->cancelPositionLinkPairing(); }
void DocumentViewport::createLinkObjectAtPosition(int pageIndex, const QPointF& pagePos, const QPointF& viewportPos)
{
    m_links->createLinkObjectAtPosition(pageIndex, pagePos, viewportPos);
}
LinkObject* DocumentViewport::selectedLinkForBar() const { return m_links->selectedLinkForBar(); }
void DocumentViewport::copyAnnotationText() { m_links->copyAnnotationText(); }
void DocumentViewport::activateLinkSlot(int slotIndex) { m_links->activateLinkSlot(slotIndex); }
bool DocumentViewport::isPairingPositionLink() const { return m_links->pairingActive(); }
QString DocumentViewport::pairingOriginDescription() const { return m_links->pairingOriginDescription(); }
void DocumentViewport::warnUser(const QString& message) { emit userWarning(message); }
void DocumentViewport::openMarkdownNote(const QString& noteId, const QString& linkObjectId)
{
    emit requestOpenMarkdownNote(noteId, linkObjectId);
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
QColor DocumentViewport::highlighterColor() const { return m_highlighter->highlighterColor(); }
DocumentViewport::HighlightStyle DocumentViewport::autoHighlightStyle() const { return m_highlighter->autoHighlightStyle(); }
bool DocumentViewport::highlightOnRelease() const { return m_highlighter->highlightOnRelease(); }
bool DocumentViewport::hasTextSelection() const { return m_highlighter->hasTextSelection(); }
QString DocumentViewport::selectedText() const { return m_highlighter->textSelection().selectedText; }
bool DocumentViewport::isAdjustingHighlight() const { return m_highlighter->adjustActive(); }
// Objects: still the viewport's own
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

void DocumentViewport::push(const UndoAction& action)
{
    if (m_session) {
        m_session->push(action);
    }
}

void DocumentViewport::pushPageStroke(int pageIndex, UndoAction::Type type,
                                      const VectorStroke& stroke, int layerIndex)
{
    UndoAction action;
    action.type = type;
    action.layerIndex = layerIndex;
    UndoAction::StrokeSegment segment;
    segment.pageIndex = pageIndex;
    segment.stroke = stroke;
    action.segments.append(segment);
    push(action);
    if (!m_document->isEdgeless()) {
        emit pageModified(pageIndex);
    }
    emit strokesChanged();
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

// ===== Paper =====

QColor DocumentViewport::textBackdropForPage(const Page* page) const
{
    // As it is stored: on a light page that is shown dark it is light, too
    const PaperLook look = lookOfPage(page);
    return TextBoxObject::defaultBackgroundColor(look.dark && !look.turned);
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

    return lookOfPage(page).turned ? DarkPaper::paper(page->backgroundColor) : page->backgroundColor;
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
    // Called by the window to determine whether to toggle to launcher.
    if (m_textBoxes->wordsAreLent()) {
        m_textBoxes->commitInlineTextEdit();
        return true;
    }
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
// Called by Actions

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

void DocumentViewport::handleSelectAllAction()
{
    // From far away it would load everything that is in view
    if (isReadOnly() || m_input.pointerActive() || isMap()) {
        return;
    }
    if (m_currentTool == ToolType::ObjectSelect) {
        m_objectTool->selectAll();
        return;
    }
    const ToolType before = m_currentTool;
    setCurrentTool(ToolType::Lasso);
    if (!m_lassoTool->selectAll()) {
        setCurrentTool(before);  // nothing to select
    }
}

void DocumentViewport::handleDeselectAction()
{
    controllerFor(m_currentTool)->offPageTap(Qt::NoModifier);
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

void DocumentViewport::putDownSelection()
{
    commitInlineTextEdit();
    m_lassoTool->putDown();
    m_objectTool->deselectAllObjects();
}

void DocumentViewport::setSelectsAnything(bool on)
{
    m_selectsAnything = on;
    m_objectTool->setSelectsFirst(on);
    m_lassoTool->setForFingers(on);
}

qreal DocumentViewport::newTextSize() const
{
    return m_document ? m_objectTool->newTextSize(m_objectTool->paperFor(m_currentPageIndex)) : Settings::get(Option::textSize);
}

QRectF DocumentViewport::selectedObjectsBounds() const { return m_objectTool->selectionBounds(); }
QRectF DocumentViewport::textSelectionBounds() const { return m_highlighter->selectionBounds(); }
QVector<QPointF> DocumentViewport::textSelectionEnds() const { return m_highlighter->selectionEnds(); }
void DocumentViewport::pullTextSelection(bool last, const QPointF& to) { m_highlighter->pullEnd(last, to); }

// ===== Words in handwriting =====

std::optional<DocumentViewport::InkPlace> DocumentViewport::selectedInk() const
{
    const InkOnCanvas::Line* line = m_highlighter->selectedLine();
    return line ? std::optional(InkPlace{m_document->isEdgeless() ? -1 : m_highlighter->textSelection().pageIndex, *line}) : std::nullopt;
}

void DocumentViewport::selectInkLine(const InkPlace& ink) { m_highlighter->selectLine(ink.line, ink.page); }

bool DocumentViewport::selectInkStrokes()
{
    const QVector<InkOnCanvas::Line> lines = m_highlighter->selectedLines();
    const int page = m_highlighter->textSelection().pageIndex;
    if (lines.isEmpty()) {
        return false;
    }
    const ToolType before = m_currentTool;
    setCurrentTool(ToolType::Lasso);
    if (!m_lassoTool->selectLines(lines, page)) {
        setCurrentTool(before);
        return false;
    }
    return true;
}

DocumentViewport::InkChosen DocumentViewport::chosenInk() const
{
    InkChosen chosen;
    if (!m_document) {
        return chosen;
    }
    const bool isCanvas = m_document->isEdgeless();
    const auto add = [&](const Document::TileCoord& tile, const QString& id) {
        chosen.strokes.insert(id);
        if (isCanvas && !chosen.tiles.contains(tile)) {
            chosen.tiles.append(tile);
        }
    };
    if (m_lassoTool->hasSelection()) {
        const auto& selection = m_lassoTool->selection();
        chosen.page = isCanvas ? -1 : selection.sourcePageIndex;
        if (isCanvas) {
            for (const StrokeTiles::StrokePiece& piece : selection.pieces) {
                add(piece.tile, piece.stroke.id);
            }
        } else {
            for (const VectorStroke& stroke : selection.selectedStrokes) {
                chosen.strokes.insert(stroke.id);
            }
        }
        return chosen;
    }
    const QVector<InkOnCanvas::Line> lines = m_highlighter->selectedLines();
    chosen.page = isCanvas ? -1 : m_highlighter->textSelection().pageIndex;
    for (const InkOnCanvas::Line& line : lines) {
        for (const QString& id : line.line.strokes) {
            add(line.tile, id);
        }
    }
    return chosen;
}

DocumentViewport::InkChosen DocumentViewport::takeChosen()
{
    InkChosen chosen;
    if (!m_document || !m_session || isReadOnly()) {
        return chosen;
    }
    if (m_lassoTool->hasSelection() && m_lassoTool->selection().hasTransform()) {
        // They have other ids then, and maybe are on another page
        const quint64 before = m_session->historyState();
        m_lassoTool->putDown();
        if (m_session->historyState() != before && !m_session->m_undoStack.isEmpty()) {
            const UndoAction moved = m_session->m_undoStack.last();
            for (const UndoAction::StrokeSegment& segment : moved.addedSegments) {
                chosen.page = m_document->isEdgeless() ? -1 : segment.pageIndex;
                chosen.strokes.insert(segment.stroke.id);
                if (m_document->isEdgeless() && !chosen.tiles.contains(segment.tileCoord)) {
                    chosen.tiles.append(segment.tileCoord);
                }
            }
        }
    } else {
        chosen = chosenInk();
    }
    const QList<InsertedObject*> objects = selectedObjects();
    for (InsertedObject* object : objects) {
        Document::TileCoord tile{0, 0};
        const Page* container = findPageContainingObject(object, &tile);
        if (!container) {
            continue;
        }
        chosen.strokes.insert(object->id);
        if (m_document->isEdgeless()) {
            if (!chosen.tiles.contains(tile)) {
                chosen.tiles.append(tile);
            }
        } else if (chosen.page < 0) {
            chosen.page = m_document->pageIndexByUuid(container->uuid);
        }
    }
    m_lassoTool->clearSelection();
    m_objectTool->deselectAllObjects();
    if (hasTextSelection()) {
        handleEscapeKey();
    }
    update();
    return chosen;
}

void DocumentViewport::perform(const UndoAction& action)
{
    if (!m_session || isReadOnly()) {
        return;
    }
    m_session->perform(action, this);
    DocumentSession::Step step;
    step.action = action;
    showStep(step, false);
}

QRectF DocumentViewport::boundsOf(const InkPlace& ink) const
{
    const QPointF origin = ink.page >= 0 ? pagePosition(ink.page) : QPointF();
    const QRectF box = ink.line.line.box().translated(origin);
    return QRectF(documentToViewport(box.topLeft()), documentToViewport(box.bottomRight()));
}

bool DocumentViewport::correctInk(const InkPlace& ink, const QString& text)
{
    if (!m_document || !m_session || isReadOnly() || (ink.page >= 0) == m_document->isEdgeless()) {
        return false;
    }
    std::optional<UndoAction> step = InkCorrection::correct(*m_document, ink.page, ink.line, text);
    if (!step) {
        return false;
    }
    push(*step);
    m_session->noteRecognizedText(ink.page);
    emit documentModified();
    emit inkCorrected();
    update();
    return true;
}

void DocumentViewport::insertPicture()
{
    if (m_document && !isReadOnly()) {
        m_objectTool->insertImageFromDialog();
    }
}

void DocumentViewport::pasteStrokes()
{
    if (m_document && !isReadOnly()) {
        setCurrentTool(ToolType::Lasso);
        m_lassoTool->pasteAndSelect();
    }
}

void DocumentViewport::pasteObjects()
{
    if (m_document && !isReadOnly()) {
        putDownSelection();
        m_objectTool->pasteObjects(true);
    }
}

bool DocumentViewport::pasteSystemImage()
{
    if (!m_document || isReadOnly()) {
        return false;
    }
    putDownSelection();
    return m_objectTool->pasteSystemImage();
}

/// @p path: of the lasso, in document coordinates. Objects whose middle is inside, or the
/// one that was tapped.
void DocumentViewport::selectObjectsIn(const QPolygonF& path)
{
    const QRectF around = path.boundingRect();
    if (qMax(around.width(), around.height()) * m_camera.zoom() < 12) {
        if (InsertedObject* object = objectAtPoint(around.center())) {
            m_objectTool->selectObject(object);
            update();
        }
        return;
    }
    const auto take = [this, &path](Page* container, const QPointF& origin, int layer) {
        for (size_t i = 0; container && i < container->objects.size(); ++i) {
            InsertedObject* object = container->objects[i].get();
            if (object->visible && object->layerAffinity == layer - 1
                && path.containsPoint(origin + object->boundingRect().center(), Qt::OddEvenFill)) {
                m_objectTool->selectObject(object, true);
            }
        }
    };
    if (m_document->isEdgeless()) {
        const qreal margin = TileReach::kMargin;
        QVector<Document::TileCoord> tiles = m_document->tilesInRect(around.adjusted(-margin, -margin, margin, margin));
        for (const Document::TileCoord& tile : m_document->tilesReachingInto(around)) {
            if (!tiles.contains(tile)) {
                tiles.append(tile);
            }
        }
        for (const Document::TileCoord& tile : std::as_const(tiles)) {
            take(m_document->getTile(tile.first, tile.second), StrokeTiles::tileOrigin(tile), m_edgelessActiveLayerIndex);
        }
    } else if (const int page = pageAtPoint(path.first()); page >= 0) {
        Page* on = m_document->page(page);
        take(on, pagePosition(page), on ? on->activeLayerIndex : 0);
    }
    update();
}

void DocumentViewport::moveSelectionToLayer(int layer)
{
    if (m_document && !m_document->isReadOnly()) {
        m_lassoTool->moveSelectionToLayer(layer);
        m_objectTool->moveSelectedToLayer(layer);
    }
}

// =========================================================================
// Public Clipboard Operations (Action Bar support)
// =========================================================================

bool DocumentViewport::hasLassoSelection() const
{
    return m_lassoTool->hasSelection();
}

QRectF DocumentViewport::lassoSelectionBounds() const
{
    return m_lassoTool->hasSelection() ? m_lassoTool->getSelectionVisualBounds() : QRectF();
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

void DocumentViewport::handleOffPagePanTap(Qt::KeyboardModifiers modifiers, const QPointF& pos)
{
    if (isMap()) {
        leaveMapAt(pos);
        return;
    }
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

void DocumentViewport::setMatchesOfPage(std::function<QVector<PdfSearchMatch>(int)> matches)
{
    m_matchesOfPage = std::move(matches);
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
    
    // Only the canvas, without what the host shows on it: callers all blit this
    // frame translated or scaled while that stays where it is, so it would be seen
    // twice.
    const qreal dpr = devicePixelRatioF();
    const QSize pixels(qRound(width() * dpr), qRound(height() * dpr));
    QImage frame(pixels, QImage::Format_RGB32);
    if (frame.isNull()) {
        // Allocation failed; the slower snapshot beats none at all.
        QPixmap fallback(pixels);
        fallback.setDevicePixelRatio(dpr);
        fallback.fill(m_backgroundColor);
        m_host.paintInto(&fallback);
        return fallback;
    }
    frame.setDevicePixelRatio(dpr);
    // RGB32 has no transparency to start from, so any pixel left untouched would
    // show uninitialized memory rather than blank canvas.
    frame.fill(m_backgroundColor);
    m_host.paintInto(&frame);

    QPixmap snapshot = QPixmap::fromImage(std::move(frame));
    // fromImage() may or may not carry the ratio across; callers scale by it.
    snapshot.setDevicePixelRatio(dpr);
    return snapshot;
}

// ============================================================================
// Layer Management (Phase 5)
// ============================================================================

void DocumentViewport::setEdgelessActiveLayerIndex(int layerIndex)
{
    if (layerIndex < 0) layerIndex = 0;
    m_edgelessActiveLayerIndex = layerIndex;
}

// ===== The document's session (see DocumentSession) =====

void DocumentViewport::documentChanged(const DocumentChange& change)
{
    const bool mine = change.view == this;
    LassoController& lasso = *m_lassoTool;
    if (change.kind == DocumentChange::Kind::PageList) {
        // It knows its page by the index
        if (lasso.hasSelection() && !m_document->isEdgeless()
            && lasso.selection().sourcePageIndex >= change.firstPage) {
            lasso.clearSelection();
        }
        const QStringList before = std::exchange(m_pagesKnown, m_document->pageOrder());
        const auto start = change.firstPage <= m_currentPageIndex
            ? m_camera.startBefore(m_currentPageIndex) : std::nullopt;
        if (m_activeDrawingPage >= change.firstPage && m_activeDrawingPage >= 0) {
            // With the other hand, or from the other side, while the pen is down
            const int page = m_document->pageIndexByUuid(before.value(m_activeDrawingPage));
            if (page < 0) {
                abandonToolSequence();
            } else {
                m_activeDrawingPage = page;
                m_penTool->pageHasMoved(page);
            }
        }
        const int now = start ? m_document->pageIndexByUuid(before.value(m_currentPageIndex)) : -1;
        const QPointF pan = m_camera.pan();
        notifyDocumentStructureChanged(change.firstPage);
        if (now >= 0) {
            stayOnPage(now, pan, *start);
        } else if (m_currentPageIndex >= m_document->pageCount()) {
            updateCurrentPageIndex();
        }
        return;
    }
    if (change.kind == DocumentChange::Kind::Settings) {
        readingDirectionChanged();
    }
    if (m_map && change.kind == DocumentChange::Kind::Content && m_document->isEdgeless()) {
        m_map->tileChanged(change.tile);
        if (isMap()) {
            update();
        }
    }
    if (mine && change.origin != DocumentChange::Origin::Undo) {
        return;
    }
    // Copies of strokes that may be others now, or gone
    if (change.kind == DocumentChange::Kind::Content && lasso.hasSelection()
        && !(mine && lasso.isSelectionThere()) && change.origin != DocumentChange::Origin::Ocr
        && change.origin != DocumentChange::Origin::Program) {
        const LassoController::LassoSelection& selection = lasso.selection();
        const bool touched = m_document->isEdgeless()
            ? std::any_of(selection.pieces.cbegin(), selection.pieces.cend(),
                          [&](const auto& piece) { return piece.tile == change.tile; })
            : selection.sourcePageIndex == change.page;
        if (touched) {
            lasso.clearSelection();
        }
    }
    if (change.kind == DocumentChange::Kind::Content) {
        m_highlighter->inkTextChanged(m_document->isEdgeless() ? -1 : change.page);  // some of it may be gone
    }
    if (!mine) {
        update();
    }
}

/// Pages before the one the user looks at came or went, or it was moved itself: what
/// can be seen stays where it is.
void DocumentViewport::stayOnPage(int index, QPointF pan, qreal startBefore)
{
    const qreal by = m_camera.startNow(index) - startBefore;
    if (index == m_currentPageIndex && qAbs(by) < 0.01) {
        return;
    }
    stopCoasting();
    if (m_camera.isSingle()) {
        m_camera.setGroup(m_camera.groupOf(index));
    }
    m_camera.setPan(m_camera.flowAxis() == Qt::Vertical ? pan + QPointF(0, by)
                    : m_camera.isMirrored()             ? pan - QPointF(by, 0)
                                                        : pan + QPointF(by, 0));
    clampPanOffset();
    m_currentPageIndex = index;
    if (m_camera.isSingle()) {
        prepareNeighbours();
    }
    emit currentPageChanged(index);
    emit panChanged(m_camera.pan());
    emitScrollFractions();
    update();
}

void DocumentViewport::historyChanged()
{
    emit undoAvailableChanged(canUndo());
    emit redoAvailableChanged(canRedo());
}

void DocumentViewport::inkTextChanged(int pageIndex)
{
    m_highlighter->inkTextChanged(pageIndex);
    update();
    emit inkWasRead(pageIndex);
}

void DocumentViewport::indexRead()
{
    update();
    emit documentIndexed();
}

void DocumentViewport::finishEditing()
{
    if (isTyping()) {
        m_textBoxes->commitInlineTextEdit();
    }
    m_highlighter->commitHighlightAdjust();
    keepMoved();
}

void DocumentViewport::keepMoved()
{
    // It is not in the layer yet. Undo would take back the step before it.
    if (m_lassoTool->hasSelection() && m_lassoTool->selection().hasTransform()) {
        m_lassoTool->putDown();
    }
}

void DocumentViewport::objectGoingAway(const QString& objectId)
{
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

void DocumentViewport::containerGoingAway(Page* container)
{
    bool selectionChanged = false;
    for (const auto& obj : container->objects) {
        selectionChanged |= m_objectTool->releaseObject(obj.get());
    }
    if (selectionChanged) {
        emit objectSelectionChanged();
    }
}

bool DocumentViewport::needsPage(int index) const
{
    // Before it has let go of anything for the first time: what is in view
    return (m_residency.hasWindow() ? m_residency.keepsPage(index)
                                    : visiblePages().contains(index))
        || !m_textBoxes->editedObjectOnPage(m_document, index).isEmpty();
}

bool DocumentViewport::needsTile(Document::TileCoord coord) const
{
    constexpr int size = Document::EDGELESS_TILE_SIZE;
    return (m_residency.hasWindow()
                ? m_residency.keepsTile(coord)
                : visibleRect().intersects(QRectF(coord.first * size, coord.second * size, size, size)))
        || !m_textBoxes->editedObjectInTile(m_document, coord).isEmpty();
}

// ===== Undo and redo =====

bool DocumentViewport::canUndo() const
{
    const CanvasWordEditor* words = m_textBoxes->openWordEditor();
    return words ? words->canUndo() : m_session && m_session->canUndo();
}
bool DocumentViewport::canRedo() const
{
    const CanvasWordEditor* words = m_textBoxes->openWordEditor();
    return words ? words->canRedo() : m_session && m_session->canRedo();
}

void DocumentViewport::undo()
{
    if (CanvasWordEditor* words = m_textBoxes->openWordEditor()) {
        words->undo();
        return;
    }
    if (m_session) {
        m_session->setActiveView(this);
        showStep(m_session->undo(this), true);
    }
}

void DocumentViewport::redo()
{
    if (CanvasWordEditor* words = m_textBoxes->openWordEditor()) {
        words->redo();
        return;
    }
    if (m_session) {
        m_session->setActiveView(this);
        showStep(m_session->redo(this), false);
    }
}

void DocumentViewport::showStep(const std::optional<DocumentSession::Step>& step, bool back)
{
    if (!step || !m_document) {
        return;
    }
    const UndoAction& action = step->action;
    if (step->pageList) {
        emit pageStructureChangedByUndo(step->focusPage);
        return;
    }

    if (action.type == UndoAction::RecolorStrokes && m_lassoTool->hasSelection()) {
        // The selection stays, to be recoloured again or moved, and shows copies
        QHash<QString, QColor> before;
        for (const auto& segment : action.segments) {
            before.insert(segment.stroke.id, segment.stroke.color);
        }
        m_lassoTool->patchSelectedStrokes([&](VectorStroke& stroke) {
            const auto it = before.constFind(stroke.id);
            if (it == before.constEnd()) return false;
            stroke.color = action.recolored(stroke.color, *it, back);
            return true;
        });
    }

    if (step->focusPage >= 0 && !visiblePages().contains(step->focusPage)) {
        scrollToPage(step->focusPage);
    }

    emit documentModified();
    if (UndoAction::affectsTextLayout(action.type)) {
        emit textBoxLayoutCommitted();
    }
    if (action.type == UndoAction::ObjectInsert || action.type == UndoAction::ObjectDelete
        || action.type == UndoAction::LinkChange) {
        emit linkObjectListMayHaveChanged();
    }
    if (action.type == UndoAction::CorrectInk) {
        if (m_lassoTool->hasSelection()) {  // it has copies of them
            QHash<QString, Says> now;
            for (qsizetype i = 0; i < action.segments.size(); ++i) {
                now.insert(action.segments[i].stroke.id, (back ? action.saysBefore : action.saysAfter).value(i));
            }
            m_lassoTool->patchSelectedStrokes([&](VectorStroke& stroke) {
                const auto it = now.constFind(stroke.id);
                if (it == now.constEnd()) return false;
                it->writeTo(stroke);
                return true;
            });
        }
        emit inkCorrected();
    } else if (UndoAction::affectsInk(action.type) || action.type == UndoAction::RecolorStrokes) {
        emit strokesChanged();
    }
    if (!m_document->isEdgeless()) {
        for (const int page : action.pages()) emit pageModified(page);
    }
    update();
}

bool DocumentViewport::deletePagesWithUndo(const QList<int>& indices)
{
    return m_session && m_session->deletePages(indices) >= 0;
}

bool DocumentViewport::importPagesWithUndo(Document* srcDoc, const QStringList& srcPageUuids, int destIndex)
{
    const int focus = m_session ? m_session->importPages(srcDoc, srcPageUuids, destIndex) : -1;
    if (focus < 0) {
        return false;
    }
    emit pageStructureChangedByUndo(focus);
    return true;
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
    push(action);
}

// -----------------------------------------------------------------------------
// findPageContainingObject - Phase O3.5.3
// Helper to find the Page (or tile) containing a given object.
// -----------------------------------------------------------------------------
Page* DocumentViewport::findPageContainingObject(InsertedObject* obj, Document::TileCoord* outTileCoord)
{
    if (!m_document || !obj) return nullptr;
    
    // Not always the current page: several pages can be in view
    const ObjectLocator::Location located =
        m_objectLocator.locate(obj->id, m_document->isEdgeless() ? -1 : m_currentPageIndex);
    if (outTileCoord) *outTileCoord = located ? located.tile : Document::TileCoord{0, 0};
    return located.container;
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
    
    if (const QScreen* s = m_host.canvasScreen()) {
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
    // Further out it is drawn from small pictures (CanvasMap), as far as needed to see all.
    const QRectF all = m_document->tilesRect();
    const qreal needed = all.isEmpty() ? MIN_ZOOM : 0.9 * qMin(width() / all.width(), height() / all.height());
    return qMax(qMin(nearZoom(), needed), 1e-4);
}

/// The smallest at which everything in view can be loaded and written on.
qreal DocumentViewport::nearZoom() const
{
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

QColor DocumentViewport::penColor() const { return m_penTool->penColor(look()); }
qreal DocumentViewport::penThickness() const { return m_penTool->penThickness(); }
qreal DocumentViewport::penMinStrokeWidth() const { return m_penTool->penMinStrokeWidth(); }
QColor DocumentViewport::markerColor() const { return m_penTool->markerColor(look()); }
qreal DocumentViewport::markerThickness() const { return m_penTool->markerThickness(); }
bool DocumentViewport::straightLineMode() const { return m_penTool->straightLineMode(); }

// ===== Eraser settings (R1 Phase 4: owned by EraserController) =====

qreal DocumentViewport::eraserSize() const { return m_eraserTool->size(); }
DocumentViewport::EraserMode DocumentViewport::eraserMode() const { return m_eraserTool->mode(); }

void DocumentViewport::followSettings()
{
    const auto follow = [](const auto& setting, auto apply) {
        apply();
        Settings::instance().onChange(setting, qApp, apply);
    };
    follow(Option::wheelScrollSpeed, [] { setWheelScrollSpeed(Settings::get(Option::wheelScrollSpeed)); });
    follow(Option::panOutsidePages, [] { setPanOutsidePagesEnabled(Settings::get(Option::panOutsidePages)); });
    follow(Option::eraserUndoGrouping, [] {
        setEraserUndoGrouping(Settings::get(Option::eraserUndoGrouping) == 1 ? EraserUndoGrouping::PerStroke
                                                                            : EraserUndoGrouping::PerGesture);
    });
}

void DocumentViewport::setEraserUndoGrouping(EraserUndoGrouping grouping)
{
    EraserController::setUndoGrouping(grouping);
}

DocumentViewport::EraserUndoGrouping DocumentViewport::eraserUndoGrouping()
{
    return EraserController::undoGrouping();
}
