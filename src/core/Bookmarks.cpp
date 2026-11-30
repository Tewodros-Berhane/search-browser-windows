#include "core/Bookmarks.hpp"
#include "core/Address.hpp"
#include "core/Fuzzy.hpp"
#include "core/History.hpp"
#include "core/PrefsStore.hpp"
#include "core/Store.hpp"

#include <windows.h>
#include <objbase.h>
#if defined(SEARCH_HAS_NLOHMANN_JSON)
#include <nlohmann/json.hpp>
#endif

#include <algorithm>
#include <cctype>
#include <fstream>
#include <unordered_set>

namespace search::core {

namespace {

std::string decodeHtmlEntities(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') {
            out.push_back(s[i]);
            continue;
        }
        const size_t semi = s.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 12) {
            out.push_back(s[i]);
            continue;
        }
        const std::string_view ent = s.substr(i + 1, semi - i - 1);
        const std::string low = Fuzzy::toLowerAscii(ent);
        if (low == "lt") out.push_back('<');
        else if (low == "gt") out.push_back('>');
        else if (low == "quot") out.push_back('"');
        else if (low == "apos" || low == "#39") out.push_back('\'');
        else if (low == "nbsp") out.push_back(' ');
        else if (low == "amp") out.push_back('&');
        else if (low.starts_with('#')) {
            uint32_t cp = 0;
            bool ok = false;
            if (low.size() > 2 && low[1] == 'x') {
                ok = true;
                for (size_t k = 2; k < low.size(); ++k) {
                    const char c = low[k];
                    cp <<= 4;
                    if (c >= '0' && c <= '9') cp |= static_cast<uint32_t>(c - '0');
                    else if (c >= 'a' && c <= 'f') cp |= static_cast<uint32_t>(10 + c - 'a');
                    else { ok = false; break; }
                }
            } else if (low.size() > 1) {
                ok = true;
                for (size_t k = 1; k < low.size(); ++k) {
                    const char c = low[k];
                    if (c < '0' || c > '9') { ok = false; break; }
                    cp = cp * 10 + static_cast<uint32_t>(c - '0');
                }
            }
            if (ok && cp > 0 && cp <= 0x10FFFF) {
                if (cp < 0x80) out.push_back(static_cast<char>(cp));
                else if (cp < 0x800) {
                    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                } else if (cp < 0x10000) {
                    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                } else {
                    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
            } else {
                out.push_back('&');
                continue;
            }
        } else {
            out.push_back('&');
            continue;
        }
        i = semi;
    }
    return out;
}

std::optional<std::string> htmlAttribute(std::string_view tag, std::string_view attrLower) {
    const std::string lower = Fuzzy::toLowerAscii(tag);
    size_t pos = 0;
    while (pos < lower.size()) {
        const size_t idx = lower.find(attrLower, pos);
        if (idx == std::string::npos) return std::nullopt;
        if (idx > 0 && std::isalnum(static_cast<unsigned char>(lower[idx - 1]))) {
            pos = idx + 1;
            continue;
        }
        size_t cur = idx + attrLower.size();
        while (cur < lower.size() && std::isspace(static_cast<unsigned char>(lower[cur]))) ++cur;
        if (cur >= lower.size() || lower[cur] != '=') {
            pos = idx + 1;
            continue;
        }
        ++cur;
        while (cur < lower.size() && std::isspace(static_cast<unsigned char>(lower[cur]))) ++cur;
        if (cur >= tag.size()) return std::nullopt;
        const char q = tag[cur];
        if (q == '"' || q == '\'') {
            ++cur;
            const size_t endQ = tag.find(q, cur);
            if (endQ == std::string_view::npos) return std::nullopt;
            return decodeHtmlEntities(tag.substr(cur, endQ - cur));
        }
        size_t endU = cur;
        while (endU < tag.size() && !std::isspace(static_cast<unsigned char>(tag[endU])) && tag[endU] != '>') ++endU;
        return decodeHtmlEntities(tag.substr(cur, endU - cur));
    }
    return std::nullopt;
}

std::string stripTagsAndDecode(std::string_view s) {
    std::string raw;
    bool inTag = false;
    for (char c : s) {
        if (c == '<') inTag = true;
        else if (c == '>') inTag = false;
        else if (!inTag) raw.push_back(c);
    }
    return Fuzzy::trimWhitespace(decodeHtmlEntities(raw));
}

bool containsId(const models::Bookmark& node, std::string_view id) {
    if (node.id == id) return true;
    if (node.children) {
        for (const auto& c : *node.children) {
            if (containsId(c, id)) return true;
        }
    }
    return false;
}

const models::Bookmark* findInTree(const std::vector<models::Bookmark>& list, std::string_view id) {
    for (const auto& n : list) {
        if (n.id == id) return &n;
        if (n.children) {
            if (const auto* f = findInTree(*n.children, id)) return f;
        }
    }
    return nullptr;
}

models::Bookmark* findInTreeMut(std::vector<models::Bookmark>& list, std::string_view id) {
    for (auto& n : list) {
        if (n.id == id) return &n;
        if (n.children) {
            if (auto* f = findInTreeMut(*n.children, id)) return f;
        }
    }
    return nullptr;
}

bool containsUrlInTree(const std::vector<models::Bookmark>& list, std::string_view url) {
    for (const auto& n : list) {
        if (n.url && *n.url == url) return true;
        if (n.children && containsUrlInTree(*n.children, url)) return true;
    }
    return false;
}

std::optional<models::Bookmark> detachById(std::vector<models::Bookmark>& list,
                                           std::string_view id,
                                           std::optional<std::string>& outParentId,
                                           size_t& outIndex,
                                           std::optional<std::string> currentParent) {
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].id == id) {
            outParentId = currentParent;
            outIndex = i;
            models::Bookmark item = std::move(list[i]);
            list.erase(list.begin() + static_cast<ptrdiff_t>(i));
            return item;
        }
        if (list[i].children) {
            if (auto removed = detachById(*list[i].children, id, outParentId, outIndex, list[i].id)) {
                return removed;
            }
        }
    }
    return std::nullopt;
}

bool removeById(std::vector<models::Bookmark>& list, std::string_view id) {
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].id == id) {
            list.erase(list.begin() + static_cast<ptrdiff_t>(i));
            return true;
        }
        if (list[i].children && removeById(*list[i].children, id)) return true;
    }
    return false;
}

void collectUrls(const std::vector<models::Bookmark>& list, std::unordered_set<std::string>& out) {
    for (const auto& n : list) {
        if (n.url) out.insert(*n.url);
        if (n.children) collectUrls(*n.children, out);
    }
}

void collectFoldersIndented(const std::vector<models::Bookmark>& list,
                            int depth,
                            std::vector<std::pair<std::string, int>>& out) {
    for (const auto& n : list) {
        if (n.isFolder()) {
            out.emplace_back(n.id, depth);
            if (n.children) collectFoldersIndented(*n.children, depth + 1, out);
        }
    }
}

#if defined(SEARCH_HAS_NLOHMANN_JSON)
nlohmann::json bookmarkToJson(const models::Bookmark& b) {
    nlohmann::json obj = {
        {"id", b.id},
        {"title", b.title},
    };
    if (b.url) obj["url"] = *b.url;
    if (b.children) {
        nlohmann::json kids = nlohmann::json::array();
        for (const auto& c : *b.children) kids.push_back(bookmarkToJson(c));
        obj["children"] = std::move(kids);
    }
    return obj;
}

std::optional<models::Bookmark> bookmarkFromJson(const nlohmann::json& j) {
    if (!j.is_object()) return std::nullopt;
    models::Bookmark b;
    b.id = j.value("id", "");
    if (b.id.empty()) return std::nullopt;
    b.title = j.value("title", "");
    if (j.contains("url") && j["url"].is_string()) {
        b.url = j["url"].get<std::string>();
    }
    if (j.contains("children") && j["children"].is_array()) {
        std::vector<models::Bookmark> kids;
        for (const auto& cj : j["children"]) {
            if (auto c = bookmarkFromJson(cj)) kids.push_back(std::move(*c));
        }
        b.children = std::move(kids);
    }
    return b;
}
#endif

} // namespace

// ---------------------------------------------------------------------------
// BookmarksFile (Netscape HTML parser)
// ---------------------------------------------------------------------------
std::vector<models::Bookmark> BookmarksFile::parseNetscapeHtml(std::string_view htmlUtf8) {
    struct Frame {
        std::string title;
        bool isToolbar = false;
        std::vector<models::Bookmark> items;
        bool anonymous = false;
    };
    std::vector<Frame> stack;
    stack.push_back(Frame{"__root__", false, {}});

    bool pendingFolderOpen = false;
    std::string pendingFolderTitle;
    bool pendingToolbar = false;

    auto genId = []() -> std::string {
        GUID g{};
        if (SUCCEEDED(CoCreateGuid(&g))) {
            char buf[40]{};
            snprintf(buf, sizeof(buf), "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                     g.Data1, g.Data2, g.Data3,
                     g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
                     g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
            return std::string(buf);
        }
        return "0";
    };

    const std::string lowerHtml = Fuzzy::toLowerAscii(htmlUtf8);
    size_t pos = 0;
    while (pos < htmlUtf8.size()) {
        const size_t lt = htmlUtf8.find('<', pos);
        if (lt == std::string_view::npos) break;
        const size_t gt = htmlUtf8.find('>', lt + 1);
        if (gt == std::string_view::npos) break;

        const std::string_view tagContent = htmlUtf8.substr(lt + 1, gt - lt - 1);
        const std::string_view tagLower = std::string_view(lowerHtml).substr(lt + 1, gt - lt - 1);

        if (tagLower.starts_with("h3") && (tagLower.size() == 2 || std::isspace(static_cast<unsigned char>(tagLower[2])))) {
            const size_t endH3 = lowerHtml.find("</h3", gt + 1);
            if (endH3 != std::string::npos) {
                pendingFolderTitle = stripTagsAndDecode(htmlUtf8.substr(gt + 1, endH3 - gt - 1));
                const auto ptb = htmlAttribute(tagContent, "personal_toolbar_folder");
                pendingToolbar = ptb && Fuzzy::toLowerAscii(*ptb) == "true";
                pendingFolderOpen = true;
                pos = endH3;
                continue;
            }
        } else if (tagLower.starts_with("dl") && (tagLower.size() == 2 || std::isspace(static_cast<unsigned char>(tagLower[2])))) {
            if (static_cast<int>(stack.size()) < maxDepth) {
                if (pendingFolderOpen) {
                    stack.push_back(Frame{pendingFolderTitle, pendingToolbar && stack.size() <= 1, {}});
                    pendingFolderOpen = false;
                } else {
                    stack.push_back(Frame{"", false, {}, true});
                }
            }
        } else if (tagLower.starts_with("/dl")) {
            pendingFolderOpen = false;
            if (stack.size() > 1) {
                Frame done = std::move(stack.back());
                stack.pop_back();
                if (done.anonymous || (done.isToolbar && stack.size() == 1)) {
                    for (auto& item : done.items) stack.back().items.push_back(std::move(item));
                } else {
                    models::Bookmark folder;
                    folder.id = genId();
                    folder.title = done.title.empty() ? "Bookmarks" : done.title;
                    folder.children = std::move(done.items);
                    stack.back().items.push_back(std::move(folder));
                }
            }
        } else if (tagLower.starts_with("a") && (tagLower.size() > 1 && std::isspace(static_cast<unsigned char>(tagLower[1])))) {
            const size_t endA = lowerHtml.find("</a", gt + 1);
            if (endA != std::string::npos) {
                const auto href = htmlAttribute(tagContent, "href");
                if (href && History::isWeb(*href)) {
                    models::Bookmark bm;
                    bm.id = genId();
                    bm.title = stripTagsAndDecode(htmlUtf8.substr(gt + 1, endA - gt - 1));
                    if (bm.title.empty()) {
                        if (const auto parsed = Address::parseUrl(*href); parsed && !parsed->host.empty()) {
                            bm.title = Address::withoutWWW(parsed->host);
                        }
                    }
                    bm.url = *href;
                    stack.back().items.push_back(std::move(bm));
                }
                pos = endA;
                continue;
            }
        }
        pos = gt + 1;
    }

    while (stack.size() > 1) {
        Frame done = std::move(stack.back());
        stack.pop_back();
        if (done.anonymous || (done.isToolbar && stack.size() == 1)) {
            for (auto& item : done.items) stack.back().items.push_back(std::move(item));
        } else {
            models::Bookmark folder;
            folder.id = genId();
            folder.title = done.title.empty() ? "Bookmarks" : done.title;
            folder.children = std::move(done.items);
            stack.back().items.push_back(std::move(folder));
        }
    }

    return std::move(stack.front().items);
}

// ---------------------------------------------------------------------------
// Bookmarks
// ---------------------------------------------------------------------------
std::string Bookmarks::newUuid() {
    GUID g{};
    if (SUCCEEDED(CoCreateGuid(&g))) {
        char buf[40]{};
        snprintf(buf, sizeof(buf), "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                 g.Data1, g.Data2, g.Data3,
                 g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
                 g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
        return std::string(buf);
    }
    return "0";
}

Bookmarks::Bookmarks(std::filesystem::path storageFile, PrefsStore* prefsStore)
    : storageFile_(std::move(storageFile)), prefsStore_(prefsStore) {
    if (!storageFile_.empty()) load();
}

std::wstring Bookmarks::storageFileName(std::string_view profileId) {
    if (profileId.empty() || profileId == models::Profile::personalID) {
        return L"bookmarks.json";
    }
    return L"bookmarks-" + std::wstring(profileId.begin(), profileId.end()) + L".json";
}

bool Bookmarks::isHomeFolderTitle(std::string_view title) {
    return Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(title)) == "home";
}

std::string Bookmarks::cleanTileName(std::string_view raw) {
    // Strip ASCII controls & Unicode bidi override sequences (U+200E/F, U+202A-202E, U+2066-2069),
    // collapse whitespace runs to a single space, and truncate at 60 UTF-8 codepoints.
    std::string noCtrl;
    noCtrl.reserve(raw.size());
    bool lastSpace = true;
    for (size_t i = 0; i < raw.size();) {
        const unsigned char b0 = static_cast<unsigned char>(raw[i]);
        if (b0 < 0x20 || b0 == 0x7F) {
            if ((b0 == '\t' || b0 == '\r' || b0 == '\n') && !lastSpace) {
                noCtrl.push_back(' ');
                lastSpace = true;
            }
            ++i;
            continue;
        }
        if (b0 == ' ') {
            if (!lastSpace) {
                noCtrl.push_back(' ');
                lastSpace = true;
            }
            ++i;
            continue;
        }
        // Check 3-byte UTF-8 bidi controls starting with 0xE2:
        // E2 80 8E/8F, E2 80 AA..AE, E2 81 A6..A9
        if (b0 == 0xE2 && i + 2 < raw.size()) {
            const unsigned char b1 = static_cast<unsigned char>(raw[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(raw[i + 2]);
            if ((b1 == 0x80 && (b2 == 0x8E || b2 == 0x8F || (b2 >= 0xAA && b2 <= 0xAE))) ||
                (b1 == 0x81 && (b2 >= 0xA6 && b2 <= 0xA9))) {
                i += 3;
                continue;
            }
        }
        lastSpace = false;
        noCtrl.push_back(static_cast<char>(b0));
        ++i;
    }
    while (!noCtrl.empty() && noCtrl.back() == ' ') noCtrl.pop_back();

    // Enforce codepoint count <= maxTileNameLength safely without splitting UTF-8 sequences.
    size_t cpCount = 0;
    size_t cutByte = 0;
    while (cutByte < noCtrl.size() && cpCount < maxTileNameLength) {
        const unsigned char c = static_cast<unsigned char>(noCtrl[cutByte]);
        size_t adv = 1;
        if ((c & 0xE0) == 0xC0) adv = 2;
        else if ((c & 0xF0) == 0xE0) adv = 3;
        else if ((c & 0xF8) == 0xF0) adv = 4;
        if (cutByte + adv > noCtrl.size()) break;
        cutByte += adv;
        ++cpCount;
    }
    noCtrl.resize(cutByte);
    return noCtrl;
}

bool Bookmarks::isValidTileAddress(std::string_view url) {
    if (url.empty() || url.size() > maxTileUrlBytes) return false;
    const auto p = Address::parseUrl(url);
    if (!p || (p->scheme != "http" && p->scheme != "https") || p->host.empty()) return false;
    return p->userinfo.empty();
}

bool Bookmarks::isUnnamed(const models::Bookmark& node) {
    return !node.isFolder() && Fuzzy::trimWhitespace(node.title).empty();
}

std::string Bookmarks::label(const models::Bookmark& node) {
    if (isUnnamed(node) && node.url) {
        return Address::pretty(*node.url);
    }
    return node.title;
}

void Bookmarks::setChangedCallback(std::function<void()> cb) {
    std::scoped_lock lock(mutex_);
    onChanged_ = std::move(cb);
}

void Bookmarks::notifyChanged() {
    std::function<void()> cb;
    {
        std::scoped_lock lock(mutex_);
        cb = onChanged_;
    }
    if (cb) cb();
}

std::vector<models::Bookmark> Bookmarks::roots() const {
    std::scoped_lock lock(mutex_);
    return roots_;
}

bool Bookmarks::isEmpty() const {
    std::scoped_lock lock(mutex_);
    return roots_.empty();
}

bool Bookmarks::containsUrl(std::string_view url) const {
    std::scoped_lock lock(mutex_);
    return containsUrlInTree(roots_, url);
}

std::optional<models::Bookmark> Bookmarks::find(std::string_view id) const {
    std::scoped_lock lock(mutex_);
    if (const auto* f = findInTree(roots_, id)) return *f;
    return std::nullopt;
}

std::vector<models::Bookmark> Bookmarks::homeSites() const {
    std::vector<models::Bookmark> out;
    std::scoped_lock lock(mutex_);
    for (const auto& r : roots_) {
        if (r.isFolder() && isHomeFolderTitle(r.title) && r.children) {
            for (const auto& c : *r.children) {
                if (!c.isFolder() && c.url && Address::parseUrl(*c.url).has_value()) {
                    out.push_back(c);
                    if (out.size() >= maxHomeSites) break;
                }
            }
            break;
        }
    }
    return out;
}

std::vector<HomeTile> Bookmarks::tiles() const {
    std::vector<HomeTile> out;
    std::scoped_lock lock(mutex_);
    for (const auto& r : roots_) {
        if (r.isFolder() && isHomeFolderTitle(r.title) && r.children) {
            for (const auto& c : *r.children) {
                if (!c.isFolder() && c.url && isValidTileAddress(*c.url)) {
                    std::string name = cleanTileName(c.title);
                    if (name.empty()) name = Address::pretty(*c.url);
                    out.push_back(HomeTile{c.id, std::move(name), *c.url});
                    if (out.size() >= maxHomeTiles) break;
                }
            }
            break;
        }
    }
    return out;
}

bool Bookmarks::hasHomeFolder() const {
    std::scoped_lock lock(mutex_);
    for (const auto& r : roots_) {
        if (r.isFolder() && isHomeFolderTitle(r.title)) return true;
    }
    return false;
}

std::string Bookmarks::add(std::string_view title,
                           std::optional<std::string_view> url,
                           std::optional<std::string_view> parentFolderId) {
    models::Bookmark node;
    node.id = newUuid();
    const std::string createdId = node.id;
    node.title = std::string(title);
    if (url) node.url = std::string(*url);
    else node.children = std::vector<models::Bookmark>{};

    {
        std::scoped_lock lock(mutex_);
        if (node.url && containsUrlInTree(roots_, *node.url)) return {};
        if (parentFolderId) {
            if (auto* folder = findInTreeMut(roots_, *parentFolderId); folder && folder->isFolder()) {
                if (!folder->children) folder->children = std::vector<models::Bookmark>{};
                folder->children->push_back(std::move(node));
            } else {
                roots_.push_back(std::move(node));
            }
        } else {
            roots_.push_back(std::move(node));
        }
    }
    save();
    notifyChanged();
    return createdId;
}

bool Bookmarks::addCurrent(std::string_view title, std::string_view url) {
    std::optional<std::string> lastFolder;
    if (prefsStore_ && !storageFile_.empty()) {
        const std::string key = "bookmarks.lastFolder." + storageFile_.filename().string();
        lastFolder = prefsStore_->getString(key);
    }
    const std::string cleanTitle = Fuzzy::trimWhitespace(title).empty() ? Address::pretty(url) : std::string(title);
    {
        std::scoped_lock lock(mutex_);
        if (containsUrlInTree(roots_, url)) return false;
        models::Bookmark node{newUuid(), cleanTitle, std::string(url), std::nullopt};
        bool insertedInLast = false;
        if (lastFolder) {
            if (auto* folder = findInTreeMut(roots_, *lastFolder); folder && folder->isFolder()) {
                if (!folder->children) folder->children = std::vector<models::Bookmark>{};
                folder->children->push_back(std::move(node));
                insertedInLast = true;
            }
        }
        if (!insertedInLast) {
            roots_.push_back(std::move(node));
        }
    }
    save();
    notifyChanged();
    return true;
}

bool Bookmarks::addTile(std::string_view name, std::string_view url) {
    if (!isValidTileAddress(url)) return false;
    std::string cleaned = cleanTileName(name);
    if (cleaned.empty()) {
        if (const auto parsed = Address::parseUrl(url)) {
            cleaned = Address::withoutWWW(parsed->host);
            if (!parsed->port.empty() &&
                !((parsed->scheme == "http" && parsed->port == "80") ||
                  (parsed->scheme == "https" && parsed->port == "443"))) {
                cleaned += ":" + parsed->port;
            }
        }
        if (cleaned.empty()) cleaned = Address::pretty(url);
    }
    const std::string newIdKey = History::identity(url);
    {
        std::scoped_lock lock(mutex_);
        models::Bookmark* home = nullptr;
        for (auto& r : roots_) {
            if (r.isFolder() && isHomeFolderTitle(r.title)) {
                home = &r;
                break;
            }
        }
        if (!home) {
            roots_.push_back(models::Bookmark{newUuid(), "Home", std::nullopt, std::vector<models::Bookmark>{}});
            home = &roots_.back();
        }
        if (!home->children) home->children = std::vector<models::Bookmark>{};
        size_t validCount = 0;
        size_t lastValidPos = 0;
        for (size_t i = 0; i < home->children->size(); ++i) {
            const auto& c = (*home->children)[i];
            if (!c.isFolder() && c.url && isValidTileAddress(*c.url)) {
                if (History::identity(*c.url) == newIdKey) return false;
                ++validCount;
                lastValidPos = i + 1;
            }
        }
        if (validCount >= maxHomeTiles) return false;
        home->children->insert(home->children->begin() + static_cast<ptrdiff_t>(lastValidPos),
                               models::Bookmark{newUuid(), std::move(cleaned), std::string(url), std::nullopt});
    }
    save();
    notifyChanged();
    return true;
}

std::string Bookmarks::addFolder(std::string_view title, std::optional<std::string_view> parentFolderId) {
    const std::string id = newUuid();
    models::Bookmark folder{id, std::string(title), std::nullopt, std::vector<models::Bookmark>{}};
    {
        std::scoped_lock lock(mutex_);
        if (parentFolderId) {
            if (auto* p = findInTreeMut(roots_, *parentFolderId); p && p->isFolder()) {
                if (!p->children) p->children = std::vector<models::Bookmark>{};
                p->children->push_back(std::move(folder));
            } else {
                roots_.push_back(std::move(folder));
            }
        } else {
            roots_.push_back(std::move(folder));
        }
    }
    save();
    notifyChanged();
    return id;
}

bool Bookmarks::rename(std::string_view id, std::string_view newTitle) {
    {
        std::scoped_lock lock(mutex_);
        auto* node = findInTreeMut(roots_, id);
        if (!node) return false;
        node->title = std::string(newTitle);
    }
    save();
    notifyChanged();
    return true;
}

bool Bookmarks::editUrl(std::string_view id, std::string_view newUrl) {
    const auto normalized = Address::url(newUrl);
    if (!normalized) return false;
    {
        std::scoped_lock lock(mutex_);
        auto* node = findInTreeMut(roots_, id);
        if (!node || node->isFolder()) return false;
        node->url = *normalized;
    }
    save();
    notifyChanged();
    return true;
}

bool Bookmarks::move(std::string_view id, std::optional<std::string_view> intoFolderId, size_t atIndex) {
    {
        std::scoped_lock lock(mutex_);
        auto* moving = findInTreeMut(roots_, id);
        if (!moving) return false;
        if (intoFolderId) {
            if (*intoFolderId == id || containsId(*moving, *intoFolderId)) return false;
        }
        std::optional<std::string> oldParent;
        size_t oldIndex = 0;
        auto item = detachById(roots_, id, oldParent, oldIndex, std::nullopt);
        if (!item) return false;

        if (intoFolderId) {
            if (auto* target = findInTreeMut(roots_, *intoFolderId); target && target->isFolder()) {
                if (!target->children) target->children = std::vector<models::Bookmark>{};
                size_t insertAt = atIndex;
                if (oldParent && *oldParent == *intoFolderId && oldIndex < insertAt) --insertAt;
                insertAt = std::min(insertAt, target->children->size());
                target->children->insert(target->children->begin() + static_cast<ptrdiff_t>(insertAt), std::move(*item));
            } else {
                roots_.push_back(std::move(*item));
            }
        } else {
            size_t insertAt = atIndex;
            if (!oldParent.has_value() && oldIndex < insertAt) --insertAt;
            insertAt = std::min(insertAt, roots_.size());
            roots_.insert(roots_.begin() + static_cast<ptrdiff_t>(insertAt), std::move(*item));
        }

        if (prefsStore_ && !storageFile_.empty() && intoFolderId) {
            prefsStore_->setString("bookmarks.lastFolder." + storageFile_.filename().string(), std::string(*intoFolderId));
        }
    }
    save();
    notifyChanged();
    return true;
}

bool Bookmarks::moveTile(std::string_view tileId, size_t toIndex) {
    bool moved = false;
    {
        std::scoped_lock lock(mutex_);
        for (auto& r : roots_) {
            if (r.isFolder() && isHomeFolderTitle(r.title) && r.children) {
                auto& kids = *r.children;
                std::vector<size_t> validRawIndices;
                size_t oldTilePos = std::string::npos;
                for (size_t i = 0; i < kids.size(); ++i) {
                    const auto& c = kids[i];
                    if (!c.isFolder() && c.url && isValidTileAddress(*c.url)) {
                        if (c.id == tileId) oldTilePos = validRawIndices.size();
                        validRawIndices.push_back(i);
                    }
                }
                if (oldTilePos == std::string::npos || validRawIndices.empty()) return false;
                const size_t boundedTileTarget = std::min(toIndex, validRawIndices.size() - 1);
                if (oldTilePos == boundedTileTarget) return false;

                const size_t rawSrc = validRawIndices[oldTilePos];
                const size_t rawDst = validRawIndices[boundedTileTarget];
                models::Bookmark item = std::move(kids[rawSrc]);
                kids.erase(kids.begin() + static_cast<ptrdiff_t>(rawSrc));
                const size_t insertAt = std::min(rawDst, kids.size());
                kids.insert(kids.begin() + static_cast<ptrdiff_t>(insertAt), std::move(item));
                moved = true;
                break;
            }
        }
    }
    if (moved) {
        save();
        notifyChanged();
    }
    return moved;
}

bool Bookmarks::remove(std::string_view id) {
    {
        std::scoped_lock lock(mutex_);
        if (!removeById(roots_, id)) return false;
    }
    save();
    notifyChanged();
    return true;
}

bool Bookmarks::hasChildren(std::string_view id) const {
    std::scoped_lock lock(mutex_);
    const auto* f = findInTree(roots_, id);
    return f && f->children && !f->children->empty();
}

void Bookmarks::clearAll() {
    {
        std::scoped_lock lock(mutex_);
        roots_.clear();
        if (!storageFile_.empty()) Disk::remove(storageFile_);
    }
    notifyChanged();
}

std::vector<BookmarkMatch> Bookmarks::matches(std::string_view query) const {
    const auto words = Fuzzy::splitWordsLower(query);
    std::vector<BookmarkMatch> out;
    if (words.empty()) return out;
    std::scoped_lock lock(mutex_);
    std::function<void(const std::vector<models::Bookmark>&, std::vector<std::string>&)> walk =
        [&](const std::vector<models::Bookmark>& nodes, std::vector<std::string>& path) {
            for (const auto& n : nodes) {
                const std::string hay = Fuzzy::toLowerAscii(n.title + (n.url ? (" " + *n.url) : ""));
                bool ok = true;
                for (const auto& w : words) {
                    if (hay.find(w) == std::string::npos) {
                        ok = false;
                        break;
                    }
                }
                if (ok) out.push_back(BookmarkMatch{n, path});
                if (n.isFolder()) {
                    path.push_back(n.title);
                    if (n.children) walk(*n.children, path);
                    path.pop_back();
                }
            }
        };
    std::vector<std::string> path;
    walk(roots_, path);
    return out;
}

BookmarkPlacesResult Bookmarks::places(std::string_view typed, size_t limit) const {
    BookmarkPlacesResult result;
    const std::string needle = Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(typed));
    if (needle.size() < 2 || limit == 0) return result;
    const auto words = Fuzzy::splitWordsLower(needle);
    if (words.empty()) return result;
    const std::string bare = History::stripped(needle);
    const std::string firstWord = words.front();

    std::vector<BookmarkPlace> hits;
    std::vector<BookmarkPlace> slips;

    std::scoped_lock lock(mutex_);
    std::function<void(const std::vector<models::Bookmark>&)> walk =
        [&](const std::vector<models::Bookmark>& nodes) {
            for (const auto& n : nodes) {
                if (n.isFolder()) {
                    if (n.children) walk(*n.children);
                    continue;
                }
                if (!n.url) continue;
                const auto parsed = Address::parseUrl(*n.url);
                if (!parsed || (parsed->scheme != "http" && parsed->scheme != "https" && parsed->scheme != "file")) {
                    continue;
                }
                const std::string strippedAddr = History::stripped(*n.url);
                const std::string titleLower = Fuzzy::toLowerAscii(n.title);
                const std::string findable = titleLower + " " + strippedAddr;
                const auto matchRes = Fuzzy::match(words, findable);
                if (!matchRes) continue;

                if (*matchRes == 1) {
                    int score = 1;
                    if (!bare.empty() && strippedAddr.starts_with(bare)) {
                        score = 3;
                    } else if (titleLower.starts_with(needle)) {
                        score = 2;
                    } else {
                        for (const auto& tw : Fuzzy::splitWordsLower(titleLower)) {
                            if (tw.starts_with(firstWord)) {
                                score = 2;
                                break;
                            }
                        }
                    }
                    hits.push_back(BookmarkPlace{n, score});
                } else {
                    slips.push_back(BookmarkPlace{n, 0});
                }
            }
        };
    walk(roots_);

    auto cmp = [](const BookmarkPlace& a, const BookmarkPlace& b) {
        if (a.score != b.score) return a.score > b.score;
        const size_t lenA = a.bookmark.url ? History::stripped(*a.bookmark.url).size() : 0;
        const size_t lenB = b.bookmark.url ? History::stripped(*b.bookmark.url).size() : 0;
        return lenA < lenB;
    };
    std::stable_sort(hits.begin(), hits.end(), cmp);
    std::stable_sort(slips.begin(), slips.end(), cmp);

    if (hits.size() > limit) hits.resize(limit);
    if (slips.size() > limit) slips.resize(limit);
    result.found = std::move(hits);
    result.slips = std::move(slips);
    return result;
}

std::vector<std::pair<std::string, int>> Bookmarks::allFoldersIndented() const {
    std::vector<std::pair<std::string, int>> out;
    std::scoped_lock lock(mutex_);
    collectFoldersIndented(roots_, 0, out);
    return out;
}

BookmarkImportReport Bookmarks::importNetscapeHtml(std::string_view htmlUtf8, std::string_view sourceName) {
    BookmarkImportReport report;
    auto incoming = BookmarksFile::parseNetscapeHtml(htmlUtf8);
    if (incoming.empty()) return report;

    std::function<void(std::vector<models::Bookmark>&, const std::vector<models::Bookmark>&)> mergeInto =
        [&](std::vector<models::Bookmark>& dst, const std::vector<models::Bookmark>& src) {
            for (const auto& item : src) {
                if (item.isFolder()) {
                    auto it = std::find_if(dst.begin(), dst.end(), [&](const models::Bookmark& d) {
                        return d.isFolder() && d.title == item.title;
                    });
                    if (it != dst.end()) {
                        if (!it->children) it->children = std::vector<models::Bookmark>{};
                        if (item.children) mergeInto(*it->children, *item.children);
                    } else {
                        models::Bookmark folderCopy = item;
                        folderCopy.id = newUuid();
                        // Collect IDs for child leaves and folders recursively:
                        std::function<void(models::Bookmark&)> assignIds = [&](models::Bookmark& n) {
                            n.id = newUuid();
                            report.addedIds.push_back(n.id);
                            if (!n.isFolder()) ++report.importedCount;
                            if (n.children) {
                                for (auto& k : *n.children) assignIds(k);
                            }
                        };
                        assignIds(folderCopy);
                        dst.push_back(std::move(folderCopy));
                    }
                } else if (item.url) {
                    const bool exists = std::any_of(dst.begin(), dst.end(), [&](const models::Bookmark& d) {
                        return d.url && *d.url == *item.url;
                    });
                    if (!exists) {
                        models::Bookmark copy{newUuid(), item.title, item.url, std::nullopt};
                        report.addedIds.push_back(copy.id);
                        ++report.importedCount;
                        dst.push_back(std::move(copy));
                    }
                }
            }
        };

    {
        std::scoped_lock lock(mutex_);
        const std::string srcStr(sourceName);
        bool putAtRoot = roots_.empty();
        if (!putAtRoot && prefsStore_) {
            const auto topName = prefsStore_->getString("bookmarks.top");
            if (topName && *topName == srcStr) {
                putAtRoot = true;
            } else {
                std::unordered_set<std::string> existingUrls;
                std::unordered_set<std::string> incomingUrls;
                collectUrls(roots_, existingUrls);
                collectUrls(incoming, incomingUrls);
                if (!incomingUrls.empty()) {
                    size_t overlap = 0;
                    for (const auto& u : incomingUrls) {
                        if (existingUrls.contains(u)) ++overlap;
                    }
                    if (overlap * 2 >= incomingUrls.size()) putAtRoot = true;
                }
            }
        }

        if (putAtRoot) {
            if (roots_.empty() && prefsStore_) prefsStore_->setString("bookmarks.top", srcStr);
            report.placedAtRoot = true;
            mergeInto(roots_, incoming);
        } else {
            models::Bookmark wrapper{newUuid(), srcStr, std::nullopt, std::vector<models::Bookmark>{}};
            std::vector<models::Bookmark> wrapVec;
            wrapper.children = incoming;
            wrapVec.push_back(std::move(wrapper));
            mergeInto(roots_, wrapVec);
        }
    }

#if defined(SEARCH_HAS_NLOHMANN_JSON)
    if (prefsStore_ && !sourceName.empty()) {
        auto records = prefsStore_->getRaw("import.records").value_or(nlohmann::json::object());
        if (!records.is_object()) records = nlohmann::json::object();
        records[std::string(sourceName)] = {
            {"addedIds", report.addedIds},
            {"count", report.importedCount},
        };
        prefsStore_->setRaw("import.records", std::move(records));
    }
#endif

    save();
    notifyChanged();
    return report;
}

int Bookmarks::withdrawImport(std::string_view sourceName) {
#if defined(SEARCH_HAS_NLOHMANN_JSON)
    if (!prefsStore_ || sourceName.empty()) return 0;
    auto records = prefsStore_->getRaw("import.records");
    if (!records || !records->is_object() || !records->contains(std::string(sourceName))) return 0;
    const auto& entry = (*records)[std::string(sourceName)];
    if (!entry.is_object() || !entry.contains("addedIds") || !entry["addedIds"].is_array()) return 0;

    std::unordered_set<std::string> ids;
    for (const auto& idVal : entry["addedIds"]) {
        if (idVal.is_string()) ids.insert(idVal.get<std::string>());
    }
    int removed = 0;
    {
        std::scoped_lock lock(mutex_);
        std::function<void(std::vector<models::Bookmark>&)> prune = [&](std::vector<models::Bookmark>& nodes) {
            for (size_t i = nodes.size(); i-- > 0;) {
                if (nodes[i].children) prune(*nodes[i].children);
                if (ids.contains(nodes[i].id)) {
                    if (!nodes[i].isFolder() || !nodes[i].children || nodes[i].children->empty()) {
                        if (!nodes[i].isFolder()) ++removed;
                        nodes.erase(nodes.begin() + static_cast<ptrdiff_t>(i));
                    }
                }
            }
        };
        prune(roots_);
    }

    records->erase(std::string(sourceName));
    prefsStore_->setRaw("import.records", std::move(*records));
    save();
    notifyChanged();
    return removed;
#else
    (void)sourceName;
    return 0;
#endif
}

void Bookmarks::flush() {
    save(true);
    Disk::drain();
}

void Bookmarks::load() {
#if defined(SEARCH_HAS_NLOHMANN_JSON)
    std::error_code ec;
    if (!std::filesystem::exists(storageFile_, ec)) return;
    std::ifstream in(storageFile_, std::ios::binary);
    if (!in) return;
    try {
        const auto doc = nlohmann::json::parse(in);
        if (!doc.is_array()) {
            Store::quarantine(storageFile_);
            return;
        }
        std::scoped_lock lock(mutex_);
        roots_.clear();
        for (const auto& item : doc) {
            if (auto b = bookmarkFromJson(item)) roots_.push_back(std::move(*b));
        }
    } catch (...) {
        Store::quarantine(storageFile_);
    }
#endif
}

void Bookmarks::save(bool now) {
#if defined(SEARCH_HAS_NLOHMANN_JSON)
    if (storageFile_.empty()) return;
    std::vector<models::Bookmark> copy;
    {
        std::scoped_lock lock(mutex_);
        copy = roots_;
    }
    Disk::write(storageFile_, now, [copy = std::move(copy)]() -> std::optional<std::string> {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& r : copy) arr.push_back(bookmarkToJson(r));
        return arr.dump();
    });
#else
    (void)now;
#endif
}

} // namespace search::core
