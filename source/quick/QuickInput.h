#pragma once

// ============================================================================
// QuickInput - who gets what comes into a Qt Quick window: the canvas or the UI
// ============================================================================
// (alpha3 4.4) Mouse, pen, fingers, wheel and trackpad come to the canvas directly,
// as they arrive. Qt Quick would keep movements until the next frame and doesn't
// pass on the pen at all.
//
// What lies on the canvas comes first. Whether something is there that wants input,
// Qt Quick's items say themselves: they take mouse buttons or touches, or have a
// handler. An item that should only stop input from getting through needs a handler
// (TapHandler {}), or `property bool solid: true`.
//
// Where it began decides, for each finger on its own: one can use a button while the
// hand rests on the canvas.
// ============================================================================

#include <QHash>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QTimer>

class CanvasItem;
class QMouseEvent;
class QPointerEvent;
class QQuickItem;
class QQuickWindow;
class QTabletEvent;
class QTouchEvent;

class QuickInput final : public QObject {
public:
    /// The one for @p window, made when first asked for. Lives as long as the window.
    static QuickInput* of(QQuickWindow* window);

    /// What gets input at this place of the window: a canvas, or null for the UI.
    CanvasItem* canvasAt(const QPointF& scenePos, bool pen = false, bool finger = false) const;
    /// The item that gets it.
    QQuickItem* itemAt(const QPointF& scenePos, bool pen = false, bool finger = false) const;
    /// The one whose page lies below something there that belongs to it: text that is being written,
    /// or a pinned card. Fingers move the page there, too.
    /// @p tapped: gets what a tap there is for, if it isn't text
    CanvasItem* canvasWithInputAt(const QPointF& scenePos, QQuickItem** tapped = nullptr) const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    explicit QuickInput(QQuickWindow* window);

    bool mouse(QMouseEvent* event);
    bool pen(QTabletEvent* event);
    bool touch(QTouchEvent* event);
    static void letGo(const QTouchEvent& event);
    void hover(CanvasItem* canvas);
    bool toUi();
    static void press(CanvasItem& canvas);
    static void send(CanvasItem& canvas, const QMouseEvent& event);
    static void sendMenu(CanvasItem& canvas, const QMouseEvent& event);

    void lookAtTap(const QTouchEvent& event);

    struct Tap {
        QPointer<CanvasItem> canvas;
        int id = -1;
        QPointF at;
        bool onText = false;        ///< that is being written
        bool good = false;          ///< It still may be one.
        bool onlyHold = false;      ///< Qt Quick sees to taps there.
        QPointer<QQuickItem> item;  ///< It is for this one, which lies on the page.
    };

    struct Finger {
        QPointer<CanvasItem> canvas;
        bool onUi = false;
    };

    QQuickWindow* m_window;
    QPointer<CanvasItem> m_mouse;   ///< Has the pressed mouse
    QPointer<CanvasItem> m_pen;     ///< Has the pen that is down
    QPointer<CanvasItem> m_under;   ///< Is under the pointer
    QHash<int, Finger> m_fingers;   ///< Those that are down
    Tap m_tap;
    QTimer m_hold;
    QPointer<CanvasItem> m_grabs;   ///< On which a finger moves something
    struct Press {
        QPointer<CanvasItem> canvas;    ///< Null: none
        QPointF at;                     ///< In the window
        bool still = false;             ///< It has stayed there
    };
    /// Pen or mouse went down on a sign, or shows a place: nothing is written then.
    Press m_sign;
    bool onSign(CanvasItem& canvas, const QPointF& scenePos);
    /// @return true if the event was about that
    bool followSign(const QPointF& scenePos, bool released);

    bool m_uiTouched = false;       ///< Qt Quick knows of a finger
    bool m_passing = false;
};
