# Search Browser for Windows

A ground-up Windows remake of the original macOS **Search** browser ([driceroland/Search](https://github.com/driceroland/Search)), built natively with **C++20 + Win32 / DirectComposition / Direct2D + Microsoft Edge WebView2**.

Search for Windows recreates the original macOS Search experience (`v1.0.22`) — its minimal card chrome, spring animations, vertical/top tab layouts, tab sleeping, ad/tracker blocking, reading & dark modes, and local DPAPI / Windows Hello password vault — tailored for Windows 10/11 without any AI bloat.

- **Original macOS Repository:** <https://github.com/driceroland/Search> (`https://github.com/driceroland/Search.git`)

## Requirements (Windows 10 22H2+ / Windows 11)

- **Visual Studio 2022 / Build Tools** (Desktop development with C++ + Windows 10/11 SDK)
- **CMake 3.24+** & **Ninja**
- **Microsoft Edge WebView2 Runtime** (preinstalled on Windows 10/11)
- **WebView2 SDK** + `nlohmann_json` (fetched via `scripts/download-deps.ps1` or `vcpkg`)

Check/install prerequisites:
```powershell
.\scripts\setup-toolchain.ps1
.\scripts\download-deps.ps1
```

## Build & Test

```powershell
cmake --preset x64-debug
cmake --build --preset x64-debug
ctest --preset x64-debug --output-on-failure
```

Release (LTCG / size-optimized):
```powershell
cmake --preset x64-release
cmake --build --preset x64-release
ctest --preset x64-release --output-on-failure
```
