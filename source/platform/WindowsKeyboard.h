#pragma once

#include <QPointF>
#include <QRectF>
#include <QtGlobal>

#include <functional>

class QWindow;

// ============================================================================
// WindowsKeyboard - The keyboard on the screen (Windows 10 and 11)
// ============================================================================
// Windows brings it only for the text fields that it knows, and Qt's aren't among them.
// So it is asked for: when a finger or the pen touches something to write in. Not on a
// computer with a keyboard, unless the user wants it there (Settings > Time & language >
// Typing > Touch keyboard).
// ============================================================================

class WindowsKeyboard
{
public:
    /// It has come or gone; where it is, in the window
    using Shown = std::function<void(bool shown, const QRectF& where)>;
    explicit WindowsKeyboard(Shown shown);
    ~WindowsKeyboard();
    Q_DISABLE_COPY(WindowsKeyboard)

    /// The user is about to write, or has stopped. Asks Windows; shown() tells what became of it.
    void want(QWindow* window, bool on);

    /// Whether to ask at all, from what Windows knows about the computer
    struct Computer {
        int setting = 1;        // TouchKeyboardTapInvoke: 0 never, 1 without a keyboard, 2 always
        bool slate = false;     // folded over or without its keyboard
        bool desktop = false;
    };
    static bool isWanted(const Computer& computer)
    {
        return computer.setting == 2 || (computer.setting == 1 && computer.slate && !computer.desktop);
    }
    static Computer computer();

private:
    struct Pane;
    Pane* m_pane = nullptr;
    Shown m_shown;
};
