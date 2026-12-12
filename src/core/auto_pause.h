#pragma once

#include <windows.h>
#include <vector>

namespace snowling {

struct MonitorInfo;

struct PowerAndSessionState {
    bool sessionLocked = false;
    bool displayOff = false;
    bool batterySaverOn = false;
    bool onBattery = false;
    bool remoteSession = false;
    bool fullscreenAppActive = false;
    bool userPaused = false;

    bool ShouldAutoPause() const {
        return userPaused || sessionLocked || displayOff || batterySaverOn ||
               remoteSession || fullscreenAppActive;
    }
};

// Monitors fullscreen apps/games/videos, session lock, display off, battery saver,
// AC/DC power state, RDP, and applies EcoQoS when running on battery.
class AutoPauseMonitor {
public:
    ~AutoPauseMonitor();

    bool Init(HWND msgHwnd);
    void Shutdown();

    // Handle WM_WTSSESSION_CHANGE and WM_POWERBROADCAST messages
    void OnSessionChange(WPARAM wParam);
    void OnPowerBroadcast(WPARAM wParam, LPARAM lParam);

    // Periodic check (~2-4 Hz): SHQueryUserNotificationState + foreground-covers-monitor
    void PollFullscreenAndRemote(const std::vector<MonitorInfo>& monitors);

    const PowerAndSessionState& State() const { return m_state; }
    void SetUserPaused(bool paused) { m_state.userPaused = paused; }

private:
    void ApplyEcoQoS(bool enable);
    bool CheckForegroundCoversMonitor(const std::vector<MonitorInfo>& monitors) const;

    HWND m_hwnd = nullptr;
    HPOWERNOTIFY m_powDisplay = nullptr;
    HPOWERNOTIFY m_powSaver = nullptr;
    HPOWERNOTIFY m_powAcDc = nullptr;
    bool m_wtsRegistered = false;
    bool m_ecoQosActive = false;
    int  m_fullscreenStreak = 0;
    PowerAndSessionState m_state{};
};

} // namespace snowling
