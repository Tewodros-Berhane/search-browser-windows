#include "core/InternalPages.hpp"
#include "core/Address.hpp"
#include "core/Fuzzy.hpp"

namespace search::core {

namespace {

std::optional<std::string> normalizeSettingsSection(std::string_view raw) {
    const std::string lower = Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(raw));
    if (lower.empty() || lower == "ai") return std::nullopt;
    if (lower == "whatsnew" || lower == "new") return std::string("whatsNew");
    if (lower == "downloads") return std::string("general");
    if (lower == "shortcuts" || lower == "mouse") return std::string("keyboard");
    if (lower == "general" || lower == "appearance" || lower == "themes" ||
        lower == "tabs" || lower == "browsing" || lower == "spaces" ||
        lower == "passwords" || lower == "privacy" || lower == "extensions" ||
        lower == "keyboard" || lower == "about") {
        return lower;
    }
    return std::nullopt;
}

} // namespace

std::optional<InternalPage> InternalPage::parse(std::string_view url) {
    const auto parsed = Address::parseUrl(Fuzzy::trimWhitespace(url));
    if (!parsed || parsed->scheme != scheme || !parsed->hasAuthority) return std::nullopt;

    const std::string host = Fuzzy::toLowerAscii(parsed->host);
    std::string path = parsed->path;
    while (!path.empty() && path.front() == '/') path.erase(path.begin());
    while (!path.empty() && path.back() == '/') path.pop_back();
    std::optional<std::string> detail = path.empty() ? std::nullopt : std::optional<std::string>(path);

    if (host == "settings") {
        if (detail) {
            const auto norm = normalizeSettingsSection(*detail);
            if (!norm) {
                // Reject removed search://settings/ai explicitly; allow unknown fallback only to default settings.
                if (Fuzzy::toLowerAscii(*detail) == "ai") return std::nullopt;
                return InternalPage{InternalPageKind::Settings, std::nullopt};
            }
            return InternalPage{InternalPageKind::Settings, norm};
        }
        return InternalPage{InternalPageKind::Settings, std::nullopt};
    }
    if (host == "history") return InternalPage{InternalPageKind::History, std::nullopt};
    if (host == "downloads") return InternalPage{InternalPageKind::Downloads, std::nullopt};
    if (host == "bookmarks") return InternalPage{InternalPageKind::Bookmarks, std::nullopt};
    if (host == "passwords") return InternalPage{InternalPageKind::Passwords, std::nullopt};
    if (host == "archive") return InternalPage{InternalPageKind::Archive, std::nullopt};
    if (host == "import") return InternalPage{InternalPageKind::Import, detail};
    if (host == "release-notes") return InternalPage{InternalPageKind::ReleaseNotes, std::nullopt};
    return std::nullopt;
}

bool InternalPage::isInternalUrl(std::string_view url) {
    return parse(url).has_value();
}

std::string_view InternalPage::kindSlug() const noexcept {
    switch (kind) {
    case InternalPageKind::Settings: return "settings";
    case InternalPageKind::History: return "history";
    case InternalPageKind::Downloads: return "downloads";
    case InternalPageKind::Bookmarks: return "bookmarks";
    case InternalPageKind::Passwords: return "passwords";
    case InternalPageKind::Archive: return "archive";
    case InternalPageKind::Import: return "import";
    case InternalPageKind::ReleaseNotes: return "release-notes";
    }
    return "settings";
}

std::string InternalPage::title() const {
    switch (kind) {
    case InternalPageKind::Settings: return "Settings";
    case InternalPageKind::History: return "History";
    case InternalPageKind::Downloads: return "Downloads";
    case InternalPageKind::Bookmarks: return "Bookmarks";
    case InternalPageKind::Passwords: return "Passwords";
    case InternalPageKind::Archive: return "Archived Tabs";
    case InternalPageKind::Import: return "Import";
    case InternalPageKind::ReleaseNotes: return "What's New";
    }
    return "Settings";
}

std::string InternalPage::url() const {
    std::string out = "search://";
    out += kindSlug();
    if (detail && !detail->empty()) {
        out.push_back('/');
        out += *detail;
    }
    return out;
}

} // namespace search::core
