#pragma once

#include "core/DesignTokens.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

namespace search::ui {

enum class CaptionButton {
    None,
    Minimize,
    Maximize,
    Close,
};

struct CaptionRect {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;

    constexpr float width() const noexcept { return right - left; }
    constexpr float height() const noexcept { return bottom - top; }
    constexpr bool contains(float x, float y) const noexcept {
        return x >= left && x < right && y >= top && y < bottom;
    }
};

struct CaptionLayout {
    CaptionRect minimize;
    CaptionRect maximize;
    CaptionRect close;
    CaptionRect group;
};

/// Custom quiet Windows Minimize / Maximize-Restore / Close caption buttons matching Search's hierarchy
/// (Lights.swift adaptation for Windows + Win11 Snap Layouts hit-testing).
class CaptionButtons {
public:
    static constexpr float buttonWidthDip = 40.0f;
    static constexpr float maxButtonHeightDip = 34.0f;
    static constexpr float cardInsetDip = 6.0f;
    static constexpr float glyphSizeDip = 10.0f;

    static CaptionLayout computeLayout(float clientWidthDip,
                                       float bandHeightDip,
                                       bool asCards) noexcept;

    static CaptionButton hitTest(const CaptionLayout& layout, float xDip, float yDip) noexcept;

    /// Maps CaptionButton to Win32 WM_NCHITTEST return code (HTMINBUTTON / HTMAXBUTTON / HTCLOSE).
    static int toNcHitTest(CaptionButton btn) noexcept;

    /// Returns calm ink color (dimmed to Palette::resting when window is inactive; white on hovered Close).
    static design::RGBA foregroundColor(CaptionButton btn,
                                        bool hovered,
                                        bool isDark,
                                        bool windowActive) noexcept;

    /// Returns subtle pill fill color (transparent at rest, subtle hover, or Windows crimson on Close hover).
    static design::RGBA backgroundColor(CaptionButton btn,
                                        bool hovered,
                                        bool pressed,
                                        bool isDark) noexcept;

    void setHovered(CaptionButton btn) noexcept { hovered_ = btn; }
    CaptionButton hovered() const noexcept { return hovered_; }

    void setPressed(CaptionButton btn) noexcept { pressed_ = btn; }
    CaptionButton pressed() const noexcept { return pressed_; }

#ifdef _WIN32
    /// Dispatches click on caption button (Minimize / Maximize-Restore / Close). Returns true if handled.
    static bool trigger(HWND hwnd, CaptionButton btn) noexcept;
#endif

private:
    CaptionButton hovered_ = CaptionButton::None;
    CaptionButton pressed_ = CaptionButton::None;
};

} // namespace search::ui
