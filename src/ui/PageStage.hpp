#pragma once

#include "core/Motion.hpp"
#include "engine/TabManager.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace search::ui {

struct TroubleButtonRect {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;

    bool contains(float xDip, float yDip) const noexcept {
        return xDip >= left && xDip <= right && yDip >= top && yDip <= bottom;
    }
};

/// Visual page host managing WebView2 active-bounds layout, wake-cover fade-out,
/// active-call offscreen retention, and `Trouble` retry overlay (`Stage.swift` parity).
class PageStage {
public:
    PageStage() = default;

    void syncLayout(engine::TabManager& manager, const RECT& cardBoundsPx);
    void onTabChanged(const engine::Tab* activeTab);

    /// Advances cover fade animation (`0.20s` fade-out once painted or `instantMotion`).
    bool tickAnimations(double dtSeconds,
                        const motion::MotionPolicy& policy,
                        const engine::Tab* activeTab);

    bool needsTick() const noexcept { return coverAlpha_ > 0.0f && fadingOutCover_; }
    float coverAlpha() const noexcept { return coverAlpha_; }

    /// Computes centered "Try Again" button rect inside `cardDip` for Trouble error overlay.
    static TroubleButtonRect troubleRetryRect(const D2D1_RECT_F& cardDip) noexcept;

    /// Renders `Trouble` error card + Retry button or wake cover fade inside `cardDip`.
    void renderOverlay(ID2D1DeviceContext* ctx,
                       IDWriteFactory* dwrite,
                       const D2D1_RECT_F& cardDip,
                       bool isDark,
                       const engine::Tab* activeTab);

    bool onMouseMove(float xDip, float yDip, const D2D1_RECT_F& cardDip, const engine::Tab* activeTab);
    void clearHover() noexcept { retryHovered_ = false; }
    bool wantsHandCursor(float xDip, float yDip, const D2D1_RECT_F& cardDip, const engine::Tab* activeTab) const noexcept;
    bool handleClick(float xDip, float yDip, const D2D1_RECT_F& cardDip, const engine::Tab* activeTab) const;

private:
    void ensureCoverBitmap(ID2D1DeviceContext* ctx, const engine::Tab* activeTab);

    bool retryHovered_ = false;

    uint64_t lastActiveTabId_ = 0;
    float coverAlpha_ = 0.0f;
    bool fadingOutCover_ = false;

    const void* cachedCoverPtr_ = nullptr;
    uint64_t cachedCoverVer_ = 0;
    ID2D1DeviceContext* cachedCtx_ = nullptr;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> cachedCoverBitmap_;
};

} // namespace search::ui
