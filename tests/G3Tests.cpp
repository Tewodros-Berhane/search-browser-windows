#include "core/Preferences.hpp"
#include "core/PrefsStore.hpp"
#include "engine/DNSRetry.hpp"
#include "engine/LoadTurns.hpp"
#include "engine/ProcessWatchdog.hpp"
#include "engine/SleepScheduler.hpp"
#include "engine/Tab.hpp"
#include "engine/TabManager.hpp"
#include "engine/WebViewHost.hpp"
#include "ui/PageStage.hpp"
#include "ui/WindowTitle.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <vector>

#define CHECK(expr)                                                              \
    do {                                                                         \
        if (!(expr)) {                                                           \
            std::cerr << "CHECK failed at " << __FILE__ << ":" << __LINE__      \
                      << ": " << #expr << "\n";                                  \
            return 1;                                                            \
        }                                                                        \
    } while (false)

int main() {
    using namespace search::engine;

    // -----------------------------------------------------------------------
    // G3.1: LoadTurns & DNSRetry
    // -----------------------------------------------------------------------
    {
        // LoadTurns concurrency clamping
        CHECK(LoadTurns::concurrencyLimit(std::nullopt) >= 2 && LoadTurns::concurrencyLimit(std::nullopt) <= 8);
        CHECK(LoadTurns::concurrencyLimit(3) == 3);

        LoadTurns turns(2);
        auto now = LoadTurns::Clock::now();
        std::vector<uint64_t> started;

        // Visible tab bypasses limit immediately without holding a background slot
        turns.start(100, true, [&]() { started.push_back(100); return true; }, nullptr, now);
        CHECK(started.size() == 1 && started[0] == 100);
        CHECK(turns.loadingCount() == 0);

        // Background tabs queue past cap (2)
        turns.start(1, false, [&]() { started.push_back(1); return true; }, nullptr, now);
        turns.start(2, false, [&]() { started.push_back(2); return true; }, nullptr, now);
        turns.start(3, false, [&]() { started.push_back(3); return true; }, nullptr, now);
        turns.start(4, false, [&]() { started.push_back(4); return true; }, nullptr, now);
        CHECK(turns.loadingCount() == 2);
        CHECK(turns.waitingCount() == 2);
        CHECK(turns.isLoading(1) && turns.isLoading(2));
        CHECK(turns.isWaiting(3) && turns.isWaiting(4));

        // Tab 3 coming into sight loads immediately without waiting for slot
        turns.shown(3, nullptr, now);
        CHECK(started.back() == 3);
        CHECK(!turns.isWaiting(3));
        CHECK(turns.waitingCount() == 1);

        // Completing tab 1 promotes queued tab 4
        turns.notifyLoadingChanged(1, true, nullptr, now);
        turns.notifyLoadingChanged(1, false, nullptr, now);
        CHECK(!turns.isLoading(1));
        CHECK(turns.isLoading(4));
        CHECK(turns.waitingCount() == 0);

        // Start tab 4 before 2s stall deadline; unstarted tab 2 still times out at 2.1s
        turns.notifyLoadingChanged(4, true, nullptr, now);
        CHECK(turns.isLoading(2));
        turns.tick(now + std::chrono::milliseconds(2100));
        CHECK(!turns.isLoading(2));
        CHECK(turns.isLoading(4));

        // Active tab 4 (started=true) stays past 5s, drops at 20.0s max turn timeout
        turns.tick(now + std::chrono::milliseconds(5000));
        CHECK(turns.isLoading(4));
        turns.tick(now + std::chrono::milliseconds(20100));
        CHECK(!turns.isLoading(4));
    }

    {
        // DNSRetryPolicy matrix
        CHECK(DNSRetryPolicy::delays.size() == 3);
        CHECK(*DNSRetryPolicy::delayAfter(0) == 1.0);
        CHECK(*DNSRetryPolicy::delayAfter(1) == 3.0);
        CHECK(*DNSRetryPolicy::delayAfter(2) == 8.0);
        CHECK(!DNSRetryPolicy::delayAfter(3).has_value());

        CHECK(DNSRetryPolicy::isLookupFailure(DNSRetryPolicy::fromWebView2Status(13))); // HOST_NAME_NOT_RESOLVED
        CHECK(!DNSRetryPolicy::isLookupFailure(DNSRetryPolicy::fromWebView2Status(16))); // UNEXPECTED_ERROR
        CHECK(DNSRetryPolicy::fromWebView2Status(11) == LookupError::Disconnected);
        CHECK(DNSRetryPolicy::fromWebView2Status(12) == LookupError::CannotConnect);
        CHECK(DNSRetryPolicy::fromWebView2Status(2) == LookupError::UntrustedCert);
        CHECK(!DNSRetryPolicy::isLookupFailure(LookupError::Disconnected));
        CHECK(DNSRetryPolicy::messageForError(LookupError::Disconnected) == "No connection.");
        CHECK(DNSRetryPolicy::messageForError(LookupError::CannotConnect) == "The site refused the connection.");
        CHECK(DNSRetryPolicy::messageForError(LookupError::UntrustedCert) == "The connection isn't secure.");
        CHECK(!DNSRetryPolicy::isLookupFailure(DNSRetryPolicy::fromWebView2Status(0)));

        CHECK(DNSRetryPolicy::mayRetry("https://example.com/a", "GET", false, false, false));
        CHECK(DNSRetryPolicy::mayRetry("http://sub.example.org", "HEAD", false, false, false));
        CHECK(!DNSRetryPolicy::mayRetry("file:///C:/test.html", "GET", false, false, false));
        CHECK(!DNSRetryPolicy::mayRetry("http://intranet/page", "GET", false, false, false)); // single label
        CHECK(!DNSRetryPolicy::mayRetry("https://example.com/submit", "POST", false, false, false));
        CHECK(!DNSRetryPolicy::mayRetry("https://example.com/search", "GET", true, false, false)); // form
        CHECK(!DNSRetryPolicy::mayRetry("https://gogle.cmo/", "GET", false, true, false)); // unknown typo
        CHECK(DNSRetryPolicy::mayRetry("https://google.com/", "GET", false, true, true));  // known host

        // DNSRetry backoff, sight queue & network restoration
        DNSRetry retry(42);
        auto t = DNSRetry::Clock::now();
        int reloads = 0;
        const auto doReload = [&](uint64_t id) {
            if (id == 42) ++reloads;
        };

        const std::string target = "https://example.com/docs";
        retry.going(target, "GET", false);

        // Offscreen failure waits for sight
        CHECK(retry.failed(target, false, nullptr, t) == DNSRetryPolicy::tryingMessage);
        CHECK(retry.waitingForSight());
        CHECK(!retry.tick(t + std::chrono::seconds(5), false, target, doReload) || reloads == 0);
        CHECK(reloads == 0);

        // Bringing tab into sight triggers try 1 immediately
        CHECK(retry.onShown(target, doReload));
        CHECK(reloads == 1);
        CHECK(retry.done() == 1);

        // Try 2 (in sight -> 3s delay), preempted early by network change
        CHECK(retry.failed(target, true, nullptr, t) == DNSRetryPolicy::tryingMessage);
        CHECK(*retry.nextWaitSeconds() == 3.0);
        CHECK(retry.onNetworkChanged(true, target, doReload));
        CHECK(reloads == 2);
        CHECK(retry.done() == 2);

        // Try 3 (in sight -> 8s delay fires on tick)
        CHECK(retry.failed(target, true, nullptr, t) == DNSRetryPolicy::tryingMessage);
        CHECK(*retry.nextWaitSeconds() == 8.0);
        retry.tick(t + std::chrono::seconds(9), true, target, doReload);
        CHECK(reloads == 3);
        CHECK(retry.done() == 3);

        // Exhausted after 3 tries -> gives up cleanly
        CHECK(retry.failed(target, true, nullptr, t) == DNSRetryPolicy::gaveUpMessage);
        CHECK(!retry.isPending());

        // Test failure injection counter
        DNSRetry::clearTestFailures();
        DNSRetry::setTestFailures("Example.COM", 2);
        CHECK(DNSRetry::consumeFailureForTest("https://example.com/foo", true));
        CHECK(DNSRetry::consumeFailureForTest("https://example.com/foo", true));
        CHECK(!DNSRetry::consumeFailureForTest("https://example.com/foo", true));
    }

    // -----------------------------------------------------------------------
    // G3.2: SleepScheduler, KeptPicture/Session/Place, PageDrafts & Watchdog
    // -----------------------------------------------------------------------
    {
        using search::models::SleepPace;

        // SleepPace, Battery Saver cap (10m) and memory-pressure scaling
        CHECK(SleepScheduler::effectiveSleepAfter(SleepPace::Later, false) == 7200.0);
        CHECK(SleepScheduler::effectiveSleepAfter(SleepPace::Normal, false) == 1800.0);
        CHECK(SleepScheduler::effectiveSleepAfter(SleepPace::Later, true) == 600.0);
        CHECK(SleepScheduler::effectiveSleepAfter(SleepPace::Normal, true, 45.0) == 45.0);
        CHECK(SleepScheduler::pollIntervalSeconds(1800.0) == 60.0);
        CHECK(SleepScheduler::pollIntervalSeconds(8.0) == 5.0);
        CHECK(SleepScheduler::waitForPressure(1800.0, MemoryPressure::None) == 1800.0);
        CHECK(SleepScheduler::waitForPressure(1800.0, MemoryPressure::Warning) == 300.0);
        CHECK(SleepScheduler::waitForPressure(1800.0, MemoryPressure::Critical) == 0.0);

        // Exemptions & oldest-first sorting
        SleepTabState t1{1, 100.0};
        t1.hasWebView = true;
        SleepTabState t2{2, 50.0};
        t2.hasWebView = true;
        SleepTabState vis{3, 10.0};
        vis.hasWebView = true;
        vis.visible = true;
        SleepTabState audio{4, 10.0};
        audio.hasWebView = true;
        audio.playingAudio = true;
        SleepTabState draft{5, 10.0};
        draft.hasWebView = true;
        draft.hasUnsavedDraft = true;
        SleepTabState pin{6, 10.0};
        pin.hasWebView = true;
        pin.pinned = true;
        SleepTabState parkedPin{7, 10.0};
        parkedPin.hasWebView = true;
        parkedPin.pinned = true;
        parkedPin.inParkedSpace = true;

        CHECK(SleepScheduler::evaluateAwakeReason(vis) == AwakeReason::OnScreen);
        CHECK(SleepScheduler::evaluateAwakeReason(audio) == AwakeReason::PlayingAudio);
        CHECK(SleepScheduler::evaluateAwakeReason(draft) == AwakeReason::HoldingDraft);
        CHECK(SleepScheduler::evaluateAwakeReason(pin) == AwakeReason::Pinned);
        CHECK(SleepScheduler::evaluateAwakeReason(parkedPin) == AwakeReason::None);

        const auto picked = SleepScheduler::selectTabsToSleep(
            {t1, t2, vis, audio, draft, pin, parkedPin}, 2000.0, 1800.0);
        CHECK(picked.size() == 3);
        CHECK(picked[0] == 7); // touched = 10.0
        CHECK(picked[1] == 2); // touched = 50.0
        CHECK(picked[2] == 1); // touched = 100.0

        // KeptPicture: regular writes temp JPEG (deleted on destruction), private stays in memory only
        const auto picDir = std::filesystem::temp_directory_path() / L"search_g3_pic_test";
        KeptPicture::resetFolderForLaunch(picDir);
        std::filesystem::path writtenPath;
        {
            const std::vector<uint8_t> jpeg{0xFF, 0xD8, 0xFF, 0xD9};
            KeptPicture diskPic(jpeg, false, picDir);
            CHECK(diskPic.isOnDisk());
            writtenPath = diskPic.diskPath();
            CHECK(std::filesystem::exists(writtenPath));
            CHECK(diskPic.bytes() == jpeg);

            KeptPicture memPic(jpeg, true, picDir);
            CHECK(!memPic.isOnDisk());
            CHECK(memPic.bytes() == jpeg);
        }
        CHECK(!std::filesystem::exists(writtenPath));
        std::error_code ec;
        std::filesystem::remove_all(picDir, ec);

        // KeptSession (512 KB cap, private omitted) & KeptPlace (16 KB cap) & PageDrafts scripts
        SleepStateCache cache;
        CHECK(!cache.storeSession(1, true, R"(["https://a.com",[["k","v"]]])"));
        CHECK(cache.storeSession(1, false, R"(["https://a.com",[["k","v"]]])"));
        std::string tooBig(SleepStateCache::maxSessionBytes + 10, 'x');
        CHECK(!cache.storeSession(2, false, tooBig));
        CHECK(cache.sessionRestoreScript(1).has_value());

        CHECK(cache.storePlace(1, R"(["https://a.com/doc","#app","",120,0])"));
        std::string tooBigPlace(SleepStateCache::maxPlaceBytes + 10, 'y');
        CHECK(!cache.storePlace(2, tooBigPlace));
        CHECK(cache.placeRestoreScript(1).has_value());

        // Blank commit leaves restored state intact; real commit clears it
        CHECK(!cache.onCommitted(1, "about:blank"));
        CHECK(cache.hasSession(1));
        CHECK(cache.onCommitted(1, "https://a.com/doc"));
        CHECK(!cache.hasSession(1) && !cache.hasPlace(1));
        CHECK(!PageDrafts::script().empty());
        CHECK(PageDrafts::queryUnsavedExpression().find("__officeDrafts") != std::string_view::npos);

        // ProcessWatchdog pure CPU threshold logic (80% of 1 core over 10s)
        constexpr uint64_t tenSec100Ns = 100'000'000ULL;
        CHECK(ProcessWatchdog::isRunaway(0, static_cast<uint64_t>(tenSec100Ns * 0.85), 10.0, true, false, false));
        CHECK(!ProcessWatchdog::isRunaway(0, static_cast<uint64_t>(tenSec100Ns * 0.50), 10.0, true, false, false));
        CHECK(!ProcessWatchdog::isRunaway(0, static_cast<uint64_t>(tenSec100Ns * 0.90), 10.0, true, true, false));   // shared
        CHECK(!ProcessWatchdog::isRunaway(0, static_cast<uint64_t>(tenSec100Ns * 0.90), 10.0, false, false, false)); // PID reused
        CHECK(!ProcessWatchdog::isRunaway(0, static_cast<uint64_t>(tenSec100Ns * 0.90), 10.0, true, false, true));   // extension
    }

    // -----------------------------------------------------------------------
    // G3.3: Tab Metadata, Zoom/Autoplay Persistence & Crash Loop Protection
    // -----------------------------------------------------------------------
    {
        const auto tmpDir = std::filesystem::temp_directory_path() / L"search_g3_tab_test";
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);
        std::filesystem::create_directories(tmpDir, ec);
        search::core::PrefsStore store(tmpDir / L"prefs.json");

        Tab lazy(10, false);
        CHECK(!lazy.hasWebView());
        CHECK(lazy.isBlank());
        CHECK(lazy.label() == "New Tab");

        lazy.onNavigationStarted("https://www.example.com/docs");
        CHECK(lazy.label() == "example.com");
        lazy.onTitleChanged("Docs Home");
        CHECK(lazy.label() == "Docs Home");
        lazy.setCustomName("My Docs");
        CHECK(lazy.label() == "My Docs");

        // Zoom bounds & per-host persistence (removes key near defaultZoom)
        CHECK(Tab::clampZoom(0.1, false) == 0.4);
        CHECK(Tab::clampZoom(5.0, false) == 3.0);
        CHECK(Tab::clampZoom(5.0, true) == 5.0);
        CHECK(Tab::clampZoom(7.0, true) == 6.0);
        CHECK(lazy.setZoom(1.5, &store, 1.0));
        CHECK(store.getDouble("zoom.www.example.com") == std::optional<double>(1.5));
        CHECK(lazy.resetZoom(&store, 1.0));
        CHECK(!store.contains("zoom.www.example.com"));

        // Private tabs never write per-site zoom or autoplay keys
        Tab priv(11, true);
        priv.onNavigationStarted("https://secret.example.org/");
        CHECK(priv.setZoom(1.5, &store, 1.0));
        CHECK(!store.contains("zoom.secret.example.org"));

        // Autoplay policy: explicit host allow wins, then global media.click uses AllowWithoutSound until click
        AutoplayPolicy::setAllowed(store, "video.example.com", true);
        CHECK(AutoplayPolicy::resolve(store, false, false, "video.example.com") == AutoplayDecision::Allow);
        CHECK(AutoplayPolicy::resolve(store, false, true, "video.example.com") == AutoplayDecision::Default);
        CHECK(AutoplayPolicy::resolve(store, true, false, "other.example.com", false) == AutoplayDecision::AllowWithoutSound);
        CHECK(AutoplayPolicy::resolve(store, true, false, "other.example.com", true) == AutoplayDecision::Allow);
        CHECK(AutoplayPolicy::resolve(store, true, false, "video.example.com") == AutoplayDecision::Allow);

        // Pin label only uses pinTitle while asleep at pin home; awake shows live page title
        Tab pinned(12, false);
        pinned.setPin("pin-1", "Mail", "https://mail.example.com/");
        pinned.onNavigationStarted("https://mail.example.com/");
        pinned.markSleep(nullptr);
        CHECK(pinned.label() == "Mail");
        pinned.beginWake();
        pinned.onNavigationStarted("https://mail.example.com/inbox");
        pinned.onTitleChanged("Inbox (4)");
        CHECK(pinned.label() == "Inbox (4)");
        pinned.markSleep(nullptr);
        CHECK(pinned.label() == "Inbox (4)"); // navigated away from pin home -> uses page title

        // Draft flag resets cleanly on commit; reading progress rounds to 0.01
        lazy.setHasUnsavedDraft(true);
        lazy.onNavigationCommitted("https://www.example.com/next");
        CHECK(!lazy.toSleepState(false, false, false).hasUnsavedDraft);
        lazy.setReadingProgress(0.4567);
        CHECK(lazy.readingProgress() == 0.46);

        // Internal pages trail + behind navigation
        lazy.showInternalPage({"history", "History", "search://history"});
        lazy.showInternalPage({"bookmarks", "Bookmarks", "search://bookmarks"});
        CHECK(lazy.canGoBack());
        CHECK(!lazy.canGoForward());
        CHECK(lazy.stepInternalBack());
        CHECK(lazy.internalPage()->kind == "history");
        CHECK(lazy.canGoForward());
        CHECK(lazy.stepInternalForward());
        CHECK(lazy.internalPage()->kind == "bookmarks");
        lazy.onNavigationStarted("https://www.example.com/opened-from-bookmarks");
        CHECK(!lazy.internalPage().has_value());
        CHECK(lazy.behindInternalPage().has_value());
        CHECK(lazy.canGoBack());

        // Crash loop protection: <= 2 recoveries in 60s allowed; 3rd trips gaveUp -> dead
        lazy.onNavigationCommitted("https://heavy.example.com/");
        auto t0 = CrashCount::Clock::now();
        CHECK(lazy.recoverFromCrash(PageEndReason::MemoryLimit, t0));
        CHECK(lazy.recoverFromCrash(PageEndReason::MemoryLimit, t0 + std::chrono::seconds(5)));
        CHECK(!lazy.recoverFromCrash(PageEndReason::MemoryLimit, t0 + std::chrono::seconds(10)));
        CHECK(lazy.isDead());
        CHECK(lazy.failureMessage() == std::optional<std::string>("This page kept running out of memory."));

        std::filesystem::remove_all(tmpDir, ec);
    }

    // -----------------------------------------------------------------------
    // G3.4: FrameRatePolicy, WebViewScriptRegistry & WebViewHost Runtime
    // -----------------------------------------------------------------------
    {
        CHECK(FrameRatePolicy::shouldAllowFastFrames(FrameRateMode::Always, false));
        CHECK(!FrameRatePolicy::shouldAllowFastFrames(FrameRateMode::Never, true));
        CHECK(FrameRatePolicy::shouldAllowFastFrames(FrameRateMode::OnPower, true));
        CHECK(!FrameRatePolicy::shouldAllowFastFrames(FrameRateMode::OnPower, false));
        CHECK(FrameRatePolicy::parseMode("onPower") == FrameRateMode::OnPower);
        CHECK(FrameRatePolicy::toString(FrameRateMode::Always) == "always");

        // Built-in document-start scripts + WebView2 postMessage bridge
        WebViewScriptRegistry::Options opts;
        opts.fadeScrollbars = true;
        opts.sessionRestoreScript = R"((() => { sessionStorage.setItem('a','b'); })();)";
        auto scripts = WebViewScriptRegistry::buildDefaultScripts(opts);
        CHECK(scripts.size() == 8);
        CHECK(scripts[0].id == "frame_zoom");
        CHECK(scripts[0].source.find(L"getBoundingClientRect().width") != std::wstring::npos);
        CHECK(scripts[1].id == "kept_scroll");
        CHECK(scripts[1].source.find(L"scrollRestoration !== 'manual'") != std::wstring::npos);
        CHECK(scripts[2].id == "swipe_edge");
        CHECK(scripts[2].source.find(L"chrome?.webview?.postMessage") != std::wstring::npos);
        CHECK(scripts[2].source.find(L"overscrollBehaviorY") != std::wstring::npos);
        CHECK(scripts[3].id == "scroll_relay");
        CHECK(scripts[4].id == "middle_relay");
        CHECK(scripts[5].id == "page_drafts");
        CHECK(scripts[6].id == "scrollbars");
        CHECK(scripts[6].source.find(L"::-webkit-scrollbar") != std::wstring::npos);
        CHECK(scripts[7].id == "sleep_session");

        // Incremental script diffing when scrollbars/sleep scripts change
        opts.fadeScrollbars = false;
        opts.sessionRestoreScript.clear();
        auto desired = WebViewScriptRegistry::buildDefaultScripts(opts);
        auto diff = WebViewScriptRegistry::diffScripts(scripts, desired);
        CHECK(diff.removeIds.size() == 2); // scrollbars changed + sleep_session removed
        CHECK(diff.addScripts.size() == 1); // scrollbars removal script added

        // Process failure mapping
        CHECK(WebViewHost::mapProcessFailed(1, 5) == PageEndReason::MemoryLimit);
        CHECK(WebViewHost::mapProcessFailed(2, 1) == PageEndReason::CpuLimit);
        CHECK(WebViewHost::mapProcessFailed(1, 3) == PageEndReason::Crash);

        // Private isolation profile name check
        WebViewHost::Config privCfg;
        privCfg.isPrivate = true;
        privCfg.privateIsolationId = 77;
        CHECK(WebViewHost::resolveProfileName(privCfg) == L"Private-77");

        // Pre-init WebViewHost queued state remains safe without a live HWND
        WebViewHost host;
        CHECK(!host.isReady());
        CHECK(host.browserProcessId() == 0);
        CHECK(host.rendererProcessPids().empty());
        CHECK(!host.sendMouseMessage(WM_MOUSEMOVE, 0, 0, nullptr));
        host.setZoomFactor(1.75);
        CHECK(host.zoomFactor() == 1.75);
        host.setMuted(true);
        CHECK(host.isMuted());
        host.setVisible(true);
        CHECK(host.isVisible());
        RECT r{10, 20, 810, 620};
        host.setBounds(r);
        CHECK(host.boundsPx().right == 810 && host.boundsPx().bottom == 620);
        host.updateDocumentScripts(desired);
        CHECK(host.documentScripts().size() == 7);
        host.close();
        CHECK(!host.isReady());
    }

    // -----------------------------------------------------------------------
    // G3.5: TabManager & PageStage (50-tab lazy restore, sleep/wake cover, call-hold, WindowTitle privacy)
    // -----------------------------------------------------------------------
    {
        const auto tmDir = std::filesystem::temp_directory_path() / L"search_g3_tab_manager_test";
        std::error_code ec;
        std::filesystem::remove_all(tmDir, ec);
        std::filesystem::create_directories(tmDir, ec);
        search::core::PrefsStore tmStore(tmDir / L"prefs.json");
        search::core::Preferences tmPrefs(tmStore, tmDir);

        CHECK(TabManager::normalizeQuickUrl("example.com") == "https://example.com");
        CHECK(TabManager::normalizeQuickUrl("search query") == "https://www.google.com/search?q=search query");

        TabManager tm(tmPrefs);

        // Restoring 50 tabs keeps zero live WebView instances
        std::vector<uint64_t> restoredIds;
        for (int i = 0; i < 50; ++i) {
            restoredIds.push_back(tm.restoreTab(
                "https://site" + std::to_string(i) + ".example.com/",
                "Site " + std::to_string(i)));
        }
        CHECK(tm.tabs().size() == 50);
        CHECK(tm.liveWebViewCount() == 0);

        // Selecting tab 0 marks it active without waking background tabs 1..49
        CHECK(tm.selectTab(restoredIds[0]));
        CHECK(tm.activeTabId() == restoredIds[0]);
        CHECK(tm.liveWebViewCount() == 0); // no HWND in unit test -> still 0, none of 1..49 touched
        CHECK(tm.activeTab()->label() == "Site 0");

        // Private isolation root chain propagation (A -> B -> C all share Private-<A>)
        const uint64_t privId = tm.newTab("https://secret.example.org/", {.select = true, .isPrivate = true});
        const uint64_t privChild = tm.newTab("https://secret2.example.org/", {.select = false, .isPrivate = true, .openerTabId = privId});
        const uint64_t privGrand = tm.newTab("https://secret3.example.org/", {.select = false, .isPrivate = true, .openerTabId = privChild});
        CHECK(tm.findTab(privGrand)->privateRootId() == privId);
        CHECK(search::ui::WindowTitle::format("Secret Page", std::nullopt, tm.findTab(privId)->isPrivate()) == "Private Tab");

        // Active call-hold, awakeSites, and unsaved draft prevent sleeping; critical pressure sleeps idle tab
        tmPrefs.setAwakeSites({"stayawake.example.com"});
        const uint64_t stayId = tm.newTab("https://stayawake.example.com/", {.select = false, .lazyOverride = false});
        tm.findTab(stayId)->setHasWebView(true);

        const uint64_t callId = tm.newTab("https://meet.example.com/", {.select = false, .lazyOverride = false});
        tm.findTab(callId)->setHasWebView(true);
        tm.findTab(callId)->setActiveCallCapture(true);

        const uint64_t idleId = restoredIds[5];
        tm.selectTab(idleId);
        tm.findTab(idleId)->setHasWebView(true);
        tm.selectTab(privId);

        tmPrefs.setSleepsTabs(true);
        tm.tick(TabManager::Clock::now(), MemoryPressure::Critical);
        CHECK(!tm.findTab(callId)->isAsleep()); // protected by active call capture
        CHECK(!tm.findTab(stayId)->isAsleep()); // protected by awakeSites
        CHECK(tm.findTab(idleId)->isAsleep());  // slept under critical pressure

        // Sleep with JPEG bytes & verify PageStage wake cover fade (0.20s) + needsTick on same-tab update
        const std::vector<uint8_t> fakeJpeg{0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10};
        tm.sleepTabNow(restoredIds[6], fakeJpeg);
        CHECK(tm.findTab(restoredIds[6])->isAsleep());
        CHECK(tm.findTab(restoredIds[6])->cover() != nullptr);

        search::ui::PageStage stage;
        tm.selectTab(restoredIds[6]);
        stage.onTabChanged(tm.activeTab());
        CHECK(!stage.needsTick());
        search::motion::MotionPolicy normalMotion{};
        CHECK(!stage.tickAnimations(0.05, normalMotion, tm.activeTab()));
        CHECK(stage.coverAlpha() == 1.0f); // stays opaque until painted

        tm.activeTab()->setPainted(true);
        tm.activeTab()->clearCover();
        stage.onTabChanged(tm.activeTab());
        CHECK(stage.needsTick()); // immediately schedules anim timer even before first tickAnimations!
        CHECK(stage.tickAnimations(0.10, normalMotion, tm.activeTab())); // half faded
        CHECK(stage.coverAlpha() > 0.0f && stage.coverAlpha() < 1.0f);
        CHECK(!stage.tickAnimations(0.15, normalMotion, tm.activeTab())); // fully faded
        CHECK(stage.coverAlpha() == 0.0f);

        // Trouble retry button hit-testing works even after crash loop gives up (dead tab)
        tm.activeTab()->setFailure("No connection.", "https://site6.example.com/");
        const D2D1_RECT_F cardDip{0.0f, 0.0f, 800.0f, 600.0f};
        const auto btn = search::ui::PageStage::troubleRetryRect(cardDip);
        CHECK(stage.handleClick((btn.left + btn.right) * 0.5f, (btn.top + btn.bottom) * 0.5f, cardDip, tm.activeTab()));
        CHECK(!stage.handleClick(10.0f, 10.0f, cardDip, tm.activeTab()));
        auto tCrash = CrashCount::Clock::now();
        CHECK(tm.activeTab()->recoverFromCrash(PageEndReason::Crash, tCrash));
        CHECK(tm.activeTab()->recoverFromCrash(PageEndReason::Crash, tCrash + std::chrono::seconds(1)));
        CHECK(!tm.activeTab()->recoverFromCrash(PageEndReason::Crash, tCrash + std::chrono::seconds(2)));
        CHECK(tm.activeTab()->isDead());
        CHECK(stage.handleClick((btn.left + btn.right) * 0.5f, (btn.top + btn.bottom) * 0.5f, cardDip, tm.activeTab()));

        // swipeBackCloses returns to opener on Back when enabled
        const uint64_t openerId = tm.newTab("https://news.example.com/", {.select = true});
        const uint64_t childId = tm.newTab("https://article.example.com/", {.select = true, .openerTabId = openerId});
        CHECK(tm.activeTabId() == childId);
        CHECK(tm.goBack(childId));
        CHECK(tm.findTab(childId) == nullptr);
        CHECK(tm.activeTabId() == openerId);

        std::filesystem::remove_all(tmDir, ec);
    }

    std::cout << "All G3 tests passed.\n";
    return 0;
}
