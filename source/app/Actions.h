#pragma once

// ============================================================================
// Actions - Everything a shortcut, a menu or a button can do, by name
// ============================================================================
//
//   Actions::instance().run(QStringLiteral("zoom.in"));
//
// Actions belong to no window: they work on the AppState of the window in use.
// What only a window can do, such as opening its sidebar, it provides there.
//
// The names, keys and texts are ShortcutManager's. A key or mouse button can do
// an action when pressed, only as long as it is held, or in turns with what was
// before (ShortcutManager::How). The idea to have these three is from
// misumiio's pull request #387, for the side buttons of pens.
// ============================================================================

#include "../core/ShortcutManager.h"
#include "../core/ToolType.h"
#include "../platform/PlatformServices.h"

#include <QHash>
#include <QObject>
#include <QPointer>

#include <functional>

class AppState;
class QKeyEvent;

class Actions : public QObject
{
    Q_OBJECT

public:
    using How = ShortcutManager::How;

    static Actions& instance();

    /// The window in use. Null when there is none.
    void setApp(AppState* app);
    AppState* app() const;

    /// Qt gives the keys of shortcuts to widgets only. In this window they work, too.
    /// Null while it has something open that wants all keys.
    void setKeyWindow(QObject* window) { m_keyWindow = window; }

    /// Something else is in front of the notebook, such as a sheet: keys and mouse buttons
    /// do nothing until this is over. Buttons still do.
    void setPaused(bool paused);

    /// Does it now, as a button does. False if nobody can.
    Q_INVOKABLE bool run(const QString& id);

    /// Whether anything happens at all, in the window in use or in every window
    bool exists(const QString& id) const;
    /// Tools and things that are on or off can be held, tools can take turns.
    bool allows(const QString& id, How how) const;

    /// The menus' and shortcuts' states follow the window in use.
    void refresh();

    /// What is held at the moment ends, as if the key were released.
    void endHold();
    bool isHolding() const { return bool(m_letGo); }

    /// The focus is in a text field, which wants the keys for itself.
    static bool isTyping();

signals:
    /// The pen itself asks for them: a double tap on it, where the user has chosen that
    void colorsWanted();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Action {
        std::function<void(AppState&)> run;
        /// Takes note of how things are and returns the way back to that.
        std::function<std::function<void()>(AppState&)> remember;
        std::function<bool(AppState&)> isOn;
        bool isTool = false;          ///< Picks a tool, rather than switching something on and off
        bool notWhileTyping = false;  ///< Keys only
    };

    Actions();

    void addAll();
    void addTool(const QString& id, ToolType tool, std::function<void(AppState&)> more = {},
                 std::function<bool(AppState&)> isMore = {},
                 std::function<std::function<void()>(AppState&)> rememberMore = {});
    const Action* find(const QString& id) const;
    void connectShortcut(const QString& id);

    void pressed(const QString& id);  ///< By key or menu
    void penTapped(PlatformServices::PenTap what);
    void takeTurns(const QString& id);
    bool startHold(const QString& id, int key, Qt::MouseButton button);
    bool isWindowInUse() const;
    QString among(const QStringList& ids, const QKeyEvent& event) const;
    bool pressedInKeyWindow(const QKeyEvent& event);
    bool filterKey(QObject* watched, QEvent* event);
    bool filterMouse(QEvent* event);

    QPointer<AppState> m_app;
    QPointer<QObject> m_keyWindow;
    bool m_paused = false;
    QHash<QString, Action> m_actions;
    QHash<QString, std::function<void()>> m_wayBack;  ///< Of actions that take turns

    std::function<void()> m_letGo;  ///< Set while something is held
    int m_heldKey = 0;
    Qt::MouseButton m_heldButton = Qt::NoButton;
    Qt::MouseButton m_eatRelease = Qt::NoButton;
};
