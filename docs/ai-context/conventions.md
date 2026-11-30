# Search for Windows conventions

Use C++20 even when modern-cpp discusses C++23/26 facilities. Preserve Win32/COM/
DirectComposition stack; winui-app's C# bootstrap does not authorize a rewrite.
Follow ../../.clang-format, ../../.editorconfig and existing neighboring patterns.
Reuse CMake, existing CTest executables, MSVC /W4 /WX /permissive- /utf-8 /EHsc.
Follow RAII and existing core/engine/UI boundaries. No new dependencies without approval.

Existing specialist skills live at ../../../.agents/skills: cpp-pro, modern-cpp,
msvc-cl, microsoft-docs, winui-app, planning-and-task-breakdown and
principle-guard-the-context-window. Inspect and reuse; do not overwrite or duplicate them.
