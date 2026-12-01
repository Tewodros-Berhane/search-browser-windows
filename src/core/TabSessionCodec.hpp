#pragma once

#include "core/Models.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace search::core {

/// Pure session codec, backward-compatible split/entry decoding, and `fresh(shape)` policy (`Session.swift` parity).
/// Live session persistence/restoration remains staged to G7 (`start.fresh` activation deferred to G7).
class TabSessionCodec {
public:
    static constexpr double kAppleEpochOffset = 978307200.0;

    static constexpr double appleFromUnix(double unixSeconds) noexcept {
        return unixSeconds - kAppleEpochOffset;
    }
    static constexpr double unixFromApple(double appleSeconds) noexcept {
        return appleSeconds + kAppleEpochOffset;
    }

    static std::string newUuid();
    static std::wstring storageFileName(std::string_view spaceId);

    static std::optional<models::SessionShape> decode(std::string_view jsonText);
    static std::string encode(const models::SessionShape& shape);

    static models::SessionShape load(const std::filesystem::path& file);
    static void save(const std::filesystem::path& file, const models::SessionShape& shape, bool now = true);
    static void erase(const std::filesystem::path& file, std::string_view spaceId);

    /// Strips unpinned/unnamed/ungrouped entries on `start.fresh`, keeps splits whose tabs all survived, sets `active = -1`.
    static models::SessionShape fresh(const models::SessionShape& shape);
    static bool shouldWriteFresh(const models::SessionShape& raw, const models::SessionShape& freshShape) noexcept;
};

} // namespace search::core
