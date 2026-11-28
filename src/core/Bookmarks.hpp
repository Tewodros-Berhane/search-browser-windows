#pragma once

#include "core/Models.hpp"

#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace search::core {

class PrefsStore;

struct BookmarkPlace {
    models::Bookmark bookmark;
    int score = 0; // 3 = bare prefix, 2 = title/word prefix, 1 = exact words, 0 = fuzzy typo
};

struct BookmarkPlacesResult {
    std::vector<BookmarkPlace> found; // score >= 1
    std::vector<BookmarkPlace> slips; // score == 0
};

struct BookmarkMatch {
    models::Bookmark bookmark;
    std::vector<std::string> path;
};

struct HomeTile {
    std::string id;
    std::string title;
    std::string url;

    bool operator==(const HomeTile&) const = default;
};

struct BookmarkImportReport {
    int importedCount = 0;
    bool placedAtRoot = false;
    std::vector<std::string> addedIds;
};

/// Netscape HTML bookmark parser (`BookmarksFile.swift` parity).
class BookmarksFile {
public:
    static constexpr int maxDepth = 64;
    static std::vector<models::Bookmark> parseNetscapeHtml(std::string_view htmlUtf8);
};

/// Persistent Bookmark tree, Home Grid/Tiles projection, Netscape HTML merge & fuzzy search (`Bookmarks.swift` parity).
class Bookmarks {
public:
    static constexpr size_t maxHomeSites = 16;
    static constexpr size_t maxHomeTiles = 12;
    static constexpr size_t maxTileNameLength = 60;
    static constexpr size_t maxTileUrlBytes = 2048;

    explicit Bookmarks(std::filesystem::path storageFile = {}, PrefsStore* prefsStore = nullptr);

    static std::wstring storageFileName(std::string_view profileId);
    static bool isHomeFolderTitle(std::string_view title);
    static std::string cleanTileName(std::string_view raw);
    static bool isValidTileAddress(std::string_view url);
    static std::string label(const models::Bookmark& node);
    static bool isUnnamed(const models::Bookmark& node);

    std::vector<models::Bookmark> roots() const;
    bool isEmpty() const;
    bool containsUrl(std::string_view url) const;
    std::optional<models::Bookmark> find(std::string_view id) const;

    /// Top-level folder named "Home" (case-insensitive trimmed).
    std::vector<models::Bookmark> homeSites() const;
    std::vector<HomeTile> tiles() const;
    bool hasHomeFolder() const;

    std::string add(std::string_view title,
                    std::optional<std::string_view> url,
                    std::optional<std::string_view> parentFolderId = std::nullopt);
    bool addCurrent(std::string_view title, std::string_view url);
    bool addTile(std::string_view name, std::string_view url);
    std::string addFolder(std::string_view title, std::optional<std::string_view> parentFolderId = std::nullopt);

    bool rename(std::string_view id, std::string_view newTitle);
    bool editUrl(std::string_view id, std::string_view newUrl);
    bool move(std::string_view id, std::optional<std::string_view> intoFolderId, size_t atIndex);
    bool moveTile(std::string_view tileId, size_t toIndex);
    bool remove(std::string_view id);
    bool hasChildren(std::string_view id) const;
    void clearAll();

    std::vector<BookmarkMatch> matches(std::string_view query) const;
    BookmarkPlacesResult places(std::string_view typed, size_t limit = 3) const;

    std::vector<std::pair<std::string, int>> allFoldersIndented() const;

    /// Imports Netscape HTML bookmarks with deduplication & `import.records` / `bookmarks.top` tracking.
    BookmarkImportReport importNetscapeHtml(std::string_view htmlUtf8, std::string_view sourceName);
    int withdrawImport(std::string_view sourceName);

    void setChangedCallback(std::function<void()> cb);
    void flush();

private:
    static std::string newUuid();
    void load();
    void save(bool now = false);
    void notifyChanged();

    std::filesystem::path storageFile_;
    PrefsStore* prefsStore_ = nullptr;
    mutable std::mutex mutex_;
    std::vector<models::Bookmark> roots_;
    std::function<void()> onChanged_;
};

} // namespace search::core
