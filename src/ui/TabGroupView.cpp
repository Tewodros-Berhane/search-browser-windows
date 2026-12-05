#include "ui/TabGroupView.hpp"

#include "core/AtRest.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>

namespace search::ui {

ID2D1Bitmap* ChromeBitmapCache::faviconBitmap(ID2D1DeviceContext* ctx,
                                              const engine::FaviconStore* favicons,
                                              std::string_view url,
                                              bool isDark,
                                              bool isPrivate) {
    if (!ctx || !favicons || url.empty()) {
        return nullptr;
    }
    if (ctx != cachedCtx_) {
        reset();
        cachedCtx_ = ctx;
    }
    std::string key(url);
    key.push_back(isDark ? '#' : '@');
    if (isPrivate) {
        key.push_back('p');
    }
    if (const auto it = bitmaps_.find(key); it != bitmaps_.end()) {
        return it->second.Get();
    }
    const auto decoded = favicons->cachedIcon(url, isDark, isPrivate);
    if (!decoded || decoded->bgraPremul.empty() || decoded->width <= 0 || decoded->height <= 0) {
        return nullptr;
    }
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
    if (FAILED(ctx->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(decoded->width),
                                             static_cast<UINT32>(decoded->height)),
                                 decoded->bgraPremul.data(),
                                 static_cast<UINT32>(decoded->width * 4),
                                 props,
                                 &bmp))) {
        return nullptr;
    }
    if (order_.size() >= maxEntries) {
        bitmaps_.erase(order_.front());
        order_.erase(order_.begin());
    }
    ID2D1Bitmap* raw = bmp.Get();
    bitmaps_.emplace(key, std::move(bmp));
    order_.push_back(std::move(key));
    return raw;
}

void ChromeBitmapCache::reset() noexcept {
    bitmaps_.clear();
    order_.clear();
    cachedCtx_ = nullptr;
}

namespace TabChromeDraw {

ChromeBox snapBox(const ChromeBox& b, float dpiScale) noexcept {
    return ChromeBox{
        design::pixelSnapF(b.left, dpiScale),
        design::pixelSnapF(b.top, dpiScale),
        design::pixelSnapF(b.right, dpiScale),
        design::pixelSnapF(b.bottom, dpiScale),
    };
}

std::string formatAtRestText(std::string_view url) {
    if (const auto ar = core::AtRest::of(url)) {
        return ar->text();
    }
    return std::string(url);
}

design::RGBA spaceAccentColor(int colourIndex, bool isDark) noexcept {
    static constexpr std::array<design::ThemePair, 8> kColours{{
        {{0.35f, 0.45f, 0.62f, 1.0f}, {0.48f, 0.60f, 0.80f, 1.0f}}, // Slate
        {{0.16f, 0.46f, 0.88f, 1.0f}, {0.36f, 0.64f, 0.98f, 1.0f}}, // Blue
        {{0.39f, 0.36f, 0.86f, 1.0f}, {0.55f, 0.53f, 0.96f, 1.0f}}, // Indigo
        {{0.08f, 0.58f, 0.60f, 1.0f}, {0.22f, 0.78f, 0.80f, 1.0f}}, // Teal
        {{0.13f, 0.62f, 0.34f, 1.0f}, {0.30f, 0.80f, 0.50f, 1.0f}}, // Green
        {{0.78f, 0.54f, 0.08f, 1.0f}, {0.95f, 0.74f, 0.24f, 1.0f}}, // Amber
        {{0.85f, 0.38f, 0.14f, 1.0f}, {0.98f, 0.54f, 0.30f, 1.0f}}, // Orange
        {{0.82f, 0.24f, 0.44f, 1.0f}, {0.96f, 0.44f, 0.62f, 1.0f}}, // Rose
    }};
    const size_t idx = static_cast<size_t>(std::max(0, colourIndex)) % kColours.size();
    return kColours[idx].resolve(isDark);
}

float measureTextWidth(IDWriteFactory* dwrite,
                       std::wstring_view text,
                       float fontSize,
                       bool mediumWeight,
                       float maxCap) {
    if (text.empty()) {
        return 0.0f;
    }
    if (!dwrite) {
        const float factor = mediumWeight ? 0.58f : 0.55f;
        return std::min(maxCap, static_cast<float>(text.size()) * (fontSize * factor));
    }
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
    const DWRITE_FONT_WEIGHT weight = mediumWeight ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_REGULAR;
    if (FAILED(dwrite->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, fontSize, L"", &fmt))) {
        return std::min(maxCap, static_cast<float>(text.size()) * (fontSize * 0.55f));
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt.Get(),
                                        maxCap + 64.0f, fontSize * 2.5f, &layout))) {
        return std::min(maxCap, static_cast<float>(text.size()) * (fontSize * 0.55f));
    }
    DWRITE_TEXT_METRICS tm{};
    layout->GetMetrics(&tm);
    return std::min(maxCap, std::ceil(tm.widthIncludingTrailingWhitespace));
}

void drawSingleLineText(ID2D1DeviceContext* ctx,
                        IDWriteFactory* dwrite,
                        ID2D1SolidColorBrush* brush,
                        std::wstring_view text,
                        const ChromeBox& rect,
                        float fontSize,
                        bool mediumWeight,
                        DWRITE_TEXT_ALIGNMENT align,
                        const D2D1_COLOR_F& color,
                        bool ellipsis) {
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
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (ellipsis) {
        DWRITE_TRIMMING trimming{};
        trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsisObj;
        if (SUCCEEDED(dwrite->CreateEllipsisTrimmingSign(fmt.Get(), &ellipsisObj))) {
            fmt->SetTrimming(&trimming, ellipsisObj.Get());
        }
    }
    brush->SetColor(color);
    ctx->DrawText(text.data(), static_cast<UINT32>(text.size()), fmt.Get(), toD2D(rect), brush,
                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void drawFaviconOrMonogram(ID2D1DeviceContext* ctx,
                           IDWriteFactory* dwrite,
                           ID2D1SolidColorBrush* brush,
                           ChromeBitmapCache& cache,
                           const engine::FaviconStore* favicons,
                           const ChromeBox& box,
                           std::string_view url,
                           std::string_view monogram,
                           float alpha,
                           bool isDark,
                           bool isPrivate,
                           bool asleep) {
    if (!ctx || !brush || box.empty()) {
        return;
    }
    const float effectiveAlpha = alpha * (asleep ? 0.45f : 1.0f);
    if (ID2D1Bitmap* bmp = cache.faviconBitmap(ctx, favicons, url, isDark, isPrivate)) {
        ctx->DrawBitmap(bmp, toD2D(box), effectiveAlpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        return;
    }
    const design::RGBA pillBg = design::Palette::wash.resolve(isDark).withAlpha(0.75f * effectiveAlpha);
    brush->SetColor(toColor(pillBg));
    const float r = std::max(3.0f, box.width() * 0.24f);
    ctx->FillRoundedRectangle(D2D1::RoundedRect(toD2D(box), r, r), brush);

    const std::wstring wMono = monogram.empty() ? L"•" : textkit::utf8ToWide(monogram);
    const design::RGBA fg = design::Palette::muted.resolve(isDark).withAlpha(effectiveAlpha);
    drawSingleLineText(ctx, dwrite, brush, wMono, box, std::max(8.5f, box.height() * 0.62f), true,
                       DWRITE_TEXT_ALIGNMENT_CENTER, toColor(fg), false);
}

void drawUnreadBadge(ID2D1DeviceContext* ctx,
                     IDWriteFactory* dwrite,
                     ID2D1SolidColorBrush* brush,
                     const ChromeBox& anchorIconBox,
                     std::string_view countText,
                     const design::RGBA& groundRingColor) {
    if (!ctx || !dwrite || !brush || countText.empty() || anchorIconBox.empty()) {
        return;
    }
    const float iconSize = anchorIconBox.width();
    const float fontSize = std::max(7.0f, iconSize * 0.45f);
    const float minSide = std::max(9.0f, iconSize * 0.70f);
    const std::wstring wideCount = textkit::utf8ToWide(countText);
    const float measured = measureTextWidth(dwrite, wideCount, fontSize, true, 64.0f);
    const float w = std::max(minSide, measured + 5.0f);
    const float h = minSide;
    const float right = anchorIconBox.right + iconSize * 0.15f;
    const float top = anchorIconBox.top - iconSize * 0.12f;
    const ChromeBox badge{right - w, top, right, top + h};
    const float r = h * 0.5f;

    brush->SetColor(toColor(design::RGBA{0.93f, 0.24f, 0.21f, 1.0f}));
    ctx->FillRoundedRectangle(D2D1::RoundedRect(toD2D(badge), r, r), brush);
    brush->SetColor(toColor(groundRingColor));
    ctx->DrawRoundedRectangle(D2D1::RoundedRect(toD2D(badge), r, r), brush, 1.5f);

    drawSingleLineText(ctx, dwrite, brush, wideCount, badge, fontSize, true, DWRITE_TEXT_ALIGNMENT_CENTER,
                       D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), false);
}

void drawPeekBadge(ID2D1DeviceContext* ctx,
                   ID2D1SolidColorBrush* brush,
                   const ChromeBox& anchorBox,
                   float badgeSize,
                   bool isDark) {
    if (!ctx || !brush || anchorBox.empty()) {
        return;
    }
    const ChromeBox circle{anchorBox.right - badgeSize, anchorBox.top, anchorBox.right, anchorBox.top + badgeSize};
    const D2D1_ELLIPSE ellipse =
        D2D1::Ellipse(D2D1::Point2F(circle.midX(), circle.midY()), badgeSize * 0.5f, badgeSize * 0.5f);
    brush->SetColor(toColor(design::Palette::ground.resolve(isDark)));
    ctx->FillEllipse(ellipse, brush);
    brush->SetColor(toColor(design::Palette::hairline.resolve(isDark)));
    ctx->DrawEllipse(ellipse, brush, 0.5f);

    const float dotR = std::max(1.8f, badgeSize * 0.18f);
    brush->SetColor(toColor(design::Palette::ink.resolve(isDark).withAlpha(0.7f)));
    ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(circle.midX(), circle.midY()), dotR, dotR), brush);
}

void drawCornerSpeaker(ID2D1DeviceContext* ctx,
                       ID2D1SolidColorBrush* brush,
                       const ChromeBox& rect,
                       bool muted,
                       bool isDark,
                       bool hovered) {
    if (!ctx || !brush || rect.empty()) {
        return;
    }
    const D2D1_ELLIPSE circle =
        D2D1::Ellipse(D2D1::Point2F(rect.midX(), rect.midY()), rect.width() * 0.5f, rect.height() * 0.5f);
    brush->SetColor(toColor(design::Palette::ground.resolve(isDark)));
    ctx->FillEllipse(circle, brush);
    brush->SetColor(toColor(hovered ? design::Palette::ink.resolve(isDark).withAlpha(0.28f)
                                    : design::Palette::hairline.resolve(isDark)));
    ctx->DrawEllipse(circle, brush, 0.5f);

    const float cx = rect.midX();
    const float cy = rect.midY();
    brush->SetColor(toColor(hovered ? design::Palette::ink.resolve(isDark) : design::Palette::muted.resolve(isDark)));
    // Minimal speaker cone + sound arc / slash
    ctx->FillRectangle(D2D1::RectF(cx - 2.6f, cy - 1.4f, cx - 0.5f, cy + 1.4f), brush);
    ctx->DrawLine(D2D1::Point2F(cx - 0.5f, cy - 2.6f), D2D1::Point2F(cx - 0.5f, cy + 2.6f), brush, 1.3f);
    if (muted) {
        ctx->DrawLine(D2D1::Point2F(cx - 2.8f, cy + 2.8f), D2D1::Point2F(cx + 2.8f, cy - 2.8f), brush, 1.15f);
    } else {
        ctx->DrawLine(D2D1::Point2F(cx + 1.4f, cy - 1.5f), D2D1::Point2F(cx + 2.2f, cy), brush, 1.1f);
        ctx->DrawLine(D2D1::Point2F(cx + 2.2f, cy), D2D1::Point2F(cx + 1.4f, cy + 1.5f), brush, 1.1f);
    }
}

void drawLoadingRing(ID2D1DeviceContext* ctx,
                     ID2D1SolidColorBrush* brush,
                     const ChromeBox& box,
                     double spinPhaseRadians,
                     const design::RGBA& color,
                     float strokeDip) {
    if (!ctx || !brush || box.empty()) {
        return;
    }
    const float cx = box.midX();
    const float cy = box.midY();
    const float r = std::max(2.5f, std::min(box.width(), box.height()) * 0.5f - strokeDip);

    brush->SetColor(toColor(color.withAlpha(color.a * 0.22f)));
    ctx->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush, strokeDip);

    brush->SetColor(toColor(color));
    constexpr int kSegments = 10;
    constexpr double kArcSpan = 4.7; // ~270 deg (`strokeEnd = 0.78`)
    for (int i = 0; i < kSegments; ++i) {
        const double a0 = spinPhaseRadians + (kArcSpan * static_cast<double>(i)) / kSegments;
        const double a1 = spinPhaseRadians + (kArcSpan * static_cast<double>(i + 1)) / kSegments;
        ctx->DrawLine(D2D1::Point2F(cx + static_cast<float>(std::cos(a0)) * r,
                                    cy + static_cast<float>(std::sin(a0)) * r),
                      D2D1::Point2F(cx + static_cast<float>(std::cos(a1)) * r,
                                    cy + static_cast<float>(std::sin(a1)) * r),
                      brush, strokeDip);
    }
}

void drawChevron(ID2D1DeviceContext* ctx,
                 ID2D1SolidColorBrush* brush,
                 const ChromeBox& box,
                 bool down,
                 float strokeDip,
                 const design::RGBA& color) {
    if (!ctx || !brush || box.empty()) {
        return;
    }
    const float cx = box.midX();
    const float cy = box.midY();
    const float arm = std::max(2.4f, std::min(box.width(), box.height()) * 0.30f);
    brush->SetColor(toColor(color));
    if (down) {
        ctx->DrawLine(D2D1::Point2F(cx - arm, cy - arm * 0.45f), D2D1::Point2F(cx, cy + arm * 0.55f), brush, strokeDip);
        ctx->DrawLine(D2D1::Point2F(cx, cy + arm * 0.55f), D2D1::Point2F(cx + arm, cy - arm * 0.45f), brush, strokeDip);
    } else {
        ctx->DrawLine(D2D1::Point2F(cx - arm * 0.45f, cy - arm), D2D1::Point2F(cx + arm * 0.55f, cy), brush, strokeDip);
        ctx->DrawLine(D2D1::Point2F(cx + arm * 0.55f, cy), D2D1::Point2F(cx - arm * 0.45f, cy + arm), brush, strokeDip);
    }
}

void drawCloseOrPutAwayButton(ID2D1DeviceContext* ctx,
                              ID2D1SolidColorBrush* brush,
                              const ChromeBox& iconBox,
                              bool putAwayMinus,
                              bool hovered,
                              bool fillCircle,
                              bool isDark,
                              float strokeScale) {
    if (!ctx || !brush || iconBox.empty()) {
        return;
    }
    const float cx = iconBox.midX();
    const float cy = iconBox.midY();
    const float r = std::min(iconBox.width(), iconBox.height()) * 0.5f;
    if (fillCircle || hovered) {
        const float bgAlpha = hovered ? 0.14f : 0.07f;
        brush->SetColor(toColor(design::Palette::ink.resolve(isDark).withAlpha(bgAlpha)));
        ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush);
    }
    const float arm = std::max(2.5f, r * 0.48f);
    const design::RGBA glyphColor = hovered ? design::Palette::ink.resolve(isDark)
                                            : design::Palette::muted.resolve(isDark);
    brush->SetColor(toColor(glyphColor));
    const float sw = 1.25f * strokeScale;
    if (putAwayMinus) {
        ctx->DrawLine(D2D1::Point2F(cx - arm, cy), D2D1::Point2F(cx + arm, cy), brush, sw);
    } else {
        ctx->DrawLine(D2D1::Point2F(cx - arm, cy - arm), D2D1::Point2F(cx + arm, cy + arm), brush, sw);
        ctx->DrawLine(D2D1::Point2F(cx + arm, cy - arm), D2D1::Point2F(cx - arm, cy + arm), brush, sw);
    }
}

void drawSymbolDoor(ID2D1DeviceContext* ctx,
                    IDWriteFactory* dwrite,
                    ID2D1SolidColorBrush* brush,
                    const ChromeBox& box,
                    std::wstring_view glyphText,
                    bool active,
                    bool hovered,
                    bool dimmed,
                    const std::optional<design::RGBA>& tint,
                    bool isDark,
                    bool isFrameSurface,
                    float radius) {
    if (!ctx || !brush || box.empty()) {
        return;
    }
    const auto& greys = isFrameSurface ? design::Greys::frameGround() : design::Greys::whiteGround();
    if (tint.has_value()) {
        const float bgAlpha = active ? 0.18f : (hovered ? 0.24f : 0.14f);
        brush->SetColor(toColor(tint->withAlpha(bgAlpha)));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(toD2D(box), radius, radius), brush);
    } else if (active) {
        brush->SetColor(toColor(greys.wash.resolve(isDark)));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(toD2D(box), radius, radius), brush);
    } else if (hovered) {
        brush->SetColor(toColor(greys.hover.resolve(isDark)));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(toD2D(box), radius, radius), brush);
    }

    design::RGBA fg = tint.has_value()
                          ? *tint
                          : (active ? design::Palette::ink.resolve(isDark)
                                    : (hovered ? design::Palette::ink.resolve(isDark).withAlpha(0.88f)
                                               : design::Palette::ink.resolve(isDark).withAlpha(isDark ? 0.66f : 0.60f)));
    if (dimmed) {
        fg = fg.withAlpha(fg.a * 0.48f);
    }

    auto makeRoundStroke = [&](ID2D1Factory* factory) -> Microsoft::WRL::ComPtr<ID2D1StrokeStyle> {
        if (!factory) {
            return {};
        }
        Microsoft::WRL::ComPtr<ID2D1StrokeStyle> style;
        const D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND, 10.0f,
            D2D1_DASH_STYLE_SOLID, 0.0f);
        factory->CreateStrokeStyle(props, nullptr, 0, &style);
        return style;
    };

    if (glyphText == L"‹" || glyphText == L"›" || glyphText == L"↻" || glyphText == L"✕" || glyphText == L"◧") {
        Microsoft::WRL::ComPtr<ID2D1Factory> factory;
        ctx->GetFactory(&factory);
        const auto roundStroke = makeRoundStroke(factory.Get());
        brush->SetColor(toColor(fg));
        const float cx = box.midX();
        const float cy = box.midY();

        if (glyphText == L"‹" || glyphText == L"›") {
            const float dir = (glyphText == L"‹") ? -1.0f : 1.0f;
            const float armY = 4.6f;
            const float xTip = cx + dir * 2.5f;
            const float xBack = cx - dir * 2.1f;
            const float sw = 1.65f;
            ctx->DrawLine(D2D1::Point2F(xBack, cy - armY), D2D1::Point2F(xTip, cy), brush, sw, roundStroke.Get());
            ctx->DrawLine(D2D1::Point2F(xTip, cy), D2D1::Point2F(xBack, cy + armY), brush, sw, roundStroke.Get());
            return;
        }
        if (glyphText == L"✕") {
            const float arm = 4.2f;
            const float sw = 1.65f;
            ctx->DrawLine(D2D1::Point2F(cx - arm, cy - arm), D2D1::Point2F(cx + arm, cy + arm), brush, sw,
                          roundStroke.Get());
            ctx->DrawLine(D2D1::Point2F(cx + arm, cy - arm), D2D1::Point2F(cx - arm, cy + arm), brush, sw,
                          roundStroke.Get());
            return;
        }
        if (glyphText == L"◧") {
            const float halfW = 6.5f;
            const float halfH = 5.2f;
            const float sw = 1.45f;
            ctx->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(cx - halfW, cy - halfH, cx + halfW, cy + halfH), 2.2f, 2.2f), brush, sw,
                roundStroke.Get());
            ctx->DrawLine(D2D1::Point2F(cx - 2.0f, cy - halfH), D2D1::Point2F(cx - 2.0f, cy + halfH), brush, sw,
                          roundStroke.Get());
            return;
        }
        if (glyphText == L"↻" && factory) {
            constexpr float kPi = 3.1415926535f;
            const float r = 5.4f;
            const float sw = 1.65f;
            const float a0 = 18.0f * kPi / 180.0f;
            const float a1 = -48.0f * kPi / 180.0f;
            const D2D1_POINT_2F pStart{cx + r * std::cos(a0), cy + r * std::sin(a0)};
            const D2D1_POINT_2F pEnd{cx + r * std::cos(a1), cy + r * std::sin(a1)};
            Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
            Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
                sink->BeginFigure(pStart, D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(pEnd, D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                              D2D1_ARC_SIZE_LARGE));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                ctx->DrawGeometry(geo.Get(), brush, sw, roundStroke.Get());
            }
            const float tx = -std::sin(a1);
            const float ty = std::cos(a1);
            const float barbLen = 3.4f;
            auto drawBarb = [&](float rotDeg) {
                const float rad = rotDeg * kPi / 180.0f;
                const float cs = std::cos(rad);
                const float sn = std::sin(rad);
                const float bx = (-tx * cs + ty * sn) * barbLen;
                const float by = (-tx * sn - ty * cs) * barbLen;
                ctx->DrawLine(pEnd, D2D1::Point2F(pEnd.x + bx, pEnd.y + by), brush, sw, roundStroke.Get());
            };
            drawBarb(46.0f);
            drawBarb(-46.0f);
            return;
        }
    }

    drawSingleLineText(ctx, dwrite, brush, glyphText, box, 12.0f, true, DWRITE_TEXT_ALIGNMENT_CENTER, toColor(fg),
                       false);
}

void drawLogomark(ID2D1DeviceContext* ctx,
                  ID2D1SolidColorBrush* brush,
                  const ChromeBox& box,
                  bool hovered,
                  bool isDark) {
    if (!ctx || !brush || box.empty()) {
        return;
    }
    const auto fit = design::Logomark::aspectFit(box.left, box.top, box.width(), box.height());
    if (fit.scale <= 0.0f) {
        return;
    }
    Microsoft::WRL::ComPtr<ID2D1Factory> factory;
    ctx->GetFactory(&factory);
    if (!factory) {
        return;
    }
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) {
        return;
    }
    sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
    auto mapPt = [&](float x, float y) -> D2D1_POINT_2F {
        return D2D1::Point2F(fit.offsetX + x * fit.scale, fit.offsetY + y * fit.scale);
    };
    D2D1_POINT_2F cur{0.0f, 0.0f};
    bool inFigure = false;
    for (const auto& cmd : design::Logomark::commands()) {
        switch (cmd.op) {
        case 'M':
            if (cmd.numbers.size() >= 2) {
                if (inFigure) {
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                }
                cur = mapPt(cmd.numbers[0], cmd.numbers[1]);
                sink->BeginFigure(cur, D2D1_FIGURE_BEGIN_FILLED);
                inFigure = true;
            }
            break;
        case 'L':
            if (inFigure && cmd.numbers.size() >= 2) {
                cur = mapPt(cmd.numbers[0], cmd.numbers[1]);
                sink->AddLine(cur);
            }
            break;
        case 'H':
            if (inFigure && !cmd.numbers.empty()) {
                cur.x = fit.offsetX + cmd.numbers[0] * fit.scale;
                sink->AddLine(cur);
            }
            break;
        case 'V':
            if (inFigure && !cmd.numbers.empty()) {
                cur.y = fit.offsetY + cmd.numbers[0] * fit.scale;
                sink->AddLine(cur);
            }
            break;
        case 'C':
            if (inFigure && cmd.numbers.size() >= 6) {
                const D2D1_POINT_2F p1 = mapPt(cmd.numbers[0], cmd.numbers[1]);
                const D2D1_POINT_2F p2 = mapPt(cmd.numbers[2], cmd.numbers[3]);
                cur = mapPt(cmd.numbers[4], cmd.numbers[5]);
                sink->AddBezier(D2D1::BezierSegment(p1, p2, cur));
            }
            break;
        case 'Z':
            if (inFigure) {
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                inFigure = false;
            }
            break;
        default:
            break;
        }
    }
    if (inFigure) {
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
    }
    if (FAILED(sink->Close())) {
        return;
    }
    const design::RGBA col = design::Palette::ink.resolve(isDark).withAlpha(hovered ? 0.94f : 0.78f);
    brush->SetColor(toColor(col));
    ctx->FillGeometry(geo.Get(), brush);
}

std::string firstUpperLetter(std::string_view name) {
    const std::wstring w = textkit::utf8ToWide(name);
    for (wchar_t ch : w) {
        if (!std::iswspace(ch)) {
            const wchar_t up = static_cast<wchar_t>(std::towupper(ch));
            return textkit::wideCharToUtf8(up);
        }
    }
    return "G";
}

} // namespace TabChromeDraw

ChromeBox TabGroupView::computeVerticalHeading(float colLeft, float colRight, float topY, bool compact) noexcept {
    const float h = compact ? compactHeight : verticalHeight;
    return ChromeBox{colLeft, topY, std::max(colLeft, colRight), topY + h};
}

float TabGroupView::measureHorizontalHeadingWidth(IDWriteFactory* dwrite,
                                                  const models::TabGroup& group,
                                                  bool numbered) {
    const std::wstring labelW = textkit::utf8ToWide(group.name.empty() ? "Group" : group.name);
    const float textW = TabChromeDraw::measureTextWidth(dwrite, labelW, 12.5f, true, 160.0f);
    return TabStripMetrics::groupHeadingWidth(textW, numbered);
}

TabGroupView::KeepLineLayout TabGroupView::computeKeepLine(float left,
                                                           float right,
                                                           float topY,
                                                           bool rowHovered,
                                                           bool clearEnabled) noexcept {
    KeepLineLayout out;
    out.visible = true;
    out.totalRect = ChromeBox{left, topY, std::max(left, right), topY + design::Metrics::keepLineHeight};
    const float lineY = std::floor(out.totalRect.midY()) + 0.5f;
    const float clearW = (rowHovered && clearEnabled) ? 48.0f : 0.0f;
    if (clearW > 0.0f) {
        out.clearButtonRect = ChromeBox{std::max(left + 10.0f, right - 10.0f - clearW), topY + 1.0f,
                                        std::max(left + 10.0f, right - 10.0f),
                                        topY + design::Metrics::keepLineHeight - 1.0f};
        out.lineRect = ChromeBox{left + 10.0f, lineY, std::max(left + 10.0f, out.clearButtonRect.left - 6.0f),
                                 lineY + 1.0f};
    } else {
        out.lineRect = ChromeBox{left + 10.0f, lineY, std::max(left + 10.0f, right - 10.0f), lineY + 1.0f};
    }
    return out;
}

void TabGroupView::renderVerticalGroupBackdrop(ID2D1DeviceContext* ctx,
                                               ID2D1SolidColorBrush* brush,
                                               const ChromeBox& bandRect,
                                               std::optional<int> colourIndex,
                                               bool isDark,
                                               bool compact,
                                               bool empty) {
    if (!ctx || !brush || bandRect.empty() || !colourIndex.has_value()) {
        return;
    }
    const design::RGBA accent = TabChromeDraw::spaceAccentColor(*colourIndex, isDark);
    const float alpha = empty ? (isDark ? 0.14f : 0.10f) : (isDark ? 0.16f : 0.11f);
    brush->SetColor(TabChromeDraw::toColor(accent.withAlpha(alpha)));
    const float r = compact ? compactCorner : verticalCorner;
    ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(bandRect), r, r), brush);
}

void TabGroupView::renderVerticalHeading(ID2D1DeviceContext* ctx,
                                         IDWriteFactory* dwrite,
                                         ID2D1SolidColorBrush* brush,
                                         const GroupVisualItem& item,
                                         bool compact,
                                         bool highContrastText,
                                         bool isDark,
                                         bool isFrameSurface,
                                         InlineTextField* inlineEditor) {
    if (!ctx || !dwrite || !brush || item.headingRect.empty()) {
        return;
    }
    const auto& greys = isFrameSurface ? design::Greys::frameGround() : design::Greys::whiteGround();
    const float radius = compact ? compactCorner : verticalCorner;

    if (item.isDropTarget) {
        brush->SetColor(TabChromeDraw::toColor(greys.wash.resolve(isDark)));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(item.headingRect), radius, radius), brush);
    } else if (compact) {
        const design::RGBA bg = item.isHovered ? greys.hover.resolve(isDark) : greys.tile.resolve(isDark);
        brush->SetColor(TabChromeDraw::toColor(bg));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(item.headingRect), radius, radius), brush);
    } else if (item.isHovered) {
        brush->SetColor(TabChromeDraw::toColor(greys.hover.resolve(isDark)));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(item.headingRect), radius, radius), brush);
    }

    const design::RGBA titleColor =
        highContrastText ? design::Palette::ink.resolve(isDark)
                         : (item.isHovered ? design::Palette::ink.resolve(isDark).withAlpha(0.7f)
                                           : design::Palette::muted.resolve(isDark));

    if (compact) {
        const std::wstring letter =
            textkit::utf8ToWide(TabChromeDraw::firstUpperLetter(item.group.name));
        const float midX = item.headingRect.midX();
        const ChromeBox letterBox{item.headingRect.left + 2.0f, item.headingRect.top, midX + 2.0f,
                                  item.headingRect.bottom};
        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, letter, letterBox, 9.5f, true,
                                          DWRITE_TEXT_ALIGNMENT_CENTER, TabChromeDraw::toColor(titleColor), false);
        const ChromeBox chevBox{midX + 1.0f, item.headingRect.top + 3.0f, item.headingRect.right - 2.0f,
                                item.headingRect.bottom - 3.0f};
        TabChromeDraw::drawChevron(ctx, brush, chevBox, !item.group.collapsed, 1.25f, titleColor);
        return;
    }

    const float padL = item.headingRect.left + 10.0f;
    float rightLimit = item.headingRect.right - 8.0f;

    // In vertical full sidebar, collapse chevron is visible on hover (matching Side.swift / TabGroups.swift).
    if (item.isHovered || item.group.collapsed) {
        const ChromeBox chevBox{rightLimit - 12.0f, item.headingRect.midY() - 6.0f, rightLimit,
                                item.headingRect.midY() + 6.0f};
        const design::RGBA chevCol = item.isHovered ? titleColor : titleColor.withAlpha(0.0f);
        if (item.isHovered) {
            TabChromeDraw::drawChevron(ctx, brush, chevBox, !item.group.collapsed, 1.3f, chevCol);
        }
        rightLimit -= 16.0f;
    }

    if (item.shortcutNumber.has_value()) {
        const std::wstring badge = std::to_wstring(*item.shortcutNumber);
        const ChromeBox numBox{rightLimit - 14.0f, item.headingRect.top, rightLimit, item.headingRect.bottom};
        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, badge, numBox, 11.0f, true,
                                          DWRITE_TEXT_ALIGNMENT_CENTER,
                                          TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.65f)),
                                          false);
        rightLimit -= 16.0f;
    }

    const ChromeBox textBox{padL, item.headingRect.top, std::max(padL, rightLimit), item.headingRect.bottom};
    if (item.editingName && inlineEditor) {
        inlineEditor->render(ctx, dwrite, brush, TabChromeDraw::toD2D(textBox), 12.5f, L"Group name",
                             TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)),
                             TabChromeDraw::toColor(design::Palette::muted.resolve(isDark)),
                             TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.14f)),
                             TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)));
    } else {
        const std::wstring wName = textkit::utf8ToWide(item.group.name.empty() ? "Group" : item.group.name);
        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, wName, textBox, 12.5f, true,
                                          DWRITE_TEXT_ALIGNMENT_LEADING, TabChromeDraw::toColor(titleColor), true);
    }
}

void TabGroupView::renderIconGroupBracket(ID2D1DeviceContext* ctx,
                                          ID2D1SolidColorBrush* brush,
                                          const ChromeBox& bracketRect,
                                          bool collapsed,
                                          bool isDark) {
    if (!ctx || !brush || collapsed || bracketRect.empty()) {
        return;
    }
    brush->SetColor(TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.18f)));
    const float r = std::min(bracketRect.width(), bracketRect.height()) * 0.5f;
    ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(bracketRect), r, r), brush);
}

void TabGroupView::renderHorizontalBand(ID2D1DeviceContext* ctx,
                                        ID2D1SolidColorBrush* brush,
                                        const ChromeBox& pieceRect,
                                        std::optional<int> colourIndex,
                                        bool firstPiece,
                                        bool lastPiece,
                                        bool isDark,
                                        bool isFrameSurface) {
    if (!ctx || !brush || pieceRect.empty()) {
        return;
    }
    const auto& greys = isFrameSurface ? design::Greys::frameGround() : design::Greys::whiteGround();
    const design::RGBA fill = colourIndex.has_value()
                                  ? TabChromeDraw::spaceAccentColor(*colourIndex, isDark).withAlpha(isDark ? 0.16f : 0.11f)
                                  : greys.tile.resolve(isDark);
    brush->SetColor(TabChromeDraw::toColor(fill));

    ChromeBox extended = pieceRect;
    if (!lastPiece) {
        extended.right += design::Metrics::tabGap;
    }
    const float r = verticalCorner;
    if (firstPiece && lastPiece) {
        ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(extended), r, r), brush);
        return;
    }
    // Paint core fill and carve smooth outer corners via base fill + inner square overlaps (`UnevenRoundedRectangle`).
    if (firstPiece) {
        ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(extended), r, r), brush);
        ChromeBox rightHalf{std::max(extended.left, extended.right - r), extended.top, extended.right, extended.bottom};
        ctx->FillRectangle(TabChromeDraw::toD2D(rightHalf), brush);
    } else if (lastPiece) {
        ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(extended), r, r), brush);
        ChromeBox leftHalf{extended.left, extended.top, std::min(extended.right, extended.left + r), extended.bottom};
        ctx->FillRectangle(TabChromeDraw::toD2D(leftHalf), brush);
    } else {
        ctx->FillRectangle(TabChromeDraw::toD2D(extended), brush);
    }
}

void TabGroupView::renderHorizontalHeading(ID2D1DeviceContext* ctx,
                                           IDWriteFactory* dwrite,
                                           ID2D1SolidColorBrush* brush,
                                           const GroupVisualItem& item,
                                           bool highContrastText,
                                           bool isDark,
                                           bool isFrameSurface,
                                           InlineTextField* inlineEditor) {
    if (!ctx || !dwrite || !brush || item.headingRect.empty()) {
        return;
    }
    const auto& greys = isFrameSurface ? design::Greys::frameGround() : design::Greys::whiteGround();
    if (item.isDropTarget) {
        brush->SetColor(TabChromeDraw::toColor(greys.wash.resolve(isDark)));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(item.headingRect), verticalCorner, verticalCorner),
                                  brush);
    } else if (item.isHovered && item.group.collapsed) {
        brush->SetColor(TabChromeDraw::toColor(greys.hover.resolve(isDark)));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(item.headingRect), verticalCorner, verticalCorner),
                                  brush);
    }

    const design::RGBA titleColor =
        highContrastText ? design::Palette::ink.resolve(isDark)
                         : (item.isHovered ? design::Palette::ink.resolve(isDark).withAlpha(0.7f)
                                           : design::Palette::muted.resolve(isDark));
    const float padL = item.headingRect.left + 10.0f;
    float rightLimit = item.headingRect.right - 8.0f;

    const ChromeBox chevBox{rightLimit - 10.0f, item.headingRect.midY() - 5.0f, rightLimit,
                            item.headingRect.midY() + 5.0f};
    TabChromeDraw::drawChevron(ctx, brush, chevBox, !item.group.collapsed, 1.3f, titleColor);
    rightLimit -= 14.0f;

    if (item.shortcutNumber.has_value()) {
        const std::wstring badge = std::to_wstring(*item.shortcutNumber);
        const ChromeBox numBox{rightLimit - 12.0f, item.headingRect.top, rightLimit, item.headingRect.bottom};
        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, badge, numBox, 11.0f, true,
                                          DWRITE_TEXT_ALIGNMENT_CENTER,
                                          TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.65f)),
                                          false);
        rightLimit -= 14.0f;
    }

    const ChromeBox textBox{padL, item.headingRect.top, std::max(padL, rightLimit), item.headingRect.bottom};
    if (item.editingName && inlineEditor) {
        inlineEditor->render(ctx, dwrite, brush, TabChromeDraw::toD2D(textBox), 12.5f, L"Group name",
                             TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)),
                             TabChromeDraw::toColor(design::Palette::muted.resolve(isDark)),
                             TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.14f)),
                             TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)));
    } else {
        const std::wstring wName = textkit::utf8ToWide(item.group.name.empty() ? "Group" : item.group.name);
        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, wName, textBox, 12.5f, true,
                                          DWRITE_TEXT_ALIGNMENT_LEADING, TabChromeDraw::toColor(titleColor), true);
    }
}

void TabGroupView::renderKeepLine(ID2D1DeviceContext* ctx,
                                  IDWriteFactory* dwrite,
                                  ID2D1SolidColorBrush* brush,
                                  const KeepLineLayout& keep,
                                  bool clearEnabled,
                                  bool isDark) {
    if (!ctx || !brush || !keep.visible) {
        return;
    }
    brush->SetColor(TabChromeDraw::toColor(design::Palette::hairline.resolve(isDark)));
    ctx->FillRectangle(TabChromeDraw::toD2D(keep.lineRect), brush);

    if (clearEnabled && !keep.clearButtonRect.empty() && dwrite) {
        const design::RGBA col = keep.clearHovered ? design::Palette::ink.resolve(isDark)
                                                   : design::Palette::muted.resolve(isDark);
        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, L"↓ Clear", keep.clearButtonRect, 11.0f, false,
                                          DWRITE_TEXT_ALIGNMENT_CENTER, TabChromeDraw::toColor(col), false);
    }
}

std::optional<core::GroupDropTarget> TabGroupView::resolveGroupDrop(float xDip,
                                                                    float yDip,
                                                                    const std::vector<core::GroupFrame>& frames,
                                                                    const std::vector<models::TabGroup>& groups,
                                                                    std::string_view excludingTabId,
                                                                    bool vertical) {
    return core::TabChromeState::resolveGroupDrop(xDip, yDip, frames, groups, excludingTabId, vertical);
}

std::optional<core::LooseDropTarget> TabGroupView::resolveGroupLeavingDrop(
    float xDip,
    float yDip,
    const std::vector<core::GroupMemberFrame>& looseFrames,
    const std::vector<core::GroupFrame>& groupFrames,
    const std::vector<models::TabGroup>& groups,
    std::string_view excludingTabId,
    bool vertical) {
    return core::TabChromeState::resolveGroupLeavingDrop(xDip, yDip, looseFrames, groupFrames, groups, excludingTabId,
                                                         vertical);
}

} // namespace search::ui
