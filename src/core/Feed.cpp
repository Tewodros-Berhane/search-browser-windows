#include "core/Feed.hpp"

#include "core/Address.hpp"
#include "core/TabSessionCodec.hpp"

#include <algorithm>
#include <cctype>
#include <regex>
#include <unordered_map>
#include <unordered_set>

namespace search::core {

namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

std::string trimAsciiWhitespace(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return std::string(s.substr(start, end - start));
}

void appendUtf8CodePoint(std::string& out, uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return;
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string utf8TruncateCodePoints(std::string_view s, size_t maxPoints) {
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

std::optional<std::string> lookupNamedEntity(std::string_view token) {
    static const std::unordered_map<std::string_view, std::string_view> map = {
        {"amp", "&"},
        {"lt", "<"},
        {"gt", ">"},
        {"quot", "\""},
        {"apos", "'"},
        {"nbsp", " "},
        {"#39", "'"},
        {"hellip", "\xE2\x80\xA6"},
        {"mdash", "\xE2\x80\x94"},
        {"ndash", "\xE2\x80\x93"},
        {"rsquo", "\xE2\x80\x99"},
        {"lsquo", "\xE2\x80\x98"},
        {"rdquo", "\xE2\x80\x9D"},
        {"ldquo", "\xE2\x80\x9C"},
    };
    if (const auto it = map.find(token); it != map.end()) return std::string(it->second);
    const std::string lower = toLowerAscii(token);
    if (const auto it = map.find(lower); it != map.end()) return std::string(it->second);
    return std::nullopt;
}

std::string normalizeDotSegments(std::string_view path) {
    std::vector<std::string> stack;
    size_t i = 0;
    const bool leadingSlash = !path.empty() && path.front() == '/';
    const bool trailingSlash = !path.empty() && path.back() == '/';
    while (i < path.size()) {
        while (i < path.size() && path[i] == '/') ++i;
        const size_t next = path.find('/', i);
        const std::string_view seg =
            (next == std::string_view::npos) ? path.substr(i) : path.substr(i, next - i);
        i = (next == std::string_view::npos) ? path.size() : next;
        if (seg.empty() || seg == ".") continue;
        if (seg == "..") {
            if (!stack.empty()) stack.pop_back();
            continue;
        }
        stack.emplace_back(seg);
    }
    std::string out = leadingSlash ? "/" : "";
    for (size_t k = 0; k < stack.size(); ++k) {
        if (k > 0) out.push_back('/');
        out += stack[k];
    }
    if (trailingSlash && (out.empty() || out.back() != '/')) out.push_back('/');
    return out.empty() ? std::string("/") : out;
}

} // namespace

std::optional<std::string> Feed::address(std::string_view raw) {
    std::string text = trimAsciiWhitespace(raw);
    if (text.empty()) return std::nullopt;
    if (text.find(' ') != std::string::npos) return std::nullopt;
    if (text.find("://") == std::string::npos) {
        text = "https://" + text;
    }
    const auto parts = Address::parseUrl(text);
    if (!parts || parts->host.empty()) return std::nullopt;
    if (parts->scheme != "https" && parts->scheme != "http") return std::nullopt;
    return Address::buildUrl(*parts);
}

std::optional<std::string> Feed::resolveHttpUrl(std::string_view rawRef, std::string_view baseUrl) {
    const std::string trimmed = trimAsciiWhitespace(rawRef);
    if (trimmed.empty()) return std::nullopt;

    // Absolute URL
    if (const auto abs = Address::parseUrl(trimmed)) {
        if ((abs->scheme == "http" || abs->scheme == "https") && !abs->host.empty()) {
            return Address::buildUrl(*abs);
        }
        return std::nullopt;
    }

    const auto base = Address::parseUrl(baseUrl);
    if (!base || (base->scheme != "http" && base->scheme != "https") || base->host.empty()) {
        return std::nullopt;
    }

    if (trimmed.starts_with("//")) {
        const auto schemeRel = Address::parseUrl(base->scheme + ":" + trimmed);
        if (!schemeRel || schemeRel->host.empty()) return std::nullopt;
        return Address::buildUrl(*schemeRel);
    }

    UrlParts out = *base;
    out.fragment.reset();

    // Split fragment and query from relative ref
    std::string_view ref = trimmed;
    if (const size_t hashPos = ref.find('#'); hashPos != std::string_view::npos) {
        out.fragment = std::string(ref.substr(hashPos + 1));
        ref = ref.substr(0, hashPos);
    }
    if (ref.empty()) {
        return Address::buildUrl(out);
    }
    if (ref.front() == '?') {
        out.query = std::string(ref.substr(1));
        return Address::buildUrl(out);
    }
    out.query.reset();
    if (const size_t qPos = ref.find('?'); qPos != std::string_view::npos) {
        out.query = std::string(ref.substr(qPos + 1));
        ref = ref.substr(0, qPos);
    }

    if (ref.front() == '/') {
        out.path = normalizeDotSegments(ref);
    } else {
        std::string baseDir = base->path.empty() ? "/" : base->path;
        const size_t lastSlash = baseDir.rfind('/');
        baseDir = (lastSlash == std::string::npos) ? "/" : baseDir.substr(0, lastSlash + 1);
        out.path = normalizeDotSegments(baseDir + std::string(ref));
    }
    return Address::buildUrl(out);
}

std::string Feed::decodeEntities(std::string_view text) {
    if (text.find('&') == std::string_view::npos) return std::string(text);

    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] != '&') {
            out.push_back(text[i++]);
            continue;
        }
        const size_t semi = text.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 12) {
            out.push_back(text[i++]);
            continue;
        }
        const std::string_view body = text.substr(i + 1, semi - (i + 1));
        if (const auto named = lookupNamedEntity(body)) {
            out += *named;
            i = semi + 1;
            continue;
        }
        bool decodedNum = false;
        if (body.size() >= 2 && body[0] == '#') {
            uint32_t cp = 0;
            bool ok = true;
            if ((body[1] == 'x' || body[1] == 'X') && body.size() >= 3 && body.size() <= 8) {
                for (size_t k = 2; k < body.size(); ++k) {
                    const char c = body[k];
                    cp <<= 4;
                    if (c >= '0' && c <= '9') cp |= static_cast<uint32_t>(c - '0');
                    else if (c >= 'a' && c <= 'f') cp |= static_cast<uint32_t>(10 + (c - 'a'));
                    else if (c >= 'A' && c <= 'F') cp |= static_cast<uint32_t>(10 + (c - 'A'));
                    else { ok = false; break; }
                }
            } else if (body[1] >= '0' && body[1] <= '9' && body.size() <= 8) {
                for (size_t k = 1; k < body.size(); ++k) {
                    const char c = body[k];
                    if (c < '0' || c > '9') { ok = false; break; }
                    cp = cp * 10u + static_cast<uint32_t>(c - '0');
                }
            } else {
                ok = false;
            }
            if (ok && cp > 0 && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF)) {
                appendUtf8CodePoint(out, cp);
                decodedNum = true;
            }
        }
        if (decodedNum) {
            i = semi + 1;
        } else {
            out.push_back(text[i++]);
        }
    }
    return out;
}

std::string Feed::clean(std::string_view text, bool isHtml) {
    std::string work(text);
    if (isHtml) {
        // Strip only closed `<[^>]*>` tags so unmatched `'<'` (e.g. `"5 < 10"`) keeps trailing text.
        std::string stripped;
        stripped.reserve(work.size());
        size_t i = 0;
        while (i < work.size()) {
            if (work[i] == '<') {
                const size_t close = work.find('>', i + 1);
                if (close != std::string::npos) {
                    i = close + 1;
                    continue;
                }
            }
            stripped.push_back(work[i++]);
        }
        work = std::move(stripped);
    }
    work = decodeEntities(work);

    // Collapse whitespace runs
    std::string collapsed;
    collapsed.reserve(work.size());
    bool needSpace = false;
    for (size_t i = 0; i < work.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(work[i]);
        const bool isNbsp = (c == 0xC2 && i + 1 < work.size() && static_cast<unsigned char>(work[i + 1]) == 0xA0);
        if (std::isspace(c) || isNbsp) {
            if (isNbsp) ++i;
            if (!collapsed.empty()) needSpace = true;
        } else {
            if (needSpace) {
                collapsed.push_back(' ');
                needSpace = false;
            }
            collapsed.push_back(static_cast<char>(c));
        }
    }
    return collapsed;
}

std::optional<std::string> Feed::discoverAlternateLink(std::string_view htmlBytes, std::string_view pageUrl) {
    std::string_view window = htmlBytes.substr(0, std::min(htmlBytes.size(), maxBytes));
    // ISO-8859-1 -> UTF-8 fallback when input contains non-UTF-8 bytes (`LiveFolders.swift` parity).
    auto isValidUtf8 = [](std::string_view sv) noexcept {
        size_t i = 0;
        while (i < sv.size()) {
            const unsigned char c = static_cast<unsigned char>(sv[i]);
            size_t need = 0;
            if (c < 0x80) { ++i; continue; }
            if ((c & 0xE0) == 0xC0) need = 1;
            else if ((c & 0xF0) == 0xE0) need = 2;
            else if ((c & 0xF8) == 0xF0) need = 3;
            else return false;
            if (i + need >= sv.size()) return false;
            for (size_t k = 1; k <= need; ++k) {
                if ((static_cast<unsigned char>(sv[i + k]) & 0xC0) != 0x80) return false;
            }
            i += need + 1;
        }
        return true;
    };
    std::string latin1Utf8;
    if (!isValidUtf8(window)) {
        latin1Utf8.reserve(window.size() * 2);
        for (unsigned char b : window) {
            if (b < 0x80) {
                latin1Utf8.push_back(static_cast<char>(b));
            } else {
                latin1Utf8.push_back(static_cast<char>(0xC0 | (b >> 6)));
                latin1Utf8.push_back(static_cast<char>(0x80 | (b & 0x3F)));
            }
        }
        window = latin1Utf8;
    }
    const std::string lower = toLowerAscii(window);

    static const std::regex attrRx(
        R"rx(([A-Za-z_:][-A-Za-z0-9_:.]*)\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'>]+)))rx");

    size_t pos = 0;
    while ((pos = lower.find("<link", pos)) != std::string::npos) {
        if (pos + 5 < lower.size()) {
            const char after = lower[pos + 5];
            if (!std::isspace(static_cast<unsigned char>(after)) && after != '>' && after != '/') {
                pos += 5;
                continue;
            }
        }
        const size_t close = window.find('>', pos + 5);
        if (close == std::string_view::npos) break;

        const std::string tag(window.substr(pos, close - pos + 1));
        pos = close + 1;

        std::unordered_map<std::string, std::string> attrs;
        for (std::sregex_iterator it(tag.begin(), tag.end(), attrRx), end; it != end; ++it) {
            std::string key = toLowerAscii((*it)[1].str());
            std::string val;
            if ((*it)[2].matched) val = (*it)[2].str();
            else if ((*it)[3].matched) val = (*it)[3].str();
            else if ((*it)[4].matched) val = (*it)[4].str();
            attrs[std::move(key)] = std::move(val);
        }

        const auto relIt = attrs.find("rel");
        const auto typeIt = attrs.find("type");
        const auto hrefIt = attrs.find("href");
        if (relIt == attrs.end() || typeIt == attrs.end() || hrefIt == attrs.end()) continue;

        bool hasAlternate = false;
        const std::string relLower = toLowerAscii(relIt->second);
        size_t rs = 0;
        while (rs < relLower.size()) {
            while (rs < relLower.size() && std::isspace(static_cast<unsigned char>(relLower[rs]))) ++rs;
            size_t re = rs;
            while (re < relLower.size() && !std::isspace(static_cast<unsigned char>(relLower[re]))) ++re;
            if (relLower.substr(rs, re - rs) == "alternate") {
                hasAlternate = true;
                break;
            }
            rs = re;
        }
        if (!hasAlternate) continue;

        const std::string typeLower = toLowerAscii(trimAsciiWhitespace(typeIt->second));
        if (typeLower != "application/rss+xml" && typeLower != "application/atom+xml") continue;

        const std::string hrefDecoded = decodeEntities(hrefIt->second);
        if (const auto resolved = resolveHttpUrl(hrefDecoded, pageUrl)) {
            return resolved;
        }
    }
    return std::nullopt;
}

std::vector<models::FeedItem> Feed::keepingIDs(std::vector<models::FeedItem> fresh,
                                               const std::vector<models::FeedItem>& existing) {
    std::unordered_map<std::string, std::string> idsByLink;
    idsByLink.reserve(existing.size());
    for (const auto& item : existing) {
        idsByLink.try_emplace(item.link, item.id);
    }
    for (auto& item : fresh) {
        if (const auto it = idsByLink.find(item.link); it != idsByLink.end()) {
            item.id = it->second;
        }
    }
    return fresh;
}

void FeedReader::reset(std::string_view baseUrl) {
    baseUrl_ = std::string(baseUrl);
    isFeed_ = false;
    path_.clear();
    inPost_ = false;
    gathering_ = false;
    gatherName_.clear();
    gatherDepth_ = 0;
    text_.clear();
    titleHtml_ = false;
    feedTitle_.clear();
    hasFeedTitle_ = false;
    postTitle_.clear();
    hasPostTitle_ = false;
    postHtml_ = false;
    postLink_.clear();
    hasPostLink_ = false;
    postGuid_.clear();
    hasPostGuid_ = false;
    guidIsLink_ = true;
    rawItems_.clear();
}

std::string FeedReader::localLowerName(std::string_view qname) {
    const size_t colon = qname.rfind(':');
    const std::string_view local = (colon == std::string_view::npos) ? qname : qname.substr(colon + 1);
    return toLowerAscii(local);
}

void FeedReader::onStartElement(std::string_view elementName,
                                const std::vector<std::pair<std::string, std::string>>& attributes) {
    const std::string name = localLowerName(elementName);
    path_.push_back(name);
    if (path_.size() == 1) {
        isFeed_ = (name == "rss" || name == "feed" || name == "rdf");
    }
    if (!isFeed_ || gathering_) return;

    const std::string parent = (path_.size() >= 2) ? path_[path_.size() - 2] : std::string{};
    if (name == "item" || name == "entry") {
        inPost_ = true;
        postTitle_.clear();
        hasPostTitle_ = false;
        postHtml_ = false;
        postLink_.clear();
        hasPostLink_ = false;
        postGuid_.clear();
        hasPostGuid_ = false;
        guidIsLink_ = true;
        return;
    }

    auto attrLower = [&](std::string_view keyLower) -> std::optional<std::string> {
        for (const auto& [k, v] : attributes) {
            if (toLowerAscii(k) == keyLower) return v;
        }
        return std::nullopt;
    };

    if (name == "title" &&
        (parent == "item" || parent == "entry" || parent == "channel" || parent == "feed")) {
        gathering_ = true;
        gatherName_ = "title";
        gatherDepth_ = path_.size();
        text_.clear();
        const auto tp = attrLower("type");
        const std::string tpL = tp ? toLowerAscii(*tp) : std::string{};
        titleHtml_ = (tpL == "html" || tpL == "xhtml");
        return;
    }

    if (name == "link" && inPost_ && (parent == "item" || parent == "entry")) {
        if (const auto href = attrLower("href")) {
            const std::string rel = toLowerAscii(attrLower("rel").value_or("alternate"));
            if (rel == "alternate" && !hasPostLink_) {
                postLink_ = *href;
                hasPostLink_ = true;
            }
        } else {
            gathering_ = true;
            gatherName_ = "link";
            gatherDepth_ = path_.size();
            text_.clear();
        }
        return;
    }

    if (name == "guid" && inPost_ && parent == "item") {
        const std::string perm = toLowerAscii(attrLower("ispermalink").value_or("true"));
        guidIsLink_ = (perm != "false");
        gathering_ = true;
        gatherName_ = "guid";
        gatherDepth_ = path_.size();
        text_.clear();
    }
}

void FeedReader::onText(std::string_view chunk) {
    if (gathering_) {
        text_.append(chunk);
    }
}

void FeedReader::onEndElement(std::string_view elementName) {
    const std::string name = localLowerName(elementName);
    const size_t currentDepth = path_.size();
    if (!path_.empty()) path_.pop_back();

    if (gathering_ && gatherName_ == name && gatherDepth_ == currentDepth) {
        gathering_ = false;
        const std::string val = trimAsciiWhitespace(text_);
        if (name == "title") {
            if (inPost_) {
                postTitle_ = val;
                hasPostTitle_ = true;
                postHtml_ = titleHtml_;
            } else if (!hasFeedTitle_) {
                feedTitle_ = val;
                hasFeedTitle_ = true;
            }
        } else if (name == "link") {
            if (!hasPostLink_ && !val.empty()) {
                postLink_ = val;
                hasPostLink_ = true;
            }
        } else if (name == "guid") {
            postGuid_ = val;
            hasPostGuid_ = true;
        }
        return;
    }

    if ((name == "item" || name == "entry") && inPost_) {
        inPost_ = false;
        std::optional<std::string> raw;
        if (hasPostLink_) raw = postLink_;
        else if (guidIsLink_ && hasPostGuid_) raw = postGuid_;
        if (!raw) return;

        const auto link = Feed::resolveHttpUrl(*raw, baseUrl_);
        if (!link) return;

        std::string said = Feed::clean(hasPostTitle_ ? std::string_view(postTitle_) : std::string_view{},
                                       postHtml_);
        if (said.empty()) {
            if (const auto parts = Address::parseUrl(*link)) {
                said = parts->host + ((parts->path == "/") ? std::string{} : parts->path);
            }
        }
        models::FeedItem item;
        item.id = TabSessionCodec::newUuid();
        item.title = utf8TruncateCodePoints(said, Feed::maxTitleLength);
        item.link = *link;
        rawItems_.push_back(std::move(item));
    }
}

std::optional<Feed::ParsedFeed> FeedReader::finish() const {
    if (!isFeed_) return std::nullopt;
    Feed::ParsedFeed out;

    std::unordered_set<std::string> seen;
    for (const auto& item : rawItems_) {
        if (seen.insert(item.link).second) {
            out.items.push_back(item);
            if (out.items.size() >= Feed::maxItems) break;
        }
    }

    std::string cleanedTitle = hasFeedTitle_ ? Feed::clean(feedTitle_, false) : std::string{};
    if (cleanedTitle.empty()) {
        if (const auto parts = Address::parseUrl(baseUrl_); parts && !parts->host.empty()) {
            cleanedTitle = parts->host;
        } else {
            cleanedTitle = "Live Folder";
        }
    }
    out.title = std::move(cleanedTitle);
    return out;
}

} // namespace search::core
