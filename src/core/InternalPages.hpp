#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace search::core {

enum class InternalPageKind {
    Settings,
    History,
    Downloads,
    Bookmarks,
    Passwords,
    Archive,
    Import,
    ReleaseNotes,
};

/// `search://` internal page identifier (`InternalPages.swift` parity, zero AI pages).
struct InternalPage {
    static constexpr std::string_view scheme = "search";

    InternalPageKind kind = InternalPageKind::Settings;
    std::optional<std::string> detail;

    static std::optional<InternalPage> parse(std::string_view url);
    static bool isInternalUrl(std::string_view url);

    std::string_view kindSlug() const noexcept;
    std::string title() const;
    std::string url() const;

    bool operator==(const InternalPage&) const = default;
};

} // namespace search::core
