#pragma once

// ============================================================================
// LinkController - link objects, their slots, the link bar, PDF links
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md,
// Task 6.3). Link objects are objects (ObjectSelectController selects and
// moves them); this controller adds what is particular to them: creating one,
// the floating link bar (colour, description, three slots), what a slot does
// (URL, markdown note, position link) and the two-step pairing that makes a
// position link, plus the PDF's own links (hit-testing and following them).
// The link bar is a child widget of the viewport (it owns it); this controller
// drives it. Camera moves go through ViewportServices.
// ============================================================================

#include "ObjectHost.h"
#include "../ViewportServices.h"
#include "../../pdf/PdfProvider.h"  // PdfLink

#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QVector>

struct HighlightRegion;
class LinkObject;
class LinkObjectBar;
struct LinkSlot;
class ObjectSelectController;
class ViewportCamera;

class LinkController {
public:
    /**
     * @brief One half-made position link, waiting for its other end.
     *
     * In-memory only and never serialized: a link that was never finished is
     * not a fact about the document. Per-viewport, like AdjustSession, so the
     * gesture belongs to the view the user started it in.
     */
    struct PositionLinkPairing {
        QString originObjectId;
        int originSlotIndex = -1;
        /// Container captured while the origin was still loaded. Finding the
        /// other end means navigating away, which normally evicts that page, so
        /// the id alone would not be enough to resolve the origin again.
        bool originIsEdgeless = false;
        QString originPageUuid;
        Document::TileCoord originTileCoord = {0, 0};
        /// Snapshotted so the menu label costs no page load.
        QString originDescription;
        bool active = false;

        void clear() {
            originObjectId.clear();
            originSlotIndex = -1;
            originIsEdgeless = false;
            originPageUuid.clear();
            originTileCoord = {0, 0};
            originDescription.clear();
            active = false;
        }
    };

    LinkController(ViewportServices& services, ObjectHost& host, ObjectSelectController& objects);
    ~LinkController();

    LinkController(const LinkController&) = delete;
    LinkController& operator=(const LinkController&) = delete;

    // ----- State the viewport reads -----
    bool pairingActive() const { return m_positionPairing.active; }
    const QString& pairingOriginId() const { return m_positionPairing.originObjectId; }
    const QString& pairingOriginDescription() const { return m_positionPairing.originDescription; }
    /// Forget a half-made position link without any signal (document change).
    void clearPairing() { m_positionPairing.clear(); }
    /// @p objectId is being deleted: drop a pending description edit, and a
    /// half-made position link that starts at it.
    void objectGoingAway(const QString& objectId);
    void setDarkMode(bool dark);
    /// Free the PDF link cache (the viewport is going away).
    void releaseCaches();

    // ----- Links -----

    LinkObject* selectedLinkForBar() const;

    bool linkObjectBarHasFocus() const;

    void syncLinkObjectBar();

    /**
     * @brief Re-read the selected LinkObject's state into the floating bar.
     *
     * For callers that mutate a LinkObject from outside the viewport (the
     * markdown notes sidebar clearing a slot, for instance).
     */
    void refreshLinkObjectBar();

    void updateLinkObjectBarGeometry();

    void closeLinkObjectBarPopups(bool acceptPreview);

    /**
     * @brief Apply a new icon color to the selected LinkObject.
     *
     * For standalone link icons only. When the annotation carries a highlight
     * the badge tint is derived from the mark's colour instead, so it is set
     * through setSelectedLinkRegionColor().
     */
    void setSelectedLinkColor(const QColor& color);

    /**
     * @brief Recolour the selected annotation's highlight.
     * @param color Opaque as picked; stored at HighlightRegion::DEFAULT_OPACITY.
     *
     * Also re-derives the badge tint, so a green mark stops wearing the badge
     * of the yellow it used to be. Undoable through ObjectRegionChange with the
     * geometry unchanged, unless an Adjust session is live on this object, in
     * which case it folds into that session's single entry.
     */
    void setSelectedLinkRegionColor(const QColor& color);

    /**
     * @brief Restyle the selected annotation's highlight.
     * @param style A HighlightRegion::Style value as an int.
     */
    void setSelectedLinkRegionStyle(int style);

    /**
     * @brief Apply a new description to the selected LinkObject.
     */
    void setSelectedLinkDescription(const QString& description);

    /// Put the selected annotation's text on the system clipboard.
    ///
    /// An annotation's text is its @ref LinkObject::description -- seeded from
    /// the selection when the highlight was committed, edited by the user
    /// afterwards, and already what PDF export writes as the annotation's
    /// /Contents. Re-deriving it from the region would give a second, quietly
    /// different answer.
    void copyAnnotationText();

    /**
     * @brief Create an empty LinkObject at the specified page position.
     * @param pageIndex Index of the page to add the LinkObject to.
     * @param pagePos Position in page-local coordinates.
     * 
     * Phase C.4.5: Creates a new LinkObject with empty slots at the
     * specified position, adds to page, pushes undo, and selects it.
     * 
     * @param pageIndex Page index (paged mode) or 0 placeholder (edgeless)
     * @param pagePos Tile-local or page-local position for the object
     * @param viewportPos Viewport position from the input event (used to determine
     *                    which tile in edgeless mode - do NOT use QCursor::pos())
     */
    void createLinkObjectAtPosition(int pageIndex, const QPointF& pagePos, const QPointF& viewportPos);

    /**
     * @brief Activate a link slot on the selected LinkObject.
     * @param slotIndex The slot index (0-2) to activate.
     * 
     * Phase C.4.3: If exactly one LinkObject is selected, activates the
     * specified slot based on its type:
     * - Position: Navigate to the target page/position
     * - URL: Open in default browser
     * - Markdown: Open markdown note editor
     * - Empty: Show add link menu (Phase C.5.3)
     */
    void activateLinkSlot(int slotIndex);

    /**
     * @brief Show menu to add a link to an empty slot.
     * @param slotIndex The slot index (0-2) to populate.
     * 
     * Phase C.5.3 (TEMPORARY): Shows a simple QMenu with options to add
     * Position, URL, or Markdown links. URL uses QInputDialog for input.
     * This is a temporary UI until a proper subtoolbar is implemented.
     */
    void addLinkToSlot(int slotIndex);

    /**
     * @brief Clear the content of a LinkObject slot.
     * @param slotIndex The slot index (0-2) to clear.
     * 
     * Phase D: Called from LinkObjectBar after long-press delete
     * confirmation. Clears the slot content (Position/URL/Markdown) without
     * deleting the entire LinkObject.
     */
    void clearLinkSlot(int slotIndex);

    /**
     * @brief Create a new markdown note for the specified slot.
     * @param slotIndex Slot index (0-2).
     * 
     * Phase M.2: Requires a LinkObject to be selected with an empty slot
     * at slotIndex. Creates note file in assets/notes/ and updates slot
     * reference. Emits requestOpenMarkdownNote on success.
     */
    void createMarkdownNoteForSlot(int slotIndex);

    /**
     * @brief Jump to a position slot's destination.
     *
     * Navigation runs off the stored coordinate, which always resolves and
     * which in paged mode is what pulls the destination page into memory. When
     * the slot also names a target object, it is then looked up on the
     * container we landed on, so a target that has been dragged is re-aimed
     * and the stale coordinate repaired. A target that moved to a different
     * container is deliberately not chased: that would need an id-to-location
     * index edgeless mode does not have, so such a link degrades to landing
     * where its target used to be.
     */
    void followPositionLink(LinkObject* source, int slotIndex);

    /// Whether @p link is the armed origin, and if so which slot is armed.
    bool isPairingOrigin(const LinkObject* link, int* slotIndex = nullptr) const;

    /**
     * @brief Arm a position link on the selected annotation's empty slot.
     *
     * Deliberately not a canvas mode: between arming and finishing, every
     * gesture is ordinary navigation and selection. That is what makes the
     * two-step pairing usable where a "tap the destination" mode is not, since
     * the bar carrying the only cancel affordance scrolls away with its object.
     */
    void beginPositionLinkPairing(LinkObject* origin, int slotIndex);

    /// Drop a half-made link. Nothing is written, so nothing is lost.
    void cancelPositionLinkPairing();

    /**
     * @brief Finish the armed link, spending a slot at each end.
     *
     * Both slots become Position links pointing at each other, so either end
     * navigates to the other. Rejects linking an object to itself.
     */
    void completePositionLinkPairing(LinkObject* target, int targetSlotIndex);

    /**
     * @brief Load PDF links for a page into cache.
     * @param pageIndex The page to load links for.
     */
    void loadLinksForPage(int pageIndex);

    /**
     * @brief Clear the link cache.
     */
    void clearLinkCache();

    /**
     * @brief Find a PDF link at the given page position.
     * @param pagePos Position in page coordinates (96 DPI).
     * @param pageIndex The page to search.
     * @return Pointer to the link if found, nullptr otherwise.
     */
    const PdfLink* findLinkAtPoint(const QPointF& pagePos, int pageIndex);

    /**
     * @brief Activate a PDF link (navigate or open URL).
     * @param link The link to activate.
     */
    void activatePdfLink(const PdfLink& link, int fromPageIndex);

    /**
     * @brief Mark the page/tile that contains @p link as dirty AND refresh
     *        its persistent link-outline cache entry.
     *
     * Centralises the dirty-mark + outline-cache-refresh sequence used by
     * every code path that mutates a LinkObject's markdown slot
     * (createMarkdownNoteForSlot, clearLinkSlot, activateLinkSlot's broken-
     * reference auto-clear). Keeping these three steps in one place prevents
     * the "(missing note)" sidebar drift that occurred when one code path
     * forgot to refresh the outline cache.
     *
     * No-op if @p link, m_document, or the containing page cannot be
     * resolved. Does NOT emit any signals — callers decide whether to emit
     * documentModified() / linkObjectListMayHaveChanged().
     */
    void markLinkContainerDirtyAndRefreshOutline(LinkObject* link);

    /**
     * @brief The same dirty-mark and outline refresh, for a known container.
     *
     * The overload above locates the container with findPageContainingObject(),
     * which in paged mode answers "the current page" without checking. Position
     * link pairing writes to an object on whichever page the link was started
     * from, so it has to name the container or it would mark the wrong page
     * dirty and lose the edit.
     *
     * @param pageIndex Notebook page index; ignored in edgeless mode.
     * @param tileCoord Owning tile; ignored in paged mode.
     */
    void markLinkContainerDirty(int pageIndex, Document::TileCoord tileCoord);

private:
    Document* document() const { return m_services.document(); }
    const ViewportCamera& camera() const { return m_services.camera(); }
    /// Connect a link bar signal; disconnected when this controller goes away,
    /// since the bar outlives it (the viewport deletes it).
    template <typename Widget, typename Signal, typename Slot>
    void connectWidget(Widget* widget, Signal signal, Slot slot)
    {
        m_widgetConnections << QObject::connect(widget, signal, widget, std::move(slot));
    }

    void ensureLinkObjectBar();

    /**
     * @brief Reload the armed origin, lazily loading its container.
     * @param pageIndex Receives the origin's page index (paged mode).
     * @param tileCoord Receives the origin's tile (edgeless mode).
     * @return nullptr when the origin or its container has gone away.
     */
    LinkObject* resolvePairingOrigin(int* pageIndex = nullptr,
                                     Document::TileCoord* tileCoord = nullptr);

    /**
     * @brief Point @p slot at @p target, which lives in the given container.
     *
     * Writes all three representations the design calls for: the object id,
     * which survives the target being dragged, the coordinate that navigation
     * actually runs off, and the far slot index that makes the pairing
     * releasable from either end. The coordinate is the object's centre rather
     * than its top-left, matching MainWindow::navigateToLinkObject, so a
     * highlight lands centred on its mark rather than on the corner of its
     * bounding box.
     *
     * @param targetSlotIndex The partner slot on @p target, or -1 for a one-way
     *        link to an object that holds no return path.
     */
    void setPositionTarget(LinkSlot& slot, const LinkObject* target,
                           int targetSlotIndex,
                           const QString& pageUuid,
                           Document::TileCoord tileCoord) const;

    /**
     * @brief Resolve a position slot's partner, if it genuinely points back.
     *
     * Both halves of a pairing name each other by object *and* slot, and this
     * only succeeds when that agreement holds in both directions. Anything
     * less is treated as a one-way link and left alone, so a slot the user has
     * since re-pointed by hand is never collateral damage.
     *
     * @param partnerSlotIndex Receives the partner's slot index.
     * @param partnerPageIndex Receives the partner's page index (paged mode).
     * @param partnerTile Receives the partner's tile (edgeless mode).
     * @return nullptr when the slot has no verified partner.
     */
    LinkObject* resolvePositionLinkPartner(const LinkObject* source, int slotIndex,
                                           int* partnerSlotIndex,
                                           int* partnerPageIndex,
                                           Document::TileCoord* partnerTile);

    ViewportServices& m_services;
    ObjectHost& m_host;
    ObjectSelectController& m_objects;
    QList<QMetaObject::Connection> m_widgetConnections;
    bool m_isDarkMode = false;  ///< Set by the viewport (setDarkMode)

    /// Document units of drift before a position slot's coordinate is rewritten.
    static constexpr qreal POSITION_LINK_DRIFT_SLOP = 1.0;

    // Link cache (loaded on-demand for current page) - Phase D.1
    QVector<PdfLink> m_linkCache;

    int m_linkCachePageIndex = -1;

    PositionLinkPairing m_positionPairing;

    /// Floating controls for the selected LinkObject (color, description, 3
    /// slots). Created lazily, one per viewport, and anchored to the object.
    LinkObjectBar* m_linkObjectBar = nullptr;

    friend class DocumentViewportTests;
    friend class ToolControllerTests;
};
