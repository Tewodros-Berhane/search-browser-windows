#pragma once

#include "core/Bookmarks.hpp"
#include "core/Preferences.hpp"
#include "engine/FaviconStore.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace search::ui {

struct BarItemLayout {
    models::Bookmark node;
    D2D1_RECT_F rect{};
    bool bare = false;
    bool visible = true;
};

struct BookmarksBarLayout {
    std::vector<BarItemLayout> items;
    size_t shownCount = 0;
    bool hasMore = false;
    D2D1_RECT_F moreRect{};
};

/// Top bookmarks bar metrics, overflow calculation, Direct2D drawing, and Win32 cascading menus (`BookmarksBar.swift`).
class BookmarksBar {
public:
    static constexpr float height = 30.0f;
    static constexpr float gap = 2.0f;
    static constexpr float air = 10.0f;
    static constexpr float moreButtonSize = 22.0f;
    static constexpr float moreReserveWidth = 26.0f;
    static constexpr float itemHeight = 22.0f;
    static constexpr float itemRadius = 6.0f;
    static constexpr float iconSize = 13.0f;
    static constexpr float folderIconSize = 10.5f;
    static constexpr float maxLabelWidth = 150.0f;
    static constexpr float bareWidth = 22.0f;

    struct Callbacks {
        std::function<void(const std::string& url, bool background, bool foreground)> onOpenUrl;
        std::function<void(const std::vector<std::string>& urls, bool newWindow)> onOpenAll;
        std::function<void(const std::string& url, bool isPrivate, bool newWindow)> onOpenSpecial;
        std::function<void(const std::string& bookmarkId)> onRequestRename;
        std::function<void(const std::string& bookmarkId)> onRequestEditUrl;
        std::function<void(std::optional<std::string> parentFolderId)> onRequestNewFolder;
        std::function<void()> onShowBookmarksPage;
    };

    BookmarksBar() = default;

    /// Exact Mac visibility matrix (`App.swift:962-965`).
    static bool shouldShow(const core::Preferences& prefs,
                           const core::Bookmarks& bookmarks,
                           bool foldedSidebar,
                           bool activeTabIsBlank,
                           bool hasFullScreenTab) noexcept;

    /// Computes item rectangles + overflow cutoff index `shownCount`.
    static BookmarksBarLayout computeLayout(const D2D1_RECT_F& barRectDip,
                                            const std::vector<models::Bookmark>& roots,
                                            bool iconsOnly,
                                            IDWriteFactory* dwrite = nullptr);

    void render(ID2D1DeviceContext* ctx,
                IDWriteFactory* dwrite,
                const D2D1_RECT_F& barRectDip,
                const core::Bookmarks& bookmarks,
                const engine::FaviconStore* favicons,
                bool iconsOnly,
                bool isDark,
                bool highContrastText);

    bool onMouseMove(float xDip, float yDip, const BookmarksBarLayout& layout);
    void clearHover() noexcept;
    bool wantsHandCursor(float xDip, float yDip, const BookmarksBarLayout& layout) const noexcept;
    std::optional<std::string> tooltipAt(float xDip, float yDip, const BookmarksBarLayout& layout, bool iconsOnly) const;

    bool handleLeftClick(HWND hwnd,
                         float xDip,
                         float yDip,
                         bool ctrlHeld,
                         bool shiftHeld,
                         bool middleButton,
                         float dpiScale,
                         core::Bookmarks& bookmarks,
                         const BookmarksBarLayout& layout,
                         const Callbacks& callbacks);

    bool handleRightClick(HWND hwnd,
                          float xDip,
                          float yDip,
                          float dpiScale,
                          core::Preferences& prefs,
                          core::Bookmarks& bookmarks,
                          const BookmarksBarLayout& layout,
                          const Callbacks& callbacks);

    const BookmarksBarLayout& lastLayout() const noexcept { return lastLayout_; }

private:
    ID2D1Bitmap* bitmapForIcon(ID2D1DeviceContext* ctx,
                               const engine::DecodedIcon& icon,
                               const std::string& cacheKey);
    void showFolderMenu(HWND hwnd,
                        float screenDipX,
                        float screenDipY,
                        float dpiScale,
                        const std::vector<models::Bookmark>& children,
                        const std::string& menuTitle,
                        const Callbacks& callbacks);

    BookmarksBarLayout lastLayout_;
    int hoveredIndex_ = -1; // -2 for More button
    bool hoveredMore_ = false;
    ID2D1DeviceContext* cachedCtx_ = nullptr;
    std::unordered_map<std::string, Microsoft::WRL::ComPtr<ID2D1Bitmap>> iconBitmapCache_;
};

} // namespace search::ui
