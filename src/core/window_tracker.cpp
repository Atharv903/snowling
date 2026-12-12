#include "core/window_tracker.h"
#include "core/logger.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace snowling {

WindowTracker* WindowTracker::s_instance = nullptr;

namespace {

bool IsWin11OrLater() {
    // Build >= 22000 indicates Windows 11 (rounded corners default on)
    OSVERSIONINFOEXW osv{};
    osv.dwOSVersionInfoSize = sizeof(osv);
    osv.dwBuildNumber = 22000;
    DWORDLONG mask = VerSetConditionMask(0, VER_BUILDNUMBER, VER_GREATER_EQUAL);
    return VerifyVersionInfoW(&osv, VER_BUILDNUMBER, mask) != FALSE;
}

bool ClassNameEquals(HWND hwnd, const wchar_t* target) {
    wchar_t buf[96]{};
    if (GetClassNameW(hwnd, buf, ARRAYSIZE(buf)) == 0) {
        return false;
    }
    return wcscmp(buf, target) == 0;
}

bool IsIgnoredDesktopClass(const wchar_t* cls) {
    return wcscmp(cls, L"Progman") == 0 ||
           wcscmp(cls, L"WorkerW") == 0 ||
           wcscmp(cls, L"EdgeUiInputTopWndClass") == 0 ||
           wcscmp(cls, L"DummyDWMListenerWindow") == 0 ||
           wcscmp(cls, L"IME") == 0 ||
           wcscmp(cls, L"MSCTFIME UI") == 0;
}

bool IsShellFlyoutClass(const wchar_t* cls) {
    return wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
           wcscmp(cls, L"XamlExplorerHostWindow") == 0 ||
           wcscmp(cls, L"TopLevelWindowForOverflowXamlIsland") == 0 ||
           wcscmp(cls, L"NotifyIconOverflowWindow") == 0 ||
           wcscmp(cls, L"#32768") == 0;
}

float DetectCornerRadiusDip(HWND hwnd, bool isWin11, TrackedWindowKind kind) {
    if (!isWin11 || kind == TrackedWindowKind::Taskbar) {
        return 0.0f;
    }
    // DWMWA_WINDOW_CORNER_PREFERENCE = 33
    DWORD pref = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, 33, &pref, sizeof(pref)))) {
        if (pref == 1) return 0.0f; // DWMWCP_DONOTROUND
        if (pref == 3) return 4.0f; // DWMWCP_ROUNDSMALL
    }
    return 8.0f;
}

struct EnumWindowsCollector {
    DWORD ourPid = 0;
    HWND  fgHwnd = nullptr;
    bool  isWin11 = true;
    struct RawWin {
        HWND              hwnd = nullptr;
        RECT              rectPx{};
        TrackedWindowKind kind = TrackedWindowKind::Normal;
        float             cornerRadiusDip = 8.0f;
        bool              focused = false;
        uint32_t          zOrder = 0;
    };
    std::vector<RawWin> list;
};

BOOL CALLBACK EnumTopLevelProc(HWND hwnd, LPARAM lParam) {
    auto* col = reinterpret_cast<EnumWindowsCollector*>(lParam);

    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) {
        return TRUE;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == col->ourPid) {
        return TRUE;
    }

    wchar_t cls[96]{};
    GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    if (IsIgnoredDesktopClass(cls)) {
        return TRUE;
    }

    // Ignore cloaked windows (UWP suspended, hidden virtual desktops)
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return TRUE;
    }

    RECT rc{};
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
        if (!GetWindowRect(hwnd, &rc)) {
            return TRUE;
        }
    }
    if (rc.right - rc.left <= 0 || rc.bottom - rc.top <= 0) {
        return TRUE;
    }

    TrackedWindowKind kind = TrackedWindowKind::Normal;
    if (wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
        kind = TrackedWindowKind::Taskbar;
    } else if (IsShellFlyoutClass(cls)) {
        kind = TrackedWindowKind::FlyoutOccluder;
    } else {
        LONG ex = GetWindowLongW(hwnd, GWL_EXSTYLE);
        // Ignore pure invisible/helper tool windows unless they have visible area & title or are popups
        if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW) && GetWindowTextLengthW(hwnd) == 0) {
            return TRUE;
        }
        // Ignore transparent click-through overlays (e.g. other HUDs / input overlays)
        if (ex & WS_EX_TRANSPARENT) {
            return TRUE;
        }
        // Ignore zero-alpha layered helper windows
        if (ex & WS_EX_LAYERED) {
            BYTE alpha = 255;
            DWORD flags = 0;
            if (GetLayeredWindowAttributes(hwnd, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0) {
                return TRUE;
            }
        }
    }

    if (col->list.size() >= 256) {
        return FALSE; // Bound per-snapshot window tracking to prevent resource exhaustion
    }
    EnumWindowsCollector::RawWin rw;
    rw.hwnd = hwnd;
    rw.rectPx = rc;
    rw.kind = kind;
    rw.cornerRadiusDip = DetectCornerRadiusDip(hwnd, col->isWin11, kind);
    rw.focused = (hwnd == col->fgHwnd);
    rw.zOrder = static_cast<uint32_t>(col->list.size());
    col->list.push_back(rw);
    return TRUE;
}

} // namespace

WindowTracker::~WindowTracker() {
    Shutdown();
}

void CALLBACK WindowTracker::WinEventProc(
    HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG, DWORD, DWORD)
{
    if (!s_instance) {
        return;
    }
    if (event == EVENT_OBJECT_LOCATIONCHANGE) {
        if (idObject != OBJID_WINDOW || !hwnd || GetAncestor(hwnd, GA_ROOT) != hwnd) {
            return;
        }
    }
    if ((event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_HIDE || event == EVENT_OBJECT_DESTROY) &&
        idObject != OBJID_WINDOW) {
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (!s_instance->m_dirty) {
        s_instance->m_dirtySinceMs = now;
    }
    s_instance->m_dirty = true;
    if (event != EVENT_OBJECT_LOCATIONCHANGE) {
        s_instance->m_urgentDirty = true;
    }
}

bool WindowTracker::Init() {
    s_instance = this;

    struct EventRange { DWORD evMin; DWORD evMax; };
    static constexpr EventRange kRanges[] = {
        { EVENT_SYSTEM_FOREGROUND,     EVENT_SYSTEM_FOREGROUND },
        { EVENT_SYSTEM_MOVESIZESTART,  EVENT_SYSTEM_MOVESIZEEND },
        { EVENT_SYSTEM_MINIMIZESTART,  EVENT_SYSTEM_MINIMIZEEND },
        { EVENT_OBJECT_SHOW,           EVENT_OBJECT_HIDE },
        { EVENT_OBJECT_DESTROY,        EVENT_OBJECT_DESTROY },
        { EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE },
    };

    for (const auto& r : kRanges) {
        HWINEVENTHOOK h = SetWinEventHook(
            r.evMin, r.evMax,
            nullptr,
            WinEventProc,
            0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (h) {
            m_hooks.push_back(h);
        } else {
            Logger::Error(L"SetWinEventHook failed for 0x%X..0x%X: %lu", r.evMin, r.evMax, GetLastError());
        }
    }
    m_dirty = true;
    return !m_hooks.empty();
}

void WindowTracker::Shutdown() {
    for (HWINEVENTHOOK h : m_hooks) {
        if (h) {
            UnhookWinEvent(h);
        }
    }
    m_hooks.clear();
    m_snapshots.clear();
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

bool WindowTracker::UpdateIfNeeded(const std::vector<MonitorInfo>& monitors, bool force) {
    const ULONGLONG now = GetTickCount64();
    const bool safetyElapsed = (now - m_lastReconcileMs) >= 350; // ~2.8 Hz safety reconcile
    const ULONGLONG debounceMs = m_urgentDirty ? 20 : 90;
    const bool debouncedDirty = m_dirty && ((now - m_dirtySinceMs) >= debounceMs);

    if (!force && !safetyElapsed && !debouncedDirty) {
        return false;
    }

    Reconcile(monitors);
    m_dirty = false;
    m_urgentDirty = false;
    m_lastReconcileMs = now;
    ++m_generation;
    return true;
}

void WindowTracker::Reconcile(const std::vector<MonitorInfo>& monitors) {
    EnumWindowsCollector col;
    col.ourPid  = GetCurrentProcessId();
    col.fgHwnd  = GetForegroundWindow();
    col.isWin11 = IsWin11OrLater();
    if (col.fgHwnd != m_lastFgHwnd) {
        m_lastFgHwnd = col.fgHwnd;
        m_needsTopmostReassert = true;
    }
    col.list.reserve(64);
    EnumWindows(EnumTopLevelProc, reinterpret_cast<LPARAM>(&col));

    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    const UINT tbState = static_cast<UINT>(SHAppBarMessage(ABM_GETSTATE, &abd));
    const bool tbAutoHide = (tbState & ABS_AUTOHIDE) != 0;

    m_snapshots.resize(monitors.size());

    for (size_t mIdx = 0; mIdx < monitors.size(); ++mIdx) {
        const auto& mon = monitors[mIdx];
        auto& snap = m_snapshots[mIdx];
        snap.monitorIndex = static_cast<uint32_t>(mIdx);
        snap.windowsBottomToTop.clear();
        snap.taskbarIndex = -1;
        snap.taskbarAutoHide = tbAutoHide;
        snap.taskbarVisible = false;

        // Collect windows intersecting this monitor (currently ordered top-to-bottom)
        std::vector<TrackedWindow> topToBottom;
        topToBottom.reserve(24);

        // First identify taskbar on this monitor to judge floating vs taskbar-touching windows
        float taskbarTopDip = mon.heightDip;
        bool hasVisibleTaskbar = false;

        for (const auto& rw : col.list) {
            RECT inter{};
            if (!IntersectRect(&inter, &rw.rectPx, &mon.boundsPx)) {
                continue;
            }

            TrackedWindow tw;
            tw.hwnd    = rw.hwnd;
            tw.kind    = rw.kind;
            tw.zOrder  = rw.zOrder;
            tw.focused = rw.focused;
            tw.cornerRadiusDip = rw.cornerRadiusDip;

            tw.leftDip   = static_cast<float>(inter.left   - mon.boundsPx.left) / mon.dpiScale;
            tw.topDip    = static_cast<float>(inter.top    - mon.boundsPx.top)  / mon.dpiScale;
            tw.rightDip  = static_cast<float>(inter.right  - mon.boundsPx.left) / mon.dpiScale;
            tw.bottomDip = static_cast<float>(inter.bottom - mon.boundsPx.top)  / mon.dpiScale;

            const float wDip = tw.rightDip - tw.leftDip;
            const float hDip = tw.bottomDip - tw.topDip;
            if (wDip < 2.0f || hDip < 2.0f) {
                continue;
            }

            if (tw.kind == TrackedWindowKind::Taskbar) {
                // Auto-hide taskbars collapse to a 1-2 px trigger sliver at the edge when hidden
                const bool isHorizontal = wDip > hDip * 2.0f;
                const bool collapsedSliver = (isHorizontal && hDip < 8.0f) || (!isHorizontal && wDip < 8.0f);
                if (collapsedSliver) {
                    continue;
                }
                if (isHorizontal) {
                    tw.isTopDockedTaskbar = (tw.topDip < 4.0f);
                    if (!tw.isTopDockedTaskbar) {
                        taskbarTopDip = tw.topDip;
                    }
                    tw.hasLedge = !tw.isTopDockedTaskbar; // Bottom taskbar fully supported
                } else {
                    tw.isSideTaskbar = true;
                    tw.hasLedge = false; // Left/right degrade gracefully
                }
                hasVisibleTaskbar = true;
                snap.taskbarVisible = true;
            }

            topToBottom.push_back(std::move(tw));
        }

        // Select up to 16 ledge candidates among Normal windows (width >= 80 DIP, top > 2 DIP)
        struct LedgeCand { size_t idx; float score; };
        std::vector<LedgeCand> cands;
        for (size_t i = 0; i < topToBottom.size(); ++i) {
            auto& tw = topToBottom[i];
            if (tw.kind != TrackedWindowKind::Normal) continue;
            const float wDip = tw.rightDip - tw.leftDip;
            const float hDip = tw.bottomDip - tw.topDip;
            if (wDip < 80.0f || tw.topDip <= 2.0f) {
                continue; // Ignore narrow or maximized/top-edge windows (no air above)
            }
            float score = wDip * 0.5f + hDip * 0.25f + (tw.focused ? 2000.0f : 0.0f) - static_cast<float>(tw.zOrder) * 20.0f;
            cands.push_back({ i, score });
        }
        if (cands.size() > 16) {
            std::partial_sort(cands.begin(), cands.begin() + 16, cands.end(),
                              [](const LedgeCand& a, const LedgeCand& b) { return a.score > b.score; });
            cands.resize(16);
        }
        for (const auto& c : cands) {
            auto& tw = topToBottom[c.idx];
            tw.hasLedge = true;
            const float bottomLimit = hasVisibleTaskbar ? (taskbarTopDip - 2.0f) : (mon.heightDip - 2.0f);
            tw.isFloatingAboveTaskbar = (tw.bottomDip < bottomLimit);
        }

        // Compute 1D visible ledge spans by subtracting every higher-z window overlapping the ledge Y
        for (size_t i = 0; i < topToBottom.size(); ++i) {
            auto& tw = topToBottom[i];
            if (!tw.hasLedge) continue;

            const float wDip = tw.rightDip - tw.leftDip;
            const float inset = (tw.kind == TrackedWindowKind::Taskbar) ? 0.0f : std::min(tw.cornerRadiusDip * 0.5f, wDip * 0.1f);
            tw.visibleLedgeSpans.clear();
            tw.visibleLedgeSpans.push_back({ inset, wDip - inset });

            for (size_t hi = 0; hi < i; ++hi) {
                const auto& occluder = topToBottom[hi];
                // Occluder covers the top ledge if its vertical range overlaps [topDip - 2, topDip + 2]
                if (occluder.topDip <= tw.topDip + 2.0f && occluder.bottomDip >= tw.topDip - 2.0f) {
                    float cut0 = occluder.leftDip - tw.leftDip;
                    float cut1 = occluder.rightDip - tw.leftDip;
                    SubtractInterval(tw.visibleLedgeSpans, cut0, cut1, 2.0f);
                }
            }
        }

        // Reverse into bottom-to-top order for painter's-algorithm punch-out + decoration rendering
        snap.windowsBottomToTop.reserve(topToBottom.size());
        for (size_t i = topToBottom.size(); i > 0; --i) {
            auto& tw = topToBottom[i - 1];
            if (tw.kind == TrackedWindowKind::Taskbar && snap.taskbarIndex < 0) {
                snap.taskbarIndex = static_cast<int>(snap.windowsBottomToTop.size());
            }
            snap.windowsBottomToTop.push_back(std::move(tw));
        }
    }
}

} // namespace snowling
