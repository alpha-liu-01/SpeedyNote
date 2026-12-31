// ============================================================================
// HighlighterController - Implementation
// ============================================================================
// R1 Task 6.4. Moved out of DocumentViewport (the Highlighter pointer
// handlers, text selection over PDF and OCR text with its caches, word and
// line selection, highlight annotations and Adjust, the link cursor, and the
// Highlighter branches of the command, escape, off-page, cursor and deactivate
// paths) unchanged, with the viewport reached through ViewportServices and
// ObjectHost.
// ============================================================================

#include "HighlighterController.h"

#include "../CanvasHost.h"

#include "LinkController.h"
#include "ObjectSelectController.h"
#include "../InputRouter.h"
#include "../ObjectLocator.h"
#include "../UndoSink.h"
#include "../ViewportCamera.h"
#include "../../core/Document.h"
#include "../../core/Page.h"
#include "../../objects/LinkObject.h"
#include "../../objects/OcrTextObject.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QGuiApplication>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace {

// The badge is a 24x24 icon in the margin, so it cannot carry the mark's own
// 50%-alpha tint and stay legible on a white page. Both the creation path and
// the post-hoc recolour derive it here so the two cannot drift apart.
QColor badgeTintForHighlight(const QColor& regionColor)
{
    return HighlightRegion::signColor(regionColor);
}

}  // namespace

HighlighterController::HighlighterController(ViewportServices& services, ObjectHost& host,
                                             ObjectSelectController& objects, LinkController& links)
    : ToolController(services)
    , m_host(host)
    , m_objects(objects)
    , m_links(links)
{
}

// ============================================================================
// ToolController
// ============================================================================

void HighlighterController::deactivate(ToolType from, ToolType to)
{
    if (from == ToolType::Highlighter && to != ToolType::Highlighter) {
        // Adjust lives inside the Highlighter, so leaving that tool ends the
        // session. Commit rather than discard: every gesture in the session was
        // already applied to the mark, so dropping them would silently revert
        // visible work.
        if (m_adjustSession.active) {
            commitHighlightAdjust();
        }

        // Phase A: Clear the text selection
        bool hadTextSelection = m_textSelection.isValid();
        m_textSelection.clear();
        if (hadTextSelection) {
            m_services.notify(ViewportEvent::TextSelectionChanged);
        }
        clearTextBoxCache();
        m_links.clearLinkCache();  // Phase D.1
    }
}

void HighlighterController::press(const PointerEvent& pe)
{
    if (!document()) {
        return;
    }

    const bool ocrMode = (m_highlighterMode == HighlighterMode::Ocr);
    const bool edgeless = document()->isEdgeless();

    // Shared bail-out: drop any in-flight selection, notify listeners once,
    // and release the pointer so hover updates still work.
    auto bailOut = [this]() {
        bool hadSelection = m_textSelection.isValid();
        m_textSelection.clear();
        if (hadSelection) m_services.notify(ViewportEvent::TextSelectionChanged);
        m_services.input().setPointerActive(false);
    };

    // Compute a PageHit in a way that works uniformly for paged and edgeless:
    // - Paged: camera().viewportToPage() gives a real page index + page-local point.
    // - Edgeless: there are no PDF pages, so synthesize pageIndex = 0 with
    //   the document-space coordinate as "page point". (camera().pagePosition(0) is
    //   always (0,0) in edgeless, so this is the natural equivalent.)
    PageHit hit;
    if (edgeless) {
        if (!ocrMode) {
            // PDF text selection is not applicable to edgeless documents.
            bailOut();
            return;
        }
        hit.pageIndex = 0;
        hit.pagePoint = camera().viewportToDocument(pe.viewportPos);
    } else {
        hit = camera().viewportToPage(pe.viewportPos);
        if (!hit.valid()) {
            bailOut();
            return;
        }

        Page* page = document()->page(hit.pageIndex);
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
        const PdfLink* link = m_links.findLinkAtPoint(hit.pagePoint, hit.pageIndex);
        if (link && link->type != PdfLinkType::None) {
            m_links.activatePdfLink(*link, hit.pageIndex);
            m_services.input().setPointerActive(false);
            m_services.refreshCursor();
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
        // m_host.objectAtPoint() applies the layer-affinity filter, which is the
        // agreed behaviour: a highlight is selectable only from the layer it was
        // made on, consistent with every other InsertedObject.
        InsertedObject* under = m_host.objectAtPoint(camera().viewportToDocument(pe.viewportPos));
        if (auto* annotation = dynamic_cast<LinkObject*>(under)) {
            if (!annotation->region.isEmpty()) {
                // Shared with the right-click path, so the two cannot drift
                // over which state a selected annotation implies.
                selectAnnotation(annotation);
                m_services.input().setPointerActive(false);
                m_services.refreshCursor();
                return;
            }
        }

        // A previous highlight leaves its annotation selected so its controls are
        // reachable. Drop that selection now, or the bar would hover over the drag
        // that is about to start.
        if (!m_objects.selectedObjects().isEmpty()) {
            m_objects.deselectAllObjects();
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
        m_services.requestRepaint();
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
    m_services.requestRepaint();
}

void HighlighterController::move(const PointerEvent& pe)
{
    // Phase A: Highlighter tool - update text selection
    if (m_textSelection.isSelecting) {
        handlePointerMove_Highlighter(pe);
    }
}

void HighlighterController::release(const PointerEvent& pe)
{
    if (!m_textSelection.isSelecting) {
        // Phase D.1: Still need to clear pointer state and update cursor
        m_services.input().setPointerActive(false);
        m_services.refreshCursor();
        return;
    }
    
    m_textSelection.isSelecting = false;

    if (m_adjustSession.active) {
        finishAdjustGesture(pe.viewportPos);
        m_services.input().setPointerActive(false);
        m_services.refreshCursor();
        m_services.requestRepaint();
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
    m_services.input().setPointerActive(false);
    m_services.refreshCursor();
    
    m_services.requestRepaint();
}

void HighlighterController::abandon()
{
    if (m_adjustSession.active) {
        cancelHighlightAdjust();
    }
    escapeSelection();
}

bool HighlighterController::escapeSelection()
{
    // Priority 5: Cancel text selection. It is cleared when switching away
    // from the Highlighter, so only this tool can have one.
    if (m_textSelection.isValid() || m_textSelection.isSelecting) {
        bool hadValidSelection = m_textSelection.isValid();
        m_textSelection.clear();
        if (hadValidSelection) {
            m_services.notify(ViewportEvent::TextSelectionChanged);
        }
        m_services.requestRepaint();
        return true;
    }
    return false;
}

QRectF HighlighterController::selectionBounds() const
{
    if (!hasTextSelection() || !document()) {
        return {};
    }
    const bool ofOcr = m_textSelection.source == TextSelection::Source::Ocr;
    QRectF bounds;
    for (const QRectF& rect : m_textSelection.highlightRects) {
        bounds = bounds.united(ofOcr ? rect : QRectF(rect.topLeft() * PDF_TO_PAGE_SCALE, rect.size() * PDF_TO_PAGE_SCALE));
    }
    if (!document()->isEdgeless()) {
        bounds.translate(camera().pagePosition(m_textSelection.pageIndex));
    }
    return QRectF(camera().documentToViewport(bounds.topLeft()), camera().documentToViewport(bounds.bottomRight()));
}

void HighlighterController::copy()
{
    // Tap-to-select clears the text selection, so these two are
    // normally exclusive; the annotation wins if an Adjust session has
    // both live at once.
    if (m_links.selectedLinkForBar()) {
        m_links.copyAnnotationText();
    } else if (m_textSelection.isValid()) {
        copySelectedTextToClipboard();
    }
}

void HighlighterController::deleteSelection()
{
    // An annotation selected by tapping its highlight is deletable here,
    // the same as it would be under ObjectSelect. With no annotation
    // selected there is nothing to delete: PDF text is not ours to
    // remove, and Escape is what drops a text selection.
    if (m_objects.hasSelectedObjects()) {
        m_objects.deleteSelectedObjects();
    }
}

bool HighlighterController::claimsOffPagePress(const PointerEvent& pe) const
{
    return m_host.objectAtPoint(camera().viewportToDocument(pe.viewportPos)) != nullptr;
}

void HighlighterController::offPageTap(Qt::KeyboardModifiers modifiers)
{
    Q_UNUSED(modifiers);
    const bool hadTextSelection = m_textSelection.isValid();
    m_textSelection.clear();
    if (hadTextSelection) m_services.notify(ViewportEvent::TextSelectionChanged);
    if (!m_objects.selectedObjects().isEmpty()) {
        m_objects.deselectAllObjects();
    }
}

void HighlighterController::updateCursor()
{
    // Phase D.1: Use link-aware cursor update (hand on links, I-beam otherwise)
    // Get CURRENT mouse position (not cached) since view may have changed
    updateLinkCursor(m_services.canvasHost().canvasFromGlobal(QCursor::pos()));
}

void HighlighterController::hover(QPointF viewportPos)
{
    // Phase D.1: Update cursor for PDF link hover
    updateLinkCursor(viewportPos);
}

void HighlighterController::pageChanged()
{
    m_services.refreshCursor();
}

bool HighlighterController::contextMenu(const QPoint& viewportPos, const QPoint& globalPos)
{
    // No press-time arming here: the Highlighter drops the right button
    // before handlePointerEvent() so a right-press cannot start a selection
    // drag, which means the target has to be resolved now. Selecting it
    // first is what makes the menu's entries act on it, exactly as the
    // action bar's do.
    if (prepareAnnotationContextMenu(viewportPos)) {
        m_host.showObjectContextMenu(globalPos);
        return true;
    }
    // The ignored right-press is also why a live text selection is still
    // here to copy. A bare tap on text leaves a zero-length selection that
    // is technically valid and must not offer Copy.
    if (hasCopyableTextSelection()) {
        m_host.showTextSelectionContextMenu(globalPos);
        return true;
    }
    return false;
}

bool HighlighterController::dropTextSelection()
{
    const bool hadTextSelection = m_textSelection.isValid();
    m_textSelection.clear();
    return hadTextSelection;
}

// ============================================================================
// Pointer gestures
// ============================================================================

void HighlighterController::handlePointerMove_Highlighter(const PointerEvent& pe)
{
    if (!m_textSelection.isSelecting) {
        return;
    }
    if (!document()) {
        return;
    }

    PageHit hit;
    if (document()->isEdgeless()) {
        // Edgeless: selection spans the whole document canvas. Synthesize
        // pageIndex=0 with a document-space coordinate.
        hit.pageIndex = 0;
        hit.pagePoint = camera().viewportToDocument(pe.viewportPos);
    } else {
        hit = camera().viewportToPage(pe.viewportPos);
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
        if (document()->isEdgeless()) {
            anchor = findOcrCharAtPoint(camera().viewportToDocument(m_adjustGestureStart));
        } else {
            const PageHit start = camera().viewportToPage(m_adjustGestureStart);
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
            m_services.requestRepaint();
        }
    }
    // Note: No m_services.requestRepaint() if position unchanged or charPos invalid
}

void HighlighterController::finishAdjustGesture(const QPointF& viewportPos)
{
    if (!m_adjustSession.active || !document()) {
        return;
    }

    const bool ocr = (m_textSelection.source == TextSelection::Source::Ocr);

    // Resolve the release point into the same cache the session is selecting in.
    CharacterPosition hitPos;
    if (document()->isEdgeless()) {
        hitPos = findOcrCharAtPoint(camera().viewportToDocument(viewportPos));
    } else {
        const PageHit hit = camera().viewportToPage(viewportPos);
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

bool HighlighterController::tapIsNearerToSelectionStart(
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

void HighlighterController::snapSelectionToWords()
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

// ============================================================================
// Settings
// ============================================================================

void HighlighterController::setHighlighterColors(const QColor& onLight, const QColor& onDark)
{
    m_highlighterColor = onLight;
    m_highlighterColorOnDark = onDark;
}

void HighlighterController::setAutoHighlightStyle(HighlightStyle style)
{
    if (m_autoHighlightStyle == style) {
        return;
    }

    m_autoHighlightStyle = style;
    m_services.notify(ViewportEvent::AutoHighlightStyleChanged);
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Auto-highlight style:" << static_cast<int>(style);
    #endif
}

void HighlighterController::setHighlightOnRelease(bool enabled)
{
    if (m_highlightOnRelease == enabled) {
        return;
    }

    m_highlightOnRelease = enabled;
    m_services.notify(ViewportEvent::HighlightOnReleaseChanged);
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Highlight on release:" << enabled;
    #endif
}

void HighlighterController::setHighlighterMode(HighlighterMode mode)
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
        m_services.notify(ViewportEvent::TextSelectionChanged);
    }

    m_services.notify(ViewportEvent::HighlighterModeChanged);
    m_services.requestRepaint();

    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Highlighter selection source:"
             << (mode == HighlighterMode::Pdf ? "PDF" : "OCR");
    #endif
}

bool HighlighterController::isHighlighterEnabled() const
{
    if (!document()) return false;
    // In OCR mode the highlighter is always enabled (OCR blocks can exist on
    // any background type / tile). In PDF mode it only applies to PDF pages,
    // which don't exist in edgeless documents.
    if (m_highlighterMode == HighlighterMode::Ocr) {
        return true;
    }
    if (document()->isEdgeless()) {
        return false;  // No PDF background in edgeless mode
    }
    Page* page = document()->page(m_services.currentPage());
    return page && page->backgroundType == Page::BackgroundType::PDF;
}

void HighlighterController::updateLinkCursor(const QPointF& viewportPos)
{
    if (m_services.currentTool() != ToolType::Highlighter) return;
    if (!document()) {
        m_services.setToolCursor(Qt::ArrowCursor);
        return;
    }

    const bool ocrMode = (m_highlighterMode == HighlighterMode::Ocr);

    // Edgeless: no PDF pages, and hit testing is done against tiles.
    // OCR mode is always available (blocks may live on any tile), PDF mode
    // is not applicable.
    if (document()->isEdgeless()) {
        m_services.setToolCursor(ocrMode ? Qt::IBeamCursor : Qt::ForbiddenCursor);
        return;
    }

    PageHit hit = camera().viewportToPage(viewportPos);
    if (!hit.valid()) {
        m_services.setToolCursor(Qt::ArrowCursor);
        return;
    }

    Page* page = document()->page(hit.pageIndex);
    if (!page) {
        m_services.setToolCursor(Qt::ArrowCursor);
        return;
    }

    // OCR mode works on any page; PDF mode needs a PDF background.
    if (!ocrMode && page->backgroundType != Page::BackgroundType::PDF) {
        m_services.setToolCursor(Qt::ForbiddenCursor);
        return;
    }

    // PDF links are only relevant in PDF mode.
    if (!ocrMode) {
        const PdfLink* link = m_links.findLinkAtPoint(hit.pagePoint, hit.pageIndex);
        if (link && link->type != PdfLinkType::None) {
            m_services.setToolCursor(Qt::PointingHandCursor);
            return;
        }
    }

    m_services.setToolCursor(Qt::IBeamCursor);  // Text selection cursor
}

// ============================================================================
// Text selection
// ============================================================================

HighlighterController::CharacterPosition HighlighterController::findCharacterAtPoint(const QPointF& pdfPos) const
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

void HighlighterController::updateSelectedTextAndRects()
{
    if (m_textSelection.source == TextSelection::Source::Ocr) {
        updateSelectedTextAndRects_Ocr();
    } else {
        updateSelectedTextAndRects_Pdf();
    }
}

void HighlighterController::updateSelectedTextAndRects_Pdf()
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

void HighlighterController::updateSelectedTextAndRects_Ocr()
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

void HighlighterController::finalizeTextSelection()
{
    if (!m_textSelection.isValid()) {
        return;
    }
    
    // Emit signal for UI feedback
    m_host.notifyTextSelected(m_textSelection.selectedText);
    
    // Action Bar: Notify that text selection now exists
    m_services.notify(ViewportEvent::TextSelectionChanged);
    
    // qDebug() << "Text selected:" << m_textSelection.selectedText.left(50) 
             // << (m_textSelection.selectedText.length() > 50 ? "..." : "");
}

void HighlighterController::selectWordAtPoint(const QPointF& pagePos, int pageIndex)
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
            m_services.requestRepaint();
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
            m_services.requestRepaint();
            return;
        }
    }
}

void HighlighterController::selectLineAtPoint(const QPointF& pagePos, int pageIndex)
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
        m_services.requestRepaint();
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
    m_services.requestRepaint();
}

void HighlighterController::copySelectedTextToClipboard()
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

void HighlighterController::snapEndpointToWord(TextSelection::Source source,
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

QVector<QRectF> HighlighterController::selectionRectsInContainerSpace() const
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

void HighlighterController::addTextSelectionOverlays(OverlayList& out, int pageIndex) const
{
    // Shown only while the Highlighter is the tool (it is dropped on leaving)
    if (m_services.currentTool() != ToolType::Highlighter) {
        return;
    }
    // A selection, or one being made
    if (m_textSelection.highlightRects.isEmpty() && !m_textSelection.isSelecting) {
        return;
    }

    // Edgeless selections use document coordinates and span tiles, so the
    // page match is skipped; paged, only the selection's own page draws it.
    const bool edgelessRender = (pageIndex < 0);
    if (!edgelessRender && m_textSelection.pageIndex != pageIndex) {
        return;
    }

    // Windows selection blue with transparency
    const QColor selectionColor(0, 120, 215, 100);

    // PDF-source rects are in PDF coordinates (scaled), OCR-source rects in
    // page coordinates (as they are)
    const bool ocrSelection = (m_textSelection.source == TextSelection::Source::Ocr);
    auto toPageRect = [ocrSelection](const QRectF& rect) {
        if (ocrSelection) {
            return rect;
        }
        return QRectF(rect.x() * PDF_TO_PAGE_SCALE, rect.y() * PDF_TO_PAGE_SCALE,
                      rect.width() * PDF_TO_PAGE_SCALE,
                      rect.height() * PDF_TO_PAGE_SCALE);
    };

    for (const QRectF& rect : m_textSelection.highlightRects) {
        out << Overlay::rect(toPageRect(rect), Qt::NoPen, selectionColor);
    }

    // Adjust mode: carets at both ends, so it is obvious which edges a tap can
    // move. The rects come in reading order, so the first rect's left edge is
    // the start and the last rect's right edge the end.
    if (m_adjustSession.active && !m_textSelection.highlightRects.isEmpty()) {
        const QRectF startRect = toPageRect(m_textSelection.highlightRects.first());
        const QRectF endRect = toPageRect(m_textSelection.highlightRects.last());

        QPen caretPen(QColor(0, 90, 190));
        // Constant on-screen thickness: the painter carries the page transform
        caretPen.setWidthF(camera().zoom() > 0.0 ? 2.0 / camera().zoom() : 2.0);
        caretPen.setCapStyle(Qt::FlatCap);
        out << Overlay::line(QLineF(startRect.topLeft(), startRect.bottomLeft()), caretPen);
        out << Overlay::line(QLineF(endRect.topRight(), endRect.bottomRight()), caretPen);
    }
}

// ============================================================================
// PDF text and OCR caches
// ============================================================================

void HighlighterController::loadTextBoxesForPage(int pageIndex)
{
    // Already cached?
    if (pageIndex == m_textBoxCachePageIndex && !m_textBoxCache.isEmpty()) {
        return;
    }
    
    m_textBoxCache.clear();
    m_textBoxCachePageIndex = -1;
    
    if (!document() || pageIndex < 0 || pageIndex >= document()->pageCount()) {
        return;
    }
    
    // Check if page has PDF background
    Page* page = document()->page(pageIndex);
    if (!page || page->backgroundType != Page::BackgroundType::PDF) {
        return;
    }
    
    // Resolve the page's own PDF source (empty id = primary), so text selection
    // works for imported/non-primary PDF-backed pages, not just the primary PDF.
    // Mirrors PdfSearchEngine::searchPage and the page-rendering path.
    QString srcId;
    int pdfPageIdx = -1;
    if (!document()->pdfBindingForNotebookPage(pageIndex, srcId, pdfPageIdx)) {
        return;
    }
    // Resolve first: it may drop a provider whose PDF changed on disk.
    const int providerPage = document()->resolveSourcePageIndex(srcId, pdfPageIdx);
    const PdfProvider* pdf = document()->providerForSource(srcId);
    if (!pdf || !pdf->supportsTextExtraction() || providerPage < 0) {
        return;
    }

    m_textBoxCache = pdf->textBoxes(providerPage);
    m_textBoxCachePageIndex = pageIndex;
}

void HighlighterController::clearTextBoxCache()
{
    m_textBoxCache.clear();
    m_textBoxCachePageIndex = -1;
    m_lastHitBoxIndex = -1;  // Reset locality hint
}

void HighlighterController::loadOcrBlocksForPage(int pageIndex)
{
    if (!document()) {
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
    // (since camera().pagePosition(0) == (0,0) in edgeless).
    if (document()->isEdgeless()) {
        const quint64 currentVersion = document()->tileLoadVersion();
        if (m_ocrBlockCachePageIndex == 0 &&
            m_ocrBlockCacheTileVersion == currentVersion) {
            return;  // Cache still valid: loaded tile set unchanged since last build.
        }

        m_ocrBlockCache.clear();
        m_lastOcrHitBlockIndex = -1;

        const int tileSize = Document::EDGELESS_TILE_SIZE;
        const QVector<Document::TileCoord> loadedTiles = document()->allLoadedTileCoords();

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
            Page* tile = document()->getTile(coord.first, coord.second);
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

    if (pageIndex < 0 || pageIndex >= document()->pageCount()) {
        return;
    }

    Page* page = document()->page(pageIndex);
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

void HighlighterController::invalidateOcrBlockCache(int pageIndex)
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

HighlighterController::CharacterPosition HighlighterController::findOcrCharAtPoint(const QPointF& pagePoint) const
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

// ============================================================================
// Highlight annotations
// ============================================================================

HighlightRegion::SourceRange
HighlighterController::buildHighlightSourceRange(int pageIndex) const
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
    if (document() && !document()->isEdgeless()) {
        if (const Page* page = document()->page(pageIndex)) {
            range.pageUuid = page->uuid;
        }
    }
    return range;
}

LinkObject* HighlighterController::createLinkObjectForHighlight(
    int pageIndex, const QVector<QRectF>& regionRects)
{
    if (!document() || regionRects.isEmpty()) {
        return nullptr;
    }

    const bool edgeless = document()->isEdgeless();

    auto linkObj = std::make_unique<LinkObject>();
    // Auto-derived from the selection, so descriptionUserEdited stays false and
    // the annotation counts as "nothing worth opening" until the user acts.
    linkObj->description = m_textSelection.selectedText;

    const PaperLook look = pageIndex >= 0 ? m_services.lookOf(pageIndex, {}) : m_services.look();
    const QColor color = look.stored(look.dark ? m_highlighterColorOnDark : m_highlighterColor);
    linkObj->iconColor = badgeTintForHighlight(color);

    linkObj->region.style =
        static_cast<HighlightRegion::Style>(m_autoHighlightStyle);
    linkObj->region.color = color;
    linkObj->region.sourceRange = buildHighlightSourceRange(pageIndex);

    if (edgeless) {
        // Positions are stored tile-local, so rebase the document-space rects
        // onto the tile that owns the region's top-left corner. The region may
        // extend past that tile: see Document::tilesReachingInto().
        QRectF bounds;
        for (const QRectF& r : regionRects) {
            bounds = bounds.isNull() ? r : bounds.united(r);
        }

        auto coord = document()->tileCoordForPoint(bounds.topLeft());
        Page* targetTile = document()->getOrCreateTile(coord.first, coord.second);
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

        int activeLayer = m_services.edgelessActiveLayer();
        int defaultAffinity = activeLayer - 1;
        linkObj->setLayerAffinity(defaultAffinity);
        linkObj->zOrder = m_objects.getNextZOrderForAffinity(targetTile, defaultAffinity);

        LinkObject* rawPtr = linkObj.get();
        targetTile->addObject(std::move(linkObj));
        document()->markTileDirty(coord);

        m_host.pushObjectInsertUndo(rawPtr, pageIndex, coord);

        // Surface the annotation's controls straight away, without making the
        // user switch to ObjectSelect and hunt for a badge.
        m_objects.selectObject(rawPtr, false);

#ifdef QT_DEBUG
        qDebug() << "Created highlight annotation on edgeless tile"
                 << coord.first << coord.second
                 << "rects:" << rawPtr->region.rects.size()
                 << "description:" << rawPtr->description.left(30);
#endif
        return rawPtr;
    }

    // ---------- Paged path ----------
    Page* page = document()->page(pageIndex);
    if (!page) {
        return nullptr;
    }

    // Deliberately NOT clamped to the page. ObjectConstraints::clampAxis()
    // centres anything wider than the page and otherwise shifts it inward,
    // either of which would drag the mark off the text it annotates. The rects
    // come from text inside the page, so only the badge overhangs, and
    // m_host.objectAtPoint()'s neighbour-page sweep already reaches overhanging
    // objects.
    linkObj->setRegionFromPageRects(regionRects);

    int activeLayer = page->activeLayerIndex;
    int defaultAffinity = activeLayer - 1;
    linkObj->setLayerAffinity(defaultAffinity);
    linkObj->zOrder = m_objects.getNextZOrderForAffinity(page, defaultAffinity);

    LinkObject* rawPtr = linkObj.get();
    page->addObject(std::move(linkObj));
    document()->markPageDirty(pageIndex);

    m_host.pushObjectInsertUndo(rawPtr, pageIndex, {});

    // SB2: for the scroll bar and the notes sidebar. A brand-new highlight has no
    // filled slot and no user-written description, so the marker filter drops it
    // until it does.
    m_services.notify(ViewportEvent::LinkObjectListMayHaveChanged);

    // Surface the annotation's controls straight away, without making the user
    // switch to ObjectSelect and hunt for a badge.
    m_objects.selectObject(rawPtr, false);

#ifdef QT_DEBUG
    qDebug() << "Created highlight annotation on page" << pageIndex
             << "rects:" << rawPtr->region.rects.size()
             << "description:" << rawPtr->description.left(30);
#endif
    return rawPtr;
}

LinkObject* HighlighterController::commitHighlightAnnotation(bool always)
{
    if (always && m_autoHighlightStyle == HighlightStyle::None) {
        m_autoHighlightStyle = HighlightStyle::Cover;
        LinkObject* const made = commitHighlightAnnotation(true);
        m_autoHighlightStyle = HighlightStyle::None;
        return made;
    }
    // Validate selection
    if (!m_textSelection.isValid() || m_textSelection.highlightRects.isEmpty()) {
        return nullptr;
    }

    if (!document()) {
        return nullptr;
    }

    // Nothing to do in select-only mode, or if the style somehow reads None
    // (defensive; the release handler guards both, but we stay safe for future
    // call sites).
    if ((!m_highlightOnRelease && !always) || m_autoHighlightStyle == HighlightStyle::None) {
        m_textSelection.clear();
        return nullptr;
    }

    const bool ocrSelection = (m_textSelection.source == TextSelection::Source::Ocr);
    const bool edgeless     = document()->isEdgeless();
    const int pageIndex     = m_textSelection.pageIndex;

    // Only OCR selections reach here in edgeless (PDF mode is disabled).
    if (edgeless && !ocrSelection) {
        m_textSelection.clear();
        return nullptr;
    }

    if (!edgeless && !document()->page(pageIndex)) {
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
        m_services.notify(ViewportEvent::DocumentModified);
        m_services.requestRepaint();
    }

#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Committed highlight annotation with" << regionRects.size()
             << "rects on page" << pageIndex;
#endif

    return annotation;
}

LinkObject* HighlighterController::selectedHighlightForAppearance() const
{
    // No `locked` check on purpose: the flag means "cannot be moved/resized/
    // deleted" (InsertedObject.h), and recolouring is none of the three. The
    // icon-tint path has never checked it either. Adjust does gate on it,
    // because re-ranging moves the object.
    LinkObject* link = m_links.selectedLinkForBar();
    if (!link || link->region.isEmpty())
        return nullptr;
    return link;
}

void HighlighterController::finishRegionAppearanceChange(LinkObject* link,
                                                    const HighlightRegion& oldRegion,
                                                    const QColor& oldIconColor)
{
    // The badge is derived from the mark at creation, so it keeps following it:
    // a green highlight wearing the badge of the yellow it used to be reads as
    // a bug.
    link->iconColor = badgeTintForHighlight(link->region.color);

    m_links.markLinkContainerDirty(link);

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
        // what it reaches into is the same.
        pushObjectRegionChangeUndo(link, oldRegion, link->position, link->size,
                                   oldIconColor, pageIndex, tileCoord, tileCoord);
        if (!document()->isEdgeless() && pageIndex >= 0) {
            m_objects.markThumbnailDirty(pageIndex);
            m_services.notify(ViewportEvent::PageModified, pageIndex);
        }
    }

    m_services.notify(ViewportEvent::DocumentModified);
    // Appearance only: the set of annotations is unchanged, so rebuilding the
    // notes sidebar would collapse its expanded subtrees for nothing.
    m_host.notifyLinkObjectAppearance(link->id, link->description, link->iconColor);
    m_services.requestRepaint();
}

void HighlighterController::selectAnnotation(LinkObject* annotation)
{
    if (!annotation)
        return;

    // Announce the drop: a select-only drag leaves a valid selection behind,
    // and without this the action bar container would keep believing it is
    // still there.
    const bool hadTextSelection = m_textSelection.isValid();
    m_textSelection.clear();
    if (hadTextSelection) m_services.notify(ViewportEvent::TextSelectionChanged);

    m_objects.selectObject(annotation, false);
    m_services.requestRepaint();
}

LinkObject* HighlighterController::prepareAnnotationContextMenu(const QPoint& viewportPos)
{
    InsertedObject* under = m_host.objectAtPoint(camera().viewportToDocument(QPointF(viewportPos)));
    auto* annotation = dynamic_cast<LinkObject*>(under);
    // An icon-only link is not selectable by a tap under this tool either, so
    // offering it a menu would be the odd case out.
    if (!annotation || annotation->region.isEmpty())
        return nullptr;

    selectAnnotation(annotation);
    return annotation;
}

bool HighlighterController::resolveRegionContainer(LinkObject* link, int* pageIndex,
                                              QPointF* containerOrigin,
                                              Document::TileCoord* tileCoordOut)
{
    if (!link || !document()) {
        return false;
    }

    Document::TileCoord tileCoord{};
    Page* page = m_host.findPageContainingObject(link, &tileCoord);
    if (!page) {
        return false;
    }
    if (tileCoordOut) *tileCoordOut = tileCoord;

    if (document()->isEdgeless()) {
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

    const int idx = document()->pageIndexByUuid(page->uuid);
    if (idx < 0) {
        return false;
    }
    if (pageIndex) *pageIndex = idx;
    if (containerOrigin) *containerOrigin = QPointF();
    return true;
}

void HighlighterController::pushObjectRegionChangeUndo(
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
    m_services.undoSink().push(action);
}

// ============================================================================
// Adjust
// ============================================================================

LinkObject* HighlighterController::resolveAdjustTarget() const
{
    if (!m_adjustSession.active || !document()) {
        return nullptr;
    }

    Page* container = nullptr;
    if (document()->isEdgeless()) {
        container = document()->getTile(m_adjustSession.tileCoord.first,
                                        m_adjustSession.tileCoord.second);
    } else if (m_adjustSession.pageIndex >= 0
               && m_adjustSession.pageIndex < document()->pageCount()) {
        container = document()->page(m_adjustSession.pageIndex);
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

bool HighlighterController::deriveRegionEndpoints(LinkObject* link,
                                             TextSelection& out)
{
    if (!link || link->region.isEmpty() || !document()) {
        return false;
    }

    int pageIndex = -1;
    QPointF containerOrigin;
    if (!resolveRegionContainer(link, &pageIndex, &containerOrigin)) {
        return false;
    }

    // Edgeless never had a PDF text layer to select from, so an edgeless region
    // is OCR-sourced regardless of what an imported range claims.
    const bool ocr = document()->isEdgeless()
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

bool HighlighterController::beginHighlightAdjust()
{
    if (m_adjustSession.active) {
        return true;
    }

    LinkObject* link = m_links.selectedLinkForBar();
    if (!link || link->region.isEmpty() || !document()) {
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
    // m_services.selectTool()'s leave-ObjectSelect deselect from dropping our target.
    if (m_services.currentTool() != ToolType::Highlighter) {
        m_enteringAdjustMode = true;
        m_services.selectTool(ToolType::Highlighter);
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

    m_services.refreshCursor();
    m_services.requestRepaint();
    return true;
}

bool HighlighterController::applyAdjustedRangeToRegion()
{
    LinkObject* link = resolveAdjustTarget();
    if (!link || !document() || !m_textSelection.isValid()) {
        return false;
    }

    QVector<QRectF> rects = selectionRectsInContainerSpace();
    if (rects.isEmpty()) {
        return false;
    }

    if (document()->isEdgeless()) {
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
        document()->isEdgeless() ? 0 : m_adjustSession.pageIndex);

    if (document()->isEdgeless()) {
        document()->markTileDirty(m_adjustSession.tileCoord);
    } else if (m_adjustSession.pageIndex >= 0) {
        document()->markPageDirty(m_adjustSession.pageIndex);
    }

    return true;
}

void HighlighterController::commitHighlightAdjust()
{
    if (!m_adjustSession.active) {
        return;
    }

    LinkObject* link = resolveAdjustTarget();
    const AdjustSession session = m_adjustSession;
    m_adjustSession.clear();

    if (link && document()) {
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
            if (document()->isEdgeless()) {
                // Re-ranging moves the bounding box, which is the object's
                // position, so the mark may now belong to a different tile.
                m_objects.relocateObjectsToCorrectTiles();
                if (const ObjectLocator::Location located = m_services.objectLocator().locate(link->id)) {
                    newTile = located.tile;
                }
            }

            pushObjectRegionChangeUndo(link, session.startRegion,
                                       session.startPosition, session.startSize,
                                       session.startIconColor,
                                       session.pageIndex, session.tileCoord,
                                       newTile);
            m_links.markLinkContainerDirty(link);
            m_services.notify(ViewportEvent::DocumentModified);
            if (!document()->isEdgeless() && session.pageIndex >= 0) {
                m_objects.markThumbnailDirty(session.pageIndex);
                m_services.notify(ViewportEvent::PageModified, session.pageIndex);
            }
        }
    }

    if (m_textSelection.isValid()) {
        m_textSelection.clear();
        m_services.notify(ViewportEvent::TextSelectionChanged);
    }

    m_services.refreshCursor();
    m_services.requestRepaint();
}

void HighlighterController::discardHighlightAdjust()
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
        m_services.notify(ViewportEvent::TextSelectionChanged);
    }
}

void HighlighterController::cancelHighlightAdjust()
{
    if (!m_adjustSession.active) {
        return;
    }

    LinkObject* link = resolveAdjustTarget();
    const AdjustSession session = m_adjustSession;
    m_adjustSession.clear();

    if (link && document()) {
        const bool tintReverted = session.startIconColor.isValid()
                                  && link->iconColor != session.startIconColor;

        link->region = session.startRegion;
        link->position = session.startPosition;
        link->size = session.startSize;
        if (session.startIconColor.isValid())
            link->iconColor = session.startIconColor;
        if (document()->isEdgeless()) {
            document()->markTileDirty(session.tileCoord);
        } else if (session.pageIndex >= 0) {
            document()->markPageDirty(session.pageIndex);
        }

        if (tintReverted) {
            // A recolour mid-session already pushed the new tint into the
            // notes sidebar, which has to come back with it. Only the appearance signal fires: the set of annotations is
            // unchanged, so rebuilding the sidebar would collapse its subtrees
            // for nothing.
            m_links.markLinkContainerDirty(link);
            m_host.notifyLinkObjectAppearance(link->id, link->description,
                                             link->iconColor);
        }
    }

    if (m_textSelection.isValid()) {
        m_textSelection.clear();
        m_services.notify(ViewportEvent::TextSelectionChanged);
    }

    m_services.refreshCursor();
    m_services.requestRepaint();
}
