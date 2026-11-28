#include "ui/PageStage.hpp"

#include "core/DesignTokens.hpp"
#include "ui/WindowTitle.hpp"

#include <wrl/client.h>

#include <algorithm>
#include <cmath>

namespace search::ui {

namespace {

D2D1_COLOR_F toD2D(const design::RGBA& c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

} // namespace

void PageStage::syncLayout(engine::TabManager& manager, const RECT& cardBoundsPx) {
    const engine::Tab* act = manager.activeTab();
    const uint64_t activeId = act ? act->id() : 0;
    const bool showLiveWeb = act && !act->isBlank() && !act->failureMessage().has_value();

    for (const auto& t : manager.tabs()) {
        if (!t) continue;
        engine::WebViewHost* host = manager.hostFor(t->id());
        if (!host) continue;

        if (t->id() == activeId && showLiveWeb) {
            host->setBounds(cardBoundsPx);
            host->setVisible(true);
        } else {
            // Keep offscreen hosts hidden (`Stage.swift` keeps active-call/audio hosts alive offscreen)
            host->setVisible(false);
        }
    }
}

void PageStage::onTabChanged(const engine::Tab* activeTab) {
    const uint64_t id = activeTab ? activeTab->id() : 0;
    if (id != lastActiveTabId_) {
        lastActiveTabId_ = id;
        if (activeTab && activeTab->cover() != nullptr && !activeTab->isPainted()) {
            coverAlpha_ = 1.0f;
            fadingOutCover_ = false;
        } else {
            coverAlpha_ = 0.0f;
            fadingOutCover_ = false;
        }
    }
}

bool PageStage::tickAnimations(double dtSeconds,
                               const motion::MotionPolicy& policy,
                               const engine::Tab* activeTab) {
    if (!activeTab) {
        coverAlpha_ = 0.0f;
        fadingOutCover_ = false;
        return false;
    }

    if (activeTab->cover() != nullptr && !activeTab->isPainted()) {
        coverAlpha_ = 1.0f;
        fadingOutCover_ = false;
        return false;
    }

    if (coverAlpha_ > 0.0f) {
        fadingOutCover_ = true;
        if (policy.instant) {
            coverAlpha_ = 0.0f;
            fadingOutCover_ = false;
            return false;
        }
        const float step = static_cast<float>(std::max(0.0, dtSeconds) / motion::fadeDuration);
        coverAlpha_ = std::max(0.0f, coverAlpha_ - step);
        if (coverAlpha_ <= 0.001f) {
            coverAlpha_ = 0.0f;
            fadingOutCover_ = false;
            return false;
        }
        return true;
    }
    return false;
}

TroubleButtonRect PageStage::troubleRetryRect(const D2D1_RECT_F& cardDip) noexcept {
    const float cx = (cardDip.left + cardDip.right) * 0.5f;
    const float cy = (cardDip.top + cardDip.bottom) * 0.5f;
    constexpr float btnW = 104.0f;
    constexpr float btnH = 30.0f;
    return {cx - btnW * 0.5f, cy + 28.0f, cx + btnW * 0.5f, cy + 28.0f + btnH};
}

void PageStage::renderOverlay(ID2D1DeviceContext* ctx,
                              IDWriteFactory* dwrite,
                              const D2D1_RECT_F& cardDip,
                              bool isDark,
                              const engine::Tab* activeTab) {
    if (!ctx || !dwrite || !activeTab) {
        return;
    }

    if (coverAlpha_ > 0.001f) {
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> veil;
        ctx->CreateSolidColorBrush(toD2D(design::Palette::ground.resolve(isDark).withAlpha(coverAlpha_)), &veil);
        if (veil) {
            ctx->FillRectangle(cardDip, veil.Get());
        }
    }

    const auto& failure = activeTab->failureMessage();
    if (!failure.has_value() || failure->empty()) {
        return;
    }

    // Trouble retry card (`Stage.swift` / `Browser.swift`)
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> groundBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> inkBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> mutedBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> btnBrush;
    ctx->CreateSolidColorBrush(toD2D(design::Palette::ground.resolve(isDark)), &groundBrush);
    ctx->CreateSolidColorBrush(toD2D(design::Palette::ink.resolve(isDark)), &inkBrush);
    ctx->CreateSolidColorBrush(toD2D(design::Palette::muted.resolve(isDark)), &mutedBrush);
    ctx->CreateSolidColorBrush(toD2D(design::Palette::wash.resolve(isDark)), &btnBrush);

    if (groundBrush) {
        ctx->FillRectangle(cardDip, groundBrush.Get());
    }

    const float cx = (cardDip.left + cardDip.right) * 0.5f;
    const float cy = (cardDip.top + cardDip.bottom) * 0.5f;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             15.0f, L"en-US", &fmt);
    if (fmt && inkBrush) {
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        const std::wstring msgW = WindowTitle::utf8ToWide(*failure);
        const D2D1_RECT_F msgRect = D2D1::RectF(cx - 220.0f, cy - 64.0f, cx + 220.0f, cy + 16.0f);
        ctx->DrawTextW(msgW.c_str(), static_cast<UINT32>(msgW.size()), fmt.Get(), msgRect, inkBrush.Get());
    }

    if (!activeTab->isDead()) {
        const auto btn = troubleRetryRect(cardDip);
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(btn.left, btn.top, btn.right, btn.bottom), 7.0f, 7.0f);
        if (btnBrush) ctx->FillRoundedRectangle(rr, btnBrush.Get());

        Microsoft::WRL::ComPtr<IDWriteTextFormat> btnFmt;
        dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                 13.0f, L"en-US", &btnFmt);
        if (btnFmt && inkBrush) {
            btnFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            btnFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            const D2D1_RECT_F r{btn.left, btn.top, btn.right, btn.bottom};
            ctx->DrawTextW(L"Try Again", 9, btnFmt.Get(), r, inkBrush.Get());
        }
    }
}

bool PageStage::handleClick(float xDip, float yDip, const D2D1_RECT_F& cardDip, const engine::Tab* activeTab) const {
    if (!activeTab || !activeTab->failureMessage().has_value() || activeTab->isDead()) {
        return false;
    }
    return troubleRetryRect(cardDip).contains(xDip, yDip);
}

} // namespace search::ui
