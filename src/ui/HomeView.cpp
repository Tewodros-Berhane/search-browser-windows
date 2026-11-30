#include "ui/HomeView.hpp"

#include "core/Address.hpp"
#include "core/DesignTokens.hpp"
#include "core/Fuzzy.hpp"

#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cwctype>

namespace search::ui {

namespace {

using textkit::utf8ToWide;

D2D1_COLOR_F toD2D(const design::RGBA& c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

bool pointInRect(float x, float y, const D2D1_RECT_F& r) noexcept {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

float measureChipTextDip(IDWriteFactory* dwrite, const std::wstring& text, float fontSize) {
    if (text.empty()) return 0.0f;
    if (!dwrite) {
        return std::min(HomeView::tileMaxLabelWidth, static_cast<float>(text.size()) * (fontSize * 0.56f));
    }
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                        fontSize, L"", &fmt))) {
        return std::min(HomeView::tileMaxLabelWidth, static_cast<float>(text.size()) * (fontSize * 0.56f));
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt.Get(),
                                        1000.0f, 30.0f, &layout))) {
        return std::min(HomeView::tileMaxLabelWidth, static_cast<float>(text.size()) * (fontSize * 0.56f));
    }
    DWRITE_TEXT_METRICS tm{};
    layout->GetMetrics(&tm);
    return std::min(HomeView::tileMaxLabelWidth, std::ceil(tm.widthIncludingTrailingWhitespace));
}

char firstAlnumChar(std::string_view text) noexcept {
    for (unsigned char c : text) {
        if (std::isalnum(c)) return static_cast<char>(std::toupper(c));
    }
    return '\0';
}

} // namespace

HomeLayout HomeView::computeLayout(const D2D1_RECT_F& stageDip,
                                   const core::Preferences& prefs,
                                   const core::Bookmarks& bookmarks,
                                   bool activeIsBlank,
                                   bool typedIsEmpty,
                                   bool isPrivate,
                                   IDWriteFactory* dwrite) {
    HomeLayout out;
    if (!activeIsBlank || !typedIsEmpty) return out;

    const float stageW = std::max(0.0f, stageDip.right - stageDip.left);
    const float stageH = std::max(0.0f, stageDip.bottom - stageDip.top);
    const float blockW = std::min(gridMaxWidth, std::max(0.0f, stageW - 28.0f));
    const float blockLeft = stageDip.left + (stageW - blockW) * 0.5f;

    if (prefs.homeTiles()) {
        out.showsTiles = true;
        const auto tiles = bookmarks.tiles();
        const float topY = stageDip.top + std::max(0.0f, stageH * 0.5f - 30.0f + 25.0f + 14.0f);
        const float maxBottom = stageDip.bottom - 16.0f;

        struct RawChip {
            bool isAdd = false;
            core::HomeTile tile;
            float width = 0.0f;
        };
        std::vector<RawChip> raw;
        raw.reserve(tiles.size() + 1);
        for (const auto& t : tiles) {
            const float tw = measureChipTextDip(dwrite, utf8ToWide(t.title), 12.0f);
            // 10 padL + 14 icon + 6 gap + tw + 10 padR
            const float w = 10.0f + tileIconSize + 6.0f + tw + 10.0f;
            raw.push_back(RawChip{false, t, w});
        }
        if (!isPrivate && tiles.size() < core::Bookmarks::maxHomeTiles) {
            const float addTextW = measureChipTextDip(dwrite, L"Add", 12.0f);
            raw.push_back(RawChip{true, {}, 10.0f + 10.0f + 5.0f + addTextW + 10.0f});
        }

        // Group into centered wrapping rows (`ChipFlow` parity)
        std::vector<std::vector<RawChip>> rows;
        std::vector<float> rowWidths;
        for (auto& chip : raw) {
            if (rows.empty() || rowWidths.back() + tileGap + chip.width > blockW) {
                rows.push_back({chip});
                rowWidths.push_back(chip.width);
            } else {
                rows.back().push_back(chip);
                rowWidths.back() += tileGap + chip.width;
            }
        }

        float y = topY;
        for (size_t r = 0; r < rows.size(); ++r) {
            if (y + tileHeight > maxBottom) break;
            float x = blockLeft + std::max(0.0f, (blockW - rowWidths[r]) * 0.5f);
            for (const auto& c : rows[r]) {
                D2D1_RECT_F rect{x, y, x + c.width, y + tileHeight};
                D2D1_RECT_F remRect{rect.right - tileRemoveSize + 4.0f,
                                    rect.top - 5.0f,
                                    rect.right + 4.0f,
                                    rect.top - 5.0f + tileRemoveSize};
                out.tileChips.push_back(HomeTileChipLayout{c.isAdd, c.tile, rect, remRect});
                x += c.width + tileGap;
            }
            y += tileHeight + tileGap;
        }
        return out;
    }

    if (prefs.homeGrid()) {
        const auto sites = bookmarks.homeSites();
        if (sites.empty()) return out;
        out.showsGrid = true;
        const float topY = stageDip.top + std::max(0.0f, stageH * 0.5f - 30.0f + 25.0f + 10.0f);
        constexpr int cols = 4;
        const float colW = (blockW - (cols - 1) * gridGap) / cols;

        for (size_t i = 0; i < sites.size(); ++i) {
            const size_t r = i / cols;
            const size_t c = i % cols;
            const float x = blockLeft + static_cast<float>(c) * (colW + gridGap);
            const float y = topY + static_cast<float>(r) * (gridCardHeight + gridGap);
            out.gridCells.push_back(HomeGridCellLayout{
                sites[i], D2D1::RectF(x, y, x + colW, y + gridCardHeight)});
        }
    }
    return out;
}

ID2D1Bitmap* HomeView::loadCustomImageBitmap(ID2D1DeviceContext* ctx, const std::string& path) {
    if (!ctx || path.empty()) return nullptr;
    if (cachedCtx_ != ctx) {
        cachedBgBitmap_.Reset();
        faviconCache_.clear();
        cachedCtx_ = ctx;
    }
    if (cachedBgImagePath_ == path && cachedBgBitmap_) return cachedBgBitmap_.Get();

    cachedBgImagePath_ = path;
    cachedBgBitmap_.Reset();

    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(utf8ToWide(path).c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, &dec)) || !dec) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame)) || !frame) return nullptr;
    Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return nullptr;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }
    ctx->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &cachedBgBitmap_);
    return cachedBgBitmap_.Get();
}

ID2D1Bitmap* HomeView::faviconBitmap(ID2D1DeviceContext* ctx,
                                     const engine::DecodedIcon& icon,
                                     const std::string& key) {
    if (!ctx || icon.bgraPremul.empty()) return nullptr;
    if (cachedCtx_ != ctx) {
        faviconCache_.clear();
        cachedBgBitmap_.Reset();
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

void HomeView::renderBackdrop(ID2D1DeviceContext* ctx,
                              const D2D1_RECT_F& stageDip,
                              const core::Preferences& prefs,
                              bool isDark) {
    if (!ctx) return;
    const auto bg = core::HomeTheme::resolve(prefs.homeTheme(), prefs.homeTuning(), prefs.homeThemeImage(), isDark);
    const design::RGBA ground = design::Palette::ground.resolve(isDark);

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush;
    ctx->CreateSolidColorBrush(toD2D(bg.colorA), &solidBrush);
    if (!solidBrush) return;

    if (bg.kind == core::HomeThemeKind::Off || bg.kind == core::HomeThemeKind::Solid) {
        ctx->FillRectangle(stageDip, solidBrush.Get());
        return;
    }

    if (bg.kind == core::HomeThemeKind::Gradient) {
        const float cx = (stageDip.left + stageDip.right) * 0.5f;
        const float cy = (stageDip.top + stageDip.bottom) * 0.5f;
        const float half = std::max(stageDip.right - stageDip.left, stageDip.bottom - stageDip.top) * 0.5f;
        const float rad = static_cast<float>(bg.angleDeg * 3.141592653589793 / 180.0);
        const float dx = std::cos(rad) * half;
        const float dy = std::sin(rad) * half;

        D2D1_GRADIENT_STOP stops[2] = {
            {0.0f, toD2D(bg.colorA)},
            {1.0f, toD2D(bg.colorB)},
        };
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stopColl;
        if (SUCCEEDED(ctx->CreateGradientStopCollection(stops, 2, &stopColl))) {
            Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> grad;
            if (SUCCEEDED(ctx->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx - dx, cy - dy),
                                                        D2D1::Point2F(cx + dx, cy + dy)),
                    stopColl.Get(), &grad))) {
                ctx->FillRectangle(stageDip, grad.Get());
                return;
            }
        }
        ctx->FillRectangle(stageDip, solidBrush.Get());
        return;
    }

    // Custom wallpaper image aspect-fill + intensity veil
    ctx->FillRectangle(stageDip, solidBrush.Get());
    if (ID2D1Bitmap* bmp = loadCustomImageBitmap(ctx, bg.customImagePath)) {
        const D2D1_SIZE_F bmpSz = bmp->GetSize();
        const float stageW = std::max(1.0f, stageDip.right - stageDip.left);
        const float stageH = std::max(1.0f, stageDip.bottom - stageDip.top);
        const float scale = std::max(stageW / std::max(1.0f, bmpSz.width),
                                     stageH / std::max(1.0f, bmpSz.height));
        const float drawW = bmpSz.width * scale;
        const float drawH = bmpSz.height * scale;
        const D2D1_RECT_F dest = D2D1::RectF(
            stageDip.left + (stageW - drawW) * 0.5f,
            stageDip.top + (stageH - drawH) * 0.5f,
            stageDip.left + (stageW + drawW) * 0.5f,
            stageDip.top + (stageH + drawH) * 0.5f);
        ctx->PushAxisAlignedClip(stageDip, D2D1_ANTIALIAS_MODE_ALIASED);
        ctx->DrawBitmap(bmp, dest);
        if (bg.intensity < 0.999) {
            solidBrush->SetColor(toD2D(ground.withAlpha(static_cast<float>(1.0 - bg.intensity))));
            ctx->FillRectangle(stageDip, solidBrush.Get());
        }
        ctx->PopAxisAlignedClip();
    }
}

void HomeView::renderContent(ID2D1DeviceContext* ctx,
                             IDWriteFactory* dwrite,
                             const D2D1_RECT_F& stageDip,
                             const core::Preferences& prefs,
                             const core::Bookmarks& bookmarks,
                             const engine::FaviconStore* favicons,
                             bool activeIsBlank,
                             bool typedIsEmpty,
                             bool isPrivate,
                             bool isDark) {
    if (!ctx || !dwrite) return;
    lastStageDip_ = stageDip;
    lastLayout_ = computeLayout(stageDip, prefs, bookmarks, activeIsBlank, typedIsEmpty, isPrivate, dwrite);
    if (!lastLayout_.showsGrid && !lastLayout_.showsTiles) return;

    const bool themed = core::HomeTheme::isBehind(prefs.homeTheme(), prefs.homeThemeImage());
    const design::RGBA ground = design::Palette::ground.resolve(isDark);
    const design::RGBA ink = design::Palette::ink.resolve(isDark);
    const design::RGBA muted = design::Palette::muted.resolve(isDark);
    const design::RGBA hairline = design::Palette::hairline.resolve(isDark);

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    ctx->CreateSolidColorBrush(toD2D(ink), &brush);
    if (!brush) return;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt12;
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             12.0f, L"", &fmt12);
    if (fmt12) {
        fmt12->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt12->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
        dwrite->CreateEllipsisTrimmingSign(fmt12.Get(), &ellipsis);
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        fmt12->SetTrimming(&trim, ellipsis.Get());
    }

    if (lastLayout_.showsGrid) {
        if (fmt12) fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        for (size_t i = 0; i < lastLayout_.gridCells.size(); ++i) {
            const auto& cell = lastLayout_.gridCells[i];
            const bool hovered = (static_cast<int>(i) == hoveredChipIndex_);
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(cell.rect, gridCardRadius, gridCardRadius);
            brush->SetColor(toD2D(themed ? ground.withAlpha(hovered ? 0.92f : 0.82f)
                                         : (hovered ? design::Palette::hover.resolve(isDark) : ground)));
            ctx->FillRoundedRectangle(rr, brush.Get());
            brush->SetColor(toD2D(hairline));
            ctx->DrawRoundedRectangle(rr, brush.Get(), 1.0f);

            if (fmt12) {
                const std::wstring w = utf8ToWide(core::Bookmarks::label(cell.bookmark));
                const D2D1_RECT_F tRect = D2D1::RectF(cell.rect.left + 10.0f, cell.rect.top,
                                                      cell.rect.right - 10.0f, cell.rect.bottom);
                brush->SetColor(toD2D(muted));
                ctx->DrawText(w.c_str(), static_cast<UINT32>(w.size()), fmt12.Get(), tRect, brush.Get());
            }
        }
        return;
    }

    // Rich HomeTiles chips
    if (fmt12) fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    Microsoft::WRL::ComPtr<IDWriteTextFormat> badgeFmt;
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             9.0f, L"", &badgeFmt);
    if (badgeFmt) {
        badgeFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        badgeFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    for (size_t i = 0; i < lastLayout_.tileChips.size(); ++i) {
        const auto& chip = lastLayout_.tileChips[i];
        const bool hot = (static_cast<int>(i) == hoveredChipIndex_) ||
                         (focusedChipIndex_ && *focusedChipIndex_ == static_cast<int>(i));
        const float capR = tileHeight * 0.5f;
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(chip.rect, capR, capR);

        if (themed) {
            brush->SetColor(toD2D(ground.withAlpha(0.82f)));
            ctx->FillRoundedRectangle(rr, brush.Get());
        }
        const float fillAlpha = hot ? 0.07f : (chip.isAddButton ? 0.02f : 0.035f);
        brush->SetColor(toD2D(ink.withAlpha(fillAlpha)));
        ctx->FillRoundedRectangle(rr, brush.Get());
        if (themed || (focusedChipIndex_ && *focusedChipIndex_ == static_cast<int>(i))) {
            brush->SetColor(toD2D(hairline));
            ctx->DrawRoundedRectangle(rr, brush.Get(), 1.0f);
        }

        const float cy = (chip.rect.top + chip.rect.bottom) * 0.5f;
        if (chip.isAddButton) {
            const float px = chip.rect.left + 15.0f;
            brush->SetColor(toD2D(muted));
            ctx->DrawLine(D2D1::Point2F(px - 3.5f, cy), D2D1::Point2F(px + 3.5f, cy), brush.Get(), 1.2f);
            ctx->DrawLine(D2D1::Point2F(px, cy - 3.5f), D2D1::Point2F(px, cy + 3.5f), brush.Get(), 1.2f);
            if (fmt12) {
                brush->SetColor(toD2D(muted));
                ctx->DrawText(L"Add", 3, fmt12.Get(),
                              D2D1::RectF(chip.rect.left + 25.0f, chip.rect.top, chip.rect.right - 10.0f, chip.rect.bottom),
                              brush.Get());
            }
            continue;
        }

        const D2D1_RECT_F iconRect = D2D1::RectF(chip.rect.left + 10.0f, cy - tileIconSize * 0.5f,
                                                 chip.rect.left + 10.0f + tileIconSize, cy + tileIconSize * 0.5f);
        ID2D1Bitmap* fav = nullptr;
        if (favicons) {
            if (const auto dec = favicons->cachedIcon(chip.tile.url, isDark, isPrivate)) {
                fav = faviconBitmap(ctx, *dec, chip.tile.url + (isDark ? "#d" : "#l"));
            }
        }
        if (fav) {
            ctx->DrawBitmap(fav, iconRect);
        } else {
            brush->SetColor(toD2D(ink.withAlpha(0.05f)));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(iconRect, 3.5f, 3.5f), brush.Get());
            char ch = firstAlnumChar(chip.tile.title);
            if (!ch) ch = firstAlnumChar(core::Address::hostWithoutWWW(chip.tile.url));
            if (ch && badgeFmt) {
                wchar_t wch = static_cast<wchar_t>(ch);
                brush->SetColor(toD2D(muted));
                ctx->DrawText(&wch, 1, badgeFmt.Get(), iconRect, brush.Get());
            }
        }

        if (fmt12) {
            const std::wstring w = utf8ToWide(chip.tile.title);
            const D2D1_RECT_F tRect = D2D1::RectF(chip.rect.left + 10.0f + tileIconSize + 6.0f, chip.rect.top,
                                                  chip.rect.right - 10.0f, chip.rect.bottom);
            brush->SetColor(toD2D(ink));
            ctx->DrawText(w.c_str(), static_cast<UINT32>(w.size()), fmt12.Get(), tRect, brush.Get());
        }

        if (!isPrivate && static_cast<int>(i) == hoveredChipIndex_) {
            const D2D1_ELLIPSE el = D2D1::Ellipse(
                D2D1::Point2F((chip.removeRect.left + chip.removeRect.right) * 0.5f,
                              (chip.removeRect.top + chip.removeRect.bottom) * 0.5f),
                tileRemoveSize * 0.5f, tileRemoveSize * 0.5f);
            brush->SetColor(toD2D(ground));
            ctx->FillEllipse(el, brush.Get());
            brush->SetColor(toD2D(hairline));
            ctx->DrawEllipse(el, brush.Get(), 1.0f);
            brush->SetColor(toD2D(muted));
            const float rx = el.point.x;
            const float ry = el.point.y;
            ctx->DrawLine(D2D1::Point2F(rx - 2.5f, ry - 2.5f), D2D1::Point2F(rx + 2.5f, ry + 2.5f), brush.Get(), 1.2f);
            ctx->DrawLine(D2D1::Point2F(rx - 2.5f, ry + 2.5f), D2D1::Point2F(rx + 2.5f, ry - 2.5f), brush.Get(), 1.2f);
        }
    }

    if (editor_.open) {
        computeEditorRects(stageDip);
        const D2D1_ROUNDED_RECT cr = D2D1::RoundedRect(editor_.cardRect, 14.0f, 14.0f);
        brush->SetColor(toD2D(ground));
        ctx->FillRoundedRectangle(cr, brush.Get());
        brush->SetColor(toD2D(hairline));
        ctx->DrawRoundedRectangle(cr, brush.Get(), 1.0f);

        auto drawField = [&](const D2D1_RECT_F& r, InlineTextField& field, const wchar_t* placeholder, bool active) {
            const D2D1_ROUNDED_RECT fr = D2D1::RoundedRect(r, 7.0f, 7.0f);
            brush->SetColor(toD2D(design::Palette::wash.resolve(isDark)));
            ctx->FillRoundedRectangle(fr, brush.Get());
            if (active) {
                brush->SetColor(toD2D(ink.withAlpha(0.35f)));
                ctx->DrawRoundedRectangle(fr, brush.Get(), 1.0f);
            }
            const D2D1_RECT_F textR = D2D1::RectF(r.left + 8.0f, r.top, r.right - 8.0f, r.bottom);
            field.render(ctx, dwrite, brush.Get(), textR, 12.0f, placeholder,
                         toD2D(ink), toD2D(muted), toD2D(ink.withAlpha(0.16f)), toD2D(ink));
        };

        drawField(editor_.nameRect, nameField_, L"Name", editor_.activeField == 0);
        drawField(editor_.addressRect, addressField_, L"example.com", editor_.activeField == 1);

        if (!editor_.error.empty() && fmt12) {
            const std::wstring errW = utf8ToWide(editor_.error);
            brush->SetColor(toD2D(design::Palette::unsafe.resolve(isDark)));
            ctx->DrawText(errW.c_str(), static_cast<UINT32>(errW.size()), fmt12.Get(),
                          D2D1::RectF(editor_.cardRect.left + 14.0f, editor_.addressRect.bottom + 4.0f,
                                      editor_.cardRect.right - 14.0f, editor_.addressRect.bottom + 22.0f),
                          brush.Get());
        }

        auto drawBtn = [&](int btnIdx, const D2D1_RECT_F& r, const wchar_t* label, const design::RGBA& color) {
            if (!fmt12) return;
            fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            const bool hov = (hoveredEditorBtn_ == btnIdx);
            brush->SetColor(toD2D(hov ? ink.withAlpha(0.14f) : design::Palette::wash.resolve(isDark)));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), brush.Get());
            brush->SetColor(toD2D(color));
            ctx->DrawText(label, static_cast<UINT32>(wcslen(label)), fmt12.Get(), r, brush.Get());
        };
        if (editor_.editingTileId) {
            drawBtn(2, editor_.removeBtnRect, L"Remove", design::Palette::unsafe.resolve(isDark));
        }
        drawBtn(1, editor_.cancelBtnRect, L"Cancel", muted);
        drawBtn(0, editor_.saveBtnRect, editor_.editingTileId ? L"Save" : L"Add", ink);
    }
}

void HomeView::computeEditorRects(const D2D1_RECT_F& stageDip) {
    const float stageW = std::max(0.0f, stageDip.right - stageDip.left);
    const float w = std::min(380.0f, std::max(220.0f, stageW - 28.0f));
    const float h = editor_.error.empty() ? 132.0f : 152.0f;
    const float left = stageDip.left + (stageW - w) * 0.5f;
    const float top = stageDip.top + std::max(16.0f, (stageDip.bottom - stageDip.top - h) * 0.5f);
    editor_.cardRect = D2D1::RectF(left, top, left + w, top + h);
    editor_.nameRect = D2D1::RectF(left + 14.0f, top + 14.0f, left + w - 14.0f, top + 40.0f);
    editor_.addressRect = D2D1::RectF(left + 14.0f, top + 48.0f, left + w - 14.0f, top + 74.0f);
    const float btnY = top + h - 40.0f;
    editor_.removeBtnRect = D2D1::RectF(left + 14.0f, btnY, left + 82.0f, btnY + 26.0f);
    editor_.saveBtnRect = D2D1::RectF(left + w - 76.0f, btnY, left + w - 14.0f, btnY + 26.0f);
    editor_.cancelBtnRect = D2D1::RectF(left + w - 148.0f, btnY, left + w - 84.0f, btnY + 26.0f);
}

void HomeView::syncEditorStrings() {
    editor_.name = nameField_.textUtf8();
    editor_.address = addressField_.textUtf8();
}

void HomeView::openAddEditor() {
    editor_ = HomeTileEditorState{};
    editor_.open = true;
    editor_.activeField = 0;
    nameField_.setTextUtf8("", false);
    addressField_.setTextUtf8("", false);
    nameField_.setFocused(true);
    addressField_.setFocused(false);
    computeEditorRects(lastStageDip_);
}

void HomeView::openEditEditor(const core::HomeTile& tile) {
    editor_ = HomeTileEditorState{};
    editor_.open = true;
    editor_.editingTileId = tile.id;
    editor_.name = tile.title;
    editor_.address = core::Address::editable(tile.url);
    editor_.activeField = 0;
    nameField_.setTextUtf8(editor_.name, true);
    addressField_.setTextUtf8(editor_.address, false);
    nameField_.setFocused(true);
    addressField_.setFocused(false);
    computeEditorRects(lastStageDip_);
}

void HomeView::closeEditor() {
    editor_.open = false;
    editor_.error.clear();
    nameField_.setFocused(false);
    addressField_.setFocused(false);
}

bool HomeView::tick(double dtSeconds, bool reducedMotion) noexcept {
    if (!editor_.open) return false;
    return activeEditorField().tick(dtSeconds, reducedMotion);
}

bool HomeView::needsTick() const noexcept {
    return editor_.open && activeEditorField().needsTick();
}

bool HomeView::submitEditor(core::Bookmarks& bookmarks) {
    const auto normalized = core::Address::url(editor_.address);
    if (!normalized || !core::Bookmarks::isValidTileAddress(*normalized)) {
        editor_.error = "Enter a valid web address.";
        return false;
    }
    if (editor_.editingTileId) {
        const std::string clean = core::Bookmarks::cleanTileName(editor_.name);
        bookmarks.rename(*editor_.editingTileId, clean.empty() ? core::Address::pretty(*normalized) : clean);
        bookmarks.editUrl(*editor_.editingTileId, *normalized);
    } else {
        if (!bookmarks.addTile(editor_.name, *normalized)) {
            editor_.error = "Could not add tile.";
            return false;
        }
    }
    closeEditor();
    return true;
}

bool HomeView::focusFirstTile() {
    if (!lastLayout_.showsTiles || lastLayout_.tileChips.empty()) return false;
    focusedChipIndex_ = 0;
    return true;
}

bool HomeView::onMouseMove(float xDip, float yDip, core::Bookmarks& bookmarks, const Callbacks& cb) {
    if (mouseDownOnTile_ && !dragging_ && !draggingTileId_.empty()) {
        const float dx = xDip - pressStartX_;
        const float dy = yDip - pressStartY_;
        if (dx * dx + dy * dy >= 25.0f) dragging_ = true;
    }

    if (dragging_ && lastLayout_.showsTiles) {
        size_t validIdx = 0;
        for (size_t i = 0; i < lastLayout_.tileChips.size(); ++i) {
            if (lastLayout_.tileChips[i].isAddButton) continue;
            if (pointInRect(xDip, yDip, lastLayout_.tileChips[i].rect)) {
                if (lastLayout_.tileChips[i].tile.id != draggingTileId_) {
                    if (bookmarks.moveTile(draggingTileId_, validIdx) && cb.onInvalidate) {
                        cb.onInvalidate();
                    }
                }
                break;
            }
            ++validIdx;
        }
        return true;
    }

    if (editor_.open) {
        if (activeEditorField().onMouseMove(xDip)) {
            return true;
        }
        int nextBtn = -1;
        if (pointInRect(xDip, yDip, editor_.saveBtnRect)) nextBtn = 0;
        else if (pointInRect(xDip, yDip, editor_.cancelBtnRect)) nextBtn = 1;
        else if (editor_.editingTileId && pointInRect(xDip, yDip, editor_.removeBtnRect)) nextBtn = 2;
        if (nextBtn != hoveredEditorBtn_) {
            hoveredEditorBtn_ = nextBtn;
            return true;
        }
        return false;
    }

    int nextHover = -1;
    bool nextRem = false;
    if (lastLayout_.showsGrid) {
        for (size_t i = 0; i < lastLayout_.gridCells.size(); ++i) {
            if (pointInRect(xDip, yDip, lastLayout_.gridCells[i].rect)) {
                nextHover = static_cast<int>(i);
                break;
            }
        }
    } else if (lastLayout_.showsTiles) {
        for (size_t i = 0; i < lastLayout_.tileChips.size(); ++i) {
            const auto& chip = lastLayout_.tileChips[i];
            if (!chip.isAddButton && pointInRect(xDip, yDip, chip.removeRect)) {
                nextHover = static_cast<int>(i);
                nextRem = true;
                break;
            }
            if (pointInRect(xDip, yDip, chip.rect)) {
                nextHover = static_cast<int>(i);
                break;
            }
        }
    }

    if (nextHover != hoveredChipIndex_ || nextRem != hoveredRemove_) {
        hoveredChipIndex_ = nextHover;
        hoveredRemove_ = nextRem;
        return true;
    }
    return false;
}

bool HomeView::wantsIBeamCursor(float xDip, float yDip) const noexcept {
    if (!editor_.open) return false;
    return pointInRect(xDip, yDip, editor_.nameRect) || pointInRect(xDip, yDip, editor_.addressRect);
}

bool HomeView::wantsHandCursor(float xDip, float yDip) const noexcept {
    if (editor_.open) {
        return pointInRect(xDip, yDip, editor_.saveBtnRect) ||
               pointInRect(xDip, yDip, editor_.cancelBtnRect) ||
               (editor_.editingTileId && pointInRect(xDip, yDip, editor_.removeBtnRect));
    }
    if (lastLayout_.showsGrid) {
        for (const auto& cell : lastLayout_.gridCells) {
            if (pointInRect(xDip, yDip, cell.rect)) return true;
        }
    } else if (lastLayout_.showsTiles) {
        for (const auto& chip : lastLayout_.tileChips) {
            if (pointInRect(xDip, yDip, chip.rect) || (!chip.isAddButton && pointInRect(xDip, yDip, chip.removeRect))) {
                return true;
            }
        }
    }
    return false;
}

bool HomeView::onMouseDown(float xDip, float yDip, bool rightButton, bool doubleClick) {
    if (editor_.open) {
        if (pointInRect(xDip, yDip, editor_.nameRect)) {
            editor_.activeField = 0;
            addressField_.setFocused(false);
            nameField_.onLeftDown(xDip, doubleClick);
            return true;
        }
        if (pointInRect(xDip, yDip, editor_.addressRect)) {
            editor_.activeField = 1;
            nameField_.setFocused(false);
            addressField_.onLeftDown(xDip, doubleClick);
            return true;
        }
        if (pointInRect(xDip, yDip, editor_.cardRect)) return true;
        return false;
    }
    if (rightButton) return false;
    if (lastLayout_.showsTiles) {
        for (size_t i = 0; i < lastLayout_.tileChips.size(); ++i) {
            const auto& chip = lastLayout_.tileChips[i];
            if (!chip.isAddButton && pointInRect(xDip, yDip, chip.rect) && !pointInRect(xDip, yDip, chip.removeRect)) {
                mouseDownOnTile_ = true;
                pressedTileIndex_ = static_cast<int>(i);
                pressStartX_ = xDip;
                pressStartY_ = yDip;
                draggingTileId_ = chip.tile.id;
                dragging_ = false;
                return true;
            }
        }
    }
    return false;
}

bool HomeView::onMouseUp(HWND hwnd,
                         float xDip,
                         float yDip,
                         bool ctrlHeld,
                         bool middleButton,
                         float dpiScale,
                         core::Bookmarks& bookmarks,
                         bool isPrivate,
                         const Callbacks& cb) {
    const bool wasDragging = dragging_;
    mouseDownOnTile_ = false;
    pressedTileIndex_ = -1;
    dragging_ = false;
    draggingTileId_.clear();
    if (wasDragging) return true;

    if (editor_.open) {
        if (activeEditorField().onLeftUp()) {
            return true;
        }
        if (editor_.editingTileId && pointInRect(xDip, yDip, editor_.removeBtnRect)) {
            bookmarks.remove(*editor_.editingTileId);
            closeEditor();
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        }
        if (pointInRect(xDip, yDip, editor_.cancelBtnRect) || !pointInRect(xDip, yDip, editor_.cardRect)) {
            closeEditor();
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        }
        if (pointInRect(xDip, yDip, editor_.saveBtnRect)) {
            submitEditor(bookmarks);
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        }
        return true;
    }

    if (lastLayout_.showsGrid) {
        for (const auto& cell : lastLayout_.gridCells) {
            if (pointInRect(xDip, yDip, cell.rect) && cell.bookmark.url && cb.onOpenUrl) {
                cb.onOpenUrl(*cell.bookmark.url, middleButton || ctrlHeld);
                return true;
            }
        }
        return false;
    }

    if (lastLayout_.showsTiles) {
        for (const auto& chip : lastLayout_.tileChips) {
            if (!isPrivate && !chip.isAddButton && pointInRect(xDip, yDip, chip.removeRect)) {
                bookmarks.remove(chip.tile.id);
                if (cb.onInvalidate) cb.onInvalidate();
                return true;
            }
            if (pointInRect(xDip, yDip, chip.rect)) {
                if (chip.isAddButton) {
                    if (!isPrivate) {
                        openAddEditor();
                        if (cb.onInvalidate) cb.onInvalidate();
                    }
                    return true;
                }
                if (cb.onOpenUrl) cb.onOpenUrl(chip.tile.url, middleButton || ctrlHeld);
                return true;
            }
        }
    }
    (void)hwnd;
    (void)dpiScale;
    return false;
}

bool HomeView::handleRightClick(HWND hwnd,
                                float xDip,
                                float yDip,
                                float dpiScale,
                                core::Bookmarks& bookmarks,
                                bool isPrivate,
                                const Callbacks& cb) {
    if (editor_.open) {
        int fieldIdx = -1;
        if (pointInRect(xDip, yDip, editor_.nameRect)) fieldIdx = 0;
        else if (pointInRect(xDip, yDip, editor_.addressRect)) fieldIdx = 1;
        if (fieldIdx < 0) return pointInRect(xDip, yDip, editor_.cardRect);
        editor_.activeField = fieldIdx;
        nameField_.setFocused(fieldIdx == 0);
        addressField_.setFocused(fieldIdx == 1);
        const size_t maxBytes = (fieldIdx == 0) ? core::Bookmarks::maxTileNameLength : core::Bookmarks::maxTileUrlBytes;
        bool changed = false;
        activeEditorField().showContextMenu(hwnd, xDip, yDip, dpiScale, maxBytes, changed);
        if (changed) {
            syncEditorStrings();
            editor_.error.clear();
        }
        if (cb.onInvalidate) cb.onInvalidate();
        return true;
    }
    if (!lastLayout_.showsTiles || isPrivate) return false;
    const HomeTileChipLayout* hit = nullptr;
    for (const auto& chip : lastLayout_.tileChips) {
        if (!chip.isAddButton && pointInRect(xDip, yDip, chip.rect)) {
            hit = &chip;
            break;
        }
    }
    if (!hit) return false;

    enum CmdId { kOpenNewTab = 1, kEdit, kRemove };
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, kOpenNewTab, L"Open in New Tab");
    AppendMenuW(menu, MF_STRING, kEdit, L"Edit\x2026");
    AppendMenuW(menu, MF_STRING, kRemove, L"Remove");

    POINT pt{static_cast<LONG>(std::lround(xDip * dpiScale)),
             static_cast<LONG>(std::lround(yDip * dpiScale))};
    ClientToScreen(hwnd, &pt);
    const UINT cmd = static_cast<UINT>(
        TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, hwnd, nullptr));
    DestroyMenu(menu);

    if (cmd == kOpenNewTab && cb.onOpenUrl) {
        cb.onOpenUrl(hit->tile.url, true);
    } else if (cmd == kEdit) {
        openEditEditor(hit->tile);
        if (cb.onInvalidate) cb.onInvalidate();
    } else if (cmd == kRemove) {
        bookmarks.remove(hit->tile.id);
        if (cb.onInvalidate) cb.onInvalidate();
    }
    return true;
}

bool HomeView::handleKeyDown(HWND hwnd,
                             UINT vk,
                             bool ctrlHeld,
                             bool shiftHeld,
                             bool altHeld,
                             core::Bookmarks& bookmarks,
                             bool isPrivate,
                             const Callbacks& cb) {
    if (editor_.open) {
        if (vk == VK_ESCAPE) {
            closeEditor();
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        }
        if (vk == VK_TAB) {
            editor_.activeField = 1 - editor_.activeField;
            nameField_.setFocused(editor_.activeField == 0);
            addressField_.setFocused(editor_.activeField == 1);
            activeEditorField().selectAll();
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        }
        if (vk == VK_RETURN) {
            if (editor_.activeField == 0 && core::Fuzzy::trimWhitespace(editor_.address).empty()) {
                editor_.activeField = 1;
                nameField_.setFocused(false);
                addressField_.setFocused(true);
            } else {
                submitEditor(bookmarks);
            }
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        }
        const size_t maxBytes = (editor_.activeField == 0)
                                    ? core::Bookmarks::maxTileNameLength
                                    : core::Bookmarks::maxTileUrlBytes;
        bool textChanged = false;
        if (activeEditorField().handleKeyDown(hwnd, vk, ctrlHeld, shiftHeld, maxBytes, textChanged)) {
            if (textChanged) {
                syncEditorStrings();
                editor_.error.clear();
            }
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        }
        return false;
    }

    if (!focusedChipIndex_ || !lastLayout_.showsTiles || lastLayout_.tileChips.empty()) return false;
    const int n = static_cast<int>(lastLayout_.tileChips.size());
    int idx = std::clamp(*focusedChipIndex_, 0, n - 1);

    if (vk == VK_ESCAPE) {
        focusedChipIndex_.reset();
        if (cb.onReturnFocusToOmnibox) cb.onReturnFocusToOmnibox();
        return true;
    }
    int tileCount = 0;
    for (const auto& c : lastLayout_.tileChips) {
        if (!c.isAddButton) ++tileCount;
    }
    if (ctrlHeld && !isPrivate && (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN)) {
        const auto& chip = lastLayout_.tileChips[static_cast<size_t>(idx)];
        if (!chip.isAddButton && tileCount > 1) {
            const bool backward = (vk == VK_LEFT || vk == VK_UP);
            const int dest = backward ? std::max(0, idx - 1) : std::min(tileCount - 1, idx + 1);
            if (dest != idx) {
                bookmarks.moveTile(chip.tile.id, static_cast<size_t>(dest));
                focusedChipIndex_ = dest;
                if (cb.onInvalidate) cb.onInvalidate();
            }
        }
        return true;
    }
    if (vk == VK_LEFT || vk == VK_UP) {
        focusedChipIndex_ = (idx - 1 + n) % n;
        if (cb.onInvalidate) cb.onInvalidate();
        return true;
    }
    if (vk == VK_RIGHT || vk == VK_DOWN) {
        focusedChipIndex_ = (idx + 1) % n;
        if (cb.onInvalidate) cb.onInvalidate();
        return true;
    }
    const auto& chip = lastLayout_.tileChips[static_cast<size_t>(idx)];
    if ((vk == VK_BACK || vk == VK_DELETE) && !isPrivate && !chip.isAddButton) {
        bookmarks.remove(chip.tile.id);
        const int remaining = std::max(0, n - 1);
        if (remaining > 0) focusedChipIndex_ = std::min(idx, remaining - 1);
        else focusedChipIndex_.reset();
        if (cb.onInvalidate) cb.onInvalidate();
        return true;
    }
    if (altHeld && vk == VK_RETURN && !isPrivate && !chip.isAddButton) {
        openEditEditor(chip.tile);
        if (cb.onInvalidate) cb.onInvalidate();
        return true;
    }
    if (vk == VK_RETURN || vk == VK_SPACE) {
        if (chip.isAddButton && !isPrivate) {
            openAddEditor();
            if (cb.onInvalidate) cb.onInvalidate();
        } else if (!chip.isAddButton && cb.onOpenUrl) {
            cb.onOpenUrl(chip.tile.url, ctrlHeld);
        }
        return true;
    }
    return false;
}

bool HomeView::handleChar(wchar_t ch) {
    if (!editor_.open) return false;
    const size_t maxBytes = (editor_.activeField == 0)
                                ? core::Bookmarks::maxTileNameLength
                                : core::Bookmarks::maxTileUrlBytes;
    if (!activeEditorField().handleChar(ch, maxBytes)) return false;
    syncEditorStrings();
    editor_.error.clear();
    return true;
}

} // namespace search::ui
