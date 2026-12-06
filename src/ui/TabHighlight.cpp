#include "ui/TabHighlight.hpp"

#include <algorithm>
#include <cmath>

namespace search::ui {

std::array<double, 4> LensMotion::channelsFromBox_(ChromeBox b) noexcept {
    return {
        static_cast<double>(b.midX()),
        static_cast<double>(b.midY()),
        static_cast<double>(b.width()),
        static_cast<double>(b.height()),
    };
}

ChromeBox LensMotion::boxFromChannels_(const std::array<double, 4>& ch) noexcept {
    const float halfW = static_cast<float>(std::max(0.0, ch[2]) * 0.5);
    const float halfH = static_cast<float>(std::max(0.0, ch[3]) * 0.5);
    const float cx = static_cast<float>(ch[0]);
    const float cy = static_cast<float>(ch[1]);
    return {cx - halfW, cy - halfH, cx + halfW, cy + halfH};
}

void LensMotion::aim(ChromeBox target, std::string_view tabId, std::string_view spaceId,
                     const motion::MotionPolicy& policy, bool linkMoving) {
    const bool glides = hasTarget_ && !activeTabId_.empty() && activeSpaceId_ == spaceId && !policy.reduced() &&
                        (linkMoving || activeTabId_ != tabId);
    to_ = channelsFromBox_(target);
    activeTabId_.assign(tabId);
    activeSpaceId_.assign(spaceId);
    hasTarget_ = true;

    if (!glides) {
        at_ = to_;
        speed_.fill(0.0);
    }
}

bool LensMotion::step(double dtSeconds, const motion::MotionPolicy& policy) noexcept {
    if (!hasTarget_) {
        return false;
    }
    if (policy.reduced()) {
        at_ = to_;
        speed_.fill(0.0);
        return false;
    }

    const double dt = (dtSeconds <= 0.0) ? design::HighlightTokens::lensInitialDt
                                         : std::min(design::HighlightTokens::lensMaxDt, dtSeconds);
    bool settled = true;
    for (size_t i = 0; i < 4; ++i) {
        const double pulled =
            design::HighlightTokens::lensPull * (to_[i] - at_[i]) - design::HighlightTokens::lensDamping * speed_[i];
        speed_[i] += pulled * dt;
        at_[i] += speed_[i] * dt;
        if (std::abs(to_[i] - at_[i]) > design::HighlightTokens::lensRestDistance ||
            std::abs(speed_[i]) > design::HighlightTokens::lensRestSpeed) {
            settled = false;
        }
    }
    if (settled) {
        at_ = to_;
        speed_.fill(0.0);
        return false;
    }
    return true;
}

void LensMotion::snap(ChromeBox target, std::string_view tabId, std::string_view spaceId) {
    to_ = channelsFromBox_(target);
    at_ = to_;
    speed_.fill(0.0);
    hasTarget_ = true;
    if (!tabId.empty()) {
        activeTabId_.assign(tabId);
    }
    if (!spaceId.empty()) {
        activeSpaceId_.assign(spaceId);
    }
}

void LensMotion::reset() noexcept {
    hasTarget_ = false;
    at_.fill(0.0);
    to_.fill(0.0);
    speed_.fill(0.0);
    activeTabId_.clear();
    activeSpaceId_.clear();
}

std::pair<double, double> LensMotion::stretchScale() const noexcept {
    const double speedMag = std::hypot(speed_[0], speed_[1]);
    const double stretch = std::min(design::HighlightTokens::lensMaxStretch,
                                    speedMag / design::HighlightTokens::lensStretchDivisor);
    if (std::abs(speed_[1]) >= std::abs(speed_[0])) {
        return {1.0 - stretch * 0.6, 1.0 + stretch};
    }
    return {1.0 + stretch, 1.0 - stretch * 0.6};
}

double LensMotion::movingFactor() const noexcept {
    return std::min(1.0, std::hypot(speed_[0], speed_[1]) / design::HighlightTokens::lensMovingDivisor);
}

TabHighlightAppearance TabHighlightAppearance::resolve(bool liquidTabsPref, bool isDark, bool isFrameSurface,
                                                     bool isSelected, bool isHovered, bool isPinLive, bool inSpaceMap,
                                                     const motion::MotionPolicy& policy) noexcept {
    (void)policy;
    TabHighlightAppearance out{};
    const auto& greys = isFrameSurface ? design::Greys::frameGround() : design::Greys::whiteGround();
    const bool liquid = liquidTabsPref && !inSpaceMap;
    out.useLiquidGlass = liquid;
    out.cornerRadiusDip = design::HighlightTokens::tabCornerRadius;

    if (liquid && !isDark) {
        out.lightTint = design::Palette::ink.resolve(false).withAlpha(design::HighlightTokens::liquidLightTintAlpha);
    }

    if (isSelected) {
        if (liquid && !isDark) {
            out.fill = design::RGBA{1.0f, 1.0f, 1.0f, 0.35f};
            out.border =
                design::Palette::ink.resolve(false).withAlpha(design::HighlightTokens::liquidLightBorderAlpha);
            out.borderWidthDip = design::HighlightTokens::liquidLightBorderWidth;
        } else if (liquid && isDark) {
            out.fill = design::Palette::ink.resolve(true).withAlpha(0.11f);
            out.border = design::Palette::ink.resolve(true).withAlpha(0.14f);
            out.borderWidthDip = design::HighlightTokens::liquidLightBorderWidth;
        } else {
            out.fill = greys.wash.resolve(isDark);
            out.border =
                design::Palette::ink.resolve(isDark).withAlpha(design::HighlightTokens::selectionBorderAlpha);
            out.borderWidthDip = design::HighlightTokens::selectionBorderWidth;
        }
        return out;
    }

    if (isHovered) {
        out.fill = greys.hover.resolve(isDark);
        out.hoverOpacity = 1.0f;
    } else if (isPinLive) {
        out.fill = greys.pinLive.resolve(isDark);
        out.hoverOpacity = 1.0f;
    } else {
        out.fill = design::RGBA{0.0f, 0.0f, 0.0f, 0.0f};
        out.hoverOpacity = 0.0f;
    }
    return out;
}

void ReadingFillState::setReading(bool reading, const motion::MotionPolicy& policy) noexcept {
    reading_ = reading;
    if (policy.reduced()) {
        opacity_ = reading ? 1.0 : 0.0;
    }
}

bool ReadingFillState::step(double dtSeconds, const motion::MotionPolicy& policy) noexcept {
    const double target = reading_ ? 1.0 : 0.0;
    if (policy.reduced() || dtSeconds <= 0.0 || design::HighlightTokens::readingFadeSec <= 0.0) {
        const bool changed = (opacity_ != target);
        opacity_ = target;
        return changed && !policy.reduced();
    }
    const double stepAmount = dtSeconds / design::HighlightTokens::readingFadeSec;
    if (opacity_ < target) {
        opacity_ = std::min(target, opacity_ + stepAmount);
    } else if (opacity_ > target) {
        opacity_ = std::max(target, opacity_ - stepAmount);
    }
    return std::abs(opacity_ - target) > 1e-4;
}

design::RGBA ReadingFillState::fill(bool isDark) const noexcept {
    const float alpha = static_cast<float>(opacity_) * design::HighlightTokens::readingFillAlpha;
    return design::Palette::ink.resolve(isDark).withAlpha(alpha);
}

} // namespace search::ui
