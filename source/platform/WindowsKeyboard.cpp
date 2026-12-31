// ============================================================================
// WindowsKeyboard - Implementation
// ============================================================================

#include "WindowsKeyboard.h"

#include <QDebug>
#include <QPointer>
#include <QSettings>
#include <QTimer>
#include <QWindow>

#include <windows.h>
#include <powerbase.h>
#include <shobjidl.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.ui.viewmanagement.h>
#include <inputpaneinterop.h>

#include <atomic>

namespace View = ABI::Windows::UI::ViewManagement;
using Handler = ABI::Windows::Foundation::ITypedEventHandler<View::InputPane*, View::InputPaneVisibilityEventArgs*>;

namespace {

class OnPane final : public Handler
{
public:
    explicit OnPane(std::function<void()> then) : m_then(std::move(then)) {}
    virtual ~OnPane() = default;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override
    {
        if (id == __uuidof(IUnknown) || id == __uuidof(Handler)) {
            *out = static_cast<Handler*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_users; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG left = --m_users;
        if (left == 0) {
            delete this;
        }
        return left;
    }
    HRESULT STDMETHODCALLTYPE Invoke(View::IInputPane*, View::IInputPaneVisibilityEventArgs*) override
    {
        m_then();
        return S_OK;
    }

private:
    std::atomic<ULONG> m_users{1};
    std::function<void()> m_then;
};

/// In the window. get_OccludedRect() has units of its own: 1.4 pixels at 150 %.
QRectF whereIsIt(const QWindow* window, HWND handle)
{
    IFrameworkInputPane* pane = nullptr;
    RECT on{};
    if (SUCCEEDED(CoCreateInstance(__uuidof(FrameworkInputPane), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IFrameworkInputPane),
                                   reinterpret_cast<void**>(&pane)))) {
        pane->Location(&on);
        pane->Release();
    }
    POINT corner{on.left, on.top};
    ScreenToClient(handle, &corner);
    const qreal dpr = window->devicePixelRatio();
    return {corner.x / dpr, corner.y / dpr, (on.right - on.left) / dpr, (on.bottom - on.top) / dpr};
}

} // namespace

/// That of one window
struct WindowsKeyboard::Pane {
    QPointer<QWindow> window;
    HWND handle = nullptr;
    View::IInputPane* pane = nullptr;
    View::IInputPane2* asks = nullptr;
    EventRegistrationToken showing{}, hiding{};
    bool shown = false;
    QTimer later;  // also what the events of Windows are answered with, so that they never outlive it

    ~Pane()
    {
        if (pane) {
            pane->remove_Showing(showing);
            pane->remove_Hiding(hiding);
            pane->Release();
        }
        if (asks) {
            asks->Release();
        }
    }
};

WindowsKeyboard::WindowsKeyboard(Shown shown)
    : m_shown(std::move(shown))
{
}

WindowsKeyboard::~WindowsKeyboard()
{
    delete m_pane;
}

WindowsKeyboard::Computer WindowsKeyboard::computer()
{
    const QSettings typing(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\TabletTip\\1.7"), QSettings::NativeFormat);
    Computer now;
    // Before Windows 11 23H2 it was a switch: also with a keyboard
    now.setting = typing.value(QStringLiteral("TouchKeyboardTapInvoke"),
                               typing.value(QStringLiteral("EnableDesktopModeAutoInvoke")).toInt() == 1 ? 2 : 1).toInt();
    now.slate = GetSystemMetrics(SM_CONVERTIBLESLATEMODE) == 0;
    const POWER_PLATFORM_ROLE role = PowerDeterminePlatformRoleEx(POWER_PLATFORM_ROLE_V2);
    now.desktop = role != PlatformRoleSlate && role != PlatformRoleMobile;
    return now;
}

void WindowsKeyboard::want(QWindow* window, bool on)
{
    if (const Computer it = computer(); on && !isWanted(it)) {
        qDebug() << "[Keyboard] not wanted: setting" << it.setting << "slate" << it.slate << "desktop" << it.desktop;
        return;
    }
    const HWND handle = window ? reinterpret_cast<HWND>(window->winId()) : nullptr;
    if (on && handle && (!m_pane || m_pane->handle != handle)) {
        delete m_pane;
        m_pane = new Pane;
        m_pane->window = window;
        m_pane->handle = handle;
        const std::wstring name(RuntimeClass_Windows_UI_ViewManagement_InputPane);
        HSTRING_HEADER header;
        HSTRING text = nullptr;
        IInputPaneInterop* interop = nullptr;
        if (SUCCEEDED(WindowsCreateStringReference(name.c_str(), UINT32(name.size()), &header, &text))
            && SUCCEEDED(RoGetActivationFactory(text, __uuidof(IInputPaneInterop), reinterpret_cast<void**>(&interop)))) {
            interop->GetForWindow(handle, __uuidof(View::IInputPane), reinterpret_cast<void**>(&m_pane->pane));
            interop->Release();
        }
        if (m_pane->pane) {
            m_pane->pane->QueryInterface(__uuidof(View::IInputPane2), reinterpret_cast<void**>(&m_pane->asks));
            QTimer* later = &m_pane->later;
            later->setSingleShot(true);
            QObject::connect(later, &QTimer::timeout, later, [this] {
                ABI::Windows::Foundation::Rect covered{};
                if (!m_pane->window || FAILED(m_pane->pane->get_OccludedRect(&covered))) {
                    return;
                }
                const QRectF where = covered.Height > 0 ? whereIsIt(m_pane->window, m_pane->handle) : QRectF();
                qDebug() << "[Keyboard]" << where << "of" << m_pane->window->size();
                m_pane->shown = !where.isEmpty();
                m_shown(m_pane->shown, where);
            });
            // Windows calls them on the thread of the window
            const auto look = [later] { later->start(0); };
            auto* handler = new OnPane(look);
            m_pane->pane->add_Showing(handler, &m_pane->showing);
            m_pane->pane->add_Hiding(handler, &m_pane->hiding);
            handler->Release();
        } else {
            qDebug() << "[Keyboard] Windows has none for this window";
        }
    }
    // Asked to go while it isn't there, it would go as soon as it comes
    if (m_pane && m_pane->asks && (on || m_pane->shown)) {
        boolean done = false;
        on ? m_pane->asks->TryShow(&done) : m_pane->asks->TryHide(&done);
        qDebug() << "[Keyboard]" << (on ? "asked for:" : "asked to go:") << bool(done);
    }
}
