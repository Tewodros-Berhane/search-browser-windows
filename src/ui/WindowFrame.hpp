#pragma once

#include "core/Models.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace search::ui {

struct WindowRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    bool maximized = false;

    bool operator==(const WindowRect&) const = default;
};

struct WindowRecord {
    std::string id;
    std::optional<WindowRect> frame;
    std::string space = models::Space::firstID;
    std::optional<std::string> merge;
    std::optional<bool> tucked;
    std::optional<bool> folded;
    std::optional<std::vector<std::string>> rows;

    bool operator==(const WindowRecord&) const = default;
};

/// Persistent window geometry validation, clamping, and `windows.json` atomic I/O (Windows.swift parity).
struct WindowFrame {
    /// Rejects collapsed/corrupt rectangles (`width <= 100 || height <= 100`, Windows.swift:52).
    static bool isValid(const WindowRect& r) noexcept { return r.width > 100 && r.height > 100; }

    /// Clamps `r` to minimum window dimensions and ensures it stays inside `workArea`.
    static WindowRect clampToWorkArea(const WindowRect& r,
                                      const WindowRect& workArea,
                                      int minWidth = 640,
                                      int minHeight = 420) noexcept;

    /// Merges open windows with stored un-restored records without duplicating IDs (Windows.swift:607).
    static std::vector<WindowRecord> carried(const std::vector<WindowRecord>& open,
                                             const std::vector<WindowRecord>& stored);

    static std::vector<WindowRecord> loadRecords(const std::filesystem::path& file);
    static void saveRecords(const std::filesystem::path& file,
                            const std::vector<WindowRecord>& records,
                            bool now = false);
};

} // namespace search::ui
