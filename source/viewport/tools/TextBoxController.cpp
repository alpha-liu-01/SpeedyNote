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
#include "../../app/Settings.h"
#include "../../core/Document.h"
#include "../../core/Page.h"
#include "../../objects/TextBoxObject.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QTransform>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>
#include <QtMath>

#include <cmath>

#include <utility>

namespace {

/// After a pause of this length, what was typed is in the page, and will be saved with it.
constexpr int kKeepMs = 2000;

} // namespace

TextBoxController::TextBoxController(ViewportServices& services, ObjectHost& host,
                                     ObjectSelectController& objects)
    : m_services(services)
    , m_host(host)
    , m_objects(objects)
{
    m_keepSoon.setSingleShot(true);
    m_keepSoon.setInterval(kKeepMs);
    QObject::connect(&m_keepSoon, &QTimer::timeout, &m_keepSoon, [this] { keepInlineTextEdit(); });
}

TextBoxController::~TextBoxController()
{
    // The editor and the format bar are the host's and outlive this controller;
    // nothing the user does with them may reach it any more.
    if (m_inlineTextBoxEditor) {
        m_inlineTextBoxEditor->onTextChanged = [](const QString&) {};
        m_inlineTextBoxEditor->onCommit = [] {};
        m_inlineTextBoxEditor->onCancel = [] {};
    }
    if (m_words) {
        m_words->onChanged = [] {};
        m_words->onDone = [] {};
    }
    if (m_textBoxFormatBar) {
        m_textBoxFormatBar->onStarted = [] {};
        m_textBoxFormatBar->onPreview = [](TextBoxFormatChange, const QVariant&) {};
        m_textBoxFormatBar->onFinished = [](bool) {};
        m_textBoxFormatBar->onCancelEdit = [] {};
        m_textBoxFormatBar->onCommitEdit = [] {};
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
    m_inlineTextBoxEditor->showTextMenu(globalPos);
    return true;
}

void TextBoxController::suppressNextEditorContextMenu()
{
    if (m_inlineEditSession.active && m_inlineTextBoxEditor) {
        m_inlineTextBoxEditor->suppressNextMenu();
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
    if (!m_inlineEditSession.active)
        return false;
    if (m_inlineTextBoxEditor && m_inlineTextBoxEditor->isShown()
        && m_inlineTextBoxEditor->place().contains(
               viewportPos.toPoint())) {
        return true;
    }
    TextBoxObject* textBox = resolveInlineTextBox();
    return textBox
        && m_objects.objectBoundsInViewport(textBox).contains(viewportPos);
}

bool TextBoxController::inlineTextEditorHasFocus() const
{
    if (m_inlineEditSession.active && m_inlineEditSession.words)
        return m_words->hasFocus();
    return m_inlineTextBoxEditor && m_inlineEditSession.active
        && m_inlineTextBoxEditor->hasFocus();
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
    if (m_inlineEditSession.active && m_inlineEditSession.words) {
        if (TextBoxObject* textBox = resolveInlineTextBox()) {
            m_words->place(wordsPlace(textBox));
        } else {
            endInlineTextEdit(false);
        }
        return;
    }
    if (!m_inlineTextBoxEditor || !m_inlineEditSession.active)
        return;

    TextBoxObject* textBox = resolveInlineTextBox();
    if (!textBox) {
        m_inlineTextBoxEditor->setShown(false);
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
    m_inlineTextBoxEditor->place(geometry);
}

void TextBoxController::startInlineTextEdit(TextBoxObject* textBox,
                                           bool newBox)
{
    if (!textBox || !document()
        || textBox->type() != QLatin1String("textbox")) {
        return;
    }

    if (wordsAreLent())
        commitInlineTextEdit();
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

    if (words()) {
        openWords(textBox);
        return;
    }

    if (!m_inlineTextBoxEditor) {
        m_inlineTextBoxEditor = m_services.canvasHost().textEditor();
        m_inlineTextBoxEditor->onTextChanged = [this](const QString& source) {
            handleInlineTextSourceChanged(source);
        };
        m_inlineTextBoxEditor->onCommit = [this] { commitInlineTextEdit(); };
        m_inlineTextBoxEditor->onCancel = [this] { cancelInlineTextEdit(); };
    }

    m_inlineTextBoxEditor->configure(
        session.lastAcceptedState, camera().zoom(), m_isDarkMode);
    m_inlineTextBoxEditor->setText(session.lastAcceptedState.text);
    updateInlineTextEditorGeometry();
    m_inlineTextBoxEditor->setShown(true);
    m_inlineTextBoxEditor->takeFocus();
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
        m_inlineTextBoxEditor->setShown(false);
        m_inlineEditSession.clear();
        const bool hadSelection = m_objects.dropSelectionSilently();
        if (hadSelection)
            m_services.notify(ViewportEvent::ObjectSelectionChanged);
        m_services.requestRepaint();
        return;
    }

    const CanvasTextEditor::Cursor cursorBeforeChange =
        m_inlineTextBoxEditor->takeCursorBeforeLastChange();
    const QRectF oldBounds = m_objects.objectBoundsInViewport(textBox);
    const TextBoxState previous =
        m_inlineEditSession.lastAcceptedState;

    textBox->applyState(previous);
    textBox->setText(source);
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
        const CanvasTextEditor::Cursor restored{
            int(qBound(0, cursorBeforeChange.anchor, documentLength)),
            int(qBound(0, cursorBeforeChange.position, documentLength))};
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

    const bool words = m_inlineEditSession.words;
    if (words && commit)
        m_words->settle();
    m_keepSoon.stop();
    TextBoxObject* textBox = resolveInlineTextBox();
    if (!textBox) {
        if (words)
            m_words->close();
        if (m_inlineTextBoxEditor)
            m_inlineTextBoxEditor->setShown(false);
        m_inlineEditSession.clear();
        const bool hadSelection = m_objects.dropSelectionSilently();
        if (hadSelection)
            m_services.notify(ViewportEvent::ObjectSelectionChanged);
        m_services.requestRepaint();
        return;
    }

    if (words && commit) {
        if (m_inlineEditSession.touched) {
            takeWords(textBox);
        } else if (!m_inlineEditSession.newBox) {
            textBox->applyState(m_inlineEditSession.startState);  // looking changes nothing
        }
    }
    const bool removeEmptyNew =
        m_inlineEditSession.newBox
        && textBox->text.trimmed().isEmpty();
    const bool removeEmptied = words && commit && !targetBeingDeleted && !m_inlineEditSession.newBox
        && m_inlineEditSession.touched && textBox->text.trimmed().isEmpty()
        && !m_inlineEditSession.startState.text.trimmed().isEmpty();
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
    } else if (removeEmptied) {
        textBox->applyState(m_inlineEditSession.startState);  // undo brings it back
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
        m_inlineTextBoxEditor->setShown(false);
    m_inlineEditSession.clear();
    if (words) {
        m_words->close();
        if (removeEmptied)
            m_objects.deleteSelectedObjects();
        else if (!targetBeingDeleted)
            m_objects.deselectAllObjects();
    }
    m_services.requestRepaint();
}

// ============================================================================
// With a word editor (beta1 4.3)
// ============================================================================
// The editor has the text and draws it. The box follows its height at every key, but gets
// the text itself only now and then: with many pages of it, that would take longer than the
// key.

QPointF TextBoxController::containerOrigin() const
{
    if (document()->isEdgeless()) {
        const auto [x, y] = m_inlineEditSession.tileCoord;
        return QPointF(x, y) * Document::EDGELESS_TILE_SIZE;
    }
    return camera().pagePosition(m_inlineEditSession.pageIndex);
}

CanvasWordEditor::Place TextBoxController::wordsPlace(const TextBoxObject* textBox) const
{
    const QPointF middle(textBox->size.width() / 2.0, textBox->size.height() / 2.0);
    CanvasWordEditor::Place place;
    place.corner = containerOrigin() + textBox->position + middle
        + QTransform().rotate(textBox->rotation).map(-middle);
    place.size = textBox->size;
    place.padding = TextBoxObject::CONTENT_PADDING;
    place.turn = textBox->rotation;
    return place;
}

CanvasWordEditor* TextBoxController::words()
{
    if (!m_words) {
        m_words = m_services.canvasHost().wordEditor();
        if (m_words) {
            m_words->onChanged = [this] { m_borrower.changed ? m_borrower.changed() : handleWordsChanged(); };
            m_words->onDone = [this] { commitInlineTextEdit(); };
        }
    }
    return m_words;
}

CanvasWordEditor* TextBoxController::lendWords(Borrower borrower)
{
    commitInlineTextEdit();
    if (!words())
        return nullptr;
    m_borrower = std::move(borrower);
    return m_words;
}

void TextBoxController::openWords(TextBoxObject* textBox)
{
    m_inlineEditSession.words = true;
    StyledText content = textBox->asStyled();
    m_inlineEditSession.plain = content.isNull();
    if (content.isNull())
        content = StyledText::fromPlain(textBox->text);
    m_words->open(content, textBox->textBase(), wordsPlace(textBox), m_inlineEditSession.plain);
    handleWordsChanged();  // the signs of Markdown need more room than what they mean
    m_inlineEditSession.touched = false;
    m_keepSoon.stop();
    m_words->takeFocus();
    m_services.requestRepaint();
}

void TextBoxController::handleWordsChanged()
{
    if (!m_inlineEditSession.active || !m_inlineEditSession.words)
        return;
    TextBoxObject* textBox = resolveInlineTextBox();
    if (!textBox) {
        endInlineTextEdit(false);
        return;
    }

    const QRectF oldBounds = m_objects.objectBoundsInViewport(textBox);
    const TextBoxState previous = m_inlineEditSession.lastAcceptedState;
    TextBoxState candidate = previous;
    candidate.size.setHeight(m_words->height());
    preserveTextBoxTopAnchor(previous, candidate);
    const int page = m_inlineEditSession.pageIndex;
    if (!textBoxGeometryProposalAllowed(previous, candidate, page) && candidate.rotation == 0.0) {
        // The page ends here: the text goes up, as long as there is room
        const qreal over = candidate.position.y() + candidate.size.height() - document()->pageSizeAt(page).height();
        // On lines from one to another
        const qreal step = candidate.lineStep;
        const qreal room = step > 0.0 ? step * std::floor(candidate.position.y() / step + 0.001) : candidate.position.y();
        if (over > 0.0)
            candidate.position.ry() -= qMin(step > 0.0 ? step * std::ceil(over / step - 0.001) : over, room);
    }
    if (!textBoxGeometryProposalAllowed(previous, candidate, page)) {
        m_words->takeBack();
        m_words->place(wordsPlace(textBox));
        m_objects.showObjectGeometryFeedback(
            QCoreApplication::translate("DocumentViewport", "Text box cannot grow beyond the page"),
            oldBounds);
        return;
    }
    if (candidate.size != textBox->size || candidate.position != textBox->position) {
        textBox->position = candidate.position;
        textBox->size = candidate.size;
        const QRectF dirty = oldBounds.united(m_objects.objectBoundsInViewport(textBox))
            .adjusted(-8.0, -8.0, 8.0, 8.0);
        m_services.requestRepaint(dirty.toAlignedRect());
    }
    m_inlineEditSession.lastAcceptedState = candidate;
    m_inlineEditSession.touched = true;
    m_words->place(wordsPlace(textBox));
    m_keepSoon.start();
}

/// The box gets what the editor has.
void TextBoxController::takeWords(TextBoxObject* textBox)
{
    if (m_inlineEditSession.plain) {
        textBox->setText(m_words->content().toPlain());
    } else {
        textBox->setStyled(m_words->content());
    }
    const TextBoxState before = textBox->captureState();
    textBox->reflowToWidth(textBox->size.width());
    TextBoxState after = textBox->captureState();
    preserveTextBoxTopAnchor(before, after);
    textBox->position = after.position;
}

void TextBoxController::keepInlineTextEdit()
{
    m_keepSoon.stop();
    if (m_borrower.keep)
        m_borrower.keep();
    TextBoxObject* textBox = resolveInlineTextBox();
    if (!textBox || !m_inlineEditSession.words || !m_inlineEditSession.touched)
        return;
    const QString before = textBox->text;
    const StyledText looked = textBox->styled;
    textBox->setStyled(m_inlineEditSession.plain ? StyledText() : m_words->content());
    if (m_inlineEditSession.plain)
        textBox->setText(m_words->content().toPlain());
    if (textBox->text == before && textBox->styled == looked)
        return;
    if (document()->isEdgeless()) {
        document()->markTileDirty(m_inlineEditSession.tileCoord);
    } else {
        document()->markPageDirty(m_inlineEditSession.pageIndex);
        m_objects.markThumbnailDirty(m_inlineEditSession.pageIndex);
        m_services.notify(ViewportEvent::PageModified, m_inlineEditSession.pageIndex);
    }
    m_services.notify(ViewportEvent::DocumentModified);
}

bool TextBoxController::useTextAt(TextBoxObject* textBox, const QPointF& docPoint, bool links)
{
    int pageIndex = -1;
    Document::TileCoord tile = {0, 0};
    if (!textBox || !locateTextBoxObject(textBox, pageIndex, tile))
        return false;
    const QPointF origin = document()->isEdgeless() ? QPointF(tile.first, tile.second) * Document::EDGELESS_TILE_SIZE
                                                    : camera().pagePosition(pageIndex);
    const QPointF local = docPoint - origin - textBox->position;
    if (const int paragraph = document()->isReadOnly() ? -1 : textBox->boxToTickAt(local); paragraph >= 0) {
        const TextBoxState before = textBox->captureState();
        QList<TextParagraph> all = textBox->asStyled().paragraphs();
        all[paragraph].done = !all[paragraph].done;
        textBox->setStyled(StyledText(all));
        pushObjectTextEditUndo(textBox, before, textBox->captureState(), pageIndex, tile, tile);
        markTextBoxFormatCommitted(pageIndex, tile);
        m_services.requestRepaint();
        return true;
    }
    const QString link = links ? textBox->anchorAtLocalPoint(local, camera().zoom()) : QString();
    if (link.isEmpty())
        return false;
    openLink(link);
    return true;
}

/// A notebook may come from somebody else: only what a browser, a mail program or a phone opens.
void TextBoxController::openLink(const QString& link)
{
    const QUrl url(link);
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("speedynote")) {
        const QUrlQuery query(url);
        const QPointF at(query.queryItemValue(QStringLiteral("x")).toDouble(),
                         query.queryItemValue(QStringLiteral("y")).toDouble());
        const QString path = url.path();
        if (path.startsWith(QLatin1String("page/")) && !document()->isEdgeless())
            m_services.navigateToPosition(path.mid(5), at);
        else if (path == QLatin1String("canvas") && document()->isEdgeless()) {
            const Document::TileCoord tile = document()->tileCoordForPoint(at);
            m_services.navigateToEdgelessPosition(tile.first, tile.second, at);
        }
        return;
    }
    for (const char* known : {"http", "https", "mailto", "tel"}) {
        if (scheme == QLatin1String(known)) {
            QDesktopServices::openUrl(url);
            return;
        }
    }
}

void TextBoxController::changeSelectedTextBox(TextBoxFormatChange change, const QVariant& value)
{
    beginTextBoxFormatInteraction();
    applyTextBoxFormatPreview(change, value);
    finishTextBoxFormatInteraction(true);
}

void TextBoxController::commitInlineTextEdit()
{
    if (wordsAreLent()) {
        m_words->settle();
        const Borrower borrower = std::exchange(m_borrower, {});
        borrower.end();
        m_words->close();
        return;
    }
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
    return m_textBoxFormatBar && m_textBoxFormatBar->hasFocus();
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

    m_textBoxFormatBar = m_services.canvasHost().formatBar();
    if (!m_textBoxFormatBar)
        return;
    m_textBoxFormatBar->setDarkMode(m_isDarkMode);
    m_textBoxFormatBar->onStarted = [this] { beginTextBoxFormatInteraction(); };
    m_textBoxFormatBar->onPreview = [this](TextBoxFormatChange change, const QVariant& value) {
        applyTextBoxFormatPreview(change, value);
    };
    m_textBoxFormatBar->onFinished = [this](bool accept) { finishTextBoxFormatInteraction(accept); };
    m_textBoxFormatBar->onCancelEdit = [this] { cancelInlineTextEdit(); };
    m_textBoxFormatBar->onCommitEdit = [this] { commitInlineTextEdit(); };
}

void TextBoxController::syncTextBoxFormatBar()
{
    TextBoxObject* textBox = selectedTextBoxForFormatting();
    if (!textBox) {
        closeTextBoxFormatPopups(true);
        finishTextBoxFormatInteraction(true);
        if (m_textBoxFormatBar)
            m_textBoxFormatBar->setShown(false);
        return;
    }

    ensureTextBoxFormatBar();
    if (!m_textBoxFormatBar)
        return;
    if (!m_textBoxFormatTransaction.active)
        m_textBoxFormatBar->setValues(textBox->captureState());
    m_textBoxFormatBar->setShown(true);
    updateTextBoxFormatBarGeometry();
}

void TextBoxController::updateTextBoxFormatBarGeometry()
{
    if (!m_textBoxFormatBar || !m_textBoxFormatBar->isShown())
        return;
    TextBoxObject* textBox = selectedTextBoxForFormatting();
    if (!textBox) {
        m_textBoxFormatBar->setShown(false);
        return;
    }

    const QRectF unrotated = m_objects.objectBoundsInViewport(textBox);
    if (unrotated.isEmpty())
        return;
    const QRectF objectRect = ObjectGeometry::rotatedViewportBounds(
        unrotated, unrotated.center(), textBox->rotation);

    m_host.placeFloatingBar(*m_textBoxFormatBar, objectRect);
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
        // What parts of the text said themselves counts no more: it is about all of it
        case TextBoxFormatChange::FontSize:
            textBox->fontSize = qMax<qreal>(1.0, value.toReal());
            textBox->setStyled(textBox->styled.changed([](TextPiece& p) { p.size = 0.0; }));
            break;
        case TextBoxFormatChange::FontFamily:
            textBox->fontFamily = value.toString();
            textBox->setStyled(textBox->styled.changed([](TextPiece& p) { p.font.clear(); }));
            break;
        case TextBoxFormatChange::Alignment:
            textBox->alignment =
                static_cast<TextAlignment>(value.toInt());
            break;
        case TextBoxFormatChange::FontColor:
            textBox->fontColor = value.value<QColor>();
            textBox->setStyled(textBox->styled.changed([](TextPiece& p) { p.color = QColor(); }));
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
        && lhs.styled == rhs.styled
        && lhs.fontFamily == rhs.fontFamily
        && qAbs(lhs.fontSize - rhs.fontSize) < 0.001
        && lhs.fontColor == rhs.fontColor
        && lhs.backgroundColor == rhs.backgroundColor
        && lhs.alignment == rhs.alignment
        && lhs.showBorder == rhs.showBorder
        && lhs.textLayoutVersion == rhs.textLayoutVersion
        && lhs.lineStep == rhs.lineStep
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
    // In the new UI, text is written on the page, not into a box
    const bool bare = m_services.canvasHost().wordEditor() != nullptr;
    const auto dress = [&](const Page* page) {
        textObj->backgroundColor = m_host.textBackdropForPage(page);
        if (bare) {
            const QColor chosen(Settings::get(Option::textColor));
            textObj->fontColor = chosen.isValid() ? chosen
                : textObj->backgroundColor.lightness() < 128 ? QColor(0xe8, 0xea, 0xed) : QColor(0x23, 0x26, 0x29);
            textObj->backgroundColor = QColor(255, 255, 255, 0);
        }
    };
    if (bare) {
        textObj->showBorder = false;
        textObj->fontFamily = Settings::get(Option::textFont);
        const ObjectSelectController::Paper paper = m_objects.paperFor(pageIndex);
        textObj->fontSize = ObjectSelectController::newTextSize(paper);
        textObj->lineStep = paper.line;
    }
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
        dress(targetTile);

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
        dress(page);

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
