// ============================================================================
// TextBoxController - Implementation
// ============================================================================
// R1 Task 6.2. Moved out of DocumentViewport (text box creation, the inline
// edit session, the format bar transaction and their geometry) unchanged, with
// the viewport reached through ViewportServices and ObjectHost, and the object
// selection through ObjectSelectController.
// ============================================================================

#include "TextBoxController.h"

#include "ObjectGeometry.h"
#include "ObjectSelectController.h"
#include "../InputRouter.h"
#include "../ObjectLocator.h"
#include "../UndoSink.h"
#include "../ViewportCamera.h"
#include "../../core/Document.h"
#include "../../core/Page.h"
#include "../../objects/TextBoxObject.h"
#include "../../ui/panels/InlineTextBoxEditor.h"
#include "../../ui/panels/TextBoxFormatBar.h"
#include "../../../markdown/qmarkdowntextedit.h"

#include <QApplication>
#include <QCoreApplication>
#include <QTextEdit>
#include <QUuid>
#include <QWidget>

#include <cmath>

TextBoxController::TextBoxController(ViewportServices& services, ObjectHost& host,
                                     ObjectSelectController& objects)
    : m_services(services)
    , m_host(host)
    , m_objects(objects)
{
}

TextBoxController::~TextBoxController()
{
    // The editor and the format bar are the viewport's children and outlive
    // this controller; nothing they emit may reach it any more.
    for (const QMetaObject::Connection& connection : std::as_const(m_widgetConnections)) {
        QObject::disconnect(connection);
    }
}

// ============================================================================
// Session queries
// ============================================================================

QString TextBoxController::editedObjectOnPage(const Document* document, int pageIndex) const
{
    return (m_inlineEditSession.active && m_inlineEditSession.document == document
            && m_inlineEditSession.pageIndex == pageIndex)
        ? m_inlineEditSession.objectId : QString();
}

QString TextBoxController::editedObjectInTile(const Document* document,
                                              Document::TileCoord tile) const
{
    return (m_inlineEditSession.active && m_inlineEditSession.document == document
            && m_inlineEditSession.tileCoord == tile)
        ? m_inlineEditSession.objectId : QString();
}

bool TextBoxController::showEditorContextMenu(const QPoint& globalPos)
{
    if (!m_inlineTextBoxEditor || !m_inlineEditSession.active) {
        return false;
    }
    m_inlineTextBoxEditor->showTextContextMenu(globalPos);
    return true;
}

void TextBoxController::suppressNextEditorContextMenu()
{
    if (m_inlineEditSession.active && m_inlineTextBoxEditor) {
        m_inlineTextBoxEditor->suppressNextContextMenu();
    }
}

void TextBoxController::objectGoingAway(const QString& objectId)
{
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
}

void TextBoxController::setDarkMode(bool dark)
{
    m_isDarkMode = dark;
    if (m_textBoxFormatBar)
        m_textBoxFormatBar->setDarkMode(dark);
    if (m_inlineTextBoxEditor && m_inlineEditSession.active)
        updateInlineTextEditorGeometry();
    updateTextBoxFormatBarGeometry();
}

// ============================================================================
// Inline editor
// ============================================================================

bool TextBoxController::claimPressForInlineEditor(Qt::MouseButton button, QPointF viewportPos)
{
    m_objects.clearContextMenuObjectId();

    // A right-press on the box being edited is asking for that editor's text
    // menu. It has to be recognised before the outside-click commit, which
    // would otherwise dismiss the editor the menu belongs to. The editor
    // widget covers only the text area, so these are the presses that land on
    // the box's padding ring or border.
    m_contextMenuTargetsInlineEditor =
        m_services.currentTool() == ToolType::ObjectSelect
        && button == Qt::RightButton
        && inlineEditTargetContains(viewportPos);
    return m_contextMenuTargetsInlineEditor;
}

bool TextBoxController::hasActiveInlineTextEdit() const
{
    return m_inlineEditSession.active;
}

bool TextBoxController::inlineEditTargetContains(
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
        && m_objects.objectBoundsInViewport(textBox).contains(viewportPos);
}

bool TextBoxController::inlineTextEditorHasFocus() const
{
    return m_inlineTextBoxEditor && m_inlineEditSession.active
        && (m_inlineTextBoxEditor->hasFocus()
            || m_inlineTextBoxEditor->isAncestorOf(
                QApplication::focusWidget()));
}

TextBoxObject* TextBoxController::resolveInlineTextBox() const
{
    if (!m_inlineEditSession.active || !document()
        || m_inlineEditSession.document != document()) {
        return nullptr;
    }

    Page* container = nullptr;
    if (document()->isEdgeless()) {
        container = document()->getTile(
            m_inlineEditSession.tileCoord.first,
            m_inlineEditSession.tileCoord.second);
    } else if (m_inlineEditSession.pageIndex >= 0
               && m_inlineEditSession.pageIndex
                    < document()->pageCount()) {
        container = document()->page(m_inlineEditSession.pageIndex);
    }
    if (!container)
        return nullptr;

    InsertedObject* object =
        container->objectById(m_inlineEditSession.objectId);
    if (!object || object->type() != QLatin1String("textbox"))
        return nullptr;
    return static_cast<TextBoxObject*>(object);
}

QRectF TextBoxController::inlineTextEditorRect(TextBoxObject* textBox) const
{
    if (!textBox)
        return QRectF();

    const QRectF outer = m_objects.objectBoundsInViewport(textBox);
    if (outer.isEmpty())
        return QRectF();

    const qreal padding =
        TextBoxObject::CONTENT_PADDING * camera().zoom();
    QRectF content = outer.adjusted(
        padding, padding, -padding, -padding);
    if (content.width() < 4.0)
        content.setWidth(4.0);
    if (content.height() < 4.0)
        content.setHeight(4.0);

    return ObjectGeometry::rotatedViewportBounds(content, outer.center(),
                                 textBox->rotation);
}

void TextBoxController::updateInlineTextEditorGeometry()
{
    if (!m_inlineTextBoxEditor || !m_inlineEditSession.active)
        return;

    TextBoxObject* textBox = resolveInlineTextBox();
    if (!textBox) {
        m_inlineTextBoxEditor->hide();
        m_inlineEditSession.clear();
        const bool hadSelection = m_objects.dropSelectionSilently();
        if (hadSelection)
            m_services.notify(ViewportEvent::ObjectSelectionChanged);
        m_services.requestRepaint();
        return;
    }

    m_inlineTextBoxEditor->configure(
        textBox->captureState(), camera().zoom(), m_isDarkMode);
    QRect geometry = inlineTextEditorRect(textBox)
        .adjusted(-1.0, -1.0, 1.0, 1.0).toAlignedRect();
    geometry.setWidth(qMax(8, geometry.width()));
    geometry.setHeight(qMax(8, geometry.height()));
    m_inlineTextBoxEditor->setGeometry(geometry);
    m_inlineTextBoxEditor->raise();
}

void TextBoxController::startInlineTextEdit(TextBoxObject* textBox,
                                           bool newBox)
{
    if (!textBox || !document()
        || textBox->type() != QLatin1String("textbox")) {
        return;
    }

    if (m_inlineEditSession.active) {
        if (m_inlineEditSession.objectId == textBox->id)
            return;
        commitInlineTextEdit();
    }
    if (!m_objects.selectedObjects().contains(textBox)) {
        m_objects.deselectAllObjects();
        m_objects.selectObject(textBox, false);
    }

    InlineTextEditSession session;
    session.document = document();
    session.objectId = textBox->id;
    session.newBox = newBox;
    session.startState = textBox->captureState();

    if (document()->isEdgeless()) {
        bool found = false;
        if (const ObjectLocator::Location located = m_services.objectLocator().locate(textBox->id)) {
            session.tileCoord = located.tile;
            found = true;
        }
        if (!found)
            return;
    } else {
        session.pageIndex = m_host.pageIndexForObject(textBox);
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
        m_inlineTextBoxEditor = new InlineTextBoxEditor(m_services.hostWidget());
        connectWidget(m_inlineTextBoxEditor,
                &InlineTextBoxEditor::sourceChanged,
                [this](const QString& source) { handleInlineTextSourceChanged(source); });
        connectWidget(m_inlineTextBoxEditor,
                &InlineTextBoxEditor::commitRequested,
                [this]() { commitInlineTextEdit(); });
        connectWidget(m_inlineTextBoxEditor,
                &InlineTextBoxEditor::cancelRequested,
                [this]() { cancelInlineTextEdit(); });
    }

    m_inlineTextBoxEditor->configure(
        session.lastAcceptedState, camera().zoom(), m_isDarkMode);
    m_inlineTextBoxEditor->setText(session.lastAcceptedState.text);
    updateInlineTextEditorGeometry();
    m_inlineTextBoxEditor->show();
    m_inlineTextBoxEditor->raise();
    m_inlineTextBoxEditor->editor()->setFocus(Qt::OtherFocusReason);
    updateTextBoxFormatBarGeometry();
    m_services.requestRepaint();
}

void TextBoxController::handleInlineTextSourceChanged(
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
        const bool hadSelection = m_objects.dropSelectionSilently();
        if (hadSelection)
            m_services.notify(ViewportEvent::ObjectSelectionChanged);
        m_services.requestRepaint();
        return;
    }

    const QTextCursor cursorBeforeChange =
        m_inlineTextBoxEditor->takeCursorBeforeLastChange();
    const QRectF oldBounds = m_objects.objectBoundsInViewport(textBox);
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
        m_objects.showObjectGeometryFeedback(
            QCoreApplication::translate("DocumentViewport", "Text box cannot grow beyond the page"),
            oldBounds);
        updateInlineTextEditorGeometry();
        return;
    }

    textBox->applyState(candidate);
    m_inlineEditSession.lastAcceptedState = candidate;
    updateInlineTextEditorGeometry();
    updateTextBoxFormatBarGeometry();
    const QRectF dirty = oldBounds.united(
        m_objects.objectBoundsInViewport(textBox))
        .adjusted(-8.0, -8.0, 8.0, 8.0);
    m_services.requestRepaint(dirty.toAlignedRect());
}

void TextBoxController::markInlineTextEditCommitted()
{
    if (!document() || !m_inlineEditSession.active)
        return;

    if (document()->isEdgeless()) {
        document()->markTileDirty(m_inlineEditSession.tileCoord);
    } else if (m_inlineEditSession.pageIndex >= 0) {
        document()->markPageDirty(m_inlineEditSession.pageIndex);
        m_objects.markThumbnailDirty(
            m_inlineEditSession.pageIndex);
        m_services.notify(ViewportEvent::PageModified, m_inlineEditSession.pageIndex);
    }
    m_services.notify(ViewportEvent::DocumentModified);
    m_services.notify(ViewportEvent::TextBoxLayoutCommitted);
}

void TextBoxController::removeUncommittedInlineTextBox()
{
    if (!document() || !m_inlineEditSession.active)
        return;

    TextBoxObject* textBox = resolveInlineTextBox();
    const QRectF dirty = textBox
        ? m_objects.objectBoundsInViewport(textBox)
            .adjusted(-12.0, -12.0, 12.0, 12.0)
        : QRectF();
    const QString objectId = m_inlineEditSession.objectId;
    m_objects.releaseObject(textBox);

    if (document()->isEdgeless()) {
        Page* tile = document()->getTile(
            m_inlineEditSession.tileCoord.first,
            m_inlineEditSession.tileCoord.second);
        if (tile)
            m_services.removeObject(tile, objectId);
        document()->removeTileIfEmpty(
            m_inlineEditSession.tileCoord.first,
            m_inlineEditSession.tileCoord.second);
    } else if (m_inlineEditSession.pageIndex >= 0) {
        Page* page = document()->page(
            m_inlineEditSession.pageIndex);
        if (page)
            m_services.removeObject(page, objectId);
    }
    m_services.notify(ViewportEvent::ObjectSelectionChanged);
    if (!dirty.isEmpty())
        m_services.requestRepaint(dirty.toAlignedRect());
    else
        m_services.requestRepaint();
}

void TextBoxController::endInlineTextEdit(bool commit,
                                         bool targetBeingDeleted)
{
    if (!m_inlineEditSession.active)
        return;

    TextBoxObject* textBox = resolveInlineTextBox();
    if (!textBox) {
        if (m_inlineTextBoxEditor)
            m_inlineTextBoxEditor->hide();
        m_inlineEditSession.clear();
        const bool hadSelection = m_objects.dropSelectionSilently();
        if (hadSelection)
            m_services.notify(ViewportEvent::ObjectSelectionChanged);
        m_services.requestRepaint();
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
        if (document()->isEdgeless()) {
            m_objects.relocateObjectsToCorrectTiles();
            if (const ObjectLocator::Location located =
                    m_services.objectLocator().locate(textBox->id)) {
                newTile = located.tile;
            }
        }

        if (m_inlineEditSession.newBox) {
            m_inlineEditSession.tileCoord = newTile;
            m_host.pushObjectInsertUndo(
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
    m_services.requestRepaint();
}

void TextBoxController::commitInlineTextEdit()
{
    closeTextBoxFormatPopups(true);
    finishTextBoxFormatInteraction(true);
    endInlineTextEdit(true);
    syncTextBoxFormatBar();
}

void TextBoxController::cancelInlineTextEdit()
{
    closeTextBoxFormatPopups(false);
    finishTextBoxFormatInteraction(false);
    endInlineTextEdit(false);
    syncTextBoxFormatBar();
}

// ============================================================================
// Format bar
// ============================================================================

bool TextBoxController::textBoxFormatBarHasFocus() const
{
    return m_textBoxFormatBar && m_textBoxFormatBar->controlHasFocus();
}

TextBoxObject* TextBoxController::selectedTextBoxForFormatting() const
{
    if (!document() || m_objects.selectedObjects().size() != 1)
        return nullptr;
    InsertedObject* selected = m_objects.selectedObjects().first();
    if (!selected || selected->type() != QLatin1String("textbox"))
        return nullptr;
    auto* textBox = static_cast<TextBoxObject*>(selected);
    int pageIndex = -1;
    Document::TileCoord tileCoord = {0, 0};
    return locateTextBoxObject(textBox, pageIndex, tileCoord)
        ? textBox : nullptr;
}

bool TextBoxController::locateTextBoxObject(
    TextBoxObject* textBox, int& pageIndex,
    Document::TileCoord& tileCoord) const
{
    pageIndex = -1;
    tileCoord = {0, 0};
    if (!document() || !textBox)
        return false;

    if (document()->isEdgeless()) {
        if (const ObjectLocator::Location located = m_services.objectLocator().locate(textBox)) {
            tileCoord = located.tile;
            return true;
        }
        return false;
    }

    pageIndex = m_host.pageIndexForObject(textBox);
    return pageIndex >= 0 && pageIndex < document()->pageCount();
}

TextBoxObject* TextBoxController::resolveTextBoxFormatTarget() const
{
    if (!m_textBoxFormatTransaction.active || !document()
        || m_textBoxFormatTransaction.document != document()) {
        return nullptr;
    }

    Page* container = nullptr;
    if (document()->isEdgeless()) {
        const auto coord = m_textBoxFormatTransaction.tileCoord;
        container = document()->getTile(coord.first, coord.second);
    } else if (m_textBoxFormatTransaction.pageIndex >= 0
               && m_textBoxFormatTransaction.pageIndex
                    < document()->pageCount()) {
        container = document()->page(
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
        object = m_services.objectLocator().locate(m_textBoxFormatTransaction.objectId, m_services.currentPage()).object;
    }
    if (!object || object->type() != QLatin1String("textbox"))
        return nullptr;
    return static_cast<TextBoxObject*>(object);
}

void TextBoxController::ensureTextBoxFormatBar()
{
    if (m_textBoxFormatBar)
        return;

    m_textBoxFormatBar = new TextBoxFormatBar(m_services.hostWidget());
    m_textBoxFormatBar->setDarkMode(m_isDarkMode);
    m_textBoxFormatBar->hide();

    connectWidget(m_textBoxFormatBar,
            &TextBoxFormatBar::interactionStarted,
            [this]() { beginTextBoxFormatInteraction(); });
    connectWidget(m_textBoxFormatBar,
            &TextBoxFormatBar::fontSizePreviewRequested,
            [this](qreal value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::FontSize, value);
    });
    connectWidget(m_textBoxFormatBar,
            &TextBoxFormatBar::fontFamilyPreviewRequested,
            [this](const QString& value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::FontFamily, value);
    });
    connectWidget(m_textBoxFormatBar,
            &TextBoxFormatBar::alignmentPreviewRequested,
            [this](TextAlignment value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::Alignment,
            static_cast<int>(value));
    });
    connectWidget(m_textBoxFormatBar,
            &TextBoxFormatBar::fontColorPreviewRequested,
            [this](const QColor& value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::FontColor, value);
    });
    connectWidget(m_textBoxFormatBar,
            &TextBoxFormatBar::backgroundColorPreviewRequested,
            [this](const QColor& value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::BackgroundColor, value);
    });
    connectWidget(m_textBoxFormatBar,
            &TextBoxFormatBar::backgroundOpacityPreviewRequested,
            [this](int value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::BackgroundOpacity, value);
    });
    connectWidget(m_textBoxFormatBar,
            &TextBoxFormatBar::borderPreviewRequested,
            [this](bool value) {
        applyTextBoxFormatPreview(
            TextBoxFormatChange::Border, value);
    });
    connectWidget(m_textBoxFormatBar,
            &TextBoxFormatBar::interactionFinished,
            [this](bool accept) { finishTextBoxFormatInteraction(accept); });
    connectWidget(m_textBoxFormatBar,
            &TextBoxFormatBar::cancelInlineEditRequested,
            [this]() { cancelInlineTextEdit(); });
    connectWidget(m_textBoxFormatBar,
            &TextBoxFormatBar::commitInlineEditRequested,
            [this]() { commitInlineTextEdit(); });
}

void TextBoxController::syncTextBoxFormatBar()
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

void TextBoxController::updateTextBoxFormatBarGeometry()
{
    if (!m_textBoxFormatBar || m_textBoxFormatBar->isHidden())
        return;
    TextBoxObject* textBox = selectedTextBoxForFormatting();
    if (!textBox) {
        m_textBoxFormatBar->hide();
        return;
    }

    const QRectF unrotated = m_objects.objectBoundsInViewport(textBox);
    if (unrotated.isEmpty())
        return;
    const QRectF objectRect = ObjectGeometry::rotatedViewportBounds(
        unrotated, unrotated.center(), textBox->rotation);

    m_host.placeFloatingBar(m_textBoxFormatBar, objectRect);
}

void TextBoxController::beginTextBoxFormatInteraction()
{
    if (m_textBoxFormatTransaction.active)
        return;
    TextBoxObject* textBox = selectedTextBoxForFormatting();
    if (!textBox)
        return;

    TextBoxFormatTransaction transaction;
    transaction.document = document();
    transaction.objectId = textBox->id;
    transaction.startState = textBox->captureState();
    if (!locateTextBoxObject(textBox, transaction.pageIndex,
                             transaction.tileCoord)) {
        return;
    }
    transaction.attachedToInlineEdit =
        m_inlineEditSession.active
        && m_inlineEditSession.document == document()
        && m_inlineEditSession.objectId == textBox->id;

    if (textBox->usesLegacyLayout())
        textBox->upgradeToCurrentLayout();
    transaction.lastAcceptedState = textBox->captureState();
    transaction.dirtyViewport = m_objects.objectBoundsInViewport(textBox);
    transaction.active = true;
    m_textBoxFormatTransaction = transaction;
    if (m_textBoxFormatBar)
        m_textBoxFormatBar->setValues(transaction.lastAcceptedState);
}

void TextBoxController::preserveTextBoxTopAnchor(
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

void TextBoxController::applyTextBoxFormatPreview(
    TextBoxFormatChange change, const QVariant& value)
{
    if (!m_textBoxFormatTransaction.active)
        beginTextBoxFormatInteraction();
    TextBoxObject* textBox = resolveTextBoxFormatTarget();
    if (!textBox)
        return;

    const TextBoxState previous =
        m_textBoxFormatTransaction.lastAcceptedState;
    const QRectF oldBounds = m_objects.objectBoundsInViewport(textBox);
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
        m_objects.showObjectGeometryFeedback(
            QCoreApplication::translate("DocumentViewport", "Text box cannot grow beyond the page"), oldBounds);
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
            .united(m_objects.objectBoundsInViewport(textBox));
    updateInlineTextEditorGeometry();
    updateTextBoxFormatBarGeometry();
    m_services.requestRepaint(m_textBoxFormatTransaction.dirtyViewport
               .adjusted(-10.0, -10.0, 10.0, 10.0)
               .toAlignedRect());
}

void TextBoxController::markTextBoxFormatCommitted(
    int pageIndex, Document::TileCoord tileCoord)
{
    if (!document())
        return;
    if (document()->isEdgeless()) {
        document()->markTileDirty(tileCoord);
    } else if (pageIndex >= 0) {
        document()->markPageDirty(pageIndex);
        m_objects.markThumbnailDirty(pageIndex);
        m_services.notify(ViewportEvent::PageModified, pageIndex);
    }
    m_services.notify(ViewportEvent::DocumentModified);
    m_services.notify(ViewportEvent::TextBoxLayoutCommitted);
}

void TextBoxController::finishTextBoxFormatInteraction(bool accept)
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
        if (document()->isEdgeless()) {
            m_objects.relocateObjectsToCorrectTiles();
            int ignoredPage = -1;
            locateTextBoxObject(textBox, ignoredPage, newTile);
        }
        pushObjectTextEditUndo(
            textBox, transaction.startState, textBox->captureState(),
            transaction.pageIndex, oldTile, newTile);
        if (document()->isEdgeless() && oldTile != newTile)
            document()->markTileDirty(oldTile);
        markTextBoxFormatCommitted(
            transaction.pageIndex, newTile);
    }

    if (m_textBoxFormatBar)
        m_textBoxFormatBar->setValues(textBox->captureState());
    updateInlineTextEditorGeometry();
    updateTextBoxFormatBarGeometry();
    const QRectF dirty = transaction.dirtyViewport
        .united(m_objects.objectBoundsInViewport(textBox))
        .adjusted(-10.0, -10.0, 10.0, 10.0);
    m_services.requestRepaint(dirty.toAlignedRect());
}

void TextBoxController::closeTextBoxFormatPopups(bool acceptPreview)
{
    if (m_textBoxFormatBar)
        m_textBoxFormatBar->closePopups(acceptPreview);
}

bool TextBoxController::textBoxStatesEqual(const TextBoxState& lhs,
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

// ============================================================================
// Creation, geometry and undo
// ============================================================================

bool TextBoxController::textBoxGeometryProposalAllowed(
    const TextBoxState& oldState, const TextBoxState& proposedState,
    int pageIndex) const
{
    if (!document() || document()->isEdgeless() || pageIndex < 0)
        return true;

    const QSizeF pageSize = document()->pageSizeAt(pageIndex);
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

void TextBoxController::createTextBoxAtRect(int pageIndex, const QRectF& rect, const QPointF& viewportPos)
{
    if (!document()) return;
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
    textObj->fontColor = m_host.newTextBoxColor();
    textObj->reflowToWidth(textObj->size.width());

    TextBoxObject* rawPtr = textObj.get();

    if (document()->isEdgeless()) {
        auto coord = document()->tileCoordForPoint(rect.topLeft());

        Page* targetTile = document()->getOrCreateTile(coord.first, coord.second);
        if (!targetTile) {
            qWarning() << "createTextBoxAtRect: Failed to get/create tile";
            return;
        }

        QPointF tileOrigin(coord.first * Document::EDGELESS_TILE_SIZE,
                           coord.second * Document::EDGELESS_TILE_SIZE);
        textObj->position = rect.topLeft() - tileOrigin;
        textObj->backgroundColor = m_host.textBackdropForPage(targetTile);

        int activeLayer = m_services.edgelessActiveLayer();
        int defaultAffinity = activeLayer - 1;
        textObj->setLayerAffinity(defaultAffinity);
        textObj->zOrder = m_objects.getNextZOrderForAffinity(targetTile, defaultAffinity);

        targetTile->addObject(std::move(textObj));
    } else {
        Page* page = document()->page(pageIndex);
        if (!page) {
            qWarning() << "createTextBoxAtRect: No page at index" << pageIndex;
            return;
        }
        textObj->backgroundColor = m_host.textBackdropForPage(page);

        int activeLayer = page->activeLayerIndex;
        int defaultAffinity = activeLayer - 1;
        textObj->setLayerAffinity(defaultAffinity);
        textObj->zOrder = m_objects.getNextZOrderForAffinity(page, defaultAffinity);

        const qreal pageWidth = qMax<qreal>(1.0, page->size.width());
        if (textObj->size.width() > pageWidth)
            textObj->reflowToWidth(pageWidth);
        textObj->position = m_objects.clampObjectPositionToPage(
            pageIndex, textObj->position, textObj->size);

        page->addObject(std::move(textObj));
    }

    m_objects.deselectAllObjects();
    m_objects.selectObject(rawPtr, false);

    m_services.requestRepaint();
    startInlineTextEdit(rawPtr, true);
}

void TextBoxController::pushObjectTextEditUndo(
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
    m_services.undoSink().push(action);
}
