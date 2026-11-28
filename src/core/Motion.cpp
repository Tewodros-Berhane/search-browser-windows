#include "core/Motion.hpp"
#include "core/DesignTokens.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace search::motion {

double shakeOffset(double travel, const MotionPolicy& policy) noexcept {
    if (policy.reduced()) {
        return 0.0;
    }
    return std::sin(travel * std::numbers::pi * 6.0) * 7.0 * (1.0 - travel);
}

void SpringValue::setTarget(double target, const MotionPolicy& policy) noexcept {
    if (std::abs(target - target_) < 1e-6 && settled_) {
        return;
    }
    target_ = target;
    if (policy.reduceMotion || policy.instant) {
        snap(target);
        return;
    }
    if (policy.light) {
        easeStart_ = value_;
        easeElapsed_ = 0.0;
    }
    settled_ = false;
}

void SpringValue::snap(double value) noexcept {
    value_ = value;
    target_ = value;
    velocity_ = 0.0;
    easeElapsed_ = 0.0;
    settled_ = true;
}

bool SpringValue::step(double dt, const MotionPolicy& policy) noexcept {
    if (settled_) {
        return false;
    }
    if (policy.reduceMotion || policy.instant) {
        snap(target_);
        return false;
    }

    dt = std::clamp(dt, 0.0, 0.05);

    if (policy.light) {
        easeElapsed_ += dt;
        const double t = std::clamp(easeElapsed_ / lightEaseDuration, 0.0, 1.0);
        // Cubic ease-out matching SwiftUI `.easeOut(duration: 0.16)`
        const double inv = 1.0 - t;
        const double eased = 1.0 - inv * inv * inv;
        value_ = easeStart_ + (target_ - easeStart_) * eased;
        if (t >= 1.0) {
            snap(target_);
            return false;
        }
        return true;
    }

    // Standard SwiftUI spring conversion:
    // stiffness = (2*pi / response)^2, damping = 4*pi * dampingFraction / response
    const double omega = (2.0 * std::numbers::pi) / std::max(0.05, spec_.response);
    const double stiffness = omega * omega;
    const double damping = 2.0 * spec_.dampingFraction * omega;

    // Semi-implicit Euler sub-steps for stability even at variable refresh rates
    constexpr int subSteps = 4;
    const double h = dt / static_cast<double>(subSteps);
    for (int i = 0; i < subSteps; ++i) {
        const double disp = value_ - target_;
        const double accel = -stiffness * disp - damping * velocity_;
        velocity_ += accel * h;
        value_ += velocity_ * h;
    }

    if (std::abs(value_ - target_) < 0.0005 && std::abs(velocity_) < 0.001) {
        snap(target_);
        return false;
    }
    return true;
}

MotionPolicy querySystemPolicy(bool instantPref, bool lightMotionPref) noexcept {
    MotionPolicy policy;
    policy.instant = instantPref;
#ifdef _WIN32
    BOOL clientAreaAnim = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &clientAreaAnim, 0)) {
        policy.sysReduceMotion = (clientAreaAnim == FALSE);
        policy.reduceMotion = policy.sysReduceMotion || instantPref;
    } else {
        policy.reduceMotion = instantPref;
    }
    if (lightMotionPref) {
        SYSTEM_POWER_STATUS sps{};
        if (GetSystemPowerStatus(&sps)) {
            policy.light = (sps.SystemStatusFlag == 1);
        }
    }
#else
    (void)lightMotionPref;
    policy.reduceMotion = instantPref;
#endif
    return policy;
}

} // namespace search::motion

namespace search::design {

const std::vector<Logomark::Command>& Logomark::commands() {
    static const std::vector<Command> kCommands = [] {
        std::vector<Command> out;
        char current = 0;
        std::vector<float> numbers;
        std::string token;

        auto flush = [&]() {
            if (!token.empty()) {
                char* end = nullptr;
                const float val = std::strtof(token.c_str(), &end);
                if (end != token.c_str()) {
                    numbers.push_back(val);
                }
                token.clear();
            }
        };

        auto isOp = [](char ch) noexcept {
            return ch == 'M' || ch == 'L' || ch == 'H' || ch == 'V' || ch == 'C' || ch == 'Z';
        };

        for (char ch : svgPath) {
            if (isOp(ch)) {
                flush();
                if (current != 0) {
                    out.push_back({current, std::move(numbers)});
                    numbers.clear();
                }
                current = ch;
            } else if (ch == ' ' || ch == ',') {
                flush();
            } else if (ch == '-' && !token.empty()) {
                flush();
                token.push_back('-');
            } else {
                token.push_back(ch);
            }
        }
        flush();
        if (current != 0) {
            out.push_back({current, std::move(numbers)});
        }
        return out;
    }();
    return kCommands;
}

} // namespace search::design
