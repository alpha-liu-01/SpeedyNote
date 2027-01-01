// ============================================================================
// WordEditor - Implementation
// ============================================================================

#include "WordEditor.h"

#include "CanvasItem.h"
#include "QuickFrames.h"
#include "../core/DocumentViewport.h"
#include "../core/ShortcutManager.h"
#include "../platform/PlatformServices.h"
#include "../text/Formula.h"
#include "../text/QuietDocument.h"
#include "../viewport/InputSystem.h"
#include "../viewport/tools/ObjectSelectController.h"

#include <QAbstractTextDocumentLayout>
#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QInputMethod>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QMimeData>
#include <QPainter>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSGImageNode>
#include <QSGRectangleNode>
#include <QStyleHints>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextList>

#include <QtGui/private/qkeymapper_p.h>
#include <QtQuick/private/qquickaccessibleattached_p.h>
#include <QtQuick/private/qquicktextedit_p.h>

#include <algorithm>
#include <cmath>

namespace {

/// Two taps on one word
constexpr qint64 kTwiceMs = 350;
constexpr qreal kTwicePx = 24.0;
/// A picture of text that isn't upright is drawn this much larger, as that of a finished box.
constexpr qreal kFiner = 2.0;
constexpr int kMostPixels = 4096;
/// The zoom has to rest for so long before the text is drawn anew.
constexpr int kRestMs = 90;
/// So far back one can go while the text is open.
constexpr int kMostSteps = 200;

Qt::KeyboardModifiers realModifiers(const QKeyEvent* event) { return event->modifiers() & ~Qt::KeypadModifier; }

} // namespace

// ============================================================================
// What takes the input
// ============================================================================

class WordEditor::Input final : public QQuickTextEdit {
public:
    Input(WordEditor* editor, QQuickItem* parent)
        : QQuickTextEdit(parent)
        , m_editor(editor)
    {
        setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton | Qt::MiddleButton);
        setProperty("typesOnPage", true);  // QuickInput: fingers move the page here, too
        setProperty("canvas", QVariant::fromValue<QObject*>(editor->m_canvas));  // also if it lies elsewhere
        setObjectName(QStringLiteral("words"));
#if QT_CONFIG(accessibility)
        // Also for Windows: its keyboard goes away when what has the focus is nothing to write in
        if (auto* said = qobject_cast<QQuickAccessibleAttached*>(qmlAttachedPropertiesObject<QQuickAccessibleAttached>(this))) {
            said->setRole(QAccessible::EditableText);
            said->set_multiLine(true);
            said->setName(WordEditor::tr("Text"));
        }
#endif
        setTextFormat(QQuickTextEdit::RichText);
        setWrapMode(QQuickTextEdit::WrapAtWordBoundaryOrAnywhere);
        setSelectByMouse(true);
        setPersistentSelection(true);  // while a sheet for its look is open
        setFocusOnPress(true);
        setInputMethodHints(Qt::ImhMultiLine);
        setRenderType(QQuickTextEdit::QtRendering);  // for its line breaks: the same as in a finished box
        doc()->setUndoRedoEnabled(false);  // the editor has steps of its own
    }

    QTextDocument* doc() const { return const_cast<Input*>(this)->textDocument()->textDocument(); }

    /// The page has moved below it. Qt Quick notes the new place a frame later and never tells
    /// the input method: handles and menus of the system would stay behind.
    void tellWhereItIs()
    {
        if (!hasActiveFocus() || !window()) {
            return;
        }
        QInputMethod* method = QGuiApplication::inputMethod();
        method->setInputItemTransform(itemTransform(window()->contentItem(), nullptr));
        method->setInputItemRectangle(QRectF(0, 0, width(), height()));
        method->update(Qt::ImCursorRectangle | Qt::ImAnchorRectangle | Qt::ImInputItemClipRectangle
                       | Qt::ImCurrentSelection | Qt::ImCursorPosition | Qt::ImAnchorPosition);
    }

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override
    {
        delete old;
        return nullptr;
    }

    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::ShortcutOverride) {
            auto* key = static_cast<QKeyEvent*>(event);
            if (!m_editor->actionOf(key).isEmpty() || key->matches(QKeySequence::Paste)
                || key->matches(QKeySequence::Undo) || key->matches(QKeySequence::Redo)
                || (key->key() == Qt::Key_Escape && realModifiers(key) == Qt::NoModifier)) {
                event->accept();
                return true;
            }
        }
        return QQuickTextEdit::event(event);
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (m_editor->key(event)) {
            event->accept();
            return;
        }
        const bool erases = event->key() == Qt::Key_Backspace || event->key() == Qt::Key_Delete;
        m_editor->edit([&] { QQuickTextEdit::keyPressEvent(event); },
                       erases ? How::Erase : event->text().isEmpty() ? How::Look : How::Write);
    }

    void inputMethodEvent(QInputMethodEvent* event) override
    {
        // Some keyboards on the screen have no keys behind these two
        if (event->commitString() == QLatin1String("\n") && event->replacementLength() == 0) {
            event->accept();
            m_editor->newLine();
            return;
        }
        if (event->commitString().isEmpty() && event->preeditString().isEmpty() && event->replacementStart() == -1
            && event->replacementLength() == 1 && preeditText().isEmpty() && m_editor->backspace()) {
            event->accept();
            return;
        }
        if (event->commitString() == QLatin1String("$") && event->replacementLength() == 0 && m_editor->endsFormula()) {
            event->accept();
            return;
        }
        // What is being composed looks as it will. Qt only knows the line below it.
        QList<QInputMethodEvent::Attribute> looks = event->attributes();
        if (!event->preeditString().isEmpty() && !m_editor->isPlain() && !m_editor->inFormula()) {
            const QTextCharFormat look = StyledText::charFormat(m_editor->look(), StyledText::heading(doc()->findBlock(cursorPosition())),
                                                                m_editor->base());
            looks.prepend({QInputMethodEvent::TextFormat, 0, int(event->preeditString().size()), look});
        }
        QInputMethodEvent composed(event->preeditString(), looks);
        composed.setCommitString(event->commitString(), event->replacementStart(), event->replacementLength());
        m_editor->edit([&] { QQuickTextEdit::inputMethodEvent(&composed); event->setAccepted(composed.isAccepted()); },
                       !event->commitString().isEmpty() ? How::Write : event->replacementLength() > 0 ? How::Erase : How::Look);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::RightButton) {
            const int at = positionAt(event->position().x(), event->position().y());
            if (at < selectionStart() || at >= selectionEnd()) {
                setCursorPosition(at);
            }
            forceActiveFocus(Qt::MouseFocusReason);
            m_editor->showMenu(event->globalPosition().toPoint());
            return;
        }
        if (event->button() == Qt::MiddleButton) {
            if (QGuiApplication::clipboard()->supportsSelection()) {
                setCursorPosition(positionAt(event->position().x(), event->position().y()));
                m_editor->insert(fromMime(QGuiApplication::clipboard()->mimeData(QClipboard::Selection), true));
            }
            return;
        }
        m_editor->press(event->position());
        QQuickTextEdit::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            m_editor->edit([&] { QQuickTextEdit::mouseReleaseEvent(event); });  // may tick a box
            m_editor->release();
        }
    }

private:
    WordEditor* m_editor;
};

// ============================================================================
// What is seen
// ============================================================================

class WordEditor::Picture final : public QQuickItem {
public:
    explicit Picture(WordEditor* editor, QQuickItem* parent)
        : QQuickItem(parent)
        , m_editor(editor)
    {
        setFlag(ItemHasContents);
        m_rest.setSingleShot(true);
        m_rest.setInterval(kRestMs);
        QObject::connect(&m_rest, &QTimer::timeout, this, [this] { redraw(); });
        m_blink.setSingleShot(false);
        QObject::connect(&m_blink, &QTimer::timeout, this, [this] {
            m_cursorOn = !m_cursorOn;
            update();
        });
    }

    /// The text is another, or is seen otherwise.
    void redraw()
    {
        m_stale = true;
        update();
    }

    /// After the cursor was moved, it is seen for a while.
    void showCursor()
    {
        const int time = QGuiApplication::styleHints()->cursorFlashTime();
        m_cursorOn = true;
        if (time > 0 && m_editor->hasFocus()) {
            m_blink.start(time / 2);
        } else {
            m_blink.stop();
        }
        update();
    }

    void stop()
    {
        m_blink.stop();
        m_rest.stop();
    }

    /// The page was moved or zoomed.
    void moved(bool zoomed)
    {
        if (zoomed) {
            m_rest.start();
        } else if (!m_rest.isActive() && !(seen().isEmpty() || m_drawn.contains(seen()))) {
            redraw();  // more of it is in view
        }
    }

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override
    {
        QSGNode* root = old;
        if (!m_editor->isOpen()) {
            delete old;
            m_image = nullptr;
            m_cursor = nullptr;
            return nullptr;
        }
        if (!root) {
            root = new QSGNode;
            m_image = nullptr;
            m_cursor = window()->createRectangleNode();
            m_cursor->setColor(Qt::transparent);
            m_cursor->setRect(QRectF());
            root->appendChildNode(m_cursor);
            m_stale = true;
        }
        if (m_stale) {
            m_stale = false;
            draw(root);
        }
        const bool shown = m_cursorOn && m_editor->hasFocus() && !m_editor->hasSelection();
        const QRectF at = m_editor->m_input->cursorRectangle();
        const qreal wide = qMax(1.0, qRound(1.6 * dpr()) / dpr()) / qMax(0.01, m_editor->scaleNow());
        m_cursor->setRect(QRectF(at.x() - wide / 2, at.y(), wide, at.height()));
        m_cursor->setColor(shown ? m_editor->cursorColor() : QColor(Qt::transparent));
        return root;
    }

private:
    qreal dpr() const { return window() ? window()->effectiveDevicePixelRatio() : 1.0; }

    /// The part of the text that is in the window, with some around it.
    QRectF seen() const
    {
        const qreal out = m_editor->m_base.lines / 2;  // of large letters, above the first line
        const QRectF all = QRectF(0, 0, width(), qMax(height(), m_editor->textHeight()) + 4).adjusted(0, -out, 0, out);
        const QRectF view = mapRectFromScene(QRectF(0, 0, window()->width(), window()->height()));
        const qreal more = 80.0 / qMax(0.01, m_editor->scaleNow());
        return all.adjusted(-more, 0, more, 0) & view.adjusted(-more, -more, more, more);
    }

    void draw(QSGNode* root)
    {
        const bool turned = std::fmod(m_editor->m_place.turn, 90.0) != 0.0;
        const qreal scale = m_editor->scaleNow() * dpr() * (turned ? kFiner : 1.0);
        const QRectF part = seen();
        // As the picture of a finished box: that begins one unit outside of it, on a whole pixel
        const QPointF text = QPointF(1.0 + m_editor->m_place.padding, 1.0 + m_editor->textTop()) * scale;
        const QRect px = QRectF(part.topLeft() * scale + text, part.size() * scale).toAlignedRect();
        if (px.isEmpty()) {
            delete m_image;
            m_image = nullptr;
            m_drawn = QRectF();
            return;
        }
        const qreal less = qMin(1.0, qreal(kMostPixels) / qMax(px.width(), px.height()));
        QImage image((QSizeF(px.size()) * less).toSize().expandedTo(QSize(1, 1)), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        {
            QPainter p(&image);
            p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
            p.scale(less, less);
            p.translate(-px.topLeft());
            p.translate(text);
            p.scale(scale, scale);
            QAbstractTextDocumentLayout::PaintContext context;
            context.palette.setColor(QPalette::Text, m_editor->m_base.color);
            context.clip = part;
            const Input& input = *m_editor->m_input;
            if (input.selectionStart() != input.selectionEnd()) {
                QAbstractTextDocumentLayout::Selection s;
                s.cursor = QTextCursor(input.doc());
                s.cursor.setPosition(input.selectionStart());
                s.cursor.setPosition(input.selectionEnd(), QTextCursor::KeepAnchor);
                s.format.setBackground(m_editor->selectionColor());
                context.selections.append(s);
            }
            input.doc()->documentLayout()->draw(&p, context);
        }
        if (!m_image) {
            m_image = window()->createImageNode();
            m_image->setOwnsTexture(true);
            root->prependChildNode(m_image);
        }
        m_image->setFiltering(turned || less < 1.0 ? QSGTexture::Linear : QSGTexture::Nearest);
        m_image->setTexture(window()->createTextureFromImage(image));
        m_image->setRect(QRectF((QPointF(px.topLeft()) - text) / scale, QSizeF(px.size()) / scale));
        m_drawn = part;
    }

    WordEditor* m_editor;
    QSGImageNode* m_image = nullptr;      ///< In the node of this item
    QSGRectangleNode* m_cursor = nullptr;
    QRectF m_drawn;                       ///< What of the text is in the picture
    QTimer m_rest;
    QTimer m_blink;
    bool m_cursorOn = true;
    bool m_stale = true;
};

// ============================================================================
// Open and close
// ============================================================================

WordEditor::WordEditor(CanvasItem* canvas)
    : QObject(canvas)
    , m_canvas(canvas)
    , m_frame(new QQuickItem(canvas))
{
    m_frame->setTransformOrigin(QQuickItem::TopLeft);
    m_frame->setVisible(false);
    m_picture = new Picture(this, m_frame);
    m_input = new Input(this, m_frame);
    onChanged = [] {};
    onDone = [] {};
    const auto look = [this] {
        if (!m_busy) {
            tellAll();
            followSoon();
        }
    };
    connect(m_input, &QQuickTextEdit::cursorPositionChanged, this, look);
    connect(m_input, &QQuickTextEdit::selectionStartChanged, this, look);
    connect(m_input, &QQuickTextEdit::selectionEndChanged, this, look);
    connect(m_input, &QQuickItem::activeFocusChanged, this, [this] {
        m_picture->showCursor();
        emit changed();
    });
    // Of a document as large as this one no other layout exists that says so
    connect(m_input->doc()->documentLayout(), &QAbstractTextDocumentLayout::update, m_picture,
            [this] {
                if (m_base.lines > 0.0) {
                    StyledText::straighten(*m_input->doc());
                }
                m_picture->redraw();
            });
}

WordEditor::~WordEditor()
{
    m_picture->stop();
    delete m_frame;
}

QQuickItem* WordEditor::input() const { return m_input; }
QTextDocument* WordEditor::document() const { return m_input->doc(); }

void WordEditor::openIn(QQuickItem* home, const StyledText& text, const TextBase& base, bool plain)
{
    Place place;
    place.size = QSizeF(home->width(), 0);
    m_home = home;
    m_frame->setParentItem(home);
    open(text, base, place, plain);
}

StyledText WordEditor::onlyMarkdown(const StyledText& text)
{
    QList<TextParagraph> all = text.paragraphs();
    for (TextParagraph& paragraph : all) {
        paragraph.align.reset();
        for (TextPiece& piece : paragraph.pieces) {
            piece.underline = false;
            piece.font.clear();
            piece.size = 0.0;
            piece.color = piece.background = QColor();
        }
    }
    return StyledText(all);
}

void WordEditor::open(const StyledText& text, const TextBase& base, const Place& place, bool plain)
{
    ++m_busy;
    m_base = base;
    m_plain = plain;
    m_next.reset();
    m_undo.clear();
    m_redo.clear();
    m_run = How::Look;
    m_keptBefore = -1;
    m_typedFrom = m_typedTo = -1;
    m_formula = 0;
    m_place = place;
    m_open = true;
    m_input->setWidth(qMax(1.0, place.size.width() - 2 * place.padding));
    m_input->deselect();
    text.fill(*m_input->doc(), base);
    m_input->setFont(m_input->doc()->defaultFont());
    text.fill(*m_input->doc(), base);  // which the font of the item is in the way of
    putOnLines();
    m_input->setCursorPosition(m_input->doc()->characterCount() - 1);
    --m_busy;
    put();
    m_frame->setVisible(true);
    m_picture->redraw();
    emit openChanged();
    tellAll();
}

void WordEditor::close()
{
    if (!m_open) {
        return;
    }
    const bool focused = hasFocus();
    m_open = false;
    m_next.reset();
    m_undo.clear();
    m_redo.clear();
    m_formula = 0;
    hintInput();
    m_picture->stop();
    m_picture->update();
    m_frame->setVisible(false);
    m_frame->setParentItem(m_canvas);
    m_home = nullptr;
    m_input->deselect();
    if (focused) {
        QGuiApplication::inputMethod()->hide();
        m_canvas->focusCanvas();
    }
    emit openChanged();
    emit changed();
}

void WordEditor::place(const Place& place)
{
    m_place = place;
    put();
}

void WordEditor::follow() { put(); }

/// Where the box is in this frame
void WordEditor::put()
{
    if (!m_open) {
        return;
    }
    if (m_home) {
        m_place.size.setWidth(m_home->width());
        putIn({}, 1.0, 0.0);
        return;
    }
    const DocumentViewport::ShownView view{m_canvas->shownZoom(), m_canvas->shownPan()};
    const qreal turn = m_place.turn * M_PI / 180.0;
    const qreal c = std::cos(turn), s = std::sin(turn);
    const auto out = [&](qreal x, qreal y) { return QPointF(x * c - y * s, x * s + y * c); };
    QPointF at = view.map(m_place.corner);
    if (m_place.turn == 0.0 && m_canvas->window()) {
        // The picture of a finished box begins on a whole pixel, one unit outside
        const qreal dpr = m_canvas->canvasDpr();
        const QPointF origin = m_canvas->mapToScene(QPointF());
        const QPointF px = (origin + at - out(view.zoom, view.zoom)) * dpr;
        at = QPointF(std::round(px.x()), std::round(px.y())) / dpr - origin + out(view.zoom, view.zoom);
    }
    putIn(at + out(m_place.padding * view.zoom, textTop() * view.zoom), view.zoom, m_place.turn);
}

void WordEditor::putIn(const QPointF& at, qreal zoom, qreal turn)
{
    const bool zoomed = !qFuzzyCompare(m_frame->scale(), zoom);
    const bool elsewhere = zoomed || m_frame->position() != at || m_frame->rotation() != turn;
    m_frame->setPosition(at);
    m_frame->setScale(zoom);
    m_frame->setRotation(turn);
    const QSizeF size(qMax(1.0, m_place.size.width() - 2 * m_place.padding), qMax(1.0, textHeight()));
    if (m_input->size() != size) {
        const bool wider = m_input->width() != size.width();
        m_input->setSize(size);
        if (wider) {
            StyledText::refit(*m_input->doc());
            putOnLines();
        }
    }
    if (m_picture->size() != size) {
        m_picture->setSize(size);
        m_picture->redraw();
    }
    if (elsewhere) {
        m_picture->moved(zoomed);
        m_input->tellWhereItIs();
        emit caretMoved();
    }
}

qreal WordEditor::scaleNow() const
{
    if (!m_home) {
        return m_frame->scale();
    }
    const QPointF from = m_frame->mapToScene(QPointF()), to = m_frame->mapToScene(QPointF(1.0, 0.0));
    return QLineF(from, to).length();
}

void WordEditor::settle()
{
    if (hasFocus()) {
        finishComposing();
    }
}

/// What a keyboard or input method is still putting together becomes text. In Qt for Windows commit()
/// does nothing, and reset() is what takes it over (6.10); elsewhere reset() throws it away.
void WordEditor::finishComposing()
{
    QInputMethod* method = QGuiApplication::inputMethod();
    method->commit();
    if (!m_input->preeditText().isEmpty() && QGuiApplication::platformName() == QLatin1String("windows")) {
        method->reset();
    }
}

StyledText WordEditor::content() const { return StyledText::of(*m_input->doc()); }

qreal WordEditor::textHeight() const { return m_input->doc()->documentLayout()->documentSize().height(); }

qreal WordEditor::height() const
{
    return m_base.lines > 0.0 ? m_onLines.height : qCeil(textHeight() + 2.0 * m_place.padding);
}

void WordEditor::putOnLines()
{
    if (m_base.lines > 0.0) {
        ++m_busy;
        m_onLines = StyledText::putOnLines(*m_input->doc(), m_base);
        --m_busy;
    }
}

void WordEditor::takeFocus() { m_input->forceActiveFocus(Qt::OtherFocusReason); }
bool WordEditor::hasFocus() const { return m_input->hasActiveFocus(); }

QColor WordEditor::selectionColor() const
{
    return m_base.color.lightness() > 150 ? QColor(70, 110, 170) : QColor(160, 200, 245);
}

QColor WordEditor::cursorColor() const
{
    return m_base.color.lightness() > 150 ? QColor(138, 180, 248) : QColor(29, 111, 208);
}

QRectF WordEditor::caret() const
{
    return m_open ? m_input->mapRectToScene(m_input->cursorRectangle()) : QRectF();
}

QRectF WordEditor::box() const
{
    return m_open ? m_input->mapRectToScene(QRectF(0, 0, m_input->width(), textHeight())) : QRectF();
}

void WordEditor::tellAll()
{
    if (!m_open) {
        return;
    }
    if (m_next && (m_input->cursorPosition() != m_nextAt || hasSelection())) {
        m_next.reset();
    }
    m_picture->redraw();
    m_picture->showCursor();
    emit changed();
    emit caretMoved();
}

// ============================================================================
// Changes
// ============================================================================

void WordEditor::edit(const std::function<void()>& change, How how)
{
    if (m_busy) {
        change();
        return;
    }
    QTextDocument& doc = *m_input->doc();
    const int from = m_input->selectionStart(), count = doc.characterCount(), revision = doc.revision();
    const bool typing = how == How::Write || how == How::Erase;
    const bool joins = typing && m_run == how && m_runAt == from && !hasSelection();
    const bool inFormula = m_formula != 0;
    ++m_busy;
    m_justOpened = false;
    m_keptBefore = m_undo.size();
    if (how != How::Look && !joins) {
        keep(step());
    }
    change();
    m_typedFrom = m_typedTo = -1;
    bool changed = doc.revision() != revision;
    if (changed && how == How::Other && m_undo.size() == m_keptBefore + 1 && m_undo.last().text == content()) {
        changed = inFormula != (m_formula != 0);  // one that is empty: no step
        m_undo.removeLast();
    } else if (!changed && m_undo.size() > m_keptBefore) {
        m_undo.resize(m_keptBefore);
    } else if (changed) {
        m_redo.clear();
        m_run = How::Look;
    }
    if (changed && typing) {
        const int to = m_input->cursorPosition();
        if (to > from) {
            m_typedFrom = from;
            m_typedTo = to;
        }
        const qsizetype steps = m_undo.size();
        if (doc.characterCount() != count || to > from) {
            afterTyping(from, qMax(from, to), inFormula);
        }
        // A word at a time
        if (m_undo.size() == steps && !(to > from && doc.characterAt(to - 1).isSpace() && !inFormula)) {
            m_run = how;
        }
    }
    changed |= m_open && followFormula();
    if (changed) {
        StyledText::centerFormulas(doc, m_base);
    }
    m_runAt = m_input->cursorPosition();
    --m_busy;
    if (!m_open) {
        return;  // it was Escape, or something like it
    }
    if (changed) {
        putOnLines();
        onChanged();
        put();
    }
    tellAll();
}

void WordEditor::tellChanged()
{
    m_keptBefore = -1;
    m_typedFrom = m_typedTo = -1;
    m_run = How::Look;
    ++m_busy;
    StyledText::centerFormulas(*m_input->doc(), m_base);
    --m_busy;
    putOnLines();
    onChanged();
    put();
    tellAll();
}

// ----- Back and forth -----

WordEditor::Step WordEditor::step() const
{
    Step s{content(), anchor(), m_input->cursorPosition(), -1, {}};
    int by = 0;
    const auto closed = [&](int at, const Open& open) {
        return at >= open.to ? open.closed() - (open.to - open.from)
             : at > open.from ? open.from + qMin(open.closed(), at - open.from) - at : 0;
    };
    const Open now = openNow();
    int anchorBy = 0, cursorBy = 0;
    for (QTextBlock block = m_input->doc()->begin(); block.isValid() && block.position() <= qMax(s.anchor, s.cursor); block = block.next()) {
        for (const Open& open : opensIn(block)) {
            if (now.number && open.from < now.from) {
                by += open.closed() - (open.to - open.from);
            }
            anchorBy += closed(s.anchor, open);
            cursorBy += closed(s.cursor, open);
        }
    }
    if (now.has(s.anchor) && now.has(s.cursor)) {
        s.formulaAt = now.from + by;
        s.formula = now.piece;
        s.anchor -= now.from;
        s.cursor -= now.from;
    } else {
        s.anchor += anchorBy;
        s.cursor += cursorBy;
    }
    return s;
}

void WordEditor::keep(const Step& step)
{
    m_undo.append(step);
    if (m_undo.size() > kMostSteps) {
        m_undo.removeFirst();
        m_keptBefore = qMax<qsizetype>(0, m_keptBefore - 1);
    }
}

void WordEditor::restore(const Step& step)
{
    QTextDocument& doc = *m_input->doc();
    m_formula = 0;
    m_run = How::Look;
    m_next.reset();
    m_input->deselect();
    step.text.fill(doc, m_base);
    if (step.formulaAt < 0) {
        select(step.anchor, step.cursor);
    } else {
        QTextCursor c(&doc);
        c.setPosition(step.formulaAt);
        // It is there already, closed; unless there was nothing in it
        if (!step.formula.text.trimmed().isEmpty()) {
            const QList<Open> broken = opensIn(c.block());
            int length = 1;
            for (const Open& open : broken) {
                length = open.from == step.formulaAt ? open.to - open.from : length;
            }
            c.setPosition(step.formulaAt + length, QTextCursor::KeepAnchor);
            c.removeSelectedText();
        }
        newFormula(c, step.formula);
        select(step.formulaAt + step.anchor, step.formulaAt + step.cursor);
    }
    hintInput();
}

void WordEditor::goTo(QList<Step>& from, QList<Step>& back)
{
    finishComposing();
    if (!m_open || from.isEmpty()) {
        return;
    }
    ++m_busy;
    back.append(step());
    restore(from.takeLast());
    --m_busy;
    m_justOpened = false;
    tellChanged();
}

int WordEditor::anchor() const
{
    return m_input->cursorPosition() == m_input->selectionEnd() ? m_input->selectionStart() : m_input->selectionEnd();
}

void WordEditor::select(int anchor, int cursor)
{
    const int last = m_input->doc()->characterCount() - 1;
    m_input->setCursorPosition(qBound(0, anchor, last));
    if (cursor != anchor) {
        m_input->moveCursorSelection(qBound(0, cursor, last));
    }
}

/// What was typed gets the look chosen for it, and some of it means something.
void WordEditor::afterTyping(int from, int to, bool inFormula)
{
    QTextDocument& doc = *m_input->doc();
    if (to > from && !inFormula) {
        QTextCursor c(&doc);
        c.setPosition(from);
        c.setPosition(to, QTextCursor::KeepAnchor);
        if (StyledText::openFormula(c.charFormat())) {
            // Behind one that can't be read
            c.setCharFormat(StyledText::charFormat(StyledText::look(c.charFormat()), StyledText::heading(doc.findBlock(from)), m_base));
        }
        if (m_next && m_nextAt == from) {
            c.beginEditBlock();
            const int heading = StyledText::heading(doc.findBlock(from));
            c.setCharFormat(StyledText::charFormat(*m_next, heading, m_base));
            c.endEditBlock();
        } else {
            // What is typed behind a link isn't part of it
            const auto linkAt = [&](int at) {
                QTextCursor k(&doc);
                k.setPosition(qBound(0, at, doc.characterCount() - 1));
                return k.atBlockStart() ? QString() : k.charFormat().anchorHref();
            };
            const QString link = linkAt(to);
            const QTextBlock block = doc.findBlock(to);
            const bool atEnd = to >= block.position() + block.length() - 1 || linkAt(to + 1) != link;
            if (!link.isEmpty() && atEnd && linkAt(from) == link) {
                TextPiece look = StyledText::look(c.charFormat());
                look.link.clear();
                c.beginEditBlock();
                c.setCharFormat(StyledText::charFormat(look, StyledText::heading(block), m_base));
                c.endEditBlock();
            }
        }
    }
    m_next.reset();
    tidy(from, to);
    if (!m_plain && to > from && !inFormula) {
        shortcuts(to);
    }
    if (!inFormula && !m_formula) {
        const int letters = doc.characterCount();
        giveOwnLine(doc.findBlock(m_input->cursorPosition()));
        if (doc.characterCount() != letters) {
            m_typedFrom = m_typedTo = -1;
        }
    }
}

/// Paragraphs that were joined or split may have got words that look like another heading,
/// and each has a direction of its own.
void WordEditor::tidy(int from, int to)
{
    QTextDocument& doc = *m_input->doc();
    QTextCursor c(&doc);
    bool begun = false;
    const auto begin = [&] {
        if (!begun) {
            begun = true;
            c.beginEditBlock();
        }
    };
    for (QTextBlock block = doc.findBlock(from); block.isValid() && block.position() <= to; block = block.next()) {
        const int heading = StyledText::heading(block);
        struct Part { int from, to; QTextCharFormat format; };
        QList<Part> wrong;
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            const QTextCharFormat should = StyledText::dressed(f.charFormat(), heading, m_base);
            if (f.charFormat() != should) {
                wrong.append({f.position(), f.position() + f.length(), should});
            }
        }
        for (const Part& part : std::as_const(wrong)) {
            begin();
            c.setPosition(part.from);
            c.setPosition(part.to, QTextCursor::KeepAnchor);
            c.setCharFormat(part.format);
        }
        const auto direction = block.text().isRightToLeft() ? Qt::RightToLeft : Qt::LeftToRight;
        if (block.blockFormat().layoutDirection() != direction) {
            begin();
            c.setPosition(block.position());
            QTextBlockFormat f;
            f.setLayoutDirection(direction);
            c.mergeBlockFormat(f);
        }
    }
    if (begun) {
        c.endEditBlock();
    }
}

/// Signs of Markdown become what they mean, and one step back brings them again.
void WordEditor::shortcuts(int at)
{
    QTextDocument& doc = *m_input->doc();
    const QTextBlock block = doc.findBlock(at);
    const QString before = block.text().left(at - block.position());
    if (before.isEmpty()) {
        return;
    }
    const TextParagraph is = StyledText::paragraph(block);
    if (endsOwnFormula(at)) {
        return;
    }
    if (before.endsWith(QLatin1Char('$'))) {
        static const QRegularExpression dollars(QStringLiteral("(?<![\\\\$])(\\$\\$?)(?![\\s$])([^$\\x{FFFC}\\x{2028}]*[^\\s\\\\$\\x{FFFC}\\x{2028}])\\1$"));
        static const QRegularExpression amount(QStringLiteral("^[\\d\\s.,:;!?/-]*$"));
        const QRegularExpressionMatch m = dollars.match(before);
        TextPiece piece;
        piece.text = m.captured(2);
        piece.formula = m.capturedLength(1) == 2 ? TextPiece::Formula::Own : TextPiece::Formula::Line;
        if (m.hasMatch() && !amount.match(piece.text).hasMatch()
            && Formula::of(piece.text, piece.formula == TextPiece::Formula::Own)->isGood()) {
            keep(step());
            QTextCursor c(&doc);
            c.beginEditBlock();
            c.setPosition(block.position() + int(m.capturedStart(0)));
            c.setPosition(at, QTextCursor::KeepAnchor);
            TextPiece look = StyledText::look(c.charFormat());
            look.text = piece.text;
            look.formula = piece.formula;
            c.removeSelectedText();
            StyledText::insertPiece(c, look, is.heading, m_base);
            c.endEditBlock();
            m_typedFrom = m_typedTo = -1;
        }
        return;
    }
    if ((before.endsWith(QLatin1Char(' ')) || before.endsWith(QLatin1Char('*'))) && beginOfOwn(block).isValid()) {
        return;  // "- " is a minus there
    }
    if (before.endsWith(QLatin1Char(' '))) {
        static const QRegularExpression start(QStringLiteral("^(?:([-*+\\x{2022}])|(\\d{1,6})[.)]|(#{1,6})|\\[([ xX]?)\\]) $"));
        const QRegularExpressionMatch m = start.match(before);
        // In a list that goes on by itself some type its sign again. A box to tick may be typed
        // as the list that it is in Markdown: "- [ ] "
        const bool box = m.capturedStart(4) >= 0;
        if (m.hasMatch() && is.heading == 0 && (is.list == TextParagraph::List::No || m.capturedStart(3) < 0)) {
            TextParagraph p = is;
            if (box) {
                p.list = TextParagraph::List::Boxes;
                p.done = m.captured(4).trimmed().size() == 1;
            } else if (m.capturedStart(1) >= 0) {
                p.list = TextParagraph::List::Points;
            } else if (m.capturedStart(2) >= 0) {
                p.start = is.list == TextParagraph::List::Numbers ? is.start : m.captured(2).toInt();
                p.list = TextParagraph::List::Numbers;
            } else {
                p.heading = int(m.capturedLength(3));
            }
            keep(step());
            QTextCursor c(&doc);
            c.beginEditBlock();
            c.setPosition(block.position());
            c.setPosition(at, QTextCursor::KeepAnchor);
            c.removeSelectedText();
            setParagraph(c.block(), p);
            StyledText::joinLists(doc);
            c.endEditBlock();
            m_typedFrom = m_typedTo = -1;
            return;
        }
        linkAddress(at - 1);
        return;
    }
    static const QRegularExpression marks(QStringLiteral("(\\*\\*|~~)([^\\s*~](?:[^*~]*[^\\s*~])?)\\1$"));
    if (const QRegularExpressionMatch m = marks.match(before); m.hasMatch()) {
        const int from = block.position() + int(m.capturedStart(0));
        const bool bold = m.captured(1) == QLatin1String("**");
        keep(step());
        QTextCursor c(&doc);
        c.beginEditBlock();
        c.setPosition(at - 2);
        c.setPosition(at, QTextCursor::KeepAnchor);
        const TextPiece was = StyledText::look(c.charFormat());
        c.removeSelectedText();
        c.setPosition(from);
        c.setPosition(from + 2, QTextCursor::KeepAnchor);
        c.removeSelectedText();
        const int end = from + int(m.capturedLength(2));
        c.setPosition(from);
        c.setPosition(end, QTextCursor::KeepAnchor);
        TextPiece look = StyledText::look(c.charFormat());
        (bold ? look.bold : look.strike) = true;
        c.setCharFormat(StyledText::charFormat(look, is.heading, m_base));
        c.endEditBlock();
        m_next = was;  // and it ends here
        m_nextAt = end;
        m_typedFrom = m_typedTo = -1;
    }
}

QTextBlock WordEditor::beginOfOwn(const QTextBlock& block)
{
    constexpr int kMostLines = 50;
    const QLatin1String signs("$$");
    QTextBlock up = block.previous();
    for (int i = 0; i < kMostLines && up.isValid(); ++i, up = up.previous()) {
        const QString line = up.text().trimmed();
        if (line.isEmpty() || line.contains(QChar::ObjectReplacementCharacter) || up.textList()) {
            return {};  // LaTeX doesn't go on after an empty line either
        }
        if (line.startsWith(signs)) {
            return line.count(QLatin1Char('$')) == 2 ? up : QTextBlock();
        }
        if (line.contains(QLatin1Char('$'))) {
            return {};
        }
    }
    return {};
}

/// `$$` typed behind what another one began, in this line or further up
bool WordEditor::endsOwnFormula(int at)
{
    QTextDocument& doc = *m_input->doc();
    const QTextBlock block = doc.findBlock(at);
    const QString before = block.text().left(at - block.position());
    if (!before.endsWith(QLatin1String("$$")) || before.endsWith(QLatin1String("\\$$"))) {
        return false;
    }
    static const QRegularExpression inLine(QStringLiteral("(?<![\\\\$])\\$\\$(?!\\$)([^$\\x{FFFC}\\x{2028}]+)\\$\\$$"));
    TextPiece piece;
    int from = -1;
    if (const QRegularExpressionMatch m = inLine.match(before); m.hasMatch()) {
        piece.text = m.captured(1);
        from = block.position() + int(m.capturedStart(0));
    } else if (const QTextBlock first = beginOfOwn(block); first.isValid() && before.count(QLatin1Char('$')) == 2
               && !before.contains(QChar::ObjectReplacementCharacter)) {
        QStringList lines;
        for (QTextBlock line = first; line.isValid() && line != block; line = line.next()) {
            lines += line.text();
        }
        lines += before.chopped(2);
        piece.text = lines.join(QLatin1Char(' ')).replace(QChar(QChar::LineSeparator), QLatin1Char(' '));
        from = first.position() + int(first.text().indexOf(QLatin1String("$$")));
        piece.text.remove(0, from - first.position() + 2);
    }
    piece.text = piece.text.simplified();
    static const QRegularExpression amount(QStringLiteral("^[\\d\\s.,:;!?/-]*$"));
    if (from < 0 || amount.match(piece.text).hasMatch() || !Formula::of(piece.text, true)->isGood()) {
        return false;
    }
    keep(step());
    QTextCursor c(&doc);
    c.beginEditBlock();
    c.setPosition(from);
    c.setPosition(at, QTextCursor::KeepAnchor);
    TextPiece look = StyledText::look(c.charFormat());
    look.text = piece.text;
    look.formula = TextPiece::Formula::Own;
    c.removeSelectedText();
    StyledText::insertPiece(c, look, StyledText::heading(c.block()), m_base);
    c.endEditBlock();
    giveOwnLine(c.block());
    m_typedFrom = m_typedTo = -1;
    return true;
}

/// Words beside a formula between `$$` go to the line above or below it.
void WordEditor::giveOwnLine(const QTextBlock& block)
{
    if (m_plain || block.length() <= 2 || StyledText::hasOnlyFormula(block)) {
        return;
    }
    const auto ownAt = [](const QTextBlock& block, int from) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (StyledText::isFormula(f.charFormat()) && StyledText::formulaOf(f.charFormat()).formula == TextPiece::Formula::Own
                && f.position() + f.length() > from) {
                return qMax(from, f.position());
            }
        }
        return -1;
    };
    QTextDocument& doc = *m_input->doc();
    const TextParagraph p = StyledText::paragraph(block);
    const bool splits = p.list == TextParagraph::List::No && p.heading == 0;
    const QChar line(QChar::LineSeparator), space(QLatin1Char(' '));
    int cursor = m_input->cursorPosition();
    if (hasSelection()) {
        return;
    }
    QTextCursor c(&doc);
    bool begun = false;
    // Takes @p take letters away at @p at and begins a line there. The cursor stays with the words it is at.
    const auto part = [&](int at, int take, bool stays) {
        if (!begun) {
            c.beginEditBlock();
            begun = true;
        }
        c.setPosition(at);
        c.setPosition(at + take, QTextCursor::KeepAnchor);
        const QTextCharFormat look = c.charFormat();
        const QTextCharFormat format = StyledText::isFormula(look) ? StyledText::charFormat(TextPiece(), p.heading, m_base) : look;
        c.removeSelectedText();
        cursor = cursor <= at ? cursor : qMax(at, cursor - take);
        const bool moves = cursor > at || (cursor == at && !stays);
        if (splits) {
            c.insertBlock(c.blockFormat(), format);
        } else {
            c.insertText(QString(line), format);
        }
        cursor += moves ? 1 : 0;
    };
    QTextBlock now = block;
    int from = now.position();
    for (int at = ownAt(now, from); at >= 0; at = ownAt(now, from)) {
        const auto letter = [&](int i) { return doc.characterAt(i); };
        if (at > now.position() && (splits || letter(at - 1) != line)) {
            int first = at;
            while (first > now.position() && (letter(first - 1) == space || (splits && letter(first - 1) == line))) {
                --first;
            }
            const int before = doc.characterCount();
            part(first, at - first, true);
            at += doc.characterCount() - before;
        }
        now = doc.findBlock(at);
        from = at + 1;
        const int end = now.position() + now.length() - 1;
        if (from < end && (splits || letter(from) != line)) {
            int last = from;
            while (last < end && (letter(last) == space || (splits && letter(last) == line))) {
                ++last;
            }
            part(from, last - from, false);
            now = doc.findBlock(from + 1);
            from += 1;
        }
    }
    if (begun) {
        c.endEditBlock();
        select(cursor, cursor);
    }
}

/// An address that ends there becomes a link.
void WordEditor::linkAddress(int end)
{
    const QTextBlock block = m_input->doc()->findBlock(end);
    static const QRegularExpression address(
        QStringLiteral("(?:^|\\s|\\()((?:https?://|www\\.)[^\\s<>\"]*[^\\s<>\".,;:!?)])[.,;:!?)]*$"));
    const QRegularExpressionMatch m = address.match(block.text().left(end - block.position()));
    if (!m.hasMatch() || m_plain) {
        return;
    }
    // "(see https://a.b/c)" ends before the bracket, "https://a.b/c_(d)" after it
    QString found = m.captured(1);
    const QString line = block.text();
    for (qsizetype next = m.capturedEnd(1); next < end - block.position() && line[next] == QLatin1Char(')')
         && found.count(QLatin1Char('(')) > found.count(QLatin1Char(')')); ++next) {
        found += QLatin1Char(')');
    }
    QTextCursor c(m_input->doc());
    c.setPosition(block.position() + int(m.capturedStart(1)));
    c.setPosition(c.position() + int(found.size()), QTextCursor::KeepAnchor);
    TextPiece look = StyledText::look(c.charFormat());
    if (look.link.isEmpty()) {
        look.link = found.startsWith(QLatin1String("www.")) ? QStringLiteral("https://") + found : found;
        keep(step());
        c.beginEditBlock();
        c.setCharFormat(StyledText::charFormat(look, StyledText::heading(block), m_base));
        c.endEditBlock();
    }
}

void WordEditor::takeBack()
{
    ++m_busy;
    if (m_justOpened) {
        const Open open = openNow();
        m_formula = 0;
        if (open.number) {
            closeFormula(open);
        }
        m_justOpened = false;
    } else if (m_keptBefore >= 0 && m_undo.size() > m_keptBefore) {
        const Step before = m_undo[m_keptBefore];
        m_undo.resize(m_keptBefore);
        restore(before);
    } else if (m_typedTo > m_typedFrom && m_typedFrom >= 0) {
        QTextCursor c(m_input->doc());
        c.setPosition(m_typedFrom);
        c.setPosition(m_typedTo, QTextCursor::KeepAnchor);
        c.removeSelectedText();
    }
    m_typedFrom = m_typedTo = -1;
    m_keptBefore = -1;
    putOnLines();
    m_runAt = m_input->cursorPosition();
    --m_busy;
    m_picture->redraw();
}

// ============================================================================
// Formulas
// ============================================================================

bool WordEditor::Open::isWhole() const
{
    const QString around = StyledText::dollars(piece.formula);
    return text.size() >= 2 * around.size() && text.startsWith(around) && text.endsWith(around);
}

int WordEditor::Open::closed() const
{
    if (!isWhole()) {
        return to - from;
    }
    return piece.text.trimmed().isEmpty() ? 0
         : Formula::of(piece.text, piece.formula == TextPiece::Formula::Own)->isGood() ? 1 : to - from;
}

QList<WordEditor::Open> WordEditor::opensIn(const QTextBlock& block)
{
    QList<Open> all;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment f = it.fragment();
        const int number = StyledText::openFormula(f.charFormat());
        if (!number) {
            continue;
        }
        if (all.isEmpty() || all.last().number != number || all.last().to != f.position()) {
            all.append({number, f.position(), f.position(), {}, StyledText::formulaOf(f.charFormat())});
        }
        all.last().text += f.text();
        all.last().to += f.length();
    }
    for (Open& open : all) {
        open.piece.text = open.isWhole() ? open.text.mid(open.edge(), open.text.size() - 2 * open.edge()) : open.text;
    }
    return all;
}

WordEditor::Open WordEditor::openAround(int position) const
{
    for (const Open& open : opensIn(m_input->doc()->findBlock(position))) {
        if (open.from <= position && position <= open.to) {
            return open;
        }
    }
    return {};
}

/// The one that the cursor is in
WordEditor::Open WordEditor::openNow() const
{
    if (m_formula) {
        for (const Open& open : opensIn(m_formulaAt.block())) {
            if (open.number == m_formula) {
                return open;
            }
        }
    }
    return {};
}

int WordEditor::newFormula(QTextCursor& c, TextPiece piece)
{
    const int from = c.position();
    m_formula = StyledText::insertOpen(c, piece, StyledText::heading(c.block()), m_base);
    m_formulaAt = QTextCursor(m_input->doc());
    m_formulaAt.setPosition(from + 1);
    return from;
}

void WordEditor::closeFormula(const Open& open)
{
    int ends[] = {anchor(), m_input->cursorPosition()};
    QTextCursor c(m_input->doc());
    c.beginEditBlock();
    c.setPosition(open.from);
    c.setPosition(open.to, QTextCursor::KeepAnchor);
    c.removeSelectedText();
    if (!open.piece.text.trimmed().isEmpty()) {
        StyledText::insertPiece(c, open.piece, StyledText::heading(c.block()), m_base);
    }
    c.endEditBlock();
    const int length = c.position() - open.from;
    for (int& end : ends) {
        end = end >= open.to ? end - (open.to - open.from) + length
            : end >= open.from + open.edge() ? open.from + length : qMin(end, open.from);
    }
    select(ends[0], ends[1]);
    if (open.piece.formula == TextPiece::Formula::Own) {
        giveOwnLine(m_input->doc()->findBlock(open.from));
    }
}

bool WordEditor::followFormula()
{
    if (m_plain || !m_input->preeditText().isEmpty()) {
        return false;
    }
    const int was = m_formula;
    bool changed = false;
    // Without its signs around it is text
    const auto dissolve = [&](const Open& open) {
        QTextCursor c(m_input->doc());
        c.setPosition(open.from);
        c.setPosition(open.to, QTextCursor::KeepAnchor);
        TextPiece look = open.piece;
        look.formula = TextPiece::Formula::No;
        c.setCharFormat(StyledText::charFormat(look, StyledText::heading(c.block()), m_base));
        changed = true;
    };
    if (m_formula) {
        const Open open = openNow();
        if (!open.number) {
            m_formula = 0;
        } else if (!open.isWhole()) {
            dissolve(open);
            m_formula = 0;
        } else if (!open.has(m_input->cursorPosition()) && !open.has(anchor())) {
            m_formula = 0;
            closeFormula(open);
            changed = true;
        }
    }
    if (!m_formula) {
        const Open open = openAround(m_input->cursorPosition());
        if (open.number && !open.isWhole()) {
            dissolve(open);
        } else if (open.has(m_input->cursorPosition())) {
            // One that couldn't be read is written on
            const int from = anchor(), to = m_input->cursorPosition();
            QTextCursor c(m_input->doc());
            c.beginEditBlock();
            c.setPosition(open.from);
            c.setPosition(open.to, QTextCursor::KeepAnchor);
            c.removeSelectedText();
            newFormula(c, open.piece);
            c.endEditBlock();
            select(from, to);
            changed = true;
        }
    }
    if (!was != !m_formula) {
        hintInput();
    }
    return changed;
}

/// The cursor was moved by something else. Not at once, as that may still be busy with it.
void WordEditor::followSoon()
{
    if (m_follows || m_plain || !m_open || (!m_formula && !openAround(m_input->cursorPosition()).number)) {
        return;
    }
    m_follows = true;
    QMetaObject::invokeMethod(this, [this] {
        m_follows = false;
        if (!m_open || m_busy) {
            return;
        }
        ++m_busy;
        const bool changed = followFormula();
        --m_busy;
        if (changed) {
            tellChanged();
        }
    }, Qt::QueuedConnection);
}

/// A keyboard on the screen shouldn't correct LaTeX, nor learn it. One for Chinese shows Latin letters
/// only for what is called sensitive.
void WordEditor::hintInput()
{
    const Qt::InputMethodHints hints = m_formula
        ? Qt::ImhMultiLine | Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase | Qt::ImhPreferLatin | Qt::ImhSensitiveData
        : Qt::InputMethodHints(Qt::ImhMultiLine);
    if (m_input->inputMethodHints() != hints) {
        m_input->setInputMethodHints(hints);
        if (m_open && hasFocus() && QGuiApplication::inputMethod()->isVisible()) {
            QGuiApplication::inputMethod()->show();  // Android looks at them only then
        }
    }
}

void WordEditor::openFormula(int position, bool atEnd)
{
    ++m_busy;
    m_input->setCursorPosition(position);
    followFormula();  // closes another one
    position = m_input->cursorPosition();
    QTextCursor c(m_input->doc());
    c.setPosition(position);
    c.setPosition(position + 1, QTextCursor::KeepAnchor);
    const bool is = StyledText::isFormula(c.charFormat());
    if (is) {
        const TextPiece piece = StyledText::formulaOf(c.charFormat());
        c.beginEditBlock();
        c.removeSelectedText();
        const int from = newFormula(c, piece);
        c.endEditBlock();
        const Open open = openNow();
        const int at = atEnd ? open.to - open.edge() : from + open.edge();
        select(at, at);
        hintInput();
    }
    --m_busy;
    m_next.reset();
    m_justOpened = is;
    tellChanged();
    m_justOpened = false;
}

/// The one that is drawn there, or -1
int WordEditor::formulaAt(const QPointF& at) const
{
    const int hit = m_input->positionAt(at.x(), at.y());
    const QTextBlock block = m_input->doc()->findBlock(hit);
    for (const int position : {hit - 1, hit}) {
        if (position < block.position() || position >= block.position() + block.length() - 1) {
            continue;
        }
        QTextCursor c(m_input->doc());
        c.setPosition(position + 1);
        if (!StyledText::isFormula(c.charFormat())) {
            continue;
        }
        const QTextLine line = block.layout()->lineForTextPosition(position - block.position());
        const QPointF in = at - m_input->doc()->documentLayout()->blockBoundingRect(block).topLeft();
        const qreal a = line.cursorToX(position - block.position()), b = line.cursorToX(position + 1 - block.position());
        if (in.x() >= qMin(a, b) && in.x() <= qMax(a, b) && in.y() >= line.y() && in.y() <= line.y() + line.height()) {
            return position;
        }
    }
    return -1;
}

void WordEditor::press(const QPointF& at)
{
    const int position = formulaAt(at);
    m_pressed = position < 0 ? QTextCursor() : QTextCursor(m_input->doc());
    if (position >= 0) {
        m_pressed.setPosition(position);
    }
}

void WordEditor::release()
{
    const QTextCursor pressed = std::exchange(m_pressed, QTextCursor());
    if (m_open && !pressed.isNull() && !hasSelection()) {
        openFormula(pressed.position(), true);
    }
}

void WordEditor::leaveFormula(bool back)
{
    const Open open = openNow();
    if (open.number) {
        edit([&] {
            const int at = back ? open.from : open.to;
            select(at, at);
        }, How::Look);
    }
}

/// `$` typed where it ends
bool WordEditor::endsFormula()
{
    const Open open = openNow();
    if (!open.number || hasSelection() || m_input->cursorPosition() != open.to - open.edge() || open.piece.text.trimmed().isEmpty()) {
        return false;
    }
    leaveFormula();
    return true;
}

QString WordEditor::latex() const { return openNow().piece.text; }
bool WordEditor::isFormulaOwn() const { return openNow().piece.formula == TextPiece::Formula::Own; }

void WordEditor::setFormulaOwn(bool own)
{
    if (m_plain) {
        return;
    }
    finishComposing();
    edit([&] {
        if (!m_formula) {
            beginFormula();
        }
        const Open open = openNow();
        if (!open.number || isFormulaOwn() == own) {
            return;
        }
        const int in = qBound(0, m_input->cursorPosition() - open.from - open.edge(), int(open.piece.text.size()));
        TextPiece piece = open.piece;
        piece.formula = own ? TextPiece::Formula::Own : TextPiece::Formula::Line;
        QTextCursor c(m_input->doc());
        c.beginEditBlock();
        c.setPosition(open.from);
        c.setPosition(open.to, QTextCursor::KeepAnchor);
        c.removeSelectedText();
        const int from = newFormula(c, piece);
        c.endEditBlock();
        const int at = from + openNow().edge() + in;
        select(at, at);
    });
}

void WordEditor::formula()
{
    if (m_plain) {
        return;
    }
    finishComposing();
    if (m_formula) {
        leaveFormula();
        return;
    }
    edit([this] { beginFormula(); });
}

void WordEditor::beginFormula()
{
    TextPiece piece = look();
    m_next.reset();
    QTextCursor c(m_input->doc());
    c.setPosition(m_input->selectionStart());
    const QTextBlock block = c.block();
    const int to = qMin(m_input->selectionEnd(), block.position() + block.length() - 1);
    c.setPosition(to, QTextCursor::KeepAnchor);
    const TextParagraph p = StyledText::paragraph(block);
    const bool alone = c.selectionStart() == block.position() && to == block.position() + block.length() - 1;
    piece.formula = alone && p.list == TextParagraph::List::No && p.heading == 0 ? TextPiece::Formula::Own : TextPiece::Formula::Line;
    piece.link.clear();
    piece.text.clear();
    // Of formulas among the words what they are made of
    const StyledText selected = c.hasSelection() ? StyledText::of(*m_input->doc(), c.selectionStart(), c.selectionEnd()) : StyledText();
    for (const TextParagraph& paragraph : selected.paragraphs()) {
        for (const TextPiece& part : paragraph.pieces) {
            piece.text += part.text;
        }
    }
    piece.text = piece.text.remove(QLatin1Char('$')).simplified();
    c.beginEditBlock();
    c.removeSelectedText();
    newFormula(c, piece);
    c.endEditBlock();
    const Open open = openNow();
    select(open.to - open.edge(), open.to - open.edge());
    hintInput();
}

void WordEditor::insertLatex(const QString& what)
{
    if (m_plain) {
        return;
    }
    finishComposing();
    edit([&] {
        if (!m_formula) {
            beginFormula();
        }
        const Open open = openNow();
        const int first = open.from + open.edge(), last = open.to - open.edge();
        QTextCursor c(m_input->doc());
        c.setPosition(qBound(first, m_input->selectionStart(), last));
        c.setPosition(qBound(first, m_input->selectionEnd(), last), QTextCursor::KeepAnchor);
        const QString selected = c.selectedText();
        QTextCursor k(m_input->doc());
        k.setPosition(first);
        const QTextCharFormat format = k.charFormat();
        QString text = what;
        const qsizetype here = text.indexOf(QLatin1Char('|'));
        if (here >= 0) {
            text.replace(here, 1, selected);
        }
        const int from = c.selectionStart();
        c.insertText(text, format);
        int at = from + int(here < 0 ? text.size() : here + selected.size());
        if (here >= 0 && !selected.isEmpty()) {
            const qsizetype next = text.indexOf(QLatin1String("{}"), here + selected.size());
            at = from + int(next >= 0 ? next + 1 : text.size());
        }
        select(at, at);
    });
}

bool WordEditor::nextPlace(bool back)
{
    const Open open = openNow();
    if (!open.number) {
        return false;
    }
    const qsizetype now = qMax(0, m_input->cursorPosition() - open.from);  // it may still stand before it
    const qsizetype found = back ? (now >= 2 ? open.text.lastIndexOf(QLatin1String("{}"), now - 2) : -1)
                                 : open.text.indexOf(QLatin1String("{}"), now);
    if (found < 0) {
        leaveFormula(back);
    } else {
        edit([&] { select(open.from + int(found) + 1, open.from + int(found) + 1); }, How::Look);
    }
    return true;
}

int WordEditor::placeAhead() const
{
    const Open open = openNow();
    if (!open.number) {
        return -1;
    }
    const QLatin1String gap("{}");
    const qsizetype now = qMax(0, m_input->cursorPosition() - open.from);  // it may still stand before it
    if (const qsizetype ahead = open.text.indexOf(gap, now); ahead >= 0) {
        return open.from + int(ahead) + 1;
    }
    int deep = 0;
    for (qsizetype i = now; i < open.text.size() - open.edge(); ++i) {
        const QChar c = open.text.at(i);
        if (c == QLatin1Char('\\')) {
            ++i;  // "\}" is a sign
        } else if (c == QLatin1Char('{')) {
            ++deep;
        } else if (c == QLatin1Char('}') && --deep < 0) {
            return open.from + int(i) + 1;
        }
    }
    const qsizetype before = open.text.indexOf(gap);
    return before >= 0 ? open.from + int(before) + 1 : -1;
}

void WordEditor::goToPlace()
{
    finishComposing();
    if (const int at = placeAhead(); at >= 0) {
        edit([&] { select(at, at); }, How::Look);
    }
}

// ----- Keys -----

QStringList WordEditor::names()
{
    return {QStringLiteral("text.bold"), QStringLiteral("text.italic"), QStringLiteral("text.underline"),
            QStringLiteral("text.strike"), QStringLiteral("text.plain"), QStringLiteral("text.paste_plain"),
            QStringLiteral("text.no_heading"), QStringLiteral("text.heading_1"), QStringLiteral("text.heading_2"),
            QStringLiteral("text.heading_3"), QStringLiteral("text.points"), QStringLiteral("text.numbers"),
            QStringLiteral("text.boxes"), QStringLiteral("text.deeper"), QStringLiteral("text.less_deep"),
            QStringLiteral("text.left"), QStringLiteral("text.center"), QStringLiteral("text.right"),
            QStringLiteral("text.larger"), QStringLiteral("text.smaller"), QStringLiteral("text.formula"), QStringLiteral("text.formula_own"),
            QStringLiteral("text.done")};
}

QString WordEditor::actionOf(QKeyEvent* event) const
{
    const Qt::KeyboardModifiers with = realModifiers(event);
    if (!(with & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) || event->key() == Qt::Key_unknown) {
        return {};
    }
    // AltGr is Ctrl+Alt for some: what has a sign on it is typed
    if ((with & Qt::ControlModifier) && (with & Qt::AltModifier) && !event->text().isEmpty() && event->text().at(0).isPrint()
        && event->text().at(0).toUpper().unicode() != event->key()) {
        return {};
    }
    // With Shift a key of the row of numbers has another name, and which one depends on the keyboard
    QList<QKeyCombination> pressed = QKeyMapper::possibleKeys(event);
    pressed.prepend(QKeyCombination(with, Qt::Key(event->key())));
    const ShortcutManager* shortcuts = ShortcutManager::instance();
    for (const QKeyCombination& keys : std::as_const(pressed)) {
        for (const QString& name : names()) {
            if (shortcuts->hasAction(name) && shortcuts->keySequenceForAction(name) == QKeySequence(keys)) {
                return name;
            }
        }
    }
    return {};
}

bool WordEditor::act(const QString& name)
{
    static const QHash<QString, void (*)(WordEditor&)> all = {
        {QStringLiteral("text.bold"), [](WordEditor& e) { e.setBold(!e.look().bold); }},
        {QStringLiteral("text.italic"), [](WordEditor& e) { e.setItalic(!e.look().italic); }},
        {QStringLiteral("text.underline"), [](WordEditor& e) { e.setUnderline(!e.look().underline); }},
        {QStringLiteral("text.strike"), [](WordEditor& e) { e.setStrike(!e.look().strike); }},
        {QStringLiteral("text.plain"), [](WordEditor& e) { e.removeLook(); }},
        {QStringLiteral("text.paste_plain"), [](WordEditor& e) { e.paste(true); }},
        {QStringLiteral("text.no_heading"), [](WordEditor& e) { e.setHeading(0); }},
        {QStringLiteral("text.heading_1"), [](WordEditor& e) { e.setHeading(1); }},
        {QStringLiteral("text.heading_2"), [](WordEditor& e) { e.setHeading(2); }},
        {QStringLiteral("text.heading_3"), [](WordEditor& e) { e.setHeading(3); }},
        {QStringLiteral("text.points"), [](WordEditor& e) { e.setList(TextParagraph::List::Points); }},
        {QStringLiteral("text.numbers"), [](WordEditor& e) { e.setList(TextParagraph::List::Numbers); }},
        {QStringLiteral("text.boxes"), [](WordEditor& e) { e.setList(TextParagraph::List::Boxes); }},
        {QStringLiteral("text.deeper"), [](WordEditor& e) { e.indent(1); }},
        {QStringLiteral("text.less_deep"), [](WordEditor& e) { e.indent(-1); }},
        {QStringLiteral("text.left"), [](WordEditor& e) { e.setAlign(TextAlignment::Left); }},
        {QStringLiteral("text.center"), [](WordEditor& e) { e.setAlign(TextAlignment::Center); }},
        {QStringLiteral("text.right"), [](WordEditor& e) { e.setAlign(TextAlignment::Right); }},
        {QStringLiteral("text.larger"), [](WordEditor& e) { e.setSize(e.stepSize(1)); }},
        {QStringLiteral("text.smaller"), [](WordEditor& e) { e.setSize(e.stepSize(-1)); }},
        {QStringLiteral("text.formula"), [](WordEditor& e) { e.formula(); }},
        {QStringLiteral("text.formula_own"), [](WordEditor& e) { e.setFormulaOwn(!e.inFormula() || !e.isFormulaOwn()); }},
        {QStringLiteral("text.done"), [](WordEditor& e) { e.onDone(); }},
    };
    const auto found = all.constFind(name);
    if (!m_open || found == all.constEnd()) {
        return false;
    }
    (*found)(*this);
    return true;
}

/// The next of the sizes that one is offered
qreal WordEditor::stepSize(int by) const
{
    const qreal now = look().size > 0 ? look().size : m_base.size;
    const QList<qreal>& all = sizes();
    if (by > 0) {
        const auto next = std::upper_bound(all.begin(), all.end(), now + 0.01);
        return next == all.end() ? now : *next;
    }
    const auto next = std::lower_bound(all.begin(), all.end(), now - 0.01);
    return next == all.begin() ? now : *(next - 1);
}

const QList<qreal>& WordEditor::sizes()
{
    static const QList<qreal> all = {8, 10, 12, 14, 16, 18, 20, 24, 28, 32, 40, 48, 64, 80, 96};
    return all;
}

/// True if it was more than a letter.
bool WordEditor::key(QKeyEvent* event)
{
    const Qt::KeyboardModifiers with = realModifiers(event);
    if (event->key() == Qt::Key_Escape && with == Qt::NoModifier) {
        onDone();
        return true;
    }
    if (const QString name = actionOf(event); !name.isEmpty()) {
        return act(name);
    }
    if (event->matches(QKeySequence::Copy)) {
        copy();
        return true;
    }
    if (event->matches(QKeySequence::Cut)) {
        cut();
        return true;
    }
    if (event->matches(QKeySequence::Paste)) {
        paste(false);
        return true;
    }
    if (event->matches(QKeySequence::Undo)) {
        undo();
        return true;
    }
    if (event->matches(QKeySequence::Redo)) {
        redo();
        return true;
    }
    if (event->text() == QLatin1String("$") && endsFormula()) {
        return true;
    }
    switch (event->key()) {
    case Qt::Key_Left:
    case Qt::Key_Right:
        if (with == Qt::NoModifier && !hasSelection() && !m_formula) {
            // Into a formula beside the cursor
            const int at = m_input->cursorPosition();
            const QTextBlock block = m_input->doc()->findBlock(at);
            const bool back = (event->key() == Qt::Key_Left) != (block.textDirection() == Qt::RightToLeft);
            const int position = back ? at - 1 : at;
            if (position >= block.position() && position < block.position() + block.length() - 1) {
                QTextCursor c(m_input->doc());
                c.setPosition(position + 1);
                if (StyledText::isFormula(c.charFormat())) {
                    openFormula(position, back);
                    return true;
                }
            }
        }
        break;
    case Qt::Key_Delete:
        if (with == Qt::NoModifier && !hasSelection() && m_formula) {
            const Open open = openNow();
            if (m_input->cursorPosition() == open.to - open.edge()) {
                leaveFormula();
                return true;
            }
        }
        break;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (with == Qt::NoModifier) {
            newLine();
            return true;
        }
        break;
    case Qt::Key_Backspace:
        return with == Qt::NoModifier && backspace();
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        if ((with & ~Qt::ShiftModifier) == Qt::NoModifier) {
            const bool back = event->key() == Qt::Key_Backtab || (with & Qt::ShiftModifier);
            if (nextPlace(back)) {
                return true;
            }
            const QTextBlock block = m_input->doc()->findBlock(m_input->selectionStart());
            if (back || block.textList() || m_input->selectionStart() == block.position()) {
                indent(back ? -1 : 1);
                return true;
            }
            // Qt Quick would go on to the next control
            edit([this] {
                QTextCursor c(m_input->doc());
                c.setPosition(m_input->selectionStart());
                c.setPosition(m_input->selectionEnd(), QTextCursor::KeepAnchor);
                c.insertText(QStringLiteral("\t"));
                m_input->setCursorPosition(c.position());
            }, How::Write);
            return true;
        }
        break;
    default:
        break;
    }
    return false;
}

void WordEditor::newLine()
{
    finishComposing();
    if (m_formula) {
        leaveFormula();
        return;
    }
    edit([this] {
        QTextDocument& doc = *m_input->doc();
        QTextCursor c(&doc);
        c.setPosition(m_input->selectionStart());
        c.setPosition(m_input->selectionEnd(), QTextCursor::KeepAnchor);
        TextParagraph p = StyledText::paragraph(c.block());
        // Enter in an empty entry ends the list
        if (!c.hasSelection() && c.block().length() <= 1 && (p.list != TextParagraph::List::No || p.indent > 0)) {
            c.beginEditBlock();
            if (p.indent > 0) {
                --p.indent;
            } else {
                p.list = TextParagraph::List::No;
            }
            p.start = 1;
            p.done = false;
            setParagraph(c.block(), p);
            StyledText::joinLists(doc);
            c.endEditBlock();
            return;
        }
        if (!c.hasSelection()) {
            linkAddress(c.position());
        }
        TextPiece look = m_next && m_nextAt == c.position() ? *m_next : StyledText::look(c.charFormat());
        look.link.clear();
        c.beginEditBlock();
        c.removeSelectedText();
        const bool atEnd = c.atBlockEnd(), atStart = c.atBlockStart();
        c.insertBlock();
        const QTextBlock below = c.block();
        TextParagraph next = StyledText::paragraph(below);
        next.done = next.done && !atEnd;
        if (atEnd) {
            next.heading = 0;  // below a heading is text
        }
        if (atStart && !atEnd && p.heading > 0) {
            TextParagraph above = p;  // an empty line above a heading is none
            above.heading = 0;
            setParagraph(below.previous(), above);
        }
        if (!(next == StyledText::paragraph(below))) {
            setParagraph(below, next);
        }
        if (atEnd) {
            QTextCursor k(below);
            k.setBlockCharFormat(StyledText::charFormat(look, next.heading, m_base));
        }
        StyledText::joinLists(doc);
        c.endEditBlock();
        m_input->setCursorPosition(below.position());
        tidy(below.previous().position(), below.position());
    });
}

/// Behind a formula it opens it, and an empty one goes as a whole.
bool WordEditor::backspace()
{
    if (hasSelection()) {
        return false;
    }
    const int at = m_input->cursorPosition();
    if (const Open open = openNow(); open.number) {
        if (at > open.from + open.edge()) {
            return false;
        }
        if (open.piece.text.trimmed().isEmpty()) {
            leaveFormula();
        } else {
            leaveFormula(true);
        }
        return true;
    }
    if (backAtStart()) {
        return true;
    }
    QTextCursor c(m_input->doc());
    c.setPosition(at);
    if (!c.atBlockStart() && StyledText::isFormula(c.charFormat())) {
        openFormula(at - 1, true);
        return true;
    }
    // From the words below one, which can't join it
    if (c.atBlockStart() && c.block().length() > 1 && StyledText::hasOnlyFormula(c.block().previous())
        && !StyledText::hasOnlyFormula(c.block()) && c.block().previous().length() == 2) {
        openFormula(at - 2, true);
        return true;
    }
    return false;
}

/// Backspace at the start of a paragraph takes its list, its depth or its heading first.
bool WordEditor::backAtStart()
{
    const QTextBlock block = m_input->doc()->findBlock(m_input->cursorPosition());
    TextParagraph p = StyledText::paragraph(block);
    if (m_input->cursorPosition() != block.position()
        || (p.list == TextParagraph::List::No && p.indent == 0 && p.heading == 0)) {
        return false;
    }
    changeParagraphs([](TextParagraph& p, int) {
        if (p.list != TextParagraph::List::No) {
            p.list = TextParagraph::List::No;
            p.done = false;
            p.start = 1;
        } else if (p.indent > 0) {
            --p.indent;
        } else {
            p.heading = 0;
        }
    });
    return true;
}

// ============================================================================
// Looks
// ============================================================================

TextPiece WordEditor::look() const
{
    if (m_next && m_nextAt == m_input->cursorPosition() && !hasSelection()) {
        return *m_next;
    }
    QTextCursor c(m_input->doc());
    const int from = m_input->selectionStart();
    c.setPosition(hasSelection() ? from + 1 : from);
    return StyledText::look(c.charFormat());
}

TextParagraph WordEditor::paragraph() const
{
    return StyledText::paragraph(m_input->doc()->findBlock(m_input->selectionStart()));
}

void WordEditor::changeLook(const std::function<void(TextPiece&)>& change)
{
    if (m_plain) {
        return;
    }
    finishComposing();
    const Open open = openNow();
    if (!hasSelection() && !open.number) {
        TextPiece next = look();
        change(next);
        m_next = next;
        m_nextAt = m_input->cursorPosition();
        emit changed();
        return;
    }
    edit([&] {
        QTextDocument& doc = *m_input->doc();
        // A formula has one look
        const int first = anchor(), last = m_input->cursorPosition();
        const int from = open.number ? qMin(open.from, m_input->selectionStart()) : m_input->selectionStart();
        const int to = open.number ? qMax(open.to, m_input->selectionEnd()) : m_input->selectionEnd();
        struct Part { int from, to; QTextCharFormat format; };
        QList<Part> parts;
        for (QTextBlock block = doc.findBlock(from); block.isValid() && block.position() < to; block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const QTextFragment f = it.fragment();
                const int a = qMax(from, f.position()), b = qMin(to, f.position() + f.length());
                if (a < b) {
                    TextPiece look = StyledText::look(f.charFormat());
                    change(look);
                    parts.append({a, b, StyledText::dressed(f.charFormat(), look, StyledText::heading(block), m_base)});
                }
            }
        }
        QTextCursor c(&doc);
        c.beginEditBlock();
        for (const Part& part : std::as_const(parts)) {
            c.setPosition(part.from);
            c.setPosition(part.to, QTextCursor::KeepAnchor);
            c.setCharFormat(part.format);
        }
        c.endEditBlock();
        select(first, last);
    });
}

void WordEditor::setBold(bool on) { changeLook([on](TextPiece& p) { p.bold = on; }); }
void WordEditor::setItalic(bool on) { changeLook([on](TextPiece& p) { p.italic = on; }); }
void WordEditor::setUnderline(bool on) { if (isNote()) return; changeLook([on](TextPiece& p) { p.underline = on; }); }
void WordEditor::setStrike(bool on) { changeLook([on](TextPiece& p) { p.strike = on; }); }
void WordEditor::setFont(const QString& family) { if (isNote()) return; changeLook([&](TextPiece& p) { p.font = family; }); }
void WordEditor::setSize(qreal size)
{
    if (isNote()) {
        return;
    }
    changeLook([this, size](TextPiece& p) { p.size = qFuzzyCompare(size, m_base.size) ? 0.0 : size; });
}
void WordEditor::setColor(const QColor& color) { if (isNote()) return; changeLook([&](TextPiece& p) { p.color = color; }); }
void WordEditor::setBackground(const QColor& color) { if (isNote()) return; changeLook([&](TextPiece& p) { p.background = color; }); }

void WordEditor::removeLook()
{
    changeLook([](TextPiece& p) {
        TextPiece plain;
        plain.text = p.text;
        plain.link = p.link;
        plain.formula = p.formula;
        plain.other = p.other;
        p = plain;
    });
}

void WordEditor::setLink(const QString& link)
{
    if (!hasSelection()) {
        const auto [from, to] = linkRange();
        if (to > from) {
            m_input->select(from, to);
        } else {
            selectWordAt(m_input->cursorPosition());
        }
    }
    if (hasSelection()) {
        changeLook([&](TextPiece& p) { p.link = link; });
    } else if (!link.isEmpty()) {
        TextPiece piece = look();
        piece.text = link;
        piece.link = link;
        TextParagraph p;
        p.pieces.append(piece);
        insert(StyledText({p}));
    }
}

/// Of the link that the cursor is in
std::pair<int, int> WordEditor::linkRange() const
{
    const int at = m_input->cursorPosition();
    const QTextBlock block = m_input->doc()->findBlock(at);
    int from = -1, to = -1;
    QString link;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment f = it.fragment();
        const QString href = f.charFormat().anchorHref();
        if (href.isEmpty() || href != link) {
            if (from >= 0 && to >= at) {
                break;
            }
            link = href;
            from = href.isEmpty() ? -1 : f.position();
        }
        to = f.position() + f.length();
        if (from > at) {
            return {0, 0};
        }
    }
    return from >= 0 && from <= at && at <= to ? std::pair(from, to) : std::pair(0, 0);
}

QString WordEditor::linkText() const
{
    const auto [from, to] = linkRange();
    QTextCursor c(m_input->doc());
    c.setPosition(from);
    c.setPosition(to, QTextCursor::KeepAnchor);
    return c.selectedText();
}

// ----- Paragraphs -----

/// Format, list and letters of @p block
void WordEditor::setParagraph(const QTextBlock& block, const TextParagraph& paragraph)
{
    TextParagraph p = paragraph;
    TextPiece words;
    words.text = block.text();
    p.pieces = {words};  // for the direction
    QTextCursor c(block);
    QTextBlockFormat f = StyledText::blockFormat(p, m_base);
    if (const QTextList* list = block.textList()) {
        f.setObjectIndex(list->objectIndex());
    }
    const TextPiece look = StyledText::look(c.blockCharFormat());
    c.setBlockFormat(f);
    c.setBlockCharFormat(StyledText::charFormat(look, p.heading, m_base));
    StyledText::setList(block, p);
    tidy(block.position(), block.position());
}

void WordEditor::changeParagraphs(const std::function<void(TextParagraph&, int)>& change)
{
    if (m_plain) {
        return;
    }
    finishComposing();
    const std::optional<TextPiece> next = m_next;
    edit([&] {
        QTextDocument& doc = *m_input->doc();
        const int from = m_input->selectionStart(), to = m_input->selectionEnd();
        QTextCursor c(&doc);
        c.beginEditBlock();
        int index = 0;
        for (QTextBlock block = doc.findBlock(from); block.isValid() && block.position() <= to; block = block.next()) {
            if (index > 0 && block.position() == to) {
                break;  // the selection ends before its first letter
            }
            const TextParagraph was = StyledText::paragraph(block);
            TextParagraph p = was;
            change(p, index++);
            if (!(p == was)) {
                setParagraph(block, p);
            }
        }
        StyledText::joinLists(doc);
        c.endEditBlock();
    });
    if (next && m_nextAt == m_input->cursorPosition()) {
        m_next = next;
        emit changed();
    }
}

void WordEditor::setHeading(int level)
{
    changeParagraphs([level](TextParagraph& p, int) { p.heading = level; });
}

void WordEditor::setList(TextParagraph::List list)
{
    const TextParagraph::List now = paragraph().list == list ? TextParagraph::List::No : list;
    changeParagraphs([now](TextParagraph& p, int) {
        p.list = now;
        p.start = 1;
        p.done = p.done && now == TextParagraph::List::Boxes;
    });
}

TextAlignment WordEditor::align() const
{
    const QTextBlock block = m_input->doc()->findBlock(m_input->selectionStart());
    return StyledText::paragraph(block).align.value_or(StyledText::usualAlign(block, m_base));
}

void WordEditor::setAlign(TextAlignment align)
{
    if (isNote()) {
        return;
    }
    QTextDocument& doc = *m_input->doc();
    changeParagraphs([&, align](TextParagraph& p, int index) {
        const QTextBlock block = doc.findBlockByNumber(doc.findBlock(m_input->selectionStart()).blockNumber() + index);
        p.align = align == StyledText::usualAlign(block, m_base) ? std::nullopt : std::optional(align);
    });
}

void WordEditor::indent(int by)
{
    changeParagraphs([by](TextParagraph& p, int) { p.indent = qBound(0, p.indent + by, StyledText::kDeepest); });
}

// ============================================================================
// Copy and paste
// ============================================================================

bool WordEditor::hasSelection() const { return m_input->selectionStart() != m_input->selectionEnd(); }

QString WordEditor::selectedText() const
{
    return hasSelection() ? StyledText::of(*m_input->doc(), m_input->selectionStart(), m_input->selectionEnd()).toPlain()
                          : QString();
}

QMimeData* WordEditor::mimeOf(const StyledText& text)
{
    auto* data = new QMimeData;
    data->setData(QLatin1String(kMime), QJsonDocument(text.toJson(QString())).toJson(QJsonDocument::Compact));
    data->setText(text.toPlain());
    QTextDocument document;
    text.changed([](TextPiece& p) {
        if (p.formula != TextPiece::Formula::No) {
            p.text = StyledText::dollars(p.formula) + p.text + StyledText::dollars(p.formula);
            p.formula = TextPiece::Formula::No;
        }
    }).fill(document, TextBase());
    data->setHtml(document.toHtml());
    return data;
}

StyledText WordEditor::fromMime(const QMimeData* data, bool plain)
{
    if (!data) {
        return {};
    }
    if (!plain && data->hasFormat(QLatin1String(kMime))) {
        const QJsonObject json = QJsonDocument::fromJson(data->data(QLatin1String(kMime))).object();
        if (const StyledText text = StyledText::fromJson(json, QString()); !text.isNull()) {
            return text;
        }
    }
    if (!plain && data->hasHtml()) {
        QuietDocument document;
        document.setHtml(data->html());
        if (const StyledText text = StyledText::ofForeign(document, true); !text.isEmpty()) {
            return text;
        }
    }
    if (!data->hasText()) {
        return {};
    }
    // Written in LaTeX somewhere else. "$HOME:$PATH" isn't.
    static const QRegularExpression latex(QStringLiteral("\\$[^$]*(?:\\\\[a-zA-Z{]|\\^|_\\{)|\\$\\$[^$]+\\$\\$"));
    if (!plain && latex.match(data->text()).hasMatch()) {
        QStringList formulas;
        const QString rest = StyledText::withoutFormulas(data->text(), formulas);
        return StyledText::fromPlain(rest).withFormulas(formulas);
    }
    return StyledText::fromPlain(data->text());
}

void WordEditor::copy()
{
    if (hasSelection()) {
        QGuiApplication::clipboard()->setMimeData(
            mimeOf(StyledText::of(*m_input->doc(), m_input->selectionStart(), m_input->selectionEnd())));
    }
}

void WordEditor::cut()
{
    if (hasSelection()) {
        copy();
        edit([this] {
            const int at = m_input->selectionStart();
            QTextCursor c(m_input->doc());
            c.setPosition(at);
            c.setPosition(m_input->selectionEnd(), QTextCursor::KeepAnchor);
            c.beginEditBlock();
            c.removeSelectedText();
            c.endEditBlock();
            tidy(at, at);
        });
    }
}

void WordEditor::paste(bool plain)
{
    const QMimeData* clip = QGuiApplication::clipboard()->mimeData();
    const StyledText text = fromMime(clip, plain || m_plain);
    // A copied file comes with its name as text
    if ((text.isNull() || (clip && clip->hasUrls())) && !isNote() && !m_formula && ObjectSelectController::hasPictures(clip)) {
        // Not in the text, but beside it
        CanvasItem* const canvas = m_canvas;
        onDone();
        canvas->viewport().pasteSystemImage();
        return;
    }
    insert(text);
}

void WordEditor::insert(const StyledText& given)
{
    if (given.isNull()) {
        return;
    }
    finishComposing();
    if (m_formula) {
        insertLatex(given.toPlain().remove(QLatin1Char('$')).simplified().replace(QLatin1Char('|'), QLatin1String("\\vert ")));
        return;
    }
    const StyledText text = m_plain ? StyledText::fromPlain(given.toPlain()) : isNote() ? onlyMarkdown(given) : given;
    edit([&] {
        QTextCursor c(m_input->doc());
        c.setPosition(m_input->selectionStart());
        c.setPosition(m_input->selectionEnd(), QTextCursor::KeepAnchor);
        const int from = c.selectionStart();
        text.insert(c, m_base);
        m_input->setCursorPosition(c.position());
        tidy(from, c.position());
        giveOwnLine(m_input->doc()->findBlock(c.position()));
        giveOwnLine(m_input->doc()->findBlock(from));
    });
}

void WordEditor::selectAll() { m_input->selectAll(); }
bool WordEditor::canUndo() const { return m_open && !m_undo.isEmpty(); }
bool WordEditor::canRedo() const { return m_open && !m_redo.isEmpty(); }
void WordEditor::undo() { goTo(m_undo, m_redo); }
void WordEditor::redo() { goTo(m_redo, m_undo); }

void WordEditor::showMenu(const QPoint& globalPos)
{
    const auto tr = [](const char* name) {
        return QCoreApplication::translate("QWidgetTextControl", name).remove(QLatin1Char('&'));
    };
    const QMimeData* clip = QGuiApplication::clipboard()->mimeData();
    const bool pastes = clip && (clip->hasText() || clip->hasHtml() || clip->hasFormat(QLatin1String(kMime)));
    CanvasMenu menu;
    const auto add = [&](const QString& name, bool enabled, void (*run)(WordEditor&)) {
        menu.add(name, [this, run] {
            run(*this);
            takeFocus();
        }, enabled);
    };
    add(tr("&Undo"), canUndo(), [](WordEditor& e) { e.undo(); });
    add(tr("&Redo"), canRedo(), [](WordEditor& e) { e.redo(); });
    menu.addSeparator();
    add(tr("Cu&t"), hasSelection(), [](WordEditor& e) { e.cut(); });
    add(tr("&Copy"), hasSelection(), [](WordEditor& e) { e.copy(); });
    add(tr("&Paste"), pastes, [](WordEditor& e) { e.paste(false); });
    if (!m_plain) {
        add(WordEditor::tr("Paste only the words"), pastes, [](WordEditor& e) { e.paste(true); });
    }
    menu.addSeparator();
    add(tr("Select All"), m_input->length() > 0, [](WordEditor& e) { e.selectAll(); });
    m_canvas->showMenu(menu, globalPos, m_base.color.lightness() > 150);
}

// ============================================================================
// Fingers
// ============================================================================

void WordEditor::tap(const QPointF& scenePos)
{
    const QPointF at = m_input->mapFromScene(scenePos);
    finishComposing();
    if (const QTextBlock box = m_input->doc()->documentLayout()->blockWithMarkerAt(at); box.isValid()) {
        edit([&] {
            TextParagraph p = StyledText::paragraph(box);
            p.done = !p.done;
            QTextCursor c(box);
            c.beginEditBlock();
            QTextBlockFormat f = box.blockFormat();
            f.setMarker(p.done ? QTextBlockFormat::MarkerType::Checked : QTextBlockFormat::MarkerType::Unchecked);
            c.setBlockFormat(f);
            c.endEditBlock();
        });
        return;
    }
    const qint64 now = InputSystem::nowMs();
    const bool twice = now - m_lastTapMs < kTwiceMs && QLineF(scenePos, m_lastTap).length() < kTwicePx;
    m_lastTap = scenePos;
    m_lastTapMs = twice ? 0 : now;
    const int position = m_input->positionAt(at.x(), at.y());
    press(at);
    takeFocus();
    if (!m_pressed.isNull()) {
        m_input->deselect();
        release();
    } else if (twice) {
        selectWordAt(position);
    } else {
        m_input->setCursorPosition(position);
    }
    QGuiApplication::inputMethod()->show();
    PlatformServices::instance().showKeyboard();
}

void WordEditor::hold(const QPointF& scenePos)
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    Q_UNUSED(scenePos);  // the system does, with its handles and its menu
#else
    const QPointF at = m_input->mapFromScene(scenePos);
    takeFocus();
    selectWordAt(m_input->positionAt(at.x(), at.y()));
    showMenu(m_canvas->window()->mapToGlobal(scenePos + QPointF(0, 24)).toPoint());
#endif
}

void WordEditor::selectWordAt(int position)
{
    QTextCursor c(m_input->doc());
    c.setPosition(position);
    c.select(QTextCursor::WordUnderCursor);
    if (c.hasSelection()) {
        m_input->select(c.selectionStart(), c.selectionEnd());
    } else {
        m_input->setCursorPosition(position);
    }
}
