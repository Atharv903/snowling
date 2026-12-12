# Privacy & Security Design

Snowling observes window geometry to place snow on window ledges and hide snow behind foreground apps. It is engineered to avoid collecting or inspecting user content.

## What Snowling Reads

- **Window rectangles & z-order:** via `DwmGetWindowAttribute(DWMWA_EXTENDED_FRAME_BOUNDS)` and `EnumWindows` (capped at `256` windows per pass).
- **Window state flags:** `IsWindowVisible`, `IsIconic`, `DWMWA_CLOAKED`, `DWMWA_WINDOW_CORNER_PREFERENCE`, `WS_EX_TRANSPARENT` / `WS_EX_TOOLWINDOW`, and `GetWindowTextLengthW(hwnd) == 0` (boolean length check only; title text is never read).
- **Cursor position & idle duration:** `GetCursorPos` (for cursor swirl and frost wiping) and `GetLastInputInfo` (idle timestamp only, for snowman sleep).
- **Monitor & session state:** DPI/bounds (`EnumDisplayMonitors`), taskbar rect (`SHAppBarMessage`), fullscreen state (`SHQueryUserNotificationState`), session lock/RDP (`WTSRegisterSessionNotification`), and battery/display state.

## What Snowling Never Does

- **Never reads window titles, process names, or executable paths** of other apps.
- **Never captures screen pixels** (`PrintWindow`, `BitBlt`, and `Windows.Graphics.Capture` are not used).
- **Never installs keyboard/mouse hooks** (`SetWindowsHookEx` is not used; only `RegisterHotKey` for `Ctrl+Alt+S`/`G`/`D`).
- **Never accesses the network:** `dumpbin /imports` confirms zero network DLLs (`ws2_32`, `wininet`, `winhttp`, `urlmon`).
- **Never requires administrator privileges** or writes outside `%APPDATA%\Snowling`, `%LOCALAPPDATA%\Snowling`, and `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` (only when "Start with Windows" is enabled).
