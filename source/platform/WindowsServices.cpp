// ============================================================================
// WindowsServices - Colours, and no drawings of Windows' own under the pen
// ============================================================================

#include "AppPalette.h"
#include "PlatformServices.h"

#include <QAbstractNativeEventFilter>
#include <QApplication>
#include <QColor>
#include <QFont>
#include <QLocale>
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

/// Windows' own fonts, Segoe UI first. The same characters look different in
/// Chinese, Japanese and Korean, so the language of the system decides which
/// font comes next; the others follow for what it lacks.
QStringList systemFonts()
{
    const QString chinese = QStringLiteral("Microsoft YaHei UI"), traditional = QStringLiteral("Microsoft JhengHei UI"),
                  japanese = QStringLiteral("Yu Gothic UI"), korean = QStringLiteral("Malgun Gothic");
    QStringList fonts{QStringLiteral("Segoe UI")};
    for (const QString& language : QLocale::system().uiLanguages()) {
        if (language.startsWith(QLatin1String("zh"))) {
            const bool hant = language.contains(QLatin1String("Hant")) || language.contains(QLatin1String("TW"))
                || language.contains(QLatin1String("HK")) || language.contains(QLatin1String("MO"));
            fonts << (hant ? traditional : chinese);
        } else if (language.startsWith(QLatin1String("ja"))) {
            fonts << japanese;
        } else if (language.startsWith(QLatin1String("ko"))) {
            fonts << korean;
        }
    }
    fonts << chinese << traditional << japanese << korean;
    fonts.removeDuplicates();
    return fonts;
}

class WindowsServices final : public PlatformServices, public QAbstractNativeEventFilter
{
public:
    void start(QApplication& app) override
    {
        QFont font(QStringLiteral("Segoe UI"), 9);
        font.setStyleHint(QFont::SansSerif);
        // Full hinting snaps glyphs to integer pixel boundaries, causing
        // inconsistent character spacing from accumulated rounding errors.
        // Affects Qt5 (GDI engine) and Qt6 (DirectWrite) on older Windows versions.
        font.setHintingPreference(QFont::PreferNoHinting);
        font.setFamilies(systemFonts());
        app.setFont(font);

        app.installNativeEventFilter(this);
        m_lookTimer.setSingleShot(true);
        m_lookTimer.setInterval(100);  // the registry follows the message
        connect(&m_lookTimer, &QTimer::timeout, this, &PlatformServices::lookChanged);
    }

    void applyLook(bool dark) override
    {
        if (!isWindows11()) {
            // The old style ignores palettes.
            const QString style = dark ? QStringLiteral("Fusion") : QStringLiteral("windowsvista");
            if (m_style != style) {
                m_style = style;
                QApplication::setStyle(style);
            }
        }
        if (dark) {
            usePalette(AppPalette::dark());
        } else {
            clearLook();
        }
    }

    QColor accent() const override
    {
        const QSettings settings(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\DWM"),
                                 QSettings::NativeFormat);
        const QVariant stored = settings.value(QStringLiteral("AccentColor"));
        if (!stored.isValid()) {
            return {};
        }
        const quint32 abgr = quint32(stored.toLongLong());
        return QColor(int(abgr & 0xff), int(abgr >> 8 & 0xff), int(abgr >> 16 & 0xff));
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
    QString m_style;
    QTimer m_lookTimer;
};

} // namespace

std::unique_ptr<PlatformServices> makePlatformServices()
{
    return std::make_unique<WindowsServices>();
}
