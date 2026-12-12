# Snowling

Ambient native snowfall, window-ledge snow accumulation, dendritic window frost, icicles, and a taskbar snowman for Windows 10/11.

[![CI](https://github.com/Atharv903/snowling/actions/workflows/ci.yml/badge.svg)](https://github.com/Atharv903/snowling/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/Atharv903/snowling)](https://github.com/Atharv903/snowling/releases/latest)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-0078D6.svg)](#build-from-source)

![Snowling Demo](docs/images/demo.gif)

---

## Features

- **Native & Click-Through:** Single self-contained C++20 / Direct3D 11 / DirectComposition executable (`WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE`), never steals focus, and never appears in Alt-Tab or the taskbar.
- **Three-Layer Snowfall:** Analytic GPU far/mid/near bokeh flakes plus CPU landing flakes, wind gusts, and cursor swirl. Falling snow automatically clears over your active foreground window so work stays distraction-free.
- **Window Accumulation & Occlusion:** Event-driven Win32/DWM window tracking with rounded-corner punch-out occlusion, 1D heightmap snow mounds on top ledges, shedding when moving windows quickly, and close "poofs".
- **Taskbar Snowman & Icicles:** Builds a procedural SDF snowman on accumulated taskbar snow (cursor tracking, waving, blinking, shivering in gusts, idle sleep, seasonal hats) alongside dripping/shattering bottom-edge icicles.
- **Dendritic Hoarfrost:** Pre-generated 6-fold hex-symmetric hoarfrost along screen edges and unfocused windows with 1/8-res cursor wiping and inward regrowth.
- **Power & Fullscreen Aware:** Selects `DXGI_GPU_PREFERENCE_MINIMUM_POWER` to keep hybrid dGPUs asleep, enables EcoQoS on battery, and pauses completely (`0%` render cost) for fullscreen apps/games, lock screen, display off, battery saver, or RDP.

### Screenshots

| Window Ledges, Icicles & Snowman | Dendritic Screen-Edge Hoarfrost | Debug Outlines & Taskbar Bird |
|---|---|---|
| ![Window ledges and snowman](docs/images/snowman_ledges.png) | ![Dendritic hoarfrost](docs/images/dendritic_frost.png) | ![Debug outlines](docs/images/debug_outlines.png) |

---

## How It Works

1. **Per-Monitor DirectComposition Overlay:** Creates one transparent topmost layered window per monitor (`Per-Monitor DPI v2`), bound to a premultiplied-alpha flip-sequential swap chain paced via `DwmFlush`.
2. **Window Tracking:** Uses `SetWinEventHook(WINEVENT_OUTOFCONTEXT)` plus a 2–4 Hz `EnumWindows` z-order reconcile and `DWMWA_EXTENDED_FRAME_BOUNDS` to build uncovered 1D top-ledge spans.
3. **Occlusion & Accumulation:** Renders far flakes, screen-edge frost, bottom-to-top rounded-rect window punch-outs + window decorations, near/mid flakes, and a final active-window punch-out so foreground apps stay clear.
4. **Procedural Assets:** All flake atlases, frost strips (`frost_v2.bin` cache), grain textures, and SDF shapes are generated procedurally—no external art assets or runtime shader compilers.

---

## Install

1. Download the latest `Snowling-v*-win64.zip` from [GitHub Releases](https://github.com/Atharv903/snowling/releases/latest).
2. Extract the archive and run `Snowling.exe` (no installation or administrator rights required).
3. Control Snowling from its system tray icon or press `Ctrl+Alt+S` to pause/resume.

---

## Build from Source

### Prerequisites

- Windows 10/11 x64
- Visual Studio 2022 (or Build Tools) with **Desktop development with C++**
- Windows 10/11 SDK (provides `fxc.exe`)
- CMake 3.24+ and Ninja

### Build & Test Commands

```powershell
# Clean Release build + unit/regression/fuzz self-tests
.\build.ps1 -Clean -Selftest
```

```powershell
# Debug + AddressSanitizer build
cmake -S . -B build_asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DSNOWLING_ASAN=ON
cmake --build build_asan -j 2
.\build_asan\Snowling.exe --selftest
```

---

## Usage

- **Tray Menu:** Right-click the Snowling tray icon to adjust Intensity (`Flurry`, `Snowfall`, `Blizzard`), Quality (`Auto`, `Low`, `Med`, `High`), FPS cap, Snowman anchor, per-monitor toggles, Start with Windows, Clear Snow, and Debug overlays.
- **Hotkeys:**
  - `Ctrl+Alt+S`: Pause / Resume
  - `Ctrl+Alt+G`: Cycle screen-edge frost growth (`auto` / `0.1` / `0.25` / `0.5` / `0.75` / `1.0`)
  - `Ctrl+Alt+D`: Cycle frost debug view (`off` / `height` / `normals` / `arrival` / `wipe`)
- **CLI Flags:** `--selftest`, `--frost-preview <dir>`, `--frost-growth <0..1>`, `--frost-debug <none|height|normals|arrival|wipe>`, `--hud`, `--outlines`, `--intensity <flurry|snowfall|blizzard>`, `--duration <sec>`, `--verbose`.

---

## Configuration Reference

Stored at `%APPDATA%\Snowling\config.json` (validated and clamped on load; falls back to defaults on invalid/corrupt input):

| Key | Type | Valid Values / Range | Default |
|---|---|---|---|
| `version` | int | `1..10` | `1` |
| `intensity` | string | `"Flurry"`, `"Snowfall"`, `"Blizzard"` | `"Snowfall"` |
| `quality` | string | `"Auto"`, `"Low"`, `"Med"`, `"High"` | `"Auto"` |
| `fpsCap` | string \| int | `"Auto"`, `30`, `60` | `"Auto"` |
| `snowmanAnchor` | string | `"Left"`, `"NearTray"`, `"Random"` | `"Left"` |
| `windowSnow` | bool | `true` / `false` | `true` |
| `snowman` | bool | `true` / `false` | `true` |
| `frost` | bool | `true` / `false` | `true` |
| `icicles` | bool | `true` / `false` | `true` |
| `gusts` | bool | `true` / `false` | `true` |
| `cursorSwirl` | bool | `true` / `false` | `true` |
| `poof` | bool | `true` / `false` | `true` |
| `sparkles` | bool | `true` / `false` | `true` |
| `slowMelt` | bool | `true` / `false` | `false` |
| `bird` | bool | `true` / `false` | `false` |
| `startWithWindows` | bool | `true` / `false` | `false` |
| `debugHud` | bool | `true` / `false` | `false` |
| `debugOutlines` | bool | `true` / `false` | `false` |
| `accumulationMinutesTo60Pct` | float | `1.0..60.0` | `10.0` |
| `disabledMonitors` | string[] | Up to 64 device names (`<= 128` chars) | `[]` |

---

## Performance

Measured on **NVIDIA GeForce GTX 1650** (Release x64, `High` quality); see [docs/performance.md](docs/performance.md) for full methodology:

- **Dendritic Frost GPU Delta (`1080p`):** `+0.080 ms` (`0.48%` of `16.67 ms` frame budget)
- **Dendritic Frost GPU Delta (`4K`):** `+0.411 ms` (`2.47%` of `16.67 ms`)
- **Frost Cache Load (`frost_v2.bin`):** `32.76 ms` (`519.51 ms` cold non-blocking generation)
- **Live 60s Soak:** `43.80 MB` working set, flat `374` handles (`< 80 MB` budget)
- **Self-Tests:** `85 passed, 0 failed` (Release and Debug+ASan, including 100k JSON mutation fuzzer)

---

## Privacy & Security

- **Zero network access** (`ws2_32`, `wininet`, `winhttp`, `urlmon` are not imported).
- **No screen capture, keylogging, or title reading:** reads only window bounds, z-order, and cloaked/minimized state. See [docs/privacy.md](docs/privacy.md) and [SECURITY.md](SECURITY.md).
- **Hardened binary:** `LOAD_LIBRARY_SEARCH_SYSTEM32`, `SetProcessMitigationPolicy` (ImageLoad, StrictHandleCheck, ExtensionPointDisable), `/GS`, `/sdl`, `/guard:cf`, `/guard:ehcont`, `/Qspectre`, ASLR, NX, and CET compatibility.

---

## Known Limitations

- Left/right vertical taskbars degrade gracefully without snowman placement.
- Only one weather module (snow) is implemented in v0.1.0.
- Fullscreen exclusive/borderless detection relies on `SHQueryUserNotificationState` plus foreground-monitor coverage checks.

## Troubleshooting

- **Tray icon hidden:** Check the Windows taskbar overflow chevron (`^`) or restart with `--verbose` and inspect `%LOCALAPPDATA%\Snowling\logs\snowling.log`.
- **Paused automatically:** Snowling pauses when a fullscreen app/game is active, battery saver is on, display is off, screen is locked, or inside an RDP session.
- **Reset state/config:** Delete `%APPDATA%\Snowling\config.json` and `state.json`, or use **Clear Snow** in the tray menu.

## Roadmap

- Rain module (`IWeatherModule` implementation with window-ledge splashes)
- Autumn leaves module (`IWeatherModule` implementation)

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) and [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).

## License

[MIT](LICENSE) © 2026 Atharv903

## Acknowledgements

Inspired by Weatherling for macOS; not affiliated.
