#pragma once

#include "core/Models.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace search::core {

/// Pure hierarchy normalization, traversal, drop targeting, folder-peek ordering,
/// and import-tree transformations (`PinFolders.swift` `PinTree` parity).
class PinTree {
public:
    static constexpr int maxDepth = models::PinFolder::maxDepth; // 3

    struct PinRef {
        std::string id;
        std::optional<std::string> folder;
        std::optional<double> lookedUnix;
    };

    struct Line {
        enum class Kind { Folder, Pin, FeedItem };

        Kind kind = Kind::Pin;
        int depth = 0; // 0-based indentation depth
        models::PinFolder folder;
        std::string pinId;
        models::FeedItem item;
        std::string liveFolderId;

        double minY = 0.0;
        double maxY = 0.0;
        double midY() const noexcept { return (minY + maxY) * 0.5; }
        double height() const noexcept { return maxY - minY; }
    };

    struct Place {
        std::optional<std::string> folder;
        std::optional<std::string> anchor;
        bool after = false;
    };

    struct FolderPlace {
        std::optional<std::string> parent;
        std::optional<std::string> before;
    };

    struct RemoveResult {
        std::vector<models::PinFolder> folders;
        std::vector<models::PinDef> pins;
    };

    struct MenuEntry {
        std::string id;
        std::string indentedTitle;
        int depth = 0;
    };

    struct ImportNode {
        bool isFolder = false;
        std::string title;
        std::string itemId;
        std::vector<ImportNode> children;
    };

    struct ImportResult {
        std::vector<models::PinFolder> folders;
        std::vector<std::pair<std::string, std::optional<std::string>>> placed; // (itemId, folderId)
    };

    static std::vector<models::PinFolder> sanitized(const std::vector<models::PinFolder>& folders);
    static std::vector<std::string> ancestors(std::string_view folderId,
                                              const std::vector<models::PinFolder>& folders);
    static int depth(std::string_view folderId, const std::vector<models::PinFolder>& folders);
    static int height(std::string_view folderId, const std::vector<models::PinFolder>& folders);

    static bool canMove(std::string_view folderId,
                        std::optional<std::string_view> targetParent,
                        const std::vector<models::PinFolder>& folders);
    static bool canMake(std::optional<std::string_view> targetParent,
                        const std::vector<models::PinFolder>& folders);

    static RemoveResult removing(std::string_view folderId,
                                 const std::vector<models::PinFolder>& folders,
                                 const std::vector<models::PinDef>& pins);

    static std::vector<Line> lines(const std::vector<PinRef>& pins,
                                   const std::vector<models::PinFolder>& folders,
                                   std::optional<std::string_view> showingPinId = std::nullopt);
    static std::vector<std::string> orderedPinIds(const std::vector<PinRef>& pins,
                                                  const std::vector<models::PinFolder>& folders);
    static std::vector<models::PinDef> ordered(const std::vector<models::PinDef>& pins,
                                               const std::vector<models::PinFolder>& folders);

    /// Collapsed non-live folder direct pin children: recent `lookedUnix` descending, ties keep input order.
    static std::vector<std::string> peek(std::string_view folderId,
                                         const std::vector<PinRef>& pins,
                                         const std::vector<models::PinFolder>& folders);

    static std::optional<Place> place(double y,
                                      const std::vector<Line>& framedLines,
                                      const std::unordered_map<std::string, std::optional<std::string>>& pinFolderById,
                                      std::optional<std::string_view> carryingPinId = std::nullopt);

    static std::optional<FolderPlace> folderPlace(
        double y,
        const std::vector<Line>& framedLines,
        const std::vector<models::PinFolder>& folders,
        const std::unordered_map<std::string, std::optional<std::string>>& pinFolderById,
        std::string_view carryingFolderId);

    static std::vector<models::PinFolder> moving(std::string_view folderId,
                                                 const FolderPlace& target,
                                                 const std::vector<models::PinFolder>& folders);

    static std::vector<models::PinFolder> withoutEmpty(const std::vector<models::PinFolder>& folders,
                                                       const std::unordered_set<std::string>& keeping,
                                                       const std::vector<PinRef>& pins);

    static ImportResult fromArc(const std::vector<ImportNode>& nodes,
                                std::vector<models::PinFolder> folders,
                                std::optional<std::string_view> parent = std::nullopt);

    static std::vector<MenuEntry> folderMenuEntries(const std::vector<models::PinFolder>& folders);
};

} // namespace search::core
