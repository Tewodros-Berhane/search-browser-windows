#pragma once

#include "core/Models.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace search::core {

/// Leading `(<digits>[+])` unread count badge extractor (`UnreadBadge.swift` parity).
class UnreadBadge {
public:
    static std::optional<std::string> count(std::string_view pageTitle);
};

/// Lightweight pure metadata snapshot of a tab for core projection, grouping, selection & move math.
struct ChromeTabRef {
    std::string id;
    std::optional<std::string> pin;
    std::optional<std::string> pinFolder;
    std::optional<std::string> groupID;
    bool listed = false;
    std::string title;
    bool asleep = false;
    bool privateTab = false;
    bool bench = false;
    double touchedApple = 0.0;
    std::optional<std::string> pairId;
    bool pairedOff = false; // Secondary partner excluded from collapsed/grouped shortcut slot
};

struct ShortcutTarget {
    std::string targetId; // Tab UUID or Group UUID when group collapsed
    std::string tabId;    // Resolved tab UUID to activate
};

struct ChromeRect {
    double minX = 0.0;
    double minY = 0.0;
    double maxX = 0.0;
    double maxY = 0.0;
    bool empty = true;

    bool contains(double x, double y) const noexcept {
        return !empty && x >= minX && x <= maxX && y >= minY && y <= maxY;
    }
    double midX() const noexcept { return (minX + maxX) * 0.5; }
    double midY() const noexcept { return (minY + maxY) * 0.5; }
};

struct GroupMemberFrame {
    std::string tabId;
    ChromeRect rect;
};

struct GroupFrame {
    std::string groupId;
    ChromeRect headingRect;
    std::vector<GroupMemberFrame> members;
};

struct GroupDropTarget {
    std::string groupId;
    std::optional<std::string> memberId;
    bool after = false;
};

struct LooseDropTarget {
    std::optional<std::string> beforeTabId;
};

struct MoveUndoSnapshot {
    std::string ownerToken;
    std::string spaceId;
    std::vector<std::string> rowIds;
    std::unordered_map<std::string, std::optional<std::string>> groupOf;
    std::unordered_map<std::string, std::optional<std::string>> folderOf;
    std::vector<models::TabGroup> groups;
    std::vector<models::PinFolder> folders;
    std::string resultScene;
};

/// Pure state projections for Ctrl+1..9 shortcut targets, TabGroup geometry/membership,
/// Cmd/Shift tab selection, and MovePicked undo snapshots (`TabShortcutHint.swift`, `TabGroups.swift`, `MovePicked.swift`).
class TabChromeState {
public:
    static constexpr double kGroupBandSpace = 8.0;

    static bool canJoinGroup(const ChromeTabRef& tab) noexcept {
        return !tab.pin.has_value() && !tab.privateTab && !tab.bench;
    }

    static std::optional<std::string> groupOf(const ChromeTabRef& tab,
                                              const std::vector<models::TabGroup>& groups);

    static std::vector<ShortcutTarget> shortcutTargets(
        const std::vector<ChromeTabRef>& displayedTabs,
        const std::vector<models::TabGroup>& groups,
        std::optional<std::string_view> activeId,
        bool usesTabGroups);

    static std::unordered_map<std::string, int> shortcutNumbers(
        const std::vector<ShortcutTarget>& targets,
        bool showsTabShortcuts,
        bool modifierHeld);

    /// Group IDs after which open spacing (`8pt`) applies (`GroupBand.spaced` parity).
    static std::unordered_set<std::string> spacedGroupIds(
        const std::vector<models::TabGroup>& groups,
        bool looseAfter);

    static std::optional<GroupDropTarget> resolveGroupDrop(
        double x,
        double y,
        const std::vector<GroupFrame>& frames,
        const std::vector<models::TabGroup>& groups,
        std::string_view excludingTabId,
        bool vertical);

    static std::optional<LooseDropTarget> resolveGroupLeavingDrop(
        double x,
        double y,
        const std::vector<GroupMemberFrame>& looseFrames,
        const std::vector<GroupFrame>& groupFrames,
        const std::vector<models::TabGroup>& groups,
        std::string_view excludingTabId,
        bool vertical);

    /// Projects non-paired displayed row IDs for `TabSwitcher::lastLeft` (`Browser.tabBefore(_:awake:)` parity).
    static std::vector<std::string> tabBeforeCandidates(const std::vector<ChromeTabRef>& tabs,
                                                        bool awakeOnly);

    // --- Selection (`Browser.extendTabSelection` / `MovePicked.swift`) ---
    static void extendSelection(const std::vector<std::string>& selectableOrder,
                                std::optional<std::string_view> activeId,
                                std::string_view clickedId,
                                bool shiftHeld,
                                bool ctrlHeld,
                                std::unordered_set<std::string>& selectedIds,
                                std::optional<std::string>& anchorId);

    static std::vector<std::string> pickedIds(const std::vector<std::string>& selectableOrder,
                                              const std::unordered_set<std::string>& selectedIds);

    static std::vector<std::string> carriedIds(const std::vector<ChromeTabRef>& allTabs,
                                               const std::vector<std::string>& pickedInOrder,
                                               std::string_view clickedId);

    // --- MoveScene & MoveUndo (`MovePicked.swift`) ---
    static std::string computeMoveScene(std::string_view spaceId,
                                        const std::vector<ChromeTabRef>& tabs,
                                        const std::vector<models::TabGroup>& groups,
                                        const std::vector<models::PinFolder>& folders);

    static MoveUndoSnapshot captureMoveUndo(std::string_view ownerToken,
                                            std::string_view spaceId,
                                            const std::vector<ChromeTabRef>& tabs,
                                            const std::vector<models::TabGroup>& groups,
                                            const std::vector<models::PinFolder>& folders);

    static bool canUndoMove(const std::optional<MoveUndoSnapshot>& lastMove,
                            std::string_view ownerToken,
                            std::string_view spaceId,
                            std::string_view currentScene) noexcept;
};

} // namespace search::core
