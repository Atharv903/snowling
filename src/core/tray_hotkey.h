#pragma once

#include <windows.h>
#include <shellapi.h>
#include <cstdint>
#include <vector>

namespace snowling {

struct SnowlingConfig;
struct MonitorInfo;

enum class TrayCommand : uint16_t {
    None = 0,
    TogglePause,
    IntensityFlurry,
    IntensitySnowfall,
    IntensityBlizzard,
    AnchorLeft,
    AnchorNearTray,
    AnchorRandom,
    QualityAuto,
    QualityLow,
    QualityMed,
    QualityHigh,
    FpsAuto,
    Fps30,
    Fps60,
    ToggleWindowSnow,
    ToggleSnowman,
    ToggleFrost,
    ToggleIcicles,
    ToggleGusts,
    ToggleSwirl,
    TogglePoof,
    ToggleSparkles,
    ToggleSlowMelt,
    ToggleBird,
    ToggleAutostart,
    ClearSnow,
    ToggleDebugHud,
    ToggleDebugOutlines,
    CycleFrostGrowth,
    CycleFrostDebugView,
    Quit,
    MonitorToggleBase = 500 // 500 + monitorIdx
};

// Manages system tray icon, full settings context menu, Ctrl+Alt+S global hotkey,
// and HKCU Run autostart registry key.
class TrayController {
public:
    ~TrayController();

    bool Init(HWND msgHwnd);
    void Shutdown();

    void UpdateTooltip(bool paused, const wchar_t* reason = nullptr);
    void ShowContextMenu(
        HWND hwnd,
        bool paused,
        const SnowlingConfig& cfg,
        const std::vector<MonitorInfo>& monitors,
        UINT& outSelectedCmd);

    static bool SetStartWithWindows(bool enable);
    static bool IsStartWithWindowsEnabled();

    static constexpr UINT kTrayCallbackMsg     = WM_APP + 101;
    static constexpr int  kHotkeyPauseId       = 1;
    static constexpr int  kHotkeyFrostGrowthId = 2;
    static constexpr int  kHotkeyFrostDebugId  = 3;

private:
    HICON CreateProceduralSnowflakeIcon();

    HWND            m_hwnd = nullptr;
    HICON           m_icon = nullptr;
    NOTIFYICONDATAW m_nid{};
    bool            m_added = false;
    bool            m_hotkeyRegistered = false;
};

} // namespace snowling
