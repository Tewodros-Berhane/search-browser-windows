#include "core/Address.hpp"
#include "core/Fuzzy.hpp"

#include <windows.h>
#include <shlwapi.h>

#include <array>
#include <cctype>
#include <filesystem>
#include <string>
#include <vector>

namespace search::core {

namespace {

bool isAsciiAlpha(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool isAsciiAlnum(char c) noexcept {
    return isAsciiAlpha(c) || (c >= '0' && c <= '9');
}

bool isValidSchemeChar(char c) noexcept {
    return isAsciiAlnum(c) || c == '+' || c == '-' || c == '.';
}

bool isValidScheme(std::string_view s) noexcept {
    if (s.empty() || !isAsciiAlpha(s[0])) return false;
    for (size_t i = 1; i < s.size(); ++i) {
        if (!isValidSchemeChar(s[i])) return false;
    }
    return true;
}

bool parseIpv4Octets(std::string_view host, std::array<uint8_t, 4>& octets) noexcept {
    size_t idx = 0;
    size_t pos = 0;
    while (pos <= host.size()) {
        const size_t dot = host.find('.', pos);
        const std::string_view part = (dot == std::string_view::npos) ? host.substr(pos) : host.substr(pos, dot - pos);
        if (part.empty() || part.size() > 3 || idx >= 4) return false;
        int val = 0;
        for (char c : part) {
            if (c < '0' || c > '9') return false;
            val = val * 10 + (c - '0');
        }
        if (val > 255) return false;
        octets[idx++] = static_cast<uint8_t>(val);
        if (dot == std::string_view::npos) break;
        pos = dot + 1;
    }
    return idx == 4;
}

bool isLanName(std::string_view host) noexcept {
    static constexpr std::array<std::string_view, 6> kLan{
        "local", "lan", "home", "home.arpa", "localdomain", "internal",
    };
    for (std::string_view s : kLan) {
        if (host == s) return true;
        if (host.size() > s.size() + 1 &&
            host.ends_with(s) &&
            host[host.size() - s.size() - 1] == '.') {
            return true;
        }
    }
    return false;
}

bool isPrivateIpv4(const std::array<uint8_t, 4>& o) noexcept {
    if (o[0] == 10) return true;
    if (o[0] == 192 && o[1] == 168) return true;
    if (o[0] == 172 && o[1] >= 16 && o[1] <= 31) return true;
    return false;
}

bool defaultRegistrySchemeHandlerExists(std::string_view schemeLower) {
    if (schemeLower.empty()) return false;
    std::wstring subkey;
    subkey.reserve(schemeLower.size() + 24);
    for (char c : schemeLower) subkey.push_back(static_cast<wchar_t>(c));
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, subkey.c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    const LONG hasProto = RegQueryValueExW(hKey, L"URL Protocol", nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(hKey);
    if (hasProto != ERROR_SUCCESS) return false;

    std::wstring cmdSubkey = subkey + L"\\shell\\open\\command";
    wchar_t cmdBuf[512]{};
    DWORD bytes = sizeof(cmdBuf);
    if (RegGetValueW(HKEY_CLASSES_ROOT, cmdSubkey.c_str(), nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
                     nullptr, cmdBuf, &bytes) != ERROR_SUCCESS) {
        return false;
    }
    std::wstring cmdLower(cmdBuf);
    for (wchar_t& wc : cmdLower) {
        if (wc >= L'A' && wc <= L'Z') wc = static_cast<wchar_t>(wc - L'A' + L'a');
    }
    // Reject if this points back to our own exe.
    wchar_t selfExe[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, selfExe, MAX_PATH) > 0) {
        const wchar_t* slash = wcsrchr(selfExe, L'\\');
        std::wstring base = slash ? (slash + 1) : selfExe;
        for (wchar_t& wc : base) {
            if (wc >= L'A' && wc <= L'Z') wc = static_cast<wchar_t>(wc - L'A' + L'a');
        }
        if (!base.empty() && cmdLower.find(base) != std::wstring::npos) return false;
    }
    return !cmdLower.empty();
}

std::string percentEncodeFilePath(std::string_view utf8Path) {
    std::string out = "file://";
    const bool isUnc = utf8Path.starts_with("\\\\") || utf8Path.starts_with("//");
    std::string_view src = utf8Path;
    if (isUnc) {
        src.remove_prefix(2);
    } else if (!src.empty() && src[0] != '/') {
        out.push_back('/');
    }
    for (unsigned char c : src) {
        if (c == '\\') {
            out.push_back('/');
        } else if (isAsciiAlnum(static_cast<char>(c)) || c == '-' || c == '_' || c == '.' || c == '~' ||
                   c == '/' || c == ':') {
            out.push_back(static_cast<char>(c));
        } else {
            static constexpr char hex[] = "0123456789ABCDEF";
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

std::string expandEnvHome() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return {};
    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return {};
    std::string res(static_cast<size_t>(utf8Len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), res.data(), utf8Len, nullptr, nullptr);
    return res;
}

} // namespace

bool Address::isOurScheme(std::string_view schemeLower) noexcept {
    return schemeLower == "http" || schemeLower == "https" || schemeLower == "file" ||
           schemeLower == "about" || schemeLower == "data" || schemeLower == "search";
}

std::optional<UrlParts> Address::parseUrl(std::string_view raw) {
    if (raw.empty()) return std::nullopt;
    const size_t colon = raw.find(':');
    if (colon == std::string_view::npos) return std::nullopt;
    std::string scheme = Fuzzy::toLowerAscii(raw.substr(0, colon));
    if (!isValidScheme(scheme)) return std::nullopt;

    UrlParts out;
    out.scheme = std::move(scheme);
    std::string_view rest = raw.substr(colon + 1);

    const size_t hashPos = rest.find('#');
    if (hashPos != std::string_view::npos) {
        out.fragment = std::string(rest.substr(hashPos + 1));
        rest = rest.substr(0, hashPos);
    }

    const size_t queryPos = rest.find('?');
    if (queryPos != std::string_view::npos) {
        out.query = std::string(rest.substr(queryPos + 1));
        rest = rest.substr(0, queryPos);
    }

    if (rest.starts_with("//")) {
        out.hasAuthority = true;
        rest.remove_prefix(2);
        const size_t slashPos = rest.find('/');
        std::string_view auth = (slashPos == std::string_view::npos) ? rest : rest.substr(0, slashPos);
        out.path = (slashPos == std::string_view::npos) ? std::string{} : std::string(rest.substr(slashPos));

        const size_t atPos = auth.rfind('@');
        std::string_view hostPort = auth;
        if (atPos != std::string_view::npos) {
            out.userinfo = std::string(auth.substr(0, atPos));
            hostPort = auth.substr(atPos + 1);
        }

        if (hostPort.starts_with('[')) {
            const size_t closeBracket = hostPort.find(']');
            if (closeBracket == std::string_view::npos) return std::nullopt;
            out.host = Fuzzy::toLowerAscii(hostPort.substr(0, closeBracket + 1));
            std::string_view after = hostPort.substr(closeBracket + 1);
            if (!after.empty()) {
                if (!after.starts_with(':') || after.size() == 1) return std::nullopt;
                out.port = std::string(after.substr(1));
            }
        } else {
            const size_t portColon = hostPort.rfind(':');
            if (portColon != std::string_view::npos) {
                out.host = Fuzzy::toLowerAscii(hostPort.substr(0, portColon));
                std::string_view portView = hostPort.substr(portColon + 1);
                if (portView.empty()) return std::nullopt;
                out.port = std::string(portView);
            } else {
                out.host = Fuzzy::toLowerAscii(hostPort);
            }
        }
        if (out.host.empty() && !(out.scheme == "file" && !out.path.empty())) return std::nullopt;
        if (!out.port.empty()) {
            for (char c : out.port) {
                if (c < '0' || c > '9') return std::nullopt;
            }
        }
    } else {
        out.path = std::string(rest);
    }

    return out;
}

std::string Address::buildUrl(const UrlParts& p) {
    std::string out = p.scheme;
    out.push_back(':');
    if (p.hasAuthority) {
        out += "//";
        if (!p.userinfo.empty()) {
            out += p.userinfo;
            out.push_back('@');
        }
        out += p.host;
        if (!p.port.empty()) {
            out.push_back(':');
            out += p.port;
        }
    }
    out += p.path;
    if (p.query.has_value()) {
        out.push_back('?');
        out += *p.query;
    }
    if (p.fragment.has_value()) {
        out.push_back('#');
        out += *p.fragment;
    }
    return out;
}

std::optional<std::string> Address::otherApp(
    std::string_view typed,
    const std::function<bool(std::string_view url, std::string_view scheme)>& opener) {
    const std::string text = Fuzzy::trimWhitespace(typed);
    if (text.empty() || text.find(' ') != std::string::npos) return std::nullopt;
    const size_t sep = text.find("://");
    if (sep == std::string_view::npos || sep == 0) return std::nullopt;

    const std::string scheme = Fuzzy::toLowerAscii(std::string_view(text).substr(0, sep));
    if (isOurScheme(scheme) || scheme == "javascript" || scheme == "blob") return std::nullopt;
    if (!isValidScheme(scheme)) return std::nullopt;

    const auto parsed = parseUrl(text);
    if (!parsed || parsed->scheme != scheme) return std::nullopt;

    const bool canOpen = opener ? opener(text, scheme) : defaultRegistrySchemeHandlerExists(scheme);
    if (!canOpen) return std::nullopt;
    return text;
}

std::optional<std::string> Address::fileUrl(std::string_view typed) {
    const std::string text = Fuzzy::trimWhitespace(typed);
    if (text.empty()) return std::nullopt;

    std::string expanded;
    const bool unixAbs = text.starts_with('/') && !text.starts_with("//");
    const bool tilde = text.starts_with("~/");
    const bool winDrive = text.size() >= 3 && isAsciiAlpha(text[0]) && text[1] == ':' &&
                          (text[2] == '\\' || text[2] == '/');
    const bool unc = text.starts_with("\\\\");

    if (!unixAbs && !tilde && !winDrive && !unc) return std::nullopt;

    if (tilde) {
        const std::string home = expandEnvHome();
        if (home.empty()) return std::nullopt;
        expanded = home + text.substr(1);
    } else {
        expanded = text;
    }

    std::wstring widePath;
    if (!expanded.empty()) {
        const int needed = MultiByteToWideChar(CP_UTF8, 0, expanded.data(), static_cast<int>(expanded.size()), nullptr, 0);
        if (needed > 0) {
            widePath.resize(static_cast<size_t>(needed));
            MultiByteToWideChar(CP_UTF8, 0, expanded.data(), static_cast<int>(expanded.size()), widePath.data(), needed);
        }
    }
    std::error_code ec;
    const std::filesystem::path fsPath(widePath);
    if (widePath.empty() || !std::filesystem::is_regular_file(fsPath, ec) || ec) return std::nullopt;

    return percentEncodeFilePath(expanded);
}

std::optional<std::string> Address::url(std::string_view typed) {
    const std::string text = Fuzzy::trimWhitespace(typed);
    if (text.empty()) return std::nullopt;
    for (unsigned char ch : text) {
        if (ch <= 0x20 || ch == 0x7F) return std::nullopt;
    }

    if (const size_t sep = text.find("://"); sep != std::string_view::npos) {
        if (sep == 0) return std::nullopt;
        const std::string scheme = Fuzzy::toLowerAscii(std::string_view(text).substr(0, sep));
        if (!isOurScheme(scheme)) return std::nullopt;
        auto parsed = parseUrl(text);
        if (!parsed) return std::nullopt;
        return buildUrl(*parsed);
    }

    const std::string lower = Fuzzy::toLowerAscii(text);
    if (lower.starts_with("about:") || lower.starts_with("data:")) {
        const size_t colon = text.find(':');
        return lower.substr(0, colon) + text.substr(colon);
    }

    // Extract authority portion before /, ?, or #.
    size_t headEnd = text.find_first_of("/?#");
    std::string_view head = (headEnd == std::string_view::npos) ? std::string_view(text) : std::string_view(text).substr(0, headEnd);
    if (head.find('@') != std::string_view::npos) return std::nullopt;

    if (head.starts_with("[::1]")) {
        auto parsed = parseUrl("http://" + text);
        if (!parsed) return std::nullopt;
        return buildUrl(*parsed);
    }

    const size_t colonPos = head.find(':');
    std::string_view hostRaw = (colonPos == std::string_view::npos) ? head : head.substr(0, colonPos);
    if (colonPos != std::string_view::npos) {
        std::string_view portStr = head.substr(colonPos + 1);
        if (portStr.empty()) return std::nullopt;
        for (char c : portStr) {
            if (c < '0' || c > '9') return std::nullopt;
        }
    }

    const std::string hostLower = Fuzzy::toLowerAscii(hostRaw);
    if (!looksLikeHost(hostLower)) return std::nullopt;

    const std::string candidate = (isLocalHost(hostLower) ? "http://" : "https://") + text;
    auto parsed = parseUrl(candidate);
    if (!parsed) return std::nullopt;
    return buildUrl(*parsed);
}

std::string Address::reachable(std::string_view rawUrl) {
    auto parsed = parseUrl(rawUrl);
    if (!parsed) return std::string(rawUrl);
    if ((parsed->scheme == "http" || parsed->scheme == "https") && parsed->host == "0.0.0.0") {
        parsed->host = "localhost";
        return buildUrl(*parsed);
    }
    return std::string(rawUrl);
}

std::string Address::editable(std::string_view pageUrl) {
    auto parsed = parseUrl(pageUrl);
    if (!parsed) return std::string(pageUrl);
    const std::string full = buildUrl(*parsed);
    const size_t sep = full.find("://");
    if (sep == std::string_view::npos) return full;

    const std::string base = full.substr(sep + 3);
    std::string stripped = base;
    if (parsed->path == "/" && !parsed->query.has_value() && !parsed->fragment.has_value()) {
        if (!stripped.empty() && stripped.back() == '/') stripped.pop_back();
    }

    for (const std::string& candidate : {stripped, base}) {
        const auto roundTrip = url(candidate);
        if (roundTrip && (*roundTrip == full || *roundTrip + "/" == full)) {
            return candidate;
        }
    }
    return full;
}

std::string Address::withoutWWW(std::string_view address) {
    if (address.size() >= 4 && Fuzzy::toLowerAscii(address.substr(0, 4)) == "www.") {
        return std::string(address.substr(4));
    }
    return std::string(address);
}

std::string Address::pretty(std::string_view rawUrl) {
    auto parsed = parseUrl(rawUrl);
    if (!parsed || !parsed->hasAuthority || parsed->host.empty()) return std::string(rawUrl);
    std::string out = withoutWWW(parsed->host);
    if (!parsed->path.empty() && parsed->path != "/") out += parsed->path;
    return out;
}

std::string Address::hostWithoutWWW(std::string_view rawUrl) {
    auto parsed = parseUrl(rawUrl);
    if (!parsed || parsed->host.empty()) return {};
    return withoutWWW(parsed->host);
}

bool Address::looksLikeHost(std::string_view hostLower) noexcept {
    if (hostLower == "localhost") return true;
    std::array<uint8_t, 4> octets{};
    if (parseIpv4Octets(hostLower, octets)) return true;

    std::vector<std::string_view> labels;
    size_t pos = 0;
    while (pos <= hostLower.size()) {
        const size_t dot = hostLower.find('.', pos);
        const std::string_view label = (dot == std::string_view::npos) ? hostLower.substr(pos) : hostLower.substr(pos, dot - pos);
        if (label.empty() || label.front() == '-' || label.back() == '-') return false;
        for (char c : label) {
            if (!isAsciiAlnum(c) && c != '-') return false;
        }
        labels.push_back(label);
        if (dot == std::string_view::npos) break;
        pos = dot + 1;
    }
    if (labels.size() < 2) return false;
    const std::string_view tld = labels.back();
    if (tld.size() < 2) return false;
    for (char c : tld) {
        if (!isAsciiAlpha(c)) return false;
    }
    return true;
}

bool Address::isLocalHost(std::string_view hostLower) noexcept {
    if (hostLower == "localhost" || hostLower.ends_with(".localhost") || isLanName(hostLower)) return true;
    if (hostLower == "127.0.0.1" || hostLower == "0.0.0.0") return true;
    std::array<uint8_t, 4> octets{};
    if (parseIpv4Octets(hostLower, octets) && isPrivateIpv4(octets)) return true;
    return false;
}

std::string Address::registrableDomain(std::string_view hostLower) {
    std::string clean = Fuzzy::toLowerAscii(hostLower);
    while (!clean.empty() && clean.front() == '.') clean.erase(clean.begin());
    while (!clean.empty() && clean.back() == '.') clean.pop_back();
    if (clean.empty()) return {};
    std::array<uint8_t, 4> octets{};
    if (parseIpv4Octets(clean, octets) || clean == "localhost") return clean;

    const std::string_view cleanView = clean;
    std::vector<std::string_view> parts;
    size_t pos = 0;
    while (pos <= cleanView.size()) {
        const size_t dot = cleanView.find('.', pos);
        const std::string_view label =
            (dot == std::string_view::npos) ? cleanView.substr(pos) : cleanView.substr(pos, dot - pos);
        if (!label.empty()) parts.push_back(label);
        if (dot == std::string_view::npos) break;
        pos = dot + 1;
    }
    if (parts.size() <= 2) return clean;

    static constexpr std::array<std::string_view, 8> kSecondLevel{
        "co", "com", "org", "net", "edu", "gov", "ac", "ne",
    };
    // Common multi-label hosting suffixes (`github.io`, `gitlab.io`, `pages.dev`, `vercel.app`, `herokuapp.com`, `appspot.com`).
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 6> kMultiLabelPublicSuffixes{{
        {"github", "io"},
        {"gitlab", "io"},
        {"pages", "dev"},
        {"vercel", "app"},
        {"herokuapp", "com"},
        {"appspot", "com"},
    }};
    const std::string_view tld = parts.back();
    const std::string_view sld = parts[parts.size() - 2];
    bool takeThree = false;
    if (tld.size() == 2) {
        for (auto s : kSecondLevel) {
            if (sld == s) {
                takeThree = true;
                break;
            }
        }
    }
    if (!takeThree) {
        for (const auto& [psSld, psTld] : kMultiLabelPublicSuffixes) {
            if (sld == psSld && tld == psTld) {
                takeThree = true;
                break;
            }
        }
    }
    const size_t start = (takeThree && parts.size() >= 3) ? parts.size() - 3 : parts.size() - 2;
    std::string res(parts[start]);
    for (size_t i = start + 1; i < parts.size(); ++i) {
        res.push_back('.');
        res += parts[i];
    }
    return res;
}

bool Address::sameSite(std::string_view urlA, std::string_view urlB) {
    const auto a = parseUrl(urlA);
    const auto b = parseUrl(urlB);
    if (!a || !b || a->host.empty() || b->host.empty()) return false;
    return registrableDomain(a->host) == registrableDomain(b->host);
}

} // namespace search::core
