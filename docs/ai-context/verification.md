# Search for Windows verification

Working directory for commands: repository root search-browser-windows.
Status on current 21-file working tree (2026-11-29):

| Check | Command | Current evidence |
| --- | --- | --- |
| Debug configure & build | cmake --preset x64-debug && cmake --build --preset x64-debug | PASS (`scripts\build.bat x64-debug`, 2026-11-29) |
| Debug tests | ctest --test-dir build/x64-debug --output-on-failure | PASS (`5/5`: CoreTests, G1Tests, G2Tests, G3Tests, G4Tests; 0.51s) |
| Release configure & build | cmake --preset x64-release && cmake --build --preset x64-release | FAIL (`LNK1104` on `Search.exe`, locked by running `PID 3264`) |
| Release tests | ctest --test-dir build/x64-release --output-on-failure | Pending Release relink (preset lacks `x64-release` testPreset) |
| Native smoke | G4.6 omnibox/history/bookmarks/home/hover/caret checks | Pending Release relink |

CMakePresets.json has no x64-release test preset. Do not report README's release
test command as passed. Configuration may fetch dependencies and requires approval.
Use a Visual Studio developer shell; preserve native tooling and test isolation.
Do not use Playwright to claim native window/chrome verification.

Done means G4 criteria met with actual Debug/Release and native UI evidence,
warning gates clean, security/architecture constraints preserved and review findings
resolved. Record PASS/FAIL/SKIPPED/UNAVAILABLE, command, cwd, date and limitations.
