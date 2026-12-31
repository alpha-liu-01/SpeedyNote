#pragma once

// ============================================================================
// ObjectSelectController - the ObjectSelect tool and the object selection
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md,
// Task 6.1). Owns the selection of inserted objects (images, text boxes, links,
// OCR text) and everything done to it: hover, select, drag and resize (with
// their snapshot frame), insert, delete, z-order and layer affinity, the object
// clipboard, and converting OCR text into a text box. The selection is shared:
// the Highlighter selects annotations into it, and the text box and link code
// read it, so its overlays are drawn whatever tool is current.
//
// Text boxes, links and the Highlighter have not left the viewport yet; what
// this controller needs from them goes through ObjectHost.
// ============================================================================

#include "ToolController.h"
#include "ObjectHost.h"
#include "../../core/DocumentViewport.h"  // HandleHit, ObjectInsertMode, ObjectActionMode
#include "../../objects/TextBoxObject.h"  // TextBoxState

#include <QElapsedTimer>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QPixmap>
#include <QSet>
#include <QTimer>

#include <memory>
#include <optional>

class ImageObject;
class QMimeData;
class InsertedObject;
class OcrTextObject;

class ObjectSelectController final : public ToolController {
public:
    using HandleHit = DocumentViewport::HandleHit;
    using ObjectInsertMode = DocumentViewport::ObjectInsertMode;
    using ObjectActionMode = DocumentViewport::ObjectActionMode;

    /// An object that a drag moved to another page (for undo).
    struct PageRelocation { QString objectId; int oldPage; int newPage; QPointF oldPos; QPointF newPos; };

    ObjectSelectController(ViewportServices& services, ObjectHost& host);
    ~ObjectSelectController() override;

    // ----- ToolController -----
    /// Leaving ObjectSelect drops the selection (except into Adjust, which
    /// keeps working on the selected annotation).
    void deactivate(ToolType from, ToolType to) override;
    void press(const PointerEvent& pe) override;
    void move(const PointerEvent& pe) override;
    void release(const PointerEvent& pe) override;
    /// Escape abandons a text box being drawn, a drag or a resize.
    bool escapeGesture() override;
    /// Then the selection, and the object clipboard.
    bool escapeSelection() override;
    /// An annotation copies its text; other objects go to the object clipboard.
    void copy() override;
    void cut() override;
    void paste() override;
    void deleteSelection() override;
    /// Those that belong to the active layer.
    bool selectAll() override;
    bool claimsOffPagePress(const PointerEvent& pe) const override;
    void offPageTap(Qt::KeyboardModifiers modifiers) override;
    /// The selection's boxes, handles and hover, whatever tool is current.
    void contributeOverlays(OverlayList& out, OverlaySlot slot) override;
    void updateCursor() override;
    /// The right button acts on the object under it (alternate action mode).
    bool takesAlternateButton(Qt::MouseButton button) const override;
    bool tracksAlternateDrag(Qt::MouseButtons buttons) const override;
    bool fingerGrabs(QPointF viewportPos) const override;
    /// What was dragged goes back to where it was.
    void abandon() override;
    bool ownsMouseGesture() const override { return m_objectGestureButton != Qt::NoButton; }
    /// Whether a drag would be refused depends on the object under the
    /// pointer, so the cursor is refreshed on every move.
    void hover(QPointF viewportPos) override;
    /// The menu of the object a right-press landed on.
    bool contextMenu(const QPoint& viewportPos, const QPoint& globalPos) override;

    // ----- Selection -----
    const QList<InsertedObject*>& selectedObjects() const { return m_selectedObjects; }
    bool hasSelectedObjects() const { return !m_selectedObjects.isEmpty(); }
    InsertedObject* hoveredObject() const { return m_hoveredObject; }
    void clearHover() { m_hoveredObject = nullptr; }
    /// Drop @p obj from the hover and the selection without any signal (it is
    /// going away). True if the selection changed.
    bool releaseObject(const InsertedObject* obj);
    /// Empty the selection and hover without any signal. True if anything was
    /// selected.
    bool dropSelectionSilently();
    /// A drag, resize or text box creation is in progress.
    bool gestureInFlight() const { return m_isCreatingTextBox || m_isDraggingObjects || m_isResizingObject; }
    /// Edgeless: while objects are dragged or resized, they may reach into other
    /// tiles than before. Called for every frame.
    void noteChangingObjects() const;
    /// Object the pending right-press landed on, or empty.
    const QString& contextMenuObjectId() const { return m_contextMenuObjectId; }
    void clearContextMenuObjectId() { m_contextMenuObjectId.clear(); }
    /// Mouse button of the gesture in progress (Qt::NoButton when none).
    Qt::MouseButton gestureButton() const { return m_objectGestureButton; }
    ObjectInsertMode insertMode() const { return m_objectInsertMode; }
    ObjectActionMode actionMode() const { return m_objectActionMode; }
    static bool clipboardHasObjects() { return !s_objectClipboard.isEmpty(); }
    /**
     * @brief Resolve the action mode for a pointer press.
     *
     * Real-mouse right clicks invert the persistent mode. All other pointer
     * sources and buttons use the persistent mode.
     */
    static ObjectActionMode effectiveObjectActionModeForPointer(
        ObjectActionMode persistentMode,
        PointerEvent::Source source,
        Qt::MouseButton button);
    /// A page whose thumbnail changed while objects were selected; its
    /// pageModified() waits until the selection is dropped.
    void markThumbnailDirty(int pageIndex) { m_pendingThumbnailPages.insert(pageIndex); }

    // ----- Frame -----
    /// While a drag or resize runs: the canvas snapshot without the selected
    /// objects and the objects where they are now. False otherwise.
    bool contributeSnapshotFrame(SnapshotFrame& snapshot, OverlayList& overlays);
    /// Leave the selected objects out of the containers while their drag
    /// background is captured, or while they are lifted.
    void contributeSceneExclusions(CanvasScene& scene) const;

    // ----- Selecting -----

    /**
     * @brief Select an object.
     * @param obj The object to select.
     * @param addToSelection If true, add to existing selection; if false, replace selection.
     * 
     * Emits objectSelectionChanged() if selection changes.
     */
    void selectObject(InsertedObject* obj, bool addToSelection = false);

    /**
     * @brief Deselect a specific object.
     * @param obj The object to deselect.
     * 
     * Emits objectSelectionChanged() if object was selected.
     */
    void deselectObject(InsertedObject* obj);

    /**
     * @brief Deselect all objects.
     * 
     * Emits objectSelectionChanged() if any objects were selected.
     */
    void deselectAllObjects();

    /**
     * @brief Deselect an object by its ID.
     * @param objectId The ID of the object to deselect.
     * 
     * Emits objectSelectionChanged() if the object was found and deselected.
     */
    void deselectObjectById(const QString& objectId);

    /**
     * @brief Clear the current object selection.
     */
    void clearObjectSelection();

    /**
     * @brief Handle cancel/escape action for ObjectSelect tool.
     * 
     * Behavior:
     * - If objects are selected: deselect all objects
     * - If no objects selected but clipboard has content: clear object clipboard
     * 
     * Used by the Escape key handler and ObjectSelectActionBar cancel button.
     */
    void cancelObjectSelectAction();

    /**
     * @brief Clear the internal object clipboard.
     * 
     * Emits objectClipboardChanged(false).
     */
    void clearObjectClipboard();

    /**
     * @brief Move all selected objects by a delta.
     * @param delta The offset to add to each object's position.
     * 
     * Phase O2.3.3: Moves objects and triggers viewport update.
     * Does NOT mark pages dirty (caller handles that on drag end).
     * In paged mode the selection is clamped so it stays within its page.
     */
    void moveSelectedObjects(const QPointF& delta);

    // ----- Commands -----

    /**
     * @brief Set the object insert mode.
     * @param mode The new insert mode (Image, Link, or Text).
     * 
     * Called by the main toolbar and shortcut dispatch.
     */
    void setObjectInsertMode(ObjectInsertMode mode);

    /**
     * @brief Set the object action mode.
     * @param mode The new action mode (Select or Create).
     * 
     * Called by ObjectSelectActionBar and shortcut dispatch.
     */
    void setObjectActionMode(ObjectActionMode mode);

    /**
     * @brief Insert image from a file path as an ImageObject.
     * @param filePath Path to the image file.
     * 
     * Phase O2.4: Handles pasting files copied from File Explorer.
     * Creates ImageObject at viewport center, adds to current page/tile,
     * saves to assets folder, and selects the new object.
     */
    ImageObject* insertImageFromFile(const QString& filePath);

    /**
     * @brief Open file dialog and insert selected image.
     * 
     * Phase C.0.5: Opens a file dialog to select an image file,
     * then calls insertImageFromFile() to insert it at viewport center.
     */
    void insertImageFromDialog();

    /// Selecting comes before adding: a press on a text box selects it instead of
    /// putting another one on it. For the new UI, which has no "add" and "select" modes.
    void setSelectsFirst(bool on) { m_selectsFirst = on; }

    // ----- On the lines of the paper (beta1 4.11) -----
    /// How far lines and columns are apart that text snaps to; 0: anywhere. Of a page, or of a canvas.
    /// Of the page the object is on
    PaperLook lookOf(const InsertedObject* object) const;
    struct Paper {
        qreal column = 0.0, line = 0.0;
    };
    /// Nothing on paper without lines, if it is turned off, or in the old UI.
    Paper paperFor(int pageIndex) const;
    static qreal newTextSize(const Paper& paper);
    /// For a finger, which doesn't draw a rectangle: a text that begins where it touched,
    /// and is as wide as there is room.
    void createTextAt(const QPointF& viewportPos);
    /// What another app has copied, into the middle of the view. False: there is no picture
    bool pasteSystemImage();
    /// All pictures in it, around that place of the viewport. They are selected afterwards.
    bool insertPictures(const QMimeData* data, const QPointF& viewportPos);
    static bool hasPictures(const QMimeData* data);
    /// Of all that are selected, in the viewport
    QRectF selectionBounds() const;

    /**
     * @brief Paste handler for ObjectSelect tool.
     * 
     * Phase O2.4: Tool-aware paste behavior.
     * Priority 1: System clipboard has image → pasteSystemImage()
     * Priority 2: Internal object clipboard → pasteObjects() (O2.6)
     * Does NOT fall back to lasso paste.
     */
    void pasteForObjectSelect();

    /**
     * @brief Delete all currently selected objects.
     * 
     * Phase O2.5: Removes each selected object from its page/tile,
     * creates undo entries, marks pages dirty, and clears selection.
     */
    void deleteSelectedObjects();

    /**
     * @brief Copy selected objects to internal clipboard.
     * 
     * Phase O2.6: Serializes each selected object to JSON and stores
     * in s_objectClipboard. Does not modify selection.
     *
     * Recognized text and link objects are skipped: neither is meaningful at a
     * second location. If that leaves nothing to copy, the previous clipboard
     * contents are kept rather than replaced with an empty list.
     */
    void copySelectedObjects();

    /**
     * @brief Paste objects from internal clipboard.
     * 
     * Phase O2.6.3: Deserializes objects from s_objectClipboard,
     * assigns new UUIDs, offsets positions, adds to current page/tile,
     * and selects the pasted objects.
     * @param inMiddle In the middle of the view and on the layer in use, arranged as
     *                 they were. Otherwise all of them are put where the mouse is.
     */
    void pasteObjects(bool inMiddle = false);

    /**
     * @brief Bring selected objects to front (highest zOrder in their affinity group).
     * 
     * Sets zOrder = max + 1 for each selected object within its affinity group.
     */
    void bringSelectedToFront();

    /**
     * @brief Send selected objects to back (lowest zOrder in their affinity group).
     * 
     * Sets zOrder = min - 1 for each selected object within its affinity group.
     */
    void sendSelectedToBack();

    /**
     * @brief Bring selected objects forward one step in z-order.
     * 
     * Swaps with the next higher zOrder object in the same affinity group.
     */
    void bringSelectedForward();

    /**
     * @brief Send selected objects backward one step in z-order.
     * 
     * Swaps with the next lower zOrder object in the same affinity group.
     */
    void sendSelectedBackward();

    /**
     * @brief Increase affinity of selected objects (move up in layer stack).
     * 
     * Moves objects to render after the next higher layer.
     * Maximum affinity is layerCount - 1 (on top of all strokes).
     */
    void increaseSelectedAffinity();

    /**
     * @brief Decrease affinity of selected objects (move down in layer stack).
     * 
     * Moves objects to render after the previous layer.
     * Minimum affinity is -1 (background, below all strokes).
     */
    void decreaseSelectedAffinity();

    /// Puts the selected objects on that layer, at the top of it. One step each.
    void moveSelectedToLayer(int layer);

    /**
     * @brief Toggle aspect ratio lock on the selected ImageObject.
     * 
     * Lock: adjusts width to match originalAspectRatio (keeping height),
     * re-centers the object, and sets maintainAspectRatio = true.
     * Unlock: sets maintainAspectRatio = false without changing size.
     * Only operates on single-selected ImageObjects.
     */
    void toggleImageAspectRatioLock();

    /**
     * @brief Send selected objects to background (affinity = -1).
     * 
     * Objects will render below all stroke layers.
     */
    void sendSelectedToBackground();

    /**
     * @brief Replace a recognized OCR block with an editable user text box.
     *
     * OCR objects are derived from ink and cannot be edited. Conversion hands
     * the recognized text to a normal current-version TextBoxObject, removes
     * the OCR object and its sidecar block, and suppresses the source strokes
     * so a later scan does not recreate a duplicate block. The whole exchange
     * is one undo action.
     *
     * @param ocr The OCR object to convert; may be locked or unlocked.
     * @param startEditing Start an inline edit session on the new text box.
     * @return True when the conversion happened. A paged conversion that
     *         cannot fit its reflowed height on the page is rejected and
     *         leaves the OCR object untouched.
     */
    bool convertOcrTextToTextBox(OcrTextObject* ocr, bool startEditing = true);

    // ----- Pointer gesture -----

    bool hasActiveObjectPointerGesture() const;

    void cancelObjectPointerGesture();

    // ----- Geometry and placement (also used by text boxes and links) -----

    /**
     * @brief Get the bounding rectangle of an object in viewport coordinates.
     * @param obj The object to get bounds for.
     * @return Bounding rectangle in viewport coordinates.
     * 
     * Converts the object's document-space bounds to viewport coordinates,
     * accounting for zoom and pan. Used for hit-testing resize handles.
     */
    QRectF objectBoundsInViewport(InsertedObject* obj) const;

    /**
     * @brief Detect which resize handle is at the given viewport position.
     * @param viewportPos Position in viewport coordinates.
     * @return The handle hit, or HandleHit::None if no handle hit.
     * 
     * Checks the 8 resize handles (corners + edges) and the rotation handle.
     * Only works when exactly one object is selected.
     * Reuses HandleHit enum from lasso transform.
     */
    HandleHit objectHandleAtPoint(const QPointF& viewportPos, bool finger = false) const;
    /// What is selected, can be moved, and is at or right beside this place
    InsertedObject* selectedUnderFinger(QPointF viewportPos) const;

    /**
     * @brief Clamp a page-local position so the object stays inside the page.
     * @param pageIndex Page the object belongs to.
     * @param pagePos Page-local top-left of the object.
     * @param size Object bounding size.
     * @return Clamped page-local position (unchanged in edgeless mode).
     *
     * Objects outside a page are unreachable by objectAtPoint(), which resolves
     * the page under the cursor first, so containment is what keeps them
     * selectable.
     */
    QPointF clampObjectPositionToPage(int pageIndex, QPointF pagePos, QSizeF size) const;

    /**
     * @brief Clamp an object's position in place against the page it sits on.
     * @param obj Object to clamp (page-local position).
     * @param pageIndex Page the object belongs to.
     * @return True if the position changed.
     */
    bool clampObjectToPage(InsertedObject* obj, int pageIndex) const;

    /**
     * @brief Relocate selected objects to correct tiles after movement (edgeless mode).
     * 
     * Phase O2.3.4: Called after drag ends to handle tile boundary crossing.
     * For each selected object, checks if its position puts it in a different tile.
     * If so, extracts from old tile and adds to new tile with adjusted position.
     * 
     * @return Number of objects that were relocated to different tiles.
     */
    int relocateObjectsToCorrectTiles();

    /**
     * @brief Get the next available zOrder for objects with a given affinity on a page.
     * @param page The page to check (can be a tile in edgeless mode).
     * @param affinity The layer affinity to check.
     * @return max(existing zOrders) + 1, or 0 if no objects with that affinity exist.
     * 
     * Used when inserting/pasting objects to ensure they appear on top of existing objects.
     */
    int getNextZOrderForAffinity(Page* page, int affinity) const;

    void showObjectGeometryFeedback(const QString& message,
                                    const QRectF& anchorViewportRect);

private:
    Document* document() const { return m_services.document(); }
    const ViewportCamera& camera() const { return m_services.camera(); }

    void beginObjectPointerGesture(const PointerEvent& pe);

    void resetObjectPointerGesture();

    /**
     * @brief Update object size during resize drag.
     * @param currentViewport Current viewport position of the pointer.
     * 
     * Called from handlePointerMove_ObjectSelect() during resize.
     * Calculates new size based on which handle is being dragged.
     * Implemented in O3.1.4.
     */
    void updateObjectResize(const QPointF& currentViewport);

    QVector<PageRelocation> relocateObjectsToCorrectPages();

    /**
     * @brief Record which page each selected object starts a drag on.
     */
    void captureObjectDragOriginPages();

    /**
     * @brief Position the dragged selection for a total drag delta.
     * @param totalDelta Offset from the drag start position, in document coords.
     *
     * Positions are always recomputed from m_objectOriginalPositions rather
     * than accumulated, so clamping is non-lossy: pushing the selection against
     * a page edge and dragging back resumes exact cursor tracking.
     *
     * In paged mode the whole selection is clamped as one group against the
     * page under its unclamped centre. Clamping the group instead of each
     * object preserves relative layout in a multi-selection, and picking the
     * target page from the unclamped centre keeps cross-page drags possible.
     */
    void updateObjectDrag(const QPointF& totalDelta);

    /**
     * @brief Normalize, constrain, and center a newly supplied raster image.
     * @return False when the current page/tile has no valid insertion bounds.
     */
    bool prepareFreshImageForInsertion(ImageObject& imageObject);

    ImageObject* insertPreparedImage(const QImage& image,
                                     const QByteArray& encodedData = QByteArray(),
                                     const QByteArray& encodedFormat = QByteArray());
    int insertPage() const;

    /**
     * @brief Capture background snapshot for object drag/resize optimization.
     * 
     * Similar to LassoController::captureSelectionBackground().
     */
    void captureObjectDragBackground();

    /**
     * @brief Whether the selected objects are drawn over the canvas, not on their pages.
     *
     * Without a snapshot, once a drag or resize has changed something: they can
     * be taken onto the next page, or out of the view of their own.
     */
    bool selectionIsLifted() const;

    /// Apply the resize step that waits, if there is one.
    void applyWaitingResize();

    /**
     * @brief Pre-render selected objects to cache at current zoom level.
     */
    void cacheSelectedObjectsForDrag();

    /// Hover highlight, text box rubber band, geometry feedback, selection
    /// boxes and the single-selection handles.
    void addObjectSelectionOverlays(OverlayList& out);

    /// The dragged objects (drag fast path), then their selection overlays.
    void addSelectedObjectsOverlays(OverlayList& out);

    QRectF proposedTextBoxCreationRect(const QPointF& startPoint,
                                       const QPointF& currentPoint,
                                       int pageIndex) const;

    QRectF proposedTextBoxCreationRectInViewport() const;
    /// Text on a screen smaller than kPhone is written with the page so close that its letters
    /// are at least that high (QuickWords), and a new one is no wider than what is seen then.
    static constexpr qreal kPhone = 600.0, kReadable = 15.0;
    /// Of a text that begins at @p start, for a tap.
    QRectF roomForText(const QPointF& start, int pageIndex) const;

    /// The nearest place on @p paper for the corner of something as large as @p size. @p page: its
    /// size, or empty on a canvas, where the paper begins anew with each tile.
    static QPointF onPaper(const QPointF& corner, const QSizeF& size, const Paper& paper, const QSizeF& page);
    static bool standsOnLines(const InsertedObject* object);
    /// Where the page of an object that is being moved begins, or its tile, in document coordinates
    QPointF originOf(const InsertedObject* object, int pageIndex) const;
    /// What is to be added to a drag, so that the first text on lines gets onto some
    QPointF dragOntoLines(const QPointF& delta, int targetPage) const;

    void pushObjectDeleteUndo(InsertedObject* obj, int pageIndex = -1,
                              Document::TileCoord tileCoord = {0, 0});

    void pushObjectMoveUndo(InsertedObject* obj, const QPointF& oldPos,
                            int pageIndex = -1,
                            Document::TileCoord oldTile = {0, 0},
                            Document::TileCoord newTile = {0, 0},
                            int oldPageIndex = -1,
                            int newPageIndex = -1);

    void pushObjectResizeUndo(InsertedObject* obj, const QPointF& oldPos,
                              const QSizeF& oldSize, qreal oldRotation = 0.0,
                              bool oldAspectLock = true,
                              const TextBoxState* oldTextBoxState = nullptr);

    void pushObjectAffinityUndo(InsertedObject* obj, int oldAffinity);

    /**
     * @brief Whether a drag starting at this point would be refused.
     *
     * True only over an already-selected annotation under ObjectSelect, which
     * is exactly where a drag would otherwise begin. Pressing an unselected
     * annotation to select it is a normal thing to do, so this stays false
     * there rather than advertising a refusal that does not apply.
     */
    bool pointerOverUndraggableAnnotation(const QPointF& viewportPos) const;

    ObjectHost& m_host;

    /**
     * @brief Currently selected inserted objects.
     * 
     * Non-owning pointers to objects in pages/tiles.
     * Objects are owned by Page::objects vector.
     * Selection is cleared when switching pages/tiles or when objects are deleted.
     */
    QList<InsertedObject*> m_selectedObjects;
    bool m_selectsFirst = false;
    /// The press was on a text that was selected before: without a movement, it is edited.
    bool m_pressedSelectedText = false;
    void cannotRead(const QString& file);

    /**
     * @brief Object currently under the cursor (for hover highlight).
     * 
     * Non-owning pointer, nullptr if no object is hovered.
     * Updated on mouse move when ObjectSelect tool is active.
     */
    InsertedObject* m_hoveredObject = nullptr;

    /**
     * @brief Current object insertion mode.
     * 
     * Phase C.2.4: Determines whether clicking in create mode inserts
     * an ImageObject or LinkObject. Auto-updated when selecting objects.
     */
    ObjectInsertMode m_objectInsertMode = ObjectInsertMode::Image;

    /**
     * @brief Current object action mode.
     * 
     * Phase C.4.1: Determines whether clicking selects existing objects
     * or creates new ones. Default is Select.
     */
    ObjectActionMode m_objectActionMode = ObjectActionMode::Select;

    /**
     * @brief Effective mode and initiating button for the active mouse gesture.
     *
     * The persistent action-bar mode is never changed by the right-button
     * alternate gesture.
     */
    Qt::MouseButton m_objectGestureButton = Qt::NoButton;

    ObjectActionMode m_objectGestureActionMode = ObjectActionMode::Select;

    /**
     * @brief Whether we're currently dragging to create a text box.
     */
    bool m_isCreatingTextBox = false;

    QPointF m_textBoxCreateStartDoc;   // page-local coords of press point

    int m_textBoxCreatePageIndex = -1; // page index where creation started

    std::unique_ptr<QTimer> m_objectGeometryFeedbackTimer;  ///< Clears the geometry feedback

    QString m_objectGeometryFeedbackText;

    QRectF m_objectGeometryFeedbackAnchor;

    /// Object the pending right-press landed on, or empty when it landed on
    /// bare page. Pressing bare page creates an object, which must not be
    /// accompanied by a menu.
    QString m_contextMenuObjectId;

    /**
     * @brief Whether we're currently dragging selected objects.
     */
    bool m_isDraggingObjects = false;

    /**
     * @brief Viewport position where object drag started.
     */
    QPointF m_objectDragStartViewport;

    /**
     * @brief Document position where object drag started.
     *
     * Fixed for the whole drag: positions are recomputed from
     * m_objectOriginalPositions plus the total delta on every move, so page
     * clamping can push the selection back without the anchor drifting.
     */
    QPointF m_objectDragStartDoc;

    /**
     * @brief Original positions of objects before drag started.
     * 
     * Maps object ID to its position at drag start.
     * Used to create undo entry when drag completes.
     * Cleared when drag ends or is cancelled.
     */
    QMap<QString, QPointF> m_objectOriginalPositions;

    /**
     * @brief Page each dragged object belonged to at drag start (paged mode).
     *
     * Objects keep their origin page's local coordinates for the duration of
     * the drag; ownership only changes on release via
     * relocateObjectsToCorrectPages(). This map converts those coordinates to
     * document space so the selection can be clamped against the page it is
     * being dragged onto.
     */
    QMap<QString, int> m_objectOriginalPageIndices;

    QSet<int> m_pendingThumbnailPages;

    /**
     * @brief Whether a resize operation is in progress.
     * 
     * Set to true when user starts dragging a resize handle,
     * set to false when drag is released or cancelled.
     */
    bool m_isResizingObject = false;

    /**
     * @brief Which resize handle is being dragged.
     * 
     * Valid when m_isResizingObject is true.
     * Determines how mouse movement affects object size.
     */
    HandleHit m_objectResizeHandle = HandleHit::None;

    /**
     * @brief Viewport position where resize drag started.
     * 
     * Used to calculate drag delta during resize operation.
     */
    QPointF m_resizeStartViewport;

    /**
     * @brief Object size before resize started.
     * 
     * Used for undo and to calculate new size based on drag delta.
     */
    QSizeF m_resizeOriginalSize;

    /**
     * @brief Object position before resize started.
     * 
     * Needed because some resize handles (e.g., TopLeft) change both
     * position and size. Used for undo entry.
     */
    QPointF m_resizeOriginalPosition;

    /**
     * @brief Object rotation before resize/rotate started (Phase O3.1.8.2).
     * 
     * Stored when user starts dragging any handle, used for rotation undo.
     */
    qreal m_resizeOriginalRotation = 0.0;

    /**
     * @brief Object center in DOCUMENT coordinates at resize start.
     * 
     * In edgeless mode, object positions are tile-local, but pointer events
     * give document-global coordinates. This member stores the document-global
     * center for correct scale calculations in updateObjectResize().
     * 
     * BF: Without this, edgeless resize mixed tile-local and document-global
     * coordinates, causing extreme scaling jumps.
     */
    QPointF m_resizeObjectDocCenter;

    /**
     * @brief Page holding the object being resized (paged mode, -1 otherwise).
     *
     * Cached at resize start so updateObjectResize() can clamp against the
     * page every frame without searching pages.
     */
    int m_resizeObjectPageIndex = -1;

    bool m_hasResizeTextBoxState = false;

    bool m_textBoxResizeActivated = false;

    bool m_textBoxResizeChanged = false;

    TextBoxState m_resizeOriginalTextBoxState;

    TextBoxState m_resizeBaseTextBoxState;

    TextBoxState m_resizeLastAcceptedTextBoxState;

    /**
     * @brief Viewport snapshot excluding selected objects.
     * 
     * Captured when drag/resize starts. During drag/resize, this is drawn
     * as background instead of re-rendering everything.
     */
    QPixmap m_objectDragBackgroundSnapshot;

    /**
     * @brief Device pixel ratio of the object drag snapshot.
     */
    qreal m_objectDragSnapshotDpr = 1.0;

    /**
     * @brief Temporary flag to exclude selected objects during snapshot capture.
     * 
     * Set true before grab(), false after. paintEvent checks this to skip
     * rendering selected objects.
     */
    bool m_skipSelectedObjectRendering = false;

    /**
     * @brief Phase O4.1.3: Throttle drag updates to ~60fps.
     * 
     * High-DPI mice/tablets can send 100s of events per second.
     * We throttle repaints to avoid excessive CPU usage.
     */
    QElapsedTimer m_dragUpdateTimer;

    /**
     * @brief Phase O4.1.2: Pre-rendered cache of selected objects at current zoom.
     * 
     * When drag/resize starts, we render the selected objects to this pixmap
     * at the current zoom level. During drag, we just draw this cache at the
     * new position - no image scaling needed! This is much faster than calling
     * ImageObject::render() which scales the source image every frame.
     */
    QPixmap m_dragObjectRenderedCache;

    /**
     * @brief Offset from viewport origin to where the cache should be drawn.
     * 
     * This is the viewport position of the object's origin (page/tile origin
     * in viewport coords) at the time the cache was created. During drag,
     * we calculate the new position based on drag delta.
     */
    QPointF m_dragObjectCacheOrigin;

    /// The last resize step, if it has not been applied yet.
    std::optional<QPointF> m_waitingResize;

    /// A frame has shown the resize step applied last (canvases without a
    /// snapshot: one step per frame).
    bool m_resizeStepShown = true;

    /**
     * @brief Page index or tile coord where the dragged object lives.
     * 
     * Cached at drag start to avoid searching all pages/tiles every frame.
     */
    int m_dragObjectPageIndex = -1;

    Document::TileCoord m_dragObjectTileCoord = {0, 0};

    // Re-entrancy guard for modal dialogs opened from canvas press handlers.
    // On ChromeOS Crostini and KDE Plasma 6 Wayland, QTabletEvents leak into
    // the modal QFileDialog's nested event loop (the modal grab does not
    // suppress tablet events the way it does mouse events). Without this
    // guard, every leaked stylus press re-enters handlePointerPress_ObjectSelect
    // and opens another file dialog, stacking until the app crashes.
    bool m_objectInsertDialogActive = false;
    std::optional<QPointF> m_insertAt;  ///< In the viewport, while pictures are added there

    /// Pointer moves during a drag or resize are applied at most this often.
    static constexpr qint64 DRAG_UPDATE_INTERVAL_MS = 16;  // ~60fps

    /**
     * @brief Internal clipboard for copied objects (shared across all viewports).
     *
     * Each entry is a complete JSON representation of an InsertedObject.
     * Static so cross-viewport and cross-tab paste works.
     */
    static QList<QJsonObject> s_objectClipboard;
    static QList<QPointF> s_objectClipboardCenters;  ///< Of each, in its document

    struct ClipboardImageAsset {
        QPixmap pixmap;
        QByteArray encodedData;
        QByteArray format;
    };

    /**
     * @brief Cached image assets for cross-document object paste.
     *
     * Original encoded bytes are retained when reasonably sized so JPEG/WebP
     * and other source formats do not become PNG merely by crossing documents.
     */
    static QMap<QString, ClipboardImageAsset> s_objectClipboardAssets;

    /// All other files the copied objects use, by their name in the notebook.
    struct ClipboardFile {
        QString path;                    ///< Where it was
        std::optional<QByteArray> data;  ///< Unless it was too large
    };
    static QMap<QString, ClipboardFile> s_objectClipboardFiles;
    static bool s_objectClipboardTurned;  ///< PaperLook::turned where they come from

    friend class DocumentViewportTests;
    friend class ViewportGoldenTests;
    friend class GpuGoldenTests;
    friend class GpuHostTests;
    friend class ToolControllerTests;
    friend class DocumentSessionTests;
    friend class EdgelessBorderTests;
    friend class ObjectLocatorTests;
};
