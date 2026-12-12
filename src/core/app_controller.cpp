#include "core/app_controller.h"
#include "core/logger.h"

#include <psapi.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace snowling {

namespace {

constexpr wchar_t kMsgClassName[] = L"SnowlingHiddenMsgWindowClass";

double GetProcessCpuTimeSec() {
    FILETIME ftC{}, ftE{}, ftK{}, ftU{};
    if (!GetProcessTimes(GetCurrentProcess(), &ftC, &ftE, &ftK, &ftU)) return 0.0;
    ULARGE_INTEGER k{ ftK.dwLowDateTime, ftK.dwHighDateTime };
    ULARGE_INTEGER u{ ftU.dwLowDateTime, ftU.dwHighDateTime };
    return static_cast<double>(k.QuadPart + u.QuadPart) * 1e-7;
}

double GetWorkingSetMB() {
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        return static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
    }
    return 0.0;
}

} // namespace

AppController::~AppController() {
    Shutdown();
}

LRESULT CALLBACK AppController::MsgWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<AppController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT AppController::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case TrayController::kTrayCallbackMsg:
        if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_CONTEXTMENU) {
            UINT cmd = 0;
            m_tray.ShowContextMenu(m_msgHwnd, m_autoPause.State().userPaused, m_cfg, m_monMgr.Monitors(), cmd);
            if (cmd != 0) {
                HandleTrayCommand(cmd);
            }
        } else if (LOWORD(lParam) == WM_LBUTTONDBLCLK) {
            HandleTrayCommand(static_cast<UINT>(TrayCommand::TogglePause));
        }
        return 0;

    case WM_HOTKEY:
        if (wParam == TrayController::kHotkeyPauseId) {
            HandleTrayCommand(static_cast<UINT>(TrayCommand::TogglePause));
        } else if (wParam == TrayController::kHotkeyFrostGrowthId) {
            HandleTrayCommand(static_cast<UINT>(TrayCommand::CycleFrostGrowth));
        } else if (wParam == TrayController::kHotkeyFrostDebugId) {
            HandleTrayCommand(static_cast<UINT>(TrayCommand::CycleFrostDebugView));
        }
        return 0;

    case WM_WTSSESSION_CHANGE:
        m_autoPause.OnSessionChange(wParam);
        return 0;

    case WM_POWERBROADCAST:
        m_autoPause.OnPowerBroadcast(wParam, lParam);
        return TRUE;

    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        m_displayTopologyDirty = true;
        return 0;

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_ENDSESSION:
        if (wParam) {
            m_running = false;
        }
        return 0;

    case WM_DESTROY:
        m_running = false;
        return 0;

    default:
        return DefWindowProcW(m_msgHwnd, msg, wParam, lParam);
    }
}

void AppController::HandleTrayCommand(UINT rawCmd) {
    if (rawCmd >= static_cast<UINT>(TrayCommand::MonitorToggleBase)) {
        size_t idx = rawCmd - static_cast<UINT>(TrayCommand::MonitorToggleBase);
        const auto& mons = m_monMgr.Monitors();
        if (idx < mons.size()) {
            bool cur = m_cfg.IsMonitorEnabled(mons[idx].deviceName);
            m_cfg.SetMonitorEnabled(mons[idx].deviceName, !cur);
            m_displayTopologyDirty = true;
            SaveConfigToDisk(m_cfg);
        }
        return;
    }

    auto cmd = static_cast<TrayCommand>(rawCmd);
    switch (cmd) {
    case TrayCommand::TogglePause:
        m_autoPause.SetUserPaused(!m_autoPause.State().userPaused);
        m_tray.UpdateTooltip(m_autoPause.State().userPaused, m_autoPause.State().userPaused ? L"User" : nullptr);
        break;
    case TrayCommand::IntensityFlurry:   m_cfg.intensity = Intensity::Flurry; break;
    case TrayCommand::IntensitySnowfall: m_cfg.intensity = Intensity::Snowfall; break;
    case TrayCommand::IntensityBlizzard: m_cfg.intensity = Intensity::Blizzard; break;
    case TrayCommand::AnchorLeft:        m_cfg.snowmanAnchor = SnowmanAnchor::Left; break;
    case TrayCommand::AnchorNearTray:    m_cfg.snowmanAnchor = SnowmanAnchor::NearTray; break;
    case TrayCommand::AnchorRandom:      m_cfg.snowmanAnchor = SnowmanAnchor::Random; break;
    case TrayCommand::QualityAuto:       m_cfg.quality = QualityMode::Auto; break;
    case TrayCommand::QualityLow:        m_cfg.quality = QualityMode::Low; break;
    case TrayCommand::QualityMed:        m_cfg.quality = QualityMode::Med; break;
    case TrayCommand::QualityHigh:       m_cfg.quality = QualityMode::High; break;
    case TrayCommand::FpsAuto:           m_cfg.fpsCap = FpsCapMode::Auto; break;
    case TrayCommand::Fps30:             m_cfg.fpsCap = FpsCapMode::Fps30; break;
    case TrayCommand::Fps60:             m_cfg.fpsCap = FpsCapMode::Fps60; break;
    case TrayCommand::ToggleWindowSnow:  m_cfg.windowSnow = !m_cfg.windowSnow; break;
    case TrayCommand::ToggleSnowman:     m_cfg.snowman = !m_cfg.snowman; break;
    case TrayCommand::ToggleFrost:       m_cfg.frost = !m_cfg.frost; break;
    case TrayCommand::ToggleIcicles:     m_cfg.icicles = !m_cfg.icicles; break;
    case TrayCommand::ToggleGusts:       m_cfg.gusts = !m_cfg.gusts; break;
    case TrayCommand::ToggleSwirl:       m_cfg.cursorSwirl = !m_cfg.cursorSwirl; break;
    case TrayCommand::TogglePoof:        m_cfg.poof = !m_cfg.poof; break;
    case TrayCommand::ToggleSparkles:    m_cfg.sparkles = !m_cfg.sparkles; break;
    case TrayCommand::ToggleSlowMelt:    m_cfg.slowMelt = !m_cfg.slowMelt; break;
    case TrayCommand::ToggleBird:        m_cfg.bird = !m_cfg.bird; break;
    case TrayCommand::ToggleAutostart:
        m_cfg.startWithWindows = !TrayController::IsStartWithWindowsEnabled();
        TrayController::SetStartWithWindows(m_cfg.startWithWindows);
        break;
    case TrayCommand::ClearSnow:
        if (m_snow) m_snow->ClearAccumulation();
        break;
    case TrayCommand::ToggleDebugHud:      m_cfg.debugHud = !m_cfg.debugHud; break;
    case TrayCommand::ToggleDebugOutlines: m_cfg.debugOutlines = !m_cfg.debugOutlines; break;
    case TrayCommand::CycleFrostGrowth: {
        static constexpr float kSteps[] = { -1.0f, 0.10f, 0.25f, 0.50f, 0.75f, 1.00f };
        int curIdx = 0;
        for (int i = 0; i < 6; ++i) {
            if (std::abs(m_frostGrowthOverride - kSteps[i]) < 0.02f) { curIdx = i; break; }
        }
        m_frostGrowthOverride = kSteps[(curIdx + 1) % 6];
        return; // Runtime debug override, do not persist to config.json
    }
    case TrayCommand::CycleFrostDebugView:
        m_frostDebugMode = (m_frostDebugMode + 1) % 5;
        return;
    case TrayCommand::Quit:
        m_running = false;
        return;
    default:
        return;
    }
    SaveConfigToDisk(m_cfg);
}

void AppController::ApplyMonitorMaskFromConfig() {
    // MonitorManager stores const ref; copy/update via mutable helper or refresh
    // Actually MonitorManager::Refresh() resets enabled=true; keep per-device mask in renderer/snapshot
}

bool AppController::Init(HINSTANCE hInstance, const RunOptions& opts) {
    m_hInstance = hInstance;
    m_opts = opts;

    if (!LoadConfigFromDisk(m_cfg)) {
        SaveConfigToDisk(m_cfg);
    }
    if (opts.forceHud) m_cfg.debugHud = true;
    if (opts.forceOutlines) m_cfg.debugOutlines = true;
    if (opts.forceBird) m_cfg.bird = true;
    if (opts.intensityOverride >= 0 && opts.intensityOverride <= 2) {
        m_cfg.intensity = static_cast<Intensity>(opts.intensityOverride);
    }
    m_frostGrowthOverride = opts.frostGrowthOverride;
    m_frostDebugMode = opts.frostDebugMode;

    // Create a hidden top-level WS_POPUP window (NOT HWND_MESSAGE) so it receives
    // WM_DISPLAYCHANGE, WM_POWERBROADCAST, WM_WTSSESSION_CHANGE, and WM_ENDSESSION.
    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = MsgWndProc;
    wc.hInstance     = hInstance;
    wc.lpszClassName = kMsgClassName;
    m_msgClass = RegisterClassExW(&wc);

    m_msgHwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kMsgClassName, L"SnowlingHost", WS_POPUP,
        0, 0, 0, 0, nullptr, nullptr, hInstance, this);
    if (!m_msgHwnd) {
        Logger::Error(L"Failed creating hidden message host window: %lu", GetLastError());
        return false;
    }

    if (!m_monMgr.Refresh()) {
        Logger::Error(L"No active display monitors found.");
        return false;
    }

    std::vector<MonitorInfo> enabledMons = m_monMgr.Monitors();
    for (auto& m : enabledMons) {
        m.enabled = m_cfg.IsMonitorEnabled(m.deviceName);
    }

    if (!m_renderer.Init(hInstance, enabledMons, opts.backend)) {
        Logger::Error(L"DCompRenderer::Init failed.");
        return false;
    }

    m_snow = std::make_unique<SnowWeatherModule>();
    if (!m_snow->Init(m_renderer.Device(), m_renderer.Context())) {
        Logger::Error(L"SnowWeatherModule::Init failed.");
        return false;
    }
    m_snow->OnMonitorsChanged(m_monMgr.Monitors());

    SnowmanPersistState smState{};
    if (LoadStateFromDisk(smState) && smState.exists) {
        m_snow->RestoreSnowman(true, smState.xDip, smState.monitorDevice);
    }

    if (!m_hud.Init(m_renderer.Device())) {
        Logger::Error(L"DebugHud::Init failed.");
        return false;
    }

    m_autoPause.Init(m_msgHwnd);
    m_tray.Init(m_msgHwnd);
    m_winTracker.Init();
    m_winTracker.UpdateIfNeeded(m_monMgr.Monitors(), true);
    m_lastWinGen = m_winTracker.Generation();

    return true;
}

float AppController::ComputeTargetFps() const {
    if (m_cfg.fpsCap == FpsCapMode::Fps30) return 30.0f;
    if (m_cfg.fpsCap == FpsCapMode::Fps60) return 60.0f;
    return m_autoPause.State().onBattery ? 30.0f : 60.0f;
}

float AppController::QueryIdleInputSeconds() const {
    LASTINPUTINFO lii{};
    lii.cbSize = sizeof(lii);
    if (GetLastInputInfo(&lii)) {
        DWORD now32 = static_cast<DWORD>(GetTickCount64() & 0xFFFFFFFFull);
        DWORD elapsedMs = now32 - lii.dwTime;
        return static_cast<float>(elapsedMs) / 1000.0f;
    }
    return 0.0f;
}

void AppController::UpdateAdaptiveQuality(double gpuMs, float targetFps, double wallDt) {
    if (m_cfg.quality != QualityMode::Auto) {
        m_autoQualityLevel = static_cast<uint32_t>(m_cfg.quality) - 1u;
        m_highGpuAccumSec = 0.0;
        m_lowGpuAccumSec = 0.0;
        return;
    }

    const double budgetMs = 1000.0 / std::max(1.0f, targetFps);
    if (gpuMs > budgetMs * 0.25) {
        m_highGpuAccumSec += wallDt;
        m_lowGpuAccumSec = 0.0;
        if (m_highGpuAccumSec >= 2.0 && m_autoQualityLevel > 0) {
            --m_autoQualityLevel;
            m_highGpuAccumSec = 0.0;
            Logger::Info(L"Adaptive quality stepped down to %u (gpu=%.3f ms)", m_autoQualityLevel, gpuMs);
        }
    } else if (gpuMs < budgetMs * 0.12) {
        m_lowGpuAccumSec += wallDt;
        m_highGpuAccumSec = 0.0;
        if (m_lowGpuAccumSec >= 8.0 && m_autoQualityLevel < 2) {
            ++m_autoQualityLevel;
            m_lowGpuAccumSec = 0.0;
            Logger::Info(L"Adaptive quality stepped up to %u (gpu=%.3f ms)", m_autoQualityLevel, gpuMs);
        }
    } else {
        m_highGpuAccumSec = std::max(0.0, m_highGpuAccumSec - wallDt * 0.5);
        m_lowGpuAccumSec = std::max(0.0, m_lowGpuAccumSec - wallDt * 0.5);
    }
}

int AppController::Run() {
    SYSTEM_INFO sysInfo{};
    GetSystemInfo(&sysInfo);
    const double numCores = static_cast<double>(std::max<DWORD>(1, sysInfo.dwNumberOfProcessors));

    const auto startWall = std::chrono::steady_clock::now();
    auto lastWall = startWall;
    const double startCpu = GetProcessCpuTimeSec();

    double simAccum = 0.0;
    double wrappedTime = 0.0;
    constexpr double kFixedDt = 1.0 / 60.0;

    uint64_t frameCount = 0;
    double sumCpuMs = 0.0;
    double sumGpuMs = 0.0;
    uint64_t gpuSamples = 0;
    double smoothedFps = 60.0;
    double lastGpuMs = 0.0;
    double lastCpuMs = 0.0;

    WorldSnapshot world{};
    GetCursorPos(&world.cursorPx);
    world.prevCursorPx = world.cursorPx;
    std::wstring pendingDumpPath = m_opts.dumpFramePath;

    MSG msg{};
    while (m_running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                m_running = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!m_running) break;

        const auto nowWall = std::chrono::steady_clock::now();
        const double totalWallElapsed = std::chrono::duration<double>(nowWall - startWall).count();
        if (m_opts.autoExitSeconds > 0.0 && totalWallElapsed >= m_opts.autoExitSeconds) {
            break;
        }

        // Poll fullscreen / RDP state at ~3 Hz
        const ULONGLONG nowTickMs = GetTickCount64();
        if (nowTickMs - m_lastAutoPausePollMs >= 333) {
            m_autoPause.PollFullscreenAndRemote(m_monMgr.Monitors());
            m_lastAutoPausePollMs = nowTickMs;
        }

        if (m_displayTopologyDirty) {
            m_displayTopologyDirty = false;
            m_monMgr.Refresh();
            std::vector<MonitorInfo> mons = m_monMgr.Monitors();
            for (auto& m : mons) {
                m.enabled = m_cfg.IsMonitorEnabled(m.deviceName);
            }
            if (!m_renderer.IsSuspended()) {
                m_renderer.RebuildMonitors(mons);
            }
            m_snow->OnMonitorsChanged(m_monMgr.Monitors());
            m_winTracker.UpdateIfNeeded(m_monMgr.Monitors(), true);
        }

        const auto& pauseState = m_autoPause.State();
        const bool anyMonitorEnabled = m_renderer.MonitorCount() > 0 || m_renderer.IsSuspended();
        const bool shouldPause = !m_opts.noAutoPause && (pauseState.ShouldAutoPause() || !anyMonitorEnabled);
        if (shouldPause) {
            if (!m_renderer.IsSuspended()) {
                m_renderer.SuspendRendering();
                const wchar_t* reason = pauseState.userPaused ? L"User" :
                                        (pauseState.fullscreenAppActive ? L"Fullscreen" :
                                        (pauseState.sessionLocked ? L"Locked" :
                                        (pauseState.batterySaverOn ? L"Battery Saver" :
                                        (pauseState.displayOff ? L"Display Off" :
                                        (pauseState.remoteSession ? L"Remote" : L"No Monitors")))));
                Logger::Info(L"Auto-pause active: reason=%s (user=%d fs=%d lock=%d saver=%d dispOff=%d rdp=%d)",
                             reason, pauseState.userPaused, pauseState.fullscreenAppActive,
                             pauseState.sessionLocked, pauseState.batterySaverOn,
                             pauseState.displayOff, pauseState.remoteSession);
                m_tray.UpdateTooltip(true, reason);
            }
            // Idle efficiently (~0% CPU) while paused
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            lastWall = std::chrono::steady_clock::now();
            simAccum = 0.0;
            continue;
        } else if (m_renderer.IsSuspended()) {
            m_monMgr.Refresh();
            std::vector<MonitorInfo> mons = m_monMgr.Monitors();
            for (auto& m : mons) {
                m.enabled = m_cfg.IsMonitorEnabled(m.deviceName);
            }
            m_renderer.ResumeRendering(mons);
            m_snow->OnMonitorsChanged(m_monMgr.Monitors());
            m_winTracker.UpdateIfNeeded(m_monMgr.Monitors(), true);
            m_tray.UpdateTooltip(false, nullptr);
            lastWall = std::chrono::steady_clock::now();
        }

        const auto frameWall = std::chrono::steady_clock::now();
        double wallDt = std::chrono::duration<double>(frameWall - lastWall).count();
        lastWall = frameWall;
        wallDt = std::clamp(wallDt, 0.0005, 0.08);
        smoothedFps = smoothedFps * 0.92 + (1.0 / wallDt) * 0.08;

        // Track window layout (event-driven + 2.8 Hz reconcile)
        if (m_winTracker.UpdateIfNeeded(m_monMgr.Monitors(), false)) {
            // Rate-limit topmost re-assertion <= 2 Hz ONLY on foreground changes
            if (m_winTracker.ConsumeTopmostReassertNeeded() && (nowTickMs - m_lastTopmostMs >= 500)) {
                m_renderer.ReassertTopmost();
                m_lastTopmostMs = nowTickMs;
            }
        }

        // Fixed-timestep 60 Hz simulation with catch-up clamp (max 3 ticks normally)
        simAccum += wallDt * m_opts.simTimeScale;
        int steps = 0;
        const int maxSteps = (m_opts.simTimeScale > 1.5) ? 48 : 3;

        const std::vector<MonitorWindowsSnapshot>* activeSnaps = &m_winTracker.Snapshots();
        if (m_opts.testSnowman && !activeSnaps->empty() && !(*activeSnaps)[0].taskbarVisible && !m_monMgr.Monitors().empty()) {
            m_testWinScratch = *activeSnaps;
            const auto& m0 = m_monMgr.Monitors()[0];
            TrackedWindow tb{};
            tb.hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(0x7A5B0001u));
            tb.kind = TrackedWindowKind::Taskbar;
            tb.leftDip = 0.0f;
            tb.topDip = m0.heightDip - 48.0f;
            tb.rightDip = m0.widthDip;
            tb.bottomDip = m0.heightDip;
            tb.cornerRadiusDip = 0.0f;
            tb.hasLedge = true;
            tb.visibleLedgeSpans.push_back({ 0.0f, m0.widthDip });
            m_testWinScratch[0].windowsBottomToTop.push_back(tb);
            m_testWinScratch[0].taskbarIndex = static_cast<int>(m_testWinScratch[0].windowsBottomToTop.size()) - 1;
            m_testWinScratch[0].taskbarVisible = true;
            activeSnaps = &m_testWinScratch;
        }

        world.prevCursorPx = world.cursorPx;
        GetCursorPos(&world.cursorPx);
        world.idleInputSec = QueryIdleInputSeconds();
        world.qualityLevel = (m_cfg.quality == QualityMode::Auto)
            ? m_autoQualityLevel
            : (static_cast<uint32_t>(m_cfg.quality) - 1u);
        world.intensityScale = IntensityToScale(m_cfg.intensity);
        world.windowSnowEnabled = m_cfg.windowSnow;
        world.snowmanEnabled    = m_cfg.snowman;
        world.frostEnabled      = m_cfg.frost;
        world.iciclesEnabled    = m_cfg.icicles;
        world.gustsEnabled      = m_cfg.gusts;
        world.swirlEnabled      = m_cfg.cursorSwirl;
        world.poofEnabled       = m_cfg.poof;
        world.sparklesEnabled   = m_cfg.sparkles;
        world.slowMeltEnabled   = m_cfg.slowMelt;
        world.birdEnabled       = m_cfg.bird;
        world.snowmanAnchor     = static_cast<uint8_t>(m_cfg.snowmanAnchor);
        world.accumulationMinutesTo60Pct = m_cfg.accumulationMinutesTo60Pct;
        world.frostGrowthOverride = m_frostGrowthOverride;
        world.frostDebugMode      = m_frostDebugMode;

        while (simAccum >= kFixedDt && steps < maxSteps) {
            wrappedTime = std::fmod(wrappedTime + kFixedDt, 4096.0);
            world.wrappedTimeSec = wrappedTime;
            world.dt = static_cast<float>(kFixedDt);
            m_snow->Update(world, m_monMgr.Monitors(), *activeSnaps);
            simAccum -= kFixedDt;
            ++steps;
        }
        if (steps >= maxSteps && simAccum > kFixedDt) {
            simAccum = 0.0;
        }

        if (m_snow->ConsumeSnowmanStateDirty()) {
            SnowmanPersistState st{};
            st.exists = (m_snow->Snowman().state != SnowmanBuildState::Hidden &&
                         m_snow->Snowman().state != SnowmanBuildState::Melting);
            st.xDip = m_snow->Snowman().xDip;
            st.monitorDevice = m_snow->Snowman().monitorDevice;
            SaveStateToDisk(st);
        }

        const float targetFps = ComputeTargetFps();
        WeatherMetrics wm = m_snow->GetMetrics(0);
        DebugHudMetrics hudMetrics{};
        hudMetrics.fps = static_cast<float>(smoothedFps);
        hudMetrics.cpuFrameMs = lastCpuMs;
        hudMetrics.gpuFrameMs = lastGpuMs;
        hudMetrics.analyticFlakes = wm.analyticFlakes;
        hudMetrics.cpuFlakes = wm.cpuFlakes;
        hudMetrics.ledgeCount = wm.ledgeCount;
        hudMetrics.drawCalls = 0; // Updated inside RenderFrame
        hudMetrics.workingSetMB = GetWorkingSetMB();
        hudMetrics.qualityLevel = world.qualityLevel;
        hudMetrics.gustFactor = wm.gustFactor;
        hudMetrics.frostGrowth = m_snow->Frost().ScreenFrostLevel();
        hudMetrics.frostGrowthForced = (m_frostGrowthOverride >= 0.0f);
        hudMetrics.frostDebugMode = m_frostDebugMode;
        hudMetrics.snowmanState = wm.snowmanState;

        const std::wstring* dumpPtr = (!pendingDumpPath.empty() && frameCount == static_cast<uint64_t>(m_opts.dumpAtFrame))
            ? &pendingDumpPath : nullptr;

        FramePerfStats perf{};
        if (!m_renderer.RenderFrame(
                m_snow.get(), world, *activeSnaps,
                &m_hud, m_cfg.debugHud, m_cfg.debugOutlines, hudMetrics,
                targetFps, perf, dumpPtr)) {
            break;
        }
        if (dumpPtr) {
            pendingDumpPath.clear();
        }

        ++frameCount;
        lastCpuMs = perf.cpuFrameMs;
        sumCpuMs += perf.cpuFrameMs;
        if (perf.gpuTimingValid) {
            lastGpuMs = perf.gpuFrameMs;
            sumGpuMs += perf.gpuFrameMs;
            ++gpuSamples;
            UpdateAdaptiveQuality(perf.gpuFrameMs, targetFps, wallDt);
        }
    }

    const double totalWallSec = std::max(0.001, std::chrono::duration<double>(
        std::chrono::steady_clock::now() - startWall).count());
    const double cpuSec = GetProcessCpuTimeSec() - startCpu;
    const double avgCpuPct = (cpuSec / (totalWallSec * numCores)) * 100.0;
    const double avgFps = static_cast<double>(frameCount) / totalWallSec;
    const double avgCpuFrameMs = frameCount > 0 ? (sumCpuMs / frameCount) : 0.0;
    const double avgGpuFrameMs = gpuSamples > 0 ? (sumGpuMs / gpuSamples) : 0.0;
    const double wsMB = GetWorkingSetMB();
    const WeatherMetrics finalWm = m_snow->GetMetrics(0);

    Logger::Info(
        L"Session Summary: adapter=%s | monitors=%zu | analytic=%u | cpuFlakes=%u | ledges=%u | snowman=%S | frames=%llu | wall=%.2fs | fps=%.1f | totalCPU=%.3f%% | cpuFrame=%.3fms | gpuFrame=%.3fms | workingSet=%.2fMB",
        m_renderer.AdapterName().c_str(),
        m_renderer.MonitorCount(),
        finalWm.analyticFlakes,
        finalWm.cpuFlakes,
        finalWm.ledgeCount,
        finalWm.snowmanState,
        static_cast<unsigned long long>(frameCount),
        totalWallSec,
        avgFps,
        avgCpuPct,
        avgCpuFrameMs,
        avgGpuFrameMs,
        wsMB);

    return 0;
}

void AppController::Shutdown() {
    m_winTracker.Shutdown();
    m_tray.Shutdown();
    m_autoPause.Shutdown();
    m_hud.Shutdown();
    if (m_snow) {
        m_snow->Shutdown();
        m_snow.reset();
    }
    m_renderer.Shutdown();
    if (m_msgHwnd) {
        DestroyWindow(m_msgHwnd);
        m_msgHwnd = nullptr;
    }
    if (m_msgClass && m_hInstance) {
        UnregisterClassW(kMsgClassName, m_hInstance);
        m_msgClass = 0;
    }
}

} // namespace snowling
