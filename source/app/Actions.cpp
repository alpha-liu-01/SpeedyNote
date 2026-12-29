// ============================================================================
// Actions - Implementation
// ============================================================================

#include "Actions.h"

#include "AppState.h"
#include "ToolState.h"

#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QTextBrowser>
#include <QTextEdit>

namespace {

using View = DocumentViewport;
using Way = std::function<void()>;

// Switched on and off by the window. The others it provides can only be pressed.
bool isWindowSwitch(const QString& id)
{
    static const QSet<QString> ids = {
        QStringLiteral("view.fullscreen"),   QStringLiteral("view.debug_overlay"), QStringLiteral("view.perf_hud"),
        QStringLiteral("view.left_sidebar"),  QStringLiteral("view.right_sidebar"),
        QStringLiteral("ocr.auto_ocr"),      QStringLiteral("ocr.show_text"),      QStringLiteral("ocr.snap_grid"),
    };
    return ids.contains(id);
}

// ===== Text fields come first =====

enum class Edit { Undo, Redo, Copy, Cut, Paste, Delete };

template <typename Field>
void editIn(Field* field, Edit what)
{
    switch (what) {
    case Edit::Undo:
        field->undo();
        break;
    case Edit::Redo:
        field->redo();
        break;
    case Edit::Copy:
        field->copy();
        break;
    case Edit::Cut:
        field->cut();
        break;
    case Edit::Paste:
        field->paste();
        break;
    case Edit::Delete:
        if constexpr (std::is_same_v<Field, QLineEdit>) {
            field->del();
        } else {
            QTextCursor cursor = field->textCursor();
            if (cursor.hasSelection()) {
                cursor.removeSelectedText();
            } else {
                cursor.deleteChar();
            }
            field->setTextCursor(cursor);
        }
        break;
    }
}

// The controls of the bar for text boxes wrap their line edit rather than being one.
QLineEdit* lineEditIn(QWidget* focused)
{
    if (auto* edit = qobject_cast<QLineEdit*>(focused)) {
        return edit;
    }
    if (auto* spin = qobject_cast<QAbstractSpinBox*>(focused)) {
        return spin->findChild<QLineEdit*>();
    }
    if (auto* combo = qobject_cast<QComboBox*>(focused)) {
        return combo->lineEdit();
    }
    return nullptr;
}

/// Whether a text field on the canvas has taken it. The others get such keys
/// before any shortcut does.
bool editText(const AppState& app, Edit what)
{
    QWidget* focused = QApplication::focusWidget();
    const View* view = app.view();
    if (view && (view->textBoxFormatBarHasFocus() || view->linkObjectBarHasFocus())) {
        const bool steps = what == Edit::Undo || what == Edit::Redo;
        QLineEdit* edit = steps ? lineEditIn(focused) : qobject_cast<QLineEdit*>(focused);
        if (edit) {
            editIn(edit, what);
        }
        // Anything but undo would hit the notebook while the user looks at the bar
        if (edit || !steps) {
            return true;
        }
    }
    if (view && view->inlineTextEditorHasFocus()) {
        if (auto* edit = qobject_cast<QPlainTextEdit*>(focused)) {
            editIn(edit, what);
            return true;
        }
    }
    // Notes that are only shown can still be copied from
    if (auto* browser = qobject_cast<QTextBrowser*>(focused);
        browser && what == Edit::Copy && browser->textCursor().hasSelection()) {
        browser->copy();
        return true;
    }
    return false;
}

} // namespace

// ============================================================================
// Actions
// ============================================================================

Actions& Actions::instance()
{
    static Actions* const actions = new Actions;  // as long as ShortcutManager
    return *actions;
}

Actions::Actions()
{
    addAll();
    ShortcutManager* shortcuts = ShortcutManager::instance();
    for (const QString& id : shortcuts->allActionIds()) {
        connectShortcut(id);
    }
    for (const char* id : {"ocr.auto_ocr", "ocr.show_text", "ocr.snap_grid"}) {
        shortcuts->action(QLatin1String(id))->setCheckable(true);
    }
    connect(&PlatformServices::instance(), &PlatformServices::penTapped, this, &Actions::penTapped);
    connect(shortcuts, &ShortcutManager::shortcutChanged, this, [this](const QString& id) {
        endHold();
        m_wayBack.remove(id);
    });
    qApp->installEventFilter(this);
}

void Actions::connectShortcut(const QString& id)
{
    ShortcutManager* shortcuts = ShortcutManager::instance();
    // From any window of the app, as dialogs beside a notebook have none of their own
    shortcuts->setActionContext(id, Qt::ApplicationShortcut);
    connect(shortcuts->action(id), &QAction::triggered, this, [this, id] { pressed(id); });
}

void Actions::setApp(AppState* app)
{
    if (m_app == app) {
        refresh();
        return;
    }
    endHold();
    if (m_app) {
        disconnect(m_app, nullptr, this, nullptr);
    }
    m_app = app;
    m_wayBack.clear();
    if (app) {
        connect(app, &AppState::changed, this, &Actions::refresh);
        connect(app, &AppState::viewChanged, this, [this] {
            endHold();
            m_wayBack.clear();
        });
    }
    refresh();
}

void Actions::setPaused(bool paused)
{
    if (paused) {
        endHold();
    }
    m_paused = paused;
}

// ===== Doing it =====

const Actions::Action* Actions::find(const QString& id) const
{
    const auto found = m_actions.constFind(id);
    return found == m_actions.constEnd() ? nullptr : &*found;
}

bool Actions::exists(const QString& id) const
{
    return find(id) || (m_app && m_app->provides(id));
}

bool Actions::allows(const QString& id, How how) const
{
    const Action* action = find(id);
    switch (how) {
    case How::Press:
        return true;
    case How::Hold:
        return isWindowSwitch(id) || (action && (action->isTool || action->isOn));
    case How::Switch:
        return action && action->isTool;
    }
    return false;
}

bool Actions::run(const QString& id)
{
    if (!m_app) {
        return false;
    }
    if (m_app->provides(id)) {
        m_app->run(id);
        return true;
    }
    if (const Action* action = find(id)) {
        action->run(*m_app);
        return true;
    }
    return false;
}

bool Actions::isTyping()
{
    if (const QObject* item = QGuiApplication::focusObject();
        item && (item->inherits("QQuickTextInput") || item->inherits("QQuickTextEdit"))) {
        return true;
    }
    QWidget* focused = QApplication::focusWidget();
    if (qobject_cast<QLineEdit*>(focused) || qobject_cast<QTextEdit*>(focused)
        || qobject_cast<QPlainTextEdit*>(focused)) {
        return true;
    }
    for (QWidget* widget = focused; widget; widget = widget->parentWidget()) {
        if (widget->objectName() == QLatin1String("textBoxFormatBar")) {
            return true;
        }
    }
    return false;
}

void Actions::pressed(const QString& id)
{
    if (!m_app) {
        return;
    }
    static const QHash<QString, Edit> edits = {
        {QStringLiteral("edit.undo"), Edit::Undo},   {QStringLiteral("edit.redo"), Edit::Redo},
        {QStringLiteral("edit.redo_alt"), Edit::Redo}, {QStringLiteral("edit.copy"), Edit::Copy},
        {QStringLiteral("edit.cut"), Edit::Cut},     {QStringLiteral("edit.paste"), Edit::Paste},
        {QStringLiteral("edit.delete"), Edit::Delete},
    };
    if (const auto edit = edits.constFind(id); edit != edits.constEnd() && editText(*m_app, *edit)) {
        return;
    }
    if (const Action* action = find(id); action && action->notWhileTyping && isTyping()) {
        return;
    }
    if (ShortcutManager::instance()->how(id) == How::Switch && allows(id, How::Switch)) {
        takeTurns(id);
    } else {
        run(id);
    }
}

void Actions::takeTurns(const QString& id)
{
    const Action& action = *find(id);
    if (!action.isOn(*m_app)) {
        const Way back = action.remember(*m_app);
        action.run(*m_app);
        m_wayBack.insert(id, back);  // now: refresh() forgets those that aren't on
    } else if (const Way back = m_wayBack.take(id)) {
        back();
    } else {
        m_app->pickTool(m_app->previousTool());  // picked in another way
    }
}

void Actions::penTapped(PlatformServices::PenTap what)
{
    if (!m_app || !m_app->view() || QApplication::activeModalWidget() || QApplication::activePopupWidget()) {
        return;
    }
    switch (what) {
    case PlatformServices::PenTap::SwitchEraser:
        takeTurns(QStringLiteral("tool.eraser"));
        break;
    case PlatformServices::PenTap::PreviousTool:
        m_app->pickTool(m_app->previousTool());
        break;
    case PlatformServices::PenTap::ShowColors:
        break;  // the toolbar always shows them; the new UI has something to open
    }
}

// ===== Holding =====

bool Actions::startHold(const QString& id, int key, Qt::MouseButton button)
{
    if (!m_app || m_letGo || !allows(id, How::Hold)) {
        return false;
    }
    const Action* action = find(id);
    const auto isOn = [this, id, action] {
        return action ? action->isOn(*m_app) : m_app->isOn(id);
    };
    const QPointer<AppState> app = m_app;
    if (action && action->isTool) {
        app->setHolding(true);
        const Way back = action->remember(*app);
        action->run(*app);
        m_letGo = [app, back] {
            back();
            if (app) {
                app->setHolding(false);
            }
        };
    } else if (!isOn()) {
        run(id);
        m_letGo = [this, app, id, isOn] {
            if (app && app == m_app && isOn()) {
                run(id);
            }
        };
    } else {
        m_letGo = [] {};  // it's on already, and stays so
    }
    m_heldKey = key;
    m_heldButton = button;
    return true;
}

void Actions::endHold()
{
    if (m_letGo) {
        const Way letGo = std::exchange(m_letGo, {});  // it may lead here again
        m_heldKey = 0;
        m_heldButton = Qt::NoButton;
        letGo();
    }
}

bool Actions::isWindowInUse() const
{
    return m_app && m_app->view() && m_app->view()->host().canvasWindowActive();
}

/// Which of @p ids the key belongs to
QString Actions::among(const QStringList& ids, const QKeyEvent& event) const
{
    ShortcutManager* shortcuts = ShortcutManager::instance();
    const QKeySequence pressed(QKeyCombination(event.modifiers() & ~Qt::KeypadModifier, Qt::Key(event.key())));
    const QString name = ShortcutManager::normalized(pressed.toString(QKeySequence::PortableText));
    if (name.isEmpty()) {
        return {};
    }
    const QKeySequence wanted(name, QKeySequence::PortableText);
    for (const QString& id : ids) {
        // Not as texts: "Escape" and "Esc" are the same key
        if (shortcuts->keySequenceForAction(id) == wanted && shortcuts->action(id)->isEnabled()) {
            return id;
        }
    }
    return {};
}

bool Actions::pressedInKeyWindow(const QKeyEvent& event)
{
    // As Qt does it: what is typed into may want the key for itself
    if (QObject* focused = QGuiApplication::focusObject()) {
        QKeyEvent wanted(QEvent::ShortcutOverride, event.key(), event.modifiers(), event.text());
        wanted.ignore();
        QCoreApplication::sendEvent(focused, &wanted);
        if (wanted.isAccepted()) {
            return false;
        }
    }
    const QString id = among(ShortcutManager::instance()->allActionIds(), event);
    // Without a notebook in sight only what the window does itself
    if (id.isEmpty() || !exists(id) || (!isWindowInUse() && !(m_app && m_app->provides(id)))) {
        return false;
    }
    pressed(id);
    return true;
}

bool Actions::filterKey(QObject* watched, QEvent* event)
{
    const auto& key = static_cast<const QKeyEvent&>(*event);
    if (m_letGo && m_heldKey && key.key() == m_heldKey) {
        // Whatever the keys beside it do meanwhile
        if (event->type() == QEvent::KeyRelease && !key.isAutoRepeat()) {
            endHold();
        }
        return true;
    }
    if (event->type() != QEvent::KeyPress || m_letGo) {
        return false;
    }
    if (!key.isAutoRepeat() && isWindowInUse()) {
        const QString id = among(ShortcutManager::instance()->heldActions(), key);
        const bool isText = !(key.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
        if (!id.isEmpty() && !(isText && isTyping()) && startHold(id, key.key(), Qt::NoButton)) {
            return true;
        }
    }
    return watched == m_keyWindow && m_keyWindow && pressedInKeyWindow(key);
}

bool Actions::filterMouse(QEvent* event)
{
    const auto& mouse = static_cast<const QMouseEvent&>(*event);
    const Qt::MouseButton button = mouse.button();
    if (button == Qt::LeftButton || button == Qt::RightButton || button == Qt::NoButton) {
        return false;
    }
    if (event->type() == QEvent::MouseButtonRelease) {
        if (m_letGo && m_heldButton == button) {
            endHold();
        }
        const bool ours = m_eatRelease == button;
        if (ours) {
            m_eatRelease = Qt::NoButton;
        }
        return ours;
    }
    if (event->type() == QEvent::MouseButtonDblClick) {
        return m_eatRelease == button;  // comes after the second press, which did it
    }
    if (!isWindowInUse()) {
        return false;
    }
    ShortcutManager* shortcuts = ShortcutManager::instance();
    for (const QString& id : shortcuts->actionsForMouse(ShortcutManager::mouseName(mouse.modifiers(), button))) {
        if (!shortcuts->action(id)->isEnabled() || !exists(id)) {
            continue;
        }
        if (shortcuts->how(id) == How::Hold && allows(id, How::Hold)) {
            startHold(id, 0, button);
        } else {
            pressed(id);
        }
        m_eatRelease = button;
        return true;
    }
    return false;
}

bool Actions::eventFilter(QObject* watched, QEvent* event)
{
    if (m_paused) {
        return false;
    }
    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
        return filterKey(watched, event);
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseButtonRelease:
        return filterMouse(event);
    case QEvent::ApplicationDeactivate:
        endHold();  // the release goes to another app
        return false;
    case QEvent::WindowDeactivate:
        if (m_letGo && m_app && (!m_app->view() || watched == m_app->view()->host().canvasWindow())) {
            endHold();
        }
        return false;
    default:
        return false;
    }
}

// ===== What menus and shortcuts look like =====

void Actions::refresh()
{
    m_wayBack.removeIf([this](const auto& entry) {
        const Action* action = m_app ? find(entry.key()) : nullptr;
        return !action || !action->isOn(*m_app);  // left in another way
    });
    ShortcutManager* shortcuts = ShortcutManager::instance();
    using Scope = ShortcutManager::Scope;
    shortcuts->setActiveDocumentScope(!m_app || !m_app->hasNotebook() ? Scope::Global
                                      : m_app->isPaged()              ? Scope::PagedOnly
                                                                      : Scope::EdgelessOnly);

    const bool objects = m_app && m_app->tool() == ToolType::ObjectSelect && m_app->hasObjectsSelected();
    for (const char* id : {"object.bring_front", "object.bring_forward", "object.send_backward", "object.send_back",
                           "object.affinity_up", "object.affinity_down", "object.affinity_background"}) {
        shortcuts->action(QLatin1String(id))->setEnabled(objects);
    }

    if (const Document* notebook = m_app ? m_app->notebook() : nullptr) {
        shortcuts->action(QStringLiteral("ocr.auto_ocr"))->setChecked(notebook->ocrAutoRecognize);
        shortcuts->action(QStringLiteral("ocr.show_text"))->setChecked(notebook->ocrTextVisible());
        shortcuts->action(QStringLiteral("ocr.snap_grid"))->setChecked(notebook->ocrSnapToBackground);
    }

#ifdef Q_OS_MACOS
    if (m_app && m_app->view()) {
        for (const char* id : {"object.mode_image", "object.mode_link", "object.mode_text", "object.mode_create",
                               "object.mode_select"}) {
            QAction* action = shortcuts->action(QLatin1String(id));
            const View& view = *m_app->view();
            const QByteArray mode = QByteArray(id).mid(int(qstrlen("object.mode_")));
            action->setChecked(mode == "image"    ? view.objectInsertMode() == View::ObjectInsertMode::Image
                               : mode == "link"   ? view.objectInsertMode() == View::ObjectInsertMode::Link
                               : mode == "text"   ? view.objectInsertMode() == View::ObjectInsertMode::Text
                               : mode == "create" ? view.objectActionMode() == View::ObjectActionMode::Create
                                                  : view.objectActionMode() == View::ObjectActionMode::Select);
        }
    }
#endif
}

// ============================================================================
// The actions that need no window
// ============================================================================

void Actions::addTool(const QString& id, ToolType tool, std::function<void(AppState&)> more,
                      std::function<bool(AppState&)> isMore, std::function<Way(AppState&)> rememberMore)
{
    Action action;
    action.isTool = true;
    action.run = [tool, more](AppState& app) {
        app.pickTool(tool);
        if (more && app.view()) {
            more(app);
        }
    };
    action.isOn = [tool, isMore](AppState& app) {
        return app.view() && app.tool() == tool && (!isMore || isMore(app));
    };
    action.remember = [tool, rememberMore](AppState& app) -> Way {
        const QPointer<View> view = app.view();
        const ToolType before = app.tool();
        const Way moreBack = rememberMore && view ? rememberMore(app) : Way();
        return [view, before, tool, moreBack] {
            // Not if the user has picked something else since
            if (view && view->currentTool() == tool) {
                if (moreBack) {
                    moreBack();
                }
                view->setCurrentTool(before);
            }
        };
    };
    m_actions.insert(id, action);
}

void Actions::addAll()
{
    // Without a view there is nothing to do
    const auto add = [this](const char* id, std::function<void(View&)> run) {
        Action action;
        action.run = [run](AppState& app) {
            if (app.view()) {
                run(*app.view());
            }
        };
        m_actions.insert(QLatin1String(id), action);
    };

    // ----- Editing -----
    add("edit.undo", [](View& view) { view.undo(); });
    add("edit.redo", [](View& view) { view.redo(); });
    add("edit.redo_alt", [](View& view) { view.redo(); });
    add("edit.copy", [](View& view) { view.handleCopyAction(); });
    add("edit.cut", [](View& view) { view.handleCutAction(); });
    add("edit.delete", [](View& view) { view.handleDeleteAction(); });
    add("edit.select_all", [](View& view) { view.handleSelectAllAction(); });
    add("edit.deselect", [](View& view) { view.handleDeselectAction(); });
    m_actions[QStringLiteral("edit.paste")].run = [](AppState& app) {
        if (app.view()) {
            app.view()->handlePasteAction();
            app.pasted();
        }
    };

    // ----- Zoom -----
    add("zoom.in", [](View& view) { view.zoomIn(); });
    add("zoom.in_alt", [](View& view) { view.zoomIn(); });
    add("zoom.out", [](View& view) { view.zoomOut(); });
    add("zoom.fit", [](View& view) { view.zoomToFit(); });
    add("zoom.100", [](View& view) { view.zoomToActualSize(); });
    add("zoom.fit_width", [](View& view) { view.zoomToWidth(); });

    // ----- Going places -----
    const auto addPage = [this](const char* id, bool last) {
        m_actions[QLatin1String(id)].run = [last](AppState& app) {
            if (app.isPaged()) {
                app.view()->scrollToPage(last ? app.pageCount() - 1 : 0);
            }
        };
    };
    addPage("navigation.first_page", false);
    addPage("navigation.last_page", true);
    const auto addTurn = [&add](const char* id, int by) {
        add(id, [by](View& view) { view.turnPage(by); });
    };
    addTurn("navigation.prev_page", -1);
    addTurn("navigation.next_page", 1);

    // ----- How the pages are arranged. Pressed again: back to normal -----
    const auto addLayout = [this](const char* id, std::function<bool(const PageLayout&)> isOn,
                                  std::function<void(PageLayout&, bool)> change) {
        Action action;
        action.isOn = [isOn](AppState& app) { return app.isPaged() && isOn(app.view()->pageLayout()); };
        action.run = [isOn, change](AppState& app) {
            if (app.isPaged()) {
                PageLayout layout = app.view()->pageLayout();
                change(layout, !isOn(layout));
                app.view()->choosePageLayout(layout);
            }
        };
        m_actions.insert(QLatin1String(id), action);
    };
    const auto addFlow = [&addLayout](const char* id, PageLayout::Flow flow) {
        addLayout(id, [flow](const PageLayout& l) { return l.flow == flow; },
                  [flow](PageLayout& l, bool on) { l.flow = on ? flow : PageLayout::Flow::Down; });
    };
    addFlow("view.layout_sideways", PageLayout::Flow::Sideways);
    addFlow("view.layout_single", PageLayout::Flow::Single);
    const auto addAcross = [&addLayout](const char* id, PageLayout::Across across) {
        addLayout(id, [across](const PageLayout& l) { return l.across == across; },
                  [across](PageLayout& l, bool on) { l.across = on ? across : PageLayout::Across::One; });
    };
    addAcross("view.two_pages", PageLayout::Across::Two);
    addAcross("view.auto_layout", PageLayout::Across::WhatFits);
    addLayout("view.cover_alone", [](const PageLayout& l) { return l.coverAlone; },
              [](PageLayout& l, bool on) { l.coverAlone = on; });
    Action rightToLeft;
    rightToLeft.isOn = [](AppState& app) { return app.isPaged() && app.notebook()->rightToLeft; };
    rightToLeft.run = [](AppState& app) {
        if (app.isPaged()) {
            app.view()->setRightToLeft(!app.notebook()->rightToLeft);
        }
    };
    m_actions.insert(QStringLiteral("view.right_to_left"), rightToLeft);

    add("edgeless.home", [](View& view) { view.returnToOrigin(); });
    add("edgeless.go_back", [](View& view) { view.goBackPosition(); });

    // ----- Tools -----
    addTool(QStringLiteral("tool.pen"), ToolType::Pen);
    addTool(QStringLiteral("tool.marker"), ToolType::Marker);
    addTool(QStringLiteral("tool.highlighter"), ToolType::Highlighter);
    addTool(QStringLiteral("tool.eraser"), ToolType::Eraser);
    addTool(QStringLiteral("tool.lasso"), ToolType::Lasso);
    addTool(QStringLiteral("tool.object_select"), ToolType::ObjectSelect);
    addTool(QStringLiteral("tool.pan"), ToolType::Pan);
    addTool(QStringLiteral("tool.laser"), ToolType::Laser);
    const auto addNext = [this](const char* id, void (ToolChoice::*next)(Kit)) {
        m_actions[QLatin1String(id)].run = [next](AppState& app) {
            const auto kit = ToolState::kitFor(app.tool(), ToolState::instance().eraserMode());
            if (app.view() && app.view()->toolChoice() && kit) {
                (app.view()->toolChoice()->*next)(*kit);
            }
        };
    };
    addNext("tool.cycle_color", &ToolChoice::nextColor);
    addNext("tool.cycle_thickness", &ToolChoice::nextWidth);

    // ----- Highlighter: also picks the tool -----
    const auto rememberHighlighter = [](AppState&) -> Way {
        const ToolState& tools = ToolState::instance();
        return [style = tools.highlightStyle(), on = tools.highlightOnRelease()] {
            ToolState::instance().setHighlightStyle(style);
            ToolState::instance().setHighlightOnRelease(on);
        };
    };
    // Its name is from when this was one of the styles.
    addTool(QStringLiteral("highlighter.style_none"), ToolType::Highlighter,
            [](AppState&) { ToolState::instance().setHighlightOnRelease(false); },
            [](AppState&) { return !ToolState::instance().highlightOnRelease(); }, rememberHighlighter);
    const auto addStyle = [&](const char* id, HighlightStyle style) {
        addTool(QLatin1String(id), ToolType::Highlighter,
                [style](AppState&) {
                    // Asking for a style is asking to highlight
                    ToolState::instance().setHighlightOnRelease(true);
                    ToolState::instance().setHighlightStyle(style);
                },
                [style](AppState&) {
                    const ToolState& tools = ToolState::instance();
                    return tools.highlightOnRelease() && tools.highlightStyle() == style;
                },
                rememberHighlighter);
    };
    addStyle("highlighter.style_cover", HighlightStyle::Cover);
    addStyle("highlighter.style_underline", HighlightStyle::Underline);
    addStyle("highlighter.style_dotted", HighlightStyle::DottedUnderline);
    m_actions[QStringLiteral("highlighter.toggle_source")].run = [](AppState& app) {
        app.pickTool(ToolType::Highlighter);
        ToolState& tools = ToolState::instance();
        tools.setHighlighterMode(tools.highlighterMode() == HighlighterMode::Pdf ? HighlighterMode::Ocr
                                                                                 : HighlighterMode::Pdf);
    };

    // ----- Objects: also pick the tool -----
    const auto addInsert = [this](const char* id, View::ObjectInsertMode mode) {
        addTool(QLatin1String(id), ToolType::ObjectSelect,
                [mode](AppState& app) { app.view()->setObjectInsertMode(mode); },
                [mode](AppState& app) { return app.view()->objectInsertMode() == mode; },
                [](AppState& app) -> Way {
                    return [view = QPointer<View>(app.view()), before = app.view()->objectInsertMode()] {
                        if (view) view->setObjectInsertMode(before);
                    };
                });
    };
    addInsert("object.mode_image", View::ObjectInsertMode::Image);
    addInsert("object.mode_text", View::ObjectInsertMode::Text);
    addInsert("object.mode_link", View::ObjectInsertMode::Link);
    const auto addMode = [this](const char* id, View::ObjectActionMode mode) {
        addTool(QLatin1String(id), ToolType::ObjectSelect,
                [mode](AppState& app) { app.view()->setObjectActionMode(mode); },
                [mode](AppState& app) { return app.view()->objectActionMode() == mode; },
                [](AppState& app) -> Way {
                    return [view = QPointer<View>(app.view()), before = app.view()->objectActionMode()] {
                        if (view) view->setObjectActionMode(before);
                    };
                });
    };
    addMode("object.mode_create", View::ObjectActionMode::Create);
    addMode("object.mode_select", View::ObjectActionMode::Select);

    const auto addForSelected = [&add](const char* id, void (View::*change)()) {
        add(id, [change](View& view) {
            if (view.currentTool() == ToolType::ObjectSelect && view.hasSelectedObjects()) {
                (view.*change)();
            }
        });
    };
    addForSelected("object.bring_front", &View::bringSelectedToFront);
    addForSelected("object.bring_forward", &View::bringSelectedForward);
    addForSelected("object.send_backward", &View::sendSelectedBackward);
    addForSelected("object.send_back", &View::sendSelectedToBack);
    addForSelected("object.affinity_up", &View::increaseSelectedAffinity);
    addForSelected("object.affinity_down", &View::decreaseSelectedAffinity);
    addForSelected("object.affinity_background", &View::sendSelectedToBackground);

    const auto addSlot = [&add](const char* id, int slot) {
        add(id, [slot](View& view) {
            if (view.currentTool() == ToolType::ObjectSelect) {
                view.activateLinkSlot(slot);
            }
        });
    };
    addSlot("link.slot_1", 0);
    addSlot("link.slot_2", 1);
    addSlot("link.slot_3", 2);

    // Letters, which belong to the text field while there is one. The styles of the
    // highlighter are not among them, as their keys come with Ctrl.
    for (auto action = m_actions.begin(); action != m_actions.end(); ++action) {
        action->notWhileTyping = action.key().startsWith(QLatin1String("tool."))
            || action.key().startsWith(QLatin1String("object.mode_"));
    }
}
