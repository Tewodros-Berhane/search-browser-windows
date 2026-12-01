#pragma once

#include "core/Feed.hpp"
#include "core/PinFolders.hpp"
#include "core/Preferences.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace search::engine {

/// Background WinHTTP RSS/Atom poller and discovery coordinator for LiveFolders (`LiveFolders.swift` parity).
class LiveFolders {
public:
    static constexpr double kLaunchDelaySec = 5.0;
    static constexpr double kRefreshIntervalSec = 1800.0;
    static constexpr size_t kMaxBytes = core::Feed::maxBytes;
    static constexpr int kRequestTimeoutMs = 15000;
    static constexpr int kResourceTimeoutMs = 30000;

    enum class FetchError {
        None,
        Network,
        TooBig,
        NotAFeed,
    };

    struct HttpResponse {
        int statusCode = 0;
        std::string finalUrl;
        std::string body;
        FetchError error = FetchError::None;
    };

    using FetchFn = std::function<void(std::string url, std::function<void(HttpResponse)> cb)>;

    LiveFolders(core::Preferences& prefs,
                core::PinFolders& pinFolders,
                std::function<void(std::function<void()>)> uiDispatch = nullptr);
    ~LiveFolders();

    LiveFolders(const LiveFolders&) = delete;
    LiveFolders& operator=(const LiveFolders&) = delete;

    void setFetchOverride(FetchFn fn) { fetchFn_ = std::move(fn); }
    void setNowUnixProvider(std::function<double()> fn) { nowUnixFn_ = std::move(fn); }

    void start();
    void stop();
    bool isRunning() const noexcept { return running_; }

    /// Advances internal launch/interval schedule deterministically.
    void tick(double dtSeconds);

    void refreshAll();
    void refreshFolder(std::string_view spaceId, std::string_view folderId);
    void forget(std::string_view folderId);

    bool isFetching(std::string_view folderId) const;
    bool hasFailed(std::string_view folderId) const;

    /// Default WinHTTP transport (no cookies, no cache, no auth, bounded to kMaxBytes, allows HTTP/HTTPS redirects).
    static void defaultHttpFetch(std::string url, std::function<void(HttpResponse)> cb);

private:
    double currentUnix() const noexcept;
    void loadFeedWithDiscovery(const std::string& folderId,
                               const std::string& spaceId,
                               const std::string& feedUrl,
                               uint64_t generation,
                               bool allowDiscovery);
    void applyFeedResult(const std::string& folderId,
                         const std::string& spaceId,
                         const std::string& feedUrl,
                         uint64_t generation,
                         const std::optional<core::Feed::ParsedFeed>& parsed,
                         FetchError err);
    void postToUi(std::function<void()> fn);

    core::Preferences& prefs_;
    core::PinFolders& pinFolders_;
    std::function<void(std::function<void()>)> uiDispatch_;
    FetchFn fetchFn_;
    std::function<double()> nowUnixFn_;

    bool running_ = false;
    bool launchDone_ = false;
    double elapsed_ = 0.0;

    std::unordered_set<std::string> fetching_;
    std::unordered_set<std::string> failed_;
    std::unordered_map<std::string, uint64_t> generations_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

} // namespace search::engine
