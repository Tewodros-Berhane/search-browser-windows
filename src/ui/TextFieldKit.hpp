#pragma once

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace search::ui::textkit {

std::wstring utf8ToWide(std::string_view u8);
std::string wideToUtf8(std::wstring_view w);
std::string wideCharToUtf8(wchar_t ch);

void copyWideToClipboard(HWND hwnd, std::wstring_view w);
std::wstring readClipboardWide(HWND hwnd);

bool isWordBoundaryChar(wchar_t c) noexcept;
size_t prevWordPos(const std::wstring& s, size_t pos) noexcept;
size_t nextWordPos(const std::wstring& s, size_t pos) noexcept;

void ensureSingleLineLeftFormat(IDWriteFactory* dwrite,
                                IDWriteFactory*& cachedDwrite,
                                Microsoft::WRL::ComPtr<IDWriteTextFormat>& fmt,
                                float& cachedFontSize,
                                float fontSize);

size_t hitTestTextPos(IDWriteFactory* dwrite,
                      IDWriteTextFormat* fmt,
                      const std::wstring& text,
                      const D2D1_RECT_F& textRect,
                      float scrollX,
                      float xDip);

float xForTextPos(IDWriteFactory* dwrite,
                  IDWriteTextFormat* fmt,
                  const std::wstring& text,
                  size_t pos,
                  float fallbackFontSize);

} // namespace search::ui::textkit

namespace search::ui {

/// Reusable single-line Direct2D/DirectWrite text box with caret blinking,
/// click/drag selection, double-click select-all, and Ctrl+A/C/X/V shortcuts.
class InlineTextField {
public:
    static constexpr double kCaretBlinkSec = 0.53;

    void setFocused(bool focused) noexcept;
    bool isFocused() const noexcept { return focused_; }
    void resetBlink() noexcept;
    bool tick(double dtSeconds, bool reducedMotion) noexcept;
    bool needsTick() const noexcept { return focused_; }

    void setTextUtf8(std::string_view u8, bool selectAllFlag);
    std::string textUtf8() const;
    const std::wstring& textW() const noexcept { return textW_; }
    bool empty() const noexcept { return textW_.empty(); }

    void selectAll() noexcept;
    void clearSelection() noexcept { selAnchor_ = caretPos_; }
    size_t caretPos() const noexcept { return caretPos_; }
    size_t selStart() const noexcept { return selAnchor_ < caretPos_ ? selAnchor_ : caretPos_; }
    size_t selEnd() const noexcept { return selAnchor_ > caretPos_ ? selAnchor_ : caretPos_; }
    bool hasSelection() const noexcept { return selStart() < selEnd(); }

    void onLeftDown(float xDip, bool doubleClick);
    bool onMouseMove(float xDip);
    bool onLeftUp() noexcept;
    void clearDrag() noexcept { mouseSelecting_ = false; }
    bool isMouseSelecting() const noexcept { return mouseSelecting_; }

    bool handleKeyDown(HWND hwnd,
                       UINT vk,
                       bool ctrlHeld,
                       bool shiftHeld,
                       size_t maxUtf8Bytes,
                       bool& outTextChanged);
    bool handleChar(wchar_t ch, size_t maxUtf8Bytes = 0);
    bool showContextMenu(HWND hwnd, float xDip, float yDip, float dpiScale, size_t maxUtf8Bytes, bool& outTextChanged);

    void render(ID2D1DeviceContext* ctx,
                IDWriteFactory* dwrite,
                ID2D1SolidColorBrush* brush,
                const D2D1_RECT_F& textRect,
                float fontSize,
                const std::wstring& placeholder,
                const D2D1_COLOR_F& textColor,
                const D2D1_COLOR_F& placeholderColor,
                const D2D1_COLOR_F& selBgColor,
                const D2D1_COLOR_F& caretColor);

private:
    void updateScrollToCaret();

    std::wstring textW_;
    size_t caretPos_ = 0;
    size_t selAnchor_ = 0;
    float scrollX_ = 0.0f;
    double caretPhase_ = 0.0;
    bool caretVisible_ = false;
    bool focused_ = false;
    bool mouseSelecting_ = false;

    D2D1_RECT_F lastTextRect_{};
    IDWriteFactory* cachedDwrite_ = nullptr;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> textFmt_;
    float fontSize_ = 13.0f;
};

} // namespace search::ui
