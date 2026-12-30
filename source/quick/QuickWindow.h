#pragma once

// ============================================================================
// QuickWindow - a window of the app, for Qt Quick (alpha3 4.4)
// ============================================================================
// On Wayland the window that Qt Quick draws lies in front of a plain one that fills
// the frame: KWin then hands the frames to the screen faster. On a Mali-T860 that is
// 57 frames per second instead of 30. Keys and the focus go to the plain one, which
// passes them on. Elsewhere there is only one window.
// ============================================================================

#include <QObject>
#include <QPointer>
#include <QSizeF>

#include <functional>

class QQuickItem;
class QQuickWindow;
class QWindow;

class QuickWindow final : public QObject {
public:
    explicit QuickWindow(QObject* parent = nullptr);
    ~QuickWindow() override;

    /// Has the items.
    QQuickWindow* content() const { return m_content; }
    /// Has the title, the size and the state, and is what the user closes.
    QWindow* frame() const;

    /// @p item always has the size of the window, and goes on below it as far as @p below says.
    void setItem(QQuickItem* item, std::function<qreal(const QSizeF&)> below = {});
    /// What @p below says is something else now.
    void fit();

    void show();
    void showFullScreen();
    void hide();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    class Frame;

    QPointer<QQuickWindow> m_content;
    QPointer<QQuickItem> m_item;
    std::function<qreal(const QSizeF&)> m_below;
    Frame* m_frame = nullptr;
};
