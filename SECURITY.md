# Security Policy

## Supported Versions

| Version | Supported |
| ------- | --------- |
| 0.1.x   | Yes       |

## Reporting a Vulnerability

Please report security vulnerabilities privately via **GitHub Private Vulnerability Reporting**
(the **Security -> Advisories -> Report a vulnerability** button on this repository).
Do not open a public issue for unpatched security bugs.

- **Initial acknowledgment:** within 72 hours
- **Status update / triage:** within 7 days

## Threat Model Summary

Snowling runs unprivileged as a normal desktop user:
- **No network access:** Zero network DLLs are linked or loaded.
- **No screen capture or keylogging:** Uses only `DwmGetWindowAttribute` bounds/cloaked status and `EnumWindows` z-order; never reads window titles, process names, or screen pixels.
- **Untrusted local files:** `%APPDATA%\Snowling\config.json`, `state.json`, and `%LOCALAPPDATA%\Snowling\cache\frost_v2.bin` are strictly bounds-checked, depth-limited, size-validated, and fall back to safe defaults on corruption.
- **Windows hardening:** Restricts DLL search paths (`LOAD_LIBRARY_SEARCH_SYSTEM32`), enables process mitigation policies (`ImageLoad`, `StrictHandleCheck`, `ExtensionPointDisable`), and compiles with `/GS`, `/sdl`, `/guard:cf`, `/guard:ehcont`, `/Qspectre`, ASLR, NX, and CET compatibility.
