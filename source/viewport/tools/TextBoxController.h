#pragma once

// ============================================================================
// TextBoxController - creating text boxes and editing them in place
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md,
// Task 6.2). Text boxes are objects (ObjectSelectController selects, drags and
// resizes them); this controller adds what is particular to them: creating one
// from a dragged rectangle, writing in it, and changing how it looks. What one
// writes with is the host's (CanvasHost::wordEditor()); this controller drives it.
// ============================================================================

#include "ObjectHost.h"
#include "../CanvasHost.h"
#include "../ViewportServices.h"
#include "../../objects/TextBoxObject.h"  // TextBoxState

#include <QPoint>
#include <QPointF>
#include <QRectF>
#include <QTimer>
#include <QVariant>

#include <functional>

class ObjectSelectController;
class ViewportCamera;

class TextBoxController {
public:
    using TextBoxFormatChange = ::TextBoxFormatChange;

    struct InlineTextEditSession {
        Document* document = nullptr;
        QString objectId;
        int pageIndex = -1;
        Document::TileCoord tileCoord = {0, 0};
        TextBoxState startState;
        TextBoxState lastAcceptedState;
        bool active = false;
        bool newBox = false;
        // The text is in the word editor until keepInlineTextEdit()
        bool plain = false;     ///< It shows the Markdown itself
        bool turned = false;  ///< PaperLook of the page when it was opened
        bool touched = false;
        bool kept = false;      ///< keepInlineTextEdit() has changed the page

        void clear() {
            document = nullptr;
            objectId.clear();
            pageIndex = -1;
            tileCoord = {0, 0};
            startState = TextBoxState();
            lastAcceptedState = TextBoxState();
            active = false;
            newBox = false;
            plain = touched = kept = false;
        }
    };

    TextBoxController(ViewportServices& services, ObjectHost& host, ObjectSelectController& objects);
    ~TextBoxController();

    TextBoxController(const TextBoxController&) = delete;
    TextBoxController& operator=(const TextBoxController&) = delete;

    // ----- Session queries (the viewport's pins, scene and menus) -----
    bool inlineEditActive() const { return m_inlineEditSession.active; }
    const QString& inlineEditObjectId() const { return m_inlineEditSession.objectId; }
    /// The object being edited on @p pageIndex of @p document (paged), or empty.
    QString editedObjectOnPage(const Document* document, int pageIndex) const;
    /// The object being edited in @p tile of @p document (edgeless), or empty.
    QString editedObjectInTile(const Document* document, Document::TileCoord tile) const;
    /// A right-press landed on the box being edited: the coming context menu
    /// is the editor's.
    bool contextMenuTargetsInlineEditor() const { return m_contextMenuTargetsInlineEditor; }
    void clearContextMenuTargetsInlineEditor() { m_contextMenuTargetsInlineEditor = false; }
    /// @p objectId is being deleted: end writing in it
    /// without committing.
    void objectGoingAway(const QString& objectId);

    // ----- Editing -----

    bool hasActiveInlineTextEdit() const;

    bool inlineTextEditorHasFocus() const;

    /**
     * @brief Claim a right-press on the inline editor's box for its text menu.
     *
     * Also forgets the previous context-menu target. Has to run before the
     * outside-click commit, which would dismiss the editor the menu belongs to.
     * @return true if claimed; the press goes no further.
     */
    bool claimPressForInlineEditor(Qt::MouseButton button, QPointF viewportPos);

    /**
     * @brief Does @p viewportPos fall on the text box currently being edited?
     *
     * The editor only covers the text, so the box's padding and border still
     * belong to the canvas. They count as part of the editor.
     */
    bool inlineEditTargetContains(const QPointF& viewportPos) const;

    void startInlineTextEdit(TextBoxObject* textBox, bool newBox);

    void commitInlineTextEdit();

    void cancelInlineTextEdit();

    void endInlineTextEdit(bool commit, bool targetBeingDeleted = false);

    void updateInlineTextEditorGeometry();

    /// While text is written in it, steps to undo are those within the text.
    CanvasWordEditor* openWordEditor() const
    {
        return m_borrower.end || m_inlineEditSession.active ? m_words : nullptr;
    }

    /// Somebody else writes with the word editor: a note in its card (beta1 5.3).
    struct Borrower {
        std::function<void()> changed;
        std::function<void()> keep;   ///< What was typed so far; typing goes on
        std::function<void()> end;    ///< It is still open, and closed right after this.
    };
    /// Whatever ends the writing in a text box ends this, too. Null if there is none.
    CanvasWordEditor* lendWords(Borrower borrower);
    bool wordsAreLent() const { return bool(m_borrower.end); }

    /// A web address, or a place in this notebook
    void openLink(const QString& link);

    /// What was typed so far goes to the page, and typing goes on. For saving.
    /// @p settled: with the word that the keyboard is still putting together
    void keepInlineTextEdit(bool settled = false);

    /// Ticks the box in a list that is at @p docPoint, or follows the link there.
    /// @return false if there is neither.
    bool useTextAt(TextBoxObject* textBox, const QPointF& docPoint, bool links);

    /// One change of the whole selected box, as one step to undo.
    void changeSelectedTextBox(TextBoxFormatChange change, const QVariant& value);

    TextBoxObject* selectedTextBoxForFormatting() const;

    /**
     * @brief Create a TextBoxObject at the specified rectangle (Phase 2C).
     * @param pageIndex The page to create on.
     * @param rect The rectangle in page-local coordinates.
     * @param viewportPos A viewport position for tile determination in edgeless mode.
     */
    void createTextBoxAtRect(int pageIndex, const QRectF& rect, const QPointF& viewportPos);

    bool textBoxGeometryProposalAllowed(const TextBoxState& oldState,
                                        const TextBoxState& proposedState,
                                        int pageIndex) const;

    bool locateTextBoxObject(TextBoxObject* textBox, int& pageIndex,
                             Document::TileCoord& tileCoord) const;

private:
    Document* document() const { return m_services.document(); }
    const ViewportCamera& camera() const { return m_services.camera(); }
    static void preserveTextBoxTopAnchor(const TextBoxState& previous,
                                         TextBoxState& candidate);

    void markTextBoxFormatCommitted(int pageIndex,
                                    Document::TileCoord tileCoord);

    static bool textBoxStatesEqual(const TextBoxState& lhs,
                                   const TextBoxState& rhs);

    TextBoxObject* resolveInlineTextBox() const;

    void openWords(TextBoxObject* textBox);
    /// As it is stored
    StyledText typedWords() const;
    void handleWordsChanged();
    void takeWords(TextBoxObject* textBox);
    void markKept();
    CanvasWordEditor::Place wordsPlace(const TextBoxObject* textBox) const;
    QPointF containerOrigin() const;
    CanvasWordEditor* words();

    void markInlineTextEditCommitted();

    void removeUncommittedInlineTextBox();

    void pushObjectTextEditUndo(
        TextBoxObject* obj, const TextBoxState& oldState,
        const TextBoxState& newState, int pageIndex,
        Document::TileCoord oldTile = {0, 0},
        Document::TileCoord newTile = {0, 0});

    ViewportServices& m_services;
    ObjectHost& m_host;
    ObjectSelectController& m_objects;
    CanvasWordEditor* m_words = nullptr;  ///< The host's
    QTimer m_keepSoon;
    Borrower m_borrower;

    InlineTextEditSession m_inlineEditSession;

    /// Set on a right-press that landed on the box being edited: neither the press nor what
    /// follows it ends the writing.
    bool m_contextMenuTargetsInlineEditor = false;

    friend class DocumentViewportTests;
    friend class ViewportGoldenTests;
    friend class ToolControllerTests;
    friend class DocumentSessionTests;
};
