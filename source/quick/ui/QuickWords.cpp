// ============================================================================
// QuickWords - Implementation
// ============================================================================

#include "QuickWords.h"

#include "FormFactor.h"
#include "Talk.h"
#include "../CanvasItem.h"
#include "../WordEditor.h"
#include "../../app/AppState.h"
#include "../../app/Settings.h"
#include "../../app/ToolState.h"
#include "../../core/Document.h"
#include "../../core/DocumentViewport.h"
#include "../../core/Page.h"
#include "../../core/ShortcutManager.h"
#include "../../objects/TextBoxObject.h"
#include "../../text/HandFonts.h"

#include <QClipboard>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QMimeData>
#include <QQuickWindow>
#include <QUrl>

#include <cmath>

namespace {

constexpr int kGlideMs = 200;
/// Below this many pixels text is hard to read while one writes it.
constexpr qreal kReadable = 15.0;
constexpr qreal kMargin = 12.0;
/// Moving by a line at a time needs no animation.
constexpr qreal kAtOnce = 40.0;

constexpr const char* kLists[] = {"", "points", "numbers", "boxes"};
constexpr const char* kAligns[] = {"left", "center", "right"};

QString nameOf(const QColor& color)
{
    return color.isValid() && color.alpha() > 0 ? color.name(QColor::HexRgb) : QString();
}

QVariantMap mapOf(const TextPiece& piece, const TextParagraph& paragraph, const TextBase& base)
{
    return {{QStringLiteral("bold"), piece.bold},
            {QStringLiteral("italic"), piece.italic},
            {QStringLiteral("underline"), piece.underline},
            {QStringLiteral("strike"), piece.strike},
            {QStringLiteral("link"), piece.link},
            {QStringLiteral("heading"), paragraph.heading},
            {QStringLiteral("list"), QLatin1String(kLists[int(paragraph.list)])},
            {QStringLiteral("align"), QLatin1String(kAligns[int(paragraph.align.value_or(base.align))])},
            {QStringLiteral("font"), piece.font.isEmpty() ? base.font : piece.font},
            {QStringLiteral("size"), piece.size > 0 ? piece.size : base.size},
            {QStringLiteral("color"), nameOf(piece.color.isValid() ? piece.color : base.color)},
            {QStringLiteral("ownColor"), piece.color.isValid()},
            {QStringLiteral("background"), nameOf(piece.background)}};
}

} // namespace

QuickWords::QuickWords(AppState* app, FormFactor* form, Talk* talk, QObject* parent)
    : QObject(parent)
    , m_app(app)
    , m_form(form)
    , m_talk(talk)
{
    m_glide.setStartValue(0.0);
    m_glide.setEndValue(1.0);
    m_glide.setDuration(kGlideMs);
    m_glide.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_glide, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        if (!m_canvas) {
            return;
        }
        const qreal at = value.toReal();
        DocumentViewport& view = m_canvas->viewport();
        const qreal zoom = m_fromZoom + (m_toZoom - m_fromZoom) * at;
        if (!qFuzzyCompare(zoom, view.zoomLevel())) {
            view.setZoomLevel(zoom);
        }
        view.setPanOffset(m_fromPan + (m_toPan - m_fromPan) * at);
    });
    connect(m_form, &FormFactor::keyboardChanged, this, [this] { lookForLine(); });
    app->follow(&DocumentViewport::objectSelectionChanged, this, [this] { emit lookChanged(); });
    app->follow(&DocumentViewport::textBoxLayoutCommitted, this, [this] { emit lookChanged(); });
    app->follow(&DocumentViewport::lookChanged, this, [this] { emit lookChanged(); });
}

DocumentViewport* QuickWords::view() const { return m_app->view(); }

void QuickWords::add(CanvasItem* canvas)
{
    connect(canvas, &CanvasItem::wordsOpened, this, [this, canvas] {
        WordEditor& editor = canvas->words();
        if (editor.isOpen()) {
            m_canvas = canvas;
            m_editor = &editor;
            connect(&editor, &WordEditor::changed, this, &QuickWords::follow, Qt::UniqueConnection);
            connect(&editor, &WordEditor::caretMoved, this, &QuickWords::moved, Qt::UniqueConnection);
            m_before = {};
            if (!editor.isNote()) {  // its card sees to that itself
                comeCloser();
            }
        } else if (m_editor == &editor) {
            disconnect(&editor, nullptr, this, nullptr);
            m_editor = nullptr;
            goBack();
        }
        emit onChanged();
        emit lookChanged();
        emit moved();
    });
    // A finger or the pen on the page: the user moves it now
    connect(canvas, &CanvasItem::pressed, this, [this, canvas] {
        if (canvas == m_canvas) {
            m_glide.stop();
        }
    });
}

void QuickWords::follow()
{
    emit lookChanged();
    lookForLine();
}

bool QuickWords::isPlain() const { return m_editor && m_editor->isPlain(); }
bool QuickWords::isNote() const { return m_editor && m_editor->isNote(); }
QRectF QuickWords::caret() const { return m_editor ? m_editor->caret() : QRectF(); }
QRectF QuickWords::box() const { return m_editor ? m_editor->box() : QRectF(); }
void QuickWords::done()
{
    if (m_editor) {
        m_editor->onDone();
    }
}

void QuickWords::run(const QString& what)
{
    if (!m_editor || m_editor->act(what)) {
        return;
    }
    if (what == QLatin1String("copy")) {
        m_editor->copy();
    } else if (what == QLatin1String("cut")) {
        m_editor->cut();
    } else if (what == QLatin1String("paste")) {
        m_editor->paste(false);
    } else if (what == QLatin1String("all")) {
        m_editor->selectAll();
    } else if (what == QLatin1String("redo")) {
        m_editor->redo();
    }
}

void QuickWords::write(const QString& latex)
{
    if (m_editor) {
        m_editor->insertLatex(latex);
    }
}

void QuickWords::nextPlace()
{
    if (m_editor) {
        m_editor->goToPlace();
    }
}

void QuickWords::registerActions()
{
    const struct { const char* id; const char* keys; QString name; } actions[] = {
        {"bold", "Ctrl+B", tr("Bold")},
        {"italic", "Ctrl+I", tr("Italic")},
        {"underline", "Ctrl+U", tr("Underlined")},
        {"strike", "Ctrl+Shift+X", tr("Struck Through")},
        {"plain", "Ctrl+\\", tr("Clear Formatting")},
        {"paste_plain", "Ctrl+Shift+V", tr("Paste Only the Words")},
        {"no_heading", "Ctrl+Alt+0", tr("No Heading")},
        {"heading_1", "Ctrl+Alt+1", tr("Heading 1")},
        {"heading_2", "Ctrl+Alt+2", tr("Heading 2")},
        {"heading_3", "Ctrl+Alt+3", tr("Heading 3")},
        {"numbers", "Ctrl+Shift+7", tr("Numbers")},
        {"points", "Ctrl+Shift+8", tr("Points")},
        {"boxes", "Ctrl+Shift+9", tr("Boxes to Tick")},
        {"deeper", "Ctrl+]", tr("Deeper")},
        {"less_deep", "Ctrl+[", tr("Less Deep")},
        {"left", "Ctrl+Shift+L", tr("Left")},
        {"center", "Ctrl+Shift+E", tr("Centred")},
        {"right", "Ctrl+Shift+R", tr("Right")},
        {"larger", "Ctrl+Shift+.", tr("Larger")},
        {"smaller", "Ctrl+Shift+,", tr("Smaller")},
        {"formula", "Ctrl+M", tr("Formula")},
        {"formula_own", "Ctrl+Shift+M", tr("Formula on a Line of Its Own")},
        {"done", "Ctrl+Return", tr("Done")},
    };
    for (const auto& action : actions) {
        ShortcutManager::instance()->registerAction(QLatin1String("text.") + QLatin1String(action.id), QLatin1String(action.keys),
                                                    action.name, tr("Writing Text"), ShortcutManager::Scope::Typing);
    }
}

// ============================================================================
// The line one writes in can be seen
// ============================================================================

void QuickWords::setUpper(qreal y)
{
    if (m_upper != y) {
        m_upper = y;
        emit roomChanged();
        lookForLine();
    }
}

void QuickWords::setLower(qreal y)
{
    if (m_lower != y) {
        m_lower = y;
        emit roomChanged();
        lookForLine();
    }
}

void QuickWords::glideTo(qreal zoom, const QPointF& pan)
{
    const DocumentViewport& view = m_canvas->viewport();
    m_fromZoom = view.zoomLevel();
    m_fromPan = view.panOffset();
    m_toZoom = zoom;
    m_toPan = pan;
    m_put = pan;
    m_glide.stop();
    m_glide.start();
}

void QuickWords::lookForLine()
{
    if (!m_editor || !m_editor->isOpen() || m_editor->isNote() || !m_canvas || !m_canvas->window() || m_lower <= m_upper) {
        return;
    }
    // While it glides, what counts is where it goes to
    const bool glides = m_glide.state() == QAbstractAnimation::Running;
    const DocumentViewport& view = m_canvas->viewport();
    const qreal zoom = glides ? m_toZoom : view.zoomLevel();
    const QPointF pan = glides ? m_toPan : view.panOffset();
    const DocumentViewport::ShownView shown{m_canvas->shownZoom(), m_canvas->shownPan()};
    const QPointF origin = m_canvas->mapToScene(QPointF());
    const QRectF seen = m_editor->caret().translated(-origin);
    const QRectF caret(((seen.topLeft() / shown.zoom) + shown.pan - pan) * zoom + origin, seen.size() * zoom / shown.zoom);

    const qreal low = qMin(m_lower, origin.y() + m_canvas->height()) - kMargin, high = m_upper + kMargin;
    QPointF by;
    if (caret.bottom() > low) {
        by.setY(caret.bottom() - low);
    }
    if (caret.top() - by.y() < high) {
        by.setY(caret.top() - high);
    }
    const qreal left = origin.x() + kMargin, right = origin.x() + m_canvas->width() - kMargin;
    if (caret.right() > right) {
        by.setX(caret.right() - right);
    } else if (caret.left() < left) {
        by.setX(caret.left() - left);
    }
    if (by.manhattanLength() < 1.0) {
        return;
    }
    if (!glides && (pan - m_put).manhattanLength() > 1.0 && qFuzzyCompare(m_before.zoom, m_before.closer)) {
        m_before = {};  // the user has gone elsewhere meanwhile
    }
    const QPointF to = pan + by / zoom;
    if (glides || by.manhattanLength() > kAtOnce) {
        glideTo(zoom, to);
    } else {
        m_canvas->viewport().setPanOffset(to);
        m_put = to;
    }
}

/// On a phone a whole page fits the screen, but nobody can read what they write on it.
void QuickWords::comeCloser()
{
    const DocumentViewport& view = m_canvas->viewport();
    m_before = {view.zoomLevel(), view.panOffset(), view.zoomLevel(), int(view.pageFit())};
    m_put = view.panOffset();
    if (view.zoomLocked() || !m_form->isNarrow() || !m_editor) {
        return;
    }
    const QRectF box = m_editor->box().translated(-m_canvas->mapToScene(QPointF()));
    const qreal zoom = view.zoomLevel();
    const qreal readable = kReadable / qMax(4.0, m_editor->base().size);
    if (box.isEmpty() || zoom >= readable * 0.95) {
        return;
    }
    // As far as the box fits, but at least so far that it can be read
    const qreal fits = zoom * (m_canvas->width() - 2 * kMargin) / box.width();
    const qreal closer = qMax(readable, qMin(fits, 1.4 * readable));
    m_before = {zoom, view.panOffset(), closer, int(view.pageFit())};
    const QPointF corner = view.panOffset() + box.topLeft() / zoom;
    glideTo(closer, QPointF(corner.x() - kMargin / closer, corner.y() - box.top() / closer));
    lookForLine();
}

void QuickWords::goBack()
{
    const Before before = std::exchange(m_before, {});
    if (before.zoom <= 0 || !m_canvas) {
        return;
    }
    const bool glides = m_glide.state() == QAbstractAnimation::Running;
    if (!qFuzzyCompare(glides ? m_toZoom : m_canvas->viewport().zoomLevel(), before.closer)) {
        return;  // the user has chosen another one meanwhile
    }
    const DocumentViewport& view = m_canvas->viewport();
    const bool closer = !qFuzzyCompare(before.zoom, before.closer);
    if (!closer && (m_put == before.pan || (!glides && (view.panOffset() - m_put).manhattanLength() > 1.0))) {
        return;  // it is where it was, or where the user has moved it
    }
    // Where it was; but a text that went on far below stays in view
    const QSizeF size = QSizeF(m_canvas->width(), m_canvas->height()) / before.zoom;
    QPointF pan = before.pan;
    const qreal line = view.panOffset().y() + 0.5 * m_canvas->height() / before.closer;
    if (line < pan.y() || line > pan.y() + size.height()) {
        if (!closer) {
            return;
        }
        pan.setY(line - size.height() / 2);
    }
    glideTo(before.zoom, pan);
}

// ============================================================================
// Looks
// ============================================================================

const TextBoxObject* QuickWords::selectedBox() const
{
    if (!view() || view()->selectedObjects().size() != 1) {
        return nullptr;
    }
    return view()->selectedObjects().first()->type() == QLatin1String("textbox")
        ? static_cast<const TextBoxObject*>(view()->selectedObjects().first()) : nullptr;
}

/// The colour for new text is kept like those of the pens.
QColor QuickWords::seen(const QColor& color) const
{
    return view() && color.isValid() ? ToolState::instance().seen(Kit::Pen, color, view()->look().dark) : color;
}

QVariantMap QuickWords::lookOf(const QString& of) const
{
    if (of == QLatin1String("typing")) {
        if (!m_editor) {
            return mapOf({}, {}, {});
        }
        QVariantMap map = mapOf(m_editor->look(), m_editor->paragraph(), m_editor->base());
        map.insert(QStringLiteral("align"), QLatin1String(kAligns[int(m_editor->align())]));
        map.insert(QStringLiteral("marked"), m_editor->hasSelection());
        map.insert(QStringLiteral("formula"), m_editor->inFormula());
        map.insert(QStringLiteral("latex"), m_editor->latex());
        map.insert(QStringLiteral("own"), m_editor->isFormulaOwn());
        map.insert(QStringLiteral("place"), m_editor->hasPlace());
        return map;
    }
    if (of == QLatin1String("box")) {
        const TextBoxObject* box = selectedBox();
        if (!box) {
            return {};
        }
        const PaperLook look = view()->lookOfObject(box);
        TextBase base = box->textBase();
        base.color = look.stored(base.color);  // the same the other way round
        QVariantMap map = mapOf({}, {}, base);
        map.insert(QStringLiteral("background"), nameOf(look.turned ? DarkPaper::turned(box->backgroundColor) : box->backgroundColor));
        map.insert(QStringLiteral("opacity"), box->backgroundColor.alphaF());
        map.insert(QStringLiteral("border"), box->showBorder);
        return map;
    }
    TextBase base;
    base.font = Settings::get(Option::textFont);
    base.size = view() ? view()->newTextSize() : Settings::get(Option::textSize);
    base.color = seen(QColor(Settings::get(Option::textColor)));
    QVariantMap map = mapOf({}, {}, base);
    map.insert(QStringLiteral("lines"), Settings::get(Option::textOnLines));
    return map;
}

void QuickWords::change(const QString& of, const QString& what, const QVariant& value)
{
    const QString text = value.toString();
    const auto is = [&what](const char* name) { return what == QLatin1String(name); };
    if (of == QLatin1String("typing")) {
        if (!m_editor) {
            return;
        }
        const auto index = [&text](const auto& names) {
            int i = int(std::size(names)) - 1;
            while (i > 0 && text != QLatin1String(names[i])) {
                --i;
            }
            return i;
        };
        if (is("font")) {
            m_editor->setFont(text == m_editor->base().font ? QString() : text);
        } else if (is("size")) {
            m_editor->setSize(value.toReal());
        } else if (is("color")) {
            m_editor->setColor(QColor(text));
        } else if (is("background")) {
            m_editor->setBackground(QColor(text));
        } else if (is("link")) {
            m_editor->setLink(text);
        } else if (is("heading")) {
            m_editor->setHeading(value.toInt());
        } else if (is("list")) {
            m_editor->setList(TextParagraph::List(index(kLists)));
        } else if (is("align")) {
            m_editor->setAlign(TextAlignment(index(kAligns)));
        }
        return;
    }
    if (of == QLatin1String("box")) {
        const TextBoxObject* box = selectedBox();
        if (!box) {
            return;
        }
        if (is("font")) {
            view()->changeSelectedTextBox(TextBoxFormatChange::FontFamily, text);
        } else if (is("size")) {
            view()->changeSelectedTextBox(TextBoxFormatChange::FontSize, value);
        } else if (is("color")) {
            const PaperLook look = view()->lookOfObject(box);
            const QColor ink = QColor(text).isValid() ? look.stored(QColor(text))
                : look.dark && !look.turned ? QColor(0xe8, 0xea, 0xed) : QColor(0x23, 0x26, 0x29);
            view()->changeSelectedTextBox(TextBoxFormatChange::FontColor, ink);
        } else if (is("align")) {
            view()->changeSelectedTextBox(TextBoxFormatChange::Alignment,
                                          text == QLatin1String("center") ? 1 : text == QLatin1String("right") ? 2 : 0);
        } else if (is("background")) {
            QColor color(text);
            if (!color.isValid()) {
                color = QColor(255, 255, 255, 0);
            } else {
                color = view()->lookOfObject(box).stored(color);
                color.setAlpha(box->backgroundColor.alpha() > 0 ? box->backgroundColor.alpha() : 255);
            }
            view()->changeSelectedTextBox(TextBoxFormatChange::BackgroundColor, color);
        } else if (is("opacity")) {
            view()->changeSelectedTextBox(TextBoxFormatChange::BackgroundOpacity, qRound(255 * value.toReal()));
        } else if (is("border")) {
            view()->changeSelectedTextBox(TextBoxFormatChange::Border, value);
        }
        emit lookChanged();
        return;
    }
    if (is("font")) {
        Settings::set(Option::textFont, text);
    } else if (is("size")) {
        Settings::set(Option::textSize, value.toDouble());
    } else if (is("lines")) {
        Settings::set(Option::textOnLines, value.toBool());
        Settings::remove(Option::textSize);  // the one that fits
    } else if (is("color")) {
        const QColor color(text);
        Settings::set(Option::textColor, color.isValid() ? seen(color).name() : text);
    }
    emit lookChanged();
}

QStringList QuickWords::fonts() const
{
    QStringList all;
    HandFonts::load();
    for (const QString& family : QFontDatabase::families()) {
        if (!QFontDatabase::isPrivateFamily(family)) {
            all.append(family);
        }
    }
    return all;
}

QVariantList QuickWords::handFonts() const
{
    QVariantList all;
    for (const QString& family : HandFonts::own()) {
        if (family != HandFonts::family()) {
            all.append(QVariant(QVariantList{family, family}));
        }
    }
    if (!all.isEmpty()) {
        all.prepend(QVariant(QVariantList{QString(), HandFonts::family()}));
    }
    return all;
}

QVariantList QuickWords::sizes() const
{
    QVariantList all;
    for (const qreal size : WordEditor::sizes()) {
        all.append(size);
    }
    return all;
}

// ============================================================================
// Links
// ============================================================================

void QuickWords::askForLink()
{
    if (!m_editor || !view()) {
        return;
    }
    const Document* notebook = m_app->notebook();
    const QString now = m_editor->look().link;
    const bool pages = !notebook->isEdgeless();
    QString shown = now;
    if (pages && now.startsWith(QLatin1String("speedynote:page/"))) {
        const int page = notebook->pageIndexByUuid(QUrl(now).path().mid(5));
        shown = page >= 0 ? QString::number(page + 1) : QString();
    }
    m_talk->askForText(tr("Link"),
                       pages ? tr("An address, or the number of a page in this notebook. Empty: no link.")
                             : tr("An address. Empty: no link."),
                       shown, [this, now, shown, editor = m_editor, notebook](int button, const QString& answer) {
        const QString text = answer.trimmed();
        if (button < 0 || !editor || !editor->isOpen() || m_app->notebook() != notebook || text == shown) {
            return;
        }
        QString link = text;
        bool number = false;
        const int page = text.toInt(&number);
        if (number && !notebook->isEdgeless()) {
            if (page < 1 || page > notebook->pageCount()) {
                m_talk->say(tr("There is no page %1.").arg(page));
                return;
            }
            link = QStringLiteral("speedynote:page/") + notebook->pageUuidAt(page - 1);
        } else if (!text.isEmpty() && !text.contains(QLatin1Char(':'))) {
            link = (text.contains(QLatin1Char('@')) ? QStringLiteral("mailto:") : QStringLiteral("https://")) + text;
        }
        editor->setLink(link);
    });
}

void QuickWords::copyPlace()
{
    if (!view() || !view()->hasSelectedObjects()) {
        return;
    }
    const QString link = view()->linkToSelection();
    if (!link.isEmpty()) {
        QGuiApplication::clipboard()->setText(link);
        m_talk->say(tr("Copied. Paste it into a text, or as its link."));
    }
}
