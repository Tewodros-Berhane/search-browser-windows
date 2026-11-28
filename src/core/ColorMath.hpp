#pragma once

#include "core/DesignTokens.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search::color {

/// Perceptual OKLab color space matching Sources/Search/SpaceGradient.swift.
struct OKLab {
    double L = 0.0;
    double a = 0.0;
    double b = 0.0;

    static constexpr double lightnessBandLow = 0.56;
    static constexpr double lightnessBandHigh = 0.80;
    static constexpr double mostChroma = 0.20;

    static double linearize(double c) noexcept {
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    }

    static double gammaEncode(double c) noexcept {
        c = std::clamp(c, 0.0, 1.0);
        return c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
    }

    double chroma() const noexcept { return std::hypot(a, b); }

    static OKLab fromLightnessChromaHue(double lightness, double chromaVal, double hueDegrees) noexcept {
        const double h = hueDegrees * std::numbers::pi / 180.0;
        return {lightness, chromaVal * std::cos(h), chromaVal * std::sin(h)};
    }

    static OKLab fromSRGB(double r, double g, double b) noexcept {
        const double lr = linearize(r);
        const double lg = linearize(g);
        const double lb = linearize(b);

        const double l = std::cbrt(0.4122214708 * lr + 0.5363325363 * lg + 0.0514459929 * lb);
        const double m = std::cbrt(0.2119034982 * lr + 0.6806995451 * lg + 0.1073969566 * lb);
        const double s = std::cbrt(0.0883024619 * lr + 0.2817188376 * lg + 0.6299787005 * lb);

        return {
            0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
            1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
            0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s,
        };
    }

    std::array<double, 3> linearSRGB() const noexcept {
        const double l_ = L + 0.3963377774 * a + 0.2158037573 * b;
        const double m_ = L - 0.1055613458 * a - 0.0638541728 * b;
        const double s_ = L - 0.0894841775 * a - 1.2914855480 * b;

        const double l = l_ * l_ * l_;
        const double m = m_ * m_ * m_;
        const double s = s_ * s_ * s_;

        return {
            +4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
            -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
            -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s,
        };
    }

    bool inGamut() const noexcept {
        const auto [r, g, bl] = linearSRGB();
        constexpr double eps = 1e-6;
        return r >= -eps && r <= 1.0 + eps && g >= -eps && g <= 1.0 + eps && bl >= -eps && bl <= 1.0 + eps;
    }

    /// Gamma-encoded sRGB, holding lightness and hue while bisecting chroma into gamut (`SpaceGradient.swift:283-299`).
    design::RGBA toSRGB(float alpha = 1.0f) const noexcept {
        OKLab colour = *this;
        if (!inGamut()) {
            double low = 0.0;
            double high = 1.0;
            for (int i = 0; i < 16; ++i) {
                const double mid = (low + high) * 0.5;
                if (OKLab{L, a * mid, b * mid}.inGamut()) {
                    low = mid;
                } else {
                    high = mid;
                }
            }
            colour = {L, a * low, b * low};
        }
        const auto [r, g, bl] = colour.linearSRGB();
        return {
            static_cast<float>(gammaEncode(r)),
            static_cast<float>(gammaEncode(g)),
            static_cast<float>(gammaEncode(bl)),
            alpha,
        };
    }

    std::string toHex() const {
        const auto rgba = toSRGB(1.0f);
        char buf[8]{};
        std::snprintf(buf, sizeof(buf), "#%02X%02X%02X",
                      static_cast<unsigned>(std::lround(rgba.r * 255.0f)),
                      static_cast<unsigned>(std::lround(rgba.g * 255.0f)),
                      static_cast<unsigned>(std::lround(rgba.b * 255.0f)));
        return std::string(buf);
    }

    static std::optional<OKLab> fromHex(std::string_view hex) noexcept {
        if (hex.size() == 7 && hex[0] == '#') {
            hex.remove_prefix(1);
        }
        if (hex.size() != 6) {
            return std::nullopt;
        }
        auto nibble = [](char ch) -> int {
            if (ch >= '0' && ch <= '9') return ch - '0';
            if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
            if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
            return -1;
        };
        int bytes[3]{};
        for (int i = 0; i < 3; ++i) {
            const int hi = nibble(hex[static_cast<size_t>(i * 2)]);
            const int lo = nibble(hex[static_cast<size_t>(i * 2 + 1)]);
            if (hi < 0 || lo < 0) return std::nullopt;
            bytes[i] = (hi << 4) | lo;
        }
        return fromSRGB(bytes[0] / 255.0, bytes[1] / 255.0, bytes[2] / 255.0);
    }

    OKLab held() const noexcept {
        const double l = std::clamp(L, lightnessBandLow, lightnessBandHigh);
        const double c = chroma();
        const double scale = c > mostChroma ? mostChroma / c : 1.0;
        return {l, a * scale, b * scale};
    }

    /// Chroma-preserving OKLab interpolation matching `OKLab.mix` (`SpaceGradient.swift:321-327`).
    static OKLab lerp(const OKLab& x, const OKLab& y, double t) noexcept {
        t = std::clamp(t, 0.0, 1.0);
        OKLab out{x.L + (y.L - x.L) * t, x.a + (y.a - x.a) * t, x.b + (y.b - x.b) * t};
        const double c1 = x.chroma();
        const double c2 = y.chroma();
        const double wanted = c1 + (c2 - c1) * t;
        const double has = out.chroma();
        if (has > 1e-4) {
            out.a *= wanted / has;
            out.b *= wanted / has;
        }
        return out;
    }

    static OKLab along(const std::vector<OKLab>& stops, double t) noexcept {
        if (stops.empty()) return {};
        if (stops.size() == 1) return stops[0];
        t = std::clamp(t, 0.0, 1.0);
        const double scaled = t * static_cast<double>(stops.size() - 1);
        const size_t idx = std::min(static_cast<size_t>(scaled), stops.size() - 2);
        return lerp(stops[idx], stops[idx + 1], scaled - static_cast<double>(idx));
    }
};

enum class SpaceStrength { Subtle, Rich, Vivid };

/// Space wash constants from Sources/Search/Spaces.swift & SpaceGradient.swift.
inline constexpr double washLight = 0.07;
inline constexpr double washDark = 0.11;

inline double spaceWashOpacity(SpaceStrength strength, bool dark) noexcept {
    switch (strength) {
    case SpaceStrength::Subtle: return dark ? washDark : washLight;
    case SpaceStrength::Rich: return dark ? 0.22 : 0.18;
    case SpaceStrength::Vivid: return dark ? 0.40 : 0.30;
    }
    return washLight;
}

inline OKLab spaceTone(SpaceStrength strength, const OKLab& colour, bool dark) noexcept {
    double boost = 1.0;
    double bandLo = 0.0;
    double bandHi = 1.0;
    switch (strength) {
    case SpaceStrength::Subtle:
        break;
    case SpaceStrength::Rich:
        boost = 1.15;
        bandHi = dark ? 0.72 : 1.0;
        break;
    case SpaceStrength::Vivid:
        boost = 1.3;
        bandLo = dark ? 0.48 : 0.62;
        bandHi = dark ? 0.58 : 1.0;
        break;
    }
    const double c = colour.chroma();
    const double wanted = std::min(c * boost, std::max(c, OKLab::mostChroma));
    const double scale = c > 1e-9 ? wanted / c : 1.0;
    return {std::clamp(colour.L, bandLo, bandHi), colour.a * scale, colour.b * scale};
}

inline double spaceGrainOpacity(SpaceStrength strength, bool dark) noexcept {
    const double base = dark ? 0.04 : 0.035;
    switch (strength) {
    case SpaceStrength::Subtle: return base;
    case SpaceStrength::Rich: return base * 1.25;
    case SpaceStrength::Vivid: return base * 1.5;
    }
    return base;
}

inline constexpr std::array<design::RGBA, 6> spacePresetColours{{
    {0.45f, 0.47f, 0.52f, 1.0f}, // None
    {0.26f, 0.52f, 0.96f, 1.0f}, // Blue
    {0.20f, 0.66f, 0.45f, 1.0f}, // Green
    {0.96f, 0.62f, 0.20f, 1.0f}, // Orange
    {0.90f, 0.33f, 0.40f, 1.0f}, // Red
    {0.62f, 0.40f, 0.90f, 1.0f}, // Violet
}};

struct SpaceGradientSwatch {
    std::string_view name;
    std::string hex;
};

struct SpaceGradientPreset {
    std::string_view name;
    std::vector<std::string> colours;
};

inline const std::vector<SpaceGradientSwatch>& spaceGradientSwatches() {
    static const std::vector<SpaceGradientSwatch> kSwatches = [] {
        constexpr std::pair<std::string_view, double> hues[] = {
            {"Red", 25.0}, {"Orange", 55.0}, {"Amber", 85.0}, {"Lime", 125.0},
            {"Green", 150.0}, {"Teal", 185.0}, {"Cyan", 215.0}, {"Blue", 250.0},
            {"Indigo", 275.0}, {"Violet", 300.0}, {"Magenta", 330.0}, {"Pink", 355.0},
        };
        std::vector<SpaceGradientSwatch> out;
        out.reserve(14);
        for (const auto& [name, hue] : hues) {
            out.push_back({name, OKLab::fromLightnessChromaHue(0.70, 0.14, hue).toHex()});
        }
        out.push_back({"Graphite", OKLab::fromLightnessChromaHue(0.62, 0.015, 260.0).toHex()});
        out.push_back({"Sand", OKLab::fromLightnessChromaHue(0.78, 0.045, 75.0).toHex()});
        return out;
    }();
    return kSwatches;
}

inline std::vector<SpaceGradientPreset> spaceGradientPresets() {
    auto hexOf = [](std::string_view name) -> std::string {
        for (const auto& sw : spaceGradientSwatches()) {
            if (sw.name == name) return sw.hex;
        }
        return "#808080";
    };
    return {
        {"Sunrise", {hexOf("Amber"), hexOf("Pink")}},
        {"Lagoon", {hexOf("Teal"), hexOf("Blue")}},
        {"Orchard", {hexOf("Lime"), hexOf("Teal")}},
        {"Dusk", {hexOf("Indigo"), hexOf("Magenta"), hexOf("Orange")}},
        {"Glacier", {hexOf("Cyan"), hexOf("Indigo")}},
        {"Ember", {hexOf("Red"), hexOf("Amber")}},
    };
}

} // namespace search::color
