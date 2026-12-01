#include "core/Pins.hpp"

#include "core/JsonCompat.hpp"
#include "core/Store.hpp"
#include "core/TabSessionCodec.hpp"

#include <algorithm>
#include <fstream>

namespace search::core {

namespace {

#if defined(SEARCH_HAS_NLOHMANN_JSON)

bool decodePinDef(const nlohmann::json& j, models::PinDef& out) {
    if (!j.is_object()) return false;
    const auto id = detail::optLenientUuid(j, "id");
    auto letterIt = j.find("letter");
    auto homeIt = j.find("home");
    auto titleIt = j.find("title");
    if (!id ||
        letterIt == j.end() || !letterIt->is_string() ||
        homeIt == j.end() || !homeIt->is_string() ||
        titleIt == j.end() || !titleIt->is_string()) {
        return false;
    }

    out = models::PinDef{};
    out.id = *id;
    out.letter = letterIt->get<std::string>();
    out.home = homeIt->get<std::string>();
    out.title = titleIt->get<std::string>();

    if (!detail::strictOptString(j, "name", out.name)) return false;
    out.listed = detail::optLenientBool(j, "listed");
    out.folder = detail::optLenientUuid(j, "folder");
    out.pair = detail::optLenientUuid(j, "pair");
    out.titled = detail::optLenientBool(j, "titled");
    out.extraJson = detail::captureUnknownJson(
        j, {"id", "letter", "home", "title", "name", "listed", "folder", "pair", "titled"});
    return true;
}

nlohmann::json encodePinDef(const models::PinDef& p) {
    nlohmann::json j = detail::seedObjectFromExtra(
        p.extraJson, {"id", "letter", "home", "title", "name", "listed", "folder", "pair", "titled"});
    j["id"] = p.id;
    j["letter"] = p.letter;
    j["home"] = p.home;
    j["title"] = p.title;
    if (p.name) j["name"] = *p.name;
    if (p.listed) j["listed"] = *p.listed;
    if (p.folder) j["folder"] = *p.folder;
    if (p.pair) j["pair"] = *p.pair;
    if (p.titled) j["titled"] = *p.titled;
    return j;
}

bool decodePinArray(const nlohmann::json& arr, std::vector<models::PinDef>& out) {
    if (!arr.is_array()) return false;
    std::vector<models::PinDef> parsed;
    parsed.reserve(arr.size());
    for (const auto& item : arr) {
        models::PinDef def;
        if (!decodePinDef(item, def)) return false;
        parsed.push_back(std::move(def));
    }
    out = std::move(parsed);
    return true;
}

#endif

} // namespace

Pins::Pins(std::filesystem::path storageFile,
           const std::vector<std::string>& legacySpaceIds,
           std::filesystem::path sessionDir)
    : storageFile_(std::move(storageFile)) {
    if (!storageFile_.empty()) {
        load(legacySpaceIds, sessionDir);
    }
}

std::string Pins::normSpaceKey(std::string_view id) {
    return models::normalizeUuid(id).value_or(std::string(id));
}

std::string Pins::sharedStorageKey(std::string_view profileId) {
    if (profileId.empty() || profileId == models::Profile::personalID) {
        return sharedKey;
    }
    return std::string(sharedKey) + ":" + normSpaceKey(profileId);
}

std::optional<Pins::DecodedData> Pins::decode(std::string_view jsonText) {
#if !defined(SEARCH_HAS_NLOHMANN_JSON)
    (void)jsonText;
    return std::nullopt;
#else
    const auto root = nlohmann::json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
    if (!root.is_object()) return std::nullopt;

    DecodedData data;
    nlohmann::json extraRoot = nlohmann::json::object();

    for (auto it = root.begin(); it != root.end(); ++it) {
        const std::string& key = it.key();
        if (key == sharedKey) {
            std::vector<models::PinDef> list;
            if (!decodePinArray(it.value(), list)) return std::nullopt;
            if (!list.empty()) data.sharedByProfile[models::Profile::personalID] = std::move(list);
            continue;
        }
        constexpr std::string_view prefix = "shared:";
        if (key.starts_with(prefix)) {
            if (const auto profUuid = models::normalizeUuid(std::string_view(key).substr(prefix.size()))) {
                std::vector<models::PinDef> list;
                if (!decodePinArray(it.value(), list)) return std::nullopt;
                if (!list.empty()) data.sharedByProfile[*profUuid] = std::move(list);
                continue;
            }
        }
        if (const auto spaceUuid = models::normalizeUuid(key)) {
            std::vector<models::PinDef> list;
            if (!decodePinArray(it.value(), list)) return std::nullopt;
            data.bySpace[*spaceUuid] = std::move(list);
            continue;
        }
        extraRoot[key] = it.value();
    }

    if (!extraRoot.empty()) {
        data.rootExtraJson = extraRoot.dump();
    }
    return data;
#endif
}

std::string Pins::encode(const DecodedData& data) {
#if !defined(SEARCH_HAS_NLOHMANN_JSON)
    (void)data;
    return "{}";
#else
    nlohmann::json root = detail::seedObjectFromExtra(data.rootExtraJson);

    for (const auto& [spaceId, defs] : data.bySpace) {
        if (defs.empty()) continue;
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& d : defs) arr.push_back(encodePinDef(d));
        root[normSpaceKey(spaceId)] = std::move(arr);
    }

    for (const auto& [profileId, defs] : data.sharedByProfile) {
        if (defs.empty()) continue;
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& d : defs) arr.push_back(encodePinDef(d));
        root[sharedStorageKey(profileId)] = std::move(arr);
    }

    return root.dump(2);
#endif
}

void Pins::load(const std::vector<std::string>& legacySpaceIds,
                const std::filesystem::path& sessionDir) {
    data_ = DecodedData{};
    if (!storageFile_.empty() && std::filesystem::exists(storageFile_)) {
        std::ifstream in(storageFile_, std::ios::binary);
        if (in) {
            std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            in.close();
            if (auto decoded = decode(raw)) {
                data_ = std::move(*decoded);
                return;
            }
        }
    }

    if (!legacySpaceIds.empty() && !sessionDir.empty()) {
        bool migratedAny = false;
        for (const auto& sid : legacySpaceIds) {
            const auto sessPath = sessionDir / TabSessionCodec::storageFileName(sid);
            if (!std::filesystem::exists(sessPath)) continue;
            const auto shape = TabSessionCodec::load(sessPath);
            std::vector<models::PinDef> defs;
            for (const auto& e : shape.tabs) {
                if (!e.pin) continue;
                models::PinDef def;
                def.id = e.pinID.value_or(TabSessionCodec::newUuid());
                def.letter = *e.pin;
                def.home = e.home.value_or(e.url);
                def.title = e.title;
                def.name = e.name;
                defs.push_back(std::move(def));
            }
            if (!defs.empty()) {
                data_.bySpace[normSpaceKey(sid)] = std::move(defs);
                migratedAny = true;
            }
        }
        if (migratedAny) {
            save(true);
        }
    }
}

void Pins::save(bool now) const {
    if (storageFile_.empty()) return;
    const DecodedData snapshot = data_;
    Disk::write(storageFile_, now, [snapshot]() -> std::optional<std::string> {
        return encode(snapshot);
    });
}

std::vector<models::PinDef> Pins::spacePins(std::string_view spaceId) const {
    const auto it = data_.bySpace.find(normSpaceKey(spaceId));
    return it == data_.bySpace.end() ? std::vector<models::PinDef>{} : it->second;
}

std::vector<models::PinDef> Pins::sharedPins(std::string_view profileId) const {
    const std::string key = profileId.empty() ? std::string(models::Profile::personalID)
                                              : normSpaceKey(profileId);
    const auto it = data_.sharedByProfile.find(key);
    return it == data_.sharedByProfile.end() ? std::vector<models::PinDef>{} : it->second;
}

void Pins::setSpacePins(std::string_view spaceId, std::vector<models::PinDef> defs) {
    const std::string key = normSpaceKey(spaceId);
    const auto it = data_.bySpace.find(key);
    const std::vector<models::PinDef> existing =
        (it == data_.bySpace.end()) ? std::vector<models::PinDef>{} : it->second;
    if (existing == defs) return;
    if (defs.empty()) data_.bySpace.erase(key);
    else data_.bySpace[key] = std::move(defs);
    save(false);
    if (onChanged_) onChanged_();
}

bool Pins::setSharedPins(std::string_view profileId, std::vector<models::PinDef> defs) {
    const std::string key = profileId.empty() ? std::string(models::Profile::personalID)
                                              : normSpaceKey(profileId);
    const auto it = data_.sharedByProfile.find(key);
    const std::vector<models::PinDef> existing =
        (it == data_.sharedByProfile.end()) ? std::vector<models::PinDef>{} : it->second;
    if (existing == defs) return false;
    if (defs.empty()) data_.sharedByProfile.erase(key);
    else data_.sharedByProfile[key] = std::move(defs);
    save(false);
    if (onChanged_) onChanged_();
    return true;
}

void Pins::forgetSpace(std::string_view spaceId) {
    if (data_.bySpace.erase(normSpaceKey(spaceId)) > 0) {
        save(false);
    }
}

void Pins::forgetProfile(std::string_view profileId) {
    const std::string key = profileId.empty() ? std::string(models::Profile::personalID)
                                              : normSpaceKey(profileId);
    if (data_.sharedByProfile.erase(key) > 0) {
        save(false);
    }
}

bool Pins::share(std::string_view pinId,
                 std::vector<models::PinDef>& own,
                 std::vector<models::PinDef>& shared) {
    const auto it = std::find_if(own.begin(), own.end(), [&](const models::PinDef& d) {
        return d.id == pinId;
    });
    if (it == own.end()) return false;
    models::PinDef moved = std::move(*it);
    moved.folder.reset();
    own.erase(it);
    shared.push_back(std::move(moved));
    return true;
}

bool Pins::unshare(std::string_view pinId,
                   std::vector<models::PinDef>& own,
                   std::vector<models::PinDef>& shared) {
    const auto it = std::find_if(shared.begin(), shared.end(), [&](const models::PinDef& d) {
        return d.id == pinId;
    });
    if (it == shared.end()) return false;
    models::PinDef moved = std::move(*it);
    shared.erase(it);
    own.insert(own.begin(), std::move(moved));
    return true;
}

Pins::SplitResult Pins::split(const std::vector<models::PinDef>& defs,
                              const std::unordered_set<std::string>& sharedIds) {
    SplitResult out;
    for (const auto& d : defs) {
        if (sharedIds.contains(d.id)) out.shared.push_back(d);
        else out.own.push_back(d);
    }
    return out;
}

std::vector<models::PinDef> Pins::row(const std::vector<models::PinDef>& own,
                                      const std::vector<models::PinDef>& shared,
                                      bool showingShared) {
    if (!showingShared) return own;
    std::unordered_set<std::string> sharedIds;
    sharedIds.reserve(shared.size());
    for (const auto& s : shared) sharedIds.insert(s.id);

    std::vector<models::PinDef> out = shared;
    for (const auto& d : own) {
        if (!sharedIds.contains(d.id)) out.push_back(d);
    }
    return out;
}

std::optional<std::vector<models::PinDef>> Pins::sharedToWrite(
    const std::vector<models::PinDef>& rowShared,
    bool showingShared) {
    if (!showingShared || rowShared.empty()) return std::nullopt;
    return rowShared;
}

} // namespace search::core
