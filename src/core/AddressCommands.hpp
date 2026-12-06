#pragma once

#include "core/SettingsIndex.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace search::core {

/// Built-in & dynamic Omnibox commands (`AddressCommands.swift` parity, zero AI commands).
struct AddressCommand {
    enum class Kind {
        Settings,
        NewTab,
        NewPrivateTab,
        NewSpace,
        Bookmarks,
        History,
        Downloads,
        Passwords,
        ToggleSidebar,
        Archive,
        Menu,
        SettingsPage,
    };

    Kind kind = Kind::Settings;
    std::string id;        // e.g. "app.settings", "file.newTab", or page key
    std::string title;     // User-facing command title
    std::string shortcut;  // Optional Windows shortcut hint (e.g. "Ctrl+L")
    std::optional<settings::Page> settingsPage;

    std::string internalUrl() const;
    bool operator==(const AddressCommand&) const = default;
};

class AddressCommands {
public:
    struct Availability {
        bool commandBarEnabled = true;
        bool activeTabIsWeb = false;
        bool usesSpaces = true;
        bool archiveEnabled = true;
        bool showsPinRows = true;
        bool canFoldGroups = false;
        bool canUnfoldGroups = false;
    };

    static std::optional<AddressCommand> matching(std::string_view typed, const Availability& avail);
    static std::optional<AddressCommand> matchNear(std::string_view typed, const Availability& avail);
    static std::vector<AddressCommand> listed(std::string_view typed,
                                              const Availability& avail,
                                              const std::unordered_set<std::string>& takenIds = {},
                                              size_t limit = 4);
};

} // namespace search::core
