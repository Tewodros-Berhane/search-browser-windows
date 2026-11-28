#pragma once

#include "core/PrefsStore.hpp"

#include <filesystem>
#include <optional>
#include <string_view>

namespace search::core {

/// Fresh vs. existing install settlement and first-run migration helpers (SyncDefault + SidebarDefault parity).
struct InstallState {
    static constexpr std::string_view installKey = "install.kind";
    static constexpr std::string_view newValue = "new";
    static constexpr std::string_view existingValue = "existing";
    static constexpr std::string_view littleKey = "links.little";

    /// True if `folder` holds artifacts written by a prior Search run (`session.json`, `windows.json`, `pins.json`).
    static bool ranBefore(const std::filesystem::path& folder);

    /// Settles `install.kind` once before any Preferences field writes defaults.
    static void settle(PrefsStore& store, const std::filesystem::path& folder);
    static bool isNew(const PrefsStore& store);

    /// Settles `links.little` once: true for fresh installs, false for upgrades with existing traces.
    static void settleLittleLinks(PrefsStore& store, const std::filesystem::path& folder);
};

/// Sidebar-vs-top-strip default settlement (Prefs.swift: SidebarDefault parity).
struct SidebarDefault {
    static constexpr std::string_view settledKey = "sidebar.settled";

    /// Sidebar by default for users; top strip by default in automated test worlds unless overridden.
    static constexpr bool fresh(bool testing) noexcept { return !testing; }

    /// Preserves top strip for pre-sidebar upgrades that lack explicit `sidebar`/`manner` keys.
    static void settle(PrefsStore& store, bool testing, const std::filesystem::path& folder);
};

/// Fixed behaviors retired from Settings UI (Prefs.swift: Retired parity).
/// Always return their fixed value in production; honor stored keys only when `honoured()` is true (test mode).
struct Retired {
    static bool honoured() noexcept;
    static void setHonouredForTests(std::optional<bool> overrideValue) noexcept;

    static bool on(std::string_view key, const PrefsStore& store);
    static bool off(std::string_view key, const PrefsStore& store);
};

} // namespace search::core
