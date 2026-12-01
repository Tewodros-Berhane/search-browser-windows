#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search::core {

struct ArchivedTab {
    std::string id;
    std::string url;
    std::string title;
    double closedUnix = 0.0;
    std::string extraJson;

    std::string label() const;
    std::string site() const;
};

/// Profile-scoped auto-closed tab archive (`Archive.swift` parity).
/// Manual closes are excluded; cap 500 newest within 30 days inclusive; credentials stripped.
class Archive {
public:
    static constexpr size_t cap = 500;
    static constexpr double lastsSeconds = 30.0 * 86400.0;

    using ClockFn = std::function<double()>;

    Archive() = default;
    explicit Archive(std::filesystem::path storageFile, ClockFn clock = nullptr);

    static std::wstring storageFileName(std::string_view profileId);
    static double currentUnixSeconds() noexcept;

    /// Strips `userinfo` (`user`/`password`) cleanly (`History::kept` parity).
    static std::optional<std::string> keepUrl(std::string_view rawUrl);
    static std::vector<ArchivedTab> trimmed(const std::vector<ArchivedTab>& list, double nowUnix);

    static std::optional<std::string> formatIso8601Utc(double unixSeconds);
    static std::optional<double> parseIso8601(std::string_view iso);

    static std::vector<ArchivedTab> decode(std::string_view jsonText);
    static std::string encode(const std::vector<ArchivedTab>& list);

    void load();
    void save(bool now = false) const;

    /// Returns true only when URL is eligible to archive (`!isPrivate`, http/https/file, non-internal).
    static bool isEligibleUrl(std::string_view rawUrl, bool isPrivate) noexcept;

    /// Dedupes exact cleaned URL, inserts newest first, trims to 30d/500 against current clock, and saves.
    void add(std::string_view rawUrl,
             std::string_view title,
             std::optional<double> closedUnix = std::nullopt);
    std::vector<ArchivedTab> listed(std::string_view hunt = {},
                                    std::optional<double> nowUnix = std::nullopt) const;
    bool remove(std::string_view id);
    void clear();
    void forget();

    bool isRetired() const noexcept { return retired_; }
    size_t count() const noexcept { return tabs_.size(); }

    /// Day header (`Today`, `Yesterday`, `d MMMM`) and `HH:MM` clock formatting (`Recall.swift` `When` parity).
    static std::string formatDayHeader(double unixSeconds, double nowUnix);
    static std::string formatClock(double unixSeconds);

private:
    double now() const noexcept;

    std::filesystem::path storageFile_;
    ClockFn clock_;
    std::vector<ArchivedTab> tabs_;
    bool retired_ = false;
};

} // namespace search::core
