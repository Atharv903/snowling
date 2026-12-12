#include "core/monitor_mgr.h"
#include <shellscalingapi.h>
#include <algorithm>

namespace snowling {

namespace {

float QueryMonitorRefreshHz(const wchar_t* deviceName) {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(deviceName, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) {
        return static_cast<float>(dm.dmDisplayFrequency);
    }
    return 60.0f;
}

BOOL CALLBACK EnumMonitorProc(HMONITOR hMon, HDC, LPRECT, LPARAM lParam) {
    auto* list = reinterpret_cast<std::vector<MonitorInfo>*>(lParam);

    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) {
        return TRUE;
    }

    MonitorInfo info;
    info.hMonitor   = hMon;
    info.boundsPx   = mi.rcMonitor;
    info.workAreaPx = mi.rcWork;
    info.isPrimary  = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    info.deviceName = mi.szDevice;

    UINT dpiX = 96, dpiY = 96;
    if (SUCCEEDED(GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) {
        info.dpiX = dpiX;
        info.dpiY = dpiY;
    }
    info.dpiScale  = static_cast<float>(info.dpiX) / 96.0f;
    info.widthDip  = static_cast<float>(info.boundsPx.right - info.boundsPx.left) / info.dpiScale;
    info.heightDip = static_cast<float>(info.boundsPx.bottom - info.boundsPx.top) / info.dpiScale;
    info.refreshHz = QueryMonitorRefreshHz(mi.szDevice);

    if (info.widthDip > 1.0f && info.heightDip > 1.0f) {
        list->push_back(std::move(info));
    }
    return TRUE;
}

} // namespace

bool MonitorManager::Refresh() {
    std::vector<MonitorInfo> updated;
    updated.reserve(4);
    EnumDisplayMonitors(nullptr, nullptr, EnumMonitorProc, reinterpret_cast<LPARAM>(&updated));

    // Keep primary monitor first for predictable indexing & primary-paced vsync
    std::stable_sort(updated.begin(), updated.end(), [](const MonitorInfo& a, const MonitorInfo& b) {
        return a.isPrimary && !b.isPrimary;
    });

    m_monitors = std::move(updated);
    return !m_monitors.empty();
}

int MonitorManager::FindMonitorIndex(HMONITOR hMon) const {
    for (size_t i = 0; i < m_monitors.size(); ++i) {
        if (m_monitors[i].hMonitor == hMon) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int MonitorManager::PrimaryIndex() const {
    for (size_t i = 0; i < m_monitors.size(); ++i) {
        if (m_monitors[i].isPrimary) {
            return static_cast<int>(i);
        }
    }
    return m_monitors.empty() ? -1 : 0;
}

void MonitorManager::PhysicalPointToMonitorDip(const MonitorInfo& mon, POINT ptPx, float& outX, float& outY) {
    outX = static_cast<float>(ptPx.x - mon.boundsPx.left) / mon.dpiScale;
    outY = static_cast<float>(ptPx.y - mon.boundsPx.top) / mon.dpiScale;
}

} // namespace snowling
