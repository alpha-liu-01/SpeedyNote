#pragma once

// ============================================================================
// FormFactor - `Form` in QML: what kind of window this is, right now (beta1 1.1)
// ============================================================================
// How large it is, what the system covers at its edges, where the keyboard on the screen
// is, and which layout follows from all that. Everything can change while the app runs: a
// tablet is turned, the screen is split, a window is resized, a keyboard comes up.
//
// No QML file asks for a platform or compares sizes itself; they use what is here.
// ============================================================================

#include <QElapsedTimer>
#include <QMargins>
#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QTimer>

#include <functional>

class QQuickWindow;

class FormFactor final : public QObject
{
    Q_OBJECT
    /// "tray": tabs, tray and sidebar. "pens": finished pens at the edge, nothing else
    /// that stays. "phone": the pens stand at the lower edge.
    Q_PROPERTY(QString layout READ layout NOTIFY changed)
    /// The user can choose between tray and pens: there is room for both.
    Q_PROPERTY(bool choosable READ isChoosable NOTIFY changed)
    /// As wide as a phone held upright
    Q_PROPERTY(bool narrow READ isNarrow NOTIFY changed)
    /// As low as a phone held sideways
    Q_PROPERTY(bool low READ isLow NOTIFY changed)
    /// Things can stand beside the page without covering it.
    Q_PROPERTY(bool roomy READ isRoomy NOTIFY changed)
    /// The side for pens and sidebar, "left" or "right": where the writing hand isn't
    Q_PROPERTY(QString side READ side NOTIFY changed)

    /// What the system covers at the edges: bars, cameras, round corners
    Q_PROPERTY(int insetLeft READ insetLeft NOTIFY changed)
    Q_PROPERTY(int insetTop READ insetTop NOTIFY changed)
    Q_PROPERTY(int insetRight READ insetRight NOTIFY changed)
    Q_PROPERTY(int insetBottom READ insetBottom NOTIFY changed)
    /// How much the keyboard on the screen covers above insetBottom
    Q_PROPERTY(int keyboard READ keyboard NOTIFY keyboardChanged)
    /// The user goes through the window with keys, and wants to see where they are
    Q_PROPERTY(bool keys READ usesKeys NOTIFY keysChanged)

public:
    // Windows narrower and lower than these are phones. The tray needs more in both directions.
    static constexpr int kNarrow = 600;
    static constexpr int kLow = 520;
    static constexpr int kRoomy = 900;

    explicit FormFactor(QObject* parent = nullptr);

    /// The window it is about.
    void follow(QQuickWindow* window);

    QString layout() const { return m_layout; }
    bool isChoosable() const { return !m_narrow && !m_low; }
    bool isNarrow() const { return m_narrow; }
    bool isLow() const { return m_low; }
    bool isRoomy() const { return m_size.width() >= kRoomy; }
    QString side() const;

    int insetLeft() const { return m_insets.left(); }
    int insetTop() const { return m_insets.top(); }
    int insetRight() const { return m_insets.right(); }
    int insetBottom() const { return m_insets.bottom(); }
    int keyboard() const { return m_keyboard; }
    /// The system says it; tests, too.
    void setKeyboard(int height);
    /// There is a keyboard on the screen, and where, in the window. Tests say it, too.
    void keyboardSays(bool shown, const QRectF& where);
    /// How far the content goes on below a window of this size. Some systems make the window lower for their
    /// keyboard. The content keeps its size then, as if it were covered: the page stays where it is, and one
    /// that fits the window doesn't become smaller just because somebody writes. onBelow: ask again.
    int below(const QSizeF& window);
    std::function<void()> onBelow = [] {};
    bool usesKeys() const { return m_keys; }
    /// Something was touched that this doesn't get to know of: the canvas.
    void touched() { setKeys(false); }

signals:
    void changed();
    void keyboardChanged();
    void keysChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void setKeys(bool on);
    void look();
    void lookAtKeyboard();
    void lookAtCovered();

    QPointer<QQuickWindow> m_window;
    QSizeF m_size;
    QMargins m_insets;
    QString m_layout = QStringLiteral("tray");
    bool m_narrow = false;
    bool m_low = false;
    int m_keyboard = 0;
    bool m_shown = false;       // a keyboard
    bool m_told = false;        // PlatformServices::keyboardShown
    QRectF m_where;
    QSizeF m_whole;             // the window without a keyboard
    QSizeF m_before;            // and before it became lower the last time, at m_lowered
    int m_below = 0;
    QElapsedTimer m_lowered;
    QElapsedTimer m_came;
    QElapsedTimer m_asked;      // when something to write in got the focus
    QTimer m_settle;
    bool m_keys = false;
};
