#pragma once

#include <optional>

namespace search::motion {

/// Mirrors SwiftUI's `.spring(response:, dampingFraction:)` used in Design.swift (`Motion`).
struct SpringSpec {
    double response = 0.34;
    double dampingFraction = 0.82;
};

/// Canonical springs and timing tokens for the whole UI (Design.swift: Motion parity).
inline constexpr SpringSpec glideSpec{0.34, 0.82};
inline constexpr SpringSpec settleSpec{0.30, 0.86};
inline constexpr SpringSpec foldOutSpec{0.14, 0.86};
inline constexpr SpringSpec foldInSpec{0.13, 1.0};
inline constexpr double lightEaseDuration = 0.16;
inline constexpr double quickEaseDuration = 0.14;
inline constexpr double givePressScale = 0.97;
inline constexpr double slideOutDuration = 0.26;
inline constexpr double slideInDuration = 0.22;
inline constexpr double fadeDuration = 0.20;

inline constexpr SpringSpec foldSpec(bool out) noexcept { return out ? foldOutSpec : foldInSpec; }

struct MotionPolicy {
    bool reduceMotion = false;    // OS accessibility or Search "Reduce animations"
    bool instant = false;         // Search's own `motion.instant`
    bool light = false;           // Low-power / Battery Saver short ease-out
    bool sysReduceMotion = false; // OS accessibility setting alone (without instant)

    constexpr bool reduced() const noexcept { return instant || reduceMotion; }
};

enum class CurveKind { Instant, EaseOut, EaseIn, Spring };

struct AnimationChoice {
    CurveKind kind = CurveKind::Spring;
    double duration = 0.0;
    SpringSpec spring{};
};

inline constexpr std::optional<double> slideDuration(bool out, bool slidesPref) noexcept {
    if (!slidesPref) {
        return std::nullopt;
    }
    return out ? slideOutDuration : slideInDuration;
}

inline constexpr bool fadesColumn(bool slidesPref, const MotionPolicy& policy) noexcept {
    return !policy.instant && slidesPref && (policy.sysReduceMotion || policy.reduceMotion);
}

inline constexpr double columnAwayDuration(bool slidesPref, const MotionPolicy& policy) noexcept {
    if (policy.reduced()) {
        return 0.0;
    }
    if (fadesColumn(slidesPref, policy)) {
        return fadeDuration;
    }
    if (const auto s = slideDuration(false, slidesPref); s.has_value()) {
        return *s;
    }
    return fadeDuration;
}

inline constexpr AnimationChoice foldingAnimation(bool out, bool slidesPref, const MotionPolicy& policy) noexcept {
    if (policy.reduced()) {
        return {CurveKind::Instant, 0.0, {}};
    }
    if (const auto s = slideDuration(out, slidesPref); s.has_value()) {
        return {out ? CurveKind::EaseOut : CurveKind::EaseIn, *s, {}};
    }
    return {CurveKind::Spring, 0.0, foldSpec(out)};
}

/// Invalid-address horizontal shiver amplitude (Design.swift: Shake parity).
double shakeOffset(double travel, const MotionPolicy& policy = {}) noexcept;

/// Stateful critically/under-damped spring integrator for smooth 60/120Hz DirectComposition ticks.
class SpringValue {
public:
    explicit SpringValue(double initial = 0.0, SpringSpec spec = glideSpec) noexcept
        : value_(initial), target_(initial), spec_(spec) {}

    void setTarget(double target, const MotionPolicy& policy = {}) noexcept;
    void snap(double value) noexcept;

    /// Advances simulation by `dt` seconds. Returns true while still animating.
    bool step(double dt, const MotionPolicy& policy = {}) noexcept;

    double value() const noexcept { return value_; }
    double target() const noexcept { return target_; }
    double velocity() const noexcept { return velocity_; }
    bool isSettled() const noexcept { return settled_; }

private:
    double value_ = 0.0;
    double target_ = 0.0;
    double velocity_ = 0.0;
    double easeElapsed_ = 0.0;
    double easeStart_ = 0.0;
    SpringSpec spec_;
    bool settled_ = true;
};

/// Queries Windows accessibility (`SPI_GETCLIENTAREAANIMATION`) and Battery Saver state.
MotionPolicy querySystemPolicy(bool instantPref, bool lightMotionPref) noexcept;

} // namespace search::motion
