#pragma once

#include "core/DesignTokens.hpp"

#include <cstdint>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace search::ui {

enum class BackdropKind {
    None,
    Win11Acrylic,
    Win11MicaAlt,
    Win10Acrylic,
};

/// Translucent window backdrop, tint/grain math, and Win11/Win10 DWM integration (Glass.swift parity).
struct GlassBackdrop {
    static constexpr float mostTint = 0.31f;
    static constexpr float mostGrain = 0.113f;
    static constexpr int defaultGrainTileSize = 128;

    /// Glassy mode is active only when translucent backdrop is enabled and window is not fullscreen.
    static constexpr bool isGlassy(bool glassPref, bool inFullScreen) noexcept {
        return glassPref && !inFullScreen;
    }

    /// Tint opacity overlay formula from Glass.swift: `(1 - glassClear) * 0.31`.
    static float tintAlpha(double glassClear) noexcept;

    /// Monochrome noise grain opacity formula from Glass.swift: `glassGrain * 0.113`.
    static float grainAlpha(double glassGrain) noexcept;

    /// Opaque window background color when `!isGlassy` (`Palette::frame` with cards, `Palette::ground` edge-to-edge).
    static constexpr design::RGBA opaqueGroundColor(bool asCards, bool isDark) noexcept {
        return (asCards ? design::Palette::frame : design::Palette::ground).resolve(isDark);
    }

    /// Selects Win11 Mica Alt (`Liquid`), Win11 Acrylic (`Frosted`), Win10 Acrylic fallback, or `None`.
    static BackdropKind selectBackdropKind(bool glassy,
                                           design::GlassStyle style,
                                           uint32_t osBuildNumber) noexcept;

    /// Generates a repeatable deterministic premultiplied-BGRA monochrome film grain tile.
    static std::vector<uint8_t> generateGrainTileBGRA(int size = defaultGrainTileSize,
                                                      uint32_t seed = 0x5E4A91B3u);

#ifdef _WIN32
    static uint32_t windowsBuildNumber() noexcept;
    static void applyToWindow(HWND hwnd,
                              bool isDark,
                              BackdropKind kind,
                              design::RGBA fallbackBg = design::Palette::ground.light) noexcept;
#endif
};

} // namespace search::ui
