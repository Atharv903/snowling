#include "core/tray_hotkey.h"
#include "core/config.h"
#include "core/logger.h"
#include "core/monitor_mgr.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace snowling {

namespace {
constexpr wchar_t kRunRegPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"Snowling";
} // namespace

TrayController::~TrayController() {
    Shutdown();
}

HICON TrayController::CreateProceduralSnowflakeIcon() {
    constexpr int S = 32;
    std::vector<uint32_t> argb(S * S, 0);
    const float cx = (S - 1) * 0.5f;
    const float cy = (S - 1) * 0.5f;

    for (int y = 0; y < S; ++y) {
        for (int x = 0; x < S; ++x) {
            float dx = static_cast<float>(x) - cx;
            float dy = static_cast<float>(y) - cy;
            float r = std::sqrt(dx * dx + dy * dy);
            if (r > 15.0f) continue;

            // Soft deep-blue badge background
            float bgAlpha = std::clamp(15.0f - r, 0.0f, 1.0f);
            float fg = 0.0f;

            // 6-arm snowflake crystal
            float ang = std::atan2(dy, dx);
            constexpr float kSector = 3.14159265f / 3.0f;
            ang = std::fmod(std::abs(ang), kSector);
            if (ang > kSector * 0.5f) ang = kSector - ang;
            float wx = r * std::cos(ang);
            float wy = r * std::sin(ang);

            if (r <= 11.5f && std::abs(wy) <= 1.15f) {
                fg = 1.0f;
            }
            if (r >= 4.0f && r <= 10.0f && std::abs(wy - (wx - 4.5f) * 0.9f) <= 1.0f && wx >= 4.5f && wx <= 9.0f) {
                fg = 1.0f;
            }

            float cr = (1.0f - fg) * 0.14f + fg * 1.0f;
            float cg = (1.0f - fg) * 0.30f + fg * 1.0f;
            float cb = (1.0f - fg) * 0.52f + fg * 1.0f;

            uint32_t a = static_cast<uint32_t>(std::lround(bgAlpha * 255.0f));
            uint32_t R = static_cast<uint32_t>(std::lround(cr * 255.0f));
            uint32_t G = static_cast<uint32_t>(std::lround(cg * 255.0f));
            uint32_t B = static_cast<uint32_t>(std::lround(cb * 255.0f));
            argb[static_cast<size_t>(y) * S + x] = (a << 24) | (R << 16) | (G << 8) | B;
        }
    }

    BITMAPV5HEADER bi{};
    bi.bV5Size        = sizeof(BITMAPV5HEADER);
    bi.bV5Width       = S;
    bi.bV5Height      = -S;
    bi.bV5Planes      = 1;
    bi.bV5BitCount    = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask     = 0x00FF0000;
    bi.bV5GreenMask   = 0x0000FF00;
    bi.bV5BlueMask    = 0x000000FF;
    bi.bV5AlphaMask   = 0xFF000000;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!hColor || !bits) {
        if (hColor) DeleteObject(hColor);
        return nullptr;
    }
    std::memcpy(bits, argb.data(), argb.size() * sizeof(uint32_t));

    // Zeroed 1-bpp AND mask so alpha channel from hColor controls transparency cleanly
    std::vector<uint8_t> maskBits(static_cast<size_t>((S / 8) * S), 0);
    HBITMAP hMask = CreateBitmap(S, S, 1, 1, maskBits.data());
    ICONINFO ii{};
    ii.fIcon    = TRUE;
    ii.hbmMask  = hMask;
    ii.hbmColor = hColor;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(hColor);
    if (hMask) DeleteObject(hMask);
    return icon;
}

bool TrayController::Init(HWND msgHwnd) {
    m_hwnd = msgHwnd;
    m_icon = CreateProceduralSnowflakeIcon();

    m_nid = {};
    m_nid.cbSize           = sizeof(m_nid);
    m_nid.hWnd             = m_hwnd;
    m_nid.uID              = 1;
    m_nid.uFlags           = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    m_nid.uCallbackMessage = kTrayCallbackMsg;
    m_nid.hIcon            = m_icon ? m_icon : LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(m_nid.szTip, L"Snowling - Ambient Desktop Snow");

    m_added = Shell_NotifyIconW(NIM_ADD, &m_nid) != FALSE;
    if (!m_added) {
        Logger::Error(L"Shell_NotifyIconW(NIM_ADD) failed: %lu", GetLastError());
    }
    m_hotkeyRegistered = RegisterHotKey(m_hwnd, kHotkeyPauseId, MOD_CONTROL | MOD_ALT, 'S') != FALSE;
    RegisterHotKey(m_hwnd, kHotkeyFrostGrowthId, MOD_CONTROL | MOD_ALT, 'G');
    RegisterHotKey(m_hwnd, kHotkeyFrostDebugId,  MOD_CONTROL | MOD_ALT, 'D');
    return m_added;
}

void TrayController::Shutdown() {
    if (m_hwnd) {
        if (m_hotkeyRegistered) {
            UnregisterHotKey(m_hwnd, kHotkeyPauseId);
            m_hotkeyRegistered = false;
        }
        UnregisterHotKey(m_hwnd, kHotkeyFrostGrowthId);
        UnregisterHotKey(m_hwnd, kHotkeyFrostDebugId);
    }
    if (m_added) {
        Shell_NotifyIconW(NIM_DELETE, &m_nid);
        m_added = false;
    }
    if (m_icon) {
        DestroyIcon(m_icon);
        m_icon = nullptr;
    }
    m_hwnd = nullptr;
}

void TrayController::UpdateTooltip(bool paused, const wchar_t* reason) {
    if (!m_added) return;
    if (paused) {
        swprintf_s(m_nid.szTip, L"Snowling (Paused%s%s)",
                   reason ? L": " : L"", reason ? reason : L"");
    } else {
        wcscpy_s(m_nid.szTip, L"Snowling - Running (Ctrl+Alt+S to Pause)");
    }
    m_nid.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &m_nid);
}

void TrayController::ShowContextMenu(
    HWND hwnd,
    bool paused,
    const SnowlingConfig& cfg,
    const std::vector<MonitorInfo>& monitors,
    UINT& outSelectedCmd)
{
    outSelectedCmd = 0;
    HMENU root = CreatePopupMenu();
    if (!root) return;

    auto addToggle = [](HMENU m, TrayCommand id, const wchar_t* label, bool checked) {
        AppendMenuW(m, MF_STRING | (checked ? MF_CHECKED : MF_UNCHECKED), static_cast<UINT_PTR>(id), label);
    };

    AppendMenuW(root, MF_STRING, static_cast<UINT_PTR>(TrayCommand::TogglePause),
                paused ? L"Resume\tCtrl+Alt+S" : L"Pause\tCtrl+Alt+S");
    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);

    HMENU intMenu = CreatePopupMenu();
    addToggle(intMenu, TrayCommand::IntensityFlurry,   L"Flurry (0.4x)",   cfg.intensity == Intensity::Flurry);
    addToggle(intMenu, TrayCommand::IntensitySnowfall, L"Snowfall (1.0x)", cfg.intensity == Intensity::Snowfall);
    addToggle(intMenu, TrayCommand::IntensityBlizzard, L"Blizzard (2.2x)", cfg.intensity == Intensity::Blizzard);
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(intMenu), L"Intensity");

    HMENU ancMenu = CreatePopupMenu();
    addToggle(ancMenu, TrayCommand::AnchorLeft,     L"Left (Default)", cfg.snowmanAnchor == SnowmanAnchor::Left);
    addToggle(ancMenu, TrayCommand::AnchorNearTray, L"Near Tray",      cfg.snowmanAnchor == SnowmanAnchor::NearTray);
    addToggle(ancMenu, TrayCommand::AnchorRandom,   L"Random",         cfg.snowmanAnchor == SnowmanAnchor::Random);
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(ancMenu), L"Snowman Anchor");

    HMENU qualMenu = CreatePopupMenu();
    addToggle(qualMenu, TrayCommand::QualityAuto, L"Auto", cfg.quality == QualityMode::Auto);
    addToggle(qualMenu, TrayCommand::QualityLow,  L"Low",  cfg.quality == QualityMode::Low);
    addToggle(qualMenu, TrayCommand::QualityMed,  L"Med",  cfg.quality == QualityMode::Med);
    addToggle(qualMenu, TrayCommand::QualityHigh, L"High", cfg.quality == QualityMode::High);
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(qualMenu), L"Quality");

    HMENU fpsMenu = CreatePopupMenu();
    addToggle(fpsMenu, TrayCommand::FpsAuto, L"Auto (60 AC / 30 Batt)", cfg.fpsCap == FpsCapMode::Auto);
    addToggle(fpsMenu, TrayCommand::Fps30,   L"30 FPS",                 cfg.fpsCap == FpsCapMode::Fps30);
    addToggle(fpsMenu, TrayCommand::Fps60,   L"60 FPS",                 cfg.fpsCap == FpsCapMode::Fps60);
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(fpsMenu), L"FPS Cap");

    HMENU monMenu = CreatePopupMenu();
    for (size_t i = 0; i < monitors.size(); ++i) {
        const auto& m = monitors[i];
        wchar_t label[128]{};
        swprintf_s(label, L"%s (%ldx%ld @ %u%%)",
                   m.deviceName.c_str(),
                   m.boundsPx.right - m.boundsPx.left,
                   m.boundsPx.bottom - m.boundsPx.top,
                   static_cast<unsigned>(std::lround(m.dpiScale * 100.0f)));
        bool enabled = cfg.IsMonitorEnabled(m.deviceName);
        AppendMenuW(monMenu, MF_STRING | (enabled ? MF_CHECKED : MF_UNCHECKED),
                    static_cast<UINT_PTR>(TrayCommand::MonitorToggleBase) + i, label);
    }
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(monMenu), L"Monitors");

    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);
    addToggle(root, TrayCommand::ToggleWindowSnow, L"Window Snow",      cfg.windowSnow);
    addToggle(root, TrayCommand::ToggleSnowman,    L"Taskbar Snowman",  cfg.snowman);
    addToggle(root, TrayCommand::ToggleFrost,      L"Frost",            cfg.frost);
    addToggle(root, TrayCommand::ToggleIcicles,    L"Icicles",          cfg.icicles);
    addToggle(root, TrayCommand::ToggleGusts,      L"Wind Gusts",       cfg.gusts);
    addToggle(root, TrayCommand::ToggleSwirl,      L"Cursor Swirl",     cfg.cursorSwirl);
    addToggle(root, TrayCommand::TogglePoof,       L"Window Close Poof",cfg.poof);
    addToggle(root, TrayCommand::ToggleSparkles,   L"Mound Sparkles",   cfg.sparkles);
    addToggle(root, TrayCommand::ToggleSlowMelt,   L"Slow Melt",        cfg.slowMelt);
    addToggle(root, TrayCommand::ToggleBird,       L"Snow Bird (Stretch)", cfg.bird);

    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);
    addToggle(root, TrayCommand::ToggleAutostart,     L"Start with Windows", IsStartWithWindowsEnabled());
    AppendMenuW(root, MF_STRING, static_cast<UINT_PTR>(TrayCommand::ClearSnow), L"Clear Snow");
    addToggle(root, TrayCommand::ToggleDebugHud,      L"Debug HUD",          cfg.debugHud);
    addToggle(root, TrayCommand::ToggleDebugOutlines, L"Debug Outlines",     cfg.debugOutlines);
    AppendMenuW(root, MF_STRING, static_cast<UINT_PTR>(TrayCommand::CycleFrostGrowth),    L"Cycle Frost Growth\tCtrl+Alt+G");
    AppendMenuW(root, MF_STRING, static_cast<UINT_PTR>(TrayCommand::CycleFrostDebugView), L"Cycle Frost View\tCtrl+Alt+D");

    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(root, MF_STRING, static_cast<UINT_PTR>(TrayCommand::Quit), L"Quit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    outSelectedCmd = static_cast<UINT>(TrackPopupMenu(
        root, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr));
    DestroyMenu(root);
}

bool TrayController::IsStartWithWindowsEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0, size = 0;
    LSTATUS st = RegQueryValueExW(key, kRunValueName, nullptr, &type, nullptr, &size);
    RegCloseKey(key);
    return st == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > sizeof(wchar_t);
}

bool TrayController::SetStartWithWindows(bool enable) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS st = ERROR_SUCCESS;
    if (enable) {
        std::vector<wchar_t> exePath(1024, L'\0');
        DWORD len = 0;
        for (;;) {
            len = GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
            if (len == 0) {
                st = static_cast<LSTATUS>(GetLastError());
                break;
            }
            if (len < exePath.size() - 1) {
                break;
            }
            if (exePath.size() >= 32768) {
                st = ERROR_INSUFFICIENT_BUFFER;
                len = 0;
                break;
            }
            exePath.resize(exePath.size() * 2, L'\0');
        }
        if (len > 0) {
            std::wstring quoted = L"\"";
            quoted.append(exePath.data(), len);
            quoted.push_back(L'"');
            st = RegSetValueExW(
                key, kRunValueName, 0, REG_SZ,
                reinterpret_cast<const BYTE*>(quoted.c_str()),
                static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t)));
        }
    } else {
        st = RegDeleteValueW(key, kRunValueName);
        if (st == ERROR_FILE_NOT_FOUND) {
            st = ERROR_SUCCESS;
        }
    }
    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

} // namespace snowling
