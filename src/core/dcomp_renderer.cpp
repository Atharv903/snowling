#include "core/dcomp_renderer.h"
#include "core/debug_hud.h"
#include "core/logger.h"
#include "core/window_tracker.h"
#include "weather/weather_module.h"

#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace snowling {

namespace {
constexpr wchar_t kOverlayClassName[] = L"SnowlingOverlayWindowClass";
} // namespace

DCompRenderer::~DCompRenderer() {
    Shutdown();
}

LRESULT CALLBACK DCompRenderer::OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCHITTEST:
        // Belt-and-braces click-through alongside WS_EX_TRANSPARENT | WS_EX_LAYERED
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_CLOSE:
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

bool DCompRenderer::Init(HINSTANCE hInstance, const std::vector<MonitorInfo>& monitors, OverlayBackend backend) {
    m_hInstance = hInstance;
    m_backend = backend;

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = OverlayWndProc;
    wc.hInstance     = hInstance;
    wc.lpszClassName = kOverlayClassName;
    m_wndClass = RegisterClassExW(&wc);
    if (!m_wndClass && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        Logger::Error(L"RegisterClassExW failed: %lu", GetLastError());
        return false;
    }

    if (!CreateDeviceAndDComp()) {
        return false;
    }

    return RebuildMonitors(monitors);
}

void DCompRenderer::Shutdown() {
    DestroyAllSurfaces();
    for (auto& t : m_gpuTimers) {
        t.disjoint.Reset();
        t.start.Reset();
        t.end.Reset();
        t.pending = false;
    }
    m_premulBlend.Reset();
    m_frameCB.Reset();
    m_dcomp.Reset();
    if (m_ctx) {
        m_ctx->ClearState();
        m_ctx->Flush();
    }
    m_ctx.Reset();
    m_device.Reset();
    m_adapter.Reset();
    m_dxgiFactory.Reset();

    if (m_wndClass && m_hInstance) {
        UnregisterClassW(kOverlayClassName, m_hInstance);
        m_wndClass = 0;
    }
}

bool DCompRenderer::CreateDeviceAndDComp() {
    UINT factoryFlags = 0;
#if defined(_DEBUG)
    factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
#endif

    HRESULT hr = CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_dxgiFactory));
    if (FAILED(hr)) {
        hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&m_dxgiFactory));
    }
    if (FAILED(hr)) {
        Logger::Error(L"CreateDXGIFactory2 failed: 0x%08X", hr);
        return false;
    }

    UINT deviceFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#if defined(_DEBUG)
    deviceFlags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    static constexpr D3D_FEATURE_LEVEL kLevels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0
    };

    // Pick lowest-power hardware adapter via DXGI 1.6 preference so hybrid laptops
    // keep the discrete GPU asleep.
    Microsoft::WRL::ComPtr<IDXGIAdapter1> candidate;
    for (UINT i = 0;
         m_dxgiFactory->EnumAdapterByGpuPreference(
             i, DXGI_GPU_PREFERENCE_MINIMUM_POWER, IID_PPV_ARGS(&candidate)) != DXGI_ERROR_NOT_FOUND;
         ++i)
    {
        DXGI_ADAPTER_DESC1 desc{};
        candidate->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
            candidate.Reset();
            continue;
        }

        D3D_FEATURE_LEVEL chosenLevel{};
        hr = D3D11CreateDevice(
            candidate.Get(),
            D3D_DRIVER_TYPE_UNKNOWN,
            nullptr,
            deviceFlags,
            kLevels,
            ARRAYSIZE(kLevels),
            D3D11_SDK_VERSION,
            &m_device,
            &chosenLevel,
            &m_ctx);

        if (FAILED(hr) && (deviceFlags & D3D11_CREATE_DEVICE_DEBUG)) {
            deviceFlags &= ~D3D11_CREATE_DEVICE_DEBUG;
            hr = D3D11CreateDevice(
                candidate.Get(),
                D3D_DRIVER_TYPE_UNKNOWN,
                nullptr,
                deviceFlags,
                kLevels,
                ARRAYSIZE(kLevels),
                D3D11_SDK_VERSION,
                &m_device,
                &chosenLevel,
                &m_ctx);
        }

        if (SUCCEEDED(hr)) {
            candidate.As(&m_adapter);
            m_adapterName = desc.Description;
            Logger::Info(L"Selected DXGI_GPU_PREFERENCE_MINIMUM_POWER adapter: %s (Vendor 0x%04X, Device 0x%04X)",
                         m_adapterName.c_str(), desc.VendorId, desc.DeviceId);
            break;
        }
        candidate.Reset();
    }

    if (!m_device) {
        Logger::Error(L"Failed to create D3D11 device on any hardware adapter.");
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    hr = m_device.As(&dxgiDevice);
    if (FAILED(hr)) {
        Logger::Error(L"Query IDXGIDevice failed: 0x%08X", hr);
        return false;
    }

    hr = DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(&m_dcomp));
    if (FAILED(hr)) {
        Logger::Error(L"DCompositionCreateDevice failed: 0x%08X", hr);
        return false;
    }

    // Shared FrameCB (b0)
    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth      = sizeof(FrameCBData);
    cbDesc.Usage          = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    hr = m_device->CreateBuffer(&cbDesc, nullptr, &m_frameCB);
    if (FAILED(hr)) {
        Logger::Error(L"CreateBuffer(FrameCB) failed: 0x%08X", hr);
        return false;
    }

    // Standard premultiplied-alpha blend state: out = src + dst * (1 - src.a)
    D3D11_BLEND_DESC blendDesc{};
    blendDesc.RenderTarget[0].BlendEnable           = TRUE;
    blendDesc.RenderTarget[0].SrcBlend              = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOp               = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].SrcBlendAlpha         = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOpAlpha          = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    hr = m_device->CreateBlendState(&blendDesc, &m_premulBlend);
    if (FAILED(hr)) {
        Logger::Error(L"CreateBlendState failed: 0x%08X", hr);
        return false;
    }

    CreateGpuTimerQueries();
    return true;
}

bool DCompRenderer::CreateGpuTimerQueries() {
    D3D11_QUERY_DESC qDisjoint{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    D3D11_QUERY_DESC qTime{ D3D11_QUERY_TIMESTAMP, 0 };
    for (auto& t : m_gpuTimers) {
        if (FAILED(m_device->CreateQuery(&qDisjoint, &t.disjoint)) ||
            FAILED(m_device->CreateQuery(&qTime, &t.start)) ||
            FAILED(m_device->CreateQuery(&qTime, &t.end))) {
            return false;
        }
        t.pending = false;
    }
    return true;
}

bool DCompRenderer::CreateWindowForMonitor(MonitorSurface& surface) {
    const RECT& r = surface.info.boundsPx;
    const int w = r.right - r.left;
    // Inset bottom by 2 px so Windows 11 Shell's fullscreen/Do-Not-Disturb detector
    // never misclassifies our overlay as a fullscreen app/game (avoiding DND ping-pong).
    const int h = std::max(1, static_cast<int>(r.bottom - r.top) - 2);
    surface.info.boundsPx.bottom = r.top + h;
    surface.info.heightDip = static_cast<float>(h) / surface.info.dpiScale;

    DWORD exStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT;
    if (m_backend == OverlayBackend::DComp) {
        exStyle |= WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP;
    } else if (m_backend == OverlayBackend::DCompNoLayered) {
        exStyle |= WS_EX_NOREDIRECTIONBITMAP;
    } else {
        exStyle |= WS_EX_LAYERED; // UpdateLayeredWindow fallback
    }

    surface.hwnd = CreateWindowExW(
        exStyle,
        kOverlayClassName,
        L"SnowlingOverlay",
        WS_POPUP,
        r.left, r.top, w, h,
        nullptr, nullptr, m_hInstance, nullptr);

    if (!surface.hwnd) {
        Logger::Error(L"CreateWindowExW failed: %lu", GetLastError());
        return false;
    }

    ShowWindow(surface.hwnd, SW_SHOWNOACTIVATE);
    surface.visible = true;
    return true;
}

bool DCompRenderer::CreateSwapChainForSurface(MonitorSurface& surface) {
    const UINT w = static_cast<UINT>(std::max<LONG>(1, surface.info.boundsPx.right - surface.info.boundsPx.left));
    const UINT h = static_cast<UINT>(std::max<LONG>(1, surface.info.boundsPx.bottom - surface.info.boundsPx.top));

    if (m_backend == OverlayBackend::UpdateLayeredWindow) {
        D3D11_TEXTURE2D_DESC rtDesc{};
        rtDesc.Width      = w;
        rtDesc.Height     = h;
        rtDesc.MipLevels  = 1;
        rtDesc.ArraySize  = 1;
        rtDesc.Format     = DXGI_FORMAT_B8G8R8A8_UNORM;
        rtDesc.SampleDesc = { 1, 0 };
        rtDesc.Usage      = D3D11_USAGE_DEFAULT;
        rtDesc.BindFlags  = D3D11_BIND_RENDER_TARGET;
        if (FAILED(m_device->CreateTexture2D(&rtDesc, nullptr, &surface.backBuffer))) return false;
        if (FAILED(m_device->CreateRenderTargetView(surface.backBuffer.Get(), nullptr, &surface.rtv))) return false;

        rtDesc.Usage          = D3D11_USAGE_STAGING;
        rtDesc.BindFlags      = 0;
        rtDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(m_device->CreateTexture2D(&rtDesc, nullptr, &surface.stagingTex))) return false;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth       = static_cast<LONG>(w);
        bmi.bmiHeader.biHeight      = -static_cast<LONG>(h); // top-down
        bmi.bmiHeader.biPlanes      = 1;
        bmi.bmiHeader.biBitCount    = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        HDC screenDc = GetDC(nullptr);
        surface.memDc = CreateCompatibleDC(screenDc);
        surface.dibBitmap = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &surface.dibBits, nullptr, 0);
        ReleaseDC(nullptr, screenDc);
        if (!surface.memDc || !surface.dibBitmap || !surface.dibBits) return false;
        surface.oldBitmap = SelectObject(surface.memDc, surface.dibBitmap);

        Logger::Info(L"Created ULW fallback surface for %s: %ux%u px (DPI %u, %.2fx, %.1f Hz)",
                     surface.info.deviceName.c_str(), w, h,
                     surface.info.dpiX, surface.info.dpiScale, surface.info.refreshHz);
        return true;
    }

    DXGI_SWAP_CHAIN_DESC1 scDesc{};
    scDesc.Width       = w;
    scDesc.Height      = h;
    scDesc.Format      = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.SampleDesc  = { 1, 0 };
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = 3; // Triple buffering avoids DWM front-buffer contention
    scDesc.Scaling     = DXGI_SCALING_STRETCH;
    scDesc.SwapEffect  = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    scDesc.AlphaMode   = DXGI_ALPHA_MODE_PREMULTIPLIED;
    scDesc.Flags       = 0; // Paced cleanly by DwmFlush() without waitable timeout stalls

    Microsoft::WRL::ComPtr<IDXGISwapChain1> sc1;
    HRESULT hr = m_dxgiFactory->CreateSwapChainForComposition(m_device.Get(), &scDesc, nullptr, &sc1);
    if (FAILED(hr)) {
        Logger::Error(L"CreateSwapChainForComposition failed (%ux%u): 0x%08X", w, h, hr);
        return false;
    }

    hr = sc1.As(&surface.swapChain);
    if (FAILED(hr)) {
        Logger::Error(L"Query IDXGISwapChain3 failed: 0x%08X", hr);
        return false;
    }

    hr = surface.swapChain->GetBuffer(0, IID_PPV_ARGS(&surface.backBuffer));
    if (FAILED(hr)) {
        Logger::Error(L"SwapChain GetBuffer(0) failed: 0x%08X", hr);
        return false;
    }

    hr = m_device->CreateRenderTargetView(surface.backBuffer.Get(), nullptr, &surface.rtv);
    if (FAILED(hr)) {
        Logger::Error(L"CreateRenderTargetView failed: 0x%08X", hr);
        return false;
    }

    hr = m_dcomp->CreateTargetForHwnd(surface.hwnd, TRUE, &surface.dcompTarget);
    if (FAILED(hr)) {
        Logger::Error(L"DComp CreateTargetForHwnd failed: 0x%08X", hr);
        return false;
    }

    hr = m_dcomp->CreateVisual(&surface.dcompVisual);
    if (FAILED(hr)) {
        Logger::Error(L"DComp CreateVisual failed: 0x%08X", hr);
        return false;
    }

    hr = surface.dcompVisual->SetContent(surface.swapChain.Get());
    if (FAILED(hr)) {
        Logger::Error(L"DComp SetContent failed: 0x%08X", hr);
        return false;
    }

    hr = surface.dcompTarget->SetRoot(surface.dcompVisual.Get());
    if (FAILED(hr)) {
        Logger::Error(L"DComp SetRoot failed: 0x%08X", hr);
        return false;
    }

    Logger::Info(L"Created overlay surface for %s: %ux%u px (DPI %u, %.2fx, %.1f Hz)",
                 surface.info.deviceName.c_str(), w, h,
                 surface.info.dpiX, surface.info.dpiScale, surface.info.refreshHz);
    return true;
}

void DCompRenderer::ReleaseSurfaceSwapChain(MonitorSurface& surface) {
    if (surface.dcompTarget) {
        surface.dcompTarget->SetRoot(nullptr);
    }
    if (surface.dcompVisual) {
        surface.dcompVisual->SetContent(nullptr);
    }
    if (surface.waitableObject) {
        CloseHandle(surface.waitableObject);
        surface.waitableObject = nullptr;
    }
    if (surface.memDc) {
        if (surface.oldBitmap) {
            SelectObject(surface.memDc, surface.oldBitmap);
            surface.oldBitmap = nullptr;
        }
        DeleteDC(surface.memDc);
        surface.memDc = nullptr;
    }
    if (surface.dibBitmap) {
        DeleteObject(surface.dibBitmap);
        surface.dibBitmap = nullptr;
    }
    surface.dibBits = nullptr;
    surface.stagingTex.Reset();
    surface.rtv.Reset();
    surface.backBuffer.Reset();
    surface.swapChain.Reset();
    surface.dcompVisual.Reset();
    surface.dcompTarget.Reset();
}

void DCompRenderer::DestroyAllSurfaces() {
    for (auto& s : m_surfaces) {
        ReleaseSurfaceSwapChain(s);
        if (s.hwnd) {
            DestroyWindow(s.hwnd);
            s.hwnd = nullptr;
        }
    }
    m_surfaces.clear();
    if (m_dcomp) {
        m_dcomp->Commit();
    }
}

bool DCompRenderer::RebuildMonitors(const std::vector<MonitorInfo>& monitors) {
    DestroyAllSurfaces();
    m_surfaces.reserve(monitors.size());

    for (size_t i = 0; i < monitors.size(); ++i) {
        const auto& mon = monitors[i];
        if (!mon.enabled) {
            continue;
        }
        MonitorSurface surface;
        surface.info = mon;
        surface.sourceMonitorIndex = static_cast<uint32_t>(i);
        if (!CreateWindowForMonitor(surface) || !CreateSwapChainForSurface(surface)) {
            if (surface.hwnd) {
                DestroyWindow(surface.hwnd);
            }
            return false;
        }
        m_surfaces.push_back(std::move(surface));
    }

    if (m_dcomp) {
        m_dcomp->Commit();
    }
    m_suspended = false;
    return true;
}

bool DCompRenderer::SuspendRendering() {
    if (m_suspended) {
        return true;
    }
    for (auto& s : m_surfaces) {
        if (s.hwnd && s.visible) {
            ShowWindow(s.hwnd, SW_HIDE);
            s.visible = false;
        }
        ReleaseSurfaceSwapChain(s);
    }
    if (m_ctx) {
        m_ctx->ClearState();
        m_ctx->Flush();
    }
    if (m_dcomp) {
        m_dcomp->Commit();
    }
    m_suspended = true;
    Logger::Info(L"Overlay suspended (windows hidden, swap chains released).");
    return true;
}

bool DCompRenderer::ResumeRendering(const std::vector<MonitorInfo>& monitors) {
    if (!m_suspended) {
        return true;
    }
    return RebuildMonitors(monitors);
}

void DCompRenderer::ReassertTopmost() {
    if (m_suspended) {
        return;
    }
    for (const auto& s : m_surfaces) {
        if (s.hwnd && s.visible) {
            // Skip SetWindowPos if already at the very top of z-order to avoid DWM flicker
            if (GetWindow(s.hwnd, GW_HWNDPREV) == nullptr) {
                continue;
            }
            SetWindowPos(s.hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOREDRAW | SWP_NOSENDCHANGING);
        }
    }
}

void DCompRenderer::WaitForNextFrame(DWORD timeoutMs) {
    if (m_suspended || m_surfaces.empty()) {
        return;
    }
    if (m_surfaces[0].waitableObject) {
        WaitForSingleObjectEx(m_surfaces[0].waitableObject, timeoutMs, TRUE);
    }
}

bool DCompRenderer::RenderFrame(
    IWeatherModule* module,
    const WorldSnapshot& world,
    const std::vector<MonitorWindowsSnapshot>& windowsPerMon,
    DebugHud* hud,
    bool showHud,
    bool showOutlines,
    const DebugHudMetrics& hudMetrics,
    float targetFps,
    FramePerfStats& outStats,
    const std::wstring* dumpBmpPath)
{
    outStats = {};
    if (m_suspended || m_surfaces.empty() || !module) {
        return true;
    }

    LARGE_INTEGER freq{}, cpuStart{}, cpuEnd{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cpuStart);

    // Harvest previous frame GPU timestamp if ready
    const uint32_t readIdx = 1u - m_timerWriteIdx;
    auto& readTimer = m_gpuTimers[readIdx];
    if (readTimer.pending) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjointData{};
        UINT64 t0 = 0, t1 = 0;
        if (m_ctx->GetData(readTimer.disjoint.Get(), &disjointData, sizeof(disjointData), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            m_ctx->GetData(readTimer.start.Get(), &t0, sizeof(t0), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            m_ctx->GetData(readTimer.end.Get(), &t1, sizeof(t1), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
            if (!disjointData.Disjoint && disjointData.Frequency > 0 && t1 >= t0) {
                outStats.gpuFrameMs = (static_cast<double>(t1 - t0) * 1000.0) / static_cast<double>(disjointData.Frequency);
                outStats.gpuTimingValid = true;
            }
            readTimer.pending = false;
        }
    }

    auto& writeTimer = m_gpuTimers[m_timerWriteIdx];
    const bool startGpuTimer = !writeTimer.pending && writeTimer.disjoint;
    if (startGpuTimer) {
        m_ctx->Begin(writeTimer.disjoint.Get());
        m_ctx->End(writeTimer.start.Get());
    }

    static constexpr float kClearTransparent[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    static constexpr float kBlendFactor[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

    uint32_t totalDrawCalls = 0;

    for (size_t i = 0; i < m_surfaces.size(); ++i) {
        auto& s = m_surfaces[i];
        if (!s.rtv || (!s.swapChain && m_backend != OverlayBackend::UpdateLayeredWindow)) {
            continue;
        }

        const UINT pxW = static_cast<UINT>(s.info.boundsPx.right - s.info.boundsPx.left);
        const UINT pxH = static_cast<UINT>(s.info.boundsPx.bottom - s.info.boundsPx.top);

        D3D11_VIEWPORT vp{};
        vp.Width    = static_cast<float>(pxW);
        vp.Height   = static_cast<float>(pxH);
        vp.MaxDepth = 1.0f;
        m_ctx->RSSetViewports(1, &vp);

        ID3D11RenderTargetView* rtvs[] = { s.rtv.Get() };
        m_ctx->OMSetRenderTargets(1, rtvs, nullptr);
        m_ctx->OMSetBlendState(m_premulBlend.Get(), kBlendFactor, 0xFFFFFFFF);
        m_ctx->ClearRenderTargetView(s.rtv.Get(), kClearTransparent);

        // Update FrameCB once per monitor
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_ctx->Map(m_frameCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            auto* cb = static_cast<FrameCBData*>(mapped.pData);
            std::memset(cb, 0, sizeof(*cb));
            cb->viewportDip[0] = s.info.widthDip;
            cb->viewportDip[1] = s.info.heightDip;
            cb->dpiScale       = s.info.dpiScale;
            cb->time           = static_cast<float>(world.wrappedTimeSec);
            MonitorManager::PhysicalPointToMonitorDip(s.info, world.cursorPx, cb->cursorDip[0], cb->cursorDip[1]);
            float prevCx = 0.0f, prevCy = 0.0f;
            MonitorManager::PhysicalPointToMonitorDip(s.info, world.prevCursorPx, prevCx, prevCy);
            float invDt = world.dt > 1e-4f ? (1.0f / world.dt) : 60.0f;
            cb->cursorVelDip[0] = (cb->cursorDip[0] - prevCx) * invDt;
            cb->cursorVelDip[1] = (cb->cursorDip[1] - prevCy) * invDt;
            cb->swirlEnabled   = world.swirlEnabled ? 1.0f : 0.0f;
            cb->intensityScale = world.intensityScale;
            module->FillFrameCB(s.sourceMonitorIndex, *cb);
            m_ctx->Unmap(m_frameCB.Get(), 0);
        }

        const MonitorWindowsSnapshot* winSnap =
            (s.sourceMonitorIndex < windowsPerMon.size()) ? &windowsPerMon[s.sourceMonitorIndex] : nullptr;

        MonitorRenderContext rc{};
        rc.monitorIndex = s.sourceMonitorIndex;
        rc.monitor      = &s.info;
        rc.windows      = winSnap;
        rc.ctx          = m_ctx.Get();
        rc.rtv          = s.rtv.Get();
        rc.frameCB      = m_frameCB.Get();

        module->RenderFar(rc, world);
        module->RenderWindowStack(rc, world);
        // Restore standard premultiplied blend state in case punch-out changed it
        m_ctx->OMSetBlendState(m_premulBlend.Get(), kBlendFactor, 0xFFFFFFFF);
        module->RenderNear(rc, world);

        if (hud && (showHud || showOutlines)) {
            DebugHudMetrics localMetrics = hudMetrics;
            localMetrics.drawCalls = rc.drawCallCount;
            // Show Perf HUD on primary surface (index 0), outlines on all monitors
            hud->Render(m_ctx.Get(), m_frameCB.Get(), showHud && (i == 0), showOutlines,
                        localMetrics, winSnap, rc.drawCallCount);
        }

        totalDrawCalls += rc.drawCallCount;
    }

    if (startGpuTimer) {
        m_ctx->End(writeTimer.end.Get());
        m_ctx->End(writeTimer.disjoint.Get());
        writeTimer.pending = true;
        m_timerWriteIdx = readIdx;
    }

    if (dumpBmpPath && !dumpBmpPath->empty()) {
        DumpBackbufferBmp(*dumpBmpPath);
    }

    for (size_t i = 0; i < m_surfaces.size(); ++i) {
        auto& s = m_surfaces[i];
        if (m_backend == OverlayBackend::UpdateLayeredWindow) {
            if (s.hwnd && s.stagingTex && s.backBuffer && s.memDc && s.dibBits) {
                m_ctx->CopyResource(s.stagingTex.Get(), s.backBuffer.Get());
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (SUCCEEDED(m_ctx->Map(s.stagingTex.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
                    const UINT w = static_cast<UINT>(s.info.boundsPx.right - s.info.boundsPx.left);
                    const UINT h = static_cast<UINT>(s.info.boundsPx.bottom - s.info.boundsPx.top);
                    const UINT rowBytes = w * 4;
                    auto* dst = static_cast<uint8_t*>(s.dibBits);
                    const auto* src = static_cast<const uint8_t*>(mapped.pData);
                    if (mapped.RowPitch == rowBytes) {
                        std::memcpy(dst, src, static_cast<size_t>(rowBytes) * h);
                    } else {
                        for (UINT y = 0; y < h; ++y) {
                            std::memcpy(dst + y * rowBytes, src + y * mapped.RowPitch, rowBytes);
                        }
                    }
                    m_ctx->Unmap(s.stagingTex.Get(), 0);

                    POINT ptDst{ s.info.boundsPx.left, s.info.boundsPx.top };
                    SIZE  sz{ static_cast<LONG>(w), static_cast<LONG>(h) };
                    POINT ptSrc{ 0, 0 };
                    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
                    UpdateLayeredWindow(s.hwnd, nullptr, &ptDst, &sz, s.memDc, &ptSrc, 0, &bf, ULW_ALPHA);
                }
            }
            continue;
        }

        if (!s.swapChain) {
            continue;
        }
        HRESULT hrPresent = s.swapChain->Present(0, (i == 0) ? 0u : DXGI_PRESENT_DO_NOT_WAIT);
        if (hrPresent == DXGI_ERROR_WAS_STILL_DRAWING) {
            hrPresent = S_OK;
        }

        if (hrPresent == DXGI_ERROR_DEVICE_REMOVED || hrPresent == DXGI_ERROR_DEVICE_RESET) {
            Logger::Error(L"DXGI Present device lost: 0x%08X", hrPresent);
            return false;
        }
    }

    QueryPerformanceCounter(&cpuEnd);
    outStats.cpuFrameMs = (static_cast<double>(cpuEnd.QuadPart - cpuStart.QuadPart) * 1000.0) /
                          static_cast<double>(freq.QuadPart);
    outStats.drawCalls = totalDrawCalls;

    // Pace to DWM's composition vblank (e.g. 1 flush for 60fps @ 60Hz, 2 flushes for 30fps @ 60Hz)
    if (!m_surfaces.empty()) {
        const float clampedTarget = std::max(1.0f, targetFps);
        const int flushes = std::clamp(
            static_cast<int>(std::lround(m_surfaces[0].info.refreshHz / clampedTarget)), 1, 4);
        for (int f = 0; f < flushes; ++f) {
            DwmFlush();
        }
    }
    return true;
}

bool DCompRenderer::DumpBackbufferBmp(const std::wstring& path) {
    if (m_surfaces.empty() || !m_surfaces[0].backBuffer) {
        return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    m_surfaces[0].backBuffer->GetDesc(&desc);
    desc.Usage          = D3D11_USAGE_STAGING;
    desc.BindFlags      = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags      = 0;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &staging))) {
        return false;
    }
    m_ctx->CopyResource(staging.Get(), m_surfaces[0].backBuffer.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return false;
    }

    const uint32_t w = desc.Width;
    const uint32_t h = desc.Height;
    const uint32_t stride = w * 4;
    std::vector<uint8_t> outPixels(static_cast<size_t>(stride) * h);

    // Composite premultiplied BGRA over a simulated dark-blue desktop wallpaper (#1B2538)
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* srcRow = static_cast<const uint8_t*>(mapped.pData) + y * mapped.RowPitch;
        uint8_t* dstRow = outPixels.data() + (h - 1 - y) * stride; // BMP bottom-up
        for (uint32_t x = 0; x < w; ++x) {
            float b = srcRow[x * 4 + 0] / 255.0f;
            float g = srcRow[x * 4 + 1] / 255.0f;
            float r = srcRow[x * 4 + 2] / 255.0f;
            float a = srcRow[x * 4 + 3] / 255.0f;
            float invA = 1.0f - a;
            uint8_t ob = static_cast<uint8_t>(std::clamp((b + (56.0f / 255.0f) * invA) * 255.0f, 0.0f, 255.0f));
            uint8_t og = static_cast<uint8_t>(std::clamp((g + (37.0f / 255.0f) * invA) * 255.0f, 0.0f, 255.0f));
            uint8_t or_ = static_cast<uint8_t>(std::clamp((r + (27.0f / 255.0f) * invA) * 255.0f, 0.0f, 255.0f));
            dstRow[x * 4 + 0] = ob;
            dstRow[x * 4 + 1] = og;
            dstRow[x * 4 + 2] = or_;
            dstRow[x * 4 + 3] = 255;
        }
    }
    m_ctx->Unmap(staging.Get(), 0);

    BITMAPFILEHEADER bfh{};
    BITMAPINFOHEADER bih{};
    bfh.bfType    = 0x4D42; // 'BM'
    bfh.bfOffBits = sizeof(bfh) + sizeof(bih);
    bfh.bfSize    = bfh.bfOffBits + static_cast<DWORD>(outPixels.size());
    bih.biSize        = sizeof(bih);
    bih.biWidth       = static_cast<LONG>(w);
    bih.biHeight      = static_cast<LONG>(h);
    bih.biPlanes      = 1;
    bih.biBitCount    = 32;
    bih.biCompression = BI_RGB;

    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) {
        return false;
    }
    fwrite(&bfh, sizeof(bfh), 1, f);
    fwrite(&bih, sizeof(bih), 1, f);
    fwrite(outPixels.data(), 1, outPixels.size(), f);
    fclose(f);
    return true;
}

} // namespace snowling
