#include "ui/PageStage.hpp"

#include "core/DesignTokens.hpp"
#include "ui/WindowTitle.hpp"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

namespace search::ui {

namespace {

D2D1_COLOR_F toD2D(const design::RGBA& c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

Microsoft::WRL::ComPtr<ID2D1Bitmap> decodeJpegBitmap(ID2D1DeviceContext* ctx,
                                                     const std::vector<uint8_t>& bytes) {
    if (!ctx || bytes.empty()) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || !stream) {
        return nullptr;
    }
    if (FAILED(stream->InitializeFromMemory(
            const_cast<BYTE*>(reinterpret_cast<const BYTE*>(bytes.data())),
            static_cast<DWORD>(bytes.size())))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(
            stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) || !decoder) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(&converter)) || !converter) {
        return nullptr;
    }
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
    if (FAILED(ctx->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &bmp))) {
        return nullptr;
    }
    return bmp;
}

} // namespace

void PageStage::syncLayout(engine::TabManager& manager, const RECT& cardBoundsPx) {
    const engine::Tab* act = manager.activeTab();
    const uint64_t activeId = act ? act->id() : 0;
    const bool showLiveWeb = act && act->isWeb() && !act->isBlank() && !act->failureMessage().has_value();

    for (const auto& t : manager.tabs()) {
        if (!t) continue;
        engine::WebViewHost* host = manager.hostFor(t->id());
        if (!host) continue;

        if (t->id() == activeId && showLiveWeb) {
            host->setBounds(cardBoundsPx);
            host->setVisible(true);
        } else if (t->hasActiveCallCapture()) {
            // Retain active WebRTC mic/cam pages alive offscreen (`Stage.swift` CallWatch)
            const RECT offscreen{-10000, -10000, -9900, -9900};
            host->setBounds(offscreen);
            host->setVisible(true);
        } else {
            host->setVisible(false);
        }
    }
}

void PageStage::onTabChanged(const engine::Tab* activeTab) {
    const uint64_t id = activeTab ? activeTab->id() : 0;
    if (id != lastActiveTabId_) {
        lastActiveTabId_ = id;
        cachedCoverBitmap_.Reset();
        cachedCoverPtr_ = nullptr;
        cachedCoverVer_ = 0;
        if (activeTab && activeTab->cover() != nullptr && !activeTab->isPainted()) {
            coverAlpha_ = 1.0f;
            fadingOutCover_ = false;
        } else {
            coverAlpha_ = 0.0f;
            fadingOutCover_ = false;
        }
        return;
    }

    if (!activeTab) {
        coverAlpha_ = 0.0f;
        fadingOutCover_ = false;
        cachedCoverBitmap_.Reset();
        return;
    }

    if (coverAlpha_ > 0.0f && (activeTab->isPainted() || activeTab->cover() == nullptr)) {
        fadingOutCover_ = true;
    }
}

void PageStage::ensureCoverBitmap(ID2D1DeviceContext* ctx, const engine::Tab* activeTab) {
    if (!ctx || !activeTab || !activeTab->cover()) {
        return;
    }
    const void* ptr = activeTab->cover().get();
    const uint64_t ver = activeTab->coverVersion();
    if (cachedCoverBitmap_ && cachedCtx_ == ctx && cachedCoverPtr_ == ptr && cachedCoverVer_ == ver) {
        return;
    }
    cachedCtx_ = ctx;
    cachedCoverPtr_ = ptr;
    cachedCoverVer_ = ver;
    cachedCoverBitmap_ = decodeJpegBitmap(ctx, activeTab->cover()->bytes());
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
        ensureCoverBitmap(ctx, activeTab);
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> veil;
        ctx->CreateSolidColorBrush(toD2D(design::Palette::ground.resolve(isDark).withAlpha(coverAlpha_)), &veil);
        if (veil) {
            ctx->FillRectangle(cardDip, veil.Get());
        }
        if (cachedCoverBitmap_) {
            const D2D1_SIZE_F bmpSize = cachedCoverBitmap_->GetSize();
            const float dstW = std::max(1.0f, cardDip.right - cardDip.left);
            const float dstH = std::max(1.0f, cardDip.bottom - cardDip.top);
            if (bmpSize.width > 0.0f && bmpSize.height > 0.0f) {
                const float scale = std::max(dstW / bmpSize.width, dstH / bmpSize.height);
                const float srcW = std::min(bmpSize.width, dstW / scale);
                const float srcH = std::min(bmpSize.height, dstH / scale);
                const D2D1_RECT_F srcRect{0.0f, 0.0f, srcW, srcH}; // .topLeading aspect-fill crop
                ctx->DrawBitmap(cachedCoverBitmap_.Get(), cardDip, coverAlpha_,
                                D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &srcRect);
            }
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

    const size_t nl = failure->find('\n');
    const std::string primary = (nl == std::string::npos) ? *failure : failure->substr(0, nl);
    const std::string secondary = (nl == std::string::npos) ? std::string{} : failure->substr(nl + 1);

    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             15.0f, L"en-US", &fmt);
    if (fmt && inkBrush) {
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        const std::wstring msgW = WindowTitle::utf8ToWide(primary);
        const D2D1_RECT_F msgRect = D2D1::RectF(
            cx - 240.0f, secondary.empty() ? (cy - 48.0f) : (cy - 68.0f),
            cx + 240.0f, secondary.empty() ? (cy + 12.0f) : (cy - 20.0f));
        ctx->DrawTextW(msgW.c_str(), static_cast<UINT32>(msgW.size()), fmt.Get(), msgRect, inkBrush.Get());
    }

    if (!secondary.empty()) {
        Microsoft::WRL::ComPtr<IDWriteTextFormat> subFmt;
        dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                 13.0f, L"en-US", &subFmt);
        if (subFmt && mutedBrush) {
            subFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            subFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            const std::wstring subW = WindowTitle::utf8ToWide(secondary);
            const D2D1_RECT_F subRect = D2D1::RectF(cx - 240.0f, cy - 18.0f, cx + 240.0f, cy + 20.0f);
            ctx->DrawTextW(subW.c_str(), static_cast<UINT32>(subW.size()), subFmt.Get(), subRect, mutedBrush.Get());
        }
    }

    const auto btn = troubleRetryRect(cardDip);
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(btn.left, btn.top, btn.right, btn.bottom), 7.0f, 7.0f);
    if (retryHovered_) {
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> hoverBr;
        ctx->CreateSolidColorBrush(toD2D(design::Palette::ink.resolve(isDark).withAlpha(0.14f)), &hoverBr);
        if (hoverBr) ctx->FillRoundedRectangle(rr, hoverBr.Get());
        else if (btnBrush) ctx->FillRoundedRectangle(rr, btnBrush.Get());
    } else if (btnBrush) {
        ctx->FillRoundedRectangle(rr, btnBrush.Get());
    }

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

bool PageStage::onMouseMove(float xDip, float yDip, const D2D1_RECT_F& cardDip, const engine::Tab* activeTab) {
    const bool next = wantsHandCursor(xDip, yDip, cardDip, activeTab);
    if (next != retryHovered_) {
        retryHovered_ = next;
        return true;
    }
    return false;
}

bool PageStage::wantsHandCursor(float xDip, float yDip, const D2D1_RECT_F& cardDip, const engine::Tab* activeTab) const noexcept {
    if (!activeTab || !activeTab->failureMessage().has_value()) {
        return false;
    }
    return troubleRetryRect(cardDip).contains(xDip, yDip);
}

bool PageStage::handleClick(float xDip, float yDip, const D2D1_RECT_F& cardDip, const engine::Tab* activeTab) const {
    if (!activeTab || !activeTab->failureMessage().has_value()) {
        return false;
    }
    return troubleRetryRect(cardDip).contains(xDip, yDip);
}

} // namespace search::ui
