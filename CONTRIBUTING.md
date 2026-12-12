# Contributing to Snowling

Contributions are welcome! Please keep changes focused, clean, and within Snowling's zero-dependency native C++20 / Direct3D 11 architecture.

## Prerequisites (Windows 10/11 x64)

- Visual Studio 2022 (or Build Tools) with **Desktop development with C++** (`MSVC v143+`)
- **Windows 10/11 SDK** (providing `fxc.exe`)
- **CMake 3.24+** and **Ninja**

## Building & Running Tests

```powershell
# Release build + self-test (unit tests, security regressions, 100k JSON fuzzer)
.\build.ps1 -Clean -Selftest
```

### Debug + AddressSanitizer

```powershell
cmake -S . -B build_asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DSNOWLING_ASAN=ON
cmake --build build_asan
.\build_asan\Snowling.exe --selftest
```

## Code Style & Conventions

- C++20 (`/W4 /WX`, zero warnings; HLSL `/WX`, zero warnings).
- Format code according to `.editorconfig` and `.clang-format` (4-space indentation, LF line endings for source, CRLF for `.ps1`).
- Keep `src/core/` weather-agnostic so future weather modules (rain, leaves) can implement `IWeatherModule` without modifying core overlay/tracking code.
- Use [Conventional Commits](https://www.conventionalcommits.org/) (`feat:`, `fix:`, `docs:`, `test:`, `ci:`, `chore:`).
- Do not add third-party dependencies or network/screen-capture APIs.
