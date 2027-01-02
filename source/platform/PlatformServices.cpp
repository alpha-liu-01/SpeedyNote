// ============================================================================
// PlatformServices - What is the same on every desktop, Linux and macOS
// ============================================================================

#include "PlatformServices.h"

#include "AppPalette.h"
#include "SystemNotification.h"

// Android and HarmonyOS are Linux as well
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID) && !defined(Q_OS_HARMONY)
#define SPEEDYNOTE_XDG_PORTAL
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>

#include <fcntl.h>
#endif
#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <unistd.h>
#endif

#include <QApplication>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPalette>
#include <QProcess>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QUrl>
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

#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(Q_OS_WIN) && !defined(Q_OS_HARMONY) && !defined(Q_OS_MACOS) \
    && !defined(Q_OS_LINUX)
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

std::optional<bool> PlatformServices::isDark() const { return {}; }

PlatformServices::Scheme PlatformServices::scheme() const { return {}; }
PlatformServices::Contrast PlatformServices::contrast() const { return {}; }

QImage PlatformServices::symbol(const QString&, const QColor&, int) const { return {}; }

void PlatformServices::setWindowColor(const QColor&, bool, bool) {}

void PlatformServices::windowShown(QWindow*) {}

Qt::WindowFlags PlatformServices::windowFlags() const { return {}; }

void PlatformServices::colorTitleBar(QWindow*, const QColor&, const QColor&) {}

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

void PlatformServices::showKeyboard() {}

void PlatformServices::makesRoomForKeyboard() {}

bool PlatformServices::toBackground()
{
    return false;
}

bool PlatformServices::canKeepAwake() const { return false; }

void PlatformServices::keepAwake(bool) {}

void PlatformServices::tick() {}

PlatformServices::Power PlatformServices::power() const { return {}; }

qint64 PlatformServices::memory() const
{
#ifdef Q_OS_WIN
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    return GlobalMemoryStatusEx(&status) ? qint64(status.ullTotalPhys) : 0;
#else
    const long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);
    return pages > 0 && size > 0 ? qint64(pages) * size : 0;
#endif
}

// ===== Files =====

void PlatformServices::takeFiles() {}
bool PlatformServices::canShare() const
{
    return false;
}

void PlatformServices::share(const QStringList&, const QString&, const QString&) {}

void PlatformServices::pickPdf(const QString& title, const QString& folder, const Picked& done)
{
    auto* const dialog = new QFileDialog(
        nullptr, title, folder, QCoreApplication::translate("MainWindow", "PDF Files (*.pdf);;All Files (*)"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::ExistingFile);
    connect(dialog, &QFileDialog::fileSelected, dialog, [done](const QString& file) {
        if (!file.isEmpty()) {
            done(file, QFileInfo(file).absolutePath());
        }
    });
    dialog->open();
}

// ===== Deleting =====

bool PlatformServices::recycle(const QString& path)
{
#ifdef SPEEDYNOTE_XDG_PORTAL
    if (QFile::exists(QStringLiteral("/.flatpak-info"))) {
        // Qt would put it into a bin inside the sandbox, which nobody ever sees
        const int file = ::open(QFile::encodeName(path).constData(), O_PATH | O_CLOEXEC);
        if (file < 0) {
            return false;
        }
        QDBusMessage call = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.portal.Desktop"), QStringLiteral("/org/freedesktop/portal/desktop"),
            QStringLiteral("org.freedesktop.portal.Trash"), QStringLiteral("TrashFile"));
        call << QVariant::fromValue(QDBusUnixFileDescriptor(file));
        ::close(file);  // it has made a copy
        const QDBusReply<uint> done = QDBusConnection::sessionBus().call(call);
        return done.isValid() && done.value() == 1 && !QFileInfo::exists(path);
    }
#endif
#ifdef Q_OS_WIN
    // Elsewhere Windows deletes for good, without saying so
    const QString disk = QDir::toNativeSeparators(QStorageInfo(path).rootPath());
    if (GetDriveTypeW(reinterpret_cast<const wchar_t*>(disk.utf16())) != DRIVE_FIXED) {
        return false;
    }
#endif
    return QFile::moveToTrash(path);
}

void PlatformServices::showInFileManager(const QString& path)
{
#if defined(Q_OS_WIN)
    QProcess explorer;
    explorer.setProgram(QStringLiteral("explorer.exe"));
    explorer.setNativeArguments(QStringLiteral("/select,\"%1\"").arg(QDir::toNativeSeparators(path)));
    explorer.startDetached();
#elif defined(Q_OS_MACOS)
    QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-R"), path});
#else
#ifdef SPEEDYNOTE_XDG_PORTAL
    // Most file managers can do it, and select the file
    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("/org/freedesktop/FileManager1"),
        QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("ShowItems"));
    call << QStringList{QUrl::fromLocalFile(path).toString()} << QString();
    auto* const answer = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call), this);
    connect(answer, &QDBusPendingCallWatcher::finished, this, [path](QDBusPendingCallWatcher* watcher) {
        if (watcher->isError()) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).path()));
        }
        watcher->deleteLater();
    });
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).path()));
#endif
#endif
}

void PlatformServices::pickNotebooks(const PickedNotebooks&) {}

void PlatformServices::pickFiles(const QString& title, const QString& what, const QStringList& suffixes, const PickedFiles& done)
{
    auto* const dialog = new QFileDialog(nullptr, title, QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
                                         QStringLiteral("%1 (*.%2)").arg(what, suffixes.join(QStringLiteral(" *."))));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::ExistingFiles);
    connect(dialog, &QFileDialog::accepted, dialog, [done, dialog] { done(dialog->selectedFiles(), false); });
    dialog->open();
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
