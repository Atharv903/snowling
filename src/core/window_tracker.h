#pragma once

#include <windows.h>
#include <cstdint>
#include <vector>

#include "core/interval_ops.h"
#include "core/monitor_mgr.h"

namespace snowling {

enum class TrackedWindowKind : uint8_t {
    Normal = 0,
    Taskbar = 1,
    FlyoutOccluder = 2
};

struct TrackedWindow {
    HWND              hwnd = nullptr;
    TrackedWindowKind kind = TrackedWindowKind::Normal;
    uint32_t          zOrder = 0; // 0 = topmost, ascending downward

    // Monitor-local DIP bounds
    float leftDip   = 0.0f;
    float topDip    = 0.0f;
    float rightDip  = 0.0f;
    float bottomDip = 0.0f;
    float cornerRadiusDip = 8.0f;

    bool  focused = false;
    bool  hasLedge = false;
    bool  isFloatingAboveTaskbar = false; // Eligible for icicles
    bool  isTopDockedTaskbar = false;
    bool  isSideTaskbar = false;

    // Uncovered horizontal spans along the top ledge in window-local DIPs [0 .. width]
    std::vector<Span> visibleLedgeSpans;
};

struct MonitorWindowsSnapshot {
    uint32_t monitorIndex = 0;
    // Sorted BOTTOM-TO-TOP for rendering (index 0 = lowest z, last = highest z)
    std::vector<TrackedWindow> windowsBottomToTop;
    int taskbarIndex = -1; // Index in windowsBottomToTop if visible taskbar exists on this monitor
    bool taskbarAutoHide = false;
    bool taskbarVisible = false;
};

// Event-driven Win32/DWM window tracker using SetWinEventHook (WINEVENT_OUTOFCONTEXT)
// with debouncing and a 2-4 Hz EnumWindows safety reconcile for exact z-order.
class WindowTracker {
public:
    ~WindowTracker();

    bool Init();
    void Shutdown();

    // Call from main thread; refreshes if dirty+debounced or safety timer elapsed (>= 333 ms).
    // Returns true if snapshot was updated.
    bool UpdateIfNeeded(const std::vector<MonitorInfo>& monitors, bool force = false);

    const std::vector<MonitorWindowsSnapshot>& Snapshots() const { return m_snapshots; }
    uint64_t Generation() const { return m_generation; }
    bool ConsumeTopmostReassertNeeded() {
        bool v = m_needsTopmostReassert;
        m_needsTopmostReassert = false;
        return v;
    }

private:
    static void CALLBACK WinEventProc(
        HWINEVENTHOOK hook, DWORD event, HWND hwnd,
        LONG idObject, LONG idChild, DWORD dwEventThread, DWORD dwmsEventTime);

    void Reconcile(const std::vector<MonitorInfo>& monitors);

    static WindowTracker* s_instance;
    std::vector<HWINEVENTHOOK> m_hooks;
    std::vector<MonitorWindowsSnapshot> m_snapshots;

    bool      m_dirty = true;
    bool      m_urgentDirty = true;
    bool      m_needsTopmostReassert = true;
    HWND      m_lastFgHwnd = nullptr;
    ULONGLONG m_dirtySinceMs = 0;
    ULONGLONG m_lastReconcileMs = 0;
    uint64_t  m_generation = 0;
};

} // namespace snowling
