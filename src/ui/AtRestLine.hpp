#pragma once

#include "core/AtRest.hpp"
#include "core/DesignTokens.hpp"
#include "core/Motion.hpp"
#include "ui/TabChromeLayout.hpp"

#include <d2d1_1.h>
#include <dwrite.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search::ui {

struct AtRestSegment {
    enum class Truncation { None, Head, Middle };

    std::wstring text;
    bool isDim = true;
    bool isMedium = false;
    Truncation truncation = Truncation::None;
    float measuredWidthDip = 0.0f;
};

struct AtRestPlan {
    bool visible = false;
    bool compact = false;
    bool warns = false;
    std::string fullText;
    std::vector<AtRestSegment> segments;
    float totalWidthDip = 0.0f;
};

/// Segment-aware URL badge formatter/renderer matching `AtRestLine.swift` (dim lead/port, medium registrable host).
class AtRestLine {
public:
    static constexpr double titleFadeSec = 0.22;

    static AtRestPlan build(std::string_view rawUrl,
                            bool alwaysShowAddress,
                            bool compact,
                            float fontSize,
                            float availableWidthDip,
                            IDWriteFactory* dwrite = nullptr,
                            std::optional<std::string_view> extensionNewTabUrl = std::nullopt,
                            const core::Registrable::SuffixPredicate& isSuffix = nullptr);

    static void render(ID2D1DeviceContext* ctx,
                       IDWriteFactory* dwrite,
                       ID2D1SolidColorBrush* brush,
                       const ChromeBox& rect,
                       const AtRestPlan& plan,
                       float fontSize,
                       float alpha,
                       bool isDark);
};

/// Smooth crossfade between tab title and `AtRestLine` with sleeping/put-away `0.45` dimming (`TitleAtRest`).
class TitleAtRestState {
public:
    void update(bool showAddressNow, bool hovering, bool dimState, const motion::MotionPolicy& policy) noexcept;
    bool step(double dtSeconds, const motion::MotionPolicy& policy) noexcept;

    float titleOpacity() const noexcept;
    float addressOpacity() const noexcept;
    float overallAlpha() const noexcept;

private:
    bool showAddressTarget_ = false;
    bool hovering_ = false;
    double addressBlend_ = 0.0;
    double dimAlpha_ = 1.0;
    double dimTarget_ = 1.0;
};

} // namespace search::ui
