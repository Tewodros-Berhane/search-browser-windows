#include "ui/TabChromeMenus.hpp"

#include "core/Address.hpp"
#include "ui/TextFieldKit.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace search::ui {

namespace {

HMENU buildWin32Submenu(const std::vector<ChromeMenuEntry>& entries,
                        std::vector<ChromeMenuEntry>& outActions) {
    HMENU h = CreatePopupMenu();
    if (!h) {
        return nullptr;
    }
    if (entries.empty()) {
        AppendMenuW(h, MF_STRING | MF_GRAYED, 0, L"Empty");
        return h;
    }
    for (const auto& entry : entries) {
        if (entry.action == ChromeMenuAction::Separator) {
            AppendMenuW(h, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        const std::wstring wLabel = textkit::utf8ToWide(entry.label);
        if (!entry.children.empty()) {
            HMENU sub = buildWin32Submenu(entry.children, outActions);
            UINT flags = MF_POPUP | (entry.enabled ? 0 : MF_GRAYED);
            AppendMenuW(h, flags, reinterpret_cast<UINT_PTR>(sub), wLabel.c_str());
            continue;
        }
        const UINT cmdId = static_cast<UINT>(outActions.size());
        outActions.push_back(entry);
        UINT flags = MF_STRING;
        if (!entry.enabled) flags |= MF_GRAYED;
        if (entry.checked) flags |= MF_CHECKED;
        AppendMenuW(h, flags, cmdId, wLabel.c_str());
    }
    return h;
}

} // namespace

std::string TabChromeMenus::foldTitle(const core::Preferences& prefs, bool folded) {
    if (prefs.shrinks() && !folded) {
        return prefs.iconColumn() ? "Show Sidebar Titles" : "Show Sidebar as Icons Only";
    }
    if (prefs.sidebar()) {
        return folded ? "Show Sidebar" : "Hide Sidebar";
    }
    return folded ? "Show Tab Bar" : "Hide Tab Bar";
}

std::string TabChromeMenus::reopenTitle(const std::vector<engine::TabManager::ClosedTabGhost>& ghosts) {
    if (ghosts.empty()) {
        return "Reopen Closed Tab";
    }
    const std::string& latestBatch = ghosts.back().batchId;
    size_t count = 0;
    bool hadGroup = false;
    bool hadClear = false;
    for (auto it = ghosts.rbegin(); it != ghosts.rend(); ++it) {
        if (it->batchId != latestBatch) {
            break;
        }
        ++count;
        if (it->groupId.has_value()) {
            hadGroup = true;
        }
        if (it->kind == "clear" || it->kind == "putAway") {
            hadClear = true;
        }
    }
    if (hadGroup && count > 1) {
        return "Reopen Closed Group";
    }
    if (count > 1) {
        return hadClear ? ("Reopen " + std::to_string(count) + " Cleared Tabs")
                        : ("Reopen " + std::to_string(count) + " Closed Tabs");
    }
    return "Reopen Closed Tab";
}

bool TabChromeMenus::isPasteableAddress(std::string_view clipboardText) {
    if (clipboardText.empty()) {
        return false;
    }
    // Trim ASCII whitespace
    while (!clipboardText.empty() && static_cast<unsigned char>(clipboardText.front()) <= ' ') {
        clipboardText.remove_prefix(1);
    }
    while (!clipboardText.empty() && static_cast<unsigned char>(clipboardText.back()) <= ' ') {
        clipboardText.remove_suffix(1);
    }
    if (clipboardText.empty() || clipboardText.find('\n') != std::string_view::npos) {
        return false;
    }
    if (core::Address::parseUrl(clipboardText).has_value()) {
        return true;
    }
    return clipboardText.find('.') != std::string_view::npos && clipboardText.find(' ') == std::string_view::npos;
}

std::string TabChromeMenus::readClipboardTextUtf8(HWND hwnd) {
    const std::wstring w = textkit::readClipboardWide(hwnd);
    return textkit::wideToUtf8(w);
}

std::vector<ChromeMenuEntry> TabChromeMenus::buildColumnMenu(const core::Preferences& prefs,
                                                             bool folded,
                                                             bool isPopup,
                                                             std::string_view clipboardText) {
    std::vector<ChromeMenuEntry> items;
    items.push_back(ChromeMenuEntry{ChromeMenuAction::NewTab, "New Tab"});

    if (prefs.showsPinFolders() && !isPopup) {
        items.push_back(ChromeMenuEntry{ChromeMenuAction::NewFolder, "New Folder"});
        items.push_back(ChromeMenuEntry{ChromeMenuAction::NewLiveFolder, "New Live Folder\xE2\x80\xA6"});
    }
    if (isPasteableAddress(clipboardText)) {
        items.push_back(ChromeMenuEntry::sep());
        items.push_back(
            ChromeMenuEntry{ChromeMenuAction::PasteAndGo, "Paste and Go", std::string(clipboardText)});
    }

    items.push_back(ChromeMenuEntry::sep());
    items.push_back(ChromeMenuEntry{ChromeMenuAction::ToggleFold, foldTitle(prefs, folded)});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::ToggleSidebarMode, "Show Tabs in Sidebar", {}, 0, 0, true,
                                    prefs.sidebar()});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::ToggleAddressLine, "Always Show Address Bar", {}, 0, 0, true,
                                    prefs.addressLine()});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::ToggleBookmarksBar, "Show Bookmarks Bar", {}, 0, 0, true,
                                    prefs.bookmarksBar()});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::ToggleShowPlayer, "Show Sidebar Player", {}, 0, 0, true,
                                    prefs.showsPlayer()});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::TogglePinPreviews, "Tab Preview on Hover", {}, 0, 0, true,
                                    prefs.pinPreviews()});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::ToggleFolderPeek, "Folded Folder Peek", {}, 0, 0, true,
                                    prefs.pinFolderPeek()});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::OpenSidebarSettings, "Sidebar Settings\xE2\x80\xA6"});
    return items;
}

std::vector<ChromeMenuEntry> TabChromeMenus::buildTabMenu(const engine::TabManager& tabManager,
                                                          const engine::TabChromeController& chrome,
                                                          const core::Preferences& prefs,
                                                          const std::vector<models::PinFolder>& spaceFolders,
                                                          uint64_t clickedTabId,
                                                          bool horizontalStrip) {
    std::vector<ChromeMenuEntry> items;
    const engine::Tab* clicked = tabManager.findTab(clickedTabId);
    if (!clicked) {
        return items;
    }
    const auto carried = chrome.carriedChromeIds(clicked->chromeId());
    const bool many = carried.size() > 1;
    const size_t count = carried.size();
    const auto folderChoices = core::PinTree::folderMenuEntries(spaceFolders);

    auto makeMoveToGroupSubmenu = [&]() {
        std::vector<ChromeMenuEntry> sub;
        sub.push_back(ChromeMenuEntry{ChromeMenuAction::GroupNewWithTab, "New Group", clicked->chromeId(), clickedTabId});
        if (!chrome.tabGroups().empty()) {
            sub.push_back(ChromeMenuEntry::sep());
            for (const auto& g : chrome.tabGroups()) {
                sub.push_back(ChromeMenuEntry{ChromeMenuAction::GroupAddTabToExisting,
                                              g.name.empty() ? "Group" : g.name, g.id, clickedTabId, 0, true,
                                              clicked->groupId().has_value() && *clicked->groupId() == g.id});
            }
        }
        if (clicked->groupId().has_value() || many) {
            sub.push_back(ChromeMenuEntry::sep());
            sub.push_back(
                ChromeMenuEntry{ChromeMenuAction::GroupRemoveTab, "Remove from Group", clicked->chromeId(), clickedTabId});
        }
        return ChromeMenuEntry{ChromeMenuAction::None, "Move to Group", {}, 0, 0, true, false, std::move(sub)};
    };

    if (many) {
        if (prefs.usesTabGroups()) {
            items.push_back(makeMoveToGroupSubmenu());
        }
        items.push_back(ChromeMenuEntry{ChromeMenuAction::PinSquare, "Pin " + std::to_string(count) + " Tabs",
                                        clicked->chromeId(), clickedTabId});
        if (prefs.listsPins()) {
            items.push_back(ChromeMenuEntry{ChromeMenuAction::PinListed,
                                            "Pin " + std::to_string(count) + " Tabs as Rows", clicked->chromeId(),
                                            clickedTabId});
        }
        if (prefs.showsPinFolders()) {
            std::vector<ChromeMenuEntry> folderSub;
            folderSub.push_back(ChromeMenuEntry{ChromeMenuAction::NewFolderWithPins,
                                                "New Folder with " + std::to_string(count) + " Pins",
                                                clicked->chromeId(), clickedTabId});
            if (!folderChoices.empty()) {
                folderSub.push_back(ChromeMenuEntry::sep());
                for (const auto& fc : folderChoices) {
                    folderSub.push_back(ChromeMenuEntry{ChromeMenuAction::MovePinToFolder, fc.indentedTitle, fc.id,
                                                        clickedTabId});
                }
            }
            items.push_back(ChromeMenuEntry{ChromeMenuAction::None, "Move to Folder", {}, 0, 0, true, false,
                                            std::move(folderSub)});
        }
        items.push_back(ChromeMenuEntry::sep());
        items.push_back(ChromeMenuEntry{ChromeMenuAction::CopyAddress, "Copy Addresses", clicked->chromeId(), clickedTabId});
        items.push_back(ChromeMenuEntry{ChromeMenuAction::ToggleMute,
                                        clicked->isMuted() ? ("Unmute " + std::to_string(count) + " Tabs")
                                                           : ("Mute " + std::to_string(count) + " Tabs"),
                                        clicked->chromeId(), clickedTabId});
        items.push_back(ChromeMenuEntry{ChromeMenuAction::PutToSleep, "Put " + std::to_string(count) + " Tabs to Sleep",
                                        clicked->chromeId(), clickedTabId});
        items.push_back(ChromeMenuEntry::sep());
        items.push_back(ChromeMenuEntry{ChromeMenuAction::CloseTab, "Close " + std::to_string(count) + " Tabs",
                                        clicked->chromeId(), clickedTabId});
        items.push_back(ChromeMenuEntry{ChromeMenuAction::CloseOtherTabs, "Close Other Tabs", clicked->chromeId(),
                                        clickedTabId});
        return items;
    }

    // Single tab menu
    if (prefs.usesTabGroups() && !clicked->isPinned() && !clicked->isPrivate()) {
        items.push_back(makeMoveToGroupSubmenu());
    }
    if (!clicked->isPinned()) {
        if (!clicked->isPrivate()) {
            items.push_back(ChromeMenuEntry{ChromeMenuAction::PinSquare, "Pin", clicked->chromeId(), clickedTabId});
            if (prefs.listsPins()) {
                items.push_back(
                    ChromeMenuEntry{ChromeMenuAction::PinListed, "Pin as Row", clicked->chromeId(), clickedTabId});
            }
        }
    } else {
        if (prefs.listsPins()) {
            items.push_back(ChromeMenuEntry{ChromeMenuAction::PinToggleRowOrSquare,
                                            clicked->pinListed() ? "Show as Square" : "Show as Row",
                                            clicked->chromeId(), clickedTabId});
        }
        if (prefs.showsPinFolders()) {
            std::vector<ChromeMenuEntry> folderSub;
            if (clicked->pinFolder().has_value()) {
                folderSub.push_back(ChromeMenuEntry{ChromeMenuAction::RemovePinFromFolder, "Remove from Folder",
                                                    clicked->chromeId(), clickedTabId});
                folderSub.push_back(ChromeMenuEntry::sep());
            }
            for (const auto& fc : folderChoices) {
                folderSub.push_back(ChromeMenuEntry{ChromeMenuAction::MovePinToFolder, fc.indentedTitle, fc.id,
                                                    clickedTabId, 0, true,
                                                    clicked->pinFolder() && *clicked->pinFolder() == fc.id});
            }
            items.push_back(ChromeMenuEntry{ChromeMenuAction::NewFolder, "New Folder", clicked->chromeId(), clickedTabId});
            items.push_back(ChromeMenuEntry{ChromeMenuAction::None, "Move to Folder", {}, 0, 0, true, false,
                                            std::move(folderSub)});
        }
        if (clicked->pinListed()) {
            items.push_back(
                ChromeMenuEntry{ChromeMenuAction::PinReturnHome, "Back to Pinned Page", clicked->chromeId(), clickedTabId});
        } else {
            items.push_back(
                ChromeMenuEntry{ChromeMenuAction::PinEditLetter, "Change Letter", clicked->chromeId(), clickedTabId});
        }
        items.push_back(ChromeMenuEntry{ChromeMenuAction::PinRehomeCurrentUrl,
                                        "Replace Pinned Page with Current URL", clicked->chromeId(), clickedTabId});
        if (prefs.showsSharedPins()) {
            items.push_back(ChromeMenuEntry{ChromeMenuAction::PinToggleEverywhere,
                                            clicked->pinEverywhere() ? "Only in This Space" : "Keep in Every Space",
                                            clicked->chromeId(), clickedTabId});
        }
        items.push_back(ChromeMenuEntry{ChromeMenuAction::Unpin, "Unpin", clicked->chromeId(), clickedTabId});
        items.push_back(ChromeMenuEntry{ChromeMenuAction::PinDelete, "Delete", clicked->chromeId(), clickedTabId});
    }

    items.push_back(ChromeMenuEntry::sep());
    items.push_back(ChromeMenuEntry{ChromeMenuAction::RenameTab, "Rename", clicked->chromeId(), clickedTabId});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::DuplicateTab, "Duplicate", clicked->chromeId(), clickedTabId});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::SiteInfo, "Site Information\xE2\x80\xA6", clicked->chromeId(),
                                    clickedTabId});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::CopyAddress, "Copy Address", clicked->chromeId(), clickedTabId});
    items.push_back(
        ChromeMenuEntry{ChromeMenuAction::CopyMarkdownLink, "Copy as Markdown Link", clicked->chromeId(), clickedTabId});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::CopyCleanLink, "Copy Clean Link", clicked->chromeId(), clickedTabId});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::ToggleMute, clicked->isMuted() ? "Unmute Tab" : "Mute Tab",
                                    clicked->chromeId(), clickedTabId});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::PutToSleep, "Put to Sleep", clicked->chromeId(), clickedTabId, 0,
                                    !clicked->isAsleep()});

    items.push_back(ChromeMenuEntry::sep());
    if (chrome.putsAway(*clicked) && !clicked->isAsleep()) {
        items.push_back(ChromeMenuEntry{ChromeMenuAction::PutAway, "Put Away", clicked->chromeId(), clickedTabId});
    }
    items.push_back(ChromeMenuEntry{ChromeMenuAction::CloseTab, "Close Tab", clicked->chromeId(), clickedTabId});
    items.push_back(
        ChromeMenuEntry{ChromeMenuAction::CloseOtherTabs, "Close Other Tabs", clicked->chromeId(), clickedTabId});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::CloseTabsBelow,
                                    horizontalStrip ? "Close Tabs to the Right" : "Close Tabs Below",
                                    clicked->chromeId(), clickedTabId});
    if (!tabManager.closedTabGhosts().empty()) {
        items.push_back(ChromeMenuEntry{ChromeMenuAction::ReopenClosed, reopenTitle(tabManager.closedTabGhosts()),
                                        clicked->chromeId(), clickedTabId});
    }
    return items;
}

std::vector<ChromeMenuEntry> TabChromeMenus::buildFolderMenu(const models::PinFolder& folder,
                                                             const std::vector<models::PinFolder>& spaceFolders) {
    std::vector<ChromeMenuEntry> items;
    items.push_back(ChromeMenuEntry{ChromeMenuAction::RenameFolder, "Rename Folder", folder.id});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::ToggleCollapseFolder,
                                    folder.collapsed ? "Expand Folder" : "Collapse Folder", folder.id});
    if (folder.isLive()) {
        items.push_back(ChromeMenuEntry{ChromeMenuAction::RefreshLiveFolder, "Refresh", folder.id});
    } else {
        const bool canNest = core::PinTree::canMake(folder.id, spaceFolders);
        items.push_back(ChromeMenuEntry{ChromeMenuAction::NewFolderInside, "New Folder Inside", folder.id, 0, 0,
                                        canNest});
        items.push_back(ChromeMenuEntry{ChromeMenuAction::NewLiveFolderInside,
                                        "New Live Folder Inside\xE2\x80\xA6", folder.id, 0, 0, canNest});
    }

    std::vector<ChromeMenuEntry> moveSub;
    moveSub.push_back(ChromeMenuEntry{ChromeMenuAction::MoveFolderToTop, "Top of Pinned Rows", folder.id});
    const auto entries = core::PinTree::folderMenuEntries(spaceFolders);
    if (!entries.empty()) {
        moveSub.push_back(ChromeMenuEntry::sep());
        for (const auto& fc : entries) {
            if (fc.id == folder.id) {
                continue;
            }
            const bool validTarget = core::PinTree::canMove(folder.id, fc.id, spaceFolders);
            moveSub.push_back(ChromeMenuEntry{ChromeMenuAction::MoveFolderInto, fc.indentedTitle, fc.id, 0, 0,
                                              validTarget});
        }
    }
    items.push_back(ChromeMenuEntry{ChromeMenuAction::None, "Move Folder To", {}, 0, 0, true, false,
                                    std::move(moveSub)});
    items.push_back(ChromeMenuEntry::sep());
    items.push_back(ChromeMenuEntry{ChromeMenuAction::DeleteFolder, "Delete Folder", folder.id});
    return items;
}

std::vector<ChromeMenuEntry> TabChromeMenus::buildGroupMenu(const models::TabGroup& group) {
    static constexpr std::array<const char*, 8> kColourNames{{
        "Slate", "Blue", "Indigo", "Teal", "Green", "Amber", "Orange", "Rose",
    }};
    std::vector<ChromeMenuEntry> items;
    items.push_back(ChromeMenuEntry{ChromeMenuAction::NewTabInGroup, "New Tab in Group", group.id});
    items.push_back(ChromeMenuEntry::sep());
    items.push_back(ChromeMenuEntry{ChromeMenuAction::RenameGroup, "Rename Group", group.id});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::ToggleCollapseGroup,
                                    group.collapsed ? "Expand Group" : "Collapse Group", group.id});

    std::vector<ChromeMenuEntry> colourSub;
    for (int i = 0; i < static_cast<int>(kColourNames.size()); ++i) {
        colourSub.push_back(ChromeMenuEntry{ChromeMenuAction::SetGroupColour, kColourNames[static_cast<size_t>(i)],
                                            group.id, 0, i, true, group.colour.has_value() && *group.colour == i});
    }
    items.push_back(ChromeMenuEntry{ChromeMenuAction::None, "Colour\xE2\x80\xA6", group.id, 0, 0, true, false,
                                    std::move(colourSub)});
    items.push_back(ChromeMenuEntry::sep());
    items.push_back(ChromeMenuEntry{ChromeMenuAction::UngroupTabs, "Ungroup Tabs", group.id});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::CloseGroup, "Close Group", group.id});
    return items;
}

std::vector<ChromeMenuEntry> TabChromeMenus::buildReloadMenu() {
    return {
        ChromeMenuEntry{ChromeMenuAction::ReloadNormal, "Reload Page"},
        ChromeMenuEntry{ChromeMenuAction::ReloadFromOrigin, "Reload Page From Origin"},
    };
}

std::vector<ChromeMenuEntry> TabChromeMenus::buildRewindMenu(
    const std::vector<std::pair<std::string, std::string>>& itemsList) {
    std::vector<ChromeMenuEntry> items;
    items.reserve(itemsList.size());
    for (int i = 0; i < static_cast<int>(itemsList.size()); ++i) {
        const std::string& lbl = itemsList[static_cast<size_t>(i)].first.empty()
                                     ? itemsList[static_cast<size_t>(i)].second
                                     : itemsList[static_cast<size_t>(i)].first;
        items.push_back(ChromeMenuEntry{ChromeMenuAction::NavigateHistoryIndex, lbl,
                                        itemsList[static_cast<size_t>(i)].second, 0, i});
    }
    return items;
}

std::vector<ChromeMenuEntry> TabChromeMenus::buildRecentlyClosedMenu(
    const std::vector<engine::TabManager::ClosedTabGhost>& ghosts,
    const core::Preferences& prefs) {
    std::vector<ChromeMenuEntry> items;
    const size_t limit = std::min<size_t>(ghosts.size(), 10);
    for (size_t i = 0; i < limit; ++i) {
        const auto& g = ghosts[ghosts.size() - 1 - i];
        const std::string title =
            !g.title.empty() ? g.title : (!g.url.empty() ? g.url : std::string("New Tab"));
        items.push_back(
            ChromeMenuEntry{ChromeMenuAction::ReopenGhostIndex, title, g.wasChromeId, 0, static_cast<int>(i)});
    }
    if (limit > 0) {
        items.push_back(ChromeMenuEntry::sep());
    }
    items.push_back(ChromeMenuEntry{ChromeMenuAction::OpenHistoryPage, "Show History\xE2\x80\xA6"});
    items.push_back(ChromeMenuEntry{ChromeMenuAction::OpenDownloadsPage, "Downloads\xE2\x80\xA6"});
    if (prefs.tabLifeSeconds().has_value()) {
        items.push_back(ChromeMenuEntry{ChromeMenuAction::OpenArchivePage, "Archived Tabs\xE2\x80\xA6"});
    }
    items.push_back(ChromeMenuEntry::sep());
    items.push_back(ChromeMenuEntry{ChromeMenuAction::ClearHistory, "Clear History"});
    return items;
}

bool TabChromeMenus::showMenu(HWND hwnd,
                              float xDip,
                              float yDip,
                              float dpiScale,
                              const std::vector<ChromeMenuEntry>& entries,
                              const ExecuteCallback& onExecute) {
    if (!hwnd || entries.empty()) {
        return false;
    }
    std::vector<ChromeMenuEntry> actions(1); // 1-based because TrackPopupMenuEx returns 0 on dismiss
    HMENU menu = buildWin32Submenu(entries, actions);
    if (!menu) {
        return false;
    }

    POINT pt{static_cast<LONG>(std::lround(xDip * dpiScale)),
             static_cast<LONG>(std::lround(yDip * dpiScale))};
    ClientToScreen(hwnd, &pt);

    const UINT cmd = static_cast<UINT>(
        TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, hwnd, nullptr));
    DestroyMenu(menu);

    if (cmd > 0 && cmd < actions.size() && onExecute) {
        onExecute(actions[cmd]);
        return true;
    }
    return false;
}

namespace {

struct PromptDialogState {
    bool done = false;
    bool accepted = false;
    std::wstring result;
    HWND edit = nullptr;
    HWND okBtn = nullptr;
    HWND cancelBtn = nullptr;
    HFONT font = nullptr;
};

LRESULT CALLBACK promptDialogWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<PromptDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        st = static_cast<PromptDialogState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        return 0;
    }
    case WM_COMMAND:
        if (st) {
            const UINT id = LOWORD(wParam);
            if (id == IDOK) {
                const int len = st->edit ? GetWindowTextLengthW(st->edit) : 0;
                if (len > 0) {
                    st->result.resize(static_cast<size_t>(len));
                    GetWindowTextW(st->edit, st->result.data(), len + 1);
                }
                st->accepted = true;
                st->done = true;
                return 0;
            }
            if (id == IDCANCEL) {
                st->accepted = false;
                st->done = true;
                return 0;
            }
        }
        break;
    case WM_CLOSE:
        if (st) {
            st->accepted = false;
            st->done = true;
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

std::optional<std::string> TabChromeMenus::promptForText(HWND owner,
                                                         std::wstring_view title,
                                                         std::wstring_view promptLabel,
                                                         std::string_view initialText) {
    if (!owner) {
        return std::nullopt;
    }
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    constexpr wchar_t kClassName[] = L"SearchPromptTextDlg";
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = promptDialogWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.lpszClassName = kClassName;
        if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            registered = true;
        }
    }

    PromptDialogState st;
    RECT ownerRc{};
    GetWindowRect(owner, &ownerRc);
    const int dlgW = 420;
    const int dlgH = 152;
    const int x = ownerRc.left + std::max(0, static_cast<int>(ownerRc.right - ownerRc.left - dlgW) / 2);
    const int y = ownerRc.top + std::max(0, static_cast<int>(ownerRc.bottom - ownerRc.top - dlgH) / 2);

    const std::wstring titleW(title);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, titleW.c_str(),
                               WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, dlgW, dlgH, owner, nullptr, hInst, &st);
    if (!dlg) {
        return std::nullopt;
    }

    NONCLIENTMETRICSW ncm{sizeof(ncm)};
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
        st.font = CreateFontIndirectW(&ncm.lfMessageFont);
    }
    HFONT uiFont = st.font ? st.font : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

    const std::wstring labelW(promptLabel);
    HWND lbl = CreateWindowExW(0, L"STATIC", labelW.c_str(), WS_CHILD | WS_VISIBLE,
                               16, 14, dlgW - 44, 20, dlg, nullptr, hInst, nullptr);
    const std::wstring initW = textkit::utf8ToWide(initialText);
    st.edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", initW.c_str(),
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                              16, 38, dlgW - 44, 26, dlg, reinterpret_cast<HMENU>(1001), hInst, nullptr);
    st.okBtn = CreateWindowExW(0, L"BUTTON", L"Subscribe",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                               dlgW - 196, 78, 86, 28, dlg, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)),
                               hInst, nullptr);
    st.cancelBtn = CreateWindowExW(0, L"BUTTON", L"Cancel",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                   dlgW - 102, 78, 74, 28, dlg, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)),
                                   hInst, nullptr);
    for (HWND child : {lbl, st.edit, st.okBtn, st.cancelBtn}) {
        if (child) SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont), TRUE);
    }

    EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    if (st.edit) {
        SetFocus(st.edit);
        SendMessageW(st.edit, EM_SETSEL, 0, -1);
    }

    MSG msg{};
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN) {
            if (msg.wParam == VK_RETURN) {
                SendMessageW(dlg, WM_COMMAND, IDOK, 0);
                continue;
            }
            if (msg.wParam == VK_ESCAPE) {
                SendMessageW(dlg, WM_COMMAND, IDCANCEL, 0);
                continue;
            }
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    DestroyWindow(dlg);
    if (st.font) {
        DeleteObject(st.font);
    }
    if (!st.accepted) {
        return std::nullopt;
    }
    std::string out = textkit::wideToUtf8(st.result);
    while (!out.empty() && (out.front() == ' ' || out.front() == '\t')) out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) out.pop_back();
    if (out.empty()) {
        return std::nullopt;
    }
    return out;
}

} // namespace search::ui
