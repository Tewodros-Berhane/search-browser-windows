#pragma once

#include "core/DesignTokens.hpp"
#include "core/Motion.hpp"
#include "ui/TabChromeLayout.hpp"

#include <array>
#include <string>
#include <string_view>
#include <utility>

namespace search::ui {

/// 4-channel critically-ish damped spring for active tab highlight sliding (LiquidTab.swift: LensMotion parity).
class LensMotion {
public:
    void aim(ChromeBox target, std::string_view tabId, std::string_view spaceId,
             const motion::MotionPolicy& policy, bool linkMoving = false);
    bool step(double dtSeconds, const motion::MotionPolicy& policy) noexcept;
    void snap(ChromeBox target, std::string_view tabId = {}, std::string_view spaceId = {});
    void reset() noexcept;

    bool hasTarget() const noexcept { return hasTarget_; }
    ChromeBox currentBox() const noexcept { return boxFromChannels_(at_); }
    ChromeBox targetBox() const noexcept { return boxFromChannels_(to_); }
    const std::string& activeTabId() const noexcept { return activeTabId_; }
    const std::string& activeSpaceId() const noexcept { return activeSpaceId_; }

    /// Velocity-based stretch deformation `(wScale, hScale)` matching LensMotion.stretch.
    std::pair<double, double> stretchScale() const noexcept;

    /// Normalized `[0..1]` speed factor used for transient lens opacity/emphasis.
    double movingFactor() const noexcept;

private:
    static std::array<double, 4> channelsFromBox_(ChromeBox b) noexcept;
    static ChromeBox boxFromChannels_(const std::array<double, 4>& ch) noexcept;

    bool hasTarget_ = false;
    std::array<double, 4> at_{};
    std::array<double, 4> to_{};
    std::array<double, 4> speed_{};
    std::string activeTabId_;
    std::string activeSpaceId_;
};

/// Resolved surface styling for active/hovered/live tab highlights (DesignTokens + LiquidTab fallback parity).
struct TabHighlightAppearance {
    bool useLiquidGlass = false;
    design::RGBA fill{};
    design::RGBA border{};
    float borderWidthDip = 0.0f;
    float cornerRadiusDip = design::HighlightTokens::tabCornerRadius;
    design::RGBA lightTint{};
    float hoverOpacity = 1.0f;

    static TabHighlightAppearance resolve(bool liquidTabsPref, bool isDark, bool isFrameSurface, bool isSelected,
                                          bool isHovered, bool isPinLive, bool inSpaceMap,
                                          const motion::MotionPolicy& policy) noexcept;
};

/// Smooth fade state for the active-tab reading progress overlay (`ReadingFill`: ink 0.055 over 0.15s).
class ReadingFillState {
public:
    void setReading(bool reading, const motion::MotionPolicy& policy) noexcept;
    bool step(double dtSeconds, const motion::MotionPolicy& policy) noexcept;

    double opacity() const noexcept { return opacity_; }
    design::RGBA fill(bool isDark) const noexcept;

private:
    bool reading_ = false;
    double opacity_ = 0.0;
};

} // namespace search::ui
