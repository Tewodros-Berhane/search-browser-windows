#pragma once

#include "core/Models.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace search::core {

/// Pin definitions store, profile-scoped `shared`/`shared:<UUID>` buckets, legacy Session migration,
/// and pure shared-pin list operations (`Pins.swift` & `SharedPinsTests.swift` parity).
class Pins {
public:
    static constexpr const char* sharedKey = "shared";
    static constexpr const wchar_t* storageFileName = L"pins.json";

    struct DecodedData {
        std::unordered_map<std::string, std::vector<models::PinDef>> bySpace;
        std::unordered_map<std::string, std::vector<models::PinDef>> sharedByProfile;
        std::string rootExtraJson;
    };

    struct SplitResult {
        std::vector<models::PinDef> own;
        std::vector<models::PinDef> shared;
    };

    Pins() = default;
    explicit Pins(std::filesystem::path storageFile,
                  const std::vector<std::string>& legacySpaceIds = {},
                  std::filesystem::path sessionDir = {});

    static std::string sharedStorageKey(std::string_view profileId);

    static std::optional<DecodedData> decode(std::string_view jsonText);
    static std::string encode(const DecodedData& data);

    /// Reads `pins.json`, falling back to `TabSessionCodec` migration across `legacySpaceIds` when missing/invalid.
    void load(const std::vector<std::string>& legacySpaceIds = {},
              const std::filesystem::path& sessionDir = {});
    void save(bool now = false) const;

    std::vector<models::PinDef> spacePins(std::string_view spaceId) const;
    std::vector<models::PinDef> sharedPins(std::string_view profileId = models::Profile::personalID) const;

    void setSpacePins(std::string_view spaceId, std::vector<models::PinDef> defs);
    /// Empty `defs` removes the profile's shared bucket (never writes empty shared arrays). Returns true if changed.
    bool setSharedPins(std::string_view profileId, std::vector<models::PinDef> defs);
    void forgetSpace(std::string_view spaceId);
    void forgetProfile(std::string_view profileId);

    const DecodedData& data() const noexcept { return data_; }

    // --- Pure Shared-Pin Transformations (`Pins.swift` / `SharedPinsTests.swift`) ---
    static bool share(std::string_view pinId,
                      std::vector<models::PinDef>& own,
                      std::vector<models::PinDef>& shared);
    static bool unshare(std::string_view pinId,
                        std::vector<models::PinDef>& own,
                        std::vector<models::PinDef>& shared);
    static SplitResult split(const std::vector<models::PinDef>& defs,
                             const std::unordered_set<std::string>& sharedIds);
    static std::vector<models::PinDef> row(const std::vector<models::PinDef>& own,
                                           const std::vector<models::PinDef>& shared,
                                           bool showingShared);
    static std::optional<std::vector<models::PinDef>> sharedToWrite(
        const std::vector<models::PinDef>& rowShared,
        bool showingShared);

    void setOnChanged(std::function<void()> cb) { onChanged_ = std::move(cb); }

private:
    static std::string normSpaceKey(std::string_view id);

    std::filesystem::path storageFile_;
    DecodedData data_;
    std::function<void()> onChanged_;
};

} // namespace search::core
