# Performance Methodology & Measurements

All measurements below were recorded on the target development system with the hardened `Release` build (`x64`, static CRT, `/O2 /GL`).

## Test Hardware & Environment

- **GPU Adapter Selected (`DXGI_GPU_PREFERENCE_MINIMUM_POWER`):** NVIDIA GeForce GTX 1650
- **Build Configuration:** `Release` (`CMake` + `Ninja` + `MSVC 19.44`, `Windows SDK 10.0.26100.0`)

## Dendritic Hoarfrost Measurements (`--frost-preview`)

Measured via D3D11 disjoint timestamp queries (`40` iterations, `5`-frame warmup, `High` quality, `growth = 1.0`):

| Resolution | Cold Generation (2 worker threads) | Cached Startup Load | Texture VRAM (base) | GPU Off | GPU On | Frost GPU Delta |
|------------|------------------------------------|---------------------|---------------------|---------|--------|-----------------|
| `1920x1080` (`100%` DPI) | `519.51 ms` (non-blocking) | `32.76 ms` | `8.12 MB` | `0.004 ms` | `0.084 ms` | **`+0.080 ms` (`0.48%` of `16.67 ms`)** |
| `3840x2160` (`150%` DPI) | `519.51 ms` (non-blocking) | `32.76 ms` | `8.17 MB` | `0.007 ms` | `0.418 ms` | **`+0.411 ms` (`2.47%` of `16.67 ms`)** |

## Live Overlay Soak Check (60 Seconds)

Run with `--verbose --no-autopause --frost-growth 0.75 --duration 60` and process mitigations active:

| Sample Time | Handles | Working Set | Private Memory | Cumulative CPU Time |
|-------------|---------|-------------|----------------|---------------------|
| `T = 5s` | `371` | `49.79 MB` | `67.66 MB` | `0.69 s` |
| `T = 30s` | `374` | `43.78 MB` | `61.64 MB` | `1.77 s` |
| `T = 55s` | `374` | `43.80 MB` | `61.64 MB` | `2.97 s` |

- Process exited cleanly (`0`) with flat handle count (`374`) and working set (`43.8 MB` vs `80 MB` budget).
- During the earlier Milestone 5 live render capture (`1080p`, `60 fps`, `Snowfall` intensity, `Q:High`), the Perf HUD reported `59.9 fps`, `CPU: 0.25 ms`, `GPU: 0.50 ms`, `RAM: 38.3 MB`, `Draws: 14`.
