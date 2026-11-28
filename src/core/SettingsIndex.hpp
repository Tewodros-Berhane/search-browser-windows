#pragma once

#include "core/DesignTokens.hpp"
#include "core/Preferences.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search::settings {

enum class Page {
    General,
    Appearance,
    Themes,
    Tabs,
    Browsing,
    Spaces,
    Passwords,
    Privacy,
    Extensions,
    Keyboard,
    About,
};

std::string_view pageTitle(Page page) noexcept;

struct SettingsGroup {
    std::string_view id;
    Page page;
    std::string_view title;
};

struct SettingsItem {
    enum class Kind { Control, Wide, Note };

    std::string_view id;
    std::string_view group;
    std::string_view title;
    std::string_view detail;
    std::string_view more;
    std::vector<std::string_view> keys;
    std::vector<std::string_view> words;
    Kind kind = Kind::Control;
    std::string_view parent;
    bool findOnly = false;
    bool advanced = false;
    std::string_view within;

    Page page() const noexcept;
};

enum class TabsLayout { Top, Left, Right, Icons };
enum class SleepChoice { Never, Later, Normal, Sooner };
enum class FloatOwn { Never, Tabs, TabsOrApps };
enum class PeekChoice { Off, Shift, OptionShift, OptionCommand };

/// Single source of truth for Settings UI and Ctrl+F settings search (SettingsIndex.swift parity).
class SettingsIndex {
public:
    static const std::vector<SettingsGroup>& groups();
    static const std::vector<SettingsItem>& items();

    static const SettingsGroup* group(std::string_view id) noexcept;
    static const SettingsItem* item(std::string_view id) noexcept;

    static std::vector<const SettingsGroup*> groupsOf(Page page);
    static std::vector<const SettingsItem*> itemsIn(std::string_view groupId);
    static std::vector<const SettingsItem*> advancedOf(Page page);
    static std::vector<const SettingsItem*> linesOf(std::string_view rowId);

    /// Search matching `SettingsIndex.find` (single-letter words match word starts; multi-letter words match substring).
    static std::vector<const SettingsItem*> find(std::string_view typed);

    /// Whether a dependent row is active given current Preferences.
    static bool applies(const SettingsItem& item, const core::Preferences& prefs, bool severalProfiles = false);

    /// Explanatory note shown when `applies` returns false.
    static std::string_view needs(const SettingsItem& item) noexcept;

    // --- Merged controls over Preferences ---
    static TabsLayout tabsLayout(const core::Preferences& prefs) noexcept;
    static void setTabsLayout(core::Preferences& prefs, TabsLayout layout);

    static SleepChoice sleepChoice(const core::Preferences& prefs) noexcept;
    static void setSleepChoice(core::Preferences& prefs, SleepChoice choice);

    static FloatOwn floatOwn(const core::Preferences& prefs) noexcept;
    static void setFloatOwn(core::Preferences& prefs, FloatOwn own);

    static PeekChoice peekChoice(const core::Preferences& prefs) noexcept;
    static void setPeekChoice(core::Preferences& prefs, PeekChoice choice);

    static bool pinsKeepSite(const core::Preferences& prefs) noexcept;
    static void setPinsKeepSite(core::Preferences& prefs, bool keep);

    struct DescribedItem {
        std::string id;
        std::string page;
        std::string group;
        std::string groupTitle;
        std::string title;
        std::string detail;
        std::vector<std::string> keys;
        bool findOnly = false;
        bool isNote = false;
        std::string parent;
        bool advanced = false;
        std::string within;
    };

    /// Automation / settings-test helpers (`SettingsIndex.swift`: values / apply / describe).
    static std::unordered_map<std::string, std::string> values(const core::Preferences& prefs);
    static bool apply(std::string_view id, std::string_view value, core::Preferences& prefs);
    static DescribedItem describe(const SettingsItem& item);
};

/// One-click "Set Up Like Arc" preset and Undo state (SettingsIndex.swift: LikeArc parity).
struct ArcSnapshot {
    bool sidebar = true;
    bool sideIcons = false;
    design::SidebarPosition sidePosition = design::SidebarPosition::Left;
    bool spaces = false;
    bool listsPins = false;
    bool pinsGoHome = true;
    bool pinsPeek = true;
    bool floatingNewTab = false;
    design::TabLife tabLife = design::TabLife::Never;
    bool floatsOnLeave = true;
    bool floatsAway = false;
    bool swipeBackCloses = true;
    bool peeksLinks = true;
    design::PeekClick peekClick = design::PeekClick::Shift;
};

class LikeArc {
public:
    static bool looksLikeArc(const core::Preferences& prefs) noexcept;

    /// Applies Arc-like defaults to settings currently off/default, returning labels of what changed.
    std::vector<std::string> setUp(core::Preferences& prefs);
    void undo(core::Preferences& prefs);
    bool undoable(const core::Preferences& prefs) const noexcept;

private:
    std::optional<ArcSnapshot> before_;
};

} // namespace search::settings
