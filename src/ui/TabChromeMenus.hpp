#pragma once

#include "core/Models.hpp"
#include "core/PinTree.hpp"
#include "core/Preferences.hpp"
#include "engine/TabChromeController.hpp"
#include "engine/TabManager.hpp"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search::ui {

enum class ChromeMenuAction {
    None,
    Separator,
    NewTab,
    NewFolder,
    NewLiveFolder,
    PasteAndGo,
    ToggleFold,
    ToggleSidebarMode,
    ToggleAddressLine,
    ToggleBookmarksBar,
    ToggleShowPlayer,
    TogglePinPreviews,
    ToggleFolderPeek,
    OpenSidebarSettings,

    // Tab single & batch actions
    GroupNewWithTab,
    GroupAddTabToExisting,
    GroupRemoveTab,
    PinSquare,
    PinListed,
    Unpin,
    PinDelete,
    PinReturnHome,
    PinEditLetter,
    PinRehomeCurrentUrl,
    PinToggleEverywhere,
    PinToggleRowOrSquare,
    MovePinToFolder,
    RemovePinFromFolder,
    NewFolderWithPins,
    RenameTab,
    DuplicateTab,
    SiteInfo,
    CopyAddress,
    CopyMarkdownLink,
    CopyCleanLink,
    ToggleMute,
    PutToSleep,
    PutAway,
    CloseTab,
    CloseOtherTabs,
    CloseTabsBelow,
    ReopenClosed,

    // Folder actions
    RenameFolder,
    ToggleCollapseFolder,
    RefreshLiveFolder,
    NewFolderInside,
    NewLiveFolderInside,
    MoveFolderToTop,
    MoveFolderInto,
    DeleteFolder,

    // Group actions
    NewTabInGroup,
    RenameGroup,
    ToggleCollapseGroup,
    SetGroupColour,
    UngroupTabs,
    CloseGroup,

    // Helm & Recently Closed
    ReloadNormal,
    ReloadFromOrigin,
    NavigateHistoryIndex,
    ReopenGhostIndex,
    OpenHistoryPage,
    OpenDownloadsPage,
    OpenArchivePage,
    ClearHistory,
};

struct ChromeMenuEntry {
    ChromeMenuAction action = ChromeMenuAction::None;
    std::string label;
    std::string targetId;
    uint64_t tabId = 0;
    int intParam = 0;
    bool enabled = true;
    bool checked = false;
    std::vector<ChromeMenuEntry> children;

    static ChromeMenuEntry sep() { return ChromeMenuEntry{ChromeMenuAction::Separator}; }
};

/// Pure menu builders + Win32 HMENU runner matching Mac `ColumnMenu`, `TabMenu`, `PinFolderHeading.menu`, `GroupHeading`, `Helm`, and `RecentlyClosed`.
class TabChromeMenus {
public:
    static std::string foldTitle(const core::Preferences& prefs, bool folded);
    static std::string reopenTitle(const std::vector<engine::TabManager::ClosedTabGhost>& ghosts);
    static bool isPasteableAddress(std::string_view clipboardText);
    static std::string readClipboardTextUtf8(HWND hwnd);

    static std::vector<ChromeMenuEntry> buildColumnMenu(const core::Preferences& prefs,
                                                        bool folded,
                                                        bool isPopup,
                                                        std::string_view clipboardText = {});

    static std::vector<ChromeMenuEntry> buildTabMenu(const engine::TabManager& tabManager,
                                                     const engine::TabChromeController& chrome,
                                                     const core::Preferences& prefs,
                                                     const std::vector<models::PinFolder>& spaceFolders,
                                                     uint64_t clickedTabId,
                                                     bool horizontalStrip = false);

    static std::vector<ChromeMenuEntry> buildFolderMenu(const models::PinFolder& folder,
                                                        const std::vector<models::PinFolder>& spaceFolders);

    static std::vector<ChromeMenuEntry> buildGroupMenu(const models::TabGroup& group);

    static std::vector<ChromeMenuEntry> buildReloadMenu();

    static std::vector<ChromeMenuEntry> buildRewindMenu(const std::vector<std::pair<std::string, std::string>>& items);

    static std::vector<ChromeMenuEntry> buildRecentlyClosedMenu(
        const std::vector<engine::TabManager::ClosedTabGhost>& ghosts,
        const core::Preferences& prefs);

    using ExecuteCallback = std::function<void(const ChromeMenuEntry& chosen)>;

    /// Builds cascading Win32 `HMENU`, shows via `TrackPopupMenuEx`, invokes `onExecute`, and destroys menu cleanly.
    static bool showMenu(HWND hwnd,
                         float xDip,
                         float yDip,
                         float dpiScale,
                         const std::vector<ChromeMenuEntry>& entries,
                         const ExecuteCallback& onExecute);

    /// Lightweight native Win32 modal single-line prompt (used for Live Folder URL entry).
    static std::optional<std::string> promptForText(HWND owner,
                                                    std::wstring_view title,
                                                    std::wstring_view promptLabel,
                                                    std::string_view initialText = {});
};

} // namespace search::ui
