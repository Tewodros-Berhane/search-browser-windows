#include "ui/AtRestLine.hpp"

#include "ui/TabGroupView.hpp"
#include "ui/TextFieldKit.hpp"

#include <algorithm>
#include <cmath>
#include <wrl/client.h>

namespace search::ui {

namespace {

void drawSegmentText(ID2D1DeviceContext* ctx,
                     IDWriteFactory* dwrite,
                     ID2D1SolidColorBrush* brush,
                     const std::wstring& text,
                     const ChromeBox& rect,
                     float fontSize,
                     bool mediumWeight,
                     AtRestSegment::Truncation trunc,
                     const D2D1_COLOR_F& color) {
    if (!ctx || !dwrite || !brush || text.empty() || rect.empty()) {
        return;
    }
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
    const DWRITE_FONT_WEIGHT weight = mediumWeight ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_REGULAR;
    if (FAILED(dwrite->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, fontSize, L"", &fmt))) {
        return;
    }
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    std::wstring display = text;
    if (trunc == AtRestSegment::Truncation::Middle && display.size() > 8) {
        const float w = TabChromeDraw::measureTextWidth(dwrite, display, fontSize, mediumWeight, 2000.0f);
        if (w > rect.width() && rect.width() > 24.0f) {
            const float avg = w / static_cast<float>(display.size());
            const size_t keepChars = std::max<size_t>(4, static_cast<size_t>(rect.width() / std::max(4.0f, avg)));
            if (keepChars + 2 < display.size()) {
                const size_t front = keepChars / 2;
                const size_t back = keepChars - front;
                display = display.substr(0, front) + L"…" + display.substr(display.size() - back);
            }
        }
    } else if (trunc == AtRestSegment::Truncation::Head && display.size() > 6) {
        const float w = TabChromeDraw::measureTextWidth(dwrite, display, fontSize, mediumWeight, 2000.0f);
        if (w > rect.width() && rect.width() > 16.0f) {
            const float avg = w / static_cast<float>(display.size());
            const size_t keepChars = std::max<size_t>(3, static_cast<size_t>(rect.width() / std::max(4.0f, avg)));
            if (keepChars + 1 < display.size()) {
                display = L"…" + display.substr(display.size() - keepChars);
            }
        }
    }

    DWRITE_TRIMMING trimming{};
    trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsisObj;
    if (SUCCEEDED(dwrite->CreateEllipsisTrimmingSign(fmt.Get(), &ellipsisObj))) {
        fmt->SetTrimming(&trimming, ellipsisObj.Get());
    }

    brush->SetColor(color);
    ctx->DrawText(display.data(), static_cast<UINT32>(display.size()), fmt.Get(), TabChromeDraw::toD2D(rect), brush,
                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

} // namespace

AtRestPlan AtRestLine::build(std::string_view rawUrl,
                             bool alwaysShowAddress,
                             bool compact,
                             float fontSize,
                             float availableWidthDip,
                             IDWriteFactory* dwrite,
                             std::optional<std::string_view> extensionNewTabUrl,
                             const core::Registrable::SuffixPredicate& isSuffix) {
    AtRestPlan plan;
    plan.compact = compact;
    const std::optional<core::AtRest> rest =
        core::AtRest::said(rawUrl, alwaysShowAddress, extensionNewTabUrl, isSuffix);
    if (!rest.has_value()) {
        return plan;
    }

    plan.warns = rest->warns();
    plan.fullText = rest->text();

    const bool notSecure = (rest->kind == core::AtRestKind::NotSecure);
    const std::wstring tailW = textkit::utf8ToWide(rest->tail);
    const float tailWdip = TabChromeDraw::measureTextWidth(dwrite, tailW, fontSize, false, 200.0f);

    if (compact) {
        const float badgeW = notSecure ? (fontSize + 2.0f) : 0.0f;
        const float besideName = badgeW + tailWdip;
        if (!plan.warns && (availableWidthDip - besideName < design::Metrics::tabTitleRoom)) {
            return plan; // `TabPill`: compact strip hides non-warning address when < 36pt room remains for domain.
        }
    }

    plan.visible = true;
    auto pushSeg = [&](std::wstring text, bool isDim, bool isMedium, AtRestSegment::Truncation trunc) {
        if (text.empty()) {
            return;
        }
        AtRestSegment seg;
        seg.text = std::move(text);
        seg.isDim = isDim;
        seg.isMedium = isMedium;
        seg.truncation = trunc;
        seg.measuredWidthDip = TabChromeDraw::measureTextWidth(dwrite, seg.text, fontSize, isMedium, 1200.0f);
        plan.totalWidthDip += seg.measuredWidthDip;
        plan.segments.push_back(std::move(seg));
    };

    if (notSecure) {
        if (compact) {
            pushSeg(L"🔓 ", true, false, AtRestSegment::Truncation::None);
        } else {
            pushSeg(L"Not secure  ", true, false, AtRestSegment::Truncation::None);
        }
    }
    if (!compact && !rest->lead.empty()) {
        pushSeg(textkit::utf8ToWide(rest->lead), true, false, AtRestSegment::Truncation::Head);
    }
    const bool nameMedium = (rest->kind != core::AtRestKind::File && rest->kind != core::AtRestKind::Other);
    pushSeg(textkit::utf8ToWide(rest->name), false, nameMedium, AtRestSegment::Truncation::Middle);
    if (!tailW.empty()) {
        pushSeg(tailW, true, false, AtRestSegment::Truncation::None);
    }

    return plan;
}

void AtRestLine::render(ID2D1DeviceContext* ctx,
                        IDWriteFactory* dwrite,
                        ID2D1SolidColorBrush* brush,
                        const ChromeBox& rect,
                        const AtRestPlan& plan,
                        float fontSize,
                        float alpha,
                        bool isDark) {
    if (!ctx || !dwrite || !brush || !plan.visible || rect.empty() || alpha <= 0.001f) {
        return;
    }

    const design::RGBA inkCol = design::Palette::ink.resolve(isDark).withAlpha(alpha);
    const design::RGBA dimCol = design::Palette::muted.resolve(isDark).withAlpha(alpha);

    // Reserve fixed widths for trailing tail and warning prefix so `name` gets priority budget before `lead`.
    float fixedRightW = 0.0f;
    float fixedLeftW = 0.0f;
    float nameW = 0.0f;
    float leadW = 0.0f;
    for (const auto& s : plan.segments) {
        if (s.truncation == AtRestSegment::Truncation::None) {
            if (!s.isDim || (!plan.segments.empty() && &s == &plan.segments.front())) {
                fixedLeftW += s.measuredWidthDip;
            } else {
                fixedRightW += s.measuredWidthDip;
            }
        } else if (s.truncation == AtRestSegment::Truncation::Head) {
            leadW = s.measuredWidthDip;
        } else {
            nameW = s.measuredWidthDip;
        }
    }

    const float totalAvail = rect.width();
    const float bodyAvail = std::max(0.0f, totalAvail - fixedLeftW - fixedRightW);
    const float allocatedName = std::min(bodyAvail, nameW);
    const float allocatedLead = std::min(std::max(0.0f, bodyAvail - allocatedName), leadW);

    float x = rect.left;
    for (size_t i = 0; i < plan.segments.size(); ++i) {
        const auto& seg = plan.segments[i];
        float w = seg.measuredWidthDip;
        if (seg.truncation == AtRestSegment::Truncation::Head) {
            w = allocatedLead;
        } else if (seg.truncation == AtRestSegment::Truncation::Middle) {
            w = std::max(0.0f, std::min(w, allocatedName));
        }
        w = std::min(w, std::max(0.0f, rect.right - x));
        if (w <= 0.5f) {
            continue;
        }
        const ChromeBox segRect{x, rect.top, x + w, rect.bottom};
        drawSegmentText(ctx, dwrite, brush, seg.text, segRect, fontSize, seg.isMedium, seg.truncation,
                        TabChromeDraw::toColor(seg.isDim ? dimCol : inkCol));
        x += w;
    }
}

void TitleAtRestState::update(bool showAddressNow, bool hovering, bool dimState,
                              const motion::MotionPolicy& policy) noexcept {
    showAddressTarget_ = showAddressNow;
    hovering_ = hovering;
    dimTarget_ = dimState ? 0.45 : 1.0;
    if (policy.reduced()) {
        addressBlend_ = showAddressTarget_ ? 1.0 : 0.0;
        dimAlpha_ = dimTarget_;
    }
}

bool TitleAtRestState::step(double dtSeconds, const motion::MotionPolicy& policy) noexcept {
    if (policy.reduced() || dtSeconds <= 0.0) {
        addressBlend_ = showAddressTarget_ ? 1.0 : 0.0;
        dimAlpha_ = dimTarget_;
        return false;
    }
    bool anim = false;
    const double targetBlend = showAddressTarget_ ? 1.0 : 0.0;
    const double stepAddr = dtSeconds / AtRestLine::titleFadeSec;
    if (addressBlend_ < targetBlend) {
        addressBlend_ = std::min(targetBlend, addressBlend_ + stepAddr);
        anim = true;
    } else if (addressBlend_ > targetBlend) {
        addressBlend_ = std::max(targetBlend, addressBlend_ - stepAddr);
        anim = true;
    }
    const double stepDim = dtSeconds / motion::quickEaseDuration;
    if (dimAlpha_ < dimTarget_) {
        dimAlpha_ = std::min(dimTarget_, dimAlpha_ + stepDim);
        anim = true;
    } else if (dimAlpha_ > dimTarget_) {
        dimAlpha_ = std::max(dimTarget_, dimAlpha_ - stepDim);
        anim = true;
    }
    return anim;
}

float TitleAtRestState::titleOpacity() const noexcept {
    return hovering_ ? 1.0f : static_cast<float>(1.0 - addressBlend_);
}

float TitleAtRestState::addressOpacity() const noexcept {
    return hovering_ ? 0.0f : static_cast<float>(addressBlend_);
}

float TitleAtRestState::overallAlpha() const noexcept {
    return static_cast<float>(dimAlpha_);
}

} // namespace search::ui
