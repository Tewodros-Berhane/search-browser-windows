#pragma once

#include "engine/DNSRetry.hpp"
#include "engine/SleepScheduler.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search::core {
class Preferences;
class PrefsStore;
} // namespace search::core

namespace search::engine {

enum class AutoplayDecision {
    Default,
    Allow,
    AllowWithoutSound,
    Deny,
};

/// Per-site autoplay policy (`Autoplay` in Tab.swift:230-271).
struct AutoplayPolicy {
    static std::string keyForHost(std::string_view hostLower);
    static bool isAllowed(const core::PrefsStore& store, std::string_view hostLower);
    static void setAllowed(core::PrefsStore& store, std::string_view hostLower, bool allow);
    static AutoplayDecision resolve(const core::PrefsStore& store,
                                    bool globalWaitsForPlay,
                                    bool isPrivate,
                                    std::string_view hostLower,
                                    bool userClickedPlay = false);
};

/// Bounded sliding 60s crash-loop guard (`CrashCount` & `PageEnd` in Tab.swift:4147-4190).
enum class PageEndReason {
    Unknown,
    MemoryLimit,
    CpuLimit,
    OnRequest,
    Crash,
};

std::string_view pageEndMessage(PageEndReason reason) noexcept;

class CrashCount {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr double windowSeconds = 60.0;
    static constexpr size_t maxRecoveriesInWindow = 2;

    /// Records a renderer termination; returns true while automatic recovery should be attempted (`<= 2` in 60s).
    bool recordAndShouldRecover(Clock::time_point now = Clock::now());
    bool gaveUp() const noexcept { return gaveUp_; }
    void reset() noexcept;

private:
    std::vector<Clock::time_point> timestamps_;
    bool gaveUp_ = false;
};

/// Horizontal gesture swipe pull & stop state (`Swipe.swift:193-215`).
struct SwipeStop {
    std::string title;
    std::string url;
};

struct SwipePull {
    bool back = true;
    float travel = 0.0f;
    bool armed = false;
    bool going = false;
    std::vector<SwipeStop> stops;
    int picked = 0;
    bool leaves = false;
};

/// Search internal page identity (e.g. search://history, search://bookmarks, search://settings).
struct InternalPageRef {
    std::string kind;
    std::string title;
    std::string url;

    bool operator==(const InternalPageRef& other) const noexcept {
        return kind == other.kind && url == other.url;
    }
};

/// Lightweight metadata-first Tab model (`Tab.swift` parity).
/// Restored/background tabs hold zero WebView2 objects until woken/focused.
class Tab {
public:
    static constexpr double regularZoomMin = 0.4;
    static constexpr double regularZoomMax = 3.0;
    static constexpr double pdfZoomMin = 0.2;
    static constexpr double pdfZoomMax = 6.0;
    static constexpr double zoomTolerance = 0.004;
    static constexpr double defaultZoomRemoveTolerance = 0.01;

    explicit Tab(uint64_t id, bool isPrivate = false);

    uint64_t id() const noexcept { return id_; }
    bool isPrivate() const noexcept { return isPrivate_; }
    bool isPopup() const noexcept { return isPopup_; }
    void setPopup(bool p) noexcept { isPopup_ = p; }

    // --- URL / Title / Status ---
    const std::string& url() const noexcept { return url_; }
    const std::string& committedUrl() const noexcept { return committedUrl_; }
    const std::string& failedUrl() const noexcept { return failedUrl_; }
    const std::string& title() const noexcept { return title_; }
    const std::optional<std::string>& customName() const noexcept { return customName_; }
    const std::optional<std::string>& pinId() const noexcept { return pinId_; }
    const std::optional<std::string>& pinTitle() const noexcept { return pinTitle_; }
    const std::optional<std::string>& groupId() const noexcept { return groupId_; }
    uint64_t openerTabId() const noexcept { return openerTabId_; }
    uint64_t privateRootId() const noexcept { return privateRootId_; }

    void setOpenerTabId(uint64_t openerId) noexcept { openerTabId_ = openerId; }
    void setPrivateRootId(uint64_t rootId) noexcept { privateRootId_ = rootId; }
    void setCustomName(std::optional<std::string> name);
    void setPin(std::optional<std::string> pinId,
                std::optional<std::string> pinTitle = std::nullopt,
                std::optional<std::string> pinHomeUrl = std::nullopt);
    void setGroupId(std::optional<std::string> groupId);

    bool isBlank() const noexcept { return url_.empty() && !internalPage_.has_value(); }
    bool isWeb() const noexcept { return !internalPage_.has_value(); }

    /// Concise display label (`Tab.label` in Tab.swift:1041-1050).
    std::string label() const;

    // --- Lazy WebView2 Lifecycle & Sleep State ---
    bool hasWebView() const noexcept { return hasWebView_; }
    void setHasWebView(bool built) noexcept { hasWebView_ = built; }
    bool isAsleep() const noexcept { return asleep_; }
    bool isLoading() const noexcept { return loading_; }
    bool isPainted() const noexcept { return painted_; }
    bool isStale() const noexcept { return stale_; }
    bool isDead() const noexcept { return dead_; }
    double loadingProgress() const noexcept { return loadingProgress_; }
    uint64_t documentGeneration() const noexcept { return documentGeneration_; }
    double touchedSeconds() const noexcept { return touchedSeconds_; }

    void touch(double nowSeconds) noexcept { touchedSeconds_ = nowSeconds; }
    void setLoading(bool loading, double progress = 0.0) noexcept;
    void setPainted(bool painted) noexcept { painted_ = painted; }
    void setStale(bool stale) noexcept { stale_ = stale; }

    const std::optional<std::string>& failureMessage() const noexcept { return failure_; }
    void setFailure(std::optional<std::string> message, std::string_view atUrl = {});

    void markSleep(std::shared_ptr<KeptPicture> cover);
    /// Marks waking transition cleanly; keeps cached `cover()` until page paints.
    void beginWake() noexcept;
    void clearCover() noexcept {
        cover_.reset();
        ++coverVersion_;
    }
    const std::shared_ptr<KeptPicture>& cover() const noexcept { return cover_; }
    uint64_t coverVersion() const noexcept { return coverVersion_; }

    /// Navigation commits & failures
    void onNavigationStarted(std::string_view targetUrl);
    void onNavigationCommitted(std::string_view committedUrl);
    void onTitleChanged(std::string_view newTitle);
    void onHistoryChanged(bool canGoBack, bool canGoForward);

    // --- Audio / Muting / Active Capture ---
    bool isMuted() const noexcept { return muted_; }
    void setMuted(bool muted) noexcept { muted_ = muted; }
    bool isPlayingAudio() const noexcept { return playingAudio_; }
    void setPlayingAudio(bool playing) noexcept { playingAudio_ = playing; }
    bool isNoisy() const noexcept { return playingAudio_ && !muted_; }
    bool hasActiveCallCapture() const noexcept { return cameraOrMicActive_; }
    void setActiveCallCapture(bool active) noexcept { cameraOrMicActive_ = active; }
    bool userClickedPlay() const noexcept { return userClickedPlay_; }
    void setUserClickedPlay(bool clicked) noexcept { userClickedPlay_ = clicked; }

    // --- Zoom & Per-Site Persistence (`zoom.<host>`) ---
    double zoom() const noexcept { return zoom_; }
    bool showsPDF() const noexcept { return showsPDF_; }
    void setShowsPDF(bool pdf) noexcept { showsPDF_ = pdf; }

    static double clampZoom(double value, bool isPdf) noexcept;
    bool setZoom(double value, core::PrefsStore* store, double defaultZoom);
    bool magnifyBy(double factor, core::PrefsStore* store, double defaultZoom);
    bool resetZoom(core::PrefsStore* store, double defaultZoom);
    double applyRememberedZoom(const core::PrefsStore& store, double defaultZoom);

    // --- Scroll Reading Progress & Gesture Pull (Decoupled observables) ---
    double readingProgress() const noexcept { return readingProgress_; }
    void setReadingProgress(double progress) noexcept;
    const std::optional<SwipePull>& pull() const noexcept { return pull_; }
    void setPull(std::optional<SwipePull> pull) { pull_ = std::move(pull); }

    // --- Internal Page Trail ---
    const std::optional<InternalPageRef>& internalPage() const noexcept { return internalPage_; }
    const std::optional<InternalPageRef>& behindInternalPage() const noexcept { return behind_; }
    void showInternalPage(const InternalPageRef& next, bool stepping = true);
    bool canGoBack() const noexcept;
    bool canGoForward() const noexcept;
    bool stepInternalBack();
    bool stepInternalForward();
    std::optional<InternalPageRef> takeBehindInternalPage();

    // --- Crash Loop Recovery ---
    bool recoverFromCrash(PageEndReason reason = PageEndReason::Unknown,
                          CrashCount::Clock::time_point now = CrashCount::Clock::now());

    // --- Helpers for Sleep / DNS / WindowTitle ---
    void setNotifiesAllowed(bool allow) noexcept { notifiesAllowed_ = allow; }
    void setDevToolsOpen(bool open) noexcept { devToolsOpen_ = open; }
    void setKeptAwake(bool keep) noexcept { keptAwake_ = keep; }
    void setFloatingVideo(bool pip) noexcept { floatingVideo_ = pip; }
    void setScreenRecording(bool rec) noexcept { screenRecording_ = rec; }
    void setDownloading(bool dl) noexcept { downloading_ = dl; }
    void setPendingDialog(bool dlg) noexcept { pendingDialog_ = dlg; }
    void setHasUnsavedDraft(bool draft) noexcept { hasUnsavedDraft_ = draft; }

    SleepTabState toSleepState(bool visible,
                               bool shut,
                               bool inParkedSpace,
                               bool openerOfVisibleTab = false,
                               bool bench = false) const noexcept;
    DNSRetry& dnsRetry() noexcept { return dnsRetry_; }
    const DNSRetry& dnsRetry() const noexcept { return dnsRetry_; }

private:
    uint64_t id_ = 0;
    bool isPrivate_ = false;
    bool isPopup_ = false;
    uint64_t openerTabId_ = 0;
    uint64_t privateRootId_ = 0;

    std::string url_;
    std::string committedUrl_;
    std::string failedUrl_;
    std::string title_;
    std::optional<std::string> customName_;
    std::optional<std::string> pinId_;
    std::optional<std::string> pinTitle_;
    std::optional<std::string> pinHomeUrl_;
    std::optional<std::string> groupId_;

    bool hasWebView_ = false;
    bool asleep_ = false;
    bool loading_ = false;
    bool painted_ = false;
    bool stale_ = false;
    bool dead_ = false;
    double loadingProgress_ = 0.0;
    uint64_t documentGeneration_ = 0;
    double touchedSeconds_ = 0.0;

    std::optional<std::string> failure_;
    std::shared_ptr<KeptPicture> cover_;
    uint64_t coverVersion_ = 0;

    bool muted_ = false;
    bool playingAudio_ = false;
    bool userClickedPlay_ = false;
    bool cameraOrMicActive_ = false;
    bool notifiesAllowed_ = false;
    bool devToolsOpen_ = false;
    bool keptAwake_ = false;
    bool floatingVideo_ = false;
    bool screenRecording_ = false;
    bool downloading_ = false;
    bool pendingDialog_ = false;
    bool hasUnsavedDraft_ = false;
    bool showsPDF_ = false;
    double zoom_ = 1.0;
    double readingProgress_ = 0.0;
    std::optional<SwipePull> pull_;

    bool webCanGoBack_ = false;
    bool webCanGoForward_ = false;
    std::optional<InternalPageRef> internalPage_;
    std::vector<InternalPageRef> trail_;
    std::vector<InternalPageRef> ahead_;
    std::optional<InternalPageRef> behind_;

    CrashCount crashes_;
    DNSRetry dnsRetry_;
};

} // namespace search::engine
