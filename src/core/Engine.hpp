#pragma once

#include "core/Models.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace search::core {

/// Built-in & Custom search engine helpers (`Engine.swift` parity).
class EngineHelper {
public:
    static std::string_view title(models::Engine engine) noexcept;
    static std::string rawTemplate(models::Engine engine, std::string_view customTemplate = {});
    static std::string suggestTemplate(models::Engine engine, std::string_view customSuggest = {});

    static std::string written(std::string_view tmpl);
    static std::optional<std::string> host(std::string_view tmpl);
    static std::optional<std::string> bareHost(std::string_view tmpl);
    static bool accepts(std::string_view tmpl);

    static std::string percentEncodeRFC3986(std::string_view raw);
    static std::optional<std::string> searchUrl(std::string_view text, std::string_view tmpl);
};

/// Keyword search shortcuts (`Keyword.swift` parity).
class KeywordMatcher {
public:
    static std::string bareName(const models::Keyword& kw);
    static bool accepts(std::string_view tmpl);
    static std::string address(std::string_view typed);

    /// Returns (keyword, remainder query) if typed begins with `<kw> <query>`.
    static std::optional<std::pair<models::Keyword, std::string>> match(
        std::string_view typed, const std::vector<models::Keyword>& keywords);

    /// Validates new/edited keyword word + template; returns error message or nullopt if valid.
    static std::optional<std::string> problem(
        std::string_view word,
        std::string_view tmpl,
        const std::vector<models::Keyword>& among,
        std::optional<std::string_view> ignoreId = std::nullopt);
};

struct SearchSite {
    std::string name;
    std::string host;
    std::string templateUrl;
    std::vector<std::string> aliases;
    bool builtIn = true;

    std::string id() const { return host; }
    bool operator==(const SearchSite& o) const = default;
};

struct OpenSearchDescriptor {
    std::string name;
    std::string templateUrl;
};

/// 13 non-AI built-in search sites + learned OpenSearch auto-discovery (`SiteSearch.swift` parity).
class SiteSearch {
public:
    static constexpr size_t maxLearned = 40;
    static constexpr size_t maxOpenSearchBytes = 64 * 1024;
    static constexpr size_t maxPastSearches = 50;

    explicit SiteSearch(std::filesystem::path storageFile = {});

    static const std::vector<SearchSite>& builtIn();
    const std::vector<SearchSite>& learned() const;

    static std::optional<OpenSearchDescriptor> parseOpenSearchXml(std::string_view xmlUtf8);

    /// Attempts to validate and adopt a discovered OpenSearch template (enforcing same-site HTTPS policy).
    bool adopt(std::string_view pageHost, std::string_view templateUrl);

    void forget();
    void flush();

    using VisitsLookupFn = std::function<std::unordered_map<std::string, int>(const std::vector<SearchSite>&)>;
    std::optional<SearchSite> match(
        std::string_view typed,
        bool learnedToo = true,
        const std::vector<models::Keyword>& keywords = {},
        const VisitsLookupFn& visits = nullptr) const;

    /// Extracts recent search terms from visited URLs matching a template.
    static std::vector<std::string> pastSearches(
        std::string_view siteTemplate,
        const std::vector<std::string>& visitedUrlsNewestFirst,
        size_t most = maxPastSearches);

    /// Extracts search query if `url` was searched using `siteTemplate`.
    static std::optional<std::string> wordsInSearchedUrl(std::string_view url, std::string_view siteTemplate);

private:
    void load();
    void save();

    std::filesystem::path storageFile_;
    mutable std::mutex mutex_;
    std::vector<SearchSite> learned_;
};

/// Search autocomplete gatekeeper, OpenSearch JSON parser & ephemeral WinHTTP suggester (`EngineSuggest.swift` parity).
class EngineSuggest {
public:
    static constexpr int debounceMs = 120;
    static constexpr int timeoutMs = 800;
    static constexpr size_t maxResults = 6;
    static constexpr size_t maxTypedLength = 80;

    static bool sendable(std::string_view typed);
    static std::vector<std::string> parse(std::string_view jsonBytes, std::string_view asked);
};

class EngineSuggester {
public:
    EngineSuggester();
    ~EngineSuggester();

    EngineSuggester(const EngineSuggester&) = delete;
    EngineSuggester& operator=(const EngineSuggester&) = delete;

    using ResultCallback = std::function<void(uint64_t round, std::vector<std::string> suggestions)>;

    /// Cancels prior in-flight ask, debounces 120ms, fetches ephemeral zero-cookie/no-redirect JSON.
    uint64_t ask(std::string query,
                 std::string suggestTemplate,
                 ResultCallback onResult,
                 bool skipDebounce = false);
    void stop();

private:
    struct State;
    std::shared_ptr<State> state_;
    std::atomic<uint64_t> round_{0};
};

} // namespace search::core
