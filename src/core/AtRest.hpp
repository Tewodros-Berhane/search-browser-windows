#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace search::core {

/// RFC 3492 Punycode codec with explicit overflow and scalar safety guards (`AtRest.swift` parity).
class Punycode {
public:
    static constexpr uint32_t kBase = 36;
    static constexpr uint32_t kTMin = 1;
    static constexpr uint32_t kTMax = 26;
    static constexpr uint32_t kSkew = 38;
    static constexpr uint32_t kDamp = 700;
    static constexpr uint32_t kInitialBias = 72;
    static constexpr uint32_t kInitialN = 128;

    static std::optional<std::string> encode(std::u32string_view label);
    static std::optional<std::u32string> decode(std::string_view asciiLabel);
};

/// Host classification, Unicode NFKC + Punycode ASCII normalization, and confusable-safe IDN display (`AtRest.swift` parity).
class Hosts {
public:
    static bool isAddress(std::string_view hostLower) noexcept;
    static bool isLoopback(std::string_view hostLower) noexcept;
    static std::string ascii(std::string_view host);
    static bool safe(std::u32string_view unicodeLabel) noexcept;
    static std::string display(std::string_view asciiHost);
};

/// Injectable suffix boundary & eTLD+1 comparison (`Registrable.swift` parity).
/// Per Q1, when `isSuffix == nullptr`, conservatively returns normalized host cleanly without bundled PSL data.
class Registrable {
public:
    using SuffixPredicate = std::function<bool(std::string_view suffixLower)>;

    static std::string domain(std::string_view host, const SuffixPredicate& isSuffix = nullptr);
    static bool sameSite(std::string_view hostA,
                         std::string_view hostB,
                         const SuffixPredicate& isSuffix = nullptr);
};

enum class AtRestKind {
    Secure,
    NotSecure,
    File,
    Other,
};

/// Formatted address line (`AtRest.swift` parity).
struct AtRest {
    static constexpr size_t kCacheLimit = 256;

    AtRestKind kind = AtRestKind::Secure;
    std::string lead; // Dim subdomain + "." (never "www.")
    std::string name; // Registrable domain / IP / filename / label
    std::string tail; // Non-default ":port" or empty

    std::string text() const;
    bool warns() const noexcept;

    static std::optional<AtRest> make(std::string_view rawUrl,
                                      const Registrable::SuffixPredicate& isSuffix = nullptr);
    static std::optional<AtRest> of(std::string_view rawUrl,
                                    const Registrable::SuffixPredicate& isSuffix = nullptr);
    static std::optional<AtRest> said(std::string_view rawUrl,
                                      bool always,
                                      std::optional<std::string_view> extensionNewTabUrl = std::nullopt,
                                      const Registrable::SuffixPredicate& isSuffix = nullptr);
};

} // namespace search::core
