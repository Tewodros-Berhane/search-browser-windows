#pragma once

#include "core/Bookmarks.hpp"
#include "core/Engine.hpp"
#include "core/History.hpp"
#include "core/InternalPages.hpp"
#include "core/Preferences.hpp"
#include "engine/DNSRetry.hpp"
#include "engine/FaviconStore.hpp"
#include "engine/LoadTurns.hpp"
#include "engine/ProcessWatchdog.hpp"
#include "engine/SleepScheduler.hpp"
#include "engine/Tab.hpp"
#include "engine/WebViewHost.hpp"

#include <dcomp.h>
#include <windows.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace search::engine {

struct NewTabOptions {
    bool select = true;
    bool isPrivate = false;
    uint64_t openerTabId = 0;
    std::optional<std::string> pinId;
    std::optional<std::string> pinTitle;
    std::optional<std::string> groupId;
    std::optional<bool> lazyOverride;
    bool asPopup = false;
};

struct RestoreTabOptions {
    bool isPrivate = false;
    std::optional<std::string> customName;
    std::optional<std::string> pinId;
    std::optional<std::string> pinTitle;
    std::optional<std::string> groupId;
    double touchedSeconds = 0.0;
};

/// Multi-tab coordinator unifying lazy creation, LoadTurns, DNSRetry, ProcessWatchdog,
/// SleepScheduler, CrashCount recovery, per-site zoom/autoplay, and WebViewHost lifecycle.
class TabManager {
public:
    using Clock = std::chrono::steady_clock;

    struct Callbacks {
        std::function<void(Tab* activeTab)> onActiveTabChanged;
        std::function<void(const Tab& tab)> onTabUpdated;
        std::function<void(bool fullscreen)> onPageFullScreenChanged;
        std::function<bool(UINT vk, int keyEventKind, INT lParam)> onAcceleratorKeyPressed;
        std::function<void()> onCursorChanged;
        std::function<void()> onLastTabClosedKeepWindow;
    };

    TabManager(core::Preferences& prefs,
               std::function<void(std::function<void()>)> uiDispatch = nullptr);
    ~TabManager();

    TabManager(const TabManager&) = delete;
    TabManager& operator=(const TabManager&) = delete;

    void setCallbacks(Callbacks callbacks);
    void setHostContainer(HWND hwnd,
                          IDCompositionVisual* containerVisual,
                          std::wstring userDataFolder = {});
    void setDataStores(core::History* history,
                       core::Bookmarks* bookmarks,
                       core::SiteSearch* siteSearch,
                       FaviconStore* favicons);
    void setDarkUi(bool dark) noexcept { darkUi_ = dark; }

    struct ClosedTabGhost {
        std::string url;
        std::string title;
        size_t index = 0;
        std::optional<std::string> groupId;
        std::optional<std::string> pinId;
        std::optional<std::string> pinTitle;
        bool isMuted = false;
        double closedUnix = 0.0;
    };

    // --- Tab Lifecycle ---
    uint64_t newTab(std::string_view url = {}, const NewTabOptions& opts = {});
    uint64_t reopenClosedTab();
    const std::vector<ClosedTabGhost>& closedTabGhosts() const noexcept { return closedGhosts_; }
    uint64_t openInternalPage(const core::InternalPage& page, bool aside = false);
    uint64_t restoreTab(std::string_view url,
                        std::string_view title = {},
                        const RestoreTabOptions& opts = {});
    bool selectTab(uint64_t id, Clock::time_point now = Clock::now());
    bool selectIndex(size_t index);
    bool selectRelative(int delta);
    bool closeTab(uint64_t id);

    // --- Navigation & View Actions ---
    void navigate(uint64_t id, std::string_view url);
    void reload(uint64_t id, bool preserveFailure = false);
    void stop(uint64_t id);
    bool goBack(uint64_t id, bool allowSwipeBackClose = true);
    bool goForward(uint64_t id);
    bool zoomIn(uint64_t id);
    bool zoomOut(uint64_t id);
    bool resetZoom(uint64_t id);
    bool toggleMute(uint64_t id);
    void exitDomFullScreen(uint64_t id);
    void clearTabCover(uint64_t id);

    // --- Sleep / Wake / Tick ---
    void wakeTab(uint64_t id);
    void beginSleepTab(uint64_t id);
    void sleepTabNow(uint64_t id, const std::vector<uint8_t>& coverJpeg = {});
    void updateScrollbarsPref(bool fade);
    void tick(Clock::time_point now = Clock::now(),
              std::optional<MemoryPressure> pressureOverride = std::nullopt);

    // --- Queries ---
    Tab* activeTab() noexcept;
    const Tab* activeTab() const noexcept;
    uint64_t activeTabId() const noexcept { return activeTabId_; }
    Tab* findTab(uint64_t id) noexcept;
    const Tab* findTab(uint64_t id) const noexcept;
    std::optional<size_t> indexOf(uint64_t id) const noexcept;
    WebViewHost* hostFor(uint64_t id) noexcept;
    WebViewHost* activeHost() noexcept;

    const std::vector<std::unique_ptr<Tab>>& tabs() const noexcept { return tabs_; }
    size_t liveWebViewCount() const noexcept { return hosts_.size(); }

    SleepStateCache& sleepCache() noexcept { return sleepCache_; }
    LoadTurns& loadTurns() noexcept { return loadTurns_; }
    ProcessWatchdog& watchdog() noexcept { return watchdog_; }

    /// Normalizes typed input into an HTTP/HTTPS URL if needed (`example.com` -> `https://example.com`).
    static std::string normalizeQuickUrl(std::string_view input);

private:
    size_t insertIndexFor(const NewTabOptions& opts) const;
    void createAndAttachHost(Tab& tab);
    void detachHost(uint64_t id);
    void wireHostCallbacks(uint64_t tabId, WebViewHost& host);
    void notifyTabUpdated(const Tab& tab);
    void disarmSleepRestoreScripts(uint64_t tabId);
    void startNextSleep();
    bool isHostKeptAwake(std::string_view url) const;
    void sweepSleepCandidates(double nowSeconds, MemoryPressure pressure);
    double nowWallSeconds() const noexcept;

    core::Preferences& prefs_;
    core::History* history_ = nullptr;
    core::Bookmarks* bookmarks_ = nullptr;
    core::SiteSearch* siteSearch_ = nullptr;
    FaviconStore* favicons_ = nullptr;
    bool darkUi_ = false;
    std::vector<ClosedTabGhost> closedGhosts_;
    std::function<void(std::function<void()>)> uiDispatch_;
    Callbacks callbacks_;

    HWND hwnd_ = nullptr;
    IDCompositionVisual* containerVisual_ = nullptr;
    std::wstring userDataFolder_;

    uint64_t nextTabId_ = 1;
    uint64_t activeTabId_ = 0;
    std::vector<std::unique_ptr<Tab>> tabs_;
    std::unordered_map<uint64_t, std::unique_ptr<WebViewHost>> hosts_;
    std::vector<uint64_t> mruHistory_; // Most recently active tab IDs at back

    LoadTurns loadTurns_;
    DNSRetryCoordinator dnsCoordinator_;
    SleepStateCache sleepCache_;
    ProcessWatchdog watchdog_;

    std::unordered_map<uint64_t, Clock::time_point> wakeVerifyDeadlines_;
    std::unordered_map<uint64_t, Clock::time_point> coverFailsafeDeadlines_;
    std::unordered_map<uint64_t, bool> sleepInFlight_;
    std::vector<uint64_t> sleepQueue_;
    uint64_t sleepSeqTabId_ = 0;
    Clock::time_point sleepSeqDeadline_{};
    Clock::time_point lastSleepSweep_{};
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

} // namespace search::engine
