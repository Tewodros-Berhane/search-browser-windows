#include "core/HomeTheme.hpp"
#include "core/Fuzzy.hpp"

#if defined(SEARCH_HAS_NLOHMANN_JSON)
#include <nlohmann/json.hpp>
#endif

#include <algorithm>
#include <cmath>

namespace search::core {

namespace {

std::string normalizeThemeValue(std::string_view raw) {
    const std::string lower = Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(raw));
    if (lower.empty() || lower == "off" || lower == "openroad" || lower == "deserthighway" ||
        lower == "coastalcliffs" || lower == "mountainlake" || lower == "riceterraces" ||
        lower == "northernlights" || lower == "saturnrise" || lower == "moonscape" ||
        lower == "cityatnight" || lower == "monsoonforest" || lower == "stickers") {
        return "off";
    }
    if (lower == "solid" || lower == "custom" || lower == "gradient") return lower;
    if (lower.starts_with("gradient:")) return lower;
    return "off";
}

int hexDigitVal(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

design::RGBA lerpColor(const design::RGBA& ground, const design::RGBA& fg, float intensity) noexcept {
    const float t = std::clamp(intensity, 0.0f, 1.0f);
    return {
        ground.r * (1.0f - t) + fg.r * t,
        ground.g * (1.0f - t) + fg.g * t,
        ground.b * (1.0f - t) + fg.b * t,
        1.0f,
    };
}

} // namespace

const std::array<std::string_view, 6>& HomeTheme::solidSwatches() noexcept {
    static constexpr std::array<std::string_view, 6> kSwatches{{
        "#E8DFD0", "#F3D9CF", "#D9E4D3", "#D3DFEA", "#E4D8EC", "#2B2B2E",
    }};
    return kSwatches;
}

const std::array<GradientSpec, 5>& HomeTheme::gradientSpecs() noexcept {
    static constexpr std::array<GradientSpec, 5> kGradients{{
        {"dusk", "Dusk", "#E9B8A0", "#8E86B8", 150.0},
        {"sea", "Sea", "#BFE0DC", "#5E8FA8", 160.0},
        {"peach", "Peach", "#FBE0C8", "#F0A58F", 135.0},
        {"mint", "Mint", "#DDF0DC", "#8FC7AA", 140.0},
        {"mono", "Mono", "#F1EFEB", "#B9B5AE", 90.0},
    }};
    return kGradients;
}

std::optional<GradientSpec> HomeTheme::gradientSpec(GradientPreset preset) noexcept {
    const auto& all = gradientSpecs();
    switch (preset) {
    case GradientPreset::Dusk: return all[0];
    case GradientPreset::Sea: return all[1];
    case GradientPreset::Peach: return all[2];
    case GradientPreset::Mint: return all[3];
    case GradientPreset::Mono: return all[4];
    }
    return std::nullopt;
}

std::optional<GradientPreset> HomeTheme::parseGradientPreset(std::string_view name) noexcept {
    const std::string lower = Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(name));
    if (lower == "dusk") return GradientPreset::Dusk;
    if (lower == "sea") return GradientPreset::Sea;
    if (lower == "peach") return GradientPreset::Peach;
    if (lower == "mint") return GradientPreset::Mint;
    if (lower == "mono") return GradientPreset::Mono;
    return std::nullopt;
}

std::optional<design::RGBA> HomeTheme::parseHexColor(std::string_view hex, bool applyDarkScale) noexcept {
    if (!hex.empty() && hex.front() == '#') hex.remove_prefix(1);
    if (hex.size() != 6) return std::nullopt;
    int vals[6]{};
    for (size_t i = 0; i < 6; ++i) {
        vals[i] = hexDigitVal(hex[i]);
        if (vals[i] < 0) return std::nullopt;
    }
    const float scale = applyDarkScale ? static_cast<float>(darkScaleFactor) : 1.0f;
    const float r = static_cast<float>((vals[0] << 4) | vals[1]) / 255.0f * scale;
    const float g = static_cast<float>((vals[2] << 4) | vals[3]) / 255.0f * scale;
    const float b = static_cast<float>((vals[4] << 4) | vals[5]) / 255.0f * scale;
    return design::RGBA{r, g, b, 1.0f};
}

HomeTuning HomeTuning::parse(std::string_view json) {
    HomeTuning t;
#if defined(SEARCH_HAS_NLOHMANN_JSON)
    if (json.empty()) return t;
    try {
        const auto obj = nlohmann::json::parse(json);
        if (!obj.is_object()) return t;
        if (obj.contains("intensity") && obj["intensity"].is_number()) {
            const double raw = obj["intensity"].get<double>();
            t.intensity = std::isfinite(raw) ? std::clamp(raw, 0.0, 1.0) : 1.0;
        }
        if (obj.contains("solid") && obj["solid"].is_string()) t.solidHex = obj["solid"].get<std::string>();
        if (obj.contains("gradientA") && obj["gradientA"].is_string()) t.gradientAHex = obj["gradientA"].get<std::string>();
        if (obj.contains("gradientB") && obj["gradientB"].is_string()) t.gradientBHex = obj["gradientB"].get<std::string>();
        if (obj.contains("angle") && obj["angle"].is_number()) {
            const double ang = obj["angle"].get<double>();
            if (std::isfinite(ang)) t.angleDeg = ang;
        }
    } catch (...) {
    }
#else
    (void)json;
#endif
    return t;
}

std::string HomeTuning::serialize() const {
#if defined(SEARCH_HAS_NLOHMANN_JSON)
    nlohmann::json obj = {
        {"intensity", intensity},
        {"solid", solidHex},
        {"gradientA", gradientAHex},
        {"gradientB", gradientBHex},
        {"angle", angleDeg},
    };
    return obj.dump();
#else
    return "{}";
#endif
}

bool HomeTheme::isBehind(std::string_view themeValue, const std::optional<std::string>& customImage) noexcept {
    const std::string norm = normalizeThemeValue(themeValue);
    if (norm == "off") return false;
    if (norm == "custom") return customImage.has_value() && !customImage->empty();
    return true;
}

ResolvedHomeBackground HomeTheme::resolve(std::string_view themeValue,
                                          std::string_view tuningJson,
                                          const std::optional<std::string>& customImage,
                                          bool isDark) noexcept {
    ResolvedHomeBackground out;
    const std::string norm = normalizeThemeValue(themeValue);
    const HomeTuning tuning = HomeTuning::parse(tuningJson);
    const design::RGBA ground = design::Palette::ground.resolve(isDark);
    const float intensity = static_cast<float>(tuning.intensity);
    out.intensity = tuning.intensity;

    if (norm == "off") {
        out.kind = HomeThemeKind::Off;
        out.colorA = ground;
        out.colorB = ground;
        return out;
    }

    if (norm == "custom" && customImage && !customImage->empty()) {
        out.kind = HomeThemeKind::Custom;
        out.customImagePath = *customImage;
        out.colorA = ground;
        out.colorB = ground;
        return out;
    }

    if (norm == "solid") {
        out.kind = HomeThemeKind::Solid;
        const design::RGBA fg = parseHexColor(tuning.solidHex, isDark)
                                    .value_or(parseHexColor(solidSwatches()[0], isDark).value());
        out.colorA = lerpColor(ground, fg, intensity);
        out.colorB = out.colorA;
        return out;
    }

    // Gradient ("gradient" or "gradient:<preset>")
    out.kind = HomeThemeKind::Gradient;
    if (norm.starts_with("gradient:")) {
        out.preset = parseGradientPreset(norm.substr(9));
    }
    if (out.preset) {
        const auto spec = gradientSpec(*out.preset);
        out.colorA = lerpColor(ground, parseHexColor(spec->hexA, isDark).value(), intensity);
        out.colorB = lerpColor(ground, parseHexColor(spec->hexB, isDark).value(), intensity);
        out.angleDeg = spec->angleDeg;
    } else {
        const design::RGBA fgA = parseHexColor(tuning.gradientAHex, isDark)
                                     .value_or(parseHexColor("#E9B8A0", isDark).value());
        const design::RGBA fgB = parseHexColor(tuning.gradientBHex, isDark)
                                     .value_or(parseHexColor("#8E86B8", isDark).value());
        out.colorA = lerpColor(ground, fgA, intensity);
        out.colorB = lerpColor(ground, fgB, intensity);
        out.angleDeg = tuning.angleDeg;
    }
    return out;
}

} // namespace search::core
