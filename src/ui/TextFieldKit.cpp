#include "ui/TextFieldKit.hpp"

#include "core/DesignTokens.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>

namespace search::ui::textkit {

std::wstring utf8ToWide(std::string_view u8) {
    if (u8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), w.data(), n);
    return w;
}

std::string wideToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string wideCharToUtf8(wchar_t ch) {
    wchar_t src[2]{ch, 0};
    return wideToUtf8(std::wstring_view(src, 1));
}

void copyWideToClipboard(HWND hwnd, std::wstring_view w) {
    if (!hwnd || !OpenClipboard(hwnd)) return;
    EmptyClipboard();
    const SIZE_T bytes = (w.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void* ptr = GlobalLock(mem)) {
            std::memcpy(ptr, w.data(), w.size() * sizeof(wchar_t));
            static_cast<wchar_t*>(ptr)[w.size()] = L'\0';
            GlobalUnlock(mem);
            SetClipboardData(CF_UNICODETEXT, mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

std::wstring readClipboardWide(HWND hwnd) {
    if (!hwnd || !OpenClipboard(hwnd)) return {};
    std::wstring res;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* ptr = static_cast<const wchar_t*>(GlobalLock(h))) {
            res = ptr;
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return res;
}

bool isWordBoundaryChar(wchar_t c) noexcept {
    return !std::iswalnum(c) && c != L'_';
}

size_t prevWordPos(const std::wstring& s, size_t pos) noexcept {
    if (pos == 0) return 0;
    size_t i = std::min(pos, s.size());
    while (i > 0 && isWordBoundaryChar(s[i - 1])) --i;
    while (i > 0 && !isWordBoundaryChar(s[i - 1])) --i;
    return i;
}

size_t nextWordPos(const std::wstring& s, size_t pos) noexcept {
    const size_t n = s.size();
    size_t i = std::min(pos, n);
    while (i < n && !isWordBoundaryChar(s[i])) ++i;
    while (i < n && isWordBoundaryChar(s[i])) ++i;
    return i;
}

void ensureSingleLineLeftFormat(IDWriteFactory* dwrite,
                                IDWriteFactory*& cachedDwrite,
                                Microsoft::WRL::ComPtr<IDWriteTextFormat>& fmt,
                                float& cachedFontSize,
                                float fontSize) {
    if (!dwrite) return;
    if (cachedDwrite != dwrite || !fmt || std::abs(cachedFontSize - fontSize) > 0.05f) {
        cachedDwrite = dwrite;
        cachedFontSize = fontSize;
        fmt.Reset();
        dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                 fontSize, L"", &fmt);
        if (fmt) {
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
}

size_t hitTestTextPos(IDWriteFactory* dwrite,
                      IDWriteTextFormat* fmt,
                      const std::wstring& text,
                      const D2D1_RECT_F& textRect,
                      float scrollX,
                      float xDip) {
    if (!dwrite || !fmt || text.empty()) return 0;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt,
                                        10000.0f, 40.0f, &layout)) || !layout) {
        return text.size();
    }
    BOOL isTrailing = FALSE;
    BOOL isInside = FALSE;
    DWRITE_HIT_TEST_METRICS htm{};
    const float localX = std::max(0.0f, xDip - textRect.left + scrollX);
    layout->HitTestPoint(localX, 10.0f, &isTrailing, &isInside, &htm);
    return std::min(text.size(), static_cast<size_t>(htm.textPosition + (isTrailing ? 1u : 0u)));
}

float xForTextPos(IDWriteFactory* dwrite,
                  IDWriteTextFormat* fmt,
                  const std::wstring& text,
                  size_t pos,
                  float fallbackFontSize) {
    if (!dwrite || !fmt || text.empty() || pos == 0) return 0.0f;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt,
                                        10000.0f, 40.0f, &layout)) || !layout) {
        return static_cast<float>(pos) * (fallbackFontSize * 0.45f);
    }
    float px = 0.0f;
    float py = 0.0f;
    DWRITE_HIT_TEST_METRICS htm{};
    const UINT32 clamped = static_cast<UINT32>(std::min(pos, text.size()));
    layout->HitTestTextPosition(clamped, FALSE, &px, &py, &htm);
    return px;
}

} // namespace search::ui::textkit

namespace search::ui {

void InlineTextField::setFocused(bool focused) noexcept {
    if (focused_ != focused) {
        focused_ = focused;
        caretPhase_ = 0.0;
        caretVisible_ = focused;
        if (!focused) {
            mouseSelecting_ = false;
        }
    }
}

void InlineTextField::resetBlink() noexcept {
    caretPhase_ = 0.0;
    caretVisible_ = focused_;
}

bool InlineTextField::tick(double dtSeconds, bool reducedMotion) noexcept {
    if (!focused_) {
        caretVisible_ = false;
        return false;
    }
    if (reducedMotion) {
        if (!caretVisible_) {
            caretVisible_ = true;
            return true;
        }
        return false;
    }
    caretPhase_ += dtSeconds;
    if (caretPhase_ >= kCaretBlinkSec) {
        caretPhase_ -= kCaretBlinkSec * std::floor(caretPhase_ / kCaretBlinkSec);
        caretVisible_ = !caretVisible_;
        return true;
    }
    return false;
}

void InlineTextField::setTextUtf8(std::string_view u8, bool selectAllFlag) {
    textW_ = textkit::utf8ToWide(u8);
    caretPos_ = textW_.size();
    selAnchor_ = selectAllFlag ? 0 : textW_.size();
    scrollX_ = 0.0f;
    resetBlink();
}

std::string InlineTextField::textUtf8() const {
    return textkit::wideToUtf8(textW_);
}

void InlineTextField::selectAll() noexcept {
    selAnchor_ = 0;
    caretPos_ = textW_.size();
    scrollX_ = 0.0f;
    resetBlink();
}

void InlineTextField::onLeftDown(float xDip, bool doubleClick) {
    focused_ = true;
    caretPhase_ = 0.0;
    caretVisible_ = true;
    if (doubleClick) {
        selAnchor_ = 0;
        caretPos_ = textW_.size();
        mouseSelecting_ = false;
        scrollX_ = 0.0f;
        return;
    }
    const size_t pos = textkit::hitTestTextPos(cachedDwrite_, textFmt_.Get(), textW_, lastTextRect_, scrollX_, xDip);
    caretPos_ = pos;
    selAnchor_ = pos;
    mouseSelecting_ = true;
}

bool InlineTextField::onMouseMove(float xDip) {
    if (!mouseSelecting_) return false;
    const size_t pos = textkit::hitTestTextPos(cachedDwrite_, textFmt_.Get(), textW_, lastTextRect_, scrollX_, xDip);
    if (pos != caretPos_) {
        caretPos_ = pos;
        caretPhase_ = 0.0;
        caretVisible_ = true;
        return true;
    }
    return false;
}

bool InlineTextField::onLeftUp() noexcept {
    const bool was = mouseSelecting_;
    mouseSelecting_ = false;
    return was;
}

static bool fitsMaxUtf8Bytes(const std::wstring& candidate, size_t maxUtf8Bytes) {
    if (maxUtf8Bytes == 0) return true;
    return textkit::wideToUtf8(candidate).size() <= maxUtf8Bytes;
}

bool InlineTextField::handleKeyDown(HWND hwnd,
                                    UINT vk,
                                    bool ctrlHeld,
                                    bool shiftHeld,
                                    size_t maxUtf8Bytes,
                                    bool& outTextChanged) {
    outTextChanged = false;
    if (!focused_) return false;

    if (ctrlHeld && !shiftHeld && vk == 'A') {
        selectAll();
        return true;
    }
    if (ctrlHeld && !shiftHeld && vk == 'C') {
        if (hasSelection()) {
            textkit::copyWideToClipboard(hwnd, std::wstring_view(textW_).substr(selStart(), selEnd() - selStart()));
        } else if (!textW_.empty()) {
            textkit::copyWideToClipboard(hwnd, textW_);
        }
        return true;
    }
    if (ctrlHeld && !shiftHeld && vk == 'X') {
        if (hasSelection()) {
            textkit::copyWideToClipboard(hwnd, std::wstring_view(textW_).substr(selStart(), selEnd() - selStart()));
            const size_t s = selStart();
            textW_.erase(s, selEnd() - s);
            caretPos_ = s;
            selAnchor_ = s;
            resetBlink();
            outTextChanged = true;
        }
        return true;
    }
    if (ctrlHeld && !shiftHeld && vk == 'V') {
        const std::wstring clip = textkit::readClipboardWide(hwnd);
        if (!clip.empty()) {
            std::wstring clean;
            clean.reserve(clip.size());
            for (wchar_t ch : clip) {
                if (ch != L'\r' && ch != L'\n') clean.push_back(ch);
            }
            if (!clean.empty()) {
                std::wstring next = textW_;
                const size_t s = selStart();
                next.replace(s, selEnd() - s, clean);
                if (fitsMaxUtf8Bytes(next, maxUtf8Bytes)) {
                    textW_ = std::move(next);
                    caretPos_ = s + clean.size();
                    selAnchor_ = caretPos_;
                    resetBlink();
                    outTextChanged = true;
                }
            }
        }
        return true;
    }

    if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_HOME || vk == VK_END) {
        size_t next = caretPos_;
        if (vk == VK_HOME) next = 0;
        else if (vk == VK_END) next = textW_.size();
        else if (vk == VK_LEFT) {
            if (!shiftHeld && hasSelection()) next = selStart();
            else next = ctrlHeld ? textkit::prevWordPos(textW_, caretPos_) : (caretPos_ > 0 ? caretPos_ - 1 : 0);
        } else if (vk == VK_RIGHT) {
            if (!shiftHeld && hasSelection()) next = selEnd();
            else next = ctrlHeld ? textkit::nextWordPos(textW_, caretPos_) : std::min(textW_.size(), caretPos_ + 1);
        }
        caretPos_ = next;
        if (!shiftHeld) selAnchor_ = next;
        resetBlink();
        return true;
    }

    if (vk == VK_BACK) {
        if (hasSelection()) {
            const size_t s = selStart();
            textW_.erase(s, selEnd() - s);
            caretPos_ = s;
            selAnchor_ = s;
            outTextChanged = true;
        } else if (caretPos_ > 0) {
            const size_t from = ctrlHeld ? textkit::prevWordPos(textW_, caretPos_) : (caretPos_ - 1);
            textW_.erase(from, caretPos_ - from);
            caretPos_ = from;
            selAnchor_ = from;
            outTextChanged = true;
        }
        resetBlink();
        return true;
    }

    if (vk == VK_DELETE) {
        if (hasSelection()) {
            const size_t s = selStart();
            textW_.erase(s, selEnd() - s);
            caretPos_ = s;
            selAnchor_ = s;
            outTextChanged = true;
        } else if (caretPos_ < textW_.size()) {
            const size_t to = ctrlHeld ? textkit::nextWordPos(textW_, caretPos_) : (caretPos_ + 1);
            textW_.erase(caretPos_, to - caretPos_);
            selAnchor_ = caretPos_;
            outTextChanged = true;
        }
        resetBlink();
        return true;
    }

    return false;
}

bool InlineTextField::handleChar(wchar_t ch, size_t maxUtf8Bytes) {
    if (ch < 0x20 || ch == 0x7F) return false;
    std::wstring next = textW_;
    const size_t s = selStart();
    next.replace(s, selEnd() - s, 1, ch);
    if (!fitsMaxUtf8Bytes(next, maxUtf8Bytes)) return true;
    textW_ = std::move(next);
    caretPos_ = s + 1;
    selAnchor_ = caretPos_;
    focused_ = true;
    resetBlink();
    return true;
}

bool InlineTextField::showContextMenu(HWND hwnd,
                                      float xDip,
                                      float yDip,
                                      float dpiScale,
                                      size_t maxUtf8Bytes,
                                      bool& outTextChanged) {
    outTextChanged = false;
    if (!hwnd) return false;
    focused_ = true;
    resetBlink();

    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (hasSelection() ? 0 : MF_GRAYED), 1, L"Cut");
    AppendMenuW(menu, MF_STRING | (!textW_.empty() ? 0 : MF_GRAYED), 2, L"Copy");
    const bool hasClip = !textkit::readClipboardWide(hwnd).empty();
    AppendMenuW(menu, MF_STRING | (hasClip ? 0 : MF_GRAYED), 3, L"Paste");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (!textW_.empty() ? 0 : MF_GRAYED), 4, L"Select All");

    POINT pt{static_cast<LONG>(std::lround(xDip * dpiScale)),
             static_cast<LONG>(std::lround(yDip * dpiScale))};
    ClientToScreen(hwnd, &pt);
    const UINT cmd = static_cast<UINT>(
        TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, hwnd, nullptr));
    DestroyMenu(menu);

    bool dummyChanged = false;
    if (cmd == 1) handleKeyDown(hwnd, 'X', true, false, maxUtf8Bytes, outTextChanged);
    else if (cmd == 2) handleKeyDown(hwnd, 'C', true, false, maxUtf8Bytes, dummyChanged);
    else if (cmd == 3) handleKeyDown(hwnd, 'V', true, false, maxUtf8Bytes, outTextChanged);
    else if (cmd == 4) selectAll();
    return true;
}

void InlineTextField::updateScrollToCaret() {
    const float boxW = std::max(20.0f, lastTextRect_.right - lastTextRect_.left);
    const float caretX = textkit::xForTextPos(cachedDwrite_, textFmt_.Get(), textW_, caretPos_, fontSize_);
    if (caretX - scrollX_ > boxW - 4.0f) {
        scrollX_ = std::max(0.0f, caretX - (boxW - 4.0f));
    } else if (caretX - scrollX_ < 0.0f) {
        scrollX_ = std::max(0.0f, caretX);
    }
    if (scrollX_ > 0.0f) {
        const float endX = textkit::xForTextPos(cachedDwrite_, textFmt_.Get(), textW_, textW_.size(), fontSize_);
        if (endX <= boxW) scrollX_ = 0.0f;
    }
}

void InlineTextField::render(ID2D1DeviceContext* ctx,
                             IDWriteFactory* dwrite,
                             ID2D1SolidColorBrush* brush,
                             const D2D1_RECT_F& textRect,
                             float fontSize,
                             const std::wstring& placeholder,
                             const D2D1_COLOR_F& textColor,
                             const D2D1_COLOR_F& placeholderColor,
                             const D2D1_COLOR_F& selBgColor,
                             const D2D1_COLOR_F& caretColor) {
    lastTextRect_ = textRect;
    if (!ctx || !dwrite || !brush) return;
    textkit::ensureSingleLineLeftFormat(dwrite, cachedDwrite_, textFmt_, fontSize_, fontSize);

    ctx->PushAxisAlignedClip(textRect, D2D1_ANTIALIAS_MODE_ALIASED);
    if (textW_.empty()) {
        if (textFmt_ && !placeholder.empty()) {
            brush->SetColor(placeholderColor);
            ctx->DrawText(placeholder.c_str(), static_cast<UINT32>(placeholder.size()), textFmt_.Get(),
                          textRect, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    } else if (textFmt_) {
        if (selStart() == 0 && selEnd() == textW_.size()) {
            scrollX_ = 0.0f;
        } else {
            updateScrollToCaret();
        }
        if (hasSelection()) {
            const float x1 = textRect.left - scrollX_ +
                             textkit::xForTextPos(cachedDwrite_, textFmt_.Get(), textW_, selStart(), fontSize_);
            const float x2 = textRect.left - scrollX_ +
                             textkit::xForTextPos(cachedDwrite_, textFmt_.Get(), textW_, selEnd(), fontSize_);
            const D2D1_RECT_F selR = D2D1::RectF(x1, textRect.top + 3.0f, x2, textRect.bottom - 3.0f);
            brush->SetColor(selBgColor);
            ctx->FillRoundedRectangle(D2D1::RoundedRect(selR, 3.0f, 3.0f), brush);
        }
        const D2D1_RECT_F drawR = D2D1::RectF(
            textRect.left - scrollX_, textRect.top,
            textRect.left - scrollX_ + 10000.0f, textRect.bottom);
        brush->SetColor(textColor);
        ctx->DrawText(textW_.c_str(), static_cast<UINT32>(textW_.size()), textFmt_.Get(), drawR, brush);
    }

    if (focused_ && caretVisible_ && !hasSelection()) {
        const float cx = design::pixelSnapF(
            textRect.left - scrollX_ +
                textkit::xForTextPos(cachedDwrite_, textFmt_.Get(), textW_, caretPos_, fontSize_),
            1.0f);
        brush->SetColor(caretColor);
        ctx->DrawLine(D2D1::Point2F(cx, textRect.top + 6.0f),
                      D2D1::Point2F(cx, textRect.bottom - 6.0f),
                      brush, 1.5f);
    }
    ctx->PopAxisAlignedClip();
}

} // namespace search::ui
