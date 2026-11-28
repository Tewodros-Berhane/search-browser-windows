#pragma once

#include "core/DesignTokens.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace search::core {

enum class HomeThemeKind { Off, Solid, Gradient, Custom };

enum class GradientPreset { Dusk, Sea, Peach, Mint, Mono };

struct GradientSpec {
    std::string_view id;
    std::string_view label;
    std::string_view hexA;
    std::string_view hexB;
    double angleDeg = 150.0;
};

struct HomeTuning {
    double intensity = 1.0; // 0..1 blend against Palette::ground
    std::string solidHex = "#E8DFD0";
    std::string gradientAHex = "#E9B8A0";
    std::string gradientBHex = "#8E86B8";
    double angleDeg = 150.0;

    static HomeTuning parse(std::string_view json);
    std::string serialize() const;
    bool operator==(const HomeTuning&) const = default;
};

struct ResolvedHomeBackground {
    HomeThemeKind kind = HomeThemeKind::Off;
    std::optional<GradientPreset> preset;
    design::RGBA colorA{1.0f, 1.0f, 1.0f, 1.0f};
    design::RGBA colorB{1.0f, 1.0f, 1.0f, 1.0f};
    double angleDeg = 150.0;
    double intensity = 1.0;
    std::string customImagePath;
};

/// Home backdrop theme resolver & dark-mode tinting (`HomeTheme.swift` parity).
class HomeTheme {
public:
    static constexpr double darkScaleFactor = 0.42;

    static const std::array<std::string_view, 6>& solidSwatches() noexcept;
    static const std::array<GradientSpec, 5>& gradientSpecs() noexcept;
    static std::optional<GradientSpec> gradientSpec(GradientPreset preset) noexcept;
    static std::optional<GradientPreset> parseGradientPreset(std::string_view name) noexcept;

    /// Parses `#RRGGBB` / `RRGGBB`; applies `darkScaleFactor` when `applyDarkScale == true`.
    static std::optional<design::RGBA> parseHexColor(std::string_view hex, bool applyDarkScale = false) noexcept;

    /// True if active blank-tab theme draws behind Omnibox (`HomeBackground.behind`).
    static bool isBehind(std::string_view themeValue, const std::optional<std::string>& customImage) noexcept;

    static ResolvedHomeBackground resolve(std::string_view themeValue,
                                          std::string_view tuningJson,
                                          const std::optional<std::string>& customImage,
                                          bool isDark) noexcept;
};

} // namespace search::core
