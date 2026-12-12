#include "core/auto_pause.h"
#include "core/logger.h"
#include "core/monitor_mgr.h"

#include <dwmapi.h>
#include <powrprof.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <cstring>

namespace snowling {

namespace {

bool IsDesktopOrShellBackground(HWND hwnd) {
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) == 0) {
        return true;
    }
    return wcscmp(cls, L"Progman") == 0 ||
           wcscmp(cls, L"WorkerW") == 0 ||
           wcscmp(cls, L"Shell_TrayWnd") == 0 ||
           wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

} // namespace

AutoPauseMonitor::~AutoPauseMonitor() {
    Shutdown();
}

bool AutoPauseMonitor::Init(HWND msgHwnd) {
    m_hwnd = msgHwnd;

    if (m_hwnd) {
        m_wtsRegistered = WTSRegisterSessionNotification(m_hwnd, NOTIFY_FOR_THIS_SESSION) != FALSE;
        m_powDisplay = RegisterPowerSettingNotification(m_hwnd, &GUID_CONSOLE_DISPLAY_STATE, DEVICE_NOTIFY_WINDOW_HANDLE);
        m_powSaver   = RegisterPowerSettingNotification(m_hwnd, &GUID_POWER_SAVING_STATUS, DEVICE_NOTIFY_WINDOW_HANDLE);
        m_powAcDc    = RegisterPowerSettingNotification(m_hwnd, &GUID_ACDC_POWER_SOURCE, DEVICE_NOTIFY_WINDOW_HANDLE);
    }

    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps)) {
        m_state.onBattery = (sps.ACLineStatus == 0);
        m_state.batterySaverOn = (sps.SystemStatusFlag != 0);
    }
    m_state.remoteSession = GetSystemMetrics(SM_REMOTESESSION) != 0;
    ApplyEcoQoS(m_state.onBattery);
    return true;
}

void AutoPauseMonitor::Shutdown() {
    if (m_powDisplay) { UnregisterPowerSettingNotification(m_powDisplay); m_powDisplay = nullptr; }
    if (m_powSaver)   { UnregisterPowerSettingNotification(m_powSaver);   m_powSaver = nullptr; }
    if (m_powAcDc)    { UnregisterPowerSettingNotification(m_powAcDc);    m_powAcDc = nullptr; }
    if (m_wtsRegistered && m_hwnd) {
        WTSUnRegisterSessionNotification(m_hwnd);
        m_wtsRegistered = false;
    }
    ApplyEcoQoS(false);
    m_hwnd = nullptr;
}

void AutoPauseMonitor::OnSessionChange(WPARAM wParam) {
    switch (wParam) {
    case WTS_SESSION_LOCK:
        m_state.sessionLocked = true;
        break;
    case WTS_SESSION_UNLOCK:
        m_state.sessionLocked = false;
        break;
    case WTS_REMOTE_CONNECT:
        m_state.remoteSession = true;
        break;
    case WTS_REMOTE_DISCONNECT:
        m_state.remoteSession = (GetSystemMetrics(SM_REMOTESESSION) != 0);
        break;
    default:
        break;
    }
}

void AutoPauseMonitor::OnPowerBroadcast(WPARAM wParam, LPARAM lParam) {
    if (wParam != PBT_POWERSETTINGCHANGE || !lParam) {
        return;
    }
    const auto* pbs = reinterpret_cast<const POWERBROADCAST_SETTING*>(lParam);
    if (pbs->DataLength < sizeof(DWORD)) {
        return;
    }
    DWORD val = 0;
    std::memcpy(&val, pbs->Data, sizeof(DWORD));

    if (IsEqualGUID(pbs->PowerSetting, GUID_CONSOLE_DISPLAY_STATE)) {
        m_state.displayOff = (val == 0);
    } else if (IsEqualGUID(pbs->PowerSetting, GUID_POWER_SAVING_STATUS)) {
        m_state.batterySaverOn = (val != 0);
    } else if (IsEqualGUID(pbs->PowerSetting, GUID_ACDC_POWER_SOURCE)) {
        // 0 = AC, 1 = DC (Battery), 2 = Short-term UPS
        m_state.onBattery = (val == 1);
        ApplyEcoQoS(m_state.onBattery);
    }
}

void AutoPauseMonitor::ApplyEcoQoS(bool enable) {
    if (m_ecoQosActive == enable) {
        return;
    }
    PROCESS_POWER_THROTTLING_STATE ppt{};
    ppt.Version     = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    ppt.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    ppt.StateMask   = enable ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
    if (SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &ppt, sizeof(ppt))) {
        m_ecoQosActive = enable;
    }
}

bool AutoPauseMonitor::CheckForegroundCoversMonitor(const std::vector<MonitorInfo>& monitors) const {
    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg)) {
        return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) {
        return false;
    }
    if (IsDesktopOrShellBackground(fg)) {
        return false;
    }

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(fg, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }

    // Compare against the monitor the foreground window sits on
    RECT rc{};
    if (FAILED(DwmGetWindowAttribute(fg, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
        if (!GetWindowRect(fg, &rc)) {
            return false;
        }
    }

    HMONITOR hMon = MonitorFromWindow(fg, MONITOR_DEFAULTTONULL);
    if (!hMon) {
        return false;
    }

    for (const auto& m : monitors) {
        if (m.hMonitor == hMon) {
            // Note: maximized windows match workAreaPx, while true fullscreen games/videos
            // match or exceed boundsPx (including taskbar area).
            constexpr int kTol = 2;
            const bool coversAll =
                rc.left   <= m.boundsPx.left   + kTol &&
                rc.top    <= m.boundsPx.top    + kTol &&
                rc.right  >= m.boundsPx.right  - kTol &&
                rc.bottom >= m.boundsPx.bottom - kTol;
            if (coversAll) {
                return true;
            }
        }
    }
    return false;
}

void AutoPauseMonitor::PollFullscreenAndRemote(const std::vector<MonitorInfo>& monitors) {
    m_state.remoteSession = (GetSystemMetrics(SM_REMOTESESSION) != 0);

    bool fs = false;
    HWND fg = GetForegroundWindow();
    const bool fgIsNonDesktop = fg && IsWindowVisible(fg) && !IsIconic(fg) && !IsDesktopOrShellBackground(fg);

    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&quns))) {
        // Note: QUNS_APP (6) simply means a Store/UWP app is active (even windowed).
        // Require a non-desktop foreground window for QUNS_BUSY so DND/shell quirks on an empty
        // desktop never self-trigger an auto-pause loop.
        if (quns == QUNS_RUNNING_D3D_FULL_SCREEN ||
            quns == QUNS_PRESENTATION_MODE ||
            (quns == QUNS_BUSY && fgIsNonDesktop)) {
            fs = true;
        }
    }
    if (!fs) {
        fs = CheckForegroundCoversMonitor(monitors);
    }
    if (fs) {
        ++m_fullscreenStreak;
        if (m_fullscreenStreak >= 2) {
            m_state.fullscreenAppActive = true;
        }
    } else {
        m_fullscreenStreak = 0;
        m_state.fullscreenAppActive = false;
    }
}

} // namespace snowling
