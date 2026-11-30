#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace search::core {

struct Visit {
    std::string url;
    std::string key;
    std::string title;
    int64_t count = 1;
    double last = 0.0; // Unix epoch seconds in memory; Apple epoch (offset 978307200) on disk

    bool operator==(const Visit&) const = default;
};

struct HistorySuggestion {
    std::string key;
    std::string url;
    std::string title;
    bool isKnown = false;
    bool isHomepage = false;
    int fit = 0;
    double score = 0.0;
};

struct HistoryPageText {
    std::string address;
    std::string searchable;
    std::string host;
    bool isHomepage = false;
    std::string findableLower;
    std::vector<std::string> trail;
};

/// Frecency-weighted History store with homepage crediting, typo fallback & Apple-epoch JSON (`History.swift` parity).
class History {
public:
    static constexpr double kAppleEpochOffset = 978307200.0;
    static constexpr size_t cap = 2000;
    static constexpr size_t slack = 250;
    static constexpr int64_t mostVisits = 1000000000LL;
    static constexpr double fadingSeconds = 30.0 * 86400.0;
    static constexpr int coalesceSaveMs = 1500;

    explicit History(std::filesystem::path storageFile = {});
    ~History();

    History(const History&) = delete;
    History& operator=(const History&) = delete;

    static std::wstring storageFileName(std::string_view profileId,
                                        std::string_view spaceId = {},
                                        bool spaceOwnsStore = false);

    static bool isWeb(std::string_view url);
    static std::string kept(std::string_view url);
    static std::string identity(std::string_view url);
    static std::string stripped(std::string_view address);
    static std::optional<std::string> homepageOf(std::string_view url);
    static HistoryPageText pageText(std::string_view url, std::string_view title);
    static double visitScore(const Visit& v, double nowUnix) noexcept;

    /// Known starter sites (46 non-AI entries matching History.known).
    static const std::vector<std::pair<std::string_view, std::string_view>>& knownSites();

    void record(std::string_view url, std::string_view title, double nowUnix = currentUnixSeconds());
    void retitle(std::string_view url, std::string_view title);
    void forget(std::string_view key);
    void clearAll();
    void flush(double nowUnix = currentUnixSeconds());

    std::vector<Visit> everything(std::string_view query = {}, bool excludeUntitledHomepages = true) const;
    std::vector<Visit> recent(size_t limit = 8) const;
    size_t count() const;

    std::vector<HistorySuggestion> suggestions(std::string_view typed,
                                               size_t limit = 5,
                                               double nowUnix = currentUnixSeconds()) const;

    /// Returns inline completion tail for `typed`, verifying URL round-trip identity.
    static std::optional<std::string> completion(std::string_view typed,
                                                 const std::vector<HistorySuggestion>& among);

    std::unordered_map<std::string, int> visitsTo(const std::vector<std::string>& targets) const;

    void setRecentChangedCallback(std::function<void()> cb);

    static double currentUnixSeconds() noexcept;

private:
    void load();
    void scheduleSaveLocked();
    void writeToDiskLocked(bool now, double nowUnix);
    void pruneLocked(double nowUnix);
    void upsertLocked(const std::string& rawUrl,
                      const std::string& key,
                      std::string_view title,
                      double nowUnix,
                      bool retitleOnly);
    void updatePageTextLocked(const Visit& v);

    std::filesystem::path storageFile_;
    mutable std::mutex mutex_;
    std::vector<Visit> visits_;
    std::unordered_map<std::string, HistoryPageText> pageTexts_;
    double epochUnix_ = currentUnixSeconds();
    std::unordered_map<std::string, double> prefixWeights_;
    std::unordered_map<std::string, double> visitContrib_;
    bool owed_ = false;
    bool stopping_ = false;
    uint64_t saveGeneration_ = 0;
    std::condition_variable saveCv_;
    std::thread saveThread_;
    std::function<void()> onRecentChanged_;
};

} // namespace search::core
