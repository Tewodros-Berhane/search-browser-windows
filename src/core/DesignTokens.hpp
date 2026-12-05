#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace search::design {

struct RGBA {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    constexpr RGBA withAlpha(float alpha) const noexcept { return {r, g, b, alpha}; }
};

struct ThemePair {
    RGBA light;
    RGBA dark;

    constexpr RGBA resolve(bool isDark) const noexcept { return isDark ? dark : light; }
};

inline constexpr RGBA gray(float v, float a = 1.0f) noexcept { return {v, v, v, a}; }

/// Exact light/dark palette tokens lifted from Sources/Search/Design.swift.
namespace Palette {
inline constexpr ThemePair ground{gray(1.0f), gray(0.11f)};
inline constexpr ThemePair ink{gray(0.09f), gray(0.93f)};
inline constexpr ThemePair muted{gray(0.55f), gray(0.58f)};
inline constexpr ThemePair faint{gray(0.83f), gray(0.32f)};
inline constexpr ThemePair hairline{gray(0.91f), gray(0.20f)};
inline constexpr ThemePair wash{gray(0.937f), gray(0.175f)};
inline constexpr ThemePair hover{gray(0.965f), gray(0.15f)};
inline constexpr ThemePair frame{gray(0.955f), gray(0.075f)};
inline constexpr ThemePair resting{gray(0.80f), gray(0.30f)};
inline constexpr ThemePair safe{{0.08f, 0.50f, 0.24f, 1.0f}, {0.29f, 0.87f, 0.50f, 1.0f}};
inline constexpr ThemePair unsafe{{0.71f, 0.33f, 0.04f, 1.0f}, {0.98f, 0.75f, 0.14f, 1.0f}};
} // namespace Palette

/// Translucent greys over either white ground or tinted frame (Design.swift: Greys).
struct Greys {
    ThemePair wash;
    ThemePair hover;
    ThemePair tile;
    ThemePair pinLive;
    ThemePair washOnTile;
    ThemePair hoverOnTile;
    ThemePair muted;
    ThemePair faint;

    constexpr ThemePair tileHover() const noexcept { return wash; }

    static constexpr ThemePair shade(float lightAlpha, float darkAlpha) noexcept {
        return {gray(0.0f, lightAlpha), gray(1.0f, darkAlpha)};
    }

    static constexpr Greys whiteGround() noexcept {
        return {
            shade(0.063f, 0.073f),
            shade(0.035f, 0.045f),
            shade(0.063f * 0.55f, 0.073f * 0.55f),
            shade(0.10f, 0.112f),
            shade(0.0294f, 0.0342f),
            shade(0.004f, 0.005f),
            shade(0.45f, 0.5281f),
            shade(0.17f, 0.236f),
        };
    }

    static constexpr Greys frameGround() noexcept {
        return {
            shade(0.0628f, 0.0865f),
            shade(0.0419f, 0.0595f),
            shade(0.0314f, 0.0432f),
            shade(0.0995f, 0.1243f),
            shade(0.0324f, 0.0452f),
            shade(0.0108f, 0.0169f),
            shade(0.4241f, 0.5459f),
            shade(0.1309f, 0.2649f),
        };
    }
};

/// Exact layout metrics in DIPs (Design.swift, SideIcons.swift, SidePanel.swift).
namespace Metrics {
inline constexpr float stripNormal = 52.0f;
inline constexpr float stripCompact = 36.0f;
inline constexpr float tabRowHeight = 36.0f;
inline constexpr float navToolbarHeight = 38.0f;
inline constexpr float stripTwoRow = tabRowHeight + navToolbarHeight; // 74.0f
inline constexpr float stripFor(bool compactStrip, bool sidebar) noexcept {
    return (compactStrip && !sidebar) ? stripCompact : stripNormal;
}
inline constexpr float topStripHeightFor(bool compactStrip, bool addressLine) noexcept {
    return compactStrip ? stripCompact : (addressLine ? stripTwoRow : stripNormal);
}
inline constexpr float cardGap = 8.0f;
inline constexpr float cardRadius = 10.0f;

inline constexpr float lights = 100.0f;
inline constexpr float helm = 3.0f * 26.0f + 2.0f * 2.0f + 8.0f; // 90
inline constexpr float sideLights = 80.0f;
inline constexpr float sideLightsLeast = 72.0f;
inline constexpr float helmDoors = 3.0f * 26.0f + 2.0f * 4.0f; // 86

inline constexpr float helmFor(int rowHelmDoors) noexcept {
    return rowHelmDoors <= 0
               ? 0.0f
               : static_cast<float>(rowHelmDoors) * 26.0f + static_cast<float>(rowHelmDoors - 1) * 2.0f + 8.0f;
}
inline constexpr float helmDoorsFor(int rowHelmDoors) noexcept {
    return rowHelmDoors <= 0
               ? 0.0f
               : static_cast<float>(rowHelmDoors) * 26.0f + static_cast<float>(rowHelmDoors - 1) * 4.0f;
}

inline constexpr float tabWidth = 186.0f;
inline constexpr float tabLead = 11.0f;
inline constexpr float tabTrail = 7.0f;
inline constexpr float tabMark = 15.0f;
inline constexpr float tabSpacing = 6.0f;
inline constexpr float tabSpring = 2.0f;
inline constexpr float tabCloseSlot = 15.0f;
inline constexpr float tabFixed =
    tabLead + tabMark + tabSpacing + tabSpacing + tabSpring + tabSpacing + tabCloseSlot + tabTrail;
inline constexpr float tabTitleRoom = 36.0f;
inline constexpr float tabSign = 17.0f;
inline constexpr float tabGlyph = 12.0f;
inline constexpr float tabTitled = tabFixed + tabTitleRoom; // 104
inline constexpr float tabMinWidth = 36.0f;
inline constexpr float tabGap = 2.0f;
inline constexpr float pinWidth = 30.0f;
inline constexpr float plusWidth = 30.0f;
inline constexpr float tabRowHold = 40.0f;

inline constexpr float fieldWidth = 560.0f;
inline constexpr float sideDefault = 232.0f;
inline constexpr float sideMin = 176.0f;
inline constexpr float narrowLine = 200.0f;
inline constexpr float sideMax = 440.0f;

inline constexpr float iconColumn = 52.0f;
inline constexpr float iconTile = 32.0f;
inline constexpr float iconLights = 80.0f;

inline constexpr float addressWidthSmall = 220.0f;
inline constexpr float addressWidthMedium = 340.0f;
inline constexpr float addressAfter = 8.0f;
inline constexpr float toolbarInCard = 36.0f;
inline constexpr float toolbarFieldHeight = 28.0f;

inline constexpr float sidePanelMin = 300.0f;
inline constexpr float sidePanelDefault = 380.0f;
inline constexpr float sidePanelMax = 640.0f;

inline constexpr float gripWidth = 4.0f;
inline constexpr float gripRest = 28.0f;
inline constexpr float gripLit = 40.0f;

// Sidebar, PinGrid, Top-Strip Groups & Virtualization (Side.swift, TabBar.swift, TabGroups.swift parity)
inline constexpr float sideGap = 2.0f;
inline constexpr float groupInset = 4.0f;
inline constexpr float groupHeadingHeight = 24.0f;
inline constexpr float keepLineHeight = 18.0f;
inline constexpr float pinSquareCompact = 34.0f;
inline constexpr float pinSquareRoomy = 44.0f;
inline constexpr float pinGridGap = 4.0f;
inline constexpr float pinGridMinCell = 20.0f;
inline constexpr int pinGridMaxCols = 4;
inline constexpr float playerGap = 4.0f;
inline constexpr float footBoxHeight = 36.0f;
inline constexpr float footButtonPitch = 28.0f;
inline constexpr float foldDoorWidth = 30.0f;
inline constexpr float doorsSlack = 12.0f;
inline constexpr float stripPull = 24.0f;
inline constexpr float resizeEdgeHitDip = 12.0f;
inline constexpr float spaceDotWidth = 26.0f;
inline constexpr float profileDoorWidth = 26.0f;
inline constexpr float tabBarBandHeight = 30.0f;
inline constexpr float pinLineSpace = 3.0f;
inline constexpr float groupBandAirSpace = 8.0f;
inline constexpr float columnWindowFallbackRoom = 1200.0f;
inline constexpr float columnWindowStepsPerRoom = 6.0f;
inline constexpr double tabWidthHoldSec = 0.50;

// Window sizing constraints (App.swift parity)
inline constexpr float minWindowWidth = 640.0f;
inline constexpr float minWindowHeight = 420.0f;
inline constexpr float defaultWindowWidth = 1180.0f;
inline constexpr float defaultWindowHeight = 780.0f;
} // namespace Metrics

/// Fold, edge hover reveal, and fling constants (Fold.swift parity).
namespace FoldMetrics {
inline constexpr float edge = 6.0f;
inline constexpr float hiddenEdge = 28.0f;
inline constexpr float trueEdge = 4.0f;
inline constexpr double askWaitSec = 0.25;
inline constexpr double askRetrySec = 0.02;
inline constexpr float overshoot = 48.0f;
inline constexpr double flingHoldSec = 0.60;
inline constexpr double graceSec = 0.065;
inline constexpr float fullScreenCorner = 60.0f;
inline constexpr float topStrip = 12.0f;
inline constexpr double dwellSec = 0.05;
inline constexpr double turnLockSec = 0.60;
inline constexpr double pageDrawWaitSec = 0.12;
} // namespace FoldMetrics

/// Active LensMotion physics and liquid/solid tab highlight tokens (LiquidTab.swift & Tab.swift parity).
namespace HighlightTokens {
inline constexpr float tabCornerRadius = 9.0f;
inline constexpr double lensPull = 320.0;
inline constexpr double lensDamping = 27.0;
inline constexpr double lensInitialDt = 1.0 / 120.0;
inline constexpr double lensMaxDt = 1.0 / 30.0;
inline constexpr double lensRestDistance = 0.25;
inline constexpr double lensRestSpeed = 4.0;
inline constexpr double lensMaxStretch = 0.12;
inline constexpr double lensStretchDivisor = 10000.0;
inline constexpr double lensMovingDivisor = 600.0;
inline constexpr float liquidLightTintAlpha = 0.07f;
inline constexpr float liquidLightBorderAlpha = 0.12f;
inline constexpr float liquidLightBorderWidth = 0.5f;
inline constexpr float selectionBorderAlpha = 0.35f;
inline constexpr float selectionBorderWidth = 1.0f;
inline constexpr float readingFillAlpha = 0.055f;
inline constexpr double readingFadeSec = 0.15;
} // namespace HighlightTokens

/// Card framing constants & pixel-snapping helpers (Design.swift: CardEdge, PixelOffset).
namespace CardEdge {
inline constexpr float shadowAlpha = 0.07f;
inline constexpr float edgeAlpha = 0.08f;
inline constexpr float shadowRadius = 6.0f;
inline constexpr float shadowY = 1.0f;
inline constexpr float offscreenInflate = 10000.0f;
} // namespace CardEdge

inline double pixelSnap(double value, double dpiScale) noexcept {
    if (dpiScale <= 0.0) {
        return value;
    }
    return std::round(value * dpiScale) / dpiScale;
}

inline float pixelSnapF(float value, float dpiScale) noexcept {
    if (dpiScale <= 0.0f) {
        return value;
    }
    return std::round(value * dpiScale) / dpiScale;
}

/// Pill-with-S Logomark vector geometry (Design.swift: Logomark 608x276 parity).
struct Logomark {
    static constexpr float canvasWidth = 608.0f;
    static constexpr float canvasHeight = 276.0f;

    static constexpr std::string_view svgPath =
        "M469.443 0C545.471 0.00013198 607.103 61.6325 607.104 137.66C607.104 213.688 545.471 275.321 "
        "469.443 275.321H137.66C61.6323 275.321 0 213.688 0 137.66C0.00016085 61.6325 61.6325 0.000140192 "
        "137.66 0H469.443ZM138.104 51.5977C127.234 51.5977 117.512 53.5115 108.938 57.3389C100.518 "
        "61.0132 93.8581 66.2188 88.959 72.9551C84.2132 79.5381 81.8398 87.3464 81.8398 96.3789C81.8399 "
        "105.258 83.6773 112.607 87.3516 118.425C91.0258 124.089 95.9251 128.682 102.049 132.203C108.173 "
        "135.571 114.833 138.327 122.028 140.471L151.652 149.197C158.389 151.188 163.9 154.249 168.187 "
        "158.383C172.473 162.516 174.617 168.028 174.617 174.917C174.617 182.572 171.402 188.849 164.972 "
        "193.748C158.695 198.494 150.122 200.867 139.252 200.867C132.21 200.867 125.702 199.413 119.731 "
        "196.504C113.914 193.442 109.091 189.308 105.264 184.103C101.436 178.744 99.2169 172.697 98.6045 "
        "165.961H97.6855L75.4102 171.013C76.3287 180.658 79.697 189.308 85.5146 196.963C91.3322 204.618 "
        "98.9103 210.665 108.249 215.104C117.741 219.544 128.076 221.765 139.252 221.765C151.193 221.765 "
        "161.68 219.774 170.713 215.794C179.746 211.813 186.711 206.225 191.61 199.029C196.662 191.834 "
        "199.188 183.414 199.188 173.769C199.188 164.124 197.352 156.239 193.678 150.115C190.003 143.838 "
        "185.104 138.863 178.98 135.188C172.857 131.514 166.044 128.605 158.542 126.462L128.229 "
        "117.735C121.799 115.898 116.516 113.219 112.383 109.698C108.402 106.177 106.412 101.354 106.412 "
        "95.2305C106.412 88.188 109.168 82.6758 114.68 78.6953C120.344 74.5619 128.152 72.4951 138.104 "
        "72.4951C147.901 72.4952 155.939 74.9448 162.216 79.8438C168.493 84.7428 172.397 91.1729 173.928 "
        "99.1338H174.847L196.663 93.8525C195.745 85.5853 192.605 78.3131 187.247 72.0361C181.889 65.6061 "
        "174.923 60.6306 166.35 57.1094C157.929 53.4351 148.514 51.5977 138.104 51.5977Z";

    struct Command {
        char op = 0; // M, L, H, V, C, Z
        std::vector<float> numbers;
    };

    struct FitTransform {
        float scale = 1.0f;
        float offsetX = 0.0f;
        float offsetY = 0.0f;
    };

    static FitTransform aspectFit(float left, float top, float width, float height) noexcept {
        if (width <= 0.0f || height <= 0.0f) {
            return {0.0f, left, top};
        }
        const float sx = width / canvasWidth;
        const float sy = height / canvasHeight;
        const float s = sx < sy ? sx : sy;
        const float midX = left + width * 0.5f;
        const float midY = top + height * 0.5f;
        return {s, midX - canvasWidth * s * 0.5f, midY - canvasHeight * s * 0.5f};
    }

    static const std::vector<Command>& commands();
};

enum class Look { Light, Dark, System };
enum class Glyph { Letters, Icons };
enum class PeekClick { Shift, OptionShift, OptionCommand };
enum class TabLife : int { Never = 0, HalfDay = 12, Day = 24, Week = 168, Month = 720 };
enum class NewTabPlace { Next, Top, End };
enum class DownloadsOpening { Tab, Popover, Panel };
enum class SidebarPosition { Left, Right };
enum class AddressWidth { Small, Medium };
enum class AddressPlace { Side, Page };
enum class GlassStyle { Frosted, Liquid };
enum class FastPages { Never, OnPower, Always };
enum class FloatStyle { Search, System };
enum class Webmail { None, Gmail, Outlook, Fastmail, Proton };

inline constexpr std::string_view toString(Look v) noexcept {
    switch (v) {
    case Look::Light: return "light";
    case Look::Dark: return "dark";
    case Look::System: return "system";
    }
    return "system";
}
inline constexpr std::optional<Look> lookFromString(std::string_view s) noexcept {
    if (s == "light") return Look::Light;
    if (s == "dark") return Look::Dark;
    if (s == "system") return Look::System;
    return std::nullopt;
}

inline constexpr std::string_view toString(Glyph v) noexcept {
    return v == Glyph::Letters ? "letters" : "icons";
}
inline constexpr std::optional<Glyph> glyphFromString(std::string_view s) noexcept {
    if (s == "letters") return Glyph::Letters;
    if (s == "icons") return Glyph::Icons;
    return std::nullopt;
}

inline constexpr std::string_view toString(PeekClick v) noexcept {
    switch (v) {
    case PeekClick::Shift: return "shift";
    case PeekClick::OptionShift: return "optionShift";
    case PeekClick::OptionCommand: return "optionCommand";
    }
    return "shift";
}
inline constexpr std::optional<PeekClick> peekClickFromString(std::string_view s) noexcept {
    if (s == "shift") return PeekClick::Shift;
    if (s == "optionShift") return PeekClick::OptionShift;
    if (s == "optionCommand") return PeekClick::OptionCommand;
    return std::nullopt;
}

inline constexpr std::optional<TabLife> tabLifeFromInt(int hours) noexcept {
    switch (hours) {
    case 0: return TabLife::Never;
    case 12: return TabLife::HalfDay;
    case 24: return TabLife::Day;
    case 168: return TabLife::Week;
    case 720: return TabLife::Month;
    default: return std::nullopt;
    }
}

inline constexpr std::string_view toString(NewTabPlace v) noexcept {
    switch (v) {
    case NewTabPlace::Next: return "next";
    case NewTabPlace::Top: return "top";
    case NewTabPlace::End: return "end";
    }
    return "next";
}
inline constexpr std::optional<NewTabPlace> newTabPlaceFromString(std::string_view s) noexcept {
    if (s == "next") return NewTabPlace::Next;
    if (s == "top") return NewTabPlace::Top;
    if (s == "end") return NewTabPlace::End;
    return std::nullopt;
}

inline constexpr std::string_view toString(DownloadsOpening v) noexcept {
    switch (v) {
    case DownloadsOpening::Tab: return "tab";
    case DownloadsOpening::Popover: return "popover";
    case DownloadsOpening::Panel: return "panel";
    }
    return "tab";
}
inline constexpr std::optional<DownloadsOpening> downloadsOpeningFromString(std::string_view s) noexcept {
    if (s == "tab") return DownloadsOpening::Tab;
    if (s == "popover") return DownloadsOpening::Popover;
    if (s == "panel") return DownloadsOpening::Panel;
    return std::nullopt;
}

inline constexpr std::string_view toString(SidebarPosition v) noexcept {
    return v == SidebarPosition::Right ? "right" : "left";
}
inline constexpr std::optional<SidebarPosition> sidebarPositionFromString(std::string_view s) noexcept {
    if (s == "left") return SidebarPosition::Left;
    if (s == "right") return SidebarPosition::Right;
    return std::nullopt;
}

inline constexpr std::string_view toString(AddressWidth v) noexcept {
    return v == AddressWidth::Medium ? "medium" : "small";
}
inline constexpr std::optional<AddressWidth> addressWidthFromString(std::string_view s) noexcept {
    if (s == "small") return AddressWidth::Small;
    if (s == "medium") return AddressWidth::Medium;
    return std::nullopt;
}

inline constexpr std::string_view toString(AddressPlace v) noexcept {
    return v == AddressPlace::Page ? "page" : "side";
}
inline constexpr std::optional<AddressPlace> addressPlaceFromString(std::string_view s) noexcept {
    if (s == "side") return AddressPlace::Side;
    if (s == "page") return AddressPlace::Page;
    return std::nullopt;
}

inline constexpr std::string_view toString(GlassStyle v) noexcept {
    return v == GlassStyle::Liquid ? "liquid" : "frosted";
}
inline constexpr std::optional<GlassStyle> glassStyleFromString(std::string_view s) noexcept {
    if (s == "frosted") return GlassStyle::Frosted;
    if (s == "liquid") return GlassStyle::Liquid;
    return std::nullopt;
}

inline constexpr std::string_view toString(FastPages v) noexcept {
    switch (v) {
    case FastPages::Never: return "never";
    case FastPages::OnPower: return "onPower";
    case FastPages::Always: return "always";
    }
    return "never";
}
inline constexpr std::optional<FastPages> fastPagesFromString(std::string_view s) noexcept {
    if (s == "never") return FastPages::Never;
    if (s == "onPower") return FastPages::OnPower;
    if (s == "always") return FastPages::Always;
    return std::nullopt;
}

inline constexpr std::string_view toString(FloatStyle v) noexcept {
    return v == FloatStyle::System ? "system" : "search";
}
inline constexpr std::optional<FloatStyle> floatStyleFromString(std::string_view s) noexcept {
    if (s == "search") return FloatStyle::Search;
    if (s == "system") return FloatStyle::System;
    return std::nullopt;
}

inline constexpr std::string_view toString(Webmail v) noexcept {
    switch (v) {
    case Webmail::None: return "none";
    case Webmail::Gmail: return "gmail";
    case Webmail::Outlook: return "outlook";
    case Webmail::Fastmail: return "fastmail";
    case Webmail::Proton: return "proton";
    }
    return "none";
}
inline constexpr std::optional<Webmail> webmailFromString(std::string_view s) noexcept {
    if (s == "none") return Webmail::None;
    if (s == "gmail") return Webmail::Gmail;
    if (s == "outlook") return Webmail::Outlook;
    if (s == "fastmail") return Webmail::Fastmail;
    if (s == "proton") return Webmail::Proton;
    return std::nullopt;
}

} // namespace search::design
