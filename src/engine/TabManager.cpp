#include "engine/TabManager.hpp"

#include "core/PrefsStore.hpp"
#include "engine/DNSRetry.hpp"

#if defined(SEARCH_HAS_NLOHMANN_JSON) && SEARCH_HAS_NLOHMANN_JSON
#include <nlohmann/json.hpp>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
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
      loadTurns_(static_cast<int>(LoadTurns::concurrencyLimit(std::nullopt))) {
    auto life = alive_;
    dnsCoordinator_.startNetworkMonitor(
        [this, life]() {
            if (!*life) return;
            for (const auto& t : tabs_) {
                if (t && t->dnsRetry().isPending()) {
                    t->dnsRetry().onNetworkChanged(
                        t->id() == activeTabId_,
                        t->failedUrl(),
                        [this](uint64_t tid) { reload(tid); });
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
    tab->setPin(opts.pinId, opts.pinTitle);
    tab->setGroupId(opts.groupId);
    tab->touch(nowWallSeconds());
    if (!url.empty() && url != "about:blank") {
        tab->onNavigationStarted(url);
        tab->setLoading(false); // Set URL cleanly; actual load starts on wake
    }

    const size_t idx = insertIndexFor(opts);
    tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(idx), std::move(tab));

    if (opts.select) {
        selectTab(id);
    } else {
        const bool isLazy = opts.lazyOverride.value_or(prefs_.lazyTabs());
        if (!isLazy && !url.empty() && url != "about:blank" && hwnd_) {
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
    tab->setCustomName(opts.customName);
    tab->setPin(opts.pinId, opts.pinTitle);
    tab->setGroupId(opts.groupId);
    if (opts.touchedSeconds > 0.0) {
        tab->touch(opts.touchedSeconds);
    }
    if (!url.empty() && url != "about:blank") {
        tab->onNavigationStarted(url);
        tab->onNavigationCommitted(url);
        tab->setLoading(false);
    }
    if (!title.empty()) {
        tab->onTitleChanged(title);
    }
    // Restored tabs start metadata-only (zero WebViewHost created until focused)
    tabs_.push_back(std::move(tab));
    return id;
}

bool TabManager::selectTab(uint64_t id, Clock::time_point now) {
    Tab* next = findTab(id);
    if (!next) {
        return false;
    }
    if (activeTabId_ == id) {
        if (!next->hasWebView() && !next->isBlank() && hwnd_) {
            wakeTab(id);
        }
        return true;
    }

    const double nowSec = steadyNowSeconds(now);
    if (Tab* prev = activeTab()) {
        prev->touch(nowSec);
        if (auto* prevHost = hostFor(prev->id())) {
            prevHost->setVisible(false);
        }
    }

    activeTabId_ = id;
    next->touch(nowSec);
    mruHistory_.erase(std::remove(mruHistory_.begin(), mruHistory_.end(), id), mruHistory_.end());
    mruHistory_.push_back(id);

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
    sleepInFlight_.erase(id);

    tabs_.erase(tabs_.begin() + static_cast<ptrdiff_t>(idx));
    mruHistory_.erase(std::remove(mruHistory_.begin(), mruHistory_.end(), id), mruHistory_.end());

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

void TabManager::navigate(uint64_t id, std::string_view url) {
    Tab* tab = findTab(id);
    if (!tab) return;
    const std::string normalized = normalizeQuickUrl(url);
    if (normalized.empty()) return;

    tab->onNavigationStarted(normalized);
    tab->dnsRetry().going(normalized, "GET", false);
    tab->touch(nowWallSeconds());

    if (auto* host = hostFor(id)) {
        host->resume();
        host->navigate(utf8ToWide(normalized));
    } else if (hwnd_) {
        wakeTab(id);
    }
    notifyTabUpdated(*tab);
}

void TabManager::reload(uint64_t id) {
    Tab* tab = findTab(id);
    if (!tab) return;
    if (tab->isBlank()) return;
    if (tab->isDead() || !hostFor(id)) {
        tab->beginWake();
        if (hwnd_) wakeTab(id);
        return;
    }
    tab->setFailure(std::nullopt);
    hostFor(id)->reload();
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

bool TabManager::goBack(uint64_t id) {
    Tab* tab = findTab(id);
    if (!tab) return false;
    if (tab->stepInternalBack()) {
        notifyTabUpdated(*tab);
        return true;
    }
    if (auto* host = hostFor(id); host && host->canGoBack()) {
        host->goBack();
        return true;
    }
    if (prefs_.swipeBackCloses() && tab->openerTabId() != 0 && !tab->pinId().has_value()) {
        const uint64_t opener = tab->openerTabId();
        closeTab(id);
        if (findTab(opener)) {
            selectTab(opener);
        }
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
    notifyTabUpdated(*tab);
    return true;
}

void TabManager::exitDomFullScreen(uint64_t id) {
    if (auto* host = hostFor(id)) {
        host->executeScript(L"if (document.fullscreenElement) document.exitFullscreen();");
    }
}

void TabManager::wakeTab(uint64_t id) {
    Tab* tab = findTab(id);
    if (!tab) return;
    tab->beginWake();
    if (tab->isBlank()) return;

    if (auto* existing = hostFor(id)) {
        existing->resume();
        existing->setVisible(id == activeTabId_);
        return;
    }
    if (!hwnd_) {
        return;
    }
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
    cfg.privateIsolationId = tab.isPrivate() ? (tab.openerTabId() != 0 ? tab.openerTabId() : tid) : 0;
    cfg.initialUrl = tab.url().empty() ? L"about:blank" : utf8ToWide(tab.url());
    cfg.zoomFactor = tab.applyRememberedZoom(prefs_.store(), prefs_.pageZoom());
    cfg.muted = tab.isMuted();
    cfg.fadeScrollbars = prefs_.scrollbarsFade();

    WebViewScriptRegistry::Options sOpts;
    sOpts.fadeScrollbars = cfg.fadeScrollbars;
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

void TabManager::detachHost(uint64_t id) {
    auto it = hosts_.find(id);
    if (it != hosts_.end()) {
        it->second->close();
        hosts_.erase(it);
    }
    if (Tab* t = findTab(id)) {
        t->setHasWebView(false);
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
        t->onNavigationStarted(url);
        t->dnsRetry().going(url, "GET", false);
        loadTurns_.notifyLoadingChanged(tabId, true, [this](uint64_t tid) { return tid == activeTabId_; });
        notifyTabUpdated(*t);
    };

    cb.onNavigationCompleted = [this, life, tabId](bool ok, int webErrorStatus, uint64_t) {
        if (!*life) return;
        Tab* t = findTab(tabId);
        if (!t) return;
        t->setLoading(false, ok ? 1.0 : 0.0);
        wakeVerifyDeadlines_.erase(tabId);
        loadTurns_.notifyLoadingChanged(tabId, false, [this](uint64_t tid) { return tid == activeTabId_; });

        if (ok) {
            t->onNavigationCommitted(t->url());
            t->setPainted(true);
            t->clearCover();
            sleepCache_.onCommitted(tabId, t->committedUrl());
            if (auto* h = hostFor(tabId)) {
                const double targetZoom = t->applyRememberedZoom(prefs_.store(), prefs_.pageZoom());
                h->setZoomFactor(targetZoom);
            }
        } else if (webErrorStatus != 14) { // Ignore COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED (14)
            const auto err = DNSRetryPolicy::fromWebView2Status(webErrorStatus);
            if (DNSRetryPolicy::isLookupFailure(err)) {
                const auto msg = t->dnsRetry().failed(
                    t->url(),
                    tabId == activeTabId_,
                    [](std::string_view) { return false; });
                t->setFailure(std::string(msg), t->url());
            } else {
                t->setFailure(std::string(DNSRetryPolicy::messageForError(err)), t->url());
            }
        }
        notifyTabUpdated(*t);
    };

    cb.onTitleChanged = [this, life, tabId](const std::wstring& titleW) {
        if (!*life) return;
        Tab* t = findTab(tabId);
        if (!t) return;
        t->onTitleChanged(wideToUtf8(titleW));
        notifyTabUpdated(*t);
    };

    cb.onSourceChanged = [this, life, tabId](const std::wstring& urlW, bool) {
        if (!*life) return;
        Tab* t = findTab(tabId);
        if (!t) return;
        t->onNavigationCommitted(wideToUtf8(urlW));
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
        notifyTabUpdated(*t);
    };

    cb.onMutedChanged = [this, life, tabId](bool muted) {
        if (!*life) return;
        Tab* t = findTab(tabId);
        if (!t) return;
        t->setMuted(muted);
        notifyTabUpdated(*t);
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
        if (t->recoverFromCrash(reason)) {
            reload(tabId);
        } else {
            notifyTabUpdated(*t);
        }
    };

    cb.onNewWindowRequested = [this, life, tabId](const std::wstring& urlW,
                                                  bool,
                                                  const WebViewHost::WindowFeaturesInfo& wf) -> bool {
        if (!*life) return true;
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
        closeTab(tabId);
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
            } else if (type == "search.middleLink") {
                const std::string linkUrl = msg.value("url", "");
                if (!linkUrl.empty()) {
                    NewTabOptions opts;
                    opts.select = false;
                    opts.openerTabId = tabId;
                    if (const Tab* src = findTab(tabId)) opts.isPrivate = src->isPrivate();
                    newTab(linkUrl, opts);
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

void TabManager::beginSleepTab(uint64_t id) {
    Tab* tab = findTab(id);
    WebViewHost* host = hostFor(id);
    if (!tab || !host || sleepInFlight_[id]) {
        return;
    }
    const bool visible = (id == activeTabId_);
    if (SleepScheduler::evaluateAwakeReason(tab->toSleepState(visible, false, false)) != AwakeReason::None) {
        return;
    }

    sleepInFlight_[id] = true;
    const uint64_t gen = tab->documentGeneration();
    auto life = alive_;

    // Step 1: Verify PageDrafts before capturing preview (`Sleep.swift:247-270`)
    host->executeScript(
        utf8ToWide(PageDrafts::queryUnsavedExpression()),
        [this, life, id, gen](HRESULT, const std::wstring& draftRes) {
            if (!*life) return;
            if (draftRes == L"true") {
                sleepInFlight_.erase(id);
                if (Tab* t = findTab(id)) t->setHasUnsavedDraft(true);
                return;
            }
            WebViewHost* h = hostFor(id);
            Tab* t = findTab(id);
            if (!h || !t || t->documentGeneration() != gen || id == activeTabId_) {
                sleepInFlight_.erase(id);
                return;
            }

            // Step 2: Capture JPEG cover thumbnail before detaching
            h->capturePreviewJpeg([this, life, id, gen](std::vector<uint8_t> jpeg) {
                if (!*life) return;
                sleepInFlight_.erase(id);
                Tab* tNow = findTab(id);
                if (!tNow || tNow->documentGeneration() != gen || id == activeTabId_) {
                    return;
                }
                if (SleepScheduler::evaluateAwakeReason(tNow->toSleepState(false, false, false)) != AwakeReason::None) {
                    return;
                }
                sleepTabNow(id, jpeg);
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
        host->trySuspend();
    }
    detachHost(id);
    tab->markSleep(std::move(cover));
    notifyTabUpdated(*tab);
}

void TabManager::updateScrollbarsPref(bool fade) {
    WebViewScriptRegistry::Options opts;
    opts.fadeScrollbars = fade;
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
            t->dnsRetry().tick(now, t->id() == activeTabId_, t->failedUrl(), [this](uint64_t tid) { reload(tid); });
        }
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
    const bool savingPower = prefs_.lightMotion() && !FrameRatePolicy::isOnAcPower();
    const double baseWait = SleepScheduler::effectiveSleepAfter(prefs_.sleepPace(), savingPower);
    const double effWait = SleepScheduler::waitForPressure(baseWait, pressure);
    const double pollSec = SleepScheduler::pollIntervalSeconds(effWait);

    if (lastSleepSweep_.time_since_epoch().count() == 0 ||
        std::chrono::duration<double>(now - lastSleepSweep_).count() >= pollSec ||
        pressure != MemoryPressure::None) {
        lastSleepSweep_ = now;
        sweepSleepCandidates(steadyNowSeconds(now), pressure);
    }
}

void TabManager::sweepSleepCandidates(double nowSeconds, MemoryPressure pressure) {
    const bool savingPower = prefs_.lightMotion() && !FrameRatePolicy::isOnAcPower();
    const double baseWait = SleepScheduler::effectiveSleepAfter(prefs_.sleepPace(), savingPower);
    const double waitSec = SleepScheduler::waitForPressure(baseWait, pressure);

    // Check active call-hold exemption or opener retention (`Stage.swift:361-371`)
    uint64_t activeOpener = 0;
    if (const Tab* act = activeTab()) {
        activeOpener = act->openerTabId();
    }

    for (const auto& t : tabs_) {
        if (!t) continue;
        const bool visible = (t->id() == activeTabId_);
        const bool isOpenerOfVisible = (activeOpener != 0 && t->id() == activeOpener);
        const SleepTabState st = t->toSleepState(visible, false, false, isOpenerOfVisible, false);
        if (SleepScheduler::evaluateAwakeReason(st) != AwakeReason::None) {
            continue;
        }
        if ((nowSeconds - t->touchedSeconds()) >= waitSec) {
            if (hwnd_) {
                beginSleepTab(t->id());
            } else {
                sleepTabNow(t->id());
            }
        }
    }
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
