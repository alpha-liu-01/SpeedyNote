// ============================================================================
// ScreenWatch - Implementation
// ============================================================================

#include "ScreenWatch.h"

#ifndef Q_OS_WIN

std::unique_ptr<ScreenWatch> ScreenWatch::start(const QPoint&) { return nullptr; }
qint64 ScreenWatch::nowNs() { return 0; }

#else

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <atomic>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace {

qint64 toNs(qint64 ticks)
{
    static const qint64 perSecond = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return qint64(f.QuadPart);
    }();
    return ticks / perSecond * 1000000000 + ticks % perSecond * 1000000000 / perSecond;
}

class DesktopWatch final : public ScreenWatch {
public:
    ~DesktopWatch() override { stop(); }

    bool open(const QPoint& screenPx)
    {
        ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
            return false;
        }
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT a = 0; factory->EnumAdapters1(a, &adapter) == S_OK; ++a) {
            ComPtr<IDXGIOutput> output;
            for (UINT o = 0; adapter->EnumOutputs(o, &output) == S_OK; ++o) {
                DXGI_OUTPUT_DESC desc;
                output->GetDesc(&desc);
                const RECT& r = desc.DesktopCoordinates;
                if (screenPx.x() < r.left || screenPx.x() >= r.right || screenPx.y() < r.top
                    || screenPx.y() >= r.bottom) {
                    continue;
                }
                ComPtr<IDXGIOutput1> output1;
                if (FAILED(output.As(&output1))
                    || FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
                                                nullptr, 0, D3D11_SDK_VERSION, &m_device, nullptr,
                                                &m_context))
                    || FAILED(output1->DuplicateOutput(m_device.Get(), &m_duplication))) {
                    return false;
                }
                // The picture comes as the panel scans it, before any rotation
                const int x = screenPx.x() - r.left, y = screenPx.y() - r.top;
                const int w = r.right - r.left, h = r.bottom - r.top;
                switch (desc.Rotation) {
                case DXGI_MODE_ROTATION_ROTATE90: m_at = {y, w - 1 - x}; break;
                case DXGI_MODE_ROTATION_ROTATE180: m_at = {w - 1 - x, h - 1 - y}; break;
                case DXGI_MODE_ROTATION_ROTATE270: m_at = {h - 1 - y, x}; break;
                default: m_at = {x, y}; break;
                }
                m_thread = std::thread([this] { run(); });
                return true;
            }
        }
        return false;
    }

    QVector<Sample> stop() override
    {
        m_stop = true;
        if (m_thread.joinable()) {
            m_thread.join();
        }
        return m_samples;
    }

private:
    void run()
    {
        ComPtr<ID3D11Texture2D> pixel;
        while (!m_stop) {
            DXGI_OUTDUPL_FRAME_INFO info;
            ComPtr<IDXGIResource> resource;
            const HRESULT hr = m_duplication->AcquireNextFrame(50, &info, &resource);
            if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
                continue;
            }
            if (FAILED(hr)) {
                return;  // the session was locked, the mode changed
            }
            ComPtr<ID3D11Texture2D> screen;
            // Without a time only the mouse pointer moved
            if (info.LastPresentTime.QuadPart != 0 && SUCCEEDED(resource.As(&screen))) {
                if (!pixel) {
                    D3D11_TEXTURE2D_DESC desc;
                    screen->GetDesc(&desc);
                    desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = 1;
                    desc.Usage = D3D11_USAGE_STAGING;
                    desc.BindFlags = desc.MiscFlags = 0;
                    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &pixel))) {
                        return;
                    }
                }
                const D3D11_BOX box{UINT(m_at.x()), UINT(m_at.y()), 0,
                                    UINT(m_at.x() + 1), UINT(m_at.y() + 1), 1};
                m_context->CopySubresourceRegion(pixel.Get(), 0, 0, 0, 0, screen.Get(), 0, &box);
                D3D11_MAPPED_SUBRESOURCE map;
                if (SUCCEEDED(m_context->Map(pixel.Get(), 0, D3D11_MAP_READ, 0, &map))) {
                    const auto* bgra = static_cast<const uchar*>(map.pData);
                    m_samples.append({toNs(info.LastPresentTime.QuadPart),
                                      QColor(bgra[2], bgra[1], bgra[0])});
                    m_context->Unmap(pixel.Get(), 0);
                }
            }
            m_duplication->ReleaseFrame();
        }
    }

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<IDXGIOutputDuplication> m_duplication;
    QPoint m_at;
    std::atomic_bool m_stop{false};
    QVector<Sample> m_samples;  // the thread's until it has ended
    std::thread m_thread;
};

} // namespace

std::unique_ptr<ScreenWatch> ScreenWatch::start(const QPoint& screenPx)
{
    auto watch = std::make_unique<DesktopWatch>();
    return watch->open(screenPx) ? std::move(watch) : nullptr;
}

qint64 ScreenWatch::nowNs()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return toNs(t.QuadPart);
}

#endif
