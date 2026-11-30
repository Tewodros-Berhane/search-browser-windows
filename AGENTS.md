# Search for Windows — Agent Guidelines

- **Target Stack:** C++20 (`/std:c++20`), Win32 + DirectComposition + Direct2D/DirectWrite + `ICoreWebView2CompositionController` (Microsoft Edge WebView2).
- **Non-Goals:** No AI features (`Engine/`, `AI*.swift`, `search-mcp`), no Electron/CEF bundle bloat, no .NET runtime dependency.
- **Design Parity:** Match the macOS `Search` tokens in `src/core/DesignTokens.hpp` (`Palette`, `Greys`, `Metrics`), spring physics in `src/core/Motion.hpp` (`glide`, `settle`, `light`), OKLab space gradients in `src/core/ColorMath.hpp`, and JSON schemas in `src/core/Models.hpp` (`SYNC.md` compatible).
- **C++ Discipline:** Use RAII (`wil::com_ptr` / `ComPtr` or `UniqueHandle`), avoid raw `new`/`delete`, keep `search_core` pure C++20 free of HWND/COM UI dependencies so unit tests stay fast, and compile with `/W4 /permissive- /utf-8`.
- **Local Skills:** Check `.agents/skills/` (`cpp-pro`, `modern-cpp`, `msvc-cl`, `microsoft-docs`, `winui-app`, `planning-and-task-breakdown`, `principle-guard-the-context-window`) before architectural or Win32/WebView2 changes.

- Shared workflow/context: read docs/ai-context/index.md and docs/ai-context/verification.md.
- Existing specialist skills are at ../.agents/skills/ in this workspace. They
  may not auto-load when an agent starts at this Git root; inspect discovery.
- Retain ../docs/g4-implementation-plan.md as the active implementation plan
  (G4.1-G4.6 marked Done; re-verify Debug/Release and live smoke after current dirty-tree UI edits).
- Existing C++20/native/no-AI product constraints govern broader skill guidance.
- Cross-agent collaboration: read [project-context.md](../docs/ai-collaboration/project-context.md),
  [workflow.md](../docs/ai-collaboration/workflow.md), and [changes/README.md](../docs/ai-collaboration/changes/README.md);
  OpenCode job/command routing is in [opencode-workflow.md](docs/ai-context/opencode-workflow.md).
