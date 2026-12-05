#pragma once

#include "core/DesignTokens.hpp"
#include "core/Models.hpp"
#include "core/TabChromeState.hpp"
#include "engine/FaviconStore.hpp"
#include "ui/TabChromeLayout.hpp"
#include "ui/TextFieldKit.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace search::ui {

/// Shared non-owning favicon ID2D1Bitmap LRU cache invalidated automatically when DeviceContext changes.
class ChromeBitmapCache {
public:
    static constexpr size_t maxEntries = 256;

    ID2D1Bitmap* faviconBitmap(ID2D1DeviceContext* ctx,
                               const engine::FaviconStore* favicons,
                               std::string_view url,
                               bool isDark,
                               bool isPrivate);
    void reset() noexcept;

private:
    ID2D1DeviceContext* cachedCtx_ = nullptr;
    std::unordered_map<std::string, Microsoft::WRL::ComPtr<ID2D1Bitmap>> bitmaps_;
    std::vector<std::string> order_;
};

/// Shared pure-D2D/DWrite chrome primitives reused by TabGroupView, SidebarView, and TabStripView.
namespace TabChromeDraw {

inline D2D1_RECT_F toD2D(const ChromeBox& b) noexcept {
    return D2D1::RectF(b.left, b.top, b.right, b.bottom);
}

inline constexpr ChromeBox fromD2D(const D2D1_RECT_F& r) noexcept {
    return ChromeBox{r.left, r.top, r.right, r.bottom};
}

ChromeBox snapBox(const ChromeBox& b, float dpiScale) noexcept;

inline D2D1_COLOR_F toColor(const design::RGBA& c, float opacityMul = 1.0f) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a * opacityMul);
}

std::string formatAtRestText(std::string_view url);

/// 8-colour swatch palette matching Spaces/TabGroups accent colours.
design::RGBA spaceAccentColor(int colourIndex, bool isDark) noexcept;

float measureTextWidth(IDWriteFactory* dwrite,
                       std::wstring_view text,
                       float fontSize,
                       bool mediumWeight = false,
                       float maxCap = 2000.0f);

void drawSingleLineText(ID2D1DeviceContext* ctx,
                        IDWriteFactory* dwrite,
                        ID2D1SolidColorBrush* brush,
                        std::wstring_view text,
                        const ChromeBox& rect,
                        float fontSize,
                        bool mediumWeight,
                        DWRITE_TEXT_ALIGNMENT align,
                        const D2D1_COLOR_F& color,
                        bool ellipsis = true);

void drawFaviconOrMonogram(ID2D1DeviceContext* ctx,
                           IDWriteFactory* dwrite,
                           ID2D1SolidColorBrush* brush,
                           ChromeBitmapCache& cache,
                           const engine::FaviconStore* favicons,
                           const ChromeBox& box,
                           std::string_view url,
                           std::string_view monogram,
                           float alpha,
                           bool isDark,
                           bool isPrivate,
                           bool asleep);

void drawUnreadBadge(ID2D1DeviceContext* ctx,
                     IDWriteFactory* dwrite,
                     ID2D1SolidColorBrush* brush,
                     const ChromeBox& anchorIconBox,
                     std::string_view countText,
                     const design::RGBA& groundRingColor);

void drawPeekBadge(ID2D1DeviceContext* ctx,
                   ID2D1SolidColorBrush* brush,
                   const ChromeBox& anchorBox,
                   float badgeSize,
                   bool isDark);

void drawCornerSpeaker(ID2D1DeviceContext* ctx,
                       ID2D1SolidColorBrush* brush,
                       const ChromeBox& rect,
                       bool muted,
                       bool isDark,
                       bool hovered);

void drawLoadingRing(ID2D1DeviceContext* ctx,
                     ID2D1SolidColorBrush* brush,
                     const ChromeBox& box,
                     double spinPhaseRadians,
                     const design::RGBA& color,
                     float strokeDip = 1.4f);

void drawChevron(ID2D1DeviceContext* ctx,
                 ID2D1SolidColorBrush* brush,
                 const ChromeBox& box,
                 bool down,
                 float strokeDip,
                 const design::RGBA& color);

void drawCloseOrPutAwayButton(ID2D1DeviceContext* ctx,
                              ID2D1SolidColorBrush* brush,
                              const ChromeBox& iconBox,
                              bool putAwayMinus,
                              bool hovered,
                              bool fillCircle,
                              bool isDark,
                              float strokeScale = 1.0f);

void drawSymbolDoor(ID2D1DeviceContext* ctx,
                    IDWriteFactory* dwrite,
                    ID2D1SolidColorBrush* brush,
                    const ChromeBox& box,
                    std::wstring_view glyphText,
                    bool active,
                    bool hovered,
                    bool dimmed,
                    const std::optional<design::RGBA>& tint,
                    bool isDark,
                    bool isFrameSurface,
                    float radius = 8.0f);

void drawLogomark(ID2D1DeviceContext* ctx,
                  ID2D1SolidColorBrush* brush,
                  const ChromeBox& box,
                  bool hovered,
                  bool isDark);

std::string firstUpperLetter(std::string_view name);

/// SideBookmarks suppresses its bottom divider when KeepLine immediately follows it (`SideDividerTests` parity).
constexpr bool suppressesBookmarksBottomRule(bool showsKeepLine) noexcept {
    return showsKeepLine;
}

} // namespace TabChromeDraw

/// D2D1/DWrite group heading, seamless horizontal band, KeepLine divider, and drag-target resolver (`TabGroups.swift`).
class TabGroupView {
public:
    static constexpr float verticalHeight = design::Metrics::groupHeadingHeight; // 24
    static constexpr float horizontalHeight = 28.0f;
    static constexpr float compactHeight = 18.0f;
    static constexpr float groupBandAirExtra = design::Metrics::groupBandAirSpace - design::Metrics::tabGap; // 6
    static constexpr float verticalCorner = design::HighlightTokens::tabCornerRadius;                       // 9
    static constexpr float compactCorner = 6.0f;
    static constexpr float iconBracketWidth = 2.0f;
    static constexpr float iconBracketOffset = 6.0f;

    struct GroupVisualItem {
        models::TabGroup group;
        ChromeBox headingRect;
        ChromeBox bandRect;
        ChromeBox bracketRect;
        std::optional<int> shortcutNumber;
        bool isHovered = false;
        bool isDropTarget = false;
        bool editingName = false;
    };

    struct KeepLineLayout {
        bool visible = false;
        ChromeBox totalRect;
        ChromeBox lineRect;
        ChromeBox clearButtonRect;
        bool clearHovered = false;
    };

    static ChromeBox computeVerticalHeading(float colLeft, float colRight, float topY, bool compact) noexcept;

    static float measureHorizontalHeadingWidth(IDWriteFactory* dwrite,
                                               const models::TabGroup& group,
                                               bool numbered);

    static KeepLineLayout computeKeepLine(float left,
                                          float right,
                                          float topY,
                                          bool rowHovered,
                                          bool clearEnabled) noexcept;

    static void renderVerticalGroupBackdrop(ID2D1DeviceContext* ctx,
                                            ID2D1SolidColorBrush* brush,
                                            const ChromeBox& bandRect,
                                            std::optional<int> colourIndex,
                                            bool isDark,
                                            bool compact,
                                            bool empty);

    static void renderVerticalHeading(ID2D1DeviceContext* ctx,
                                      IDWriteFactory* dwrite,
                                      ID2D1SolidColorBrush* brush,
                                      const GroupVisualItem& item,
                                      bool compact,
                                      bool highContrastText,
                                      bool isDark,
                                      bool isFrameSurface,
                                      InlineTextField* inlineEditor = nullptr);

    static void renderIconGroupBracket(ID2D1DeviceContext* ctx,
                                       ID2D1SolidColorBrush* brush,
                                       const ChromeBox& bracketRect,
                                       bool collapsed,
                                       bool isDark);

    static void renderHorizontalBand(ID2D1DeviceContext* ctx,
                                     ID2D1SolidColorBrush* brush,
                                     const ChromeBox& pieceRect,
                                     std::optional<int> colourIndex,
                                     bool firstPiece,
                                     bool lastPiece,
                                     bool isDark,
                                     bool isFrameSurface);

    static void renderHorizontalHeading(ID2D1DeviceContext* ctx,
                                        IDWriteFactory* dwrite,
                                        ID2D1SolidColorBrush* brush,
                                        const GroupVisualItem& item,
                                        bool highContrastText,
                                        bool isDark,
                                        bool isFrameSurface,
                                        InlineTextField* inlineEditor = nullptr);

    static void renderKeepLine(ID2D1DeviceContext* ctx,
                               IDWriteFactory* dwrite,
                               ID2D1SolidColorBrush* brush,
                               const KeepLineLayout& keep,
                               bool clearEnabled,
                               bool isDark);

    static std::optional<core::GroupDropTarget> resolveGroupDrop(float xDip,
                                                                 float yDip,
                                                                 const std::vector<core::GroupFrame>& frames,
                                                                 const std::vector<models::TabGroup>& groups,
                                                                 std::string_view excludingTabId,
                                                                 bool vertical);

    static std::optional<core::LooseDropTarget> resolveGroupLeavingDrop(
        float xDip,
        float yDip,
        const std::vector<core::GroupMemberFrame>& looseFrames,
        const std::vector<core::GroupFrame>& groupFrames,
        const std::vector<models::TabGroup>& groups,
        std::string_view excludingTabId,
        bool vertical);
};

} // namespace search::ui
