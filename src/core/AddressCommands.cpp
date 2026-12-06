#include "core/AddressCommands.hpp"
#include "core/Address.hpp"
#include "core/Fuzzy.hpp"

#include <array>
#include <cctype>
#include <vector>

namespace search::core {

namespace {

struct StaticCommandSpec {
    AddressCommand::Kind kind;
    std::string_view id;
    std::string_view title;
    std::string_view shortcut;
    std::array<std::string_view, 3> aliases;
    size_t aliasCount;
};

constexpr std::array<StaticCommandSpec, 10> kStaticCommands{{
    {AddressCommand::Kind::Settings, "app.settings", "Settings", "Ctrl+,", {"settings", "preferences", ""}, 2},
    {AddressCommand::Kind::NewTab, "file.newTab", "New Tab", "Ctrl+T", {"new tab", "", ""}, 1},
    {AddressCommand::Kind::NewPrivateTab, "file.newPrivateTab", "New Private Tab", "Ctrl+Shift+N",
     {"new private tab", "private tab", ""}, 2},
    {AddressCommand::Kind::NewSpace, "spaces.new", "New Space", "", {"new space", "", ""}, 1},
    {AddressCommand::Kind::Bookmarks, "bookmarks.show", "Bookmarks", "", {"bookmarks", "", ""}, 1},
    {AddressCommand::Kind::History, "history.show", "History", "Ctrl+H", {"history", "", ""}, 1},
    {AddressCommand::Kind::Archive, "history.archive", "Archive", "", {"archive", "closed tabs", ""}, 2},
    {AddressCommand::Kind::Downloads, "history.downloads", "Downloads", "Ctrl+J", {"downloads", "", ""}, 1},
    {AddressCommand::Kind::Passwords, "app.passwords", "Passwords", "", {"passwords", "", ""}, 1},
    {AddressCommand::Kind::ToggleSidebar, "view.sidebar", "Toggle Sidebar", "Ctrl+Shift+S",
     {"toggle sidebar", "sidebar", ""}, 2},
}};

struct MenuCommandSpec {
    std::string_view id;
    std::string_view title;
    std::string_view shortcut;
    bool needsPage = false;
    std::string_view alsoCalled;
};

constexpr std::array<MenuCommandSpec, 37> kMenuCommands{{
    {"app.settings", "Settings…", "Ctrl+,", false, ""},
    {"app.passwords", "Passwords…", "", false, ""},
    {"file.newTab", "New Tab", "Ctrl+T", false, ""},
    {"file.newPrivateTab", "New Private Tab", "Ctrl+Shift+N", false, ""},
    {"file.newWindow", "New Window", "Ctrl+N", false, ""},
    {"file.closeTab", "Close Tab", "Ctrl+W", false, ""},
    {"file.closeWindow", "Close Window", "Ctrl+Shift+W", false, ""},
    {"file.reopen", "Reopen Closed Tab", "Ctrl+Shift+T", false, ""},
    {"edit.find", "Find in Page…", "Ctrl+F", true, ""},
    {"view.sidebar", "Toggle Sidebar", "Ctrl+Shift+S", false, ""},
    {"view.fold", "Fold Sidebar", "Ctrl+S", false, "hide sidebar"},
    {"view.foldGroups", "Fold All Tab Groups", "Ctrl+Alt+[", false, "collapse groups"},
    {"view.unfoldGroups", "Unfold All Tab Groups", "Ctrl+Alt+]", false, "expand groups"},
    {"view.bookmarksBar", "Show Bookmarks Bar", "", false, ""},
    {"view.addressBar", "Toggle Address Bar", "", false, "always show address bar"},
    {"view.reload", "Reload Page", "Ctrl+R", true, "refresh"},
    {"view.reloadOrigin", "Reload From Origin", "Ctrl+Shift+R", true, "hard reload"},
    {"view.reader", "Reader View", "", true, "reader view"},
    {"view.zoomIn", "Zoom In", "Ctrl++", true, ""},
    {"view.zoomOut", "Zoom Out", "Ctrl+-", true, ""},
    {"view.zoomReset", "Actual Size", "Ctrl+0", true, ""},
    {"view.hide", "Hide Element", "", true, "zapper"},
    {"view.style", "Customize Page", "", true, "boost css"},
    {"tabs.pin", "Pin Tab", "", true, ""},
    {"tabs.pinRow", "Pin Tab as Row", "", true, "pin to sidebar"},
    {"tabs.rename", "Rename Tab", "", false, ""},
    {"tabs.duplicate", "Duplicate Tab", "", false, ""},
    {"tabs.mute", "Mute Tab", "", true, "mute"},
    {"tabs.copyAddress", "Copy Page Address", "Ctrl+Shift+C", true, "copy url"},
    {"tabs.copyMarkdown", "Copy as Markdown Link", "", true, "markdown"},
    {"tabs.pasteAndGo", "Paste and Go", "Ctrl+Shift+V", false, ""},
    {"tabs.closeOthers", "Close Other Tabs", "", false, ""},
    {"tabs.next", "Next Tab", "Ctrl+Tab", false, ""},
    {"tabs.previous", "Previous Tab", "Ctrl+Shift+Tab", false, ""},
    {"bookmarks.add", "Add Bookmark…", "Ctrl+Shift+B", true, "bookmark"},
    {"history.archive", "Archive", "", false, "auto closed tabs"},
    {"history.clearData", "Clear Browsing Data…", "Ctrl+Shift+Del", false, "clear history"},
}};

bool isStaticAvailable(const StaticCommandSpec& spec, const AddressCommands::Availability& avail) {
    if (!avail.commandBarEnabled) return false;
    if (spec.kind == AddressCommand::Kind::NewSpace && !avail.usesSpaces) return false;
    if (spec.kind == AddressCommand::Kind::Archive && !avail.archiveEnabled) return false;
    return true;
}

AddressCommand toCommand(const StaticCommandSpec& spec) {
    return AddressCommand{
        spec.kind,
        std::string(spec.id),
        std::string(spec.title),
        std::string(spec.shortcut),
        std::nullopt,
    };
}

std::vector<std::string> alphaTokens(std::string_view textLower) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < textLower.size()) {
        while (i < textLower.size() && !std::isalnum(static_cast<unsigned char>(textLower[i]))) ++i;
        if (i >= textLower.size()) break;
        size_t j = i;
        while (j < textLower.size() && std::isalnum(static_cast<unsigned char>(textLower[j]))) ++j;
        out.emplace_back(textLower.substr(i, j - i));
        i = j;
    }
    return out;
}

constexpr std::array<settings::Page, 11> kSettingsPages{{
    settings::Page::General,
    settings::Page::Appearance,
    settings::Page::Themes,
    settings::Page::Tabs,
    settings::Page::Browsing,
    settings::Page::Spaces,
    settings::Page::Passwords,
    settings::Page::Privacy,
    settings::Page::Extensions,
    settings::Page::Keyboard,
    settings::Page::About,
}};

std::string_view settingsSlug(settings::Page page) noexcept {
    switch (page) {
    case settings::Page::General: return "general";
    case settings::Page::Appearance: return "appearance";
    case settings::Page::Themes: return "themes";
    case settings::Page::Tabs: return "tabs";
    case settings::Page::Browsing: return "browsing";
    case settings::Page::Spaces: return "spaces";
    case settings::Page::Passwords: return "passwords";
    case settings::Page::Privacy: return "privacy";
    case settings::Page::Extensions: return "extensions";
    case settings::Page::Keyboard: return "keyboard";
    case settings::Page::About: return "about";
    }
    return "general";
}

} // namespace

std::string AddressCommand::internalUrl() const {
    switch (kind) {
    case Kind::Settings: return "search://settings";
    case Kind::Bookmarks: return "search://bookmarks";
    case Kind::History: return "search://history";
    case Kind::Archive: return "search://archive";
    case Kind::Downloads: return "search://downloads";
    case Kind::Passwords: return "search://passwords";
    case Kind::SettingsPage:
        if (settingsPage) return std::string("search://settings/") + std::string(settingsSlug(*settingsPage));
        return "search://settings";
    default: return {};
    }
}

std::optional<AddressCommand> AddressCommands::matching(std::string_view typed, const Availability& avail) {
    if (!avail.commandBarEnabled) return std::nullopt;
    const std::string needle = Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(typed));
    if (needle.empty()) return std::nullopt;

    for (const auto& spec : kStaticCommands) {
        if (!isStaticAvailable(spec, avail)) continue;
        for (size_t i = 0; i < spec.aliasCount; ++i) {
            if (needle == spec.aliases[i]) return toCommand(spec);
        }
    }
    return std::nullopt;
}

std::optional<AddressCommand> AddressCommands::matchNear(std::string_view typed, const Availability& avail) {
    if (!avail.commandBarEnabled) return std::nullopt;
    const std::string needle = Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(typed));
    if (needle.size() < 3 || matching(needle, avail).has_value()) return std::nullopt;

    // Pass 1: alias prefix or alias word prefix.
    for (const auto& spec : kStaticCommands) {
        if (!isStaticAvailable(spec, avail)) continue;
        for (size_t i = 0; i < spec.aliasCount; ++i) {
            const std::string_view alias = spec.aliases[i];
            if (alias.starts_with(needle)) return toCommand(spec);
            for (const auto& tok : alphaTokens(alias)) {
                if (tok.starts_with(needle)) return toCommand(spec);
            }
        }
    }

    // Pass 2: abbreviation match on alias words.
    for (const auto& spec : kStaticCommands) {
        if (!isStaticAvailable(spec, avail)) continue;
        for (size_t i = 0; i < spec.aliasCount; ++i) {
            for (const auto& tok : alphaTokens(spec.aliases[i])) {
                if (Fuzzy::abbreviates(needle, tok)) return toCommand(spec);
            }
        }
    }

    // Pass 3: Damerau-Levenshtein fuzzy match.
    for (const auto& spec : kStaticCommands) {
        if (!isStaticAvailable(spec, avail)) continue;
        for (size_t i = 0; i < spec.aliasCount; ++i) {
            if (Fuzzy::nearly(needle, spec.aliases[i])) return toCommand(spec);
        }
    }
    return std::nullopt;
}

std::vector<AddressCommand> AddressCommands::listed(std::string_view typed,
                                                    const Availability& avail,
                                                    const std::unordered_set<std::string>& takenIds,
                                                    size_t limit) {
    std::vector<AddressCommand> out;
    if (!avail.commandBarEnabled || limit == 0) return out;
    const std::string needle = Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(typed));
    if (needle.size() < 3 || Address::url(needle).has_value()) return out;

    const auto typedWords = Fuzzy::splitWordsLower(needle);
    if (typedWords.empty()) return out;

    std::vector<AddressCommand> prefixHits;
    std::vector<AddressCommand> otherHits;

    auto consider = [&](AddressCommand cmd, std::string_view alsoCalled) {
        if (takenIds.contains(cmd.id)) return;
        std::string cleanTitle = Fuzzy::toLowerAscii(cmd.title);
        // Strip UTF-8 horizontal ellipsis "…" if present
        size_t e = 0;
        while ((e = cleanTitle.find("\xE2\x80\xA6", e)) != std::string::npos) {
            cleanTitle.erase(e, 3);
        }
        std::string combined = cleanTitle;
        if (!alsoCalled.empty()) {
            combined.push_back(' ');
            combined += Fuzzy::toLowerAscii(alsoCalled);
        }
        const auto words = alphaTokens(combined);
        for (const auto& w : typedWords) {
            bool found = false;
            for (const auto& cw : words) {
                if (cw.starts_with(w)) {
                    found = true;
                    break;
                }
            }
            if (!found) return;
        }
        if (cleanTitle.starts_with(needle)) prefixHits.push_back(std::move(cmd));
        else otherHits.push_back(std::move(cmd));
    };

    for (const auto& m : kMenuCommands) {
        if (m.needsPage && !avail.activeTabIsWeb) continue;
        if (m.id == "history.archive" && !avail.archiveEnabled) continue;
        if (m.id == "tabs.pinRow" && !avail.showsPinRows) continue;
        if (m.id == "view.foldGroups" && !avail.canFoldGroups) continue;
        if (m.id == "view.unfoldGroups" && !avail.canUnfoldGroups) continue;
        consider(AddressCommand{AddressCommand::Kind::Menu, std::string(m.id), std::string(m.title),
                                std::string(m.shortcut), std::nullopt},
                 m.alsoCalled);
    }

    for (const auto page : kSettingsPages) {
        const std::string pageTitle = std::string(settings::pageTitle(page)) + " Settings";
        const std::string id = std::string("settings.") + std::string(settingsSlug(page));
        consider(AddressCommand{AddressCommand::Kind::SettingsPage, id, pageTitle, "", page}, "");
    }

    for (auto& c : prefixHits) {
        out.push_back(std::move(c));
        if (out.size() >= limit) return out;
    }
    for (auto& c : otherHits) {
        out.push_back(std::move(c));
        if (out.size() >= limit) return out;
    }
    return out;
}

} // namespace search::core
