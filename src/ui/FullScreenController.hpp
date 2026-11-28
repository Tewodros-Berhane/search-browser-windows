#pragma once

#include "core/Motion.hpp"

#include <chrono>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#endif

namespace search::ui {

enum class EscapeOutcome {
    PassThrough,     // Not in fullscreen
    Armed,           // First Esc in double-Esc mode: swallowed & reminder shown
    Swallow,         // Key auto-repeat or key-up suppressed
    ExitFullScreen,  // Confirmed Esc exit (immediate or 2nd press within 2s)
};

struct ReminderPillLayout {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float cornerRadius = 0.0f;
    float bgAlpha = 0.0f;
};

/// Manages F11 borderless fullscreen, HTML5 DOM fullscreen state, 2s double-Esc guard,
/// reminder pill fade animation, and top-edge reveal inset (FullScreen*.swift parity).
class FullScreenController {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr double escapeWithinSeconds = 2.0;
    static constexpr double fadeInSeconds = 0.15;
    static constexpr double fadeOutSeconds = 0.20;
    static constexpr float reminderTopMarginDip = 44.0f;
    static constexpr float reminderHeightDip = 36.0f;
    static constexpr float reminderHorizontalPadDip = 18.0f;
    static constexpr float reminderMaxBgAlpha = 0.72f;
    static constexpr float revealEdgeDip = 6.0f;
    static constexpr float retractThresholdDip = 54.0f;
    static constexpr double revealGraceSeconds = 0.065;
    static constexpr std::string_view reminderText = "Press Esc again to exit full screen";

    bool isWindowFullScreen() const noexcept { return windowFullScreen_; }
    bool isPageFullScreen() const noexcept { return pageFullScreen_; }
    bool isAnyFullScreen() const noexcept { return windowFullScreen_ || pageFullScreen_; }

    /// Effective top reveal inset in DIPs (0 when hidden; stripHeight when pointer reveals top bar).
    float revealInset() const noexcept { return revealInset_; }
    bool isBarRevealed() const noexcept { return barRevealed_; }

    /// Double-Esc guard state.
    bool isEscapeArmed() const noexcept { return armed_; }
    float reminderAlpha() const noexcept { return reminderAlpha_; }
    bool needsTick() const noexcept { return armed_ || retractPending_ || reminderAlpha_ > 0.0f || reminderTargetVisible_; }

    /// Handles WM_KEYDOWN / Escape press through the 2-second double-Esc state machine.
    EscapeOutcome handleEscapeKeyDown(bool isRepeat,
                                      bool escapeTwicePref,
                                      Clock::time_point now = Clock::now(),
                                      bool suppressVisualReminder = false);

    /// Handles WM_KEYUP / Escape release; returns true if the release should be swallowed.
    bool handleEscapeKeyUp();

    /// Disarms the double-Esc guard and begins fading out the reminder pill.
    void disarmEscape(bool instant = false);

    /// Updates page-level HTML5 DOM fullscreen state (WebView2 ContainsFullScreenElementChanged).
    void setPageFullScreen(bool active);

    /// Tracks top-edge hover in window fullscreen (`F11`) to compute `revealInset()`.
    void onPointerMove(float yDip,
                       float stripHeightDip,
                       bool mouseButtonDown,
                       Clock::time_point now = Clock::now());

    /// Advances escape expiry, reminder pill fade animation, and reveal retract grace timer.
    /// Returns true if an animation or timer is still active.
    bool tick(double dtSeconds,
              float stripHeightDip,
              const motion::MotionPolicy& policy = {},
              Clock::time_point now = Clock::now());

    /// Computes centered reminder pill rect at `44 DIP` below top of client area.
    static ReminderPillLayout layoutReminderPill(float clientWidthDip,
                                                   float measuredTextWidthDip,
                                                   float alphaNormalized) noexcept;

#ifdef _WIN32
    /// Enters/exits borderless monitor fullscreen cleanly, saving & restoring WINDOWPLACEMENT + styles.
    bool enterWindowFullScreen(HWND hwnd);
    bool exitWindowFullScreen(HWND hwnd);
    bool toggleWindowFullScreen(HWND hwnd);

    /// Ensures fullscreen window stays raised on app activation (FullScreenReturn.swift parity).
    void onActivateApp(HWND hwnd, bool activating) const noexcept;
#endif

private:
    bool windowFullScreen_ = false;
    bool pageFullScreen_ = false;

    bool armed_ = false;
    bool suppressKeyUp_ = false;
    bool reminderTargetVisible_ = false;
    float reminderAlpha_ = 0.0f;
    Clock::time_point armDeadline_{};

    bool barRevealed_ = false;
    float revealInset_ = 0.0f;
    bool retractPending_ = false;
    Clock::time_point retractDeadline_{};

#ifdef _WIN32
    bool hasSavedPlacement_ = false;
    WINDOWPLACEMENT savedPlacement_{sizeof(WINDOWPLACEMENT)};
    LONG_PTR savedStyle_ = 0;
#endif
};

} // namespace search::ui
