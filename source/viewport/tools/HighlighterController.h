#pragma once

// ============================================================================
// HighlighterController - the Highlighter tool: select text, make highlights
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md,
// Task 6.4). Selects text on a page - the PDF's own text, or OCR text on any
// page or tile - by drag, double tap (word) or triple tap (line), turns a
// released selection into a highlight annotation (a LinkObject with a region),
// lets an existing highlight's range be adjusted, and follows PDF links. The
// annotations themselves are objects: ObjectSelectController holds their
// selection, LinkController their bar and the PDF link cache.
// ============================================================================

#include "ToolController.h"
#include "ObjectHost.h"
#include "../../core/DocumentViewport.h"  // HighlightStyle, HighlighterMode
#include "../../objects/HighlightRegion.h"
#include "../../pdf/PdfProvider.h"  // PdfTextBox

#include <QColor>
#include <QString>
#include <QVector>

class LinkController;
class LinkObject;
class ObjectSelectController;

class HighlighterController final : public ToolController {
public:
    using HighlightStyle = DocumentViewport::HighlightStyle;
    using HighlighterMode = DocumentViewport::HighlighterMode;

    /**
     * @brief Temporary state for text selection from PDF.
     * 
     * Active when ToolType::Highlighter is selected and user is selecting text.
     * Cleared when tool changes or selection is finalized.
     */
    /**
     * @brief Character position within text boxes (for hit testing).
     */
    struct CharacterPosition {
        int boxIndex = -1;                      ///< Index into m_textBoxCache
        int charIndex = -1;                     ///< Character index within that box
        
        bool isValid() const { return boxIndex >= 0 && charIndex >= 0; }
    };

    /**
     * @brief Text-flow selection model (like Notepad/Word).
     * 
     * Selection is defined by start and end character positions in reading order.
     * The selection flows character-by-character, not as a rectangle.
     */
    struct TextSelection {
        /**
         * @brief Which cache the box indices below reference.
         *
         * - Pdf: indices refer to m_textBoxCache (PDF text boxes).
         *        highlightRects are in PDF coordinates and must be scaled by
         *        PDF_TO_PAGE_SCALE when rendering or creating strokes.
         * - Ocr: indices refer to m_ocrBlockCache (OCR blocks). highlightRects
         *        are already in page coordinates.
         */
        enum class Source { Pdf = 0, Ocr = 1 };
        Source source = Source::Pdf;

        int pageIndex = -1;                     ///< Page being selected from (-1 = none)
        
        // Start position (anchor) - where selection began
        int startBoxIndex = -1;                 ///< Index into m_textBoxCache / m_ocrBlockCache
        int startCharIndex = -1;                ///< Character index within that box (-1 = end of box)
        
        // End position (cursor) - current selection endpoint
        int endBoxIndex = -1;                   ///< Index into m_textBoxCache / m_ocrBlockCache
        int endCharIndex = -1;                  ///< Character index within that box
        
        // Computed from start/end positions
        QString selectedText;                   ///< All characters from start to end
        QVector<QRectF> highlightRects;         ///< Per-line highlight rectangles (PDF or page coords, see `source`)
        
        bool isSelecting = false;               ///< Currently dragging?
        
        bool isValid() const { 
            return pageIndex >= 0 && startBoxIndex >= 0 && endBoxIndex >= 0; 
        }
        
        /// Check if selection is empty (start == end)
        bool isEmpty() const {
            return startBoxIndex == endBoxIndex && startCharIndex == endCharIndex;
        }
        
        void clear() {
            source = Source::Pdf;
            pageIndex = -1;
            startBoxIndex = startCharIndex = -1;
            endBoxIndex = endCharIndex = -1;
            selectedText.clear();
            highlightRects.clear();
            isSelecting = false;
        }
    };

    /**
     * @brief Cached per-character bounding boxes for one OCR block.
     *
     * OCR blocks (OcrTextBlock) expose either per-word segments with per-character
     * geometry or a single bounding rect for the whole block. To mirror the PDF
     * selection experience we precompute a per-character bounding rect for every
     * character in the block's logical text: when the engine provides real
     * per-character boxes we flatten those (via flattenOcrBlockCharRects), and we
     * fall back to proportional splitting of the block rect otherwise (the same
     * source/fallback policy as PdfSearchEngine::searchOcrBlocks).
     *
     * All rectangles are in **page-local (page) coordinates**, which is what
     * OcrTextBlock exposes directly - no PDF_TO_PAGE_SCALE conversion needed.
     */
    struct OcrBlockRef {
        QString text;                   ///< Concatenated reading-order text of the block
        QRectF blockRect;               ///< Block bounding rect (page coords)
        QVector<QRectF> charRects;      ///< Per-character rects, size == text.size() (page coords)
        QVector<int> lineBreaks;        ///< Indices (into text) where a new visual line begins (sorted)
    };

    /**
     * @brief One Adjust session: re-ranging a highlight's covered text.
     *
     * Coalesces undo the way the inline text edit session does. Every gesture
     * commits into the object on release so the mark tracks the finger, but no
     * undo entry is pushed until the session ends; iterative fiddling, which is
     * how people actually adjust a highlight, therefore costs one entry rather
     * than one per tweak.
     */
    struct AdjustSession {
        QString objectId;
        int pageIndex = -1;
        Document::TileCoord tileCoord = {0, 0};
        /// Geometry as it was on entry, for the single undo entry and for Esc.
        HighlightRegion startRegion;
        QPointF startPosition;
        QSizeF startSize;
        /// Badge tint on entry. A recolour made mid-session folds into the
        /// session's one entry rather than pushing its own, so Esc has to be
        /// able to put the derived tint back too.
        QColor startIconColor;
        bool active = false;
        /**
         * @brief Whether a live text range was recovered on entry.
         *
         * False leaves only drag-redefine available: there is no known anchor
         * for tap-moves-the-near-edge to hold on to.
         */
        bool endpointsResolved = false;

        void clear() {
            objectId.clear();
            pageIndex = -1;
            tileCoord = {0, 0};
            startRegion = HighlightRegion();
            startPosition = QPointF();
            startSize = QSizeF();
            startIconColor = QColor();
            active = false;
            endpointsResolved = false;
        }
    };

    HighlighterController(ViewportServices& services, ObjectHost& host,
                          ObjectSelectController& objects, LinkController& links);

    // ----- ToolController -----
    /// Leaving the Highlighter drops the text selection and the text caches.
    void deactivate(ToolType from, ToolType to) override;
    void press(const PointerEvent& pe) override;
    void move(const PointerEvent& pe) override;
    void release(const PointerEvent& pe) override;
    /// Escape drops the text selection (priority 5).
    bool escapeSelection() override;
    void abandon() override;
    /// A selected annotation copies its note; otherwise the selected text.
    void copy() override;
    /// Deletes a selected annotation (PDF text is not ours to delete).
    void deleteSelection() override;
    bool claimsOffPagePress(const PointerEvent& pe) const override;
    void offPageTap(Qt::KeyboardModifiers modifiers) override;
    /// Hand over PDF links, I-beam over text.
    void updateCursor() override;
    /// Hand over PDF links as the pointer moves.
    void hover(QPointF viewportPos) override;
    /// The new page may or may not have text to select: refresh the cursor.
    void pageChanged() override;
    /// An annotation's menu, else Copy for a text selection.
    bool contextMenu(const QPoint& viewportPos, const QPoint& globalPos) override;

    // ----- State the viewport reads -----
    /// On the canvas. Empty: nothing is selected
    QRectF selectionBounds() const;
    bool hasTextSelection() const { return m_textSelection.isValid(); }
    /// A selection with text in it (a bare tap leaves a valid empty one).
    bool hasCopyableTextSelection() const
    {
        return m_textSelection.isValid() && !m_textSelection.selectedText.isEmpty();
    }
    /// Drop the text selection without any signal. True if one was valid.
    bool dropTextSelection();
    bool adjustActive() const { return m_adjustSession.active; }
    QString adjustObjectId() const { return m_adjustSession.active ? m_adjustSession.objectId : QString(); }
    bool enteringAdjustMode() const { return m_enteringAdjustMode; }
    QColor highlighterColor() const { return m_highlighterColor; }
    HighlightStyle autoHighlightStyle() const { return m_autoHighlightStyle; }
    bool highlightOnRelease() const { return m_highlightOnRelease; }
    HighlighterMode highlighterMode() const { return m_highlighterMode; }

    // ----- Highlighter -----

    /**
     * @brief Set the highlighter color (used for text highlight strokes).
     * @param color The new highlighter color (alpha controls opacity).
     */
    void setHighlighterColor(const QColor& color) { setHighlighterColors(color, color); }
    /// As it is to look on a page that looks light, and on a dark one
    void setHighlighterColors(const QColor& onLight, const QColor& onDark);

    /**
     * @brief Set the style a committed highlight is given.
     *
     * What a highlight looks like, not whether one is made: that is
     * setHighlightOnRelease(). Called from HighlighterSubToolbar.
     */
    void setAutoHighlightStyle(HighlightStyle style);

    /**
     * @brief Set whether a released selection becomes a highlight.
     *
     * Emits highlightOnReleaseChanged() only if the value actually changed.
     */
    void setHighlightOnRelease(bool enabled);

    /**
     * @brief Set the highlighter selection source.
     *
     * Any in-flight text selection is cleared when the mode changes.
     * Emits highlighterModeChanged() only if the value actually changed.
     */
    void setHighlighterMode(HighlighterMode mode);

    /**
     * @brief Check if highlighter tool is enabled for current page.
     * @return True if current page has PDF background.
     */
    bool isHighlighterEnabled() const;

    /**
     * @brief Copy selected text to system clipboard.
     */
    void copySelectedTextToClipboard();

    /**
     * @brief Select the word at the given point (double-click).
     * @param pagePos Position in page coordinates.
     * @param pageIndex Page index.
     */
    void selectWordAtPoint(const QPointF& pagePos, int pageIndex);

    /**
     * @brief Select the entire line at the given point (triple-click).
     * @param pagePos Position in page coordinates.
     * @param pageIndex Page index.
     */
    void selectLineAtPoint(const QPointF& pagePos, int pageIndex);

    /**
     * @brief Find the character at a given point (for text-flow selection).
     * @param pdfPos Point in PDF coordinates (72 DPI).
     * @return CharacterPosition with boxIndex and charIndex, or invalid if not found.
     */
    CharacterPosition findCharacterAtPoint(const QPointF& pdfPos) const;

    /**
     * @brief Update selected text and highlight rects from start/end positions.
     * Called after changing startBoxIndex/endBoxIndex etc. Dispatches to the
     * PDF or OCR variant based on m_textSelection.source.
     */
    void updateSelectedTextAndRects();

    /**
     * @brief Load text boxes from PDF for the specified page.
     * @param pageIndex The page to load text boxes for.
     * 
     * Caches text boxes in m_textBoxCache for hit testing.
     * No-op if page has no PDF background.
     */
    void loadTextBoxesForPage(int pageIndex);

    /**
     * @brief Clear the text box cache.
     */
    void clearTextBoxCache();

    /// Rebuild m_ocrBlockCache for the given page if not already cached.
    void loadOcrBlocksForPage(int pageIndex);

    /**
     * @brief Invalidate cached OCR text blocks for (optionally) one page.
     *
     * Called by external code (e.g. the window after an OCR rescan rewrites
     * Page::ocrTextBlocks) to make sure the next highlighter drag sees the
     * fresh data. @p pageIndex < 0 means "invalidate unconditionally".
     */
    void invalidateOcrBlockCache(int pageIndex = -1);

    /// Text selection rects (and adjust-mode carets) for @p pageIndex, in
    /// page coordinates; -1 for edgeless, in document coordinates.
    void addTextSelectionOverlays(OverlayList& out, int pageIndex) const;

    /**
     * @brief Commit the current text selection as a highlight annotation.
     *
     * A highlight is no longer ink. The selection's per-line rects are
     * converted into the owning container's coordinate space and handed to
     * createLinkObjectForHighlight(), which stores them as the annotation's
     * HighlightRegion. Because the mark and its slots are one record, the
     * whole commit is a single ObjectInsert undo entry, and neither half can be
     * removed without the other.
     *
     * Clears the text selection either way.
     *
     * @param always Also if the tool is only for selecting; with a marker then.
     *
     * @return The created annotation, or nullptr when nothing was committed
     *         (no valid selection, style None, or edgeless PDF selection).
     */
    LinkObject* commitHighlightAnnotation(bool always = false);

    /// The selected annotation when it carries an editable highlight.
    LinkObject* selectedHighlightForAppearance() const;

    /// Shared tail of a region recolour or restyle: re-derive the badge tint,
    /// refresh the caches, and record one undo entry unless an Adjust session
    /// is live to absorb it.
    void finishRegionAppearanceChange(LinkObject* link,
                                      const HighlightRegion& oldRegion,
                                      const QColor& oldIconColor);

    /// Make @p annotation the selection, dropping any text selection first.
    /// Shared by Highlighter tap-to-select and the right-click menu.
    void selectAnnotation(LinkObject* annotation);

    /**
     * @brief Resolve and select the annotation a right-click landed on.
     * @return The annotation, already selected, or nullptr if there was none.
     *
     * The Highlighter has no press-time equivalent of
     * @ref m_contextMenuObjectId because it drops the right button before the
     * pointer pipeline, so the target is found here instead. Selecting it is
     * what lets the menu's entries reach it through the policy functions,
     * which act on the selection.
     */
    LinkObject* prepareAnnotationContextMenu(const QPoint& viewportPos);

    /**
     * @brief Enter Adjust on the selected annotation.
     *
     * Adjust belongs to the Highlighter because it is a text-range operation
     * needing the character caches, so invoking it from ObjectSelect switches
     * the active tool. The object selection deliberately survives that switch.
     *
     * @return false when there is no single selected annotation with a region.
     */
    bool beginHighlightAdjust();

    /// Exit Adjust, keeping the new range as one undo entry.
    void commitHighlightAdjust();

    /**
     * @brief End the session without committing or reverting.
     *
     * For when the target or the document is going away: an undo entry would be
     * stray noise ahead of the delete, and reverting would fight the delete's
     * own snapshot of what was on screen.
     */
    void discardHighlightAdjust();

    /// Exit Adjust, restoring the range the session started with.
    void cancelHighlightAdjust();

    /**
     * @brief Update cursor based on hover state over PDF links.
     * @param viewportPos Current pointer position in viewport coordinates.
     */
    void updateLinkCursor(const QPointF& viewportPos);

    /**
     * @brief Current selection's rects in the space an annotation stores.
     *
     * Page coordinates when paged, document coordinates when edgeless. PDF text
     * rects arrive at 72 DPI and are scaled; OCR rects already match their
     * container. Degenerate rects are dropped.
     */
    QVector<QRectF> selectionRectsInContainerSpace() const;

private:
    Document* document() const { return m_services.document(); }
    const ViewportCamera& camera() const { return m_services.camera(); }

    /**
     * @brief Handle pointer press for highlighter tool.
     * Starts text selection if on a PDF page.
     */
    void handlePointerPress_Highlighter(const PointerEvent& pe);

    /**
     * @brief Handle pointer move for highlighter tool.
     * Updates text selection rectangle and hit-tested text boxes.
     */
    void handlePointerMove_Highlighter(const PointerEvent& pe);

    /**
     * @brief Handle pointer release for highlighter tool.
     * Finalizes text selection.
     */
    void handlePointerRelease_Highlighter(const PointerEvent& pe);

    /**
     * @brief Resolve one Adjust gesture into a new range and write it in.
     *
     * A tap moves the endpoint nearer the tap and anchors the far one; a drag
     * redefines the range outright. Both snap to word boundaries.
     */
    void finishAdjustGesture(const QPointF& viewportPos);

    /// Which endpoint an Adjust tap should move, in reading order.
    bool tapIsNearerToSelectionStart(const CharacterPosition& tapPos) const;

    /// Expand both selection endpoints outward to their word boundaries.
    void snapSelectionToWords();

    /// PDF-mode body of updateSelectedTextAndRects (reads m_textBoxCache, PDF coords).
    void updateSelectedTextAndRects_Pdf();

    /// OCR-mode body of updateSelectedTextAndRects (reads m_ocrBlockCache, page coords).
    void updateSelectedTextAndRects_Ocr();

    /**
     * @brief Finalize the current text selection.
     * Emits textSelected signal with combined text.
     */
    void finalizeTextSelection();

    /**
     * @brief Expand one selection endpoint outward to its word boundary.
     * @param toStart true to move the index to the start of its word.
     *
     * Keeps a coarse stylus feeling precise. CJK glyphs are left alone because
     * they are not space-separated, so snapping outward would swallow the
     * sentence.
     */
    void snapEndpointToWord(TextSelection::Source source, int boxIndex,
                            int& charIndex, bool toStart) const;

    /// Find which OCR block/char (if any) is under the given page-local point.
    CharacterPosition findOcrCharAtPoint(const QPointF& pagePoint) const;

    /**
     * @brief Build the source range describing the current text selection.
     *
     * Stored alongside the region rects as the *edit* affordance for Adjust
     * mode. The rects remain the rendering truth, so this range is allowed to
     * be absent or stale.
     */
    HighlightRegion::SourceRange buildHighlightSourceRange(int pageIndex) const;

    /**
     * @brief Create the annotation that owns a text highlight.
     * @param pageIndex   Index of the page the selection came from.
     * @param regionRects Per-line rects, in page coordinates for paged mode or
     *                    document coordinates for edgeless mode.
     * @return The created annotation, or nullptr on failure.
     *
     * The annotation's `position`/`size` become the region's bounding box, so
     * Document::tilesReachingInto() covers a highlight that spans several
     * edgeless tiles, and the icon becomes a badge beside the mark. The
     * description is auto-derived from the selected text and therefore leaves
     * `descriptionUserEdited` false.
     */
    LinkObject* createLinkObjectForHighlight(int pageIndex,
                                             const QVector<QRectF>& regionRects);

    /// Resolve the session's target, or nullptr if it went away.
    LinkObject* resolveAdjustTarget() const;

    /**
     * @brief Write the current text selection into the annotation's region.
     *
     * Called on every Adjust gesture release. Pushes no undo: the session owns
     * that, so iterative fiddling stays a single entry.
     * @return false when the selection produced no usable rects.
     */
    bool applyAdjustedRangeToRegion();

    /**
     * @brief Locate the container an annotation lives in.
     * @param pageIndex Receives the notebook page index (0 in edgeless).
     * @param containerOrigin Receives the tile origin in edgeless, null when
     *        paged. Region rects are container-local, so this bridges them to
     *        the document-space OCR cache.
     * @param tileCoordOut Receives the owning tile coordinate (edgeless).
     * @return false when the object is not in any loaded container.
     */
    bool resolveRegionContainer(LinkObject* link, int* pageIndex,
                                QPointF* containerOrigin,
                                Document::TileCoord* tileCoordOut = nullptr);

    /**
     * @brief Rebuild the text range a highlight currently covers.
     *
     * Probes the region's own rects through the character caches instead of
     * trusting region.sourceRange, whose box indices address a lazily rebuilt
     * cache: in edgeless the OCR cache is re-sorted across whichever tiles are
     * loaded, so a stored index can mean a different block than it did at
     * commit time. The stored range is only a fallback for when the geometry
     * cannot be resolved at all.
     *
     * Fills only the indices; the caller populates text and rects by assigning
     * to m_textSelection and calling updateSelectedTextAndRects().
     *
     * @return false when neither the geometry nor the stored range resolves,
     *         in which case Adjust degrades to drag-redefine only.
     */
    bool deriveRegionEndpoints(LinkObject* link, TextSelection& out);

    /**
     * @brief Record one Adjust session's net change to an annotation's region.
     *
     * The new state is read off @p obj, so call this after the last gesture has
     * been written in. Position and size travel with the region because
     * re-ranging moves the region's bounding box, which *is* the object's
     * position (see the stage 2 note in HIGHLIGHT_ANNOTATION_QA.md).
     *
     * @p oldIconColor travels for the same reason: recolouring a mark re-derives
     * the badge tint, so undoing one without the other leaves a green highlight
     * wearing a yellow badge. Pass the object's current tint when only geometry
     * changed.
     */
    void pushObjectRegionChangeUndo(
        LinkObject* obj, const HighlightRegion& oldRegion,
        const QPointF& oldPosition, const QSizeF& oldSize,
        const QColor& oldIconColor, int pageIndex,
        Document::TileCoord oldTile = {0, 0},
        Document::TileCoord newTile = {0, 0});

    ObjectHost& m_host;
    ObjectSelectController& m_objects;
    LinkController& m_links;

    /// PDF coordinates (72 per inch) to page coordinates (96 per inch), and back.
    static constexpr qreal PDF_TO_PAGE_SCALE = PdfUnits::kPdfToPage;
    static constexpr qreal PAGE_TO_PDF_SCALE = PdfUnits::kPageToPdf;
    /// Viewport pixels of travel before an Adjust gesture counts as a drag.
    static constexpr qreal ADJUST_TAP_SLOP = 6.0;

    TextSelection m_textSelection;

    // Text box cache (loaded on-demand for current page)
    QVector<PdfTextBox> m_textBoxCache;

    int m_textBoxCachePageIndex = -1;

    mutable int m_lastHitBoxIndex = -1;  ///< PERF: Spatial locality hint for findCharacterAtPoint

    QVector<OcrBlockRef> m_ocrBlockCache;

    int m_ocrBlockCachePageIndex = -1;

    /// In edgeless mode, records Document::tileLoadVersion() at cache-build
    /// time so subsequent presses can skip the rebuild when the loaded tile
    /// set is unchanged. Unused by paged mode.
    quint64 m_ocrBlockCacheTileVersion = 0;

    mutable int m_lastOcrHitBlockIndex = -1;  ///< PERF: spatial locality hint for findOcrCharAtPoint

    // Highlighter tool settings
    QColor m_highlighterColor = QColor(255, 255, 0, 128);  ///< Yellow, 50% alpha
    QColor m_highlighterColorOnDark = QColor(255, 255, 0, 128);

    HighlightStyle m_autoHighlightStyle = HighlightStyle::Cover;  ///< What a committed highlight looks like

    bool m_highlightOnRelease = true;  ///< Whether a released selection becomes a highlight at all

    HighlighterMode m_highlighterMode = HighlighterMode::Pdf;  ///< PDF vs OCR text selection source

    AdjustSession m_adjustSession;

    /**
     * @brief Suppresses setCurrentTool()'s leave-ObjectSelect deselect.
     *
     * Entering Adjust from ObjectSelect switches to the Highlighter, and that
     * switch would otherwise clear the very selection the session targets.
     */
    bool m_enteringAdjustMode = false;

    /// Press point of the in-progress Adjust gesture, for tap-vs-drag.
    QPointF m_adjustGestureStart;

    /// True until the Adjust gesture moves far enough to count as a drag.
    bool m_adjustGestureIsTap = false;

    friend class DocumentViewportTests;
    friend class ViewportGoldenTests;
    friend class ToolControllerTests;
};
