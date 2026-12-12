#pragma once

#include <windows.h>
#include <string>
#include <vector>

namespace snowling {

struct MonitorInfo {
    HMONITOR hMonitor = nullptr;
    RECT     boundsPx{};       // Physical pixels in virtual screen coordinates
    RECT     workAreaPx{};     // Physical pixels excluding docked taskbar
    UINT     dpiX = 96;
    UINT     dpiY = 96;
    float    dpiScale = 1.0f;  // dpiX / 96.0f
    float    widthDip = 0.0f;
    float    heightDip = 0.0f;
    float    refreshHz = 60.0f;
    bool     isPrimary = false;
    bool     enabled = true;
    std::wstring deviceName;   // e.g. \\.\DISPLAY1
};

// Enumerates active display monitors, per-monitor effective DPI, and refresh rate.
class MonitorManager {
public:
    bool Refresh();
    const std::vector<MonitorInfo>& Monitors() const { return m_monitors; }

    int FindMonitorIndex(HMONITOR hMon) const;
    int PrimaryIndex() const;

    // Converts a virtual-screen physical point into a monitor's local DIPs.
    static void PhysicalPointToMonitorDip(const MonitorInfo& mon, POINT ptPx, float& outX, float& outY);

private:
    std::vector<MonitorInfo> m_monitors;
};

} // namespace snowling
