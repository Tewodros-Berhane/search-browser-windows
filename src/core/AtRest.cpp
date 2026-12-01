#include "core/AtRest.hpp"

#include "core/Address.hpp"

#ifdef _WIN32
#include <windows.h>
#include <winnls.h>
#endif

#include <algorithm>
#include <cctype>
#include <limits>
#include <list>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace search::core {

namespace {

constexpr uint32_t adaptBias(uint32_t delta, uint32_t numPoints, bool firstTime) noexcept {
    delta = firstTime ? (delta / Punycode::kDamp) : (delta >> 1);
    delta += delta / numPoints;
    uint32_t k = 0;
    while (delta > ((Punycode::kBase - Punycode::kTMin) * Punycode::kTMax) / 2) {
        delta /= (Punycode::kBase - Punycode::kTMin);
        k += Punycode::kBase;
    }
    return k + ((Punycode::kBase - Punycode::kTMin + 1) * delta) / (delta + Punycode::kSkew);
}

char encodeDigit(uint32_t d) noexcept {
    return static_cast<char>((d < 26) ? ('a' + d) : ('0' + (d - 26)));
}

std::optional<uint32_t> decodeDigit(char c) noexcept {
    if (c >= '0' && c <= '9') return static_cast<uint32_t>(26 + (c - '0'));
    if (c >= 'A' && c <= 'Z') return static_cast<uint32_t>(c - 'A');
    if (c >= 'a' && c <= 'z') return static_cast<uint32_t>(c - 'a');
    return std::nullopt;
}

bool isValidUnicodeScalar(uint32_t cp) noexcept {
    return cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF);
}

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string trimDots(std::string_view s) {
    size_t a = 0;
    while (a < s.size() && s[a] == '.') ++a;
    size_t b = s.size();
    while (b > a && s[b - 1] == '.') --b;
    return std::string(s.substr(a, b - a));
}

bool allAscii(std::string_view s) noexcept {
    for (unsigned char c : s) {
        if (c >= 0x80) return false;
    }
    return true;
}

bool allAsciiU32(std::u32string_view s) noexcept {
    for (char32_t c : s) {
        if (c >= 0x80) return false;
    }
    return true;
}

std::vector<std::string_view> splitPreservingEmpty(std::string_view s, char sep) {
    std::vector<std::string_view> parts;
    size_t start = 0;
    while (true) {
        const size_t pos = s.find(sep, start);
        if (pos == std::string_view::npos) {
            parts.push_back(s.substr(start));
            break;
        }
        parts.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

std::vector<std::string_view> splitDroppingEmpty(std::string_view s, char sep) {
    std::vector<std::string_view> parts;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == sep) ++i;
        size_t j = i;
        while (j < s.size() && s[j] != sep) ++j;
        if (j > i) parts.push_back(s.substr(i, j - i));
        i = j;
    }
    return parts;
}

std::u32string utf8ToU32(std::string_view s) {
    std::u32string out;
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char b = static_cast<unsigned char>(s[i]);
        char32_t cp = 0;
        size_t adv = 1;
        if (b < 0x80) {
            cp = b;
        } else if ((b & 0xE0) == 0xC0 && i + 1 < s.size()) {
            cp = ((b & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
            adv = 2;
        } else if ((b & 0xF0) == 0xE0 && i + 2 < s.size()) {
            cp = ((b & 0x0F) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(s[i + 2]) & 0x3F);
            adv = 3;
        } else if ((b & 0xF8) == 0xF0 && i + 3 < s.size()) {
            cp = ((b & 0x07) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
                 ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(s[i + 3]) & 0x3F);
            adv = 4;
        }
        out.push_back(cp);
        i += adv;
    }
    return out;
}

std::string u32ToUtf8(std::u32string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char32_t cp : s) {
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
    return out;
}

std::string nfkcNormalizeUtf8(std::string_view utf8, bool lowercase = false) {
#ifdef _WIN32
    const int wn = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (wn <= 0) return std::string(utf8);
    std::wstring w(static_cast<size_t>(wn), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), w.data(), wn);
    const int nLen = NormalizeString(NormalizationKC, w.c_str(), wn, nullptr, 0);
    if (nLen <= 0) return std::string(utf8);
    std::wstring norm(static_cast<size_t>(nLen), L'\0');
    const int actual = NormalizeString(NormalizationKC, w.c_str(), wn, norm.data(), nLen);
    if (actual <= 0) return std::string(utf8);
    norm.resize(static_cast<size_t>(actual));
    if (lowercase && !norm.empty()) {
        const int lowLen = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
                                         norm.data(), static_cast<int>(norm.size()), nullptr, 0, nullptr, nullptr, 0);
        if (lowLen > 0) {
            std::wstring lowerW(static_cast<size_t>(lowLen), L'\0');
            if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
                              norm.data(), static_cast<int>(norm.size()),
                              lowerW.data(), lowLen, nullptr, nullptr, 0) > 0) {
                norm = std::move(lowerW);
            }
        }
    }
    const int u8n = WideCharToMultiByte(CP_UTF8, 0, norm.data(), static_cast<int>(norm.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (u8n <= 0) return std::string(utf8);
    std::string out(static_cast<size_t>(u8n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, norm.data(), static_cast<int>(norm.size()), out.data(), u8n, nullptr, nullptr);
    return out;
#else
    (void)lowercase;
    return std::string(utf8);
#endif
}

std::string stripIpv6Brackets(std::string_view host) {
    if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
        return std::string(host.substr(1, host.size() - 2));
    }
    return std::string(host);
}

std::string percentDecode(std::string_view sv) {
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        return -1;
    };
    std::string out;
    out.reserve(sv.size());
    for (size_t i = 0; i < sv.size(); ++i) {
        if (sv[i] == '%' && i + 2 < sv.size()) {
            const int hi = hex(sv[i + 1]);
            const int lo = hex(sv[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(sv[i]);
    }
    return out;
}

std::string basenameOfPath(std::string_view path) {
    if (path.empty() || path == "/") return {};
    while (path.size() > 1 && path.back() == '/') path.remove_suffix(1);
    const size_t slash = path.rfind('/');
    return percentDecode((slash == std::string_view::npos) ? path : path.substr(slash + 1));
}

bool equalUrlSchemeHostPath(std::string_view a, std::string_view b) {
    const auto pa = Address::parseUrl(a);
    const auto pb = Address::parseUrl(b);
    if (!pa || !pb) return a == b;
    return pa->scheme == pb->scheme && pa->host == pb->host && pa->path == pb->path;
}

} // namespace

std::optional<std::string> Punycode::encode(std::u32string_view label) {
    std::string out;
    uint32_t basic = 0;
    for (char32_t ch : label) {
        if (ch < kInitialN) {
            out.push_back(static_cast<char>(ch));
            ++basic;
        }
    }
    uint32_t handled = basic;
    if (basic > 0) out.push_back('-');

    uint32_t n = kInitialN;
    uint32_t delta = 0;
    uint32_t bias = kInitialBias;
    const uint32_t total = static_cast<uint32_t>(label.size());

    while (handled < total) {
        uint32_t m = std::numeric_limits<uint32_t>::max();
        for (char32_t ch : label) {
            if (static_cast<uint32_t>(ch) >= n && static_cast<uint32_t>(ch) < m) {
                m = static_cast<uint32_t>(ch);
            }
        }
        const uint64_t step = static_cast<uint64_t>(m - n) * static_cast<uint64_t>(handled + 1);
        if (step > static_cast<uint64_t>(std::numeric_limits<int32_t>::max()) - delta) {
            return std::nullopt;
        }
        delta += static_cast<uint32_t>(step);
        n = m;

        for (char32_t ch : label) {
            const uint32_t v = static_cast<uint32_t>(ch);
            if (v < n) {
                if (delta >= static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) return std::nullopt;
                ++delta;
            } else if (v == n) {
                uint32_t q = delta;
                for (uint32_t k = kBase;; k += kBase) {
                    const uint32_t t = (k <= bias) ? kTMin : ((k >= bias + kTMax) ? kTMax : (k - bias));
                    if (q < t) break;
                    out.push_back(encodeDigit(t + ((q - t) % (kBase - t))));
                    q = (q - t) / (kBase - t);
                }
                out.push_back(encodeDigit(q));
                bias = adaptBias(delta, handled + 1, handled == basic);
                delta = 0;
                ++handled;
            }
        }
        ++delta;
        ++n;
    }
    return out;
}

std::optional<std::u32string> Punycode::decode(std::string_view asciiLabel) {
    if (!allAscii(asciiLabel)) return std::nullopt;

    std::u32string out;
    size_t start = 0;
    if (const size_t dash = asciiLabel.rfind('-'); dash != std::string_view::npos) {
        for (size_t k = 0; k < dash; ++k) {
            out.push_back(static_cast<unsigned char>(asciiLabel[k]));
        }
        start = dash + 1;
    }

    uint32_t n = kInitialN;
    uint32_t i = 0;
    uint32_t bias = kInitialBias;
    size_t idx = start;
    constexpr uint64_t kMaxI32 = static_cast<uint64_t>(std::numeric_limits<int32_t>::max());

    while (idx < asciiLabel.size()) {
        const uint32_t oldI = i;
        uint32_t w = 1;
        for (uint32_t k = kBase;; k += kBase) {
            if (idx >= asciiLabel.size()) return std::nullopt;
            const auto digit = decodeDigit(asciiLabel[idx++]);
            if (!digit) return std::nullopt;

            const uint64_t prod = static_cast<uint64_t>(*digit) * static_cast<uint64_t>(w);
            if (prod > kMaxI32 || static_cast<uint64_t>(i) + prod > kMaxI32) return std::nullopt;
            i += static_cast<uint32_t>(prod);

            const uint32_t t = (k <= bias) ? kTMin : ((k >= bias + kTMax) ? kTMax : (k - bias));
            if (*digit < t) break;
            const uint64_t nextW = static_cast<uint64_t>(w) * static_cast<uint64_t>(kBase - t);
            if (nextW > kMaxI32) return std::nullopt;
            w = static_cast<uint32_t>(nextW);
        }

        const uint32_t count = static_cast<uint32_t>(out.size() + 1);
        bias = adaptBias(i - oldI, count, oldI == 0);
        const uint64_t nextN = static_cast<uint64_t>(n) + static_cast<uint64_t>(i / count);
        if (!isValidUnicodeScalar(static_cast<uint32_t>(nextN)) || nextN > kMaxI32) return std::nullopt;
        n = static_cast<uint32_t>(nextN);
        i %= count;
        out.insert(out.begin() + static_cast<ptrdiff_t>(i), static_cast<char32_t>(n));
        ++i;
    }
    return out;
}

bool Hosts::isAddress(std::string_view hostLower) noexcept {
    if (hostLower.find(':') != std::string_view::npos) return true;
    const auto parts = splitPreservingEmpty(hostLower, '.');
    if (parts.size() != 4) return false;
    for (auto p : parts) {
        if (p.empty() || p.size() > 3) return false;
        uint32_t v = 0;
        for (char c : p) {
            if (c < '0' || c > '9') return false;
            v = v * 10u + static_cast<uint32_t>(c - '0');
        }
        if (v > 255) return false;
    }
    return true;
}

bool Hosts::isLoopback(std::string_view hostLower) noexcept {
    if (hostLower == "localhost" || hostLower.ends_with(".localhost") || hostLower == "::1") {
        return true;
    }
    return isAddress(hostLower) && hostLower.starts_with("127.");
}

std::string Hosts::ascii(std::string_view host) {
    const std::string trimmed = trimDots(toLowerAscii(host));
    if (allAscii(trimmed)) return trimmed;

    const std::string precomposed = trimDots(toLowerAscii(nfkcNormalizeUtf8(trimmed, true)));
    const auto labels = splitPreservingEmpty(precomposed, '.');
    std::string out;
    for (size_t i = 0; i < labels.size(); ++i) {
        if (i > 0) out.push_back('.');
        const std::string_view lbl = labels[i];
        if (allAscii(lbl)) {
            out += lbl;
        } else if (const auto enc = Punycode::encode(utf8ToU32(lbl))) {
            out += "xn--";
            out += *enc;
        } else {
            out += lbl;
        }
    }
    return out;
}

bool Hosts::safe(std::u32string_view unicodeLabel) noexcept {
    enum Script { Latin, LatinExtra, Cjk, Hangul, Arabic, Hebrew, Thai, Devanagari };
    std::unordered_set<int> scripts;
    bool latin = false;
    bool strokes = false;
    int others = 0;
    bool hasCjk = false;
    bool hasHangul = false;

    auto addScript = [&](Script s) {
        if (s == Latin || s == LatinExtra) {
            latin = true;
            scripts.insert(s);
            return;
        }
        if (scripts.insert(s).second) {
            ++others;
            if (s == Cjk) hasCjk = true;
            if (s == Hangul) hasHangul = true;
        }
    };

    for (char32_t ch : unicodeLabel) {
        const uint32_t v = static_cast<uint32_t>(ch);
        if ((v >= 0x30 && v <= 0x39) || v == 0x2D) continue;
        if (v == 0xF0 || v == 0xFE || v == 0x131 || v == 0x138 ||
            v == 0x13F || v == 0x140 || v == 0x149 || v == 0x17F) {
            return false;
        }
        if (v >= 0x61 && v <= 0x7A) { addScript(Latin); continue; }
        if ((v >= 0xDF && v <= 0xF6) || (v >= 0xF8 && v <= 0x17F)) { addScript(LatinExtra); continue; }
        if (v == 0x30FC || v == 0x30CE || v == 0x4E00 || v == 0x4E28 ||
            v == 0x4E36 || v == 0x30FD || v == 0x30FE) {
            strokes = true;
            addScript(Cjk);
            continue;
        }
        if ((v >= 0x3041 && v <= 0x3096) || (v >= 0x309D && v <= 0x309F) ||
            (v >= 0x30A1 && v <= 0x30FA) || v == 0x30FF ||
            (v >= 0x3400 && v <= 0x4DBF) || (v >= 0x4E00 && v <= 0x9FFF)) {
            addScript(Cjk);
            continue;
        }
        if (v >= 0xAC00 && v <= 0xD7A3) { addScript(Hangul); continue; }
        if ((v >= 0x0620 && v <= 0x064A) || (v >= 0x0660 && v <= 0x0669) ||
            (v >= 0x0671 && v <= 0x06D3) || (v >= 0x06F0 && v <= 0x06FF)) {
            addScript(Arabic);
            continue;
        }
        if (v >= 0x05D0 && v <= 0x05EA) { addScript(Hebrew); continue; }
        if ((v >= 0x0E01 && v <= 0x0E3A) || (v >= 0x0E40 && v <= 0x0E4E) ||
            (v >= 0x0E50 && v <= 0x0E59)) {
            addScript(Thai);
            continue;
        }
        if ((v >= 0x0901 && v <= 0x0939) || (v >= 0x093C && v <= 0x094D) ||
            v == 0x0950 || (v >= 0x0966 && v <= 0x096F)) {
            addScript(Devanagari);
            continue;
        }
        return false;
    }

    if (others > 1) return false;
    if (strokes && latin) return false;
    if (others == 0) return true;
    return !latin || hasCjk || hasHangul;
}

std::string Hosts::display(std::string_view asciiHost) {
    const auto labels = splitPreservingEmpty(asciiHost, '.');
    bool hasPuny = false;
    for (auto l : labels) {
        if (l.starts_with("xn--")) {
            hasPuny = true;
            break;
        }
    }
    if (!hasPuny) return std::string(asciiHost);

    std::string out;
    for (size_t i = 0; i < labels.size(); ++i) {
        if (i > 0) out.push_back('.');
        const std::string_view lbl = labels[i];
        if (!lbl.starts_with("xn--")) {
            out += lbl;
            continue;
        }
        const auto dec = Punycode::decode(lbl.substr(4));
        if (!dec || dec->empty() || allAsciiU32(*dec) || !safe(*dec)) {
            return std::string(asciiHost); // All-or-nothing fallback to raw punycode
        }
        out += u32ToUtf8(*dec);
    }
    return out;
}

std::string Registrable::domain(std::string_view host, const SuffixPredicate& isSuffix) {
    const std::string name = trimDots(toLowerAscii(host));
    const auto labels = splitDroppingEmpty(name, '.');
    bool allDigits = !labels.empty();
    for (auto l : labels) {
        if (l.empty()) { allDigits = false; break; }
        for (char c : l) {
            if (c < '0' || c > '9') { allDigits = false; break; }
        }
        if (!allDigits) break;
    }
    const bool isAddr = (name.find(':') != std::string::npos) || allDigits;
    if (!isSuffix || isAddr || labels.size() <= 1 || isSuffix(name)) {
        return name;
    }

    for (size_t count = labels.size() - 1; count >= 1; --count) {
        std::string suffix;
        for (size_t k = labels.size() - count; k < labels.size(); ++k) {
            if (!suffix.empty()) suffix.push_back('.');
            suffix += labels[k];
        }
        if (isSuffix(suffix)) {
            std::string reg;
            for (size_t k = labels.size() - (count + 1); k < labels.size(); ++k) {
                if (!reg.empty()) reg.push_back('.');
                reg += labels[k];
            }
            return reg;
        }
    }
    return name;
}

bool Registrable::sameSite(std::string_view hostA,
                           std::string_view hostB,
                           const SuffixPredicate& isSuffix) {
    const std::string a = toLowerAscii(hostA);
    const std::string b = toLowerAscii(hostB);
    if (a == b) return true;
    const std::string left = domain(a, isSuffix);
    return left.find('.') != std::string::npos && left == domain(b, isSuffix);
}

std::string AtRest::text() const {
    return (kind == AtRestKind::NotSecure ? std::string("Not secure \xE2\x80\x94 ") : std::string{}) +
           lead + name + tail;
}

bool AtRest::warns() const noexcept {
    if (kind == AtRestKind::NotSecure) return true;
    if (kind != AtRestKind::Secure) return false;
    const std::string combined = lead + name;
    for (auto lbl : splitDroppingEmpty(combined, '.')) {
        if (lbl.starts_with("xn--")) return true;
    }
    return false;
}

std::optional<AtRest> AtRest::make(std::string_view rawUrl,
                                   const Registrable::SuffixPredicate& isSuffix) {
    const auto parts = Address::parseUrl(rawUrl);
    if (!parts || parts->scheme.empty()) return std::nullopt;

    if (parts->scheme == "http" || parts->scheme == "https") {
        const std::string rawHost = stripIpv6Brackets(parts->host);
        if (rawHost.empty()) return std::nullopt;

        const std::string ascii = Hosts::ascii(rawHost);
        const bool ip = Hosts::isAddress(ascii);
        std::string bare = ascii;
        if (!ip && ascii.starts_with("www.") && splitDroppingEmpty(ascii, '.').size() > 2) {
            bare = ascii.substr(4);
        }

        const std::string domain = ip ? bare : Registrable::domain(bare, isSuffix);
        const std::string shown = Hosts::display(bare);
        const size_t domainCount = splitDroppingEmpty(domain, '.').size();
        const auto labels = splitPreservingEmpty(shown, '.');

        std::string lead;
        std::string name;
        if (ip) {
            name = (ascii.find(':') != std::string::npos) ? ("[" + ascii + "]") : ascii;
        } else if (labels.size() > domainCount && domainCount > 0) {
            for (size_t i = 0; i < labels.size() - domainCount; ++i) {
                if (i > 0) lead.push_back('.');
                lead += labels[i];
            }
            lead.push_back('.');
            for (size_t i = labels.size() - domainCount; i < labels.size(); ++i) {
                if (i > labels.size() - domainCount) name.push_back('.');
                name += labels[i];
            }
        } else {
            name = shown;
        }

        std::string tail;
        if (!parts->port.empty()) {
            const std::string_view stdPort = (parts->scheme == "https") ? "443" : "80";
            if (parts->port != stdPort) tail = ":" + parts->port;
        }

        const bool secure = (parts->scheme == "https") || Hosts::isLoopback(ascii);
        return AtRest{secure ? AtRestKind::Secure : AtRestKind::NotSecure,
                      std::move(lead), std::move(name), std::move(tail)};
    }

    if (parts->scheme == "file") {
        const std::string base = basenameOfPath(parts->path);
        return AtRest{AtRestKind::File, "", base.empty() ? "File" : base, ""};
    }

    if (parts->scheme == "about") return std::nullopt;

    if (parts->scheme == "chrome-extension" || parts->scheme == "webkit-extension") {
        return AtRest{AtRestKind::Other, "", "Extension page", ""};
    }
    return AtRest{AtRestKind::Other, "", "Not a website", ""};
}

std::optional<AtRest> AtRest::of(std::string_view rawUrl,
                                 const Registrable::SuffixPredicate& isSuffix) {
    if (isSuffix) return make(rawUrl, isSuffix);

    struct CacheState {
        std::mutex mu;
        std::list<std::string> lru;
        std::unordered_map<std::string, std::pair<std::optional<AtRest>, std::list<std::string>::iterator>> map;
    };
    static CacheState cache;

    const std::string key(rawUrl);
    {
        std::lock_guard<std::mutex> lk(cache.mu);
        if (const auto it = cache.map.find(key); it != cache.map.end()) {
            cache.lru.splice(cache.lru.begin(), cache.lru, it->second.second);
            return it->second.first;
        }
    }

    auto computed = make(rawUrl, nullptr);
    {
        std::lock_guard<std::mutex> lk(cache.mu);
        if (cache.map.find(key) == cache.map.end()) {
            if (cache.map.size() >= kCacheLimit && !cache.lru.empty()) {
                cache.map.erase(cache.lru.back());
                cache.lru.pop_back();
            }
            cache.lru.push_front(key);
            cache.map.emplace(key, std::make_pair(computed, cache.lru.begin()));
        }
    }
    return computed;
}

std::optional<AtRest> AtRest::said(std::string_view rawUrl,
                                   bool always,
                                   std::optional<std::string_view> extensionNewTabUrl,
                                   const Registrable::SuffixPredicate& isSuffix) {
    const auto rest = of(rawUrl, isSuffix);
    if (!rest) return std::nullopt;
    if (!always && !rest->warns()) return std::nullopt;
    if (rest->kind == AtRestKind::Other && extensionNewTabUrl &&
        equalUrlSchemeHostPath(rawUrl, *extensionNewTabUrl)) {
        return std::nullopt;
    }
    return rest;
}

} // namespace search::core
