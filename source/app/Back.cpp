// ============================================================================
// Back - Implementation
// ============================================================================

#include "Back.h"

#include "../MainWindow.h"
#include "../platform/PlatformServices.h"
#include "../ui/launcher/Launcher.h"

#include <QApplication>
#include <QKeyEvent>

namespace Back {

static std::function<bool()> s_handler;

void setHandler(std::function<bool()> handler) { s_handler = std::move(handler); }

bool go()
{
    QWidget* open = QApplication::activePopupWidget();
    if (!open) {
        open = QApplication::activeModalWidget();
    }
    if (open) {
        // Menus and dialogs know Escape, but not Back.
        QWidget* focus = open->focusWidget();
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(focus ? focus : open, &escape);
        return true;
    }

    if (s_handler) {
        return s_handler() || PlatformServices::instance().toBackground();
    }

    // Only one of the two is shown.
    const auto windows = QApplication::topLevelWidgets();
    for (QWidget* window : windows) {
        if (!window->isVisible()) {
            continue;
        }
        if (auto* notebooks = qobject_cast<MainWindow*>(window); notebooks && notebooks->goBack()) {
            return true;
        }
        if (auto* launcher = qobject_cast<Launcher*>(window); launcher && launcher->goBack()) {
            return true;
        }
    }
    return PlatformServices::instance().toBackground();
}

} // namespace Back
