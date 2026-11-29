#include "ui/OmniboxOverlay.hpp"

#include "core/Address.hpp"
#include "core/DesignTokens.hpp"
#include "core/Fuzzy.hpp"

#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>

namespace search::ui {

namespace {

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

D2D1_COLOR_F toD2D(const design::RGBA& c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

bool pointInRect(float x, float y, const D2D1_RECT_F& r) noexcept {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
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

std::optional<std::string> clipboardHttpUrlUtf8(HWND hwnd) {
    const std::string raw = core::Fuzzy::trimWhitespace(wideToUtf8(readClipboardWide(hwnd)));
    if (raw.empty() || raw.find('\n') != std::string::npos || raw.find('\r') != std::string::npos) {
        return std::nullopt;
    }
    if (const auto u = core::Address::url(raw); u && (u->starts_with("http://") || u->starts_with("https://"))) {
        return *u;
    }
    return std::nullopt;
}

bool isWordBoundaryChar(wchar_t c) noexcept {
    return !std::iswalnum(c) && c != L'_';
}

size_t prevWordPos(const std::wstring& s, size_t pos) noexcept {
    if (pos == 0) return 0;
    size_t i = pos;
    while (i > 0 && isWordBoundaryChar(s[i - 1])) --i;
    while (i > 0 && !isWordBoundaryChar(s[i - 1])) --i;
    return i;
}

size_t nextWordPos(const std::wstring& s, size_t pos) noexcept {
    const size_t n = s.size();
    size_t i = pos;
    while (i < n && !isWordBoundaryChar(s[i])) ++i;
    while (i < n && isWordBoundaryChar(s[i])) ++i;
    return i;
}

} // namespace

OmniboxLayout OmniboxOverlay::computeLayout(const D2D1_RECT_F& stageDip,
                                            const D2D1_RECT_F& windowDip,
                                            const std::optional<D2D1_RECT_F>& inlineAnchorDip,
                                            const engine::OmniboxController& ctrl,
                                            const core::Preferences& prefs,
                                            bool homeThemed,
                                            float shakeOffsetDip) {
    OmniboxLayout out;
    if (!ctrl.isShowing()) return out;

    out.visible = true;
    const bool compactInline = ctrl.isInlineEdit() && inlineAnchorDip.has_value();
    out.overlay = ctrl.isOverlay() && !compactInline;
    out.stageRect = stageDip;

    const bool onWindow = prefs.fieldOnWindow() && ctrl.isOverlay() && !compactInline;
    const D2D1_RECT_F container = onWindow ? windowDip : stageDip;
    out.scrimRect = container;

    const float contW = std::max(0.0f, container.right - container.left);
    const float contH = std::max(0.0f, container.bottom - container.top);
    const float width = compactInline
        ? std::max(140.0f, inlineAnchorDip->right - inlineAnchorDip->left)
        : std::min(fieldMaxWidth, std::max(0.0f, contW - 28.0f));
    const float left = (compactInline ? inlineAnchorDip->left : (container.left + (contW - width) * 0.5f)) + shakeOffsetDip;

    float top = 0.0f;
    float pillH = fieldHeight;
    if (compactInline) {
        top = inlineAnchorDip->top;
        pillH = inlineAnchorDip->bottom - inlineAnchorDip->top;
    } else if (ctrl.mode() == engine::OmniboxController::FieldMode::Blank && !ctrl.isOverlay()) {
        top = stageDip.top + std::max(16.0f, contH * 0.5f - 30.0f - fieldHeight * 0.5f);
        out.showBreath = !homeThemed;
    } else if (onWindow) {
        top = windowDip.top + contH * 0.24f;
    } else {
        top = stageDip.top + std::max(16.0f, (contH - 60.0f) * 0.5f - fieldHeight * 0.5f);
    }

    out.pillRect = D2D1::RectF(left, top, left + width, top + pillH);

    const float padX = compactInline ? 10.0f : fieldPadX;
    float editLeft = out.pillRect.left + padX;
    if (ctrl.siteChip()) {
        const float chipW = std::min(160.0f, 8.0f + iconSize + 6.0f +
                                             static_cast<float>(ctrl.siteChip()->name.size()) * 7.5f + 8.0f);
        const float cy = (out.pillRect.top + out.pillRect.bottom) * 0.5f;
        out.chipRect = D2D1::RectF(editLeft, cy - chipHeight * 0.5f, editLeft + chipW, cy + chipHeight * 0.5f);
        editLeft = out.chipRect.right + 8.0f;
    }
    const float editRight = std::max(editLeft + 20.0f, out.pillRect.right - padX);
    const float textH = compactInline ? 18.0f : 22.0f;
    const float cy = (out.pillRect.top + out.pillRect.bottom) * 0.5f;
    out.editRect = D2D1::RectF(editLeft, cy - textH * 0.5f, editRight, cy + textH * 0.5f);

    const auto& offers = ctrl.offers();
    out.hasSiteOffer = ctrl.siteOffer().has_value();
    const bool hasNote = offers.empty() && !ctrl.switcherNote().empty();
    const size_t totalRows = (out.hasSiteOffer ? 1 : 0) + (hasNote ? 1 : offers.size());
    if (totalRows > 0) {
        const float listGap = compactInline ? 4.0f : listOffsetY;
        const float maxBottom = windowDip.bottom - 12.0f;
        const float listTop = out.pillRect.bottom + listGap;
        const float availH = std::max(rowHeight + 2.0f * listInnerPad, maxBottom - listTop);
        const size_t maxVisibleRows = static_cast<size_t>(std::max(1.0f, (availH - 2.0f * listInnerPad) / rowHeight));
        const float listW = compactInline ? std::max(width, 280.0f) : width;

        float ry = listTop + listInnerPad;
        size_t placed = 0;
        if (out.hasSiteOffer && placed < maxVisibleRows) {
            out.siteOfferRect = D2D1::RectF(left + listInnerPad, ry, left + listW - listInnerPad, ry + rowHeight);
            ry += rowHeight;
            ++placed;
        }
        if (hasNote && placed < maxVisibleRows) {
            ry += rowHeight;
            ++placed;
        } else {
            for (size_t i = 0; i < offers.size() && placed < maxVisibleRows; ++i) {
                D2D1_RECT_F rr = D2D1::RectF(left + listInnerPad, ry, left + listW - listInnerPad, ry + rowHeight);
                out.rows.push_back(OmniboxRowLayout{i, rr});
                ry += rowHeight;
                ++placed;
            }
        }
        out.listRect = D2D1::RectF(left, listTop, left + listW, ry + listInnerPad);
    }
    return out;
}

void OmniboxOverlay::ensureTextFormat(IDWriteFactory* dwrite, float fontSize) {
    if (!dwrite) return;
    if (cachedDwrite_ != dwrite || !textFmt_ || std::abs(fontSize_ - fontSize) > 0.05f) {
        cachedDwrite_ = dwrite;
        fontSize_ = fontSize;
        textFmt_.Reset();
        dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                 fontSize_, L"", &textFmt_);
        if (textFmt_) {
            textFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            textFmt_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
}

void OmniboxOverlay::setFocused(bool focused) noexcept {
    if (focused_ != focused) {
        focused_ = focused;
        caretPhase_ = 0.0;
        caretVisible_ = focused;
    }
}

void OmniboxOverlay::syncFromController(const engine::OmniboxController& ctrl, bool selectAllFlag) {
    const std::string disp = ctrl.displayText();
    editW_ = utf8ToWide(disp);
    lastSyncedDisplay_ = disp;
    if (selectAllFlag) {
        selAnchor_ = 0;
        caretPos_ = editW_.size();
    } else {
        selAnchor_ = editW_.size();
        caretPos_ = editW_.size();
    }
    caretPhase_ = 0.0;
    caretVisible_ = true;
    scrollX_ = 0.0f;
}

void OmniboxOverlay::selectAll(const engine::OmniboxController& ctrl) {
    (void)ctrl;
    selAnchor_ = 0;
    caretPos_ = editW_.size();
}

size_t OmniboxOverlay::hitTestTextPos(float xDip, const std::wstring& text) const {
    if (!cachedDwrite_ || !textFmt_ || text.empty()) return 0;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(cachedDwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), textFmt_.Get(),
                                               10000.0f, 40.0f, &layout)) || !layout) {
        return text.size();
    }
    BOOL isTrailing = FALSE;
    BOOL isInside = FALSE;
    DWRITE_HIT_TEST_METRICS htm{};
    const float localX = std::max(0.0f, xDip - lastLayout_.editRect.left + scrollX_);
    layout->HitTestPoint(localX, 10.0f, &isTrailing, &isInside, &htm);
    return std::min(text.size(), static_cast<size_t>(htm.textPosition + (isTrailing ? 1u : 0u)));
}

float OmniboxOverlay::xForTextPos(size_t pos, const std::wstring& text) const {
    if (!cachedDwrite_ || !textFmt_ || text.empty() || pos == 0) return 0.0f;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(cachedDwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), textFmt_.Get(),
                                               10000.0f, 40.0f, &layout)) || !layout) {
        return static_cast<float>(pos) * (fontSize_ * 0.45f);
    }
    float px = 0.0f, py = 0.0f;
    DWRITE_HIT_TEST_METRICS htm{};
    const UINT32 clamped = static_cast<UINT32>(std::min(pos, text.size()));
    layout->HitTestTextPosition(clamped, FALSE, &px, &py, &htm);
    return px;
}

void OmniboxOverlay::updateScrollToCaret(const std::wstring& fullText) {
    const float boxW = std::max(20.0f, lastLayout_.editRect.right - lastLayout_.editRect.left);
    const float caretX = xForTextPos(caretPos_, fullText);
    if (caretX - scrollX_ > boxW - 4.0f) {
        scrollX_ = std::max(0.0f, caretX - (boxW - 4.0f));
    } else if (caretX - scrollX_ < 0.0f) {
        scrollX_ = std::max(0.0f, caretX);
    }
    if (scrollX_ > 0.0f) {
        const float endX = xForTextPos(fullText.size(), fullText);
        if (endX <= boxW) scrollX_ = 0.0f;
    }
}

void OmniboxOverlay::tick(double dtSeconds,
                          const motion::MotionPolicy& policy,
                          const engine::OmniboxController& ctrl) {
    if (ctrl.refusals() != seenRefusals_) {
        seenRefusals_ = ctrl.refusals();
        if (!policy.reduced()) {
            shaking_ = true;
            shakeElapsed_ = 0.0;
        }
    }
    if (shaking_) {
        shakeElapsed_ += dtSeconds;
        if (shakeElapsed_ >= shakeDurationSec) {
            shaking_ = false;
            shakeElapsed_ = 0.0;
        }
    }
    if (ctrl.isShowing() && ctrl.mode() == engine::OmniboxController::FieldMode::Blank && !ctrl.isOverlay()) {
        breathPhase_ += dtSeconds / breathDurationSec;
        if (breathPhase_ >= 1.0) breathPhase_ -= std::floor(breathPhase_);
    }
    if (ctrl.isShowing() && focused_) {
        caretPhase_ += dtSeconds;
        if (caretPhase_ >= caretBlinkSec) {
            caretPhase_ -= caretBlinkSec * std::floor(caretPhase_ / caretBlinkSec);
            caretVisible_ = !caretVisible_;
        }
    } else {
        caretVisible_ = false;
    }
}

bool OmniboxOverlay::needsTick(const engine::OmniboxController& ctrl) const noexcept {
    if (!ctrl.isShowing()) return false;
    if (shaking_ || focused_) return true;
    return ctrl.mode() == engine::OmniboxController::FieldMode::Blank && !ctrl.isOverlay();
}

ID2D1Bitmap* OmniboxOverlay::bitmapForIcon(ID2D1DeviceContext* ctx,
                                           const engine::DecodedIcon& icon,
                                           const std::string& key) {
    if (!ctx || icon.bgraPremul.empty()) return nullptr;
    if (cachedCtx_ != ctx) {
        faviconCache_.clear();
        cachedCtx_ = ctx;
    }
    if (const auto it = faviconCache_.find(key); it != faviconCache_.end()) return it->second.Get();
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(ctx->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(icon.width), static_cast<UINT32>(icon.height)),
                                 icon.bgraPremul.data(), static_cast<UINT32>(icon.width * 4), props, &bmp))) {
        return nullptr;
    }
    if (faviconCache_.size() > 128) faviconCache_.clear();
    ID2D1Bitmap* raw = bmp.Get();
    faviconCache_.emplace(key, std::move(bmp));
    return raw;
}

void OmniboxOverlay::render(ID2D1DeviceContext* ctx,
                            IDWriteFactory* dwrite,
                            const D2D1_RECT_F& stageDip,
                            const D2D1_RECT_F& windowDip,
                            const std::optional<D2D1_RECT_F>& inlineAnchorDip,
                            const engine::OmniboxController& ctrl,
                            const core::Preferences& prefs,
                            const engine::FaviconStore* favicons,
                            bool isDark,
                            bool homeThemed) {
    if (!ctx || !dwrite) return;
    listOnlyMode_ = ctrl.isInlineEdit() && inlineAnchorDip.has_value();

    // Re-sync displayed text when external navigation / mode switch / walk changed it
    const std::string ctrlDisp = ctrl.displayText();
    if (ctrlDisp != lastSyncedDisplay_) {
        editW_ = utf8ToWide(ctrlDisp);
        lastSyncedDisplay_ = ctrlDisp;
        caretPos_ = editW_.size();
        selAnchor_ = ctrl.picked() ? utf8ToWide(ctrl.typed()).size() : editW_.size();
        if (selAnchor_ > editW_.size()) selAnchor_ = editW_.size();
        scrollX_ = 0.0f;
    }

    float shakeOffset = 0.0f;
    if (shaking_) {
        const float travel = static_cast<float>(shakeElapsed_ / shakeDurationSec);
        constexpr float kPi = 3.14159265f;
        shakeOffset = std::sin(travel * kPi * 6.0f) * 7.0f * (1.0f - travel);
    }

    lastLayout_ = computeLayout(stageDip, windowDip, inlineAnchorDip, ctrl, prefs, homeThemed, shakeOffset);
    if (!lastLayout_.visible) return;

    const float activeFontPt = listOnlyMode_ ? 12.0f : 15.5f;
    ensureTextFormat(dwrite, activeFontPt);

    const design::RGBA ground = design::Palette::ground.resolve(isDark);
    const design::RGBA ink = design::Palette::ink.resolve(isDark);
    const design::RGBA muted = design::Palette::muted.resolve(isDark);
    const design::RGBA hairline = design::Palette::hairline.resolve(isDark);
    const design::RGBA wash = design::Palette::wash.resolve(isDark);
    const design::RGBA hover = design::Palette::hover.resolve(isDark);

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    ctx->CreateSolidColorBrush(toD2D(ink), &brush);
    if (!brush) return;

    // 1. Backdrop scrim
    if (lastLayout_.overlay) {
        const float alpha = prefs.fieldHidesPage() ? 1.0f : 0.74f;
        brush->SetColor(toD2D(ground.withAlpha(alpha)));
        ctx->FillRectangle(lastLayout_.scrimRect, brush.Get());
    }

    // 2. Breath pulse aura behind Blank field (`Omnibox.swift:440-513`)
    if (lastLayout_.showBreath) {
        const float wave = 0.5f - 0.5f * std::cos(static_cast<float>(breathPhase_ * 2.0 * 3.14159265));
        const float pad = 4.0f + 10.0f * wave;
        const float alpha = 0.03f + 0.04f * wave;
        const D2D1_RECT_F glowRect = D2D1::RectF(
            lastLayout_.pillRect.left - pad,
            lastLayout_.pillRect.top - pad * 0.6f,
            lastLayout_.pillRect.right + pad,
            lastLayout_.pillRect.bottom + pad * 0.8f);
        brush->SetColor(toD2D(ink.withAlpha(alpha)));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(glowRect, 26.0f, 26.0f), brush.Get());
    }

    // 3. Pill surface + border
    const float pillR = listOnlyMode_ ? 9.0f : fieldRadius;
    if (!listOnlyMode_) {
        const D2D1_RECT_F shRect = D2D1::RectF(lastLayout_.pillRect.left, lastLayout_.pillRect.top + 4.0f,
                                                lastLayout_.pillRect.right, lastLayout_.pillRect.bottom + 8.0f);
        brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.06f));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(shRect, pillR + 2.0f, pillR + 2.0f), brush.Get());
    }

    const D2D1_ROUNDED_RECT pillRR = D2D1::RoundedRect(lastLayout_.pillRect, pillR, pillR);
    brush->SetColor(toD2D(ground));
    ctx->FillRoundedRectangle(pillRR, brush.Get());
    brush->SetColor(shaking_ ? D2D1::ColorF(0.85f, 0.15f, 0.15f, 0.35f) : toD2D(hairline));
    ctx->DrawRoundedRectangle(pillRR, brush.Get(), 1.0f);

    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt13;
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             13.0f, L"", &fmt13);
    if (fmt13) {
        fmt13->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt13->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        Microsoft::WRL::ComPtr<IDWriteInlineObject> el13;
        dwrite->CreateEllipsisTrimmingSign(fmt13.Get(), &el13);
        DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        fmt13->SetTrimming(&tr, el13.Get());
    }
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt12;
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             12.0f, L"", &fmt12);
    if (fmt12) {
        fmt12->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt12->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        Microsoft::WRL::ComPtr<IDWriteInlineObject> el12;
        dwrite->CreateEllipsisTrimmingSign(fmt12.Get(), &el12);
        DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        fmt12->SetTrimming(&tr, el12.Get());
    }

    // 4. Optional SiteChip pill
    if (ctrl.siteChip()) {
        brush->SetColor(toD2D(wash));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(lastLayout_.chipRect, chipRadius, chipRadius), brush.Get());
        if (fmt13) {
            const std::wstring nameW = utf8ToWide(ctrl.siteChip()->name);
            brush->SetColor(toD2D(ink));
            ctx->DrawText(nameW.c_str(), static_cast<UINT32>(nameW.size()), fmt13.Get(),
                          D2D1::RectF(lastLayout_.chipRect.left + 8.0f, lastLayout_.chipRect.top,
                                      lastLayout_.chipRect.right - 8.0f, lastLayout_.chipRect.bottom),
                          brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    // 5. DirectWrite Editable Text + Selection / Completion Tail + Blinking Caret
    ctx->PushAxisAlignedClip(lastLayout_.editRect, D2D1_ANTIALIAS_MODE_ALIASED);
    const std::wstring endingW = (!ctrl.picked() && ctrl.ending()) ? utf8ToWide(*ctrl.ending()) : std::wstring{};
    const std::wstring fullText = editW_ + endingW;

    if (fullText.empty()) {
        if (textFmt_) {
            const std::wstring phW = utf8ToWide(ctrl.placeholder());
            brush->SetColor(toD2D(ink.withAlpha(0.30f)));
            ctx->DrawText(phW.c_str(), static_cast<UINT32>(phW.size()), textFmt_.Get(),
                          lastLayout_.editRect, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    } else if (textFmt_) {
        updateScrollToCaret(editW_);

        // Highlight manual selection OR inline completion tail (`Palette.ink.opacity(0.12)`)
        size_t hlStart = 0, hlEnd = 0;
        float hlAlpha = 0.0f;
        if (selStart() < selEnd()) {
            hlStart = selStart();
            hlEnd = selEnd();
            hlAlpha = 0.16f;
        } else if (!endingW.empty()) {
            hlStart = editW_.size();
            hlEnd = fullText.size();
            hlAlpha = 0.12f;
        }
        if (hlStart < hlEnd) {
            const float x1 = lastLayout_.editRect.left - scrollX_ + xForTextPos(hlStart, fullText);
            const float x2 = lastLayout_.editRect.left - scrollX_ + xForTextPos(hlEnd, fullText);
            const D2D1_RECT_F selR = D2D1::RectF(x1, lastLayout_.editRect.top + 1.0f,
                                                 x2, lastLayout_.editRect.bottom - 1.0f);
            brush->SetColor(toD2D(ink.withAlpha(hlAlpha)));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(selR, 3.0f, 3.0f), brush.Get());
        }

        const D2D1_RECT_F drawTextR = D2D1::RectF(
            lastLayout_.editRect.left - scrollX_,
            lastLayout_.editRect.top,
            lastLayout_.editRect.left - scrollX_ + 10000.0f,
            lastLayout_.editRect.bottom);
        brush->SetColor(toD2D(ink));
        ctx->DrawText(fullText.c_str(), static_cast<UINT32>(fullText.size()), textFmt_.Get(),
                      drawTextR, brush.Get());
    }

    if (focused_ && caretVisible_ && selStart() == selEnd()) {
        const float cx = design::pixelSnapF(lastLayout_.editRect.left - scrollX_ + xForTextPos(caretPos_, fullText), 1.0f);
        const float padY = 2.0f;
        brush->SetColor(toD2D(ink));
        ctx->DrawLine(D2D1::Point2F(cx, lastLayout_.editRect.top + padY),
                      D2D1::Point2F(cx, lastLayout_.editRect.bottom - padY),
                      brush.Get(), 1.5f);
    }
    ctx->PopAxisAlignedClip();

    // 6. Dropdown list panel
    const float listW = lastLayout_.listRect.right - lastLayout_.listRect.left;
    const float listH = lastLayout_.listRect.bottom - lastLayout_.listRect.top;
    if (listW > 1.0f && listH > 1.0f) {
        const D2D1_RECT_F listSh = D2D1::RectF(lastLayout_.listRect.left, lastLayout_.listRect.top + 3.0f,
                                               lastLayout_.listRect.right, lastLayout_.listRect.bottom + 6.0f);
        brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.07f));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(listSh, fieldRadius + 1.0f, fieldRadius + 1.0f), brush.Get());

        const D2D1_ROUNDED_RECT listRR = D2D1::RoundedRect(lastLayout_.listRect, fieldRadius, fieldRadius);
        brush->SetColor(toD2D(ground));
        ctx->FillRoundedRectangle(listRR, brush.Get());
        brush->SetColor(toD2D(hairline));
        ctx->DrawRoundedRectangle(listRR, brush.Get(), 1.0f);

        auto drawRowBg = [&](const D2D1_RECT_F& r, bool selected, bool hovered) {
            if (!selected && !hovered) return;
            brush->SetColor(toD2D(selected ? wash : hover));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(r, rowRadius, rowRadius), brush.Get());
        };

        auto drawMark = [&](const D2D1_RECT_F& iconRect, const engine::OmniboxOffer& off) {
            ID2D1Bitmap* fav = nullptr;
            if (favicons && !off.url.empty() && off.kind != engine::OmniboxOffer::Kind::Command) {
                if (const auto dec = favicons->cachedIcon(off.url, isDark, false)) {
                    fav = bitmapForIcon(ctx, *dec, off.url + (isDark ? "#d" : "#l"));
                }
            }
            if (fav) {
                ctx->DrawBitmap(fav, iconRect);
                return;
            }
            const float r = iconSize * 0.22f;
            brush->SetColor(toD2D(ink.withAlpha(0.06f)));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(iconRect, r, r), brush.Get());
            wchar_t glyph = L'\x2022';
            if (off.kind == engine::OmniboxOffer::Kind::Search || off.kind == engine::OmniboxOffer::Kind::Suggested) {
                glyph = L'?';
            } else if (off.kind == engine::OmniboxOffer::Kind::Command) {
                glyph = L'\x2318';
            } else if (off.kind == engine::OmniboxOffer::Kind::Searched) {
                glyph = L'\x21BA';
            } else if (!off.url.empty()) {
                const std::string h = core::Address::hostWithoutWWW(off.url);
                if (!h.empty()) glyph = static_cast<wchar_t>(std::towupper(static_cast<unsigned char>(h[0])));
            }
            Microsoft::WRL::ComPtr<IDWriteTextFormat> mFmt;
            dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                                     DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     iconSize * 0.58f, L"", &mFmt);
            if (mFmt) {
                mFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                mFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                brush->SetColor(toD2D(muted));
                ctx->DrawText(&glyph, 1, mFmt.Get(), iconRect, brush.Get());
            }
        };

        if (lastLayout_.hasSiteOffer && ctrl.siteOffer()) {
            drawRowBg(lastLayout_.siteOfferRect, false, hoveredRow_ == -2);
            const float cy = (lastLayout_.siteOfferRect.top + lastLayout_.siteOfferRect.bottom) * 0.5f;
            const D2D1_RECT_F ic = D2D1::RectF(lastLayout_.siteOfferRect.left + 12.0f, cy - iconSize * 0.5f,
                                               lastLayout_.siteOfferRect.left + 12.0f + iconSize, cy + iconSize * 0.5f);
            brush->SetColor(toD2D(ink.withAlpha(0.06f)));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(ic, 3.0f, 3.0f), brush.Get());
            if (fmt13) {
                const std::wstring msg = L"Search " + utf8ToWide(ctrl.siteOffer()->name);
                brush->SetColor(toD2D(ink));
                ctx->DrawText(msg.c_str(), static_cast<UINT32>(msg.size()), fmt13.Get(),
                              D2D1::RectF(ic.right + 10.0f, lastLayout_.siteOfferRect.top,
                                          lastLayout_.siteOfferRect.right - 52.0f, lastLayout_.siteOfferRect.bottom),
                              brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            const D2D1_RECT_F badgeR = D2D1::RectF(lastLayout_.siteOfferRect.right - 44.0f, cy - 9.0f,
                                                   lastLayout_.siteOfferRect.right - 12.0f, cy + 9.0f);
            brush->SetColor(toD2D(hairline));
            ctx->DrawRoundedRectangle(D2D1::RoundedRect(badgeR, 5.0f, 5.0f), brush.Get(), 1.0f);
            if (fmt12) {
                fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                brush->SetColor(toD2D(muted));
                ctx->DrawText(L"Tab", 3, fmt12.Get(), badgeR, brush.Get());
                fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        }

        if (lastLayout_.rows.empty() && !ctrl.switcherNote().empty() && fmt13) {
            const std::wstring noteW = utf8ToWide(ctrl.switcherNote());
            brush->SetColor(toD2D(muted));
            ctx->DrawText(noteW.c_str(), static_cast<UINT32>(noteW.size()), fmt13.Get(),
                          D2D1::RectF(lastLayout_.listRect.left + 12.0f, lastLayout_.listRect.top,
                                      lastLayout_.listRect.right - 12.0f, lastLayout_.listRect.bottom),
                          brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        const auto& offers = ctrl.offers();
        for (const auto& rLay : lastLayout_.rows) {
            if (rLay.offerIndex >= offers.size()) continue;
            const auto& off = offers[rLay.offerIndex];
            const bool selected = ctrl.picked() && *ctrl.picked() == rLay.offerIndex;
            const bool hovered = (hoveredRow_ == static_cast<int>(rLay.offerIndex));
            drawRowBg(rLay.rect, selected, hovered);

            const float cy = (rLay.rect.top + rLay.rect.bottom) * 0.5f;
            const D2D1_RECT_F ic = D2D1::RectF(rLay.rect.left + 12.0f, cy - iconSize * 0.5f,
                                               rLay.rect.left + 12.0f + iconSize, cy + iconSize * 0.5f);
            drawMark(ic, off);

            std::string keyDisp = off.key;
            if (off.kind != engine::OmniboxOffer::Kind::Suggested &&
                off.kind != engine::OmniboxOffer::Kind::Searched) {
                keyDisp = core::Address::withoutWWW(keyDisp);
            }
            const std::wstring keyW = utf8ToWide(keyDisp);
            const std::wstring subW = utf8ToWide(off.title);

            float rightStop = rLay.rect.right - 12.0f;
            if (!off.shortcut.empty() && fmt12) {
                const std::wstring scW = utf8ToWide(off.shortcut);
                fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                brush->SetColor(toD2D(muted));
                ctx->DrawText(scW.c_str(), static_cast<UINT32>(scW.size()), fmt12.Get(),
                              D2D1::RectF(rightStop - 110.0f, rLay.rect.top, rightStop, rLay.rect.bottom),
                              brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                rightStop -= 114.0f;
            }

            if (fmt13) {
                const float primaryMaxW = off.title.empty() ? (rightStop - ic.right - 10.0f)
                                                            : std::min(280.0f, (rightStop - ic.right - 10.0f) * 0.58f);
                const D2D1_RECT_F keyR = D2D1::RectF(ic.right + 10.0f, rLay.rect.top,
                                                     ic.right + 10.0f + std::max(40.0f, primaryMaxW), rLay.rect.bottom);
                brush->SetColor(toD2D(ink));
                ctx->DrawText(keyW.c_str(), static_cast<UINT32>(keyW.size()), fmt13.Get(), keyR, brush.Get(),
                              D2D1_DRAW_TEXT_OPTIONS_CLIP);

                if (!subW.empty() && fmt12 && keyR.right + 12.0f < rightStop) {
                    const D2D1_RECT_F subR = D2D1::RectF(keyR.right + 10.0f, rLay.rect.top, rightStop, rLay.rect.bottom);
                    brush->SetColor(toD2D(muted));
                    ctx->DrawText(subW.c_str(), static_cast<UINT32>(subW.size()), fmt12.Get(), subR, brush.Get(),
                                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
        }
    }
}

void OmniboxOverlay::commitTypedText(const std::wstring& nextTypedW,
                                     size_t nextCaret,
                                     bool isDeletion,
                                     engine::OmniboxController& ctrl) {
    editW_ = nextTypedW;
    caretPos_ = std::min(nextCaret, editW_.size());
    selAnchor_ = caretPos_;
    caretPhase_ = 0.0;
    caretVisible_ = true;
    const std::string u8 = wideToUtf8(editW_);
    lastSyncedDisplay_ = u8;
    ctrl.setTyped(u8, isDeletion, true);
}

bool OmniboxOverlay::handleKeyDown(HWND hwnd,
                                   UINT vk,
                                   bool ctrlHeld,
                                   bool shiftHeld,
                                   bool altHeld,
                                   engine::OmniboxController& ctrl,
                                   const Callbacks& callbacks) {
    (void)altHeld;
    if (!ctrl.isShowing() || !focused_) return false;

    if (vk == VK_UP || vk == VK_DOWN) {
        if (ctrl.walk(vk == VK_UP ? -1 : 1)) {
            syncFromController(ctrl, false);
            selAnchor_ = ctrl.picked() ? std::min(editW_.size(), utf8ToWide(ctrl.typed()).size()) : editW_.size();
            if (callbacks.onInvalidate) callbacks.onInvalidate();
        }
        return true;
    }

    if (vk == VK_TAB) {
        if (ctrl.typed().empty() && callbacks.onFocusHomeTiles) {
            focused_ = false;
            callbacks.onFocusHomeTiles();
            return true;
        }
        if (!shiftHeld && ctrl.lockSiteOffer()) {
            syncFromController(ctrl, false);
            if (callbacks.onInvalidate) callbacks.onInvalidate();
            return true;
        }
        if (ctrl.walk(shiftHeld ? -1 : 1)) {
            syncFromController(ctrl, false);
            selAnchor_ = ctrl.picked() ? std::min(editW_.size(), utf8ToWide(ctrl.typed()).size()) : editW_.size();
            if (callbacks.onInvalidate) callbacks.onInvalidate();
            return true;
        }
        return true;
    }

    if (vk == VK_RETURN) {
        const auto act = ctrl.submit(ctrlHeld, !ctrlHeld || shiftHeld, !ctrlHeld && shiftHeld);
        if (act.type == engine::SubmitAction::Type::Refused) {
            if (callbacks.onInvalidate) callbacks.onInvalidate();
        } else if (callbacks.onSubmitAction) {
            callbacks.onSubmitAction(act);
        }
        return true;
    }

    if (vk == VK_ESCAPE) {
        const auto esc = ctrl.stepEscape();
        if (esc == engine::EscapeOutcome::ClearedSelection ||
            esc == engine::EscapeOutcome::ClearedBlankTyped ||
            esc == engine::EscapeOutcome::UnlockedSiteChip) {
            syncFromController(ctrl, false);
        } else {
            if (callbacks.onDismissed) callbacks.onDismissed();
        }
        if (callbacks.onInvalidate) callbacks.onInvalidate();
        return true;
    }

    if (ctrlHeld && !shiftHeld && vk == 'A') {
        selAnchor_ = 0;
        caretPos_ = editW_.size();
        if (callbacks.onInvalidate) callbacks.onInvalidate();
        return true;
    }
    if (ctrlHeld && !shiftHeld && vk == 'C') {
        if (selStart() < selEnd()) {
            copyWideToClipboard(hwnd, std::wstring_view(editW_).substr(selStart(), selEnd() - selStart()));
        } else if (!editW_.empty()) {
            copyWideToClipboard(hwnd, editW_);
        }
        return true;
    }
    if (ctrlHeld && !shiftHeld && vk == 'X') {
        if (selStart() < selEnd()) {
            copyWideToClipboard(hwnd, std::wstring_view(editW_).substr(selStart(), selEnd() - selStart()));
            std::wstring next = editW_;
            const size_t s = selStart();
            next.erase(s, selEnd() - s);
            commitTypedText(next, s, true, ctrl);
            if (callbacks.onInvalidate) callbacks.onInvalidate();
        }
        return true;
    }
    if (ctrlHeld && !shiftHeld && vk == 'V') {
        const std::wstring clip = readClipboardWide(hwnd);
        if (!clip.empty()) {
            // Strip newlines when pasting into single-line address field
            std::wstring clean;
            for (wchar_t ch : clip) {
                if (ch != L'\r' && ch != L'\n') clean.push_back(ch);
            }
            std::wstring next = editW_;
            const size_t s = selStart();
            next.replace(s, selEnd() - s, clean);
            commitTypedText(next, s + clean.size(), false, ctrl);
            if (callbacks.onInvalidate) callbacks.onInvalidate();
        }
        return true;
    }

    if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_HOME || vk == VK_END) {
        caretPhase_ = 0.0;
        caretVisible_ = true;
        // Clear completion tail before moving caret inside editW_
        size_t next = caretPos_;
        if (vk == VK_HOME) next = 0;
        else if (vk == VK_END) next = editW_.size();
        else if (vk == VK_LEFT) {
            if (!shiftHeld && selStart() < selEnd()) next = selStart();
            else next = ctrlHeld ? prevWordPos(editW_, caretPos_) : (caretPos_ > 0 ? caretPos_ - 1 : 0);
        } else if (vk == VK_RIGHT) {
            if (!shiftHeld && selStart() < selEnd()) next = selEnd();
            else next = ctrlHeld ? nextWordPos(editW_, caretPos_) : std::min(editW_.size(), caretPos_ + 1);
        }
        caretPos_ = next;
        if (!shiftHeld) selAnchor_ = next;
        if (callbacks.onInvalidate) callbacks.onInvalidate();
        return true;
    }

    if (vk == VK_BACK) {
        ctrl.stopCompleting();
        if (editW_.empty() && ctrl.unlockSiteChip()) {
            syncFromController(ctrl, false);
            if (callbacks.onInvalidate) callbacks.onInvalidate();
            return true;
        }
        std::wstring next = editW_;
        if (selStart() < selEnd()) {
            const size_t s = selStart();
            next.erase(s, selEnd() - s);
            commitTypedText(next, s, true, ctrl);
        } else if (caretPos_ > 0) {
            const size_t from = ctrlHeld ? prevWordPos(next, caretPos_) : (caretPos_ - 1);
            next.erase(from, caretPos_ - from);
            commitTypedText(next, from, true, ctrl);
        } else {
            return true;
        }
        if (callbacks.onInvalidate) callbacks.onInvalidate();
        return true;
    }

    if (vk == VK_DELETE) {
        ctrl.stopCompleting();
        std::wstring next = editW_;
        if (selStart() < selEnd()) {
            const size_t s = selStart();
            next.erase(s, selEnd() - s);
            commitTypedText(next, s, true, ctrl);
        } else if (caretPos_ < next.size()) {
            const size_t to = ctrlHeld ? nextWordPos(next, caretPos_) : (caretPos_ + 1);
            next.erase(caretPos_, to - caretPos_);
            commitTypedText(next, caretPos_, true, ctrl);
        } else {
            return true;
        }
        if (callbacks.onInvalidate) callbacks.onInvalidate();
        return true;
    }

    return false;
}

bool OmniboxOverlay::handleChar(wchar_t ch,
                                engine::OmniboxController& ctrl,
                                const Callbacks& callbacks) {
    if (!ctrl.isShowing() || !focused_) return false;
    if (ch < 0x20 || ch == 0x7F) return false;

    std::wstring next = editW_;
    const size_t s = selStart();
    next.replace(s, selEnd() - s, 1, ch);
    commitTypedText(next, s + 1, false, ctrl);
    if (callbacks.onInvalidate) callbacks.onInvalidate();
    return true;
}

bool OmniboxOverlay::onMouseMove(float xDip, float yDip, const engine::OmniboxController& ctrl) {
    if (!lastLayout_.visible) return false;
    bool changed = false;
    if (mouseSelecting_) {
        const size_t pos = hitTestTextPos(xDip, editW_);
        if (pos != caretPos_) {
            caretPos_ = pos;
            caretPhase_ = 0.0;
            caretVisible_ = true;
            changed = true;
        }
        (void)ctrl;
        return changed;
    }

    int next = -1;
    if (lastLayout_.hasSiteOffer && pointInRect(xDip, yDip, lastLayout_.siteOfferRect)) {
        next = -2;
    } else {
        for (const auto& r : lastLayout_.rows) {
            if (pointInRect(xDip, yDip, r.rect)) {
                next = static_cast<int>(r.offerIndex);
                break;
            }
        }
    }
    if (next != hoveredRow_) {
        hoveredRow_ = next;
        changed = true;
    }
    return changed;
}

void OmniboxOverlay::clearHover() noexcept {
    hoveredRow_ = -1;
    mouseSelecting_ = false;
}

bool OmniboxOverlay::onLeftDown(float xDip,
                                float yDip,
                                bool doubleClick,
                                engine::OmniboxController& ctrl,
                                const Callbacks& callbacks) {
    (void)callbacks;
    if (!lastLayout_.visible) return false;
    if (pointInRect(xDip, yDip, lastLayout_.listRect)) {
        return true;
    }
    if (pointInRect(xDip, yDip, lastLayout_.pillRect)) {
        focused_ = true;
        caretPhase_ = 0.0;
        caretVisible_ = true;
        if (doubleClick) {
            selAnchor_ = 0;
            caretPos_ = editW_.size();
            mouseSelecting_ = false;
        } else if (pointInRect(xDip, yDip, lastLayout_.editRect)) {
            const size_t pos = hitTestTextPos(xDip, editW_);
            caretPos_ = pos;
            selAnchor_ = pos;
            mouseSelecting_ = true;
        } else {
            caretPos_ = editW_.size();
            selAnchor_ = caretPos_;
        }
        return true;
    }
    (void)ctrl;
    return false;
}

bool OmniboxOverlay::onLeftUp(float xDip,
                              float yDip,
                              bool ctrlHeld,
                              bool shiftHeld,
                              engine::OmniboxController& ctrl,
                              const Callbacks& callbacks) {
    if (mouseSelecting_) {
        mouseSelecting_ = false;
        return true;
    }
    if (!lastLayout_.visible) return false;

    if (lastLayout_.hasSiteOffer && pointInRect(xDip, yDip, lastLayout_.siteOfferRect)) {
        if (ctrl.lockSiteOffer()) {
            syncFromController(ctrl, false);
            focused_ = true;
            if (callbacks.onInvalidate) callbacks.onInvalidate();
        }
        return true;
    }

    for (const auto& r : lastLayout_.rows) {
        if (pointInRect(xDip, yDip, r.rect)) {
            if (r.offerIndex < ctrl.offers().size()) {
                const auto& chosen = ctrl.offers()[r.offerIndex];
                engine::SubmitAction act;
                act.aside = ctrlHeld;
                act.front = !ctrlHeld || shiftHeld;
                if (chosen.kind == engine::OmniboxOffer::Kind::Open && chosen.tabId != 0) {
                    act.type = engine::SubmitAction::Type::SwitchTab;
                    act.tabId = chosen.tabId;
                } else if (chosen.isCommand() && chosen.command) {
                    act.type = engine::SubmitAction::Type::RunCommand;
                    act.command = chosen.command;
                } else if (const auto ip = core::InternalPage::parse(chosen.url)) {
                    act.type = engine::SubmitAction::Type::ShowInternalPage;
                    act.url = ip->url();
                    act.internalPage = ip;
                } else {
                    act.type = engine::SubmitAction::Type::Navigate;
                    act.url = chosen.url;
                }
                if (callbacks.onSubmitAction) callbacks.onSubmitAction(act);
            }
            return true;
        }
    }

    if (pointInRect(xDip, yDip, lastLayout_.pillRect)) {
        focused_ = true;
        return true;
    }

    if (ctrl.isOverlay()) {
        ctrl.dismiss();
        if (callbacks.onDismissed) callbacks.onDismissed();
        return true;
    }
    return false;
}

bool OmniboxOverlay::onRightClick(HWND hwnd,
                                  float xDip,
                                  float yDip,
                                  float dpiScale,
                                  engine::OmniboxController& ctrl,
                                  const Callbacks& callbacks) {
    if (!lastLayout_.visible || !pointInRect(xDip, yDip, lastLayout_.pillRect)) return false;
    focused_ = true;

    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (selStart() < selEnd() ? 0 : MF_GRAYED), 1, L"Cut");
    AppendMenuW(menu, MF_STRING | (selStart() < selEnd() || !editW_.empty() ? 0 : MF_GRAYED), 2, L"Copy");
    const bool hasClip = !readClipboardWide(hwnd).empty();
    AppendMenuW(menu, MF_STRING | (hasClip ? 0 : MF_GRAYED), 3, L"Paste");
    const auto clipUrl = clipboardHttpUrlUtf8(hwnd);
    if (clipUrl) AppendMenuW(menu, MF_STRING, 4, L"Paste and Go");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 5, L"Select All");

    POINT pt{static_cast<LONG>(std::lround(xDip * dpiScale)),
             static_cast<LONG>(std::lround(yDip * dpiScale))};
    ClientToScreen(hwnd, &pt);
    const UINT cmd = static_cast<UINT>(
        TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, hwnd, nullptr));
    DestroyMenu(menu);

    if (cmd == 1 && selStart() < selEnd()) {
        copyWideToClipboard(hwnd, std::wstring_view(editW_).substr(selStart(), selEnd() - selStart()));
        std::wstring next = editW_;
        const size_t s = selStart();
        next.erase(s, selEnd() - s);
        commitTypedText(next, s, true, ctrl);
    } else if (cmd == 2) {
        if (selStart() < selEnd()) {
            copyWideToClipboard(hwnd, std::wstring_view(editW_).substr(selStart(), selEnd() - selStart()));
        } else {
            copyWideToClipboard(hwnd, editW_);
        }
    } else if (cmd == 3 && hasClip) {
        const std::wstring clip = readClipboardWide(hwnd);
        std::wstring clean;
        for (wchar_t ch : clip) {
            if (ch != L'\r' && ch != L'\n') clean.push_back(ch);
        }
        std::wstring next = editW_;
        const size_t s = selStart();
        next.replace(s, selEnd() - s, clean);
        commitTypedText(next, s + clean.size(), false, ctrl);
    } else if (cmd == 4 && clipUrl && callbacks.onSubmitAction) {
        engine::SubmitAction act;
        act.type = engine::SubmitAction::Type::Navigate;
        act.url = *clipUrl;
        callbacks.onSubmitAction(act);
    } else if (cmd == 5) {
        selAnchor_ = 0;
        caretPos_ = editW_.size();
    }
    if (callbacks.onInvalidate) callbacks.onInvalidate();
    return true;
}

bool OmniboxOverlay::wantsIBeamCursor(float xDip, float yDip) const noexcept {
    return lastLayout_.visible && pointInRect(xDip, yDip, lastLayout_.editRect);
}

bool OmniboxOverlay::wantsHandCursor(float xDip, float yDip) const noexcept {
    if (!lastLayout_.visible) return false;
    if (lastLayout_.hasSiteOffer && pointInRect(xDip, yDip, lastLayout_.siteOfferRect)) return true;
    for (const auto& r : lastLayout_.rows) {
        if (pointInRect(xDip, yDip, r.rect)) return true;
    }
    return false;
}

} // namespace search::ui
