#pragma once

#include "core/Archive.hpp"
#include "core/Bookmarks.hpp"
#include "core/History.hpp"
#include "core/InternalPages.hpp"
#include "core/Preferences.hpp"
#include "core/SettingsIndex.hpp"
#include "engine/FaviconStore.hpp"
#include "ui/ArchiveView.hpp"
#include "ui/TextFieldKit.hpp"
#include "engine/TabManager.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace search::ui {

/// Native Direct2D `Plate` views for `search://history`, `search://bookmarks`, and non-AI `search://` pages (`Recall.swift`, `Bookmarks.swift`, `Plate.swift`).
class InternalPageView {
public:
    static constexpr float plateMaxWidth = 600.0f;
    static constexpr float topPad = 44.0f;
    static constexpr float rowHeight = 38.0f;
    static constexpr float cardRadius = 11.0f;

    struct Callbacks {
        std::function<void(const std::string& url, bool background)> onOpenUrl;
        std::function<void()> onHistoryCleared;
        std::function<void()> onClearCookies;
        std::function<void()> onClearCache;
        std::function<void()> onRequestImportBookmarks;
        std::function<void()> onInvalidate;
    };

    InternalPageView() = default;

    void onPageActivated(const core::InternalPage& page);

    void render(ID2D1DeviceContext* ctx,
                IDWriteFactory* dwrite,
                const D2D1_RECT_F& stageDip,
                const core::InternalPage& page,
                const core::History& history,
                const core::Bookmarks& bookmarks,
                const core::Preferences& prefs,
                const engine::FaviconStore* favicons,
                bool isDark,
                const core::Archive* archive = nullptr);

    bool onMouseMove(float xDip, float yDip);
    void clearHover() noexcept {
        hoveredHitIndex_ = -1;
        huntField_.clearDrag();
        archiveView_.clearHover();
    }
    bool tick(double dtSeconds, bool reducedMotion);
    bool needsTick() const noexcept { return huntField_.needsTick(); }
    void unfocusHunt() noexcept { huntField_.setFocused(false); }
    bool onLeftClick(float xDip,
                     float yDip,
                     bool ctrlHeld,
                     const core::InternalPage& page,
                     core::History& history,
                     core::Bookmarks& bookmarks,
                     const Callbacks& cb,
                     bool doubleClick = false,
                     core::Archive* archive = nullptr);

    ArchiveView& archiveView() noexcept { return archiveView_; }
    const ArchiveView& archiveView() const noexcept { return archiveView_; }
    bool onLeftUp() noexcept { return huntField_.onLeftUp(); }
    bool onRightClick(HWND hwnd, float xDip, float yDip, float dpiScale, const Callbacks& cb);
    bool onMouseWheel(int wheelDelta, const D2D1_RECT_F& stageDip);
    bool handleKeyDown(HWND hwnd, UINT vk, bool ctrlHeld, bool shiftHeld, const Callbacks& cb);
    bool handleKeyDown(UINT vk, const Callbacks& cb) { return handleKeyDown(nullptr, vk, false, false, cb); }
    bool handleChar(wchar_t ch, const Callbacks& cb);

    const std::string& searchQuery() const noexcept { return queryCache_; }
    bool isHuntFocused() const noexcept { return huntField_.isFocused(); }
    bool wantsIBeamCursor(float xDip, float yDip) const noexcept;
    bool wantsHandCursor(float xDip, float yDip) const noexcept;
    bool isClearingModalOpen() const noexcept { return clearSheetOpen_; }
    void setClearingModalOpen(bool open) noexcept { clearSheetOpen_ = open; }

private:
    struct HitItem {
        enum class Kind {
            HuntBox,
            HistoryRow,
            HistoryRemove,
            ToggleClearSheet,
            ClearHistory,
            ClearCookies,
            ClearCache,
            BookmarkRow,
            BookmarkRemove,
            BookmarkFolderToggle,
            ImportBookmarks,
        };
        Kind kind = Kind::HistoryRow;
        std::string payload; // URL, visit key, or bookmark ID
        D2D1_RECT_F rect{};
    };

    ID2D1Bitmap* bitmapForIcon(ID2D1DeviceContext* ctx,
                               const engine::DecodedIcon& icon,
                               const std::string& key);

    core::InternalPageKind currentKind_ = core::InternalPageKind::History;
    InlineTextField huntField_;
    std::string queryCache_;
    D2D1_RECT_F lastHuntRect_{};
    float scrollY_ = 0.0f;
    float contentHeight_ = 0.0f;
    bool clearSheetOpen_ = false;
    int hoveredHitIndex_ = -1;
    std::unordered_set<std::string> expandedFolderIds_;
    std::vector<HitItem> hits_;
    ArchiveView archiveView_;

    ID2D1DeviceContext* cachedCtx_ = nullptr;
    std::unordered_map<std::string, Microsoft::WRL::ComPtr<ID2D1Bitmap>> faviconCache_;
};

} // namespace search::ui
