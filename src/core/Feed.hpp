#pragma once

#include "core/Models.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search::core {

/// Pure RSS 1.0/2.0 & Atom feed URL/entity/discovery policy and streaming event parser (`LiveFolders.swift` parity).
/// WinHTTP transport and SDK XmlLite adapter connect into `FeedReader` in `G5.2c`.
class Feed {
public:
    static constexpr size_t maxItems = 12;
    static constexpr size_t abortAfterItems = 24;
    static constexpr size_t maxTitleLength = 300;
    static constexpr size_t maxBytes = 2000000;
    static constexpr double refreshIntervalSeconds = 1800.0;
    static constexpr double launchDelaySeconds = 5.0;
    static constexpr double requestTimeoutSeconds = 15.0;
    static constexpr double resourceTimeoutSeconds = 30.0;
    static constexpr const char* acceptHeader =
        "application/rss+xml, application/atom+xml, application/xml;q=0.9, text/xml;q=0.9, text/html;q=0.5, */*;q=0.1";

    struct ParsedFeed {
        std::string title;
        std::vector<models::FeedItem> items;
    };

    /// Normalizes a typed feed address (trims whitespace, rejects internal spaces, defaults `https://`, validates HTTP/HTTPS + host).
    static std::optional<std::string> address(std::string_view raw);

    /// Resolves a potentially relative HTTP(S) reference against `baseUrl` (`//host/..`, `/..`, `rel`, `?q`, `#f`).
    static std::optional<std::string> resolveHttpUrl(std::string_view rawRef, std::string_view baseUrl);

    /// Decodes named XML/HTML entities (`&amp;`, `&mdash;`, `&hellip;`, `&#39;`, numeric dec/hex) without touching unknown refs.
    static std::string decodeEntities(std::string_view text);

    /// Optionally strips HTML tags, decodes entities, and collapses whitespace into single spaces.
    static std::string clean(std::string_view text, bool isHtml);

    /// Finds the first `<link rel="...alternate..." type="application/(rss|atom)+xml" href="...">` in HTML head/body.
    static std::optional<std::string> discoverAlternateLink(std::string_view htmlBytes, std::string_view pageUrl);

    /// Preserves existing item `id` UUIDs across refreshes whenever `link` matches.
    static std::vector<models::FeedItem> keepingIDs(std::vector<models::FeedItem> fresh,
                                                    const std::vector<models::FeedItem>& existing);
};

/// Incremental XML event state machine for RSS 1.0/RDF, RSS 2.0, and Atom (`FeedReader` parity).
class FeedReader {
public:
    void reset(std::string_view baseUrl);

    void onStartElement(std::string_view elementName,
                        const std::vector<std::pair<std::string, std::string>>& attributes);
    void onText(std::string_view chunk);
    void onEndElement(std::string_view elementName);

    bool shouldAbort() const noexcept { return rawItems_.size() >= Feed::abortAfterItems; }
    bool isFeed() const noexcept { return isFeed_; }

    /// Produces deduplicated feed title + up to `Feed::maxItems` (12) items if `isFeed()` became true.
    std::optional<Feed::ParsedFeed> finish() const;

private:
    static std::string localLowerName(std::string_view qname);

    std::string baseUrl_;
    bool isFeed_ = false;
    std::vector<std::string> path_;
    bool inPost_ = false;

    bool gathering_ = false;
    std::string gatherName_;
    size_t gatherDepth_ = 0;
    std::string text_;
    bool titleHtml_ = false;

    std::string feedTitle_;
    bool hasFeedTitle_ = false;

    std::string postTitle_;
    bool hasPostTitle_ = false;
    bool postHtml_ = false;
    std::string postLink_;
    bool hasPostLink_ = false;
    std::string postGuid_;
    bool hasPostGuid_ = false;
    bool guidIsLink_ = true;

    std::vector<models::FeedItem> rawItems_;
};

} // namespace search::core
