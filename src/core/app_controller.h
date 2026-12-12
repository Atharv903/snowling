#pragma once

#include <windows.h>
#include <cstdint>
#include <memory>
#include <string>

#include "core/auto_pause.h"
#include "core/config.h"
#include "core/dcomp_renderer.h"
#include "core/debug_hud.h"
#include "core/monitor_mgr.h"
#include "core/tray_hotkey.h"
#include "core/window_tracker.h"
#include "weather/snow/snow_module.h"

namespace snowling {

struct RunOptions {
    bool           verbose = false;
    bool           forceHud = false;
    bool           forceOutlines = false;
    bool           noAutoPause = false;
    bool           testSnowman = false;
    bool           forceBird = false;
    OverlayBackend backend = OverlayBackend::DComp;
    double         autoExitSeconds = 0.0;
    double       simTimeScale = 1.0;
    std::wstring dumpFramePath;
    int          dumpAtFrame = 60;
    int          intensityOverride = -1; // -1=use config
    float        frostGrowthOverride = -1.0f; // <0=use simulated time
    uint8_t      frostDebugMode = 0;          // 0=none, 1=height, 2=normals, 3=arrival, 4=wipe
};

// Central coordinator tying Win32 lifecycle, tray/hotkey, config, auto-pause,
// window tracking, DComp rendering, adaptive quality, and the active IWeatherModule.
class AppController {
public:
    ~AppController();

    bool Init(HINSTANCE hInstance, const RunOptions& opts);
    int  Run();
    void Shutdown();

private:
    static LRESULT CALLBACK MsgWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void HandleTrayCommand(UINT cmd);
    void ApplyMonitorMaskFromConfig();
    void UpdateAdaptiveQuality(double gpuMs, float targetFps, double wallDt);
    float ComputeTargetFps() const;
    float QueryIdleInputSeconds() const;

    HINSTANCE m_hInstance = nullptr;
    HWND      m_msgHwnd = nullptr;
    ATOM      m_msgClass = 0;

    RunOptions        m_opts{};
    SnowlingConfig    m_cfg{};
    MonitorManager    m_monMgr;
    DCompRenderer     m_renderer;
    AutoPauseMonitor  m_autoPause;
    TrayController    m_tray;
    WindowTracker     m_winTracker;
    DebugHud          m_hud;
    std::unique_ptr<SnowWeatherModule> m_snow;

    bool      m_running = true;
    bool      m_displayTopologyDirty = false;
    uint32_t  m_autoQualityLevel = 2; // 0=Low, 1=Med, 2=High
    double    m_highGpuAccumSec = 0.0;
    double    m_lowGpuAccumSec = 0.0;
    ULONGLONG m_lastTopmostMs = 0;
    ULONGLONG m_lastAutoPausePollMs = 0;
    uint64_t  m_lastWinGen = 0;
    float     m_frostGrowthOverride = -1.0f;
    uint8_t   m_frostDebugMode = 0;
    std::vector<MonitorWindowsSnapshot> m_testWinScratch;
};

} // namespace snowling
