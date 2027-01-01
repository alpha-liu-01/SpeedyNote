// ============================================================================
// WindowsServices - Colours, the title bar, the keyboard on the screen, and no drawings
// of Windows' own under the pen
// ============================================================================

#include "AppPalette.h"
#include "PlatformServices.h"
#include "WindowsKeyboard.h"

#include <QAbstractNativeEventFilter>
#include <QApplication>
#include <QColor>
#include <QFont>
#include <QInputMethod>
#include <QLineF>
#include <QLocale>
#include <QSettings>
#include <QTimer>
#include <QWindow>

#include <windows.h>
#include <windowsx.h>

#include <cwchar>

namespace {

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

        // Something to write in gets the focus, or loses it; it may be the next one's at once
        m_typeTimer.setSingleShot(true);
        connect(&m_typeTimer, &QTimer::timeout, this, [this] {
            if (!QInputMethod::queryFocusObject(Qt::ImEnabled, {}).toBool()) {
                m_doneTimer.start(150);
            } else if (m_byHand) {
                m_doneTimer.stop();
                m_keyboard.want(QGuiApplication::focusWindow(), true);
            }
        });
        m_doneTimer.setSingleShot(true);
        connect(&m_doneTimer, &QTimer::timeout, this, [this] {
            if (!QInputMethod::queryFocusObject(Qt::ImEnabled, {}).toBool()) {
                m_keyboard.want(QGuiApplication::focusWindow(), false);
            }
        });
        connect(&app, &QGuiApplication::focusObjectChanged, this, [this] { m_typeTimer.start(0); });
    }

    void showKeyboard() override { m_typeTimer.start(0); }

    Power power() const override
    {
        SYSTEM_POWER_STATUS status;
        if (!GetSystemPowerStatus(&status) || (status.BatteryFlag & 128) != 0 || status.BatteryLifePercent > 100) {
            return {};  // no battery
        }
        return {int(status.BatteryLifePercent), status.ACLineStatus == 1, status.SystemStatusFlag == 1};
    }

    void applyLook(bool dark) override
    {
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

    /// Only if one of the contrast themes is on
    Contrast contrast() const override
    {
        HIGHCONTRASTW now{};
        now.cbSize = sizeof(now);
        if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(now), &now, 0) || !(now.dwFlags & HCF_HIGHCONTRASTON)) {
            return {};
        }
        const auto color = [](int which) {
            const COLORREF c = GetSysColor(which);
            return QColor(GetRValue(c), GetGValue(c), GetBValue(c));
        };
        return {color(COLOR_WINDOW), color(COLOR_WINDOWTEXT), color(COLOR_HIGHLIGHT), color(COLOR_HIGHLIGHTTEXT), color(COLOR_HOTLIGHT)};
    }

    /// Windows 11. Before that it is light or dark, which Qt says.
    void colorTitleBar(QWindow* window, const QColor& back, const QColor& text) override
    {
        using SetAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        static const auto setAttribute = reinterpret_cast<SetAttribute>(reinterpret_cast<void*>(
            GetProcAddress(LoadLibraryW(L"dwmapi.dll"), "DwmSetWindowAttribute")));
        if (!setAttribute || QGuiApplication::platformName() != QLatin1String("windows")) {
            return;
        }
        // With a contrast theme, or if the user wants title bars in the accent colour, they are as Windows makes them
        const QSettings settings(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\DWM"),
                                 QSettings::NativeFormat);
        const bool own = !contrast().back.isValid() && settings.value(QStringLiteral("ColorPrevalence")).toInt() == 0;
        constexpr COLORREF usual = 0xFFFFFFFF;  // DWMWA_COLOR_DEFAULT
        constexpr DWORD captionColor = 35, textColor = 36;
        const COLORREF colors[] = {own ? RGB(back.red(), back.green(), back.blue()) : usual,
                                   own ? RGB(text.red(), text.green(), text.blue()) : usual};
        const HWND handle = reinterpret_cast<HWND>(window->winId());
        setAttribute(handle, captionColor, &colors[0], sizeof(COLORREF));
        setAttribute(handle, textColor, &colors[1], sizeof(COLORREF));
    }

    void windowShown(QWindow* window) override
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
            if ((msg->message == WM_SETTINGCHANGE && msg->lParam != 0
                 && std::wcscmp(reinterpret_cast<const wchar_t*>(msg->lParam), L"ImmersiveColorSet") == 0)
                || (msg->message == WM_SETTINGCHANGE && msg->wParam == SPI_SETHIGHCONTRAST)
                || msg->message == WM_THEMECHANGED || msg->message == WM_SYSCOLORCHANGE) {
                m_lookTimer.start();  // every window gets the message
            }
            if (msg->message == WM_POINTERDOWN) {
                POINTER_INPUT_TYPE by = PT_POINTER;
                GetPointerType(GET_POINTERID_WPARAM(msg->wParam), &by);
                m_byHand = by == PT_TOUCH || by == PT_PEN;
                m_down = {GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};  // msg->pt is where the cursor still is
            } else if (msg->message == WM_LBUTTONDOWN && (GetMessageExtraInfo() & 0xFFFFFF00) != 0xFF515700) {
                m_byHand = false;  // a real mouse
            } else if (msg->message == WM_POINTERUP && m_byHand && isOnText(*msg)) {
                m_typeTimer.start(0);  // it may have been sent away, and the focus stays where it was
            }
        }
        return false;
    }

private:
    /// A tap on what has the focus
    bool isOnText(const MSG& up) const
    {
        const QWindow* window = QGuiApplication::focusWindow();
        POINT at{GET_X_LPARAM(up.lParam), GET_Y_LPARAM(up.lParam)};
        if (!window || QLineF(m_down.x, m_down.y, at.x, at.y).length() > 20) {
            return false;
        }
        ScreenToClient(up.hwnd, &at);
        return QGuiApplication::inputMethod()->inputItemClipRectangle().contains(QPointF(at.x, at.y) / window->devicePixelRatio());
    }

    QTimer m_lookTimer;
    QTimer m_typeTimer;
    QTimer m_doneTimer;
    WindowsKeyboard m_keyboard{[this](bool shown, const QRectF& where) { emit keyboardShown(shown, where); }};
    bool m_byHand = false;  // the last press: a finger or the pen
    POINT m_down{};
};

} // namespace

std::unique_ptr<PlatformServices> makePlatformServices()
{
    return std::make_unique<WindowsServices>();
}
