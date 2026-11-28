#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search::core {

/// Non-destructive JSON preference store (`prefs.json`) backed by `Disk` (Store.settings + Prefs.swift parity).
/// Preserves unknown keys and unrecognized values from newer Search versions across reads and writes.
class PrefsStore {
public:
    explicit PrefsStore(std::filesystem::path filePath);
    PrefsStore();

    const std::filesystem::path& path() const noexcept { return path_; }

    /// Re-reads `prefs.json` from disk, quarantining corrupt/non-object files.
    /// Returns true if the in-memory JSON changed.
    bool reload();

    /// Flushes current preferences synchronously to disk.
    void flush();

    bool contains(std::string_view key) const;

    std::optional<bool> getBool(std::string_view key) const;
    std::optional<int> getInt(std::string_view key) const;
    std::optional<double> getDouble(std::string_view key) const;
    std::optional<std::string> getString(std::string_view key) const;
    std::optional<std::vector<std::string>> getStringArray(std::string_view key) const;
    std::optional<nlohmann::json> getRaw(std::string_view key) const;

    bool boolOr(std::string_view key, bool fallback = false) const;
    int intOr(std::string_view key, int fallback = 0) const;

    void setBool(std::string_view key, bool value);
    void setInt(std::string_view key, int value);
    void setDouble(std::string_view key, double value);
    void setString(std::string_view key, std::string value);
    void setStringArray(std::string_view key, const std::vector<std::string>& value);
    void setRaw(std::string_view key, nlohmann::json value);

    void remove(std::string_view key);

private:
    void loadFromDisk();
    void scheduleSaveLocked(bool now = false);

    std::filesystem::path path_;
    mutable std::mutex mutex_;
    nlohmann::json data_ = nlohmann::json::object();
};

} // namespace search::core
