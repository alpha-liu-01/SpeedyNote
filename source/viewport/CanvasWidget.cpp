// ============================================================================
// CanvasWidget - Implementation
// ============================================================================

#include "CanvasWidget.h"

#include "CanvasSurface.h"
#include "../core/DocumentViewport.h"
#include "../ui/MenuPopup.h"
#include "../ui/ThemeColors.h"
#include "../ui/panels/InlineTextBoxEditor.h"
#include "../ui/panels/LinkObjectBar.h"
#include "../ui/panels/TextBoxFormatBar.h"
#include "../../markdown/qmarkdowntextedit.h"

#include <QApplication>
#include <QCoreApplication>
#include <QFileDialog>
#include <QInputDialog>
#include <QMenu>
#include <QPaintEvent>
#include <QPainter>
#include <QTextCursor>
#include <QToolTip>

static_assert(CanvasLinkBar::kSlots == LinkObjectBar::NUM_SLOTS);

namespace {

/// Translated together with the canvas, from before the hosts existed.
QString text(const char* source)
{
    return QCoreApplication::translate("DocumentViewport", source);
}

/// What the three things on the canvas have in common.
template <typename Interface, typename Widget>
class OnCanvas : public Interface {
public:
    explicit OnCanvas(QWidget* parent) : m_widget(new Widget(parent)) { m_widget->hide(); }

    void place(const QRect& rect) override
    {
        m_widget->setGeometry(rect);
        m_widget->raise();
    }
    void setShown(bool shown) override { m_widget->setVisible(shown); }
    bool isShown() const override { return !m_widget->isHidden(); }

    Widget* widget() const { return m_widget; }

protected:
    Widget* m_widget;  ///< A child of the CanvasWidget
};

template <typename Interface, typename Widget>
class Bar : public OnCanvas<Interface, Widget> {
public:
    using OnCanvas<Interface, Widget>::OnCanvas;

    QSize wantedSize() const override { return this->m_widget->sizeHint(); }
    void setDarkMode(bool dark) override { this->m_widget->setDarkMode(dark); }
    void closePopups(bool acceptPreview) override { this->m_widget->closePopups(acceptPreview); }
    bool hasFocus() const override { return this->m_widget->controlHasFocus(); }
};

} // namespace

// ============================================================================
// On top of the canvas
// ============================================================================

class CanvasWidget::Editor final : public OnCanvas<CanvasTextEditor, InlineTextBoxEditor> {
public:
    explicit Editor(QWidget* parent) : OnCanvas(parent)
    {
        QObject::connect(m_widget, &InlineTextBoxEditor::sourceChanged, m_widget,
                         [this](const QString& text) { onTextChanged(text); });
        QObject::connect(m_widget, &InlineTextBoxEditor::commitRequested, m_widget,
                         [this] { onCommit(); });
        QObject::connect(m_widget, &InlineTextBoxEditor::cancelRequested, m_widget,
                         [this] { onCancel(); });
    }

    void configure(const TextBoxState& state, qreal zoom, bool darkMode) override
    {
        m_widget->configure(state, zoom, darkMode);
    }

    void setText(const QString& text, const Cursor* cursor) override
    {
        if (!cursor) {
            m_widget->setText(text);
            return;
        }
        QTextCursor restored(m_widget->editor()->document());
        restored.setPosition(cursor->anchor);
        restored.setPosition(cursor->position, QTextCursor::KeepAnchor);
        m_widget->setText(text, &restored);
    }

    Cursor takeCursorBeforeLastChange() override
    {
        const QTextCursor cursor = m_widget->takeCursorBeforeLastChange();
        return {cursor.anchor(), cursor.position()};
    }

    using OnCanvas::place;
    QRect place() const override { return m_widget->geometry(); }
    void takeFocus() override { m_widget->editor()->setFocus(Qt::OtherFocusReason); }
    bool hasFocus() const override
    {
        return m_widget->hasFocus() || m_widget->isAncestorOf(QApplication::focusWidget());
    }
    void showTextMenu(const QPoint& globalPos) override { m_widget->showTextContextMenu(globalPos); }
    void suppressNextMenu() override { m_widget->suppressNextContextMenu(); }
};

class CanvasWidget::FormatBar final : public Bar<CanvasFormatBar, TextBoxFormatBar> {
public:
    explicit FormatBar(QWidget* parent) : Bar(parent)
    {
        using Change = TextBoxFormatChange;
        const auto preview = [this](auto signal, Change change) {
            QObject::connect(m_widget, signal, m_widget, [this, change](const auto& value) {
                onPreview(change, QVariant::fromValue(value));
            });
        };
        preview(&TextBoxFormatBar::fontSizePreviewRequested, Change::FontSize);
        preview(&TextBoxFormatBar::fontFamilyPreviewRequested, Change::FontFamily);
        preview(&TextBoxFormatBar::fontColorPreviewRequested, Change::FontColor);
        preview(&TextBoxFormatBar::backgroundColorPreviewRequested, Change::BackgroundColor);
        preview(&TextBoxFormatBar::backgroundOpacityPreviewRequested, Change::BackgroundOpacity);
        preview(&TextBoxFormatBar::borderPreviewRequested, Change::Border);
        QObject::connect(m_widget, &TextBoxFormatBar::alignmentPreviewRequested, m_widget,
                         [this](TextAlignment value) { onPreview(Change::Alignment, int(value)); });
        QObject::connect(m_widget, &TextBoxFormatBar::interactionStarted, m_widget,
                         [this] { onStarted(); });
        QObject::connect(m_widget, &TextBoxFormatBar::interactionFinished, m_widget,
                         [this](bool accept) { onFinished(accept); });
        QObject::connect(m_widget, &TextBoxFormatBar::cancelInlineEditRequested, m_widget,
                         [this] { onCancelEdit(); });
        QObject::connect(m_widget, &TextBoxFormatBar::commitInlineEditRequested, m_widget,
                         [this] { onCommitEdit(); });
    }

    void setValues(const TextBoxState& state) override { m_widget->setValues(state); }
};

class CanvasWidget::LinkBar final : public Bar<CanvasLinkBar, LinkObjectBar> {
public:
    explicit LinkBar(QWidget* parent) : Bar(parent)
    {
        QObject::connect(m_widget, &LinkObjectBar::slotActivated, m_widget,
                         [this](int slot) { onSlotActivated(slot); });
        QObject::connect(m_widget, &LinkObjectBar::slotCleared, m_widget,
                         [this](int slot) { onSlotCleared(slot); });
        QObject::connect(m_widget, &LinkObjectBar::pairingCancelRequested, m_widget,
                         [this] { onPairingCancelled(); });
        QObject::connect(m_widget, &LinkObjectBar::linkObjectColorChanged, m_widget,
                         [this](const QColor& color) { onLinkColor(color); });
        QObject::connect(m_widget, &LinkObjectBar::regionColorChanged, m_widget,
                         [this](const QColor& color) { onRegionColor(color); });
        QObject::connect(m_widget, &LinkObjectBar::regionStyleChanged, m_widget,
                         [this](int style) { onRegionStyle(style); });
        QObject::connect(m_widget, &LinkObjectBar::linkObjectDescriptionChanged, m_widget,
                         [this](const QString& description) { onDescription(description); });
        QObject::connect(m_widget, &LinkObjectBar::adjustToggled, m_widget,
                         [this](bool adjusting) { onAdjust(adjusting); });
    }

    void setValues(const Values& values) override
    {
        LinkSlotState states[kSlots];
        for (int i = 0; i < kSlots; ++i) {
            switch (values.states[size_t(i)]) {
                case Slot::Empty:         states[i] = LinkSlotState::Empty; break;
                case Slot::Position:      states[i] = LinkSlotState::Position; break;
                case Slot::Url:           states[i] = LinkSlotState::Url; break;
                case Slot::Markdown:      states[i] = LinkSlotState::Markdown; break;
                case Slot::Unknown:       states[i] = LinkSlotState::Unknown; break;
                case Slot::PendingOrigin: states[i] = LinkSlotState::PendingOrigin; break;
            }
        }
        m_widget->setSlotPaired(values.paired.data());
        m_widget->setValues(states, values.iconColor, values.description, values.regionAdjustable,
                            values.adjusting, values.hasRegion, values.regionColor,
                            values.regionStyle);
    }
};

CanvasTextEditor* CanvasWidget::textEditor()
{
    if (!m_editor) {
        m_editor = std::make_unique<Editor>(this);
    }
    return m_editor.get();
}

CanvasFormatBar* CanvasWidget::formatBar()
{
    if (!m_formatBar) {
        m_formatBar = std::make_unique<FormatBar>(this);
    }
    return m_formatBar.get();
}

CanvasLinkBar* CanvasWidget::linkBar()
{
    if (!m_linkBar) {
        m_linkBar = std::make_unique<LinkBar>(this);
    }
    return m_linkBar.get();
}

InlineTextBoxEditor* CanvasWidget::textEditorWidget() const
{
    return m_editor ? m_editor->widget() : nullptr;
}

TextBoxFormatBar* CanvasWidget::formatBarWidget() const
{
    return m_formatBar ? m_formatBar->widget() : nullptr;
}

LinkObjectBar* CanvasWidget::linkBarWidget() const
{
    return m_linkBar ? m_linkBar->widget() : nullptr;
}

void CanvasWidget::showMenu(const CanvasMenu& menu, const QPoint& globalPos, bool dark)
{
    QMenu shown(this);
    ThemeColors::styleMenu(&shown, dark);
    QHash<const QAction*, std::function<void()>> acts;
    for (const CanvasMenu::Entry& entry : menu.entries) {
        if (entry.text.isEmpty()) {
            shown.addSeparator();
            continue;
        }
        QAction* action = shown.addAction(entry.text);
        action->setEnabled(entry.enabled);
        acts.insert(action, entry.act);
    }
    if (const auto act = acts.value(execMenuAt(shown, globalPos))) {
        act();
    }
}

void CanvasWidget::askForText(const QString& title, const QString& label,
                              std::function<void(const QString&)> done)
{
    done(QInputDialog::getText(this, title, label));
}

void CanvasWidget::askForImage(std::function<void(const QString&)> done)
{
    // On the window, not on this: where the platform lets a dialog keep input from
    // the window behind it, that is what keeps the pen from drawing there.
    done(QFileDialog::getOpenFileName(
        window(), text(QT_TRANSLATE_NOOP("DocumentViewport", "Insert Image")), QString(),
        text(QT_TRANSLATE_NOOP("DocumentViewport", "Images (*.png *.jpg *.jpeg *.bmp *.gif *.webp);;All Files (*)"))));
}

// ============================================================================
// The canvas
// ============================================================================

CanvasWidget::CanvasWidget(QWidget* parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setAttribute(Qt::WA_TabletTracking, true);
    // Mouse events that Qt makes from touches are turned away by InputRouter:
    // fingers move the page, they don't draw.
    setAttribute(Qt::WA_AcceptTouchEvents, true);
    setAcceptDrops(true);  // pages from another notebook
    setFocusPolicy(Qt::StrongFocus);

    // Not a place for text. Otherwise setFocus() on Android asks the
    // InputMethodManager, which takes 50-100 ms on slow devices.
    setAttribute(Qt::WA_InputMethodEnabled, false);

    // All of it is painted by the canvas, so Qt needn't clear it before. That is one
    // time less to fill the whole screen for each frame.
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAutoFillBackground(false);

    m_viewport = std::make_unique<DocumentViewport>(*this, this);
}

CanvasWidget::~CanvasWidget() = default;

CanvasWidget* CanvasWidget::of(const DocumentViewport* viewport)
{
    return viewport ? dynamic_cast<CanvasWidget*>(&viewport->host()) : nullptr;
}

bool CanvasWidget::canvasWindowActive() const
{
    return QApplication::activeWindow() == window() && !QApplication::activeModalWidget()
        && !QApplication::activePopupWidget();
}

QPointF CanvasWidget::canvasFromGlobal(const QPointF& pos) const { return mapFromGlobal(pos); }
QPointF CanvasWidget::canvasToGlobal(const QPointF& pos) const { return mapToGlobal(pos); }

bool CanvasWidget::uiAt(const QPointF& pos) const
{
    // The same question Qt asks itself before it delivers an event: the deepest
    // visible child, without those that are transparent for the mouse.
    return childAt(pos.toPoint()) != nullptr;
}

void CanvasWidget::childEvent(QChildEvent* event)
{
    // What lies on the canvas has the arrow, unless it chooses another cursor, and
    // not the tool's, which it would have as a child.
    if (event->added() && event->child()->isWidgetType()) {
        auto* child = static_cast<QWidget*>(event->child());
        if (!child->testAttribute(Qt::WA_SetCursor)) {
            child->setCursor(Qt::ArrowCursor);
        }
    }
    QWidget::childEvent(event);
}

CanvasSurface* CanvasWidget::createCanvasSurface()
{
    CanvasSurface* surface = CanvasSurface::create(requestedCanvasBackend(), this);
    m_surface = surface ? surface->widget() : nullptr;
    if (m_surface) {
        m_surface->unsetCursor();  // the canvas itself: see childEvent()
    }
    return surface;
}

void CanvasWidget::paintInto(QPaintDevice* device)
{
    // Not paint() itself: a widget and a picture don't have quite the same number of
    // dots per inch, and text would move by a fraction of a pixel.
    render(device, QPoint(), QRegion(), QWidget::DrawWindowBackground);
}

void CanvasWidget::setCanvasColor(const QColor& color)
{
    m_color = color;
    QPalette colors = palette();
    colors.setColor(QPalette::Window, color);
    setPalette(colors);
}

void CanvasWidget::paintEvent(QPaintEvent* event)
{
    if (m_surface) {
        // It covers this widget. What Qt still asks for (a new size that the
        // surface hasn't caught up with) gets the background colour.
        QPainter(this).fillRect(event->rect(), m_color);
        return;
    }
    m_viewport->paint(this, event->rect());
}

// ----- What happens to it -----
// QWidget comes second, except where it gets what the canvas doesn't want.

bool CanvasWidget::event(QEvent* event)
{
    switch (event->type()) {
        case QEvent::FocusIn:
        case QEvent::ScreenChangeInternal:
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        case QEvent::DevicePixelRatioChange:
#endif
        case QEvent::TabletEnterProximity:
        case QEvent::TabletLeaveProximity:
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
        case QEvent::TouchCancel:
        case QEvent::NativeGesture:
            if (m_viewport && m_viewport->hostEvent(event)) {
                return true;
            }
            break;
        case QEvent::ToolTip: {
            const auto* help = static_cast<QHelpEvent*>(event);
            if (m_viewport && m_viewport->addPageButtonAt(help->pos())) {
                QToolTip::showText(help->globalPos(),
                                   text(QT_TRANSLATE_NOOP("DocumentViewport", "Add Page at End")), this);
                return true;
            }
            break;
        }
        default:
            break;
    }
    return QWidget::event(event);
}

void CanvasWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (m_surface) {
        m_surface->setGeometry(rect());
    }
    m_viewport->hostEvent(event);
}

void CanvasWidget::showEvent(QShowEvent* event)
{
    m_viewport->hostEvent(event);
    QWidget::showEvent(event);
}

void CanvasWidget::hideEvent(QHideEvent* event)
{
    m_viewport->hostEvent(event);
    QWidget::hideEvent(event);
}

void CanvasWidget::focusOutEvent(QFocusEvent* event)
{
    m_viewport->hostEvent(event);
    QWidget::focusOutEvent(event);
}

void CanvasWidget::enterEvent(QEnterEvent* event)
{
    m_viewport->hostEvent(event);
    QWidget::enterEvent(event);
}

void CanvasWidget::leaveEvent(QEvent* event)
{
    m_viewport->hostEvent(event);
    QWidget::leaveEvent(event);
}

void CanvasWidget::contextMenuEvent(QContextMenuEvent* event)
{
    if (!m_viewport->hostEvent(event)) {
        QWidget::contextMenuEvent(event);
    }
}

void CanvasWidget::keyPressEvent(QKeyEvent* event)
{
    if (!m_viewport->hostEvent(event)) {
        QWidget::keyPressEvent(event);
    }
}

void CanvasWidget::keyReleaseEvent(QKeyEvent* event)
{
    if (!m_viewport->hostEvent(event)) {
        QWidget::keyReleaseEvent(event);
    }
}

void CanvasWidget::mousePressEvent(QMouseEvent* event) { m_viewport->hostEvent(event); }
void CanvasWidget::mouseMoveEvent(QMouseEvent* event) { m_viewport->hostEvent(event); }
void CanvasWidget::mouseReleaseEvent(QMouseEvent* event) { m_viewport->hostEvent(event); }
void CanvasWidget::tabletEvent(QTabletEvent* event) { m_viewport->hostEvent(event); }
void CanvasWidget::wheelEvent(QWheelEvent* event) { m_viewport->hostEvent(event); }
void CanvasWidget::dragEnterEvent(QDragEnterEvent* event) { m_viewport->hostEvent(event); }
void CanvasWidget::dragMoveEvent(QDragMoveEvent* event) { m_viewport->hostEvent(event); }
void CanvasWidget::dragLeaveEvent(QDragLeaveEvent* event) { m_viewport->hostEvent(event); }
void CanvasWidget::dropEvent(QDropEvent* event) { m_viewport->hostEvent(event); }
