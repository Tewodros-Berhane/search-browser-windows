#include "engine/TabManager.hpp"

#include "core/Address.hpp"
#include "core/Fuzzy.hpp"
#include "core/Motion.hpp"
#include "core/PrefsStore.hpp"
#include "engine/DNSRetry.hpp"

#include <winhttp.h>
#if defined(SEARCH_HAS_NLOHMANN_JSON) && SEARCH_HAS_NLOHMANN_JSON
#include <nlohmann/json.hpp>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <thread>
#include <unordered_set>

namespace search::engine {

namespace {

std::wstring utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

std::string wideToUtf8(std::wstring_view wide) {
    if (wide.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

double steadyNowSeconds(TabManager::Clock::time_point t) noexcept {
    return std::chrono::duration<double>(t.time_since_epoch()).count();
}

} // namespace

TabManager::TabManager(core::Preferences& prefs,
                       std::function<void(std::function<void()>)> uiDispatch)
    : prefs_(prefs),
      uiDispatch_(std::move(uiDispatch)),
      loadTurns_(static_cast<int>(LoadTurns::concurrencyLimit(prefs.store().getInt("load.turns")))) {
    auto life = alive_;
    dnsCoordinator_.startNetworkMonitor(
        [this, life]() {
            if (!*life) return;
            for (const auto& t : tabs_) {
                if (t && t->dnsRetry().isPending()) {
                    t->dnsRetry().onNetworkChanged(
                        t->id() == activeTabId_,
                        t->failedUrl(),
                        [this](uint64_t tid) { reload(tid, true); });
                }
            }
        },
        uiDispatch_);
}

TabManager::~TabManager() {
    if (alive_) {
        *alive_ = false;
    }
    dnsCoordinator_.stopNetworkMonitor();
    hosts_.clear();
}

void TabManager::setCallbacks(Callbacks callbacks) {
    callbacks_ = std::move(callbacks);
}

void TabManager::setHostContainer(HWND hwnd,
                                  IDCompositionVisual* containerVisual,
                                  std::wstring userDataFolder) {
    hwnd_ = hwnd;
    containerVisual_ = containerVisual;
    userDataFolder_ = std::move(userDataFolder);
    if (userDataFolder_.empty()) {
        userDataFolder_ = (prefs_.folder() / L"WebView2").wstring();
    }
}

void TabManager::setDataStores(core::History* history,
                               core::Bookmarks* bookmarks,
                               core::SiteSearch* siteSearch,
                               FaviconStore* favicons) {
    history_ = history;
    bookmarks_ = bookmarks;
    siteSearch_ = siteSearch;
    favicons_ = favicons;
}

std::string TabManager::normalizeQuickUrl(std::string_view input) {
    while (!input.empty() && std::isspace(static_cast<unsigned char>(input.front()))) input.remove_prefix(1);
    while (!input.empty() && std::isspace(static_cast<unsigned char>(input.back()))) input.remove_suffix(1);
    if (input.empty()) return {};
    if (input == "about:blank" || input.find("://") != std::string_view::npos) {
        return std::string(input);
    }
    if (input.find('.') != std::string_view::npos || input.rfind("localhost", 0) == 0) {
        return "https://" + std::string(input);
    }
    return "https://www.google.com/search?q=" + std::string(input);
}

double TabManager::nowWallSeconds() const noexcept {
    return steadyNowSeconds(Clock::now());
}

size_t TabManager::insertIndexFor(const NewTabOptions& opts) const {
    if (opts.insertIndex.has_value()) {
        return std::min(*opts.insertIndex, tabs_.size());
    }
    if (prefs_.newTabPlace() == design::NewTabPlace::End) {
        return tabs_.size();
    }
    if (opts.openerTabId != 0) {
        if (const auto opIdx = indexOf(opts.openerTabId); opIdx.has_value()) {
            return *opIdx + 1;
        }
    }
    if (const auto actIdx = indexOf(activeTabId_); actIdx.has_value()) {
        return *actIdx + 1;
    }
    return tabs_.size();
}

uint64_t TabManager::newTab(std::string_view url, const NewTabOptions& opts) {
    const uint64_t id = nextTabId_++;
    auto tab = std::make_unique<Tab>(id, opts.isPrivate);
    tab->setPopup(opts.asPopup);
    tab->setOpenerTabId(opts.openerTabId);
    if (opts.isPrivate && opts.openerTabId != 0) {
        if (const Tab* op = findTab(opts.openerTabId); op && op->isPrivate() && op->privateRootId() != 0) {
            tab->setPrivateRootId(op->privateRootId());
        }
    }
    tab->setPin(opts.pinId, opts.pinTitle);
    tab->setGroupId(opts.groupId);
    tab->touch(nowWallSeconds());
    if (!url.empty() && url != "about:blank") {
        tab->onNavigationStarted(url);
        tab->setLoading(false); // Set URL cleanly; actual load starts on wake
    }

    const size_t idx = insertIndexFor(opts);
    Tab* rawTab = tab.get();
    tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(idx), std::move(tab));

    if (opts.select) {
        selectTab(id);
    } else {
        if (chromeSink_.onTabOpenedBehind && rawTab->isWeb()) {
            chromeSink_.onTabOpenedBehind(rawTab->chromeId());
        }
        const bool isLazy = opts.lazyOverride.value_or(prefs_.lazyTabs());
        if (isLazy && !url.empty() && url != "about:blank") {
            rawTab->markSleep(nullptr);
        } else if (!isLazy && !url.empty() && url != "about:blank" && hwnd_) {
            loadTurns_.start(
                id,
                false,
                [this, id]() {
                    wakeTab(id);
                    return findTab(id) != nullptr;
                },
                [this](uint64_t tid) { return tid == activeTabId_; });
        }
    }
    return id;
}

uint64_t TabManager::restoreTab(std::string_view url,
                                std::string_view title,
                                const RestoreTabOptions& opts) {
    const uint64_t id = nextTabId_++;
    auto tab = std::make_unique<Tab>(id, opts.isPrivate);
    if (opts.chromeId && !opts.chromeId->empty()) {
        tab->setChromeId(*opts.chromeId);
    }
    tab->setCustomName(opts.customName);
    tab->setPin(opts.pinId, opts.pinTitle, url.empty() ? std::nullopt : std::optional<std::string>(std::string(url)));
    tab->setPinLetter(opts.pinLetter);
    tab->setPinListed(opts.pinListed);
    tab->setPinEverywhere(opts.pinEverywhere);
    tab->setPinFolder(opts.pinFolder);
    tab->setPinTitleExplicit(opts.pinTitleExplicit);
    tab->setGroupId(opts.groupId);
    tab->setMuted(opts.isMuted);
    tab->setKeepsake(opts.keepsake);
    tab->setBench(opts.bench);
    if (opts.touchedSeconds > 0.0) {
        tab->touch(opts.touchedSeconds);
    }
    const double nowUnix = core::History::currentUnixSeconds();
    const double restoredWall = opts.touchedWallUnix.has_value()
                                    ? std::min(*opts.touchedWallUnix, nowUnix)
                                    : nowUnix;
    tab->touchWall(restoredWall);
    if (opts.letGoWallUnix.has_value()) {
        tab->setLetGoWallUnix(std::min(*opts.letGoWallUnix, nowUnix));
    }
    if (!url.empty() && url != "about:blank") {
        if (const auto ip = core::InternalPage::parse(url)) {
            tab->showInternalPage(InternalPageRef{std::string(ip->kindSlug()), ip->title(), ip->url()}, false);
            if (!opts.wakeNow) {
                tab->markSleep(nullptr);
            }
        } else {
            tab->onNavigationStarted(url);
            tab->onNavigationCommitted(url);
            tab->setLoading(false);
            if (!opts.wakeNow) {
                tab->markSleep(nullptr);
            }
        }
    }
    if (!title.empty()) {
        tab->onTitleChanged(title);
    }
    // Restored tabs start metadata-only unless wakeNow == true (`testPinReconcileDoesNotWakeTabs`).
    const size_t idx = opts.insertIndex.has_value() ? std::min(*opts.insertIndex, tabs_.size()) : tabs_.size();
    tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(idx), std::move(tab));
    if (opts.wakeNow) {
        selectTab(id);
    }
    return id;
}

bool TabManager::selectTab(uint64_t id, Clock::time_point now, bool unfoldGroup) {
    Tab* next = findTab(id);
    if (!next) {
        return false;
    }
    if (activeTabId_ == id) {
        if (chromeSink_.onTabSelected) chromeSink_.onTabSelected(*next, unfoldGroup);
        if (playerSink_.onSelected) playerSink_.onSelected(id);
        if (!next->hasWebView() && !next->isBlank() && hwnd_) {
            wakeTab(id);
        }
        return true;
    }

    const double nowSec = steadyNowSeconds(now);
    const double nowUnix = core::History::currentUnixSeconds();
    std::optional<std::pair<std::string, bool>> leftInfo;
    if (Tab* prev = activeTab()) {
        prev->touch(nowSec);
        prev->touchWall(nowUnix);
        leftInfo = std::make_pair(prev->chromeId(), prev->isWeb());
        if (auto* prevHost = hostFor(prev->id())) {
            prevHost->setVisible(false);
        }
    }

    activeTabId_ = id;
    next->touch(nowSec);
    next->touchWall(nowUnix);
    mruHistory_.erase(std::remove(mruHistory_.begin(), mruHistory_.end(), id), mruHistory_.end());
    mruHistory_.push_back(id);

    if (leftInfo && chromeSink_.onTabLeft) {
        chromeSink_.onTabLeft(leftInfo->first, leftInfo->second);
    }
    if (chromeSink_.onTabSelected) {
        chromeSink_.onTabSelected(*next, unfoldGroup);
    }
    if (playerSink_.onSelected) {
        playerSink_.onSelected(id);
    }

    loadTurns_.shown(id, [this](uint64_t tid) { return tid == activeTabId_; }, now);
    next->dnsRetry().onShown(next->failedUrl(), [this](uint64_t tid) { reload(tid); });

    if (next->isAsleep() || next->isStale() || (!next->hasWebView() && !next->isBlank())) {
        next->beginWake();
        if (hwnd_) {
            wakeTab(id);
        }
    } else if (auto* host = hostFor(id)) {
        host->resume();
        host->setVisible(true);
    }

    if (callbacks_.onActiveTabChanged) {
        callbacks_.onActiveTabChanged(next);
    }
    return true;
}

bool TabManager::selectIndex(size_t index) {
    if (index >= tabs_.size()) {
        return false;
    }
    return selectTab(tabs_[index]->id());
}

bool TabManager::selectRelative(int delta) {
    if (tabs_.empty()) {
        return false;
    }
    const auto cur = indexOf(activeTabId_).value_or(0);
    const size_t n = tabs_.size();
    const ptrdiff_t next = (static_cast<ptrdiff_t>(cur) + delta % static_cast<ptrdiff_t>(n) + static_cast<ptrdiff_t>(n)) %
                           static_cast<ptrdiff_t>(n);
    return selectIndex(static_cast<size_t>(next));
}

bool TabManager::closeTab(uint64_t id) {
    const auto idxOpt = indexOf(id);
    if (!idxOpt.has_value()) {
        return false;
    }
    const size_t idx = *idxOpt;
    const bool wasActive = (activeTabId_ == id);

    // Watch any renderer PIDs for 10s runaway CPU check on close
    if (const auto* host = hostFor(id)) {
        for (uint32_t pid : host->rendererProcessPids()) {
            watchdog_.watch(pid, false);
        }
    }
    detachHost(id);
    loadTurns_.cancel(id, [this](uint64_t tid) { return tid == activeTabId_; });
    wakeVerifyDeadlines_.erase(id);
    coverFailsafeDeadlines_.erase(id);
    sleepInFlight_.erase(id);
    sleepQueue_.erase(std::remove(sleepQueue_.begin(), sleepQueue_.end(), id), sleepQueue_.end());
    if (sleepSeqTabId_ == id) {
        sleepSeqTabId_ = 0;
    }

    const bool closingPrivate = tabs_[idx]->isPrivate();
    if (!closingPrivate && !tabs_[idx]->isBlank() && !tabs_[idx]->url().empty()) {
        ClosedTabGhost ghost;
        ghost.url = tabs_[idx]->url();
        ghost.title = tabs_[idx]->title();
        ghost.index = idx;
        ghost.groupId = tabs_[idx]->groupId();
        ghost.pinId = tabs_[idx]->pinId();
        ghost.pinTitle = tabs_[idx]->pinTitle();
        ghost.isMuted = tabs_[idx]->isMuted();
        ghost.closedUnix = core::History::currentUnixSeconds();
        closedGhosts_.push_back(std::move(ghost));
        if (closedGhosts_.size() > 12) closedGhosts_.erase(closedGhosts_.begin());
    }

    const std::string closedChromeId = tabs_[idx]->chromeId();
    tabs_.erase(tabs_.begin() + static_cast<ptrdiff_t>(idx));
    mruHistory_.erase(std::remove(mruHistory_.begin(), mruHistory_.end(), id), mruHistory_.end());
    if (chromeSink_.onTabRemoved) chromeSink_.onTabRemoved(closedChromeId);
    if (playerSink_.onNavigatedOrRested) playerSink_.onNavigatedOrRested(id);

    if (closingPrivate && favicons_) {
        const bool anyPrivateLeft = std::any_of(tabs_.begin(), tabs_.end(),
                                                [](const auto& t) { return t && t->isPrivate(); });
        if (!anyPrivateLeft) favicons_->forgetShy();
    }

    std::unordered_set<uint64_t> openIds;
    openIds.reserve(tabs_.size());
    for (const auto& t : tabs_) openIds.insert(t->id());
    sleepCache_.pruneClosedTabs(openIds);

    if (tabs_.empty()) {
        activeTabId_ = 0;
        if (prefs_.keepWindowAfterLast()) {
            newTab();
            return true;
        }
        if (callbacks_.onActiveTabChanged) {
            callbacks_.onActiveTabChanged(nullptr);
        }
        if (callbacks_.onLastTabClosedKeepWindow) {
            callbacks_.onLastTabClosedKeepWindow();
        }
        return true;
    }

    if (wasActive) {
        uint64_t nextId = 0;
        if (prefs_.closeGoesBack() && !mruHistory_.empty()) {
            nextId = mruHistory_.back();
        }
        if (nextId == 0 || !findTab(nextId)) {
            const size_t nextIdx = std::min(idx, tabs_.size() - 1);
            nextId = tabs_[nextIdx]->id();
        }
        selectTab(nextId);
    }
    return true;
}

void TabManager::pushClosedGhost(ClosedTabGhost ghost) {
    closedGhosts_.push_back(std::move(ghost));
    auto countSteps = [&]() -> size_t {
        size_t steps = 0;
        std::unordered_set<std::string> seenBatches;
        for (const auto& g : closedGhosts_) {
            if (g.batchId.empty()) {
                ++steps;
            } else if (seenBatches.insert(g.batchId).second) {
                ++steps;
            }
        }
        return steps;
    };
    while (countSteps() > 12 && !closedGhosts_.empty()) {
        const std::string oldestBatch = closedGhosts_.front().batchId;
        if (oldestBatch.empty()) {
            closedGhosts_.erase(closedGhosts_.begin());
        } else {
            closedGhosts_.erase(
                std::remove_if(closedGhosts_.begin(), closedGhosts_.end(),
                               [&](const ClosedTabGhost& g) { return g.batchId == oldestBatch; }),
                closedGhosts_.end());
        }
    }
}

uint64_t TabManager::reopenClosedTab() {
    if (closedGhosts_.empty()) return 0;
    ClosedTabGhost ghost = std::move(closedGhosts_.back());
    closedGhosts_.pop_back();

    const uint64_t id = nextTabId_++;
    auto tab = std::make_unique<Tab>(id, false);
    tab->setPin(ghost.pinId, ghost.pinTitle);
    tab->setGroupId(ghost.groupId);
    tab->setMuted(ghost.isMuted);
    tab->touch(nowWallSeconds());
    if (!ghost.url.empty()) {
        if (const auto ip = core::InternalPage::parse(ghost.url)) {
            tab->showInternalPage(InternalPageRef{std::string(ip->kindSlug()), ip->title(), ip->url()}, false);
        } else {
            tab->onNavigationStarted(ghost.url);
            tab->onTitleChanged(ghost.title);
            tab->setLoading(false);
        }
    }

    const size_t insertIdx = std::min(ghost.index, tabs_.size());
    tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(insertIdx), std::move(tab));
    selectTab(id);
    return id;
}

uint64_t TabManager::openInternalPage(const core::InternalPage& page, bool aside) {
    const std::string kindStr(page.kindSlug());
    const InternalPageRef ref{kindStr, page.title(), page.url()};

    // Singleton per window: reuse existing non-private tab matching kind.
    for (const auto& t : tabs_) {
        if (t && !t->isPrivate() && t->internalPage() && t->internalPage()->kind == kindStr) {
            const bool hadDetail = page.detail.has_value();
            if (t->internalPage()->url != ref.url) {
                t->showInternalPage(ref, !hadDetail);
                notifyTabUpdated(*t);
            }
            if (!aside) selectTab(t->id());
            return t->id();
        }
    }

    // Replace active empty non-private non-pinned tab in place.
    Tab* active = activeTab();
    if (!aside && active && active->isBlank() && !active->isPrivate() && !active->pinId().has_value()) {
        detachHost(active->id());
        active->showInternalPage(ref, false);
        active->touch(nowWallSeconds());
        notifyTabUpdated(*active);
        return active->id();
    }

    // Never open internal page inside a private tab; open non-private tab instead.
    const uint64_t id = nextTabId_++;
    auto tab = std::make_unique<Tab>(id, false);
    tab->touch(nowWallSeconds());
    tab->showInternalPage(ref, false);
    NewTabOptions opts;
    opts.select = !aside;
    const size_t idx = insertIndexFor(opts);
    tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(idx), std::move(tab));
    if (!aside) selectTab(id);
    return id;
}

void TabManager::navigate(uint64_t id, std::string_view url) {
    Tab* tab = findTab(id);
    if (!tab) return;
    if (const auto ip = core::InternalPage::parse(url)) {
        if (tab->isPrivate()) {
            openInternalPage(*ip, false);
            return;
        }
        detachHost(id);
        tab->showInternalPage(InternalPageRef{std::string(ip->kindSlug()), ip->title(), ip->url()}, true);
        tab->touch(nowWallSeconds());
        notifyTabUpdated(*tab);
        return;
    }

    std::string normalized = core::Address::url(url).value_or(normalizeQuickUrl(url));
    if (normalized.empty()) return;
    normalized = core::Address::reachable(normalized);

    tab->onNavigationStarted(normalized);
    tab->dnsRetry().going(normalized, "GET", false);
    tab->touch(nowWallSeconds());

    if (auto* host = hostFor(id)) {
        host->resume();
        host->navigate(utf8ToWide(normalized));
    } else if (hwnd_) {
        wakeTab(id);
    }
    if (playerSink_.onNavigatedOrRested) playerSink_.onNavigatedOrRested(id);
    notifyTabUpdated(*tab);
}

void TabManager::reload(uint64_t id, bool preserveFailure) {
    Tab* tab = findTab(id);
    if (!tab) return;
    if (tab->isBlank()) return;
    const std::string retryUrl = tab->failedUrl();
    const bool keepFailure = preserveFailure || (tab->failureMessage().has_value() && !retryUrl.empty());
    if (!keepFailure) {
        tab->setFailure(std::nullopt);
    }
    auto* host = hostFor(id);
    if (tab->isDead() || !host || !host->isReady()) {
        detachHost(id);
        tab->beginWake();
        if (!retryUrl.empty() && retryUrl != tab->url()) {
            tab->onNavigationStarted(retryUrl);
        }
        if (hwnd_) wakeTab(id);
        notifyTabUpdated(*tab);
        return;
    }
    if (!retryUrl.empty()) {
        host->navigate(utf8ToWide(retryUrl));
    } else {
        host->reload();
    }
    notifyTabUpdated(*tab);
}

void TabManager::stop(uint64_t id) {
    Tab* tab = findTab(id);
    if (!tab) return;
    tab->setLoading(false);
    if (auto* host = hostFor(id)) {
        host->stop();
    }
    notifyTabUpdated(*tab);
}

bool TabManager::goBack(uint64_t id, bool allowSwipeBackClose) {
    Tab* tab = findTab(id);
    if (!tab) return false;
    if (tab->stepInternalBack()) {
        notifyTabUpdated(*tab);
        return true;
    }
    if (auto behind = tab->takeBehindInternalPage()) {
        detachHost(id);
        tab->showInternalPage(*behind, false);
        notifyTabUpdated(*tab);
        return true;
    }
    if (tab->failureMessage().has_value() && !tab->committedUrl().empty()) {
        tab->setFailure(std::nullopt);
        if (auto* host = hostFor(id)) {
            host->setVisible(id == activeTabId_);
        }
        notifyTabUpdated(*tab);
        return true;
    }
    if (auto* host = hostFor(id); host && host->canGoBack()) {
        host->goBack();
        return true;
    }
    if (allowSwipeBackClose && prefs_.swipeBackCloses() && tab->openerTabId() != 0 &&
        !tab->isPopup() && !tab->isPinned()) {
        const uint64_t opener = tab->openerTabId();
        if (findTab(opener)) {
            mruHistory_.erase(std::remove(mruHistory_.begin(), mruHistory_.end(), opener), mruHistory_.end());
            mruHistory_.push_back(opener);
            selectTab(opener);
        }
        closeTab(id);
        return true;
    }
    return false;
}

bool TabManager::goForward(uint64_t id) {
    Tab* tab = findTab(id);
    if (!tab) return false;
    if (tab->stepInternalForward()) {
        notifyTabUpdated(*tab);
        return true;
    }
    if (auto* host = hostFor(id); host && host->canGoForward()) {
        host->goForward();
        return true;
    }
    return false;
}

bool TabManager::zoomIn(uint64_t id) {
    Tab* tab = findTab(id);
    if (!tab) return false;
    if (!tab->magnifyBy(1.1, &prefs_.store(), prefs_.pageZoom())) return false;
    if (auto* host = hostFor(id)) host->setZoomFactor(tab->zoom());
    notifyTabUpdated(*tab);
    return true;
}

bool TabManager::zoomOut(uint64_t id) {
    Tab* tab = findTab(id);
    if (!tab) return false;
    if (!tab->magnifyBy(1.0 / 1.1, &prefs_.store(), prefs_.pageZoom())) return false;
    if (auto* host = hostFor(id)) host->setZoomFactor(tab->zoom());
    notifyTabUpdated(*tab);
    return true;
}

bool TabManager::resetZoom(uint64_t id) {
    Tab* tab = findTab(id);
    if (!tab) return false;
    if (!tab->resetZoom(&prefs_.store(), prefs_.pageZoom())) return false;
    if (auto* host = hostFor(id)) host->setZoomFactor(tab->zoom());
    notifyTabUpdated(*tab);
    return true;
}

bool TabManager::toggleMute(uint64_t id) {
    Tab* tab = findTab(id);
    if (!tab) return false;
    tab->setMuted(!tab->isMuted());
    if (auto* host = hostFor(id)) {
        host->setMuted(tab->isMuted());
    }
    if (playerSink_.onAudioOrMuteChanged) playerSink_.onAudioOrMuteChanged(id, tab->isNoisy());
    notifyTabUpdated(*tab);
    return true;
}

void TabManager::exitDomFullScreen(uint64_t id) {
    if (auto* host = hostFor(id)) {
        host->executeScript(L"if (document.fullscreenElement) document.exitFullscreen();");
    }
}

void TabManager::clearTabCover(uint64_t id) {
    coverFailsafeDeadlines_.erase(id);
    if (Tab* t = findTab(id); t && t->cover()) {
        t->setPainted(true);
        t->clearCover();
        notifyTabUpdated(*t);
    }
}

void TabManager::wakeTab(uint64_t id) {
    Tab* tab = findTab(id);
    if (!tab) return;
    tab->beginWake();
    if (tab->isBlank()) return;

    if (tab->cover() != nullptr) {
        coverFailsafeDeadlines_[id] = Clock::now() + std::chrono::milliseconds(4000);
    }
    if (auto* existing = hostFor(id)) {
        existing->resume();
        existing->setVisible(id == activeTabId_);
        return;
    }
    if (!hwnd_) {
        return;
    }
    tab->setLoading(true);
    createAndAttachHost(*tab);
    wakeVerifyDeadlines_[id] = Clock::now() + std::chrono::milliseconds(1500);
}

void TabManager::createAndAttachHost(Tab& tab) {
    const uint64_t tid = tab.id();
    auto host = std::make_unique<WebViewHost>();
    wireHostCallbacks(tid, *host);

    WebViewHost::Config cfg;
    cfg.userDataFolder = userDataFolder_;
    cfg.isPrivate = tab.isPrivate();
    cfg.privateIsolationId = tab.isPrivate() ? (tab.privateRootId() != 0 ? tab.privateRootId() : tid) : 0;
    cfg.initialUrl = tab.url().empty() ? L"about:blank" : utf8ToWide(tab.url());
    cfg.zoomFactor = tab.applyRememberedZoom(prefs_.store(), prefs_.pageZoom());
    cfg.muted = tab.isMuted();
    cfg.fadeScrollbars = prefs_.scrollbarsFade();

    WebViewScriptRegistry::Options sOpts;
    sOpts.fadeScrollbars = cfg.fadeScrollbars;
    sOpts.backspaceNav = prefs_.backspaceGoesBack();
    sOpts.iconRelay = (favicons_ != nullptr);
    sOpts.openSearchProbe = (siteSearch_ != nullptr && !tab.isPrivate());
    if (const auto ss = sleepCache_.sessionRestoreScript(tid)) {
        sOpts.sessionRestoreScript = *ss;
    }
    if (const auto sp = sleepCache_.placeRestoreScript(tid)) {
        sOpts.placeRestoreScript = *sp;
    }
    cfg.injectDefaultScripts = false;
    cfg.extraScripts = WebViewScriptRegistry::buildDefaultScripts(sOpts);

    host->setVisible(tid == activeTabId_);
    tab.setHasWebView(true);

    WebViewHost* raw = host.get();
    hosts_[tid] = std::move(host);
    raw->initialize(hwnd_, containerVisual_, cfg);
}

void TabManager::disarmSleepRestoreScripts(uint64_t tabId) {
    if (auto* host = hostFor(tabId)) {
        const Tab* t = findTab(tabId);
        WebViewScriptRegistry::Options opts;
        opts.fadeScrollbars = prefs_.scrollbarsFade();
        opts.backspaceNav = prefs_.backspaceGoesBack();
        opts.iconRelay = (favicons_ != nullptr);
        opts.openSearchProbe = (siteSearch_ != nullptr && (!t || !t->isPrivate()));
        host->updateDocumentScripts(WebViewScriptRegistry::buildDefaultScripts(opts));
    }
}

void TabManager::detachHost(uint64_t id) {
    auto it = hosts_.find(id);
    if (it != hosts_.end()) {
        it->second->close();
        hosts_.erase(it);
    }
    if (Tab* t = findTab(id)) {
        t->setHasWebView(false);
        t->setActiveCallCapture(false);
    }
}

void TabManager::wireHostCallbacks(uint64_t tabId, WebViewHost& host) {
    WebViewHost::Callbacks cb;
    auto life = alive_;

    cb.onNavigationStarting = [this, life, tabId](const std::wstring& urlW, bool, bool) {
        if (!*life) return;
        Tab* t = findTab(tabId);
        if (!t) return;
        const std::string url = wideToUtf8(urlW);
        if (url.starts_with("chrome-error://")) return;
        t->onNavigationStarted(url);
        t->dnsRetry().going(url, "GET", false);
        loadTurns_.notifyLoadingChanged(tabId, true, [this](uint64_t tid) { return tid == activeTabId_; });
        if (playerSink_.onNavigatedOrRested) playerSink_.onNavigatedOrRested(tabId);
        notifyTabUpdated(*t);
    };

    cb.onNavigationCompleted = [this, life, tabId](bool ok, int webErrorStatus, uint64_t) {
        if (!*life) return;
        Tab* t = findTab(tabId);
        if (!t) return;
        t->setLoading(false, ok ? 1.0 : 0.0);
        wakeVerifyDeadlines_.erase(tabId);
        coverFailsafeDeadlines_.erase(tabId);
        loadTurns_.notifyLoadingChanged(tabId, false, [this](uint64_t tid) { return tid == activeTabId_; });

        if (ok) {
            if (t->committedUrl() != t->url() && !t->url().empty() && t->url() != "about:blank") {
                t->onNavigationCommitted(t->url());
                if (history_ && !t->isPrivate()) {
                    history_->record(t->committedUrl(), t->title());
                }
            } else {
                t->setFailure(std::nullopt);
                t->dnsRetry().stop();
            }
            t->setPainted(true);
            t->clearCover();
            if (sleepCache_.onCommitted(tabId, t->committedUrl())) {
                disarmSleepRestoreScripts(tabId);
            }
            if (auto* h = hostFor(tabId)) {
                const double targetZoom = t->applyRememberedZoom(prefs_.store(), prefs_.pageZoom());
                h->setZoomFactor(targetZoom);
            }
        } else if (webErrorStatus != 14) { // Ignore COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED (14)
            t->clearCover();
            const auto err = DNSRetryPolicy::fromWebView2Status(webErrorStatus);
            if (DNSRetryPolicy::isLookupFailure(err)) {
                const auto msg = t->dnsRetry().failed(
                    t->url(),
                    tabId == activeTabId_,
                    [this](std::string_view hostLower) {
                        return prefs_.store().contains("zoom." + std::string(hostLower));
                    });
                t->setFailure(std::string(msg), t->url());
            } else {
                t->dnsRetry().stop();
                t->setFailure(std::string(DNSRetryPolicy::messageForError(err)), t->url());
            }
        } else {
            t->clearCover();
        }
        notifyTabUpdated(*t);
    };

    cb.onTitleChanged = [this, life, tabId](const std::wstring& titleW) {
        if (!*life) return;
        Tab* t = findTab(tabId);
        if (!t) return;
        const std::string title = wideToUtf8(titleW);
        t->onTitleChanged(title);
        if (history_ && !t->isPrivate() && !t->committedUrl().empty()) {
            history_->retitle(t->committedUrl(), title);
        }
        notifyTabUpdated(*t);
    };

    cb.onSourceChanged = [this, life, tabId](const std::wstring& urlW, bool isNewDoc) {
        if (!*life) return;
        Tab* t = findTab(tabId);
        if (!t) return;
        const std::string url = wideToUtf8(urlW);
        if (url.empty() || url == "about:blank" || url.starts_with("chrome-error://")) return;
        if (isNewDoc) {
            t->onNavigationCommitted(url);
            if (history_ && !t->isPrivate()) {
                history_->record(url, t->title());
            }
            if (sleepCache_.onCommitted(tabId, url)) {
                disarmSleepRestoreScripts(tabId);
            }
            if (auto* h = hostFor(tabId)) {
                h->setZoomFactor(t->applyRememberedZoom(prefs_.store(), prefs_.pageZoom()));
            }
        }
        notifyTabUpdated(*t);
    };

    cb.onHistoryChanged = [this, life, tabId](bool back, bool fwd) {
        if (!*life) return;
        Tab* t = findTab(tabId);
        if (!t) return;
        t->onHistoryChanged(back, fwd);
        notifyTabUpdated(*t);
    };

    cb.onAudioPlayingChanged = [this, life, tabId](bool playing) {
        if (!*life) return;
        Tab* t = findTab(tabId);
        if (!t) return;
        t->setPlayingAudio(playing);
        if (playerSink_.onAudioOrMuteChanged) playerSink_.onAudioOrMuteChanged(tabId, t->isNoisy());
        notifyTabUpdated(*t);
    };

    cb.onMutedChanged = [this, life, tabId](bool muted) {
        if (!*life) return;
        Tab* t = findTab(tabId);
        if (!t) return;
        t->setMuted(muted);
        if (playerSink_.onAudioOrMuteChanged) playerSink_.onAudioOrMuteChanged(tabId, t->isNoisy());
        notifyTabUpdated(*t);
    };

    cb.onCallCaptureChanged = [this, life, tabId](bool active) {
        if (!*life) return;
        Tab* t = findTab(tabId);
        if (!t) return;
        t->setActiveCallCapture(active);
        notifyTabUpdated(*t);
    };

    cb.onFirstInputOrInteract = [this, life, tabId]() {
        if (!*life) return;
        if (Tab* t = findTab(tabId); t && t->cover() != nullptr && !t->isPainted()) {
            clearTabCover(tabId);
        }
    };

    cb.onFullScreenChanged = [this, life](bool fs) {
        if (!*life) return;
        if (callbacks_.onPageFullScreenChanged) {
            callbacks_.onPageFullScreenChanged(fs);
        }
    };

    cb.onZoomFactorChanged = [this, life, tabId](double zoom) {
        if (!*life) return;
        Tab* t = findTab(tabId);
        if (!t) return;
        t->setZoom(zoom, &prefs_.store(), prefs_.pageZoom());
        notifyTabUpdated(*t);
    };

    cb.onProcessFailed = [this, life, tabId](PageEndReason reason, int kind, int) {
        if (!*life) return;
        // Subframe (3), utility (4), sandbox (5), GPU (6) exits do not crash the whole tab (kind: WebView2.h)
        if (kind >= 3 && kind <= 9) {
            return;
        }
        Tab* t = findTab(tabId);
        if (!t) return;
        detachHost(tabId);
        if (tabId == activeTabId_) {
            if (t->recoverFromCrash(reason)) {
                reload(tabId);
            } else {
                notifyTabUpdated(*t);
            }
        } else {
            // Delay recovery of background tabs until shown (`Dialogs.swift:413-418`)
            t->setStale(true);
            notifyTabUpdated(*t);
        }
    };

    cb.onNewWindowRequested = [this, life, tabId](const std::wstring& urlW,
                                                  bool userInitiated,
                                                  const WebViewHost::WindowFeaturesInfo& wf) -> bool {
        if (!*life) return true;
        if (!userInitiated) {
            return true;
        }
        const std::string url = wideToUtf8(urlW);
        NewTabOptions opts;
        opts.select = true;
        opts.openerTabId = tabId;
        if (const Tab* src = findTab(tabId)) {
            opts.isPrivate = src->isPrivate();
        }
        opts.asPopup = wf.hasSize;
        newTab(url, opts);
        return true;
    };

    cb.onWindowCloseRequested = [this, life, tabId]() {
        if (!*life) return;
        if (const Tab* t = findTab(tabId); t && t->openerTabId() != 0) {
            closeTab(tabId);
        }
    };

    cb.onWebMessageReceived = [this, life, tabId](const std::wstring& jsonW) {
        if (!*life) return;
#if defined(SEARCH_HAS_NLOHMANN_JSON) && SEARCH_HAS_NLOHMANN_JSON
        try {
            const auto msg = nlohmann::json::parse(wideToUtf8(jsonW));
            if (!msg.is_object()) return;
            const std::string type = msg.value("type", "");
            if (type == "search.scrollProgress") {
                if (Tab* t = findTab(tabId)) {
                    t->setReadingProgress(msg.value("progress", 0.0));
                }
            } else if (type == "search.drafts") {
                if (Tab* t = findTab(tabId)) {
                    t->setHasUnsavedDraft(msg.value("has", false));
                }
            } else if (type == "search.backspace") {
                if (prefs_.backspaceGoesBack()) {
                    goBack(tabId, false);
                }
            } else if (type == "search.scroll") {
                if (Tab* t = findTab(tabId)) {
                    const std::string kind = msg.value("kind", "");
                    const std::string side = msg.value("side", "");
                    if (kind == "free" && !side.empty()) {
                        SwipePull pull;
                        pull.back = (side == "left");
                        pull.armed = true;
                        t->setPull(std::move(pull));
                    } else if (kind == "taken") {
                        t->setPull(std::nullopt);
                    }
                }
            } else if (type == "search.middleLink") {
                const std::string linkUrl = msg.value("url", "");
                const auto scheme = DNSRetryPolicy::parseUrl(linkUrl).schemeLower;
                if (scheme == "http" || scheme == "https") {
                    NewTabOptions opts;
                    opts.select = msg.value("shift", false);
                    opts.openerTabId = tabId;
                    if (const Tab* src = findTab(tabId)) opts.isPrivate = src->isPrivate();
                    newTab(linkUrl, opts);
                }
            } else if (type == "search.icons" && favicons_) {
                const Tab* src = findTab(tabId);
                const std::string pageUrl = msg.value("url", "");
                if (!pageUrl.empty() && msg.contains("icons") && msg["icons"].is_array()) {
                    std::vector<IconLinkCandidate> cands;
                    for (const auto& item : msg["icons"]) {
                        if (!item.is_object()) continue;
                        cands.push_back(IconLinkCandidate{
                            item.value("href", ""),
                            item.value("rel", ""),
                            item.value("sizes", ""),
                            item.value("type", ""),
                            item.value("media", ""),
                        });
                    }
                    favicons_->ingestCandidates(
                        pageUrl, std::move(cands), darkUi_, src ? src->isPrivate() : false,
                        [this, life, tabId](std::string) {
                            auto notify = [this, life, tabId]() {
                                if (!*life) return;
                                if (Tab* t = findTab(tabId)) notifyTabUpdated(*t);
                            };
                            if (uiDispatch_) uiDispatch_(std::move(notify));
                            else notify();
                        });
                }
            } else if (type == "search.opensearch" && siteSearch_) {
                const Tab* src = findTab(tabId);
                if (!src || src->isPrivate()) return;
                const std::string pageUrl = msg.value("pageUrl", "");
                const std::string href = msg.value("href", "");
                const auto pPage = core::Address::parseUrl(pageUrl);
                const auto pDesc = core::Address::parseUrl(href);
                if (pPage && pDesc && pPage->scheme == "https" && pDesc->scheme == "https" &&
                    core::Address::sameSite(pageUrl, href)) {
                    const std::string pageHost = pPage->host;
                    std::thread([this, life, pageHost, href]() {
                        if (!*life || !siteSearch_) return;
                        const auto parsed = core::Address::parseUrl(href);
                        if (!parsed) return;
                        HINTERNET hSess = WinHttpOpen(L"Search/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
                        if (!hSess) return;
                        WinHttpSetTimeouts(hSess, 10000, 10000, 10000, 10000);
                        const INTERNET_PORT port = parsed->port.empty()
                            ? INTERNET_DEFAULT_HTTPS_PORT
                            : static_cast<INTERNET_PORT>(std::stoi(parsed->port));
                        std::string pq = parsed->path.empty() ? "/" : parsed->path;
                        if (parsed->query) pq += "?" + *parsed->query;
                        HINTERNET hConn = WinHttpConnect(hSess, utf8ToWide(parsed->host).c_str(), port, 0);
                        std::string xml;
                        if (hConn) {
                            HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", utf8ToWide(pq).c_str(), nullptr,
                                                                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
                            if (hReq) {
                                DWORD disable = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
                                WinHttpSetOption(hReq, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable));
                                if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) &&
                                    WinHttpReceiveResponse(hReq, nullptr)) {
                                    DWORD st = 0, stSz = sizeof(st);
                                    if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                                            WINHTTP_HEADER_NAME_BY_INDEX, &st, &stSz, WINHTTP_NO_HEADER_INDEX) &&
                                        st == 200) {
                                        DWORD avail = 0;
                                        while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                                            if (xml.size() + avail > core::SiteSearch::maxOpenSearchBytes) {
                                                xml.clear();
                                                break;
                                            }
                                            const size_t cur = xml.size();
                                            xml.resize(cur + avail);
                                            DWORD rd = 0;
                                            if (!WinHttpReadData(hReq, xml.data() + cur, avail, &rd)) break;
                                            xml.resize(cur + rd);
                                        }
                                    }
                                }
                                WinHttpCloseHandle(hReq);
                            }
                            WinHttpCloseHandle(hConn);
                        }
                        WinHttpCloseHandle(hSess);
                        if (*life && !xml.empty()) {
                            if (const auto desc = core::SiteSearch::parseOpenSearchXml(xml)) {
                                siteSearch_->adopt(pageHost, desc->templateUrl);
                            }
                        }
                    }).detach();
                }
            }
        } catch (...) {
        }
#else
        (void)jsonW;
#endif
    };

    cb.onAcceleratorKeyPressed = [this, life](UINT vk, int kind, INT lp) -> bool {
        if (!*life || !callbacks_.onAcceleratorKeyPressed) return false;
        return callbacks_.onAcceleratorKeyPressed(vk, kind, lp);
    };

    cb.onCursorChanged = [this, life]() {
        if (!*life || !callbacks_.onCursorChanged) return;
        callbacks_.onCursorChanged();
    };

    host.setCallbacks(std::move(cb));
}

bool TabManager::isHostKeptAwake(std::string_view url) const {
    const std::string host = DNSRetryPolicy::parseUrl(url).hostLower;
    if (host.empty()) {
        return false;
    }
    for (const auto& site : prefs_.awakeSites()) {
        if (site == host) {
            return true;
        }
    }
    return false;
}

void TabManager::beginSleepTab(uint64_t id) {
    Tab* tab = findTab(id);
    WebViewHost* host = hostFor(id);
    if (!tab || !host || sleepInFlight_[id]) {
        return;
    }
    const bool visible = (id == activeTabId_);
    tab->setKeptAwake(isHostKeptAwake(tab->url()));
    if (SleepScheduler::evaluateAwakeReason(tab->toSleepState(visible, false, false)) != AwakeReason::None) {
        return;
    }

    sleepInFlight_[id] = true;
    sleepSeqTabId_ = id;
    sleepSeqDeadline_ = Clock::now() + std::chrono::milliseconds(3000);
    const uint64_t gen = tab->documentGeneration();
    const double initialTouched = tab->touchedSeconds();
    auto life = alive_;

    auto finishAttempt = [this](uint64_t tid) {
        sleepInFlight_.erase(tid);
        if (sleepSeqTabId_ == tid) {
            sleepSeqTabId_ = 0;
            startNextSleep();
        }
    };

    // Step 1: Verify PageDrafts across all frames before capturing (`Sleep.swift:247-270`)
    host->queryAnyFrameTrue(
        utf8ToWide(PageDrafts::queryUnsavedExpression()),
        [this, life, id, gen, initialTouched, finishAttempt](bool hasDraftBefore) {
            if (!*life) return;
            Tab* t = findTab(id);
            WebViewHost* h = hostFor(id);
            if (!t || !h || t->documentGeneration() != gen || id == activeTabId_) {
                finishAttempt(id);
                return;
            }
            if (hasDraftBefore) {
                t->setHasUnsavedDraft(true);
                finishAttempt(id);
                return;
            }
            t->setHasUnsavedDraft(false);

            // Step 2: Capture KeptSession & KeptPlace (`Sleep.swift:256-267`)
            const bool isPriv = t->isPrivate();
            h->executeScript(
                utf8ToWide(SleepStateCache::readSessionScript()),
                [this, life, id, isPriv](HRESULT hr, const std::wstring& res) {
                    if (!*life || FAILED(hr) || res.empty() || res == L"null") return;
                    sleepCache_.storeSession(id, isPriv, wideToUtf8(res));
                });
            h->executeScript(
                utf8ToWide(SleepStateCache::readPlaceScript()),
                [this, life, id](HRESULT hr, const std::wstring& res) {
                    if (!*life || FAILED(hr) || res.empty() || res == L"null") return;
                    sleepCache_.storePlace(id, wideToUtf8(res));
                });

            // Step 3: Capture JPEG cover thumbnail before double-checking PageDrafts
            h->capturePreviewJpeg([this, life, id, gen, initialTouched, finishAttempt](std::vector<uint8_t> jpeg) {
                if (!*life) return;
                Tab* tMid = findTab(id);
                WebViewHost* hMid = hostFor(id);
                if (!tMid || !hMid || tMid->documentGeneration() != gen || id == activeTabId_) {
                    finishAttempt(id);
                    return;
                }
                hMid->queryAnyFrameTrue(
                    utf8ToWide(PageDrafts::queryUnsavedExpression()),
                    [this, life, id, gen, initialTouched, finishAttempt, jpeg = std::move(jpeg)](bool hasDraftAfter) {
                        if (!*life) return;
                        Tab* tNow = findTab(id);
                        if (!tNow || tNow->documentGeneration() != gen ||
                            tNow->touchedSeconds() != initialTouched || id == activeTabId_) {
                            finishAttempt(id);
                            return;
                        }
                        if (hasDraftAfter) {
                            tNow->setHasUnsavedDraft(true);
                            finishAttempt(id);
                            return;
                        }
                        if (SleepScheduler::evaluateAwakeReason(tNow->toSleepState(false, false, false)) != AwakeReason::None) {
                            finishAttempt(id);
                            return;
                        }
                        sleepTabNow(id, jpeg);
                        finishAttempt(id);
                    });
            });
        });
}

void TabManager::sleepTabNow(uint64_t id, const std::vector<uint8_t>& coverJpeg) {
    Tab* tab = findTab(id);
    if (!tab) return;
    std::shared_ptr<KeptPicture> cover;
    if (!coverJpeg.empty()) {
        cover = std::make_shared<KeptPicture>(coverJpeg, tab->isPrivate());
    }
    if (auto* host = hostFor(id)) {
        for (uint32_t pid : host->rendererProcessPids()) {
            watchdog_.watch(pid, false);
        }
    }
    detachHost(id);
    tab->markSleep(std::move(cover));
    if (playerSink_.onNavigatedOrRested) playerSink_.onNavigatedOrRested(id);
    notifyTabUpdated(*tab);
}

void TabManager::startNextSleep() {
    if (sleepSeqTabId_ != 0) {
        return;
    }
    while (!sleepQueue_.empty()) {
        const uint64_t nextId = sleepQueue_.front();
        sleepQueue_.erase(sleepQueue_.begin());
        if (findTab(nextId) && hostFor(nextId) && nextId != activeTabId_) {
            beginSleepTab(nextId);
            if (sleepSeqTabId_ != 0) {
                return;
            }
        }
    }
}

void TabManager::updateScrollbarsPref(bool fade) {
    WebViewScriptRegistry::Options opts;
    opts.fadeScrollbars = fade;
    opts.backspaceNav = prefs_.backspaceGoesBack();
    const auto scripts = WebViewScriptRegistry::buildDefaultScripts(opts);
    const auto liveJs = WebViewScriptRegistry::scrollbarsScript(fade);
    for (auto& [_, host] : hosts_) {
        if (host) {
            host->updateDocumentScripts(scripts);
            host->executeScript(liveJs);
        }
    }
}

void TabManager::tick(Clock::time_point now, std::optional<MemoryPressure> pressureOverride) {
    loadTurns_.tick(now, [this](uint64_t tid) { return tid == activeTabId_; });

    for (const auto& t : tabs_) {
        if (t && t->dnsRetry().isPending()) {
            t->dnsRetry().tick(now, t->id() == activeTabId_, t->failedUrl(),
                               [this](uint64_t tid) { reload(tid, true); });
        }
    }

    // 4s wake cover failsafe (`Tab.swift:2181`)
    for (auto it = coverFailsafeDeadlines_.begin(); it != coverFailsafeDeadlines_.end();) {
        if (now >= it->second) {
            const uint64_t tid = it->first;
            it = coverFailsafeDeadlines_.erase(it);
            clearTabCover(tid);
        } else {
            ++it;
        }
    }

    // 3s per-tab sleep capture timeout (`Sleep.swift:125-145`)
    if (sleepSeqTabId_ != 0 && now >= sleepSeqDeadline_) {
        const uint64_t stuckId = sleepSeqTabId_;
        sleepInFlight_.erase(stuckId);
        sleepSeqTabId_ = 0;
        startNextSleep();
    }

    // 1.5s post-wake loadAndVerify check (`Tab.swift:2030`)
    for (auto it = wakeVerifyDeadlines_.begin(); it != wakeVerifyDeadlines_.end();) {
        if (now >= it->second) {
            const uint64_t tid = it->first;
            it = wakeVerifyDeadlines_.erase(it);
            if (Tab* t = findTab(tid); t && !t->isBlank() && !t->isPainted() && !t->isLoading() && !t->failureMessage()) {
                t->setStale(true);
                if (tid == activeTabId_) {
                    reload(tid);
                }
            }
        } else {
            ++it;
        }
    }

    // Collect shared renderer PIDs for live tabs before ProcessWatchdog sweep
    std::unordered_set<uint32_t> activePids;
    for (const auto& [_, host] : hosts_) {
        for (uint32_t pid : host->rendererProcessPids()) {
            activePids.insert(pid);
        }
    }
    watchdog_.tick([&](uint32_t pid) { return activePids.contains(pid); }, now);

    if (!prefs_.sleepsTabs()) {
        return;
    }

    const MemoryPressure pressure = pressureOverride.value_or(SleepScheduler::querySystemMemoryPressure());
    const bool savingPower = motion::querySystemPolicy(false, prefs_.lightMotion()).light;
    const auto sleepOverride = prefs_.store().getDouble("sleep.after");
    const double baseWait = SleepScheduler::effectiveSleepAfter(prefs_.sleepPace(), savingPower, sleepOverride);
    const double effWait = SleepScheduler::waitForPressure(baseWait, pressure);
    const double pollSec = SleepScheduler::pollIntervalSeconds(effWait);

    if (lastSleepSweep_.time_since_epoch().count() == 0 ||
        std::chrono::duration<double>(now - lastSleepSweep_).count() >= pollSec) {
        lastSleepSweep_ = now;
        sweepSleepCandidates(steadyNowSeconds(now), pressure);
    }
}

void TabManager::sweepSleepCandidates(double nowSeconds, MemoryPressure pressure) {
    const bool savingPower = motion::querySystemPolicy(false, prefs_.lightMotion()).light;
    const auto sleepOverride = prefs_.store().getDouble("sleep.after");
    const double baseWait = SleepScheduler::effectiveSleepAfter(prefs_.sleepPace(), savingPower, sleepOverride);
    const double waitSec = SleepScheduler::waitForPressure(baseWait, pressure);

    // Check active call-hold exemption or opener retention (`Stage.swift:361-371`)
    uint64_t activeOpener = 0;
    if (const Tab* act = activeTab()) {
        activeOpener = act->openerTabId();
    }

    std::vector<SleepTabState> states;
    states.reserve(tabs_.size());
    for (const auto& t : tabs_) {
        if (!t) continue;
        t->setKeptAwake(isHostKeptAwake(t->url()));
        const bool visible = (t->id() == activeTabId_);
        const bool isOpenerOfVisible = (activeOpener != 0 && t->id() == activeOpener);
        states.push_back(t->toSleepState(visible, false, false, isOpenerOfVisible, false));
    }

    const auto picked = SleepScheduler::selectTabsToSleep(states, nowSeconds, waitSec);
    if (!hwnd_) {
        for (uint64_t tid : picked) {
            sleepTabNow(tid);
        }
        return;
    }
    for (uint64_t tid : picked) {
        if (tid != sleepSeqTabId_ && !sleepInFlight_[tid] &&
            std::find(sleepQueue_.begin(), sleepQueue_.end(), tid) == sleepQueue_.end()) {
            sleepQueue_.push_back(tid);
        }
    }
    startNextSleep();
}

void TabManager::notifyTabUpdated(const Tab& tab) {
    if (callbacks_.onTabUpdated) {
        callbacks_.onTabUpdated(tab);
    }
    if (tab.id() == activeTabId_ && callbacks_.onActiveTabChanged) {
        callbacks_.onActiveTabChanged(findTab(activeTabId_));
    }
}

Tab* TabManager::activeTab() noexcept {
    return findTab(activeTabId_);
}

const Tab* TabManager::activeTab() const noexcept {
    return findTab(activeTabId_);
}

Tab* TabManager::findTab(uint64_t id) noexcept {
    for (const auto& t : tabs_) {
        if (t && t->id() == id) return t.get();
    }
    return nullptr;
}

const Tab* TabManager::findTabByChromeId(std::string_view chromeId) const noexcept {
    for (const auto& t : tabs_) {
        if (t && t->chromeId() == chromeId) return t.get();
    }
    return nullptr;
}

Tab* TabManager::findTabByChromeId(std::string_view chromeId) noexcept {
    for (const auto& t : tabs_) {
        if (t && t->chromeId() == chromeId) return t.get();
    }
    return nullptr;
}

bool TabManager::isTabOnScreen(uint64_t id) const noexcept {
    return id != 0 && id == activeTabId_;
}

bool TabManager::restTab(uint64_t id, std::optional<std::string> atHomeUrl) {
    Tab* tab = findTab(id);
    if (!tab) return false;
    // Do not mark a blank tab without a home URL asleep (`Tab.rest` in Tab.swift:1816).
    if (tab->url().empty() && (!atHomeUrl.has_value() || atHomeUrl->empty())) {
        return false;
    }
    if (const auto* host = hostFor(id)) {
        for (uint32_t pid : host->rendererProcessPids()) {
            watchdog_.watch(pid, false);
        }
    }
    detachHost(id);
    loadTurns_.cancel(id, [this](uint64_t tid) { return tid == activeTabId_; });
    wakeVerifyDeadlines_.erase(id);
    coverFailsafeDeadlines_.erase(id);
    sleepInFlight_.erase(id);
    sleepQueue_.erase(std::remove(sleepQueue_.begin(), sleepQueue_.end(), id), sleepQueue_.end());
    if (sleepSeqTabId_ == id) sleepSeqTabId_ = 0;
    tab->rest(std::move(atHomeUrl));
    if (playerSink_.onNavigatedOrRested) playerSink_.onNavigatedOrRested(id);
    notifyTabUpdated(*tab);
    return true;
}

bool TabManager::removeTabRow(uint64_t id, bool notifyEmpty) {
    const auto idxOpt = indexOf(id);
    if (!idxOpt.has_value()) return false;
    const size_t idx = *idxOpt;
    if (const auto* host = hostFor(id)) {
        for (uint32_t pid : host->rendererProcessPids()) {
            watchdog_.watch(pid, false);
        }
    }
    detachHost(id);
    loadTurns_.cancel(id, [this](uint64_t tid) { return tid == activeTabId_; });
    wakeVerifyDeadlines_.erase(id);
    coverFailsafeDeadlines_.erase(id);
    sleepInFlight_.erase(id);
    sleepQueue_.erase(std::remove(sleepQueue_.begin(), sleepQueue_.end(), id), sleepQueue_.end());
    if (sleepSeqTabId_ == id) sleepSeqTabId_ = 0;

    const bool closingPrivate = tabs_[idx]->isPrivate();
    if (activeTabId_ == id) activeTabId_ = 0;
    const std::string closedChromeId = tabs_[idx]->chromeId();
    tabs_.erase(tabs_.begin() + static_cast<ptrdiff_t>(idx));
    mruHistory_.erase(std::remove(mruHistory_.begin(), mruHistory_.end(), id), mruHistory_.end());
    if (chromeSink_.onTabRemoved) chromeSink_.onTabRemoved(closedChromeId);
    if (playerSink_.onNavigatedOrRested) playerSink_.onNavigatedOrRested(id);

    if (closingPrivate && favicons_) {
        const bool anyPrivateLeft = std::any_of(tabs_.begin(), tabs_.end(),
                                                [](const auto& t) { return t && t->isPrivate(); });
        if (!anyPrivateLeft) favicons_->forgetShy();
    }

    std::unordered_set<uint64_t> openIds;
    openIds.reserve(tabs_.size());
    for (const auto& t : tabs_) openIds.insert(t->id());
    sleepCache_.pruneClosedTabs(openIds);

    if (tabs_.empty() && notifyEmpty) {
        emitLastTabClosedEmpty();
    }
    return true;
}

uint64_t TabManager::replaceTabWithBlank(size_t index, bool select) {
    if (index >= tabs_.size()) return 0;
    const uint64_t oldId = tabs_[index]->id();
    const bool isPriv = tabs_[index]->isPrivate();
    const bool wasActive = (activeTabId_ == oldId);
    removeTabRow(oldId, false);
    const uint64_t newId = nextTabId_++;
    auto blank = std::make_unique<Tab>(newId, isPriv);
    blank->touch(nowWallSeconds());
    const size_t at = std::min(index, tabs_.size());
    tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(at), std::move(blank));
    if (select || wasActive) {
        selectTab(newId);
    }
    return newId;
}

void TabManager::reorderTabs(const std::vector<uint64_t>& orderedIds) {
    std::unordered_map<uint64_t, std::unique_ptr<Tab>> pool;
    pool.reserve(tabs_.size());
    for (auto& t : tabs_) {
        if (t) pool[t->id()] = std::move(t);
    }
    std::vector<std::unique_ptr<Tab>> next;
    next.reserve(pool.size());
    for (uint64_t id : orderedIds) {
        auto it = pool.find(id);
        if (it != pool.end() && it->second) {
            next.push_back(std::move(it->second));
            pool.erase(it);
        }
    }
    for (auto& [_, rem] : pool) {
        if (rem) next.push_back(std::move(rem));
    }
    tabs_ = std::move(next);
}

bool TabManager::moveTabToIndex(uint64_t id, size_t targetIndex) {
    const auto idxOpt = indexOf(id);
    if (!idxOpt.has_value()) return false;
    const size_t from = *idxOpt;
    const size_t clamped = std::min(targetIndex, tabs_.empty() ? 0 : tabs_.size() - 1);
    if (from == clamped) return false;
    auto item = std::move(tabs_[from]);
    tabs_.erase(tabs_.begin() + static_cast<ptrdiff_t>(from));
    tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(std::min(clamped, tabs_.size())), std::move(item));
    return true;
}

void TabManager::checkUnsavedDraftAsync(uint64_t id, std::function<void(bool hasUnsaved)> cb) {
    const Tab* tab = findTab(id);
    if (!tab) {
        if (cb) cb(false);
        return;
    }
    if (tab->hasUnsavedDraft()) {
        if (cb) cb(true);
        return;
    }
    if (hwnd_) {
        if (WebViewHost* host = hostFor(id); host && host->isReady()) {
            auto life = alive_;
            host->queryAnyFrameTrue(
                utf8ToWide(PageDrafts::queryUnsavedExpression()),
                [this, life, id, cb = std::move(cb)](bool hasDraft) {
                    if (!*life) return;
                    if (Tab* t = findTab(id); t && hasDraft) {
                        t->setHasUnsavedDraft(true);
                    }
                    if (cb) cb(hasDraft);
                });
            return;
        }
    }
    if (cb) cb(false);
}

void TabManager::captureTabPreview(uint64_t id,
                                   std::function<void(std::shared_ptr<KeptPicture>)> cb,
                                   int maxWidthPx) {
    const Tab* tab = findTab(id);
    if (!tab) {
        if (cb) cb(nullptr);
        return;
    }
    // Never wake a sleeping/metadata-only tab just to produce a preview (`Tab.preview` parity).
    if (tab->isAsleep() || !tab->hasWebView() || !hwnd_) {
        auto cached = tab->cachedPreview();
        if (!cached || maxWidthPx <= 0) {
            if (cb) cb(std::move(cached));
            return;
        }
        auto scaled = KeptPicture::scaleJpegWidth(cached->bytes(), maxWidthPx, 0.55f);
        if (cb) cb(std::make_shared<KeptPicture>(scaled, true));
        return;
    }
    if (WebViewHost* host = hostFor(id); host && host->isReady()) {
        auto life = alive_;
        host->capturePreviewJpeg([life, maxWidthPx, cb = std::move(cb)](std::vector<uint8_t> jpeg) {
            if (!*life) return;
            if (jpeg.empty()) {
                if (cb) cb(nullptr);
                return;
            }
            if (maxWidthPx > 0) {
                jpeg = KeptPicture::scaleJpegWidth(jpeg, maxWidthPx, 0.55f);
            }
            // Live previews stay strictly in RAM (`inMemoryOnly = true`, matching `TabSwitcher.swift:316`).
            if (cb) cb(std::make_shared<KeptPicture>(jpeg, true));
        });
        return;
    }
    if (cb) cb(tab->cachedPreview());
}

const Tab* TabManager::findTab(uint64_t id) const noexcept {
    for (const auto& t : tabs_) {
        if (t && t->id() == id) return t.get();
    }
    return nullptr;
}

std::optional<size_t> TabManager::indexOf(uint64_t id) const noexcept {
    for (size_t i = 0; i < tabs_.size(); ++i) {
        if (tabs_[i] && tabs_[i]->id() == id) return i;
    }
    return std::nullopt;
}

WebViewHost* TabManager::hostFor(uint64_t id) noexcept {
    const auto it = hosts_.find(id);
    return (it != hosts_.end()) ? it->second.get() : nullptr;
}

WebViewHost* TabManager::activeHost() noexcept {
    return hostFor(activeTabId_);
}

} // namespace search::engine
