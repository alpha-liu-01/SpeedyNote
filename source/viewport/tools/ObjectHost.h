#pragma once

// ============================================================================
// ObjectHost - what the object tools still need from the viewport (R1 Phase 6)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// The object tools work with each other and with code still in the viewport:
// ObjectSelectController (Task 6.1) needs text boxes (TextBoxController, Task
// 6.2), the link bar, link creation and position pairing (Task 6.3), and the
// Highlighter's adjust mode and OCR cache (Task 6.4). This lists exactly those
// calls, so the coupling stays visible.
//
// DocumentViewport implements it privately: groups whose code has moved are
// forwarded to the controller that owns them, the rest are still its own.
// ============================================================================

#include "../../core/Document.h"  // Document::TileCoord

#include <QColor>
#include <QPointF>
#include <QRectF>
#include <QString>

class CanvasBar;
class InsertedObject;
struct HighlightRegion;
class LinkObject;
class Page;
class TextBoxObject;
struct TextBoxState;
struct UndoAction;

class ObjectHost {
public:
    virtual ~ObjectHost() = default;

    // ----- Locating objects (shared with links and the Highlighter) -----
    /// Topmost visible object at a document point, or null.
    virtual InsertedObject* objectAtPoint(const QPointF& docPoint) const = 0;
    /// Loaded page holding @p obj (paged mode), or -1.
    virtual int pageIndexForObject(InsertedObject* obj) const = 0;
    /// Edgeless: the loaded tile holding @p obj. Paged: the current page.
    virtual Page* findPageContainingObject(InsertedObject* obj,
                                           Document::TileCoord* outTileCoord = nullptr) = 0;
    virtual Page* locateObjectContainer(const QString& objectId, int& pageIndex,
                                        Document::TileCoord& tileCoord) const = 0;
    /// Undo entry for an inserted object (links and text boxes push them too).
    virtual void pushObjectInsertUndo(InsertedObject* obj, int pageIndex = -1,
                                      Document::TileCoord tileCoord = {0, 0}) = 0;

    // ----- Viewport helpers -----
    /// The canvas context menus (the viewport builds them).
    virtual void showObjectContextMenu(const QPoint& globalPos) = 0;
    virtual void showTextSelectionContextMenu(const QPoint& globalPos) = 0;
    /// Background a new text box gets on @p page (paper colour, dark mode).
    virtual QColor textBackdropForPage(const Page* page) const = 0;
    /// Position a floating bar (format bar, link bar) next to @p anchorRect.
    virtual void placeFloatingBar(CanvasBar& bar, const QRectF& anchorRect) = 0;

    // ----- Text boxes (TextBoxController, Task 6.2) -----
    virtual void closeTextBoxFormatPopups(bool acceptPreview) = 0;
    virtual void finishTextBoxFormatInteraction(bool accept) = 0;
    virtual void updateTextBoxFormatBarGeometry() = 0;
    virtual bool inlineEditActive() const = 0;
    /// Object being edited inline (meaningful while inlineEditActive()).
    virtual QString inlineEditObjectId() const = 0;
    virtual void commitInlineTextEdit() = 0;
    virtual void startInlineTextEdit(TextBoxObject* textBox, bool newBox) = 0;
    virtual void endInlineTextEdit(bool commit, bool targetBeingDeleted = false) = 0;
    virtual void createTextBoxAtRect(int pageIndex, const QRectF& rect,
                                     const QPointF& viewportPos) = 0;
    virtual bool textBoxGeometryProposalAllowed(const TextBoxState& oldState,
                                                const TextBoxState& proposedState,
                                                int pageIndex) const = 0;
    virtual void applyOcrConversion(const UndoAction& action) = 0;
    /// Font colour of a new text box (the pen colour).
    virtual QColor newTextBoxColor() const = 0;
    /// A right-press landed on the box being edited: its context menu is the
    /// inline editor's, not an object gesture.
    virtual bool inlineEditorClaimsContextMenu() const = 0;
    /// A double-click asks to convert an OCR object into a text box.
    virtual void requestOcrConversion(InsertedObject* obj) = 0;

    // ----- Links (LinkController, Task 6.3) -----
    virtual void closeLinkObjectBarPopups(bool acceptPreview) = 0;
    virtual void updateLinkObjectBarGeometry() = 0;
    virtual void createLinkObjectAtPosition(int pageIndex, const QPointF& pagePos,
                                            const QPointF& viewportPos) = 0;
    virtual bool positionPairingActive() const = 0;
    /// Origin of the half-made position link (meaningful while it is active).
    virtual QString positionPairingOriginId() const = 0;
    virtual void cancelPositionLinkPairing() = 0;
    /// The single selected link, when the link bar shows it, or null.
    virtual LinkObject* selectedLinkForBar() const = 0;
    /// Copy the selected annotation's note text to the system clipboard.
    virtual void copyAnnotationText() = 0;
    /// Tell the user something did not work (userWarning()).
    virtual void warnUser(const QString& message) = 0;
    /// Ask the app to open a link slot's markdown note (requestOpenMarkdownNote()).
    virtual void openMarkdownNote(const QString& noteId, const QString& linkObjectId) = 0;
    /// A link's description or colour changed (linkObjectAppearanceChanged()).
    virtual void notifyLinkObjectAppearance(const QString& linkObjectId,
                                            const QString& description,
                                            const QColor& color) = 0;

    // ----- Highlighter (HighlighterController, Task 6.4) -----
    virtual void commitHighlightAdjust() = 0;
    /// Start adjusting the selected annotation's highlight; false if there is
    /// nothing to adjust.
    virtual bool beginHighlightAdjust() = 0;
    /// The annotation being adjusted, or empty.
    virtual QString highlightAdjustObjectId() const = 0;
    /// The selected annotation whose highlight colour or style the link bar
    /// edits, or null.
    virtual LinkObject* selectedHighlightForAppearance() const = 0;
    /// Record an appearance change of @p link's highlight (undo, repaint).
    virtual void finishRegionAppearanceChange(LinkObject* link,
                                              const HighlightRegion& oldRegion,
                                              const QColor& oldIconColor) = 0;
    virtual void discardHighlightAdjust() = 0;
    virtual void invalidateOcrBlockCache(int pageIndex = -1) = 0;
    /// The tool is switching to the Highlighter to adjust the selected
    /// annotation (the selection must survive the switch).
    virtual bool enteringAdjustMode() const = 0;
    /// A text selection was finalized (textSelected()).
    virtual void notifyTextSelected(const QString& text) = 0;
};
