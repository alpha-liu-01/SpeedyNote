#pragma once

// ============================================================================
// TextBoxController - creating text boxes and editing them in place
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md,
// Task 6.2). Text boxes are objects (ObjectSelectController selects, drags and
// resizes them); this controller adds what is particular to them: creating one
// from a dragged rectangle, the inline editor session (a live preview that
// becomes one undo entry, or nothing if cancelled), and the format bar's
// preview-then-commit transaction. The editor and the format bar are child
// widgets of the viewport (it owns them); this controller drives them.
// ============================================================================

#include "ObjectHost.h"
#include "../ViewportServices.h"
#include "../../objects/TextBoxObject.h"  // TextBoxState

#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QPoint>
#include <QPointF>
#include <QRectF>
#include <QVariant>

class InlineTextBoxEditor;
class ObjectSelectController;
class TextBoxFormatBar;
class ViewportCamera;

class TextBoxController {
public:
    enum class TextBoxFormatChange {
        FontSize,
        FontFamily,
        Alignment,
        FontColor,
        BackgroundColor,
        BackgroundOpacity,
        Border
    };

    struct InlineTextEditSession {
        Document* document = nullptr;
        QString objectId;
        int pageIndex = -1;
        Document::TileCoord tileCoord = {0, 0};
        TextBoxState startState;
        TextBoxState lastAcceptedState;
        bool active = false;
        bool newBox = false;

        void clear() {
            document = nullptr;
            objectId.clear();
            pageIndex = -1;
            tileCoord = {0, 0};
            startState = TextBoxState();
            lastAcceptedState = TextBoxState();
            active = false;
            newBox = false;
        }
    };

    struct TextBoxFormatTransaction {
        Document* document = nullptr;
        QString objectId;
        int pageIndex = -1;
        Document::TileCoord tileCoord = {0, 0};
        TextBoxState startState;
        TextBoxState lastAcceptedState;
        QRectF dirtyViewport;
        bool active = false;
        bool attachedToInlineEdit = false;

        void clear() {
            document = nullptr;
            objectId.clear();
            pageIndex = -1;
            tileCoord = {0, 0};
            startState = TextBoxState();
            lastAcceptedState = TextBoxState();
            dirtyViewport = QRectF();
            active = false;
            attachedToInlineEdit = false;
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
    /// Open the editor's text menu at @p globalPos if an edit is active.
    bool showEditorContextMenu(const QPoint& globalPos);
    /// The next context-menu event belongs to the canvas (an alternate-button
    /// gesture ended over the editor).
    void suppressNextEditorContextMenu();
    /// @p objectId is being deleted: end an edit or format transaction on it
    /// without committing.
    void objectGoingAway(const QString& objectId);
    void setDarkMode(bool dark);

    // ----- Editing -----

    bool hasActiveInlineTextEdit() const;

    bool inlineTextEditorHasFocus() const;

    bool textBoxFormatBarHasFocus() const;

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
     * The editor widget only covers the text area, so the box's padding and
     * border still belong to the canvas. Treating that ring as part of the
     * editor keeps a right-click anywhere on the box from committing the
     * session before its context menu can open.
     */
    bool inlineEditTargetContains(const QPointF& viewportPos) const;

    void startInlineTextEdit(TextBoxObject* textBox, bool newBox);

    void commitInlineTextEdit();

    void cancelInlineTextEdit();

    void endInlineTextEdit(bool commit, bool targetBeingDeleted = false);

    void updateInlineTextEditorGeometry();

    void closeTextBoxFormatPopups(bool acceptPreview);

    void finishTextBoxFormatInteraction(bool accept);

    void updateTextBoxFormatBarGeometry();

    void syncTextBoxFormatBar();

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
    /// Connect a widget signal; disconnected when this controller goes away,
    /// since the widgets outlive it (the viewport deletes them).
    template <typename Widget, typename Signal, typename Slot>
    void connectWidget(Widget* widget, Signal signal, Slot slot);

    TextBoxObject* resolveTextBoxFormatTarget() const;

    void ensureTextBoxFormatBar();

    void beginTextBoxFormatInteraction();

    static void preserveTextBoxTopAnchor(const TextBoxState& previous,
                                         TextBoxState& candidate);

    void applyTextBoxFormatPreview(TextBoxFormatChange change,
                                   const QVariant& value);

    void markTextBoxFormatCommitted(int pageIndex,
                                    Document::TileCoord tileCoord);

    static bool textBoxStatesEqual(const TextBoxState& lhs,
                                   const TextBoxState& rhs);

    TextBoxObject* resolveInlineTextBox() const;

    QRectF inlineTextEditorRect(TextBoxObject* textBox) const;

    void handleInlineTextSourceChanged(const QString& source);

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
    QList<QMetaObject::Connection> m_widgetConnections;
    bool m_isDarkMode = false;

    InlineTextBoxEditor* m_inlineTextBoxEditor = nullptr;

    InlineTextEditSession m_inlineEditSession;

    bool m_revertingInlineText = false;

    /// Set on a right-press that landed on the box being edited, so the
    /// context menu that follows opens the editor's menu instead of the
    /// canvas one. Creating a box can never set it: at press time the click
    /// was on bare page.
    bool m_contextMenuTargetsInlineEditor = false;

    TextBoxFormatBar* m_textBoxFormatBar = nullptr;

    TextBoxFormatTransaction m_textBoxFormatTransaction;

    friend class DocumentViewportTests;
    friend class ViewportGoldenTests;
    friend class ToolControllerTests;
    friend class DocumentSessionTests;
};

template <typename Widget, typename Signal, typename Slot>
void TextBoxController::connectWidget(Widget* widget, Signal signal, Slot slot)
{
    m_widgetConnections << QObject::connect(widget, signal, widget, std::move(slot));
}
