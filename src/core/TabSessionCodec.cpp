#include "core/TabSessionCodec.hpp"

#include "core/JsonCompat.hpp"
#include "core/Store.hpp"

#include <fstream>
#include <unordered_map>
#include <unordered_set>

namespace search::core {

namespace {

#if defined(SEARCH_HAS_NLOHMANN_JSON)

bool decodeEntry(const nlohmann::json& j, models::SessionEntry& out) {
    if (!j.is_object()) return false;
    auto urlIt = j.find("url");
    auto titleIt = j.find("title");
    if (urlIt == j.end() || !urlIt->is_string() ||
        titleIt == j.end() || !titleIt->is_string()) {
        return false;
    }
    const std::string& url = urlIt->get_ref<const std::string&>();

    out = models::SessionEntry{};
    out.url = url;
    out.title = titleIt->get<std::string>();

    if (!detail::strictOptString(j, "pin", out.pin)) return false;
    if (!detail::strictOptString(j, "name", out.name)) return false;
    if (!detail::strictOptString(j, "home", out.home)) return false;

    out.groupID = detail::optLenientUuid(j, "groupID");
    out.pinID = detail::optLenientUuid(j, "pinID");
    out.touched = detail::optLenientFiniteDouble(j, "touched");
    out.letGo = detail::optLenientFiniteDouble(j, "letGo");
    out.listed = detail::optLenientBool(j, "listed");
    out.muted = detail::optLenientBool(j, "muted").value_or(false);
    out.twinID = detail::optLenientUuid(j, "twinID");
    out.lifted = detail::optLenientUuid(j, "lifted");
    out.unseen = detail::optLenientBool(j, "unseen");

    out.extraJson = detail::captureUnknownJson(
        j,
        {"url", "title", "pin", "name", "home", "groupID", "pinID", "touched",
         "letGo", "listed", "muted", "twinID", "lifted", "unseen"},
        {"keepsake"});
    return true;
}

nlohmann::json encodeEntry(const models::SessionEntry& e) {
    nlohmann::json j = detail::seedObjectFromExtra(
        e.extraJson,
        {"url", "title", "pin", "name", "home", "groupID", "pinID", "touched",
         "letGo", "listed", "muted", "twinID", "lifted", "unseen"},
        {"keepsake"});
    j["url"] = e.url;
    j["title"] = e.title;
    if (e.pin) j["pin"] = *e.pin;
    if (e.name) j["name"] = *e.name;
    if (e.home) j["home"] = *e.home;
    if (e.groupID) j["groupID"] = *e.groupID;
    if (e.pinID) j["pinID"] = *e.pinID;
    if (e.touched) j["touched"] = *e.touched;
    if (e.letGo) j["letGo"] = *e.letGo;
    if (e.listed) j["listed"] = *e.listed;
    j["muted"] = e.muted;
    if (e.twinID) j["twinID"] = *e.twinID;
    if (e.lifted) j["lifted"] = *e.lifted;
    if (e.unseen) j["unseen"] = *e.unseen;
    return j;
}

bool decodeGroup(const nlohmann::json& j, models::TabGroup& out) {
    if (!j.is_object()) return false;
    const auto id = detail::optLenientUuid(j, "id");
    auto nameIt = j.find("name");
    if (!id || nameIt == j.end() || !nameIt->is_string()) return false;

    out = models::TabGroup{};
    out.id = *id;
    out.name = nameIt->get<std::string>();
    out.collapsed = detail::optLenientBool(j, "collapsed").value_or(false);
    out.colour = detail::optLenientInt(j, "colour");
    out.extraJson = detail::captureUnknownJson(j, {"id", "name", "collapsed", "colour"});
    return true;
}

nlohmann::json encodeGroup(const models::TabGroup& g) {
    nlohmann::json j = detail::seedObjectFromExtra(g.extraJson, {"id", "name", "collapsed", "colour"});
    j["id"] = g.id;
    j["name"] = g.name;
    j["collapsed"] = g.collapsed;
    if (g.colour) j["colour"] = *g.colour;
    return j;
}

std::vector<double> evenSizes(size_t count) {
    const size_t n = std::max<size_t>(1, count);
    return std::vector<double>(count, 1.0 / static_cast<double>(n));
}

bool decodeSplit(const nlohmann::json& j, models::SessionSplit& out) {
    if (!j.is_object()) return false;
    out = models::SessionSplit{};

    bool validTabs = false;
    if (auto tabsIt = j.find("tabs"); tabsIt != j.end() && tabsIt->is_array()) {
        validTabs = true;
        for (const auto& item : *tabsIt) {
            if (!item.is_number_integer()) {
                validTabs = false;
                out.tabs.clear();
                break;
            }
            out.tabs.push_back(item.get<int>());
        }
    }

    if (validTabs) {
        bool validSizes = false;
        if (auto sizesIt = j.find("sizes"); sizesIt != j.end() && sizesIt->is_array()) {
            validSizes = true;
            for (const auto& sv : *sizesIt) {
                if (!sv.is_number() || !std::isfinite(sv.get<double>())) {
                    validSizes = false;
                    out.sizes.clear();
                    break;
                }
                out.sizes.push_back(sv.get<double>());
            }
        }
        if (!validSizes) {
            out.sizes = evenSizes(out.tabs.size());
        }
    } else {
        const auto left = detail::optLenientInt(j, "left");
        const auto right = detail::optLenientInt(j, "right");
        if (!left || !right) return false;
        const double fraction = detail::optLenientFiniteDouble(j, "fraction").value_or(0.5);
        out.tabs = {*left, *right};
        out.sizes = {fraction, 1.0 - fraction};
    }

    if (auto axIt = j.find("axis"); axIt != j.end() && axIt->is_string() &&
        axIt->get_ref<const std::string&>() == "vertical") {
        out.axis = models::TabSplit::Axis::Vertical;
    } else {
        out.axis = models::TabSplit::Axis::Horizontal;
    }
    out.focused = detail::optLenientInt(j, "focused");
    out.extraJson = detail::captureUnknownJson(
        j, {"tabs", "axis", "sizes", "focused"}, {"left", "right", "fraction"});
    return true;
}

nlohmann::json encodeSplit(const models::SessionSplit& s) {
    nlohmann::json j = detail::seedObjectFromExtra(
        s.extraJson, {"tabs", "axis", "sizes", "focused"}, {"left", "right", "fraction"});
    j["tabs"] = s.tabs;
    j["axis"] = (s.axis == models::TabSplit::Axis::Vertical) ? "vertical" : "horizontal";
    j["sizes"] = s.sizes;
    if (s.focused) j["focused"] = *s.focused;
    return j;
}

#endif

} // namespace

std::string TabSessionCodec::newUuid() {
    return detail::makeUppercaseUuid();
}

std::wstring TabSessionCodec::storageFileName(std::string_view spaceId) {
    if (spaceId.empty() || spaceId == models::Space::firstID) {
        return L"session.json";
    }
    const std::string normalized = models::normalizeUuid(spaceId).value_or(std::string(spaceId));
    return L"session-" + std::wstring(normalized.begin(), normalized.end()) + L".json";
}

std::optional<models::SessionShape> TabSessionCodec::decode(std::string_view jsonText) {
#if !defined(SEARCH_HAS_NLOHMANN_JSON)
    (void)jsonText;
    return std::nullopt;
#else
    const auto j = nlohmann::json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
    if (!j.is_object()) return std::nullopt;

    auto tabsIt = j.find("tabs");
    auto activeIt = j.find("active");
    if (tabsIt == j.end() || !tabsIt->is_array() ||
        activeIt == j.end() || !activeIt->is_number_integer()) {
        return std::nullopt;
    }

    models::SessionShape shape;
    shape.active = activeIt->get<int>();
    shape.tabs.reserve(tabsIt->size());
    for (const auto& entryJson : *tabsIt) {
        models::SessionEntry e;
        if (!decodeEntry(entryJson, e)) return std::nullopt;
        shape.tabs.push_back(std::move(e));
    }

    if (auto groupsIt = j.find("groups"); groupsIt != j.end() && groupsIt->is_array()) {
        std::vector<models::TabGroup> decodedGroups;
        bool ok = true;
        for (const auto& gJson : *groupsIt) {
            models::TabGroup g;
            if (!decodeGroup(gJson, g)) {
                ok = false;
                break;
            }
            decodedGroups.push_back(std::move(g));
        }
        if (ok) shape.groups = std::move(decodedGroups);
    }

    if (auto splitsIt = j.find("splits"); splitsIt != j.end() && splitsIt->is_array()) {
        std::vector<models::SessionSplit> decodedSplits;
        bool ok = true;
        for (const auto& sJson : *splitsIt) {
            models::SessionSplit s;
            if (!decodeSplit(sJson, s)) {
                ok = false;
                break;
            }
            decodedSplits.push_back(std::move(s));
        }
        if (ok) shape.splits = std::move(decodedSplits);
    }

    shape.extraJson = detail::captureUnknownJson(j, {"tabs", "active", "groups", "splits"});
    return shape;
#endif
}

std::string TabSessionCodec::encode(const models::SessionShape& shape) {
#if !defined(SEARCH_HAS_NLOHMANN_JSON)
    (void)shape;
    return "{}";
#else
    nlohmann::json j = detail::seedObjectFromExtra(shape.extraJson, {"tabs", "active", "groups", "splits"});
    nlohmann::json tabs = nlohmann::json::array();
    for (const auto& e : shape.tabs) {
        tabs.push_back(encodeEntry(e));
    }
    j["tabs"] = std::move(tabs);
    j["active"] = shape.active;

    if (shape.groups) {
        nlohmann::json groups = nlohmann::json::array();
        for (const auto& g : *shape.groups) {
            groups.push_back(encodeGroup(g));
        }
        j["groups"] = std::move(groups);
    }

    nlohmann::json splits = nlohmann::json::array();
    for (const auto& s : shape.splits) {
        splits.push_back(encodeSplit(s));
    }
    j["splits"] = std::move(splits);
    return j.dump(2);
#endif
}

models::SessionShape TabSessionCodec::load(const std::filesystem::path& file) {
    if (file.empty() || !std::filesystem::exists(file)) {
        return models::SessionShape{};
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        Store::quarantine(file);
        return models::SessionShape{};
    }
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    if (auto decoded = decode(raw)) {
        return *decoded;
    }
    Store::quarantine(file);
    return models::SessionShape{};
}

void TabSessionCodec::save(const std::filesystem::path& file, const models::SessionShape& shape, bool now) {
    if (file.empty()) return;
    Disk::write(file, now, [shape]() -> std::optional<std::string> {
        return encode(shape);
    });
}

void TabSessionCodec::erase(const std::filesystem::path& file, std::string_view spaceId) {
    if (file.empty() || spaceId.empty() || spaceId == models::Space::firstID) return;
    Disk::remove(file);
}

models::SessionShape TabSessionCodec::fresh(const models::SessionShape& shape) {
    std::unordered_set<std::string> groupIDs;
    if (shape.groups) {
        for (const auto& g : *shape.groups) {
            groupIDs.insert(g.id);
        }
    }

    models::SessionShape out;
    out.active = -1;
    out.extraJson = shape.extraJson;

    std::unordered_map<int, int> remapped;
    std::unordered_set<std::string> usedGroups;
    for (size_t i = 0; i < shape.tabs.size(); ++i) {
        const auto& entry = shape.tabs[i];
        const bool inKnownGroup = entry.groupID && groupIDs.contains(*entry.groupID);
        if (entry.pin.has_value() || entry.name.has_value() || inKnownGroup) {
            remapped[static_cast<int>(i)] = static_cast<int>(out.tabs.size());
            out.tabs.push_back(entry);
            if (inKnownGroup) usedGroups.insert(*entry.groupID);
        }
    }

    if (shape.groups) {
        std::vector<models::TabGroup> keptGroups;
        for (const auto& g : *shape.groups) {
            if (usedGroups.contains(g.id)) keptGroups.push_back(g);
        }
        if (!keptGroups.empty()) {
            out.groups = std::move(keptGroups);
        }
    }

    for (const auto& split : shape.splits) {
        models::SessionSplit nextSplit = split;
        nextSplit.tabs.clear();
        bool allSurvived = !split.tabs.empty();
        for (int oldIdx : split.tabs) {
            const auto it = remapped.find(oldIdx);
            if (it == remapped.end()) {
                allSurvived = false;
                break;
            }
            nextSplit.tabs.push_back(it->second);
        }
        if (!allSurvived) continue;
        if (split.focused) {
            const auto it = remapped.find(*split.focused);
            nextSplit.focused = (it != remapped.end()) ? std::optional<int>(it->second) : std::nullopt;
        }
        out.splits.push_back(std::move(nextSplit));
    }

    return out;
}

bool TabSessionCodec::shouldWriteFresh(const models::SessionShape& raw,
                                       const models::SessionShape& freshShape) noexcept {
    return freshShape.tabs.size() != raw.tabs.size() || raw.active >= 0;
}

} // namespace search::core
