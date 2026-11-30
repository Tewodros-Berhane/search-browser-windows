#pragma once

#include "core/Bookmarks.hpp"
#include "core/HomeTheme.hpp"
#include "core/Preferences.hpp"
#include "engine/FaviconStore.hpp"
#include "ui/TextFieldKit.hpp"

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

struct HomeGridCellLayout {
    models::Bookmark bookmark;
    D2D1_RECT_F rect{};
};

struct HomeTileChipLayout {
    bool isAddButton = false;
    core::HomeTile tile;
    D2D1_RECT_F rect{};
    D2D1_RECT_F removeRect{}; // 15x15 circle top-trailing when hovered
};

struct HomeLayout {
    bool showsTiles = false;
    bool showsGrid = false;
    std::vector<HomeGridCellLayout> gridCells;
    std::vector<HomeTileChipLayout> tileChips;
};

struct HomeTileEditorState {
    bool open = false;
    std::optional<std::string> editingTileId; // nullopt = Add mode
    std::string name;
    std::string address;
    int activeField = 1; // 0 = Name, 1 = Address
    std::string error;
    D2D1_RECT_F cardRect{};
    D2D1_RECT_F nameRect{};
    D2D1_RECT_F addressRect{};
    D2D1_RECT_F removeBtnRect{};
    D2D1_RECT_F cancelBtnRect{};
    D2D1_RECT_F saveBtnRect{};
};

/// Home theme backdrop + `HomeGrid` (4x4 max 16) + interactive `HomeTiles` (`HomeTheme.swift`, `HomeGrid.swift`, `HomeTiles.swift`).
class HomeView {
public:
    static constexpr float gridMaxWidth = 560.0f;
    static constexpr float gridGap = 8.0f;
    static constexpr float gridCardHeight = 50.0f;
    static constexpr float gridCardRadius = 14.0f;

    static constexpr float tileGap = 6.0f;
    static constexpr float tileHeight = 28.0f;
    static constexpr float tileIconSize = 14.0f;
    static constexpr float tileMaxLabelWidth = 140.0f;
    static constexpr float tileRemoveSize = 15.0f;

    struct Callbacks {
        std::function<void(const std::string& url, bool background)> onOpenUrl;
        std::function<void()> onReturnFocusToOmnibox;
        std::function<void()> onInvalidate;
    };

    HomeView() = default;

    static HomeLayout computeLayout(const D2D1_RECT_F& stageDip,
                                    const core::Preferences& prefs,
                                    const core::Bookmarks& bookmarks,
                                    bool activeIsBlank,
                                    bool typedIsEmpty,
                                    bool isPrivate,
                                    IDWriteFactory* dwrite = nullptr);

    void renderBackdrop(ID2D1DeviceContext* ctx,
                        const D2D1_RECT_F& stageDip,
                        const core::Preferences& prefs,
                        bool isDark);

    void renderContent(ID2D1DeviceContext* ctx,
                       IDWriteFactory* dwrite,
                       const D2D1_RECT_F& stageDip,
                       const core::Preferences& prefs,
                       const core::Bookmarks& bookmarks,
                       const engine::FaviconStore* favicons,
                       bool activeIsBlank,
                       bool typedIsEmpty,
                       bool isPrivate,
                       bool isDark);

    bool onMouseMove(float xDip, float yDip, core::Bookmarks& bookmarks, const Callbacks& cb);
    bool onMouseDown(float xDip, float yDip, bool rightButton, bool doubleClick = false);
    bool onMouseUp(HWND hwnd,
                   float xDip,
                   float yDip,
                   bool ctrlHeld,
                   bool middleButton,
                   float dpiScale,
                   core::Bookmarks& bookmarks,
                   bool isPrivate,
                   const Callbacks& cb);
    bool handleRightClick(HWND hwnd,
                          float xDip,
                          float yDip,
                          float dpiScale,
                          core::Bookmarks& bookmarks,
                          bool isPrivate,
                          const Callbacks& cb);

    bool tick(double dtSeconds, bool reducedMotion) noexcept;
    bool needsTick() const noexcept;
    bool handleKeyDown(HWND hwnd,
                       UINT vk,
                       bool ctrlHeld,
                       bool shiftHeld,
                       bool altHeld,
                       core::Bookmarks& bookmarks,
                       bool isPrivate,
                       const Callbacks& cb);
    bool handleKeyDown(UINT vk,
                       bool ctrlHeld,
                       bool altHeld,
                       core::Bookmarks& bookmarks,
                       bool isPrivate,
                       const Callbacks& cb) {
        return handleKeyDown(nullptr, vk, ctrlHeld, false, altHeld, bookmarks, isPrivate, cb);
    }
    bool handleChar(wchar_t ch);
    bool wantsHandCursor(float xDip, float yDip) const noexcept;
    bool wantsIBeamCursor(float xDip, float yDip) const noexcept;

    bool focusFirstTile();
    void clearFocus() noexcept { focusedChipIndex_.reset(); }
    std::optional<int> focusedChipIndex() const noexcept { return focusedChipIndex_; }
    const HomeTileEditorState& editor() const noexcept { return editor_; }
    const HomeLayout& lastLayout() const noexcept { return lastLayout_; }

    /// Validates & saves/adds tile from inline editor; exposed cleanly for headless testing.
    bool submitEditor(core::Bookmarks& bookmarks);
    void openAddEditor();
    void openEditEditor(const core::HomeTile& tile);
    void closeEditor();

private:
    void computeEditorRects(const D2D1_RECT_F& stageDip);
    ID2D1Bitmap* loadCustomImageBitmap(ID2D1DeviceContext* ctx, const std::string& path);
    ID2D1Bitmap* faviconBitmap(ID2D1DeviceContext* ctx,
                               const engine::DecodedIcon& icon,
                               const std::string& key);

    HomeLayout lastLayout_;
    int hoveredChipIndex_ = -1;
    bool hoveredRemove_ = false;
    int hoveredEditorBtn_ = -1;
    std::optional<int> focusedChipIndex_;

    bool mouseDownOnTile_ = false;
    int pressedTileIndex_ = -1;
    float pressStartX_ = 0.0f;
    float pressStartY_ = 0.0f;
    bool dragging_ = false;
    std::string draggingTileId_;
    D2D1_RECT_F lastStageDip_{};

    InlineTextField& activeEditorField() noexcept { return editor_.activeField == 0 ? nameField_ : addressField_; }
    const InlineTextField& activeEditorField() const noexcept { return editor_.activeField == 0 ? nameField_ : addressField_; }
    void syncEditorStrings();

    HomeTileEditorState editor_;
    InlineTextField nameField_;
    InlineTextField addressField_;

    ID2D1DeviceContext* cachedCtx_ = nullptr;
    std::string cachedBgImagePath_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> cachedBgBitmap_;
    std::unordered_map<std::string, Microsoft::WRL::ComPtr<ID2D1Bitmap>> faviconCache_;
};

} // namespace search::ui
