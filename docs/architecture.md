# Snowling Architecture

Snowling is split into a weather-agnostic Win32/DirectComposition core (`src/core/`) and pluggable weather modules (`src/weather/`) implementing `IWeatherModule`.

```text
+-------------------------------------------------------------------+
|                        AppController (main loop)                  |
|  - Single-instance mutex, DLL & mitigation hardening              |
|  - 60 Hz fixed-timestep simulation + DwmFlush frame pacing        |
|  - Auto-pause rules (fullscreen, lock, display off, RDP, saver)   |
|  - Tray icon, global hotkeys, config.json / state.json persistence|
+------------------+------------------------------+-----------------+
                   |                              |
                   v                              v
+----------------------------------+   +----------------------------+
|   MonitorManager & WindowTracker |   |      DCompRenderer         |
| - Per-monitor DPI v2 bounds      |   | - Minimum-power DXGI GPU   |
| - WINEVENT_OUTOFCONTEXT hooks    |   | - Per-monitor WS_EX_LAYERED|
| - 2-4 Hz EnumWindows z-order     |   |   + WS_EX_TRANSPARENT hwnd |
| - 1D span subtraction for ledges |   | - Flip-sequential DComp    |
+------------------+---------------+   +-------------+--------------+
                   |                                 |
                   +----------------+----------------+
                                    v
                   +---------------------------------+
                   |   IWeatherModule (SnowModule)   |
                   | - Analytic FAR / MID / NEAR     |
                   | - CPU landing flakes + heightmap|
                   | - Dendritic frost generator     |
                   | - Procedural SDF snowman & bird |
                   | - Bottom-edge icicles           |
                   +---------------------------------+
```

## Per-Monitor Render Order

1. **Clear** swap chain back buffer to premultiplied transparent `(0, 0, 0, 0)`.
2. **`RenderFar`**: instanced analytic far snowflakes behind all windows.
3. **`RenderWindowStack`**:
   - Screen-edge dendritic hoarfrost (8 edge/corner quads, behind windows, taskbar-safe).
   - For each tracked window from **bottom to top** of z-order:
     1. **Punch-out**: rounded-rect SDF alpha mask with `SrcBlend=ZERO, DestBlend=INV_SRC_ALPHA` to erase anything behind that window.
     2. **Window decorations**: unfocused window frost, top-ledge snow mound (`R16_FLOAT` heightmap), bottom-edge icicles, and (on the taskbar layer) the SDF snowman + optional hopping bird.
4. **`RenderNear`**:
   - Analytic MID/NEAR bokeh flakes + CPU landing flakes/particles/droplets/shards.
   - Foreground active-window punch-out + decoration redraw so falling snow stays clear of the active window.
5. **Optional `DebugHud`**: perf metrics and tracked window/ledge outlines.
