// ============================================================================
// PlatformServices - What is the same on every desktop, Linux and macOS
// ============================================================================

#include "PlatformServices.h"

#include "AppPalette.h"
#include "SystemNotification.h"
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
#include "../ui/dialogs/BatchImportDialog.h"
#endif

#include <QApplication>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPalette>
#include <QWidget>
#include <QWindow>

namespace {

PlatformServices* s_replacement = nullptr;

} // namespace

PlatformServices& PlatformServices::instance()
{
    // Never deleted: windows may still ask while the app ends.
    static PlatformServices* const services = makePlatformServices().release();
    return s_replacement ? *s_replacement : *services;
}

void PlatformServices::replace(PlatformServices* other)
{
    s_replacement = other;
}

#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(Q_OS_WIN) && !defined(Q_OS_HARMONY)
std::unique_ptr<PlatformServices> makePlatformServices()
{
    return std::make_unique<PlatformServices>();
}
#endif

// ===== Start and look =====

void PlatformServices::start(QApplication&) {}

bool PlatformServices::isPaletteDark()
{
    return QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
}

void PlatformServices::usePalette(const QPalette& palette)
{
    m_ownPalette = true;
    QApplication::setPalette(palette);
}

void PlatformServices::clearLook()
{
    if (m_ownPalette) {
        m_ownPalette = false;
        QApplication::setPalette(QPalette());
    }
}

void PlatformServices::applyLook(bool dark)
{
    clearLook();
    if (isPaletteDark() != dark) {
        usePalette(dark ? AppPalette::dark() : AppPalette::light(QColor(0, 120, 215), Qt::white));
    }
}

QColor PlatformServices::accent() const { return {}; }

void PlatformServices::setWindowColor(const QColor&, bool, bool) {}

void PlatformServices::windowShown(QWidget*) {}

QMargins PlatformServices::safeArea(const QWindow* window) const
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    return window ? window->safeAreaMargins() : QMargins();
#else
    Q_UNUSED(window);
    return {};
#endif
}

// ===== Window =====

void PlatformServices::setFullScreen(QWidget* window, bool on)
{
    // Not showNormal(): that would forget that the window was maximized.
    const Qt::WindowStates state = window->windowState();
    window->setWindowState(on ? state | Qt::WindowFullScreen : state & ~Qt::WindowFullScreen);
    window->show();
}

bool PlatformServices::toBackground()
{
    return false;
}

// ===== Files =====

void PlatformServices::takeFiles() {}
bool PlatformServices::canShare() const
{
    return false;
}

void PlatformServices::share(const QStringList&, const QString&, const QString&) {}

void PlatformServices::pickPdf(QWidget* parent, const QString& title, const QString& folder, const Picked& done)
{
    const QString file = QFileDialog::getOpenFileName(
        parent, title, folder, QCoreApplication::translate("MainWindow", "PDF Files (*.pdf);;All Files (*)"));
    if (!file.isEmpty()) {
        done(file, QFileInfo(file).absolutePath());
    }
}

void PlatformServices::pickNotebooks(QWidget* parent, const PickedNotebooks& done)
{
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
    QString folder;
    const QStringList files = BatchImportDialog::getImportFiles(parent, &folder);
    if (!files.isEmpty() && !folder.isEmpty()) {
        done(files, folder);
    }
#else
    Q_UNUSED(parent);
    Q_UNUSED(done);
#endif
}

// ===== Notifications =====

bool PlatformServices::canNotify() const
{
    return SystemNotification::isAvailable();
}

void PlatformServices::notify(Notice about, const QString& title, const QString& text, bool success)
{
    SystemNotification::show(about == Notice::Export ? SystemNotification::Type::Export
                                                     : SystemNotification::Type::Import,
                             title, text, success);
}

// ===== Touch and pen =====

InputSystem::Fingers PlatformServices::fingers() const
{
    return {};
}

bool PlatformServices::fingerPositions(const CanvasHost&, QPointF&, QPointF&) const
{
    return false;
}

bool PlatformServices::penIsEraser() const
{
    return false;
}

void PlatformServices::setPointer(const QCursor*) {}
