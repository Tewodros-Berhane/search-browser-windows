#include "engine/LiveFolders.hpp"

#include "core/Address.hpp"
#include "core/Archive.hpp"
#include "core/History.hpp"
#include "engine/FeedXmlReader.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cstring>
#include <thread>
#include <utility>
#include <vector>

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

struct ScopedWinHttp {
    HINTERNET h = nullptr;
    ~ScopedWinHttp() {
        if (h) WinHttpCloseHandle(h);
    }
    ScopedWinHttp() = default;
    explicit ScopedWinHttp(HINTERNET handle) noexcept : h(handle) {}
    ScopedWinHttp(const ScopedWinHttp&) = delete;
    ScopedWinHttp& operator=(const ScopedWinHttp&) = delete;
};

} // namespace

LiveFolders::LiveFolders(core::Preferences& prefs,
                         core::PinFolders& pinFolders,
                         std::function<void(std::function<void()>)> uiDispatch)
    : prefs_(prefs),
      pinFolders_(pinFolders),
      uiDispatch_(std::move(uiDispatch)),
      fetchFn_(LiveFolders::defaultHttpFetch) {}

LiveFolders::~LiveFolders() {
    if (alive_) *alive_ = false;
}

double LiveFolders::currentUnix() const noexcept {
    return nowUnixFn_ ? nowUnixFn_() : core::History::currentUnixSeconds();
}

void LiveFolders::postToUi(std::function<void()> fn) {
    if (uiDispatch_) {
        uiDispatch_(std::move(fn));
    } else {
        fn();
    }
}

void LiveFolders::start() {
    running_ = true;
    launchDone_ = false;
    elapsed_ = 0.0;
}

void LiveFolders::stop() {
    running_ = false;
}

void LiveFolders::tick(double dtSeconds) {
    if (!running_ || dtSeconds < 0.0) return;
    elapsed_ += dtSeconds;
    if (!launchDone_) {
        if (elapsed_ >= kLaunchDelaySec) {
            launchDone_ = true;
            elapsed_ = 0.0;
            refreshAll();
        }
        return;
    }
    if (elapsed_ >= kRefreshIntervalSec) {
        elapsed_ = 0.0;
        refreshAll();
    }
}

void LiveFolders::forget(std::string_view folderId) {
    const std::string key(folderId);
    fetching_.erase(key);
    failed_.erase(key);
    generations_[key] += 1;
}

bool LiveFolders::isFetching(std::string_view folderId) const {
    return fetching_.contains(std::string(folderId));
}

bool LiveFolders::hasFailed(std::string_view folderId) const {
    return failed_.contains(std::string(folderId));
}

void LiveFolders::refreshAll() {
    if (!prefs_.showsPinFolders()) return;
    if (pinFolders_.data().bySpace.empty()) {
        pinFolders_.load();
    }
    std::vector<std::pair<std::string, std::string>> targets;
    for (const auto& [spaceId, list] : pinFolders_.data().bySpace) {
        for (const auto& f : list) {
            if (f.isLive()) {
                targets.emplace_back(spaceId, f.id);
            }
        }
    }
    for (const auto& [spaceId, folderId] : targets) {
        refreshFolder(spaceId, folderId);
    }
}

void LiveFolders::refreshFolder(std::string_view spaceId, std::string_view folderId) {
    if (!prefs_.showsPinFolders()) return;
    const std::string fId(folderId);
    const std::string sId(spaceId);
    if (fetching_.contains(fId)) return;

    const auto list = pinFolders_.spaceFolders(sId);
    std::optional<std::string> feedUrl;
    for (const auto& f : list) {
        if (f.id == fId && f.isLive()) {
            feedUrl = f.feed;
            break;
        }
    }
    if (!feedUrl || feedUrl->empty()) return;

    fetching_.insert(fId);
    const uint64_t gen = ++generations_[fId];
    loadFeedWithDiscovery(fId, sId, *feedUrl, gen, true);
}

void LiveFolders::loadFeedWithDiscovery(const std::string& folderId,
                                        const std::string& spaceId,
                                        const std::string& feedUrl,
                                        uint64_t generation,
                                        bool allowDiscovery) {
    auto life = alive_;
    fetchFn_(feedUrl, [this, life, folderId, spaceId, feedUrl, generation, allowDiscovery](HttpResponse resp) {
        postToUi([this, life, folderId, spaceId, feedUrl, generation, allowDiscovery, resp = std::move(resp)]() {
            if (!*life) return;
            if (resp.error != FetchError::None || resp.statusCode < 200 || resp.statusCode >= 300) {
                const FetchError reportedErr = (resp.error == FetchError::None) ? FetchError::Network : resp.error;
                applyFeedResult(folderId, spaceId, feedUrl, generation, std::nullopt, reportedErr);
                return;
            }
            const std::string& effectiveUrl = resp.finalUrl.empty() ? feedUrl : resp.finalUrl;
            const auto parsedEffective = core::Address::parseUrl(effectiveUrl);
            if (!parsedEffective || (parsedEffective->scheme != "http" && parsedEffective->scheme != "https")) {
                applyFeedResult(folderId, spaceId, feedUrl, generation, std::nullopt, FetchError::NotAFeed);
                return;
            }

            std::optional<std::string> alternate;
            if (auto feedRes = FeedXmlReader::parseOrDiscover(resp.body, effectiveUrl, alternate)) {
                applyFeedResult(folderId, spaceId, feedUrl, generation, feedRes, FetchError::None);
                return;
            }
            if (allowDiscovery && alternate.has_value()) {
                // Single redirect hop to discovered `<link rel="alternate">` feed.
                auto lifeInner = alive_;
                fetchFn_(*alternate, [this, lifeInner, folderId, spaceId, feedUrl, generation, alt = *alternate](HttpResponse altResp) {
                    postToUi([this, lifeInner, folderId, spaceId, feedUrl, generation, alt, altResp = std::move(altResp)]() {
                        if (!*lifeInner) return;
                        if (altResp.error != FetchError::None || altResp.statusCode < 200 || altResp.statusCode >= 300) {
                            const FetchError err = (altResp.error == FetchError::None) ? FetchError::Network : altResp.error;
                            applyFeedResult(folderId, spaceId, feedUrl, generation, std::nullopt, err);
                            return;
                        }
                        const std::string& effAlt = altResp.finalUrl.empty() ? alt : altResp.finalUrl;
                        if (auto parsedAlt = FeedXmlReader::parse(altResp.body, effAlt)) {
                            applyFeedResult(folderId, spaceId, feedUrl, generation, parsedAlt, FetchError::None);
                        } else {
                            applyFeedResult(folderId, spaceId, feedUrl, generation, std::nullopt, FetchError::NotAFeed);
                        }
                    });
                });
                return;
            }
            applyFeedResult(folderId, spaceId, feedUrl, generation, std::nullopt, FetchError::NotAFeed);
        });
    });
}

void LiveFolders::applyFeedResult(const std::string& folderId,
                                  const std::string& spaceId,
                                  const std::string& feedUrl,
                                  uint64_t generation,
                                  const std::optional<core::Feed::ParsedFeed>& parsed,
                                  FetchError err) {
    fetching_.erase(folderId);
    if (!prefs_.showsPinFolders()) return;
    if (auto gIt = generations_.find(folderId); gIt == generations_.end() || gIt->second != generation) {
        return;
    }

    auto folders = pinFolders_.spaceFolders(spaceId);
    auto it = std::find_if(folders.begin(), folders.end(), [&](const models::PinFolder& f) {
        return f.id == folderId && f.isLive() && f.feed == feedUrl;
    });
    if (it == folders.end()) {
        // Folder deleted or its feed URL was replaced while request was in flight: discard cleanly.
        return;
    }

    if (err != FetchError::None || !parsed.has_value()) {
        failed_.insert(folderId);
        pinFolders_.set(spaceId, std::move(folders), true); // Notify UI tooltip/badge (`always = true`)
        return;
    }

    failed_.erase(folderId);
    if (it->name.empty() && !parsed->title.empty()) {
        it->name = core::PinFolders::capName(parsed->title, it->name);
    }
    const auto existingItems = it->items.value_or(std::vector<models::FeedItem>{});
    it->items = core::Feed::keepingIDs(parsed->items, existingItems);
    pinFolders_.set(spaceId, std::move(folders), true);
    pinFolders_.save(false);
}

void LiveFolders::defaultHttpFetch(std::string url, std::function<void(HttpResponse)> cb) {
    std::thread([url = std::move(url), cb = std::move(cb)]() {
        HttpResponse out;
        const auto parsed = core::Address::parseUrl(url);
        if (!parsed || (parsed->scheme != "http" && parsed->scheme != "https")) {
            out.error = FetchError::Network;
            cb(std::move(out));
            return;
        }

        ScopedWinHttp session(WinHttpOpen(L"Search/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                          WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session.h) {
            out.error = FetchError::Network;
            cb(std::move(out));
            return;
        }
        WinHttpSetTimeouts(session.h, kRequestTimeoutMs, kRequestTimeoutMs, kRequestTimeoutMs, kResourceTimeoutMs);

        const std::wstring hostW = utf8ToWide(parsed->host);
        INTERNET_PORT port = (parsed->scheme == "https") ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT;
        if (!parsed->port.empty()) {
            unsigned long pNum = 0;
            bool okPort = true;
            for (unsigned char c : parsed->port) {
                if (c < '0' || c > '9') {
                    okPort = false;
                    break;
                }
                pNum = pNum * 10 + (c - '0');
                if (pNum > 65535) {
                    okPort = false;
                    break;
                }
            }
            if (okPort && pNum > 0) {
                port = static_cast<INTERNET_PORT>(pNum);
            }
        }
        ScopedWinHttp connect(WinHttpConnect(session.h, hostW.c_str(), port, 0));
        if (!connect.h) {
            out.error = FetchError::Network;
            cb(std::move(out));
            return;
        }

        std::string target = parsed->path.empty() ? "/" : parsed->path;
        if (parsed->query && !parsed->query->empty()) target += "?" + *parsed->query;
        const std::wstring targetW = utf8ToWide(target);
        DWORD flags = WINHTTP_FLAG_REFRESH;
        if (parsed->scheme == "https") flags |= WINHTTP_FLAG_SECURE;

        ScopedWinHttp req(WinHttpOpenRequest(connect.h, L"GET", targetW.c_str(), nullptr, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
        if (!req.h) {
            out.error = FetchError::Network;
            cb(std::move(out));
            return;
        }

        // Ephemeral context: no cookies, no auth; allow HTTP/HTTPS redirects (except HTTPS -> HTTP downgrade).
        DWORD disable = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        WinHttpSetOption(req.h, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable));
        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        WinHttpSetOption(req.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

        const wchar_t* headers =
            L"Accept: application/rss+xml, application/atom+xml, application/xml;q=0.9, text/xml;q=0.9, text/html;q=0.5, */*;q=0.1\r\n"
            L"Cache-Control: no-cache\r\n";
        if (!WinHttpSendRequest(req.h, headers, static_cast<DWORD>(wcslen(headers)),
                                WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(req.h, nullptr)) {
            out.error = FetchError::Network;
            cb(std::move(out));
            return;
        }

        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        if (WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
            out.statusCode = static_cast<int>(status);
        }
        if (out.statusCode < 200 || out.statusCode >= 300) {
            out.error = FetchError::Network;
            cb(std::move(out));
            return;
        }

        DWORD urlBufBytes = 0;
        WinHttpQueryOption(req.h, WINHTTP_OPTION_URL, nullptr, &urlBufBytes);
        if (urlBufBytes >= sizeof(wchar_t)) {
            std::wstring finalW(urlBufBytes / sizeof(wchar_t), L'\0');
            if (WinHttpQueryOption(req.h, WINHTTP_OPTION_URL, finalW.data(), &urlBufBytes)) {
                while (!finalW.empty() && finalW.back() == L'\0') finalW.pop_back();
                out.finalUrl = wideToUtf8(finalW);
            }
        }
        if (out.finalUrl.empty()) out.finalUrl = url;

        DWORD lenVal = 0;
        DWORD lenSize = sizeof(lenVal);
        if (WinHttpQueryHeaders(req.h, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &lenVal, &lenSize, WINHTTP_NO_HEADER_INDEX)) {
            if (static_cast<size_t>(lenVal) > kMaxBytes) {
                out.error = FetchError::TooBig;
                cb(std::move(out));
                return;
            }
        }

        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(req.h, &avail) && avail > 0) {
            if (out.body.size() + avail > kMaxBytes) {
                out.error = FetchError::TooBig;
                out.body.clear();
                cb(std::move(out));
                return;
            }
            const size_t prev = out.body.size();
            out.body.resize(prev + avail);
            DWORD read = 0;
            if (!WinHttpReadData(req.h, out.body.data() + prev, avail, &read)) {
                out.error = FetchError::Network;
                out.body.clear();
                cb(std::move(out));
                return;
            }
            out.body.resize(prev + read);
        }
        cb(std::move(out));
    }).detach();
}

} // namespace search::engine
