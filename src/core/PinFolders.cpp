#include "core/PinFolders.hpp"

#include "core/JsonCompat.hpp"
#include "core/PinTree.hpp"
#include "core/Store.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>

namespace search::core {

namespace {

std::string utf8PrefixCodePoints(std::string_view s, size_t maxPoints) {
    size_t i = 0;
    size_t count = 0;
    while (i < s.size() && count < maxPoints) {
        const unsigned char b = static_cast<unsigned char>(s[i]);
        size_t adv = 1;
        if ((b & 0x80) == 0x00) adv = 1;
        else if ((b & 0xE0) == 0xC0) adv = 2;
        else if ((b & 0xF0) == 0xE0) adv = 3;
        else if ((b & 0xF8) == 0xF0) adv = 4;
        if (i + adv > s.size()) break;
        i += adv;
        ++count;
    }
    return std::string(s.substr(0, i));
}

#if defined(SEARCH_HAS_NLOHMANN_JSON)

bool decodeFeedItem(const nlohmann::json& j, models::FeedItem& out) {
    if (!j.is_object()) return false;
    const auto id = detail::optLenientUuid(j, "id");
    auto titleIt = j.find("title");
    const auto link = detail::optLenientUrlString(j, "link");
    if (!id || titleIt == j.end() || !titleIt->is_string() || !link) {
        return false;
    }
    out = models::FeedItem{};
    out.id = *id;
    out.title = titleIt->get<std::string>();
    out.link = *link;
    out.extraJson = detail::captureUnknownJson(j, {"id", "title", "link"});
    return true;
}

nlohmann::json encodeFeedItem(const models::FeedItem& item) {
    nlohmann::json j = detail::seedObjectFromExtra(item.extraJson, {"id", "title", "link"});
    j["id"] = item.id;
    j["title"] = item.title;
    j["link"] = item.link;
    return j;
}

bool decodePinFolder(const nlohmann::json& j, models::PinFolder& out) {
    if (!j.is_object()) return false;
    const auto id = detail::optLenientUuid(j, "id");
    auto nameIt = j.find("name");
    if (!id || nameIt == j.end() || !nameIt->is_string()) {
        return false;
    }

    out = models::PinFolder{};
    out.id = *id;
    out.name = nameIt->get<std::string>();
    out.parent = detail::optLenientUuid(j, "parent");
    out.collapsed = detail::optLenientBool(j, "collapsed").value_or(false);
    out.feed = detail::optLenientUrlString(j, "feed");

    if (out.feed) {
        if (auto itemsIt = j.find("items"); itemsIt != j.end() && itemsIt->is_array()) {
            std::vector<models::FeedItem> parsed;
            bool ok = true;
            for (const auto& itemJson : *itemsIt) {
                models::FeedItem fi;
                if (!decodeFeedItem(itemJson, fi)) {
                    ok = false;
                    break;
                }
                parsed.push_back(std::move(fi));
            }
            if (ok) out.items = std::move(parsed);
        }
    }

    out.extraJson = detail::captureUnknownJson(j, {"id", "name", "parent", "collapsed", "feed", "items"});
    return true;
}

nlohmann::json encodePinFolder(const models::PinFolder& f) {
    nlohmann::json j = detail::seedObjectFromExtra(
        f.extraJson, {"id", "name", "parent", "collapsed", "feed", "items"});
    j["id"] = f.id;
    j["name"] = f.name;
    if (f.parent) j["parent"] = *f.parent;
    j["collapsed"] = f.collapsed;
    if (f.feed) j["feed"] = *f.feed;
    if (f.items) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& item : *f.items) {
            arr.push_back(encodeFeedItem(item));
        }
        j["items"] = std::move(arr);
    }
    return j;
}

#endif

bool sameFeedItems(const std::optional<std::vector<models::FeedItem>>& a,
                   const std::optional<std::vector<models::FeedItem>>& b) {
    if (a.has_value() != b.has_value()) return false;
    if (!a) return true;
    if (a->size() != b->size()) return false;
    for (size_t i = 0; i < a->size(); ++i) {
        if ((*a)[i].id != (*b)[i].id || (*a)[i].title != (*b)[i].title ||
            (*a)[i].link != (*b)[i].link || (*a)[i].extraJson != (*b)[i].extraJson) {
            return false;
        }
    }
    return true;
}

bool sameFolderLists(const std::vector<models::PinFolder>& a,
                     const std::vector<models::PinFolder>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].id != b[i].id || a[i].name != b[i].name ||
            a[i].parent != b[i].parent || a[i].collapsed != b[i].collapsed ||
            a[i].feed != b[i].feed || a[i].extraJson != b[i].extraJson ||
            !sameFeedItems(a[i].items, b[i].items)) {
            return false;
        }
    }
    return true;
}

} // namespace

PinFolders::PinFolders(std::filesystem::path storageFile)
    : storageFile_(std::move(storageFile)) {
    if (!storageFile_.empty()) load();
}

std::string PinFolders::normSpaceKey(std::string_view id) {
    return models::normalizeUuid(id).value_or(std::string(id));
}

std::string PinFolders::capName(std::string_view raw, std::string_view fallbackIfEmpty) {
    size_t start = 0;
    while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start]))) ++start;
    size_t end = raw.size();
    while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1]))) --end;
    const std::string_view trimmed = raw.substr(start, end - start);
    if (trimmed.empty()) return std::string(fallbackIfEmpty);
    return utf8PrefixCodePoints(trimmed, models::PinFolder::maxNameLength);
}

PinFolders::DecodedData PinFolders::decode(std::string_view jsonText) {
    DecodedData out;
#if !defined(SEARCH_HAS_NLOHMANN_JSON)
    (void)jsonText;
    return out;
#else
    const auto root = nlohmann::json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
    if (!root.is_object()) return out;

    nlohmann::json extraRoot = nlohmann::json::object();
    for (auto it = root.begin(); it != root.end(); ++it) {
        const auto spaceId = models::normalizeUuid(it.key());
        if (!spaceId) {
            extraRoot[it.key()] = it.value();
            continue;
        }
        if (!it.value().is_array()) continue;
        std::vector<models::PinFolder> list;
        bool ok = true;
        for (const auto& fJson : it.value()) {
            models::PinFolder folder;
            if (!decodePinFolder(fJson, folder)) {
                ok = false;
                break;
            }
            list.push_back(std::move(folder));
        }
        if (ok && !list.empty()) {
            out.bySpace[*spaceId] = std::move(list);
        }
    }
    if (!extraRoot.empty()) out.rootExtraJson = extraRoot.dump();
    return out;
#endif
}

std::string PinFolders::encode(const DecodedData& data) {
#if !defined(SEARCH_HAS_NLOHMANN_JSON)
    (void)data;
    return "{}";
#else
    nlohmann::json root = detail::seedObjectFromExtra(data.rootExtraJson);
    for (const auto& [spaceId, folders] : data.bySpace) {
        if (folders.empty()) continue;
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& f : folders) {
            arr.push_back(encodePinFolder(f));
        }
        root[normSpaceKey(spaceId)] = std::move(arr);
    }
    return root.dump(2);
#endif
}

void PinFolders::load() {
    data_ = DecodedData{};
    if (storageFile_.empty() || !std::filesystem::exists(storageFile_)) return;
    std::ifstream in(storageFile_, std::ios::binary);
    if (!in) return;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    data_ = decode(raw);
}

void PinFolders::save(bool now) const {
    if (storageFile_.empty()) return;
    const DecodedData snapshot = data_;
    Disk::write(storageFile_, now, [snapshot]() -> std::optional<std::string> {
        return encode(snapshot);
    });
}

std::vector<models::PinFolder> PinFolders::spaceFolders(std::string_view spaceId) const {
    const auto it = data_.bySpace.find(normSpaceKey(spaceId));
    return it == data_.bySpace.end() ? std::vector<models::PinFolder>{} : it->second;
}

void PinFolders::set(std::string_view spaceId, std::vector<models::PinFolder> folders, bool always) {
    const std::string key = normSpaceKey(spaceId);
    auto clean = PinTree::sanitized(folders);
    const auto existing = spaceFolders(key);
    const bool changed = !sameFolderLists(existing, clean);
    if (!changed) {
        if (always && onChanged_) onChanged_();
        return;
    }
    if (clean.empty()) data_.bySpace.erase(key);
    else data_.bySpace[key] = std::move(clean);
    save(false);
    if (onChanged_) onChanged_();
}

void PinFolders::forget(std::string_view spaceId) {
    const std::string key = normSpaceKey(spaceId);
    if (data_.bySpace.erase(key) > 0) {
        save(false);
    }
}

} // namespace search::core
