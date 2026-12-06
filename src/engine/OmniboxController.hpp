#pragma once

#include "core/AddressCommands.hpp"
#include "core/Bookmarks.hpp"
#include "core/Engine.hpp"
#include "core/History.hpp"
#include "core/InternalPages.hpp"
#include "core/Preferences.hpp"
#include "engine/TabManager.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search::engine {

struct OmniboxOffer {
    enum class Kind {
        Search,
        Suggested,
        Searched,
        Open,
        Visited,
        Bookmark,
        Known,
        Command,
    };

    Kind kind = Kind::Search;
    std::string key;
    std::string title;
    std::string url;
    std::string shortcut;
    bool isPinned = false;
    bool isKnown = false;
    bool isHomepage = false;
    uint64_t tabId = 0;
    std::optional<core::AddressCommand> command;

    bool isPlace() const noexcept {
        return kind == Kind::Visited || kind == Kind::Searched ||
               kind == Kind::Bookmark || kind == Kind::Known || kind == Kind::Open;
    }
    bool isCommand() const noexcept { return kind == Kind::Command; }
};

struct SubmitAction {
    enum class Type {
        Refused,
        Navigate,
        ShowInternalPage,
        SwitchTab,
        RunCommand,
        ExternalApp,
    };

    Type type = Type::Refused;
    std::string url;
    uint64_t tabId = 0;
    bool aside = false;
    bool front = false;
    std::optional<core::InternalPage> internalPage;
    std::optional<core::AddressCommand> command;
};

enum class EscapeOutcome {
    None,
    ClearedSelection,
    ClearedBlankTyped,
    ClosedBlankTab,
    DismissedNewTab,
    UnlockedSiteChip,
    Dismissed,
};

/// Headless state machine for Search's unified Omnibox (`Omnibox.swift`, `TabOffers.swift`, `Browser.swift`).
class OmniboxController {
public:
    enum class FieldMode {
        Blank,
        NewTab,
        ThisTab,
        Switcher,
    };

    OmniboxController(core::Preferences& prefs,
                      TabManager& tabs,
                      core::History* history = nullptr,
                      core::Bookmarks* bookmarks = nullptr,
                      core::SiteSearch* siteSearch = nullptr);
    ~OmniboxController();

    OmniboxController(const OmniboxController&) = delete;
    OmniboxController& operator=(const OmniboxController&) = delete;

    // --- Modes & Visibility ---
    FieldMode mode() const noexcept;
    bool isShowing() const noexcept;
    bool isOverlay() const noexcept;
    bool isEditing() const noexcept { return editing_; }
    bool isInlineEdit() const noexcept { return inlineEdit_; }
    bool isLaunching() const noexcept { return launching_; }
    bool isSummoning() const noexcept { return summoning_; }
    std::string placeholder() const;

    void openBlank();
    void openThisTab(bool inlineEdit = false, std::string_view prefill = {});
    void toggleNewTab();
    void toggleSwitcher();
    void dismiss();

    // --- Typing, Chip, Completion & Selection ---
    void setTyped(std::string text, bool isDeletion = false, bool allowAsyncSuggest = true);
    void stopCompleting();
    bool walk(int delta); // +1 Down, -1 Up; returns true if text changed
    bool lockSiteOffer();
    bool unlockSiteChip();
    EscapeOutcome stepEscape();
    SubmitAction submit(bool aside = false, bool front = false, bool useShiftEngine = false);

    // --- Queries ---
    const std::string& typed() const noexcept { return typed_; }
    const std::string& launchDraft() const noexcept { return launchDraft_; }
    const std::optional<core::SearchSite>& siteChip() const noexcept { return siteChip_; }
    const std::optional<core::SearchSite>& siteOffer() const noexcept { return siteOffer_; }
    const std::vector<OmniboxOffer>& offers() const noexcept { return offers_; }
    std::optional<size_t> picked() const noexcept { return picked_; }
    bool pickedByTyping() const noexcept { return pickedByTyping_; }
    const std::optional<std::string>& ending() const noexcept { return ending_; }
    const std::string& switcherNote() const noexcept { return switcherNote_; }
    uint64_t refusals() const noexcept { return refusals_; }

    /// Text currently displayed in the text box (selection row override or `typed`).
    std::string displayText() const;

    /// Tab offers helper exposed cleanly for unit tests (`TabOffers.swift` / `Browser.tabOffers`).
    std::vector<OmniboxOffer> buildTabOffers(std::string_view query, bool includePinnedSplit = true) const;

    void setOnAsyncUpdated(std::function<void()> cb);
    void setUiDispatcher(std::function<void(std::function<void()>)> dispatch);
    void setGroupFoldAvailability(std::function<std::pair<bool, bool>()> fn) {
        groupFoldAvail_ = std::move(fn);
    }

private:
    void rebuildOffers(bool allowAsyncSuggest);
    void buildSwitcherOffers();
    void buildSiteChipOffers(bool allowAsyncSuggest);
    void buildEmptyNewTabOffers();
    void buildPlaceOffers(bool allowAsyncSuggest);
    void applyReadAsSearches();
    std::optional<std::string> destinationForTyped(std::string_view raw, bool useShiftEngine) const;
    void maybeAskEngineSuggest(std::string_view query);

    core::Preferences& prefs_;
    TabManager& tabs_;
    core::History* history_ = nullptr;
    core::Bookmarks* bookmarks_ = nullptr;
    core::SiteSearch* siteSearch_ = nullptr;
    std::unique_ptr<core::EngineSuggester> suggester_;

    bool editing_ = false;
    bool inlineEdit_ = false;
    bool launching_ = false;
    bool summoning_ = false;
    bool deleting_ = false;
    bool pickedByTyping_ = false;

    std::string typed_;
    std::string launchDraft_;
    std::optional<core::SearchSite> siteChip_;
    std::optional<core::SearchSite> siteOffer_;
    std::vector<OmniboxOffer> offers_;
    std::vector<std::string> engineWords_;
    std::optional<size_t> picked_;
    std::optional<std::string> ending_;
    std::string switcherNote_;
    uint64_t refusals_ = 0;
    uint64_t lastSuggestRound_ = 0;
    std::function<void()> onAsyncUpdated_;
    std::function<void(std::function<void()>)> uiDispatch_;
    std::function<std::pair<bool, bool>()> groupFoldAvail_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

} // namespace search::engine
