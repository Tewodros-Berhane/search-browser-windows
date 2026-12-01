#pragma once

#include "core/Models.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace search::core {

/// Space-scoped pin folder and live-folder storage (`PinFolders.swift` parity).
/// Skips unreadable per-space entries cleanly without dropping healthy sibling scopes or quarantining.
class PinFolders {
public:
    static constexpr const wchar_t* storageFileName = L"pin-folders.json";

    struct DecodedData {
        std::unordered_map<std::string, std::vector<models::PinFolder>> bySpace;
        std::string rootExtraJson;
    };

    PinFolders() = default;
    explicit PinFolders(std::filesystem::path storageFile);

    static DecodedData decode(std::string_view jsonText);
    static std::string encode(const DecodedData& data);

    /// Trims whitespace/newlines and caps length to `PinFolder::maxNameLength` (200 chars).
    static std::string capName(std::string_view raw, std::string_view fallbackIfEmpty = {});

    void load();
    void save(bool now = false) const;

    std::vector<models::PinFolder> spaceFolders(std::string_view spaceId) const;

    /// Runs `PinTree::sanitized(folders)` before storing; if empty, erases space.
    /// `always = true` still fires `onChanged` even when list did not change.
    void set(std::string_view spaceId, std::vector<models::PinFolder> folders, bool always = false);
    void forget(std::string_view spaceId);

    const DecodedData& data() const noexcept { return data_; }
    void setOnChanged(std::function<void()> cb) { onChanged_ = std::move(cb); }

private:
    static std::string normSpaceKey(std::string_view id);

    std::filesystem::path storageFile_;
    DecodedData data_;
    std::function<void()> onChanged_;
};

} // namespace search::core
