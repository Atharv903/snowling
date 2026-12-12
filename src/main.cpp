#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/app_controller.h"
#include "core/logger.h"
#include "weather/snow/frost_preview.h"
#include "../tests/selftest.h"

namespace {

void ApplyProcessMitigations() {
    // Defense-in-depth process mitigations (skipping ProcessDynamicCodePolicy because
    // D3D11/DXGI GPU drivers require dynamic code generation).
    PROCESS_MITIGATION_IMAGE_LOAD_POLICY img{};
    img.NoRemoteImages = 1;
    img.PreferSystem32Images = 1;
    SetProcessMitigationPolicy(ProcessImageLoadPolicy, &img, sizeof(img));

    PROCESS_MITIGATION_STRICT_HANDLE_CHECK_POLICY strict{};
    strict.RaiseExceptionOnInvalidHandleReference = 1;
    strict.HandleExceptionsPermanentlyEnabled = 1;
    SetProcessMitigationPolicy(ProcessStrictHandleCheckPolicy, &strict, sizeof(strict));

    PROCESS_MITIGATION_EXTENSION_POINT_DISABLE_POLICY ext{};
    ext.DisableExtensionPoints = 1;
    SetProcessMitigationPolicy(ProcessExtensionPointDisablePolicy, &ext, sizeof(ext));
}

LONG WINAPI SnowlingUnhandledExceptionFilter(EXCEPTION_POINTERS* ep) {
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    void* addr = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : nullptr;
    snowling::Logger::Error(L"Unhandled exception 0x%08X at 0x%p", code, addr);
    snowling::Logger::Shutdown();
    return EXCEPTION_EXECUTE_HANDLER;
}

void AttachParentConsoleForCli() {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD fileType = (hOut && hOut != INVALID_HANDLE_VALUE) ? GetFileType(hOut) : FILE_TYPE_UNKNOWN;
    if (fileType != FILE_TYPE_UNKNOWN) {
        // Stdout/stderr already redirected to pipe or file; keep existing CRT handles
        return;
    }
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* fOut = nullptr;
        FILE* fErr = nullptr;
        freopen_s(&fOut, "CONOUT$", "w", stdout);
        freopen_s(&fErr, "CONOUT$", "w", stderr);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    // Prevent DLL search-order hijacking from working directory before any DLL loads
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetDllDirectoryW(L"");
    ApplyProcessMitigations();

    // Must be called before any HWND is created
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    bool runSelftest = false;
    std::wstring frostPreviewDir;
    snowling::RunOptions opts{};

    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--selftest") == 0) {
            runSelftest = true;
        } else if (wcscmp(argv[i], L"--frost-preview") == 0 && i + 1 < argc) {
            frostPreviewDir = argv[++i];
        } else if (wcscmp(argv[i], L"--frost-growth") == 0 && i + 1 < argc) {
            double fg = _wtof(argv[++i]);
            if (std::isfinite(fg)) {
                opts.frostGrowthOverride = static_cast<float>(std::clamp(fg, 0.0, 1.0));
            }
        } else if (wcscmp(argv[i], L"--frost-debug") == 0 && i + 1 < argc) {
            ++i;
            if (_wcsicmp(argv[i], L"height") == 0) opts.frostDebugMode = 1;
            else if (_wcsicmp(argv[i], L"normals") == 0) opts.frostDebugMode = 2;
            else if (_wcsicmp(argv[i], L"arrival") == 0) opts.frostDebugMode = 3;
            else if (_wcsicmp(argv[i], L"wipe") == 0) opts.frostDebugMode = 4;
            else opts.frostDebugMode = 0;
        } else if (wcscmp(argv[i], L"--verbose") == 0) {
            opts.verbose = true;
        } else if (wcscmp(argv[i], L"--hud") == 0) {
            opts.forceHud = true;
        } else if (wcscmp(argv[i], L"--outlines") == 0) {
            opts.forceOutlines = true;
        } else if (wcscmp(argv[i], L"--no-autopause") == 0) {
            opts.noAutoPause = true;
        } else if (wcscmp(argv[i], L"--test-snowman") == 0) {
            opts.testSnowman = true;
        } else if (wcscmp(argv[i], L"--bird") == 0) {
            opts.forceBird = true;
        } else if (wcscmp(argv[i], L"--ulw") == 0) {
            opts.backend = snowling::OverlayBackend::UpdateLayeredWindow;
        } else if (wcscmp(argv[i], L"--no-layered") == 0) {
            opts.backend = snowling::OverlayBackend::DCompNoLayered;
        } else if (wcscmp(argv[i], L"--duration") == 0 && i + 1 < argc) {
            double dur = _wtof(argv[++i]);
            if (std::isfinite(dur) && dur > 0.0) {
                opts.autoExitSeconds = std::clamp(dur, 0.1, 86400.0);
            }
        } else if (wcscmp(argv[i], L"--time-scale") == 0 && i + 1 < argc) {
            double ts = _wtof(argv[++i]);
            if (std::isfinite(ts) && ts > 0.0) {
                opts.simTimeScale = std::clamp(ts, 0.01, 100.0);
            }
        } else if (wcscmp(argv[i], L"--dump-frame") == 0 && i + 1 < argc) {
            opts.dumpFramePath = argv[++i];
        } else if (wcscmp(argv[i], L"--dump-at") == 0 && i + 1 < argc) {
            opts.dumpAtFrame = std::clamp(_wtoi(argv[++i]), 0, 1000000);
        } else if (wcscmp(argv[i], L"--intensity") == 0 && i + 1 < argc) {
            ++i;
            if (_wcsicmp(argv[i], L"flurry") == 0) opts.intensityOverride = 0;
            else if (_wcsicmp(argv[i], L"snowfall") == 0) opts.intensityOverride = 1;
            else if (_wcsicmp(argv[i], L"blizzard") == 0) opts.intensityOverride = 2;
        }
    }
    if (argv) {
        LocalFree(argv);
    }

    if (runSelftest) {
        AttachParentConsoleForCli();
        return snowling::RunSelfTests();
    }

    if (!frostPreviewDir.empty()) {
        AttachParentConsoleForCli();
        return snowling::RunFrostPreview(frostPreviewDir);
    }

    // Single-instance mutex (skipped only for timed automated benchmark runs)
    HANDLE mutex = nullptr;
    if (opts.autoExitSeconds <= 0.0) {
        mutex = CreateMutexW(nullptr, TRUE, L"Local\\Snowling_SingleInstance_{7E4B9A12-3D08-4F6E-91A2-5C8D0E4B1F30}");
        if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
            if (mutex) CloseHandle(mutex);
            return 0;
        }
    }

    snowling::Logger::Init(opts.verbose);
    SetUnhandledExceptionFilter(SnowlingUnhandledExceptionFilter);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

    int exitCode = 0;
    {
        snowling::AppController app;
        if (!app.Init(hInstance, opts)) {
            snowling::Logger::Error(L"AppController::Init failed.");
            exitCode = 1;
        } else {
            exitCode = app.Run();
        }
        app.Shutdown();
    }

    snowling::Logger::Shutdown();
    if (mutex) CloseHandle(mutex);
    return exitCode;
}
