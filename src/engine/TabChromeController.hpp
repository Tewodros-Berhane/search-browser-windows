#pragma once

#include "core/Archive.hpp"
#include "core/PinFolders.hpp"
#include "core/Pins.hpp"
#include "core/PinTree.hpp"
#include "core/Preferences.hpp"
#include "core/TabChromeState.hpp"
#include "core/TabSwitcher.hpp"
#include "engine/TabManager.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace search::engine {

/// Coordinates G5 tab chrome engine state (`Browser+Tabs`, `BrowserPinFolders`, `TabGroups`,
/// `MovePicked`, `Closing`) on top of the single `TabManager` tab/WebView owner.
class TabChromeController {
public:
    struct ParkedSpaceHooks {
        std::function<bool(const Tab&)> isTwinOnScreen;
        std::function<std::vector<Tab*>(std::string_view spaceId)> parkedTabsForSpace;
        std::function<void(std::string_view spaceId, const std::vector<Tab*>&)> afterParkedReconcile;
        std::function<void(uint64_t tabId)> closeParkedTab;
        std::function<std::optional<double>()> externalLastClosedUnix;
        std::function<void(uint64_t tabId)> onRequestEditPinLetter;
        std::function<void(std::string_view folderId)> onForgetLiveFolder;
    };

    TabChromeController(TabManager& tabManager,
                        core::Preferences& prefs,
                        core::Pins* pins = nullptr,
                        core::PinFolders* pinFolders = nullptr,
                        core::Archive* archive = nullptr);
    ~TabChromeController();

    TabChromeController(const TabChromeController&) = delete;
    TabChromeController& operator=(const TabChromeController&) = delete;

    void setSpace(std::string_view spaceId, std::string_view profileId = models::Profile::personalID);
    const std::string& spaceId() const noexcept { return spaceId_; }
    const std::string& profileId() const noexcept { return profileId_; }
    void setPopup(bool isPopup) noexcept { isPopup_ = isPopup; }
    void setHooks(ParkedSpaceHooks hooks) { hooks_ = std::move(hooks); }
    void setNowUnixProvider(std::function<double()> fn) { nowUnixFn_ = std::move(fn); }

    // --- TabGroups State ---
    const std::vector<models::TabGroup>& tabGroups() const noexcept { return tabGroups_; }
    void setTabGroups(std::vector<models::TabGroup> groups);
    models::TabGroup* findTabGroup(std::string_view groupId) noexcept;
    const models::TabGroup* findTabGroup(std::string_view groupId) const noexcept;

    // --- Pure Snapshot Projections ---
    std::vector<core::ChromeTabRef> chromeRefs() const;
    std::vector<core::ShortcutTarget> shortcutTargets() const;
    std::unordered_map<std::string, int> shortcutNumbers(bool modifierHeld) const;
    bool selectShortcutIndex(size_t zeroBasedIndex);

    // --- Selection & Move Undo ---
    const std::unordered_set<std::string>& selectedChromeIds() const noexcept { return selectedChromeIds_; }
    void clearSelection() noexcept;
    void extendSelection(std::string_view clickedChromeId, bool shiftHeld, bool ctrlHeld);
    std::vector<std::string> pickedChromeIds() const;
    std::vector<std::string> carriedChromeIds(std::string_view anchorChromeId) const;
    bool canUndoMove() const noexcept;
    bool undoMove();
    bool canUndo() const noexcept;
    bool undo();

    // --- G5.2a: Pins & Reconcile ---
    bool pin(uint64_t tabId, bool listed);
    bool unpin(uint64_t tabId);
    bool setListed(uint64_t tabId, bool listed);
    bool goHome(uint64_t tabId);
    bool commandClickPin(uint64_t tabId);
    bool rehome(uint64_t tabId);
    bool setPinLetter(uint64_t tabId, std::string_view typed);
    bool settlePinTitle(uint64_t tabId);
    bool pinsByDrag(uint64_t tabId) const noexcept;
    size_t clampPinDropSlot(bool listed,
                            bool everywhere,
                            size_t proposedIndex,
                            std::optional<uint64_t> excludingTabId = std::nullopt) const;
    bool pinDropped(uint64_t tabId, bool listed, size_t proposedSlot, std::optional<std::string_view> folderId = std::nullopt);
    bool unpinDropped(uint64_t tabId, size_t proposedSlot, std::optional<std::string_view> groupId = std::nullopt);
    bool shareEverywhere(uint64_t tabId);
    bool keepHere(uint64_t tabId);
    void saveSpacePins(bool now = false);
    void reconcilePins();
    void pinsChanged(std::string_view spaceId);

    // --- G5.2a: PinFolders ---
    static bool takesFolder(const Tab& tab) noexcept;
    std::optional<std::string> newPinFolder(std::string_view name = "New Folder",
                                            std::optional<std::string_view> parentId = std::nullopt,
                                            std::optional<uint64_t> holdingTabId = std::nullopt);
    bool renamePinFolder(std::string_view folderId, std::string_view newName);
    bool deletePinFolder(std::string_view folderId);
    bool setPinFolderFolded(std::string_view folderId, bool collapsed);
    bool movePinFolder(std::string_view folderId, const core::PinTree::FolderPlace& place);
    std::vector<uint64_t> folderPeek(std::string_view folderId) const;
    bool movePins(const std::vector<std::string>& carriedIds,
                  std::optional<std::string_view> intoFolderId,
                  std::optional<std::string_view> anchorPinChromeId,
                  bool after);

    // --- G5.2a: TabGroups & Ordering ---
    std::optional<std::string> addTabGroup(std::string_view name, const std::vector<uint64_t>& tabIds);
    bool renameTabGroup(std::string_view groupId, std::string_view newName);
    bool setTabGroupColour(std::string_view groupId, std::optional<int> colour);
    bool setTabGroupCollapsed(std::string_view groupId, bool collapsed);
    bool canFoldAllGroups() const noexcept;
    bool canUnfoldAllGroups() const noexcept;
    bool foldAllGroups(bool collapsed);
    bool removeTabGroup(std::string_view groupId);
    bool moveTabGroup(std::string_view groupId, size_t toIndex);
    bool moveWithinGroup(const std::vector<std::string>& carriedIds,
                         std::string_view groupId,
                         std::optional<std::string_view> anchorMemberChromeId,
                         bool after);
    uint64_t newTabInGroup(std::string_view groupId, std::string_view url = {}, bool select = true);
    bool moveToGroup(const std::vector<std::string>& carriedIds,
                     std::string_view groupId,
                     std::optional<std::string_view> anchorMemberChromeId = std::nullopt,
                     bool after = false,
                     bool detaching = false);
    bool moveOutOfGroup(const std::vector<std::string>& carriedIds,
                        std::optional<std::string_view> beforeLooseChromeId = std::nullopt);
    bool moveLooseTabs(const std::vector<std::string>& carriedIds,
                       std::optional<std::string_view> anchorChromeId,
                       bool after);
    bool arrangeGroupedTabs();
    std::vector<uint64_t> visibleTabIdsInGroup(std::string_view groupId) const;
    bool removeEmptyGroup(std::optional<std::string_view> groupId);

    // --- G5.2b / G5.4b: Tab Rename, Duplicate, Close Intent, Ghosts & Auto-Close ---
    bool renameTab(uint64_t tabId, std::string_view newTitle);
    uint64_t duplicateTab(uint64_t tabId);
    bool putsAway(const Tab& tab) const noexcept;
    bool closeTab(uint64_t tabId);
    bool closeRaw(uint64_t tabId);
    bool closeTabGroup(std::string_view groupId);
    bool clearTabs();
    bool closeTabsBelow(uint64_t tabId);
    bool closeOtherTabs(uint64_t anchorTabId);
    bool closePickedTabs();
    bool reopen();
    bool reopenGhostAt(size_t displayIndexFromNewest);

    std::optional<double> closeAfterSeconds() const;
    std::optional<std::string> staysReason(const Tab& tab) const;
    void sweepAutoClose(std::function<void()> onDone = nullptr);
    void tick(double nowSeconds);

    core::TabSwitcher& switcher() noexcept { return switcher_; }
    const core::TabSwitcher& switcher() const noexcept { return switcher_; }

private:
    enum class UndoKind { None, Close, Move };

    struct ClosedGroupRecord {
        models::TabGroup group;
        size_t index = 0;
    };

    struct BatchClearInfo {
        std::string batchId;
        uint64_t blankTabId = 0;
    };

    double currentUnix() const noexcept;
    void notifyAfterChange();
    void recordMoveUndoIfChanged(const core::MoveUndoSnapshot& before);
    std::string currentMoveScene() const;
    void undoableMove(const std::function<bool()>& body);

    size_t pinnedCount() const noexcept;
    size_t sharedPinnedCount() const noexcept;
    void settlePinOrder(uint64_t tabId, bool firstListed);
    void reorderAllTabsStable();
    void keepEmpty(uint64_t tabId, const std::optional<std::string>& prevGroup);

    void leave(uint64_t tabId);
    std::optional<uint64_t> pickBeforeTab(uint64_t closingId, bool awakeOnly) const;
    void rememberGhost(const Tab& tab, size_t index, std::string_view batchId, std::string_view kind);
    bool reopenBatch(std::string_view batchId);
    bool closeTabsBatch(const std::vector<uint64_t>& ids, std::string_view kind, bool createBlankIfClearing = false);
    void archiveAndCloseTab(uint64_t tabId, bool isParked);

    bool restoreSingleGhost(TabManager::ClosedTabGhost g);

    TabManager& tabManager_;
    core::Preferences& prefs_;
    core::Pins* pins_ = nullptr;
    core::PinFolders* pinFolders_ = nullptr;
    core::Archive* archive_ = nullptr;

    std::string ownerToken_;
    std::string spaceId_ = models::Profile::personalID;
    std::string profileId_ = models::Profile::personalID;
    bool isPopup_ = false;
    bool retired_ = false;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);

    ParkedSpaceHooks hooks_;
    std::function<double()> nowUnixFn_;
    std::vector<models::TabGroup> tabGroups_;
    std::unordered_set<std::string> selectedChromeIds_;
    std::optional<std::string> selectionAnchorChromeId_;

    std::optional<core::MoveUndoSnapshot> lastMove_;
    bool insideMoveTransaction_ = false;
    UndoKind lastUndoKind_ = UndoKind::None;

    std::unordered_map<std::string, ClosedGroupRecord> closedGroups_;
    std::optional<BatchClearInfo> lastClear_;
    std::optional<std::string> activeBatchId_;
    std::optional<std::string> activeBatchKind_;
    std::optional<std::string> activeBatchWasChromeId_;
    core::TabSwitcher switcher_;
    double lastAutoCloseCheck_ = 0.0;
    double lastTickNow_ = 0.0;
};

} // namespace search::engine
