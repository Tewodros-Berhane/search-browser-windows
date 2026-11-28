#include "ui/CaptionButtons.hpp"

#include <algorithm>

namespace search::ui {

CaptionLayout CaptionButtons::computeLayout(float clientWidthDip,
                                            float bandHeightDip,
                                            bool asCards) noexcept {
    const float h = std::clamp(bandHeightDip, 24.0f, maxButtonHeightDip);
    const float top = asCards ? std::max(0.0f, (bandHeightDip - h) * 0.5f) : 0.0f;
    const float right = std::max(buttonWidthDip * 3.0f, clientWidthDip - (asCards ? cardInsetDip : 0.0f));
    const float bottom = top + h;

    const CaptionRect close{right - buttonWidthDip, top, right, bottom};
    const CaptionRect maximize{close.left - buttonWidthDip, top, close.left, bottom};
    const CaptionRect minimize{maximize.left - buttonWidthDip, top, maximize.left, bottom};
    const CaptionRect group{minimize.left, top, close.right, bottom};
    return {minimize, maximize, close, group};
}

CaptionButton CaptionButtons::hitTest(const CaptionLayout& layout, float xDip, float yDip) noexcept {
    if (layout.close.contains(xDip, yDip)) return CaptionButton::Close;
    if (layout.maximize.contains(xDip, yDip)) return CaptionButton::Maximize;
    if (layout.minimize.contains(xDip, yDip)) return CaptionButton::Minimize;
    return CaptionButton::None;
}

int CaptionButtons::toNcHitTest(CaptionButton btn) noexcept {
#ifdef _WIN32
    switch (btn) {
    case CaptionButton::Minimize: return HTMINBUTTON;
    case CaptionButton::Maximize: return HTMAXBUTTON;
    case CaptionButton::Close: return HTCLOSE;
    case CaptionButton::None: return HTNOWHERE;
    }
    return HTNOWHERE;
#else
    switch (btn) {
    case CaptionButton::Minimize: return 8;
    case CaptionButton::Maximize: return 9;
    case CaptionButton::Close: return 20;
    case CaptionButton::None: return 0;
    }
    return 0;
#endif
}

design::RGBA CaptionButtons::foregroundColor(CaptionButton btn,
                                             bool hovered,
                                             bool isDark,
                                             bool windowActive) noexcept {
    if (btn == CaptionButton::Close && hovered) {
        return {1.0f, 1.0f, 1.0f, 1.0f};
    }
    if (!windowActive) {
        return design::Palette::resting.resolve(isDark);
    }
    return design::Palette::ink.resolve(isDark);
}

design::RGBA CaptionButtons::backgroundColor(CaptionButton btn,
                                             bool hovered,
                                             bool pressed,
                                             bool isDark) noexcept {
    if (!hovered && !pressed) {
        return {0.0f, 0.0f, 0.0f, 0.0f};
    }
    if (btn == CaptionButton::Close) {
        return pressed ? design::RGBA{0.70f, 0.14f, 0.10f, 1.0f}
                       : design::RGBA{0.77f, 0.17f, 0.11f, 1.0f};
    }
    return pressed ? design::Palette::wash.resolve(isDark)
                   : design::Palette::hover.resolve(isDark);
}

#ifdef _WIN32
bool CaptionButtons::trigger(HWND hwnd, CaptionButton btn) noexcept {
    if (!hwnd || !IsWindow(hwnd)) {
        return false;
    }
    switch (btn) {
    case CaptionButton::Minimize:
        SendMessageW(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        return true;
    case CaptionButton::Maximize:
        SendMessageW(hwnd, WM_SYSCOMMAND, IsZoomed(hwnd) ? SC_RESTORE : SC_MAXIMIZE, 0);
        return true;
    case CaptionButton::Close:
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return true;
    case CaptionButton::None:
        return false;
    }
    return false;
}
#endif

} // namespace search::ui
