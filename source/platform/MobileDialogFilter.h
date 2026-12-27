#pragma once

#include <QDialog>
#include <QEvent>
#include <QPointer>
#include <QScreen>
#include <QTimer>

/**
 * @brief Event filter that maximizes top-level QDialog windows on mobile.
 *
 * Android: on some OEM skins (notably Samsung One UI), Qt's QDialog windows
 * are placed behind the main activity window, making them invisible while
 * still blocking input (modal). This makes the app appear frozen. The deferred
 * raise handles skins that process the show event asynchronously and override
 * the initial z-order.
 *
 * iOS: every top-level QWindow is a QUIView inside a single UIWindow, without
 * decorations or any move/resize implementation, so whatever geometry a dialog
 * requests is final -- the user cannot adjust it, not even with a pencil.
 * Maximizing also keeps desktop-sized dialogs from overflowing a narrow Split
 * View or Stage Manager window.
 *
 * Qt::WindowMaximized rather than Qt::WindowFullScreen is deliberate:
 * QIOSWindow derives the maximized geometry from availableGeometry()
 * intersected with the current UIWindow bounds, so the dialog stays inside the
 * safe area and follows multitasking resizes.
 */
class MobileDialogFilter : public QObject
{
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* obj, QEvent* event) override
    {
        if (event->type() == QEvent::Show) {
            auto* dialog = qobject_cast<QDialog*>(obj);
            if (dialog && dialog->isWindow()) {
                // Desktop-oriented size constraints would keep the dialog from
                // filling the window, and neither platform offers a way to
                // resize it by hand.
                dialog->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
                if (QScreen* screen = dialog->screen()) {
                    const QSize avail = screen->availableGeometry().size();
                    dialog->setMinimumSize(
                        qMin(dialog->minimumWidth(), avail.width()),
                        qMin(dialog->minimumHeight(), avail.height()));
                }
                dialog->setWindowState(dialog->windowState() | Qt::WindowMaximized);
                dialog->raise();
                dialog->activateWindow();
#ifdef Q_OS_ANDROID
                QPointer<QDialog> guard(dialog);
                QTimer::singleShot(50, dialog, [guard]() {
                    if (guard) {
                        guard->raise();
                        guard->activateWindow();
                    }
                });
#endif
            }
        }
        return QObject::eventFilter(obj, event);
    }
};
