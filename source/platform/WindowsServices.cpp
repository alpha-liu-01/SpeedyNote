// ============================================================================
// WindowsServices - Dark mode, and no drawings of Windows' own under the pen
// ============================================================================

#include "AppPalette.h"
#include "PlatformServices.h"

#include <QAbstractNativeEventFilter>
#include <QApplication>
#include <QFont>
#include <QSettings>
#include <QTimer>
#include <QWidget>

#include <windows.h>

#include <cwchar>

namespace {

bool isWindows11()
{
    return QSysInfo::kernelVersion().split(QLatin1Char('.')).value(2).toInt() >= 22000;
}

class WindowsServices final : public PlatformServices, public QAbstractNativeEventFilter
{
public:
    void start(QApplication& app) override
    {
        if (isDark() || !isWindows11()) {
            applyLook();
        }

        QFont font(QStringLiteral("Segoe UI"), 9);
        font.setStyleHint(QFont::SansSerif);
        // Full hinting snaps glyphs to integer pixel boundaries, causing
        // inconsistent character spacing from accumulated rounding errors.
        // Affects Qt5 (GDI engine) and Qt6 (DirectWrite) on older Windows versions.
        font.setHintingPreference(QFont::PreferNoHinting);
        font.setFamilies({QStringLiteral("Segoe UI"), QStringLiteral("Dengxian"),
                          QStringLiteral("Microsoft YaHei"), QStringLiteral("SimHei")});
        app.setFont(font);

        app.installNativeEventFilter(this);
        m_lookTimer.setSingleShot(true);
        m_lookTimer.setInterval(100);  // the registry follows the message
        connect(&m_lookTimer, &QTimer::timeout, this, [this] {
            applyLook();
            emit lookChanged();
        });
    }

    bool isDark() const override
    {
        const QSettings settings(
            QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"),
            QSettings::NativeFormat);
        return settings.value(QStringLiteral("AppsUseLightTheme"), 1).toInt() == 0;  // absent before Windows 10 1809
    }

    void windowShown(QWidget* window) override
    {
        // Windows draws rings where the pen taps, over the ink and later than it.
        // Fingers keep theirs. From PR #397 by wanan522z. Looked up at run time,
        // because Windows 7 doesn't have it.
        using SetFeedback = BOOL(WINAPI*)(HWND, FEEDBACK_TYPE, DWORD, UINT32, const VOID*);
        static const auto setFeedback = reinterpret_cast<SetFeedback>(reinterpret_cast<void*>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowFeedbackSetting")));
        if (!setFeedback || QGuiApplication::platformName() != QLatin1String("windows")) {
            return;
        }
        const BOOL off = FALSE;
        for (const FEEDBACK_TYPE type : {FEEDBACK_PEN_TAP, FEEDBACK_PEN_DOUBLETAP,
                                         FEEDBACK_PEN_PRESSANDHOLD, FEEDBACK_PEN_RIGHTTAP}) {
            setFeedback(reinterpret_cast<HWND>(window->winId()), type, 0, sizeof(off), &off);
        }
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    bool nativeEventFilter(const QByteArray& type, void* message, qintptr*) override
#else
    bool nativeEventFilter(const QByteArray& type, void* message, long*) override
#endif
    {
        if (type == "windows_generic_MSG") {
            const MSG* msg = static_cast<const MSG*>(message);
            if (msg->message == WM_SETTINGCHANGE && msg->lParam != 0
                && std::wcscmp(reinterpret_cast<const wchar_t*>(msg->lParam), L"ImmersiveColorSet") == 0) {
                m_lookTimer.start();  // every window gets the message
            }
        }
        return false;
    }

private:
    void applyLook()
    {
        const bool dark = isDark();
        if (!isWindows11()) {
            // The old style ignores palettes.
            QApplication::setStyle(dark ? QStringLiteral("Fusion") : QStringLiteral("windowsvista"));
        }
        QApplication::setPalette(dark ? AppPalette::dark() : QPalette());
    }

    QTimer m_lookTimer;
};

} // namespace

std::unique_ptr<PlatformServices> makePlatformServices()
{
    return std::make_unique<WindowsServices>();
}
