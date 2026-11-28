#include "ui/FullScreenController.hpp"

#include <algorithm>

namespace search::ui {

EscapeOutcome FullScreenController::handleEscapeKeyDown(bool isRepeat,
                                                          bool escapeTwicePref,
                                                          Clock::time_point now,
                                                          bool suppressVisualReminder) {
    if (!isAnyFullScreen()) {
        disarmEscape(true);
        return EscapeOutcome::PassThrough;
    }

    if (!escapeTwicePref) {
        if (isRepeat) {
            return EscapeOutcome::Swallow;
        }
        // Single Esc only exits DOM page fullscreen (keeps window F11 fullscreen intact, matching FullScreenEscape.swift:98-112).
        if (!pageFullScreen_ && windowFullScreen_) {
            suppressKeyUp_ = true;
            return EscapeOutcome::Swallow;
        }
        disarmEscape(true);
        suppressKeyUp_ = true;
        return EscapeOutcome::ExitFullScreen;
    }

    // Swallows held repeats while double-Esc is enabled so holding Esc cannot trigger the 2nd press.
    if (isRepeat) {
        suppressKeyUp_ = armed_ || suppressKeyUp_;
        return EscapeOutcome::Swallow;
    }

    if (armed_ && now <= armDeadline_) {
        disarmEscape(false);
        suppressKeyUp_ = true;
        return EscapeOutcome::ExitFullScreen;
    }

    armed_ = true;
    suppressKeyUp_ = true;
    armDeadline_ = now + std::chrono::milliseconds(static_cast<long long>(escapeWithinSeconds * 1000.0));
    if (!suppressVisualReminder) {
        reminderTargetVisible_ = true;
    }
    return EscapeOutcome::Armed;
}

bool FullScreenController::handleEscapeKeyUp() {
    if (suppressKeyUp_) {
        suppressKeyUp_ = false;
        return true;
    }
    return false;
}

void FullScreenController::disarmEscape(bool instant) {
    armed_ = false;
    reminderTargetVisible_ = false;
    if (instant) {
        suppressKeyUp_ = false;
        reminderAlpha_ = 0.0f;
    }
}

void FullScreenController::setPageFullScreen(bool active) {
    if (pageFullScreen_ == active) {
        return;
    }
    pageFullScreen_ = active;
    if (!active && !windowFullScreen_) {
        disarmEscape(true);
    }
}

void FullScreenController::onPointerMove(float yDip,
                                         float stripHeightDip,
                                         bool mouseButtonDown,
                                         Clock::time_point now) {
    if (!windowFullScreen_ || pageFullScreen_ || mouseButtonDown) {
        return;
    }
    if (yDip <= revealEdgeDip) {
        barRevealed_ = true;
        retractPending_ = false;
        revealInset_ = stripHeightDip;
    } else if (barRevealed_ && yDip > retractThresholdDip) {
        if (!retractPending_) {
            retractPending_ = true;
            retractDeadline_ = now + std::chrono::milliseconds(static_cast<long long>(revealGraceSeconds * 1000.0));
        }
    } else if (barRevealed_ && yDip <= retractThresholdDip) {
        retractPending_ = false;
    }
}

bool FullScreenController::tick(double dtSeconds,
                                float stripHeightDip,
                                const motion::MotionPolicy& policy,
                                Clock::time_point now) {
    bool active = false;

    if (armed_ && now > armDeadline_) {
        // Keep suppressKeyUp_ until the physical Esc key-up arrives even under Reduce Motion.
        const bool hadKeyUp = suppressKeyUp_;
        disarmEscape(policy.reduced());
        suppressKeyUp_ = hadKeyUp;
    }

    if (armed_) {
        active = true;
    }

    const float targetAlpha = reminderTargetVisible_ ? 1.0f : 0.0f;
    if (reminderAlpha_ != targetAlpha) {
        if (policy.reduced() || dtSeconds <= 0.0) {
            reminderAlpha_ = targetAlpha;
        } else {
            const double dur = reminderTargetVisible_ ? fadeInSeconds : fadeOutSeconds;
            const float step = static_cast<float>(std::clamp(dtSeconds / dur, 0.0, 1.0));
            if (reminderAlpha_ < targetAlpha) {
                reminderAlpha_ = std::min(targetAlpha, reminderAlpha_ + step);
            } else {
                reminderAlpha_ = std::max(targetAlpha, reminderAlpha_ - step);
            }
        }
        if (reminderAlpha_ != targetAlpha) {
            active = true;
        }
    }

    if (retractPending_) {
        if (now >= retractDeadline_) {
            retractPending_ = false;
            barRevealed_ = false;
            revealInset_ = 0.0f;
        } else {
            active = true;
        }
    } else if (barRevealed_) {
        revealInset_ = stripHeightDip;
    }

    return active;
}

ReminderPillLayout FullScreenController::layoutReminderPill(float clientWidthDip,
                                                              float measuredTextWidthDip,
                                                              float alphaNormalized) noexcept {
    const float pillWidth = measuredTextWidthDip + 2.0f * reminderHorizontalPadDip;
    const float clampedAlpha = std::clamp(alphaNormalized, 0.0f, 1.0f);
    return {
        (clientWidthDip - pillWidth) * 0.5f,
        reminderTopMarginDip,
        pillWidth,
        reminderHeightDip,
        reminderHeightDip * 0.5f,
        clampedAlpha * reminderMaxBgAlpha,
    };
}

#ifdef _WIN32
bool FullScreenController::enterWindowFullScreen(HWND hwnd) {
    if (windowFullScreen_) {
        return true;
    }
    if (!hwnd || !IsWindow(hwnd)) {
        return false;
    }

    savedPlacement_.length = sizeof(WINDOWPLACEMENT);
    hasSavedPlacement_ = GetWindowPlacement(hwnd, &savedPlacement_) != FALSE;
    savedStyle_ = GetWindowLongPtrW(hwnd, GWL_STYLE);

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!mon || !GetMonitorInfoW(mon, &mi)) {
        return false;
    }

    windowFullScreen_ = true;
    barRevealed_ = false;
    retractPending_ = false;
    revealInset_ = 0.0f;

    const LONG_PTR fsStyle = (savedStyle_ & ~WS_OVERLAPPEDWINDOW) | WS_POPUP | WS_VISIBLE;
    SetWindowLongPtrW(hwnd, GWL_STYLE, fsStyle);
    SetWindowPos(hwnd,
                 HWND_TOP,
                 mi.rcMonitor.left,
                 mi.rcMonitor.top,
                 mi.rcMonitor.right - mi.rcMonitor.left,
                 mi.rcMonitor.bottom - mi.rcMonitor.top,
                 SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    return true;
}

bool FullScreenController::exitWindowFullScreen(HWND hwnd) {
    if (!windowFullScreen_) {
        return true;
    }
    windowFullScreen_ = false;
    barRevealed_ = false;
    retractPending_ = false;
    revealInset_ = 0.0f;
    disarmEscape(true);

    if (!hwnd || !IsWindow(hwnd)) {
        return false;
    }

    if (savedStyle_ != 0) {
        SetWindowLongPtrW(hwnd, GWL_STYLE, savedStyle_);
    }
    if (hasSavedPlacement_) {
        SetWindowPlacement(hwnd, &savedPlacement_);
    }
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    return true;
}

bool FullScreenController::toggleWindowFullScreen(HWND hwnd) {
    return windowFullScreen_ ? exitWindowFullScreen(hwnd) : enterWindowFullScreen(hwnd);
}

void FullScreenController::onActivateApp(HWND hwnd, bool activating) const noexcept {
    if (!activating || !isAnyFullScreen() || !hwnd || !IsWindow(hwnd)) {
        return;
    }
    if (IsWindowVisible(hwnd)) {
        SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}
#endif

} // namespace search::ui
