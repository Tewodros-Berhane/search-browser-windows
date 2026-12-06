#pragma once

#include "core/DesignTokens.hpp"
#include "core/Motion.hpp"
#include "engine/FaviconStore.hpp"
#include "engine/SleepScheduler.hpp"
#include "ui/PopoverSide.hpp"
#include "ui/TabChromeLayout.hpp"
#include "ui/TabGroupView.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search::ui {

/// Helper decoding JPEG `KeptPicture` bytes safely into an `ID2D1Bitmap` using WIC (`PBGRA`).
class KeptPictureBitmapCache {
public:
    ID2D1Bitmap* bitmapFor(ID2D1DeviceContext* ctx, const engine::KeptPicture* pic);
    void reset() noexcept;

private:
    ID2D1DeviceContext* cachedCtx_ = nullptr;
    const engine::KeptPicture* lastPic_ = nullptr;
    std::vector<uint8_t> lastBytes_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap_;
};

/// Borderless hover preview card for PinSquares (`PinPreview.swift` parity).
class PinPreviewOverlay {
public:
    static constexpr float cardWidthDip = 260.0f;
    static constexpr float previewAspect = 0.62f;
    static constexpr float cardRadiusDip = 10.0f;
    static constexpr float sideOffsetDip = 10.0f;
    static constexpr float screenMarginDip = 4.0f;
    static constexpr double firstDelaySec = 0.60;
    static constexpr double nextDelaySec = 0.08;
    static constexpr double leaveGraceSec = 0.12;
    static constexpr double fadeSec = 0.12;

    struct CardModel {
        uint64_t tabId = 0;
        std::string title;
        std::string url;
        bool isPrivate = false;
        bool asleep = false;
        std::shared_ptr<engine::KeptPicture> picture;
        std::optional<std::string> unreadGlance;
    };

    /// Exact refusal messages matching `PinPreview.refusal` / `PinPreviewTests.swift`.
    static std::optional<std::string> refusal(bool pinPreviewsPref,
                                              bool isPin,
                                              bool isActiveTab,
                                              bool editingPin,
                                              bool mouseButtonDown,
                                              bool windowFocused,
                                              bool hasSquareRect);

    /// Mail-host & bracket unread count extraction (`Glance.unread`, suppressed while `asleep`).
    static std::optional<std::string> glanceUnread(std::string_view title,
                                                   std::string_view url,
                                                   bool asleep);

    static ChromeBox computeCardRect(const ChromeBox& squareAnchorScreenDip,
                                     bool rightSideSidebar,
                                     bool hasPicture,
                                     const PopoverSide::Rect& workAreaDip) noexcept;

    void beginHover(const CardModel& model, const ChromeBox& anchorScreenDip, bool rightSideSidebar,
                    const PopoverSide::Rect& workAreaDip);
    void updatePicture(uint64_t tabId, std::shared_ptr<engine::KeptPicture> pic, const ChromeBox& anchorScreenDip,
                       bool rightSideSidebar, const PopoverSide::Rect& workAreaDip);
    void endHover() noexcept;
    void dismiss() noexcept;
    bool tick(double dtSeconds, const motion::MotionPolicy& policy) noexcept;

    bool isVisible() const noexcept { return visible_ && opacity_ > 0.0f; }
    bool isPending() const noexcept { return pendingDelaySec_ > 0.0; }
    uint64_t targetTabId() const noexcept { return model_.tabId; }
    float opacity() const noexcept { return static_cast<float>(opacity_); }
    const ChromeBox& cardRect() const noexcept { return cardRect_; }

    void render(ID2D1DeviceContext* ctx,
                IDWriteFactory* dwrite,
                bool isDark,
                const PopoverSide::Rect* clipBounds = nullptr);

private:
    CardModel model_{};
    ChromeBox cardRect_{};
    bool visible_ = false;
    bool fadingOut_ = false;
    double pendingDelaySec_ = 0.0;
    double graceRemainingSec_ = 0.0;
    double opacity_ = 0.0;
    KeptPictureBitmapCache picCache_;
};

/// Borderless collapsed PinFolder hover list (`FolderPeek.swift` parity).
class FolderPeekOverlay {
public:
    static constexpr float panelWidthDip = 240.0f;
    static constexpr float rowHeightDip = 26.0f;
    static constexpr size_t maxVisibleRows = 12;
    static constexpr float panelPaddingDip = 6.0f;
    static constexpr float panelRadiusDip = 10.0f;
    static constexpr double openDelaySec = 0.50;
    static constexpr double graceSec = 0.30;
    static constexpr double watchIntervalSec = 0.10;

    struct PeekRow {
        uint64_t tabId = 0;
        std::string label;
        std::string url;
        std::string monogram;
        bool asleep = false;
        bool isPrivate = false;
    };

    struct PanelModel {
        std::string folderId;
        std::string folderName;
        std::vector<PeekRow> rows;
    };

    static std::optional<std::string> refusal(bool folderPeekPref,
                                              bool isFoldedNonLiveFolder,
                                              bool editingFolder,
                                              size_t pageCount,
                                              bool columnAway,
                                              bool openingButtonDown,
                                              bool windowFocused);

    static ChromeBox computePanelRect(const ChromeBox& headingAnchorScreenDip,
                                      bool rightSideSidebar,
                                      size_t rowCount,
                                      const PopoverSide::Rect& workAreaDip) noexcept;

    void beginHover(PanelModel model, const ChromeBox& headingAnchorScreenDip, bool rightSideSidebar,
                    const PopoverSide::Rect& workAreaDip);
    void watchPointer(float xDip, float yDip, const ChromeBox& headingRectDip, bool leftButtonDown) noexcept;
    bool tick(double dtSeconds) noexcept;
    void dismiss() noexcept;

    bool isVisible() const noexcept { return visible_; }
    const std::string& folderId() const noexcept { return model_.folderId; }
    const ChromeBox& panelRect() const noexcept { return panelRect_; }
    float scrollY() const noexcept { return scrollY_; }

    bool onMouseMove(float xDip, float yDip) noexcept;
    std::optional<uint64_t> onLeftClick(float xDip, float yDip);
    bool onMouseWheel(float xDip, float yDip, int wheelDelta) noexcept;
    bool wantsHandCursor(float xDip, float yDip) const noexcept;

    void render(ID2D1DeviceContext* ctx,
                IDWriteFactory* dwrite,
                const engine::FaviconStore* favicons,
                bool isDark);

private:
    PanelModel model_{};
    ChromeBox panelRect_{};
    bool visible_ = false;
    double delayRemainingSec_ = 0.0;
    double graceRemainingSec_ = 0.0;
    bool pointerInside_ = false;
    int hoveredRowIndex_ = -1;
    float scrollY_ = 0.0f;
    ChromeBitmapCache iconCache_;
};

} // namespace search::ui
