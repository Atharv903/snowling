# Changelog

All notable changes to Snowling are documented in this file.
The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.1.1] - 2026-12-12

### Fixed
- Fixed pinned commit SHA for `softprops/action-gh-release` in `.github/workflows/release.yml`.

## [0.1.0] - 2026-12-12

### Added
- Native click-through DirectComposition + Direct3D 11 per-monitor overlay (`DXGI_GPU_PREFERENCE_MINIMUM_POWER`).
- Event-driven Win32/DWM window tracking with rounded-corner punch-out occlusion and top-ledge snow accumulation.
- Three-layer snowfall simulation (analytic FAR/MID/NEAR flakes + CPU landing flakes, wind gusts, cursor swirl) that automatically avoids foreground active windows.
- Taskbar snow accumulation and animated procedural SDF snowman (blinking, cursor tracking, waving, gusts/shivering, idle sleep, seasonal hats).
- Procedural dendritic hoarfrost along screen edges and unfocused windows with 1/8-res cursor wipe and inward regrowth.
- Procedural bottom-edge icicles with dripping and shattering shards, mound sparkles, window-close snow poofs, and optional hopping taskbar bird.
- System tray menu, `Ctrl+Alt+S` / `Ctrl+Alt+G` / `Ctrl+Alt+D` hotkeys, auto-pause rules (fullscreen, lock, display off, battery saver, RDP), adaptive quality, and `--selftest` / `--frost-preview` tooling.
- Security hardening: System32-only DLL search, process mitigation policies, bounded JSON parser with 100k mutation fuzzer, validated frost cache, and `/GS` / `/sdl` / `/guard:cf` / `/guard:ehcont` / `/CETCOMPAT` build flags.
