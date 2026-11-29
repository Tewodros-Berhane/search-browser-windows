#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace search::engine {

enum class LookupError {
    None,
    HostNotFound,
    DnsFailed,
    ConnectionAborted,
    CannotConnect,
    Disconnected,
    TimedOut,
    UntrustedCert,
    Other,
};

/// Pure DNS retry policy matching DNSRetry.swift (`delays = [1, 3, 8]`, GET/HEAD/non-form/known-or-not-guessed).
struct DNSRetryPolicy {
    static constexpr std::array<double, 3> delays = {1.0, 3.0, 8.0};
    static constexpr std::string_view tryingMessage = "Couldn't find this site. Trying again\xE2\x80\xA6";
    static constexpr std::string_view gaveUpMessage =
        "Couldn't find this site.\nCheck the address or your connection.";

    static constexpr bool isLookupFailure(LookupError err) noexcept {
        return err == LookupError::HostNotFound || err == LookupError::DnsFailed;
    }

    static std::string_view messageForError(LookupError err) noexcept;

    /// Maps WebView2 COREWEBVIEW2_WEB_ERROR_STATUS integer value to LookupError.
    static LookupError fromWebView2Status(int webErrorStatus) noexcept;

    /// Next wait in seconds after `done` retries, or `std::nullopt` once exhausted.
    static std::optional<double> delayAfter(size_t done) noexcept;

    struct UrlParts {
        std::string schemeLower;
        std::string hostLower;
    };

    static UrlParts parseUrl(std::string_view url);

    static bool mayRetry(std::string_view url,
                         std::string_view method,
                         bool isForm,
                         bool guessed,
                         bool knownHost);
};

/// Per-tab transient DNS backoff & sight/network-triggered retry tracker (DNSRetry.swift parity).
class DNSRetry {
public:
    using Clock = std::chrono::steady_clock;
    using ReloadFn = std::function<void(uint64_t tabId)>;

    explicit DNSRetry(uint64_t tabId = 0) noexcept : tabId_(tabId) {}

    uint64_t tabId() const noexcept { return tabId_; }
    const std::string& url() const noexcept { return url_; }
    size_t done() const noexcept { return done_; }
    bool isPending() const noexcept { return timerArmed_ || waitingForSight_ || retrying_; }
    bool waitingForSight() const noexcept { return waitingForSight_; }
    std::optional<double> nextWaitSeconds() const noexcept { return nextWait_; }

    /// Records the frame navigation request intent; stops existing retries if navigating elsewhere.
    void going(std::string_view url, std::string_view method, bool isForm);

    /// Records an omnibox-guessed URL created without an explicit scheme (`"gogle.cmo"` typo guard).
    void typedGuess(std::string_view url);

    /// Handles a DNS/lookup failure at `url`. Returns `tryingMessage` or `gaveUpMessage`.
    std::string_view failed(std::string_view url,
                            bool inSight,
                            const std::function<bool(std::string_view hostLower)>& isKnownHost,
                            Clock::time_point now = Clock::now());

    /// Stops any active or queued retry (e.g., on successful commit/finish or navigation elsewhere).
    void stop() noexcept;

    /// Executes a scheduled retry when `now >= deadline`, `shown()`, or OS network recovery fires.
    /// Returns true if a reload was triggered.
    bool fire(bool inSight,
              std::string_view activeFailedUrl,
              const ReloadFn& reloadFn);

    /// Advances deadline timer on `tick(now)`; triggers reload if deadline elapsed. Returns true if still pending.
    bool tick(Clock::time_point now,
              bool inSight,
              std::string_view activeFailedUrl,
              const ReloadFn& reloadFn);

    /// Called when tab comes into view: fires immediately if `waitingForSight()`.
    bool onShown(std::string_view activeFailedUrl, const ReloadFn& reloadFn);

    /// Called when OS network connectivity changes/restores: fires immediately if `timerArmed_ && inSight`.
    bool onNetworkChanged(bool inSight,
                          std::string_view activeFailedUrl,
                          const ReloadFn& reloadFn);

    // --- Test failure injection hooks (Store::testing parity) ---
    static void setTestFailures(std::string hostLower, int count);
    static void clearTestFailures();
    static bool consumeFailureForTest(std::string_view url, bool isTesting);

private:
    static std::unordered_map<std::string, int>& testFailuresMap();

    uint64_t tabId_ = 0;
    std::string url_;
    size_t done_ = 0;
    bool eligible_ = false;
    bool timerArmed_ = false;
    bool waitingForSight_ = false;
    bool retrying_ = false;
    std::optional<double> nextWait_;
    Clock::time_point deadline_{};

    std::string askedUrl_;
    std::string askedMethod_ = "GET";
    bool askedForm_ = false;
    std::string guessedHostLower_;
};

/// Cross-tab DNS retry coordinator + Windows IP interface change listener.
class DNSRetryCoordinator {
public:
    using ReloadFn = std::function<void(uint64_t tabId)>;

    using DispatchFn = std::function<void(std::function<void()>)>;

    ~DNSRetryCoordinator();

    /// Starts optional Windows IP interface change listener (`NotifyIpInterfaceChange`),
    /// optionally marshaling callbacks onto the UI thread via `dispatch`.
    void startNetworkMonitor(std::function<void()> onConnectivityRestored, DispatchFn dispatch = nullptr);
    void stopNetworkMonitor();

private:
    mutable std::mutex mutex_;
    void* handle_ = nullptr;
    std::function<void()> callback_;
    DispatchFn dispatch_;
    bool initializedSeen_ = false;
};

} // namespace search::engine
