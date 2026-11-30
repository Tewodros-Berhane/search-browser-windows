#include "core/Engine.hpp"
#include "core/Address.hpp"
#include "core/Fuzzy.hpp"
#include "core/Store.hpp"

#include <windows.h>
#include <winhttp.h>
#if defined(SEARCH_HAS_NLOHMANN_JSON)
#include <nlohmann/json.hpp>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <fstream>
#include <regex>
#include <sstream>
#include <thread>
#include <unordered_set>

namespace search::core {

namespace {

std::string replaceAllCopy(std::string s, std::string_view from, std::string_view to) {
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

size_t countOccurrences(std::string_view s, std::string_view sub) noexcept {
    size_t count = 0;
    size_t pos = 0;
    while ((pos = s.find(sub, pos)) != std::string_view::npos) {
        ++count;
        pos += sub.size();
    }
    return count;
}

bool isUnreservedRFC3986(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '.' || c == '_' || c == '~';
}

bool isValidSchemeChar(char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '+' || c == '-' || c == '.';
}

bool isSecretLikeToken(std::string_view tok) noexcept {
    bool hasLetter = false;
    bool hasDigit = false;
    bool allDigitOrDash = !tok.empty();
    bool allTokenChars = !tok.empty();
    for (unsigned char c : tok) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) hasLetter = true;
        if (c >= '0' && c <= '9') hasDigit = true;
        if (!((c >= '0' && c <= '9') || c == '-')) allDigitOrDash = false;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '+' || c == '/' || c == '=' || c == '_' || c == '-')) {
            allTokenChars = false;
        }
    }
    if (tok.size() >= 12 && hasLetter && hasDigit) return true;
    if (tok.size() >= 9 && allDigitOrDash && hasDigit) return true;
    if (tok.size() >= 24 && allTokenChars) return true;
    return false;
}

std::string windowsUserLanguageCode() {
    wchar_t buf[LOCALE_NAME_MAX_LENGTH]{};
    if (GetUserDefaultLocaleName(buf, LOCALE_NAME_MAX_LENGTH) > 0) {
        std::string s;
        for (size_t i = 0; buf[i] && i < 16; ++i) {
            if (buf[i] == L'-' || buf[i] == L'_') break;
            if (buf[i] >= L'A' && buf[i] <= L'Z') s.push_back(static_cast<char>(buf[i] - L'A' + L'a'));
            else if (buf[i] >= L'a' && buf[i] <= L'z') s.push_back(static_cast<char>(buf[i]));
        }
        if (!s.empty() && s.size() <= 3) return s;
    }
    return "en";
}

std::string windowsAmazonDomain() {
    const GEOID geo = GetUserGeoID(GEOCLASS_NATION);
    wchar_t iso[8]{};
    if (geo != GEOID_NOT_AVAILABLE && GetGeoInfoW(geo, GEO_ISO2, iso, 8, 0) > 0) {
        std::string code;
        for (int i = 0; iso[i]; ++i) {
            code.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(iso[i]))));
        }
        if (code == "GB" || code == "UK" || code == "IE") return "amazon.co.uk";
        if (code == "DE" || code == "AT") return "amazon.de";
        if (code == "FR") return "amazon.fr";
        if (code == "BE") return "amazon.com.be";
        if (code == "JP") return "amazon.co.jp";
        if (code == "CA") return "amazon.ca";
        if (code == "IT") return "amazon.it";
        if (code == "ES") return "amazon.es";
        if (code == "IN") return "amazon.in";
        if (code == "AU") return "amazon.com.au";
        if (code == "NL") return "amazon.nl";
        if (code == "BR") return "amazon.com.br";
        if (code == "MX") return "amazon.com.mx";
    }
    return "amazon.com";
}

std::string urlDecodeImpl(std::string_view raw, bool plusAsSpace) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (plusAsSpace && raw[i] == '+') {
            out.push_back(' ');
        } else if (raw[i] == '%' && i + 2 < raw.size()) {
            auto hexVal = [](char h) -> int {
                if (h >= '0' && h <= '9') return h - '0';
                if (h >= 'a' && h <= 'f') return 10 + (h - 'a');
                if (h >= 'A' && h <= 'F') return 10 + (h - 'A');
                return -1;
            };
            const int hi = hexVal(raw[i + 1]);
            const int lo = hexVal(raw[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
            out.push_back(raw[i]);
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

std::string urlDecodePlus(std::string_view raw) { return urlDecodeImpl(raw, true); }
std::string urlDecodePercent(std::string_view raw) { return urlDecodeImpl(raw, false); }

std::string stripHtmlTags(std::string_view s) {
    std::string out;
    bool inTag = false;
    for (char c : s) {
        if (c == '<') inTag = true;
        else if (c == '>') inTag = false;
        else if (!inTag) out.push_back(c);
    }
    out = replaceAllCopy(std::move(out), "&lt;", "<");
    out = replaceAllCopy(std::move(out), "&gt;", ">");
    out = replaceAllCopy(std::move(out), "&quot;", "\"");
    out = replaceAllCopy(std::move(out), "&apos;", "'");
    out = replaceAllCopy(std::move(out), "&#39;", "'");
    out = replaceAllCopy(std::move(out), "&nbsp;", " ");
    out = replaceAllCopy(std::move(out), "&amp;", "&");
    return Fuzzy::trimWhitespace(out);
}

std::optional<std::string> extractXmlAttr(std::string_view tag, std::string_view attrLower) {
    const std::string lower = Fuzzy::toLowerAscii(tag);
    size_t pos = 0;
    while (pos < lower.size()) {
        const size_t found = lower.find(attrLower, pos);
        if (found == std::string::npos) return std::nullopt;
        if (found > 0) {
            const unsigned char prev = static_cast<unsigned char>(lower[found - 1]);
            if (std::isalnum(prev) || prev == '-' || prev == '_' || prev == ':') {
                pos = found + 1;
                continue;
            }
        }
        size_t cur = found + attrLower.size();
        while (cur < lower.size() && std::isspace(static_cast<unsigned char>(lower[cur]))) ++cur;
        if (cur >= lower.size() || lower[cur] != '=') {
            pos = found + 1;
            continue;
        }
        ++cur;
        while (cur < lower.size() && std::isspace(static_cast<unsigned char>(lower[cur]))) ++cur;
        if (cur >= tag.size()) return std::nullopt;
        const char quote = tag[cur];
        if (quote != '"' && quote != '\'') {
            pos = found + 1;
            continue;
        }
        ++cur;
        const size_t endQ = tag.find(quote, cur);
        if (endQ == std::string_view::npos) return std::nullopt;
        return stripHtmlTags(tag.substr(cur, endQ - cur));
    }
    return std::nullopt;
}

std::string defaultPortForScheme(std::string_view scheme) noexcept {
    if (scheme == "http") return "80";
    if (scheme == "https") return "443";
    return {};
}

} // namespace

// ---------------------------------------------------------------------------
// EngineHelper
// ---------------------------------------------------------------------------
std::string_view EngineHelper::title(models::Engine engine) noexcept {
    switch (engine) {
    case models::Engine::Google: return "Google";
    case models::Engine::DuckDuckGo: return "DuckDuckGo";
    case models::Engine::Bing: return "Bing";
    case models::Engine::Ecosia: return "Ecosia";
    case models::Engine::Startpage: return "Startpage";
    case models::Engine::Kagi: return "Kagi";
    case models::Engine::Brave: return "Brave Search";
    case models::Engine::Qwant: return "Qwant";
    case models::Engine::Custom: return "Custom";
    }
    return "Google";
}

std::string EngineHelper::rawTemplate(models::Engine engine, std::string_view customTemplate) {
    switch (engine) {
    case models::Engine::Google: return "https://www.google.com/search?q=%s";
    case models::Engine::DuckDuckGo: return "https://duckduckgo.com/?q=%s";
    case models::Engine::Bing: return "https://www.bing.com/search?q=%s";
    case models::Engine::Ecosia: return "https://www.ecosia.org/search?q=%s";
    case models::Engine::Startpage: return "https://www.startpage.com/sp/search?query=%s";
    case models::Engine::Kagi: return "https://kagi.com/search?q=%s";
    case models::Engine::Brave: return "https://search.brave.com/search?q=%s";
    case models::Engine::Qwant: return "https://www.qwant.com/?q=%s";
    case models::Engine::Custom: {
        const std::string norm = written(customTemplate);
        return accepts(norm) ? norm : rawTemplate(models::Engine::Google);
    }
    }
    return "https://www.google.com/search?q=%s";
}

std::string EngineHelper::suggestTemplate(models::Engine engine, std::string_view customSuggest) {
    switch (engine) {
    case models::Engine::Google: return "https://suggestqueries.google.com/complete/search?client=firefox&q=%s";
    case models::Engine::DuckDuckGo: return "https://duckduckgo.com/ac/?q=%s&type=list";
    case models::Engine::Bing: return "https://www.bing.com/osjson.aspx?query=%s";
    case models::Engine::Ecosia: return "https://ac.ecosia.org/autocomplete?q=%s&type=list";
    case models::Engine::Startpage: return "https://www.startpage.com/osuggestions?q=%s";
    case models::Engine::Kagi: return "https://kagi.com/api/autosuggest?q=%s";
    case models::Engine::Brave: return "https://search.brave.com/api/suggest?q=%s";
    case models::Engine::Qwant: return "https://api.qwant.com/api/suggest/?q=%s&client=opensearch";
    case models::Engine::Custom: {
        const std::string norm = written(customSuggest);
        if (!accepts(norm)) return {};
        const auto parsed = Address::parseUrl(replaceAllCopy(norm, "%s", "a"));
        if (!parsed) return {};
        if (parsed->scheme == "https") return norm;
        if (Store::testing() && parsed->scheme == "http" &&
            (parsed->host == "127.0.0.1" || parsed->host == "localhost")) {
            return norm;
        }
        return {};
    }
    }
    return {};
}

std::string EngineHelper::written(std::string_view tmpl) {
    std::string s = Fuzzy::trimWhitespace(tmpl);
    if (s.empty()) return {};
    s = replaceAllCopy(std::move(s), "{searchTerms}", "%s");
    if (s.find("://") == std::string::npos) {
        s = "https://" + s;
    }
    return s;
}

std::optional<std::string> EngineHelper::host(std::string_view tmpl) {
    const std::string clean = Fuzzy::trimWhitespace(tmpl);
    if (clean.find("%s") == std::string_view::npos) return std::nullopt;
    for (unsigned char ch : clean) {
        if (ch <= 0x20 || ch == 0x7F) return std::nullopt;
    }
    const auto a = Address::parseUrl(replaceAllCopy(clean, "%s", "a"));
    const auto b = Address::parseUrl(replaceAllCopy(clean, "%s", "b"));
    if (!a || !b) return std::nullopt;
    if ((a->scheme != "http" && a->scheme != "https") || a->host.empty() || a->host != b->host) {
        return std::nullopt;
    }
    return a->host;
}

std::optional<std::string> EngineHelper::bareHost(std::string_view tmpl) {
    const auto h = host(tmpl);
    if (!h) return std::nullopt;
    return Address::withoutWWW(*h);
}

bool EngineHelper::accepts(std::string_view tmpl) {
    return host(tmpl).has_value();
}

std::string EngineHelper::percentEncodeRFC3986(std::string_view raw) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (isUnreservedRFC3986(c)) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

std::optional<std::string> EngineHelper::searchUrl(std::string_view text, std::string_view tmpl) {
    const std::string trimmed = Fuzzy::trimWhitespace(text);
    const std::string cleanTmpl = Fuzzy::trimWhitespace(tmpl);
    if (trimmed.empty() || cleanTmpl.find("%s") == std::string_view::npos) return std::nullopt;
    for (unsigned char ch : cleanTmpl) {
        if (ch <= 0x20 || ch == 0x7F) return std::nullopt;
    }
    static constexpr std::string_view kSentinel = "SEARCHWORDSGOHERE";
    const std::string withSentinel = replaceAllCopy(cleanTmpl, "%s", kSentinel);
    const auto parsed = Address::parseUrl(withSentinel);
    if (!parsed || parsed->host.empty()) return std::nullopt;
    const std::string escaped = percentEncodeRFC3986(trimmed);
    return replaceAllCopy(Address::buildUrl(*parsed), kSentinel, escaped);
}

// ---------------------------------------------------------------------------
// KeywordMatcher
// ---------------------------------------------------------------------------
std::string KeywordMatcher::bareName(const models::Keyword& kw) {
    return EngineHelper::bareHost(kw.templateUrl).value_or(kw.templateUrl);
}

bool KeywordMatcher::accepts(std::string_view tmpl) {
    const std::string trimmed = Fuzzy::trimWhitespace(tmpl);
    if (!EngineHelper::accepts(trimmed)) return false;
    if (countOccurrences(trimmed, "%s") != 1) return false;
    static constexpr std::string_view kMarker = "SEARCHPLACEHOLDERX";
    const auto parsed = Address::parseUrl(replaceAllCopy(trimmed, "%s", kMarker));
    if (!parsed) return false;
    const bool inPath = parsed->path.find(kMarker) != std::string::npos;
    const bool inQuery = parsed->query && parsed->query->find(kMarker) != std::string::npos;
    const bool inFrag = parsed->fragment && parsed->fragment->find(kMarker) != std::string::npos;
    return inPath || inQuery || inFrag;
}

std::string KeywordMatcher::address(std::string_view typed) {
    const std::string trimmed = Fuzzy::trimWhitespace(typed);
    if (trimmed.empty()) return {};
    if (trimmed.find("://") == std::string::npos && std::isalnum(static_cast<unsigned char>(trimmed[0]))) {
        return "https://" + trimmed;
    }
    return trimmed;
}

std::optional<std::pair<models::Keyword, std::string>> KeywordMatcher::match(
    std::string_view typed, const std::vector<models::Keyword>& keywords) {
    const size_t space = typed.find(' ');
    if (space == std::string_view::npos || space == 0) return std::nullopt;
    const std::string headLower = Fuzzy::toLowerAscii(typed.substr(0, space));
    const std::string rest = Fuzzy::trimWhitespace(typed.substr(space + 1));
    if (rest.empty()) return std::nullopt;

    for (const auto& kw : keywords) {
        if (!accepts(kw.templateUrl)) continue;
        const std::string kLower = Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(kw.keyword));
        if (!kLower.empty() && kLower == headLower) {
            return std::make_pair(kw, rest);
        }
    }
    return std::nullopt;
}

std::optional<std::string> KeywordMatcher::problem(
    std::string_view word,
    std::string_view tmpl,
    const std::vector<models::Keyword>& among,
    std::optional<std::string_view> ignoreId) {
    const std::string trimmedWord = Fuzzy::trimWhitespace(word);
    if (trimmedWord.empty()) return "Enter a keyword.";
    for (char c : trimmedWord) {
        if (std::isspace(static_cast<unsigned char>(c))) return "Keywords cannot contain spaces.";
    }
    const std::string wordLower = Fuzzy::toLowerAscii(trimmedWord);
    for (const auto& existing : among) {
        if (ignoreId && existing.id == *ignoreId) continue;
        if (Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(existing.keyword)) == wordLower) {
            return "That keyword is already used.";
        }
    }
    const std::string addr = address(tmpl);
    if (!accepts(addr)) return "Enter a valid web address with %s for the search terms.";
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// SiteSearch
// ---------------------------------------------------------------------------
const std::vector<SearchSite>& SiteSearch::builtIn() {
    static const std::vector<SearchSite> kSites = [] {
        const std::string lang = windowsUserLanguageCode();
        const std::string amazon = windowsAmazonDomain();
        return std::vector<SearchSite>{
            {"Google", "google.com", "https://www.google.com/search?q=%s", {}, true},
            {"Reddit", "reddit.com", "https://www.reddit.com/search/?q=%s", {}, true},
            {"YouTube", "youtube.com", "https://www.youtube.com/results?search_query=%s", {"yt"}, true},
            {"X", "x.com", "https://x.com/search?q=%s", {"twitter"}, true},
            {"Wikipedia", "wikipedia.org", "https://" + lang + ".wikipedia.org/w/index.php?search=%s", {"wiki"}, true},
            {"GitHub", "github.com", "https://github.com/search?q=%s", {"gh"}, true},
            {"Stack Overflow", "stackoverflow.com", "https://stackoverflow.com/search?q=%s", {"so"}, true},
            {"MDN", "developer.mozilla.org", "https://developer.mozilla.org/search?q=%s", {}, true},
            {"Amazon", amazon, "https://www." + amazon + "/s?k=%s", {"amazon"}, true},
            {"Google Maps", "google.com/maps", "https://www.google.com/maps/search/%s", {"maps"}, true},
            {"IMDb", "imdb.com", "https://www.imdb.com/find/?q=%s", {}, true},
            {"Spotify", "open.spotify.com", "https://open.spotify.com/search/%s", {}, true},
            {"Figma Community", "figma.com/community",
             "https://www.figma.com/community/search?resource_type=mixed&sort_by=relevancy&query=%s", {}, true},
        };
    }();
    return kSites;
}

SiteSearch::SiteSearch(std::filesystem::path storageFile)
    : storageFile_(std::move(storageFile)) {
    if (!storageFile_.empty()) load();
}

std::vector<SearchSite> SiteSearch::learned() const {
    std::scoped_lock lock(mutex_);
    return learned_;
}

std::optional<OpenSearchDescriptor> SiteSearch::parseOpenSearchXml(std::string_view xmlUtf8) {
    if (xmlUtf8.empty() || xmlUtf8.size() > maxOpenSearchBytes) return std::nullopt;
    std::string shortName;
    std::string chosenTemplate;

    auto localTagName = [](std::string_view tagLowerStr) -> std::string_view {
        size_t endName = 0;
        while (endName < tagLowerStr.size() && !std::isspace(static_cast<unsigned char>(tagLowerStr[endName])) &&
               tagLowerStr[endName] != '/' && tagLowerStr[endName] != '>') {
            ++endName;
        }
        std::string_view name = tagLowerStr.substr(0, endName);
        if (const size_t colon = name.rfind(':'); colon != std::string_view::npos) {
            name = name.substr(colon + 1);
        }
        return name;
    };

    size_t pos = 0;
    while (pos < xmlUtf8.size()) {
        const size_t open = xmlUtf8.find('<', pos);
        if (open == std::string_view::npos) break;
        const size_t close = xmlUtf8.find('>', open + 1);
        if (close == std::string_view::npos) break;
        const std::string_view tag = xmlUtf8.substr(open + 1, close - open - 1);
        const std::string tagLower = Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(tag));
        const std::string_view localName = localTagName(tagLower);

        if (!tagLower.starts_with("/") && localName == "shortname") {
            const std::string restLower = Fuzzy::toLowerAscii(xmlUtf8.substr(close + 1));
            size_t endTag = std::string::npos;
            size_t scan = 0;
            while (scan < restLower.size()) {
                const size_t lt = restLower.find("</", scan);
                if (lt == std::string::npos) break;
                const size_t gt = restLower.find('>', lt + 2);
                if (gt == std::string::npos) break;
                const std::string closeTokStr = Fuzzy::trimWhitespace(std::string_view(restLower).substr(lt + 2, gt - lt - 2));
                const std::string_view closeTok = closeTokStr;
                const size_t colon = closeTok.rfind(':');
                const std::string_view closeLocal = (colon == std::string_view::npos) ? closeTok : closeTok.substr(colon + 1);
                if (closeLocal == "shortname") {
                    endTag = lt;
                    break;
                }
                scan = gt + 1;
            }
            if (endTag != std::string::npos) {
                shortName = stripHtmlTags(xmlUtf8.substr(close + 1, endTag));
            }
        } else if (chosenTemplate.empty() && !tagLower.starts_with("/") && localName == "url") {
            const auto typeAttr = extractXmlAttr(tag, "type");
            const auto methodAttr = extractXmlAttr(tag, "method");
            const auto tmplAttr = extractXmlAttr(tag, "template");
            const bool isHtml = typeAttr && Fuzzy::toLowerAscii(*typeAttr) == "text/html";
            const bool isGet = !methodAttr || Fuzzy::toLowerAscii(*methodAttr) == "get";
            if (isHtml && isGet && tmplAttr && !tmplAttr->empty()) {
                chosenTemplate = *tmplAttr;
            }
        }
        pos = close + 1;
    }

    if (chosenTemplate.empty()) return std::nullopt;
    // Replace {searchTerms} -> %s and strip optional {param?} placeholders.
    std::string tmpl = replaceAllCopy(std::move(chosenTemplate), "{searchTerms}", "%s");
    static const std::regex kOptionalPlaceholder(R"(\{[^{}]*\?\})");
    tmpl = std::regex_replace(tmpl, kOptionalPlaceholder, "");
    if (tmpl.find('{') != std::string::npos || countOccurrences(tmpl, "%s") != 1) {
        return std::nullopt;
    }
    return OpenSearchDescriptor{shortName, tmpl};
}

bool SiteSearch::adopt(std::string_view pageHost, std::string_view templateUrl) {
    const std::string cleanHost = Address::withoutWWW(Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(pageHost)));
    if (cleanHost.empty() || !KeywordMatcher::accepts(templateUrl)) return false;

    const std::string probePageUrl = "https://" + cleanHost + "/";
    const std::string probeTmplUrl = replaceAllCopy(std::string(templateUrl), "%s", "a");
    if (!Address::sameSite(probePageUrl, probeTmplUrl)) return false;

    const std::string pageReg = Address::registrableDomain(cleanHost);
    for (const auto& bi : builtIn()) {
        if (Address::registrableDomain(Address::withoutWWW(bi.host)) == pageReg) return false;
    }

    {
        std::scoped_lock lock(mutex_);
        for (const auto& l : learned_) {
            if (l.host == cleanHost) return false;
        }
        if (learned_.size() >= maxLearned) learned_.erase(learned_.begin());
        learned_.push_back(SearchSite{cleanHost, cleanHost, std::string(templateUrl), {}, false});
    }
    save();
    return true;
}

void SiteSearch::forget() {
    {
        std::scoped_lock lock(mutex_);
        learned_.clear();
    }
    if (!storageFile_.empty()) Disk::remove(storageFile_);
}

void SiteSearch::flush() {
    save();
    Disk::drain();
}

std::optional<SearchSite> SiteSearch::match(
    std::string_view typed,
    bool learnedToo,
    const std::vector<models::Keyword>& keywords,
    const VisitsLookupFn& visits) const {
    // Normalize runs of whitespace to single spaces, lowercase.
    std::string word;
    bool prevSpace = false;
    for (char c : Fuzzy::trimWhitespace(typed)) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!prevSpace) word.push_back(' ');
            prevSpace = true;
        } else {
            word.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            prevSpace = false;
        }
    }
    if (word.size() < 2 || word.find('/') != std::string::npos) return std::nullopt;
    const bool spaced = word.find(' ') != std::string::npos;

    struct Found {
        SearchSite site;
        size_t length = 0;
        bool whole = false;
        bool builtIn = false;
    };
    std::vector<Found> matches;

    auto testPool = [&](const SearchSite& site) {
        if (spaced) {
            const std::string nameLower = Fuzzy::toLowerAscii(site.name);
            if (nameLower.find(' ') != std::string::npos && nameLower.starts_with(word)) {
                matches.push_back(Found{site, site.name.size(), nameLower == word, true});
            }
            return;
        }
        std::vector<std::string> candidates;
        std::string compactName;
        for (char c : Fuzzy::toLowerAscii(site.name)) {
            if (c != ' ') compactName.push_back(c);
        }
        candidates.push_back(std::move(compactName));
        candidates.push_back(Address::withoutWWW(Fuzzy::toLowerAscii(site.host)));
        for (const auto& a : site.aliases) candidates.push_back(Fuzzy::toLowerAscii(a));

        size_t minLen = std::string::npos;
        bool exact = false;
        for (const auto& c : candidates) {
            if (c.starts_with(word)) {
                minLen = std::min(minLen, c.size());
                if (c == word) exact = true;
            }
        }
        if (minLen != std::string::npos) {
            matches.push_back(Found{site, minLen, exact, true});
        }
    };

    for (const auto& bi : builtIn()) testPool(bi);
    for (const auto& kw : keywords) {
        if (!KeywordMatcher::accepts(kw.templateUrl)) continue;
        const std::string cleanKw = Fuzzy::trimWhitespace(kw.keyword);
        if (cleanKw.empty()) continue;
        std::string bare = KeywordMatcher::bareName(kw);
        const size_t dot = bare.find('.');
        std::string label = (dot == std::string::npos) ? bare : bare.substr(0, dot);
        if (!label.empty()) {
            label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
        }
        SearchSite kwSite{label.empty() ? bare : label,
                          EngineHelper::bareHost(kw.templateUrl).value_or(kw.templateUrl),
                          kw.templateUrl,
                          {cleanKw},
                          true};
        testPool(kwSite);
    }

    if (learnedToo && !spaced) {
        std::scoped_lock lock(mutex_);
        for (const auto& l : learned_) {
            const std::string hLower = Fuzzy::toLowerAscii(l.host);
            if (hLower.starts_with(word)) {
                const size_t dot = hLower.find('.');
                const std::string_view firstLabel = (dot == std::string::npos) ? hLower : std::string_view(hLower).substr(0, dot);
                matches.push_back(Found{l, l.host.size(), word == firstLabel || word == hLower, false});
            }
        }
    }

    if (matches.empty()) return std::nullopt;
    if (matches.size() == 1) return matches.front().site;

    std::vector<Found> wholeMatches;
    for (const auto& f : matches) {
        if (f.whole) wholeMatches.push_back(f);
    }
    auto& pool = wholeMatches.empty() ? matches : wholeMatches;

    std::vector<SearchSite> poolSites;
    poolSites.reserve(pool.size());
    for (const auto& f : pool) poolSites.push_back(f.site);
    const std::unordered_map<std::string, int> counts = visits ? visits(poolSites) : std::unordered_map<std::string, int>{};

    auto visitCount = [&](const SearchSite& s) -> int {
        auto it = counts.find(s.host);
        return it == counts.end() ? 0 : it->second;
    };

    std::stable_sort(pool.begin(), pool.end(), [&](const Found& a, const Found& b) {
        if (a.builtIn != b.builtIn) return a.builtIn > b.builtIn;
        if (a.length != b.length) return a.length < b.length;
        return visitCount(a.site) > visitCount(b.site);
    });

    const Found& first = pool.front();
    if (wholeMatches.empty()) {
        const auto busiestIt = std::max_element(pool.begin(), pool.end(), [&](const Found& a, const Found& b) {
            return visitCount(a.site) < visitCount(b.site);
        });
        if (busiestIt != pool.end()) {
            const int busiestCount = visitCount(busiestIt->site);
            const int firstCount = visitCount(first.site);
            if (busiestCount >= 10 && busiestCount >= 3 * firstCount) {
                return busiestIt->site;
            }
        }
    }
    return first.site;
}

std::vector<std::string> SiteSearch::pastSearches(
    std::string_view siteTemplate,
    const std::vector<std::string>& visitedUrlsNewestFirst,
    size_t most) {
    std::vector<std::string> out;
    std::unordered_set<std::string> seenLower;
    for (const auto& u : visitedUrlsNewestFirst) {
        const auto w = wordsInSearchedUrl(u, siteTemplate);
        if (!w || w->empty()) continue;
        const std::string lower = Fuzzy::toLowerAscii(*w);
        if (!seenLower.insert(lower).second) continue;
        out.push_back(*w);
        if (out.size() >= most) break;
    }
    return out;
}

std::optional<std::string> SiteSearch::wordsInSearchedUrl(std::string_view url, std::string_view siteTemplate) {
    static constexpr std::string_view kMarker = "SEARCHWORDS";
    const auto shape = Address::parseUrl(replaceAllCopy(std::string(siteTemplate), "%s", kMarker));
    const auto u = Address::parseUrl(url);
    if (!shape || !u || shape->host.empty() || u->host.empty()) return std::nullopt;
    if (Address::withoutWWW(shape->host) != Address::withoutWWW(u->host)) return std::nullopt;

    const std::string shapePort = (shape->port == defaultPortForScheme(shape->scheme)) ? "" : shape->port;
    const std::string uPort = (u->port == defaultPortForScheme(u->scheme)) ? "" : u->port;
    if (shapePort != uPort) return std::nullopt;

    auto normPath = [](std::string_view p) {
        while (p.size() > 1 && p.back() == '/') p.remove_suffix(1);
        return p.empty() ? std::string_view("/") : p;
    };

    std::string extracted;
    bool matched = false;
    if (shape->query && shape->query->find(kMarker) != std::string::npos) {
        if (!u->query) return std::nullopt;
        // Find matching param in query shape.
        std::string targetKey;
        size_t pos = 0;
        while (pos <= shape->query->size()) {
            const size_t amp = shape->query->find('&', pos);
            const std::string_view kv = (amp == std::string_view::npos)
                ? std::string_view(*shape->query).substr(pos)
                : std::string_view(*shape->query).substr(pos, amp - pos);
            const size_t eq = kv.find('=');
            if (eq != std::string_view::npos && kv.substr(eq + 1) == kMarker) {
                targetKey = std::string(kv.substr(0, eq));
                break;
            }
            if (amp == std::string_view::npos) break;
            pos = amp + 1;
        }
        if (targetKey.empty() || normPath(u->path) != normPath(shape->path)) return std::nullopt;

        pos = 0;
        while (pos <= u->query->size()) {
            const size_t amp = u->query->find('&', pos);
            const std::string_view kv = (amp == std::string_view::npos)
                ? std::string_view(*u->query).substr(pos)
                : std::string_view(*u->query).substr(pos, amp - pos);
            const size_t eq = kv.find('=');
            if (eq != std::string_view::npos && kv.substr(0, eq) == targetKey) {
                extracted = urlDecodePlus(kv.substr(eq + 1));
                matched = true;
                break;
            }
            if (amp == std::string_view::npos) break;
            pos = amp + 1;
        }
    } else if (shape->path.ends_with(kMarker)) {
        const std::string_view prefix = std::string_view(shape->path).substr(0, shape->path.size() - kMarker.size());
        if (u->path.starts_with(prefix)) {
            const std::string_view rest = std::string_view(u->path).substr(prefix.size());
            if (!rest.empty() && rest.find('/') == std::string_view::npos) {
                extracted = urlDecodePercent(rest);
                matched = true;
            }
        }
    }
    if (!matched) return std::nullopt;

    const std::string trimmed = Fuzzy::trimWhitespace(extracted);
    if (trimmed.empty() || trimmed.size() > 200) return std::nullopt;
    if (trimmed.find('\n') != std::string::npos || trimmed.find('\r') != std::string::npos) return std::nullopt;
    return trimmed;
}

void SiteSearch::load() {
#if defined(SEARCH_HAS_NLOHMANN_JSON)
    std::error_code ec;
    if (!std::filesystem::exists(storageFile_, ec)) return;
    std::ifstream in(storageFile_, std::ios::binary);
    if (!in) return;
    try {
        const auto j = nlohmann::json::parse(in);
        if (!j.is_array()) {
            Store::quarantine(storageFile_);
            return;
        }
        std::scoped_lock lock(mutex_);
        learned_.clear();
        for (const auto& item : j) {
            if (!item.is_object()) continue;
            SearchSite s;
            s.host = Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(item.value("host", "")));
            s.name = s.host;
            s.templateUrl = Fuzzy::trimWhitespace(item.value("template", ""));
            s.builtIn = false;
            const std::string hostUrl = s.host.empty() ? std::string{} : ("https://" + s.host + "/");
            if (!s.host.empty() && KeywordMatcher::accepts(s.templateUrl) && Address::sameSite(hostUrl, s.templateUrl)) {
                learned_.push_back(std::move(s));
                if (learned_.size() >= maxLearned) break;
            }
        }
    } catch (...) {
        Store::quarantine(storageFile_);
    }
#endif
}

void SiteSearch::save() {
#if defined(SEARCH_HAS_NLOHMANN_JSON)
    if (storageFile_.empty()) return;
    std::vector<SearchSite> copy;
    {
        std::scoped_lock lock(mutex_);
        copy = learned_;
    }
    Disk::write(storageFile_, false, [copy = std::move(copy)]() -> std::optional<std::string> {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& s : copy) {
            arr.push_back({{"name", s.name}, {"host", s.host}, {"template", s.templateUrl}});
        }
        return arr.dump();
    });
#endif
}

// ---------------------------------------------------------------------------
// EngineSuggest & EngineSuggester
// ---------------------------------------------------------------------------
bool EngineSuggest::sendable(std::string_view typed) {
    const std::string trimmed = Fuzzy::trimWhitespace(typed);
    if (trimmed.empty() || trimmed.size() > maxTypedLength) return false;
    if (trimmed.find('\n') != std::string::npos || trimmed.find('\r') != std::string::npos) return false;
    if (Address::url(trimmed).has_value()) return false;

    if (trimmed.starts_with('/') || trimmed.starts_with('~') ||
        trimmed.starts_with("./") || trimmed.starts_with("../") ||
        trimmed.find('\\') != std::string::npos) {
        return false;
    }

    const auto tokens = Fuzzy::splitWordsLower(trimmed);
    if (tokens.empty()) return false;
    const std::string& first = tokens.front();
    if (const size_t colon = first.find(':'); colon != std::string::npos && colon > 0 && colon + 1 < first.size()) {
        if (std::isalpha(static_cast<unsigned char>(first[0]))) {
            bool schemeOk = true;
            for (size_t i = 1; i < colon; ++i) {
                if (!isValidSchemeChar(first[i])) {
                    schemeOk = false;
                    break;
                }
            }
            if (schemeOk) return false;
        }
    }

    if (tokens.size() == 1 && (first.find('.') != std::string::npos || first.find('/') != std::string::npos)) {
        return false;
    }

    for (const auto& tok : tokens) {
        if (tok.find('@') != std::string::npos && tok.find('.') != std::string::npos) return false;
        if (isSecretLikeToken(tok)) return false;
    }
    return true;
}

std::vector<std::string> EngineSuggest::parse(std::string_view jsonBytes, std::string_view asked) {
    std::vector<std::string> out;
#if defined(SEARCH_HAS_NLOHMANN_JSON)
    try {
        const auto doc = nlohmann::json::parse(jsonBytes);
        if (!doc.is_array() || doc.size() < 2 || !doc[1].is_array()) return out;
        std::unordered_set<std::string> seen;
        seen.insert(Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(asked)));
        for (const auto& entry : doc[1]) {
            if (!entry.is_string()) continue;
            const std::string s = Fuzzy::trimWhitespace(entry.get<std::string>());
            if (s.empty() || s.size() > 200) continue;
            if (s.find('\n') != std::string::npos || s.find('\r') != std::string::npos) continue;
            const std::string lower = Fuzzy::toLowerAscii(s);
            if (!seen.insert(lower).second) continue;
            out.push_back(s);
            if (out.size() >= maxResults) break;
        }
    } catch (...) {
        return {};
    }
#else
    (void)jsonBytes;
    (void)asked;
#endif
    return out;
}

struct EngineSuggester::State {
    std::atomic<uint64_t> activeRound{0};
};

EngineSuggester::EngineSuggester() : state_(std::make_shared<State>()) {}
EngineSuggester::~EngineSuggester() { stop(); }

void EngineSuggester::stop() {
    ++state_->activeRound;
}

uint64_t EngineSuggester::ask(std::string query,
                              std::string suggestTemplate,
                              ResultCallback onResult,
                              bool skipDebounce) {
    const uint64_t r = ++round_;
    state_->activeRound.store(r);
    if (query.empty() || suggestTemplate.empty()) {
        if (onResult) onResult(r, {});
        return r;
    }
    const auto reqUrlOpt = EngineHelper::searchUrl(query, suggestTemplate);
    if (!reqUrlOpt) {
        if (onResult) onResult(r, {});
        return r;
    }

    const auto reqParsed = Address::parseUrl(*reqUrlOpt);
    if (!reqParsed || reqParsed->host.empty()) {
        return r;
    }
    const bool isLoopback = (reqParsed->host == "localhost" || reqParsed->host == "127.0.0.1" || reqParsed->host == "[::1]");
    const bool allowedScheme = (reqParsed->scheme == "https") || (reqParsed->scheme == "http" && isLoopback);
    if (!allowedScheme) {
        return r;
    }

    std::thread([st = state_, r, query = std::move(query), reqUrl = *reqUrlOpt,
                 cb = std::move(onResult), skipDebounce]() {
        if (!skipDebounce) {
            std::this_thread::sleep_for(std::chrono::milliseconds(EngineSuggest::debounceMs));
        }
        if (st->activeRound.load() != r) return;

        const auto parsed = Address::parseUrl(reqUrl);
        if (!parsed || parsed->host.empty()) return;

        auto toWide = [](std::string_view u8) {
            if (u8.empty()) return std::wstring{};
            int n = MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), nullptr, 0);
            std::wstring w(static_cast<size_t>(n), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), w.data(), n);
            return w;
        };

        INTERNET_PORT port = (parsed->scheme == "https" ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT);
        if (!parsed->port.empty()) {
            unsigned int pVal = 0;
            const auto [ptr, ec] = std::from_chars(parsed->port.data(), parsed->port.data() + parsed->port.size(), pVal);
            if (ec != std::errc{} || ptr != parsed->port.data() + parsed->port.size() || pVal == 0 || pVal > 65535) {
                return;
            }
            port = static_cast<INTERNET_PORT>(pVal);
        }

        HINTERNET hSession = WinHttpOpen(L"Search/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                         WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession) return;
        WinHttpSetTimeouts(hSession, EngineSuggest::timeoutMs, EngineSuggest::timeoutMs,
                           EngineSuggest::timeoutMs, EngineSuggest::timeoutMs);

        const std::wstring wHost = toWide(parsed->host);
        std::string pathAndQuery = parsed->path.empty() ? "/" : parsed->path;
        if (parsed->query) pathAndQuery += "?" + *parsed->query;
        const std::wstring wPath = toWide(pathAndQuery);

        HINTERNET hConnect = WinHttpConnect(hSession, wHost.c_str(), port, 0);
        std::vector<std::string> results;
        bool ok200 = false;
        if (hConnect && st->activeRound.load() == r) {
            const DWORD flags = (parsed->scheme == "https" ? WINHTTP_FLAG_SECURE : 0) | WINHTTP_FLAG_REFRESH;
            HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", wPath.c_str(), nullptr,
                                                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
            if (hReq) {
                DWORD disableCookies = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
                WinHttpSetOption(hReq, WINHTTP_OPTION_DISABLE_FEATURE, &disableCookies, sizeof(disableCookies));
                static constexpr wchar_t kAccept[] = L"Accept: application/json, text/javascript;q=0.9\r\n";
                WinHttpAddRequestHeaders(hReq, kAccept, static_cast<DWORD>(-1L), WINHTTP_ADDREQ_FLAG_ADD);
                if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) &&
                    WinHttpReceiveResponse(hReq, nullptr) && st->activeRound.load() == r) {
                    DWORD statusCode = 0;
                    DWORD statusSize = sizeof(statusCode);
                    if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize,
                                            WINHTTP_NO_HEADER_INDEX) &&
                        statusCode == 200) {
                        std::string body;
                        DWORD avail = 0;
                        while (st->activeRound.load() == r && WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                            if (body.size() + avail > 256 * 1024) break;
                            const size_t cur = body.size();
                            body.resize(cur + avail);
                            DWORD read = 0;
                            if (!WinHttpReadData(hReq, body.data() + cur, avail, &read)) break;
                            body.resize(cur + read);
                        }
                        if (st->activeRound.load() == r) {
                            results = EngineSuggest::parse(body, query);
                            ok200 = true;
                        }
                    }
                }
                WinHttpCloseHandle(hReq);
            }
            WinHttpCloseHandle(hConnect);
        }
        WinHttpCloseHandle(hSession);

        if (ok200 && st->activeRound.load() == r && cb) {
            cb(r, std::move(results));
        }
    }).detach();

    return r;
}

} // namespace search::core
