#pragma once

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <dcomp.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include <vector>

#include "core/monitor_mgr.h"

namespace snowling {

class IWeatherModule;
class DebugHud;
struct DebugHudMetrics;
struct MonitorWindowsSnapshot;
struct WorldSnapshot;

enum class OverlayBackend : uint8_t {
    DComp = 0,
    DCompNoLayered = 1,
    UpdateLayeredWindow = 2
};

struct MonitorSurface {
    MonitorInfo                                       info;
    uint32_t                                          sourceMonitorIndex = 0;
    HWND                                              hwnd = nullptr;
    Microsoft::WRL::ComPtr<IDCompositionTarget>       dcompTarget;
    Microsoft::WRL::ComPtr<IDCompositionVisual>       dcompVisual;
    Microsoft::WRL::ComPtr<IDXGISwapChain3>           swapChain;
    HANDLE                                            waitableObject = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Texture2D>           backBuffer;
    Microsoft::WRL::ComPtr<ID3D11Texture2D>           stagingTex;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView>    rtv;
    HDC                                               memDc = nullptr;
    HBITMAP                                           dibBitmap = nullptr;
    HGDIOBJ                                           oldBitmap = nullptr;
    void*                                             dibBits = nullptr;
    bool                                              visible = false;
};

struct FramePerfStats {
    double   cpuFrameMs = 0.0;
    double   gpuFrameMs = 0.0;
    uint32_t drawCalls = 0;
    bool     gpuTimingValid = false;
};

// Owns D3D11 device (minimum-power hardware GPU), DirectComposition device,
// per-monitor overlay HWNDs, flip-model composition swap chains, and GPU timestamp queries.
class DCompRenderer {
public:
    ~DCompRenderer();

    bool Init(HINSTANCE hInstance, const std::vector<MonitorInfo>& monitors, OverlayBackend backend = OverlayBackend::DComp);
    void Shutdown();

    bool RebuildMonitors(const std::vector<MonitorInfo>& monitors);

    // Pause/resume support: hides HWNDs & releases swap chains so fullscreen apps get MPO/Flip
    bool SuspendRendering();
    bool ResumeRendering(const std::vector<MonitorInfo>& monitors);
    bool IsSuspended() const { return m_suspended; }

    // Re-assert HWND_TOPMOST (throttled externally to <= 2 Hz)
    void ReassertTopmost();

    // Wait on primary active monitor's frame-latency waitable object (with timeoutMs)
    void WaitForNextFrame(DWORD timeoutMs = 100);

    // Render all active monitors and present
    bool RenderFrame(
        IWeatherModule* module,
        const WorldSnapshot& world,
        const std::vector<MonitorWindowsSnapshot>& windowsPerMon,
        DebugHud* hud,
        bool showHud,
        bool showOutlines,
        const DebugHudMetrics& hudMetrics,
        float targetFps,
        FramePerfStats& outStats,
        const std::wstring* dumpBmpPath = nullptr);

    // Diagnostic helper (only used when --dump-frame CLI flag is passed):
    // copies monitor 0 backbuffer to a 32-bit BMP composited over a dark backdrop for inspection.
    bool DumpBackbufferBmp(const std::wstring& path);

    ID3D11Device*        Device() const { return m_device.Get(); }
    ID3D11DeviceContext* Context() const { return m_ctx.Get(); }
    const std::wstring&  AdapterName() const { return m_adapterName; }
    size_t               MonitorCount() const { return m_surfaces.size(); }
    const MonitorSurface* Surface(size_t idx) const { return idx < m_surfaces.size() ? &m_surfaces[idx] : nullptr; }

private:
    bool CreateDeviceAndDComp();
    bool CreateWindowForMonitor(MonitorSurface& surface);
    bool CreateSwapChainForSurface(MonitorSurface& surface);
    void ReleaseSurfaceSwapChain(MonitorSurface& surface);
    void DestroyAllSurfaces();
    bool CreateGpuTimerQueries();

    static LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HINSTANCE m_hInstance = nullptr;
    ATOM      m_wndClass = 0;

    Microsoft::WRL::ComPtr<IDXGIFactory6>       m_dxgiFactory;
    Microsoft::WRL::ComPtr<IDXGIAdapter4>       m_adapter;
    Microsoft::WRL::ComPtr<ID3D11Device>        m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_ctx;
    Microsoft::WRL::ComPtr<IDCompositionDevice> m_dcomp;
    Microsoft::WRL::ComPtr<ID3D11Buffer>        m_frameCB;
    Microsoft::WRL::ComPtr<ID3D11BlendState>    m_premulBlend;

    // Double-buffered GPU timestamp queries (read N-1 to avoid pipeline stalls)
    struct GpuTimerPair {
        Microsoft::WRL::ComPtr<ID3D11Query> disjoint;
        Microsoft::WRL::ComPtr<ID3D11Query> start;
        Microsoft::WRL::ComPtr<ID3D11Query> end;
        bool pending = false;
    };
    GpuTimerPair m_gpuTimers[2];
    uint32_t     m_timerWriteIdx = 0;

    std::vector<MonitorSurface> m_surfaces;
    std::wstring   m_adapterName;
    OverlayBackend m_backend = OverlayBackend::DComp;
    bool           m_suspended = false;
};

} // namespace snowling
