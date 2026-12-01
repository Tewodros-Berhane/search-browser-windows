#pragma once

#include "core/Feed.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace search::engine {

/// Windows SDK `IXmlReader` (`xmllite.lib`) adapter with DTD/XXE prohibition feeding `core::FeedReader`.
class FeedXmlReader {
public:
    /// Parses RSS 1.0/2.0 or Atom XML bytes with DTD prohibited.
    /// If XML fails partway through AFTER a valid feed root was identified, preserves completed items.
    static std::optional<core::Feed::ParsedFeed> parse(std::string_view bytes, std::string_view sourceUrl);

    /// Attempts `parse`; if bytes are HTML rather than a feed, runs `Feed::discoverAlternateLink`.
    static std::optional<core::Feed::ParsedFeed> parseOrDiscover(
        std::string_view bytes,
        std::string_view sourceUrl,
        std::optional<std::string>& outAlternateFeedUrl);
};

} // namespace search::engine
