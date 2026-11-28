#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace search::core {

struct UrlParts {
    std::string scheme;    // lowercase when parsed
    std::string userinfo;
    std::string host;      // lowercase when parsed (keeps brackets for IPv6)
    std::string port;
    std::string path;
    std::optional<std::string> query;
    std::optional<std::string> fragment;
    bool hasAuthority = false;
};

/// Address classification, normalization, and host heuristics (`Address.swift` parity).
class Address {
public:
    static bool isOurScheme(std::string_view schemeLower) noexcept;

    /// Parses URI components without mangling percent-encodings. Returns nullopt on malformed input.
    static std::optional<UrlParts> parseUrl(std::string_view raw);
    static std::string buildUrl(const UrlParts& p);

    /// Returns typed input if it is an external app URI (e.g. vnc://, ssh://, slack://) with an OS handler.
    static std::optional<std::string> otherApp(
        std::string_view typed,
        const std::function<bool(std::string_view url, std::string_view scheme)>& opener = nullptr);

    /// Returns a `file://` URL when typed is an existing regular local file path (`/`, `~/`, `C:\`, `\\server\share`).
    static std::optional<std::string> fileUrl(std::string_view typed);

    /// Classifies typed text into an HTTP/HTTPS/Search/File/About/Data URL or nullopt if it is a search query.
    static std::optional<std::string> url(std::string_view typed);

    /// Rewrites `0.0.0.0` HTTP(S) hosts to `localhost` so Chromium navigates cleanly.
    static std::string reachable(std::string_view rawUrl);

    /// Strips scheme (and bare trailing `/`) only when round-tripping through `url()` recovers the exact URL.
    static std::string editable(std::string_view pageUrl);

    /// Removes a leading case-insensitive `www.` prefix.
    static std::string withoutWWW(std::string_view address);

    /// Host without `www.` plus non-root path, or full URL for non-authority schemes.
    static std::string pretty(std::string_view rawUrl);

    /// Lowercased host without `www.` and optional `:nonDefaultPort`.
    static std::string hostWithoutWWW(std::string_view rawUrl);

    /// True if `hostLower` looks like localhost, valid IPv4, or valid domain with >=2-letter TLD.
    static bool looksLikeHost(std::string_view hostLower) noexcept;

    /// True if `hostLower` resolves locally (localhost, *.localhost, LAN suffixes, 127.0.0.1, 0.0.0.0, RFC1918).
    static bool isLocalHost(std::string_view hostLower) noexcept;

    /// Approximates eTLD+1 registrable domain (handles common two-part ccTLDs like `.co.uk`, `.com.au`, etc.).
    static std::string registrableDomain(std::string_view hostLower);
    static bool sameSite(std::string_view urlA, std::string_view urlB);
};

} // namespace search::core
