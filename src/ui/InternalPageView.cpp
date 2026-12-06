#include "ui/InternalPageView.hpp"

#include "core/Address.hpp"
#include "core/DesignTokens.hpp"
#include "core/Fuzzy.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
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

std::string formatDayHeader(double visitUnix, double nowUnix) {
    const time_t tVisit = static_cast<time_t>(visitUnix);
    const time_t tNow = static_cast<time_t>(nowUnix);
    tm tmVisit{};
    tm tmNow{};
    localtime_s(&tmVisit, &tVisit);
    localtime_s(&tmNow, &tNow);
    if (tmVisit.tm_year == tmNow.tm_year && tmVisit.tm_yday == tmNow.tm_yday) return "Today";
    if (tmVisit.tm_year == tmNow.tm_year && tmVisit.tm_yday + 1 == tmNow.tm_yday) return "Yesterday";
    char buf[64]{};
    strftime(buf, sizeof(buf), "%d %B", &tmVisit);
    return std::string(buf);
}

std::string formatClock(double visitUnix) {
    const time_t t = static_cast<time_t>(visitUnix);
    tm tmLocal{};
    localtime_s(&tmLocal, &t);
    char buf[16]{};
    strftime(buf, sizeof(buf), "%H:%M", &tmLocal);
    return std::string(buf);
}

} // namespace

void InternalPageView::onPageActivated(const core::InternalPage& page) {
    if (page.kind != currentKind_) {
        currentKind_ = page.kind;
        huntField_.setTextUtf8("", false);
        queryCache_.clear();
        scrollY_ = 0.0f;
        clearSheetOpen_ = false;
        hoveredHitIndex_ = -1;
    }
    huntField_.setFocused(page.kind == core::InternalPageKind::Archive);
}

bool InternalPageView::tick(double dtSeconds, bool reducedMotion) {
    return huntField_.tick(dtSeconds, reducedMotion);
}

bool InternalPageView::wantsIBeamCursor(float xDip, float yDip) const noexcept {
    for (const auto& h : hits_) {
        if (h.kind == HitItem::Kind::HuntBox && pointInRect(xDip, yDip, h.rect)) {
            return true;
        }
    }
    return false;
}

bool InternalPageView::wantsHandCursor(float xDip, float yDip) const noexcept {
    if (currentKind_ == core::InternalPageKind::Archive && archiveView_.wantsHandCursor(xDip, yDip)) {
        return true;
    }
    for (size_t i = hits_.size(); i-- > 0;) {
        if (pointInRect(xDip, yDip, hits_[i].rect)) {
            return hits_[i].kind != HitItem::Kind::HuntBox;
        }
    }
    return false;
}

ID2D1Bitmap* InternalPageView::bitmapForIcon(ID2D1DeviceContext* ctx,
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

void InternalPageView::render(ID2D1DeviceContext* ctx,
                              IDWriteFactory* dwrite,
                              const D2D1_RECT_F& stageDip,
                              const core::InternalPage& page,
                              const core::History& history,
                              const core::Bookmarks& bookmarks,
                              const core::Preferences& prefs,
                              const engine::FaviconStore* favicons,
                              bool isDark,
                              const core::Archive* archive) {
    currentKind_ = page.kind;
    if (!ctx || !dwrite) return;
    hits_.clear();
    lastHuntRect_ = D2D1::RectF();

    const design::RGBA ground = design::Palette::ground.resolve(isDark);
    const design::RGBA ink = design::Palette::ink.resolve(isDark);
    const design::RGBA muted = design::Palette::muted.resolve(isDark);
    const design::RGBA hairline = design::Palette::hairline.resolve(isDark);
    const design::RGBA wash = design::Palette::wash.resolve(isDark);
    const design::RGBA hover = design::Palette::hover.resolve(isDark);

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    ctx->CreateSolidColorBrush(toD2D(ground), &brush);
    if (!brush) return;

    ctx->FillRectangle(stageDip, brush.Get());
    ctx->PushAxisAlignedClip(stageDip, D2D1_ANTIALIAS_MODE_ALIASED);

    const float stageW = std::max(0.0f, stageDip.right - stageDip.left);
    const float colW = std::min(plateMaxWidth, std::max(240.0f, stageW - 40.0f));
    const float colL = stageDip.left + (stageW - colW) * 0.5f;
    const float colR = colL + colW;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> titleFmt;
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             22.0f, L"", &titleFmt);
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt13;
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             13.0f, L"", &fmt13);
    if (fmt13) {
        fmt13->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt13->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ell13;
        dwrite->CreateEllipsisTrimmingSign(fmt13.Get(), &ell13);
        DWRITE_TRIMMING tr13{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        fmt13->SetTrimming(&tr13, ell13.Get());
    }
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt12;
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             12.0f, L"", &fmt12);
    if (fmt12) {
        fmt12->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt12->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ell12;
        dwrite->CreateEllipsisTrimmingSign(fmt12.Get(), &ell12);
        DWRITE_TRIMMING tr12{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        fmt12->SetTrimming(&tr12, ell12.Get());
    }

    float y = stageDip.top + topPad - scrollY_;

    // Plate Heading
    if (titleFmt) {
        const std::wstring hW = utf8ToWide(page.title());
        brush->SetColor(toD2D(ink));
        ctx->DrawText(hW.c_str(), static_cast<UINT32>(hW.size()), titleFmt.Get(),
                      D2D1::RectF(colL, y, colR, y + 32.0f), brush.Get());
    }
    y += 42.0f;

    auto drawHuntBar = [&](const wchar_t* placeholder) {
        const D2D1_RECT_F huntR = D2D1::RectF(colL, y, colR, y + 34.0f);
        lastHuntRect_ = huntR;
        hits_.push_back(HitItem{HitItem::Kind::HuntBox, "", huntR});
        brush->SetColor(toD2D(wash));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(huntR, 9.0f, 9.0f), brush.Get());
        if (huntField_.isFocused()) {
            brush->SetColor(toD2D(ink.withAlpha(0.28f)));
            ctx->DrawRoundedRectangle(D2D1::RoundedRect(huntR, 9.0f, 9.0f), brush.Get(), 1.0f);
        }
        const D2D1_RECT_F textR = D2D1::RectF(huntR.left + 12.0f, huntR.top, huntR.right - 12.0f, huntR.bottom);
        huntField_.render(ctx, dwrite, brush.Get(), textR, 13.0f, placeholder,
                          toD2D(ink), toD2D(muted), toD2D(ink.withAlpha(0.16f)), toD2D(ink));
        y += 46.0f;
    };

    auto drawIcon16 = [&](float cxLeft, float rowTop, const std::string& url) {
        const float cy = rowTop + rowHeight * 0.5f;
        const D2D1_RECT_F ic = D2D1::RectF(cxLeft, cy - 8.0f, cxLeft + 16.0f, cy + 8.0f);
        if (favicons) {
            if (const auto dec = favicons->cachedIcon(url, isDark, false)) {
                if (ID2D1Bitmap* bmp = bitmapForIcon(ctx, *dec, url + (isDark ? "#d" : "#l"))) {
                    ctx->DrawBitmap(bmp, ic);
                    return;
                }
            }
        }
        brush->SetColor(toD2D(ink.withAlpha(0.06f)));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(ic, 3.5f, 3.5f), brush.Get());
        const std::string h = core::Address::hostWithoutWWW(url);
        wchar_t ch = h.empty() ? L'\x2022' : static_cast<wchar_t>(std::towupper(static_cast<unsigned char>(h[0])));
        if (fmt12) {
            fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            brush->SetColor(toD2D(muted));
            ctx->DrawText(&ch, 1, fmt12.Get(), ic, brush.Get());
            fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
    };

    if (page.kind == core::InternalPageKind::History) {
        drawHuntBar(L"Search everywhere you have been");
        const auto visits = history.everything(queryCache_, true);
        const double nowUnix = core::History::currentUnixSeconds();

        if (visits.empty()) {
            if (fmt13) {
                brush->SetColor(toD2D(muted));
                const wchar_t* msg = queryCache_.empty() ? L"No history yet." : L"No matching history.";
                ctx->DrawText(msg, static_cast<UINT32>(wcslen(msg)), fmt13.Get(),
                              D2D1::RectF(colL, y, colR, y + 32.0f), brush.Get());
            }
            y += 40.0f;
        } else {
            struct Group {
                std::string day;
                std::vector<core::Visit> items;
            };
            std::vector<Group> groups;
            for (const auto& v : visits) {
                const std::string day = formatDayHeader(v.last, nowUnix);
                if (groups.empty() || groups.back().day != day) groups.push_back(Group{day, {v}});
                else groups.back().items.push_back(v);
            }
            for (const auto& g : groups) {
                if (fmt12) {
                    brush->SetColor(toD2D(muted));
                    const std::wstring dW = utf8ToWide(g.day);
                    ctx->DrawText(dW.c_str(), static_cast<UINT32>(dW.size()), fmt12.Get(),
                                  D2D1::RectF(colL + 2.0f, y, colR, y + 22.0f),
                                  brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
                y += 24.0f;
                const float histRowH = 48.0f;
                const float cardTop = y;
                const float cardBot = y + static_cast<float>(g.items.size()) * histRowH;
                brush->SetColor(toD2D(ground));
                ctx->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(colL, cardTop, colR, cardBot), cardRadius, cardRadius), brush.Get());
                for (size_t i = 0; i < g.items.size(); ++i) {
                    const auto& v = g.items[i];
                    const D2D1_RECT_F rowR = D2D1::RectF(colL, y, colR, y + histRowH);
                    const D2D1_RECT_F remR = D2D1::RectF(colR - 72.0f, y + 8.0f, colR - 10.0f, y + histRowH - 8.0f);

                    const size_t rowHitIdx = hits_.size();
                    hits_.push_back(HitItem{HitItem::Kind::HistoryRow, v.url, rowR});
                    const size_t remHitIdx = hits_.size();
                    hits_.push_back(HitItem{HitItem::Kind::HistoryRemove, v.key, remR});

                    const bool isRowHovered = (hoveredHitIndex_ == static_cast<int>(rowHitIdx) ||
                                               hoveredHitIndex_ == static_cast<int>(remHitIdx));
                    if (isRowHovered) {
                        brush->SetColor(toD2D(hover));
                        ctx->FillRectangle(D2D1::RectF(colL + 1.0f, y + 1.0f, colR - 1.0f, y + histRowH - 1.0f), brush.Get());
                    }

                    drawIcon16(colL + 12.0f, y + (histRowH - rowHeight) * 0.5f, v.url);
                    const std::string primary = v.title.empty() ? core::Address::withoutWWW(v.url) : v.title;
                    const std::string secondary = core::Address::withoutWWW(core::Address::editable(v.url));
                    if (fmt13) {
                        const std::wstring pW = utf8ToWide(primary);
                        brush->SetColor(toD2D(ink));
                        ctx->DrawText(pW.c_str(), static_cast<UINT32>(pW.size()), fmt13.Get(),
                                      D2D1::RectF(colL + 38.0f, y + 6.0f, colR - 78.0f, y + 25.0f),
                                      brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    if (fmt12) {
                        const std::wstring sW = utf8ToWide(secondary);
                        brush->SetColor(toD2D(muted));
                        ctx->DrawText(sW.c_str(), static_cast<UINT32>(sW.size()), fmt12.Get(),
                                      D2D1::RectF(colL + 38.0f, y + 24.0f, colR - 78.0f, y + 42.0f),
                                      brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);

                        fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                        const std::wstring rightW = isRowHovered ? L"Remove" : utf8ToWide(formatClock(v.last));
                        brush->SetColor(toD2D(isRowHovered ? design::Palette::unsafe.resolve(isDark) : muted));
                        ctx->DrawText(rightW.c_str(), static_cast<UINT32>(rightW.size()), fmt12.Get(),
                                      D2D1::RectF(colR - 72.0f, y, colR - 12.0f, y + histRowH),
                                      brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                        fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    }
                    if (i + 1 < g.items.size()) {
                        brush->SetColor(toD2D(hairline));
                        ctx->DrawLine(D2D1::Point2F(colL + 12.0f, y + histRowH),
                                      D2D1::Point2F(colR - 12.0f, y + histRowH), brush.Get(), 1.0f);
                    }
                    y += histRowH;
                }
                brush->SetColor(toD2D(hairline));
                ctx->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(colL, cardTop, colR, cardBot), cardRadius, cardRadius), brush.Get(), 1.0f);
                y += 14.0f;
            }
        }

        // Footer count + "Clear…" button
        const std::string countStr = std::to_string(visits.size()) + (visits.size() == 1 ? " page" : " pages");
        if (fmt12) {
            brush->SetColor(toD2D(muted));
            const std::wstring cW = utf8ToWide(countStr);
            ctx->DrawText(cW.c_str(), static_cast<UINT32>(cW.size()), fmt12.Get(),
                          D2D1::RectF(colL, y, colL + 200.0f, y + 28.0f), brush.Get());
        }
        const D2D1_RECT_F clearBtn = D2D1::RectF(colR - 76.0f, y, colR, y + 28.0f);
        const size_t clearHit = hits_.size();
        hits_.push_back(HitItem{HitItem::Kind::ToggleClearSheet, "", clearBtn});
        brush->SetColor(toD2D(hoveredHitIndex_ == static_cast<int>(clearHit) ? ink.withAlpha(0.14f) : wash));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(clearBtn, 8.0f, 8.0f), brush.Get());
        if (fmt12) {
            fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            brush->SetColor(toD2D(ink));
            ctx->DrawText(L"Clear\x2026", 6, fmt12.Get(), clearBtn, brush.Get());
            fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
        y += 38.0f;

        if (clearSheetOpen_) {
            const D2D1_RECT_F sheetR = D2D1::RectF(colL, y, colR, y + 3.0f * 46.0f);
            brush->SetColor(toD2D(ground));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(sheetR, cardRadius, cardRadius), brush.Get());
            auto drawSweepRow = [&](float ry, const wchar_t* label, const wchar_t* actionLabel, HitItem::Kind kind) {
                const D2D1_RECT_F bR = D2D1::RectF(colR - 170.0f, ry + 9.0f, colR - 12.0f, ry + 37.0f);
                const size_t btnHit = hits_.size();
                hits_.push_back(HitItem{kind, "", bR});
                if (fmt13) {
                    brush->SetColor(toD2D(ink));
                    ctx->DrawText(label, static_cast<UINT32>(wcslen(label)), fmt13.Get(),
                                  D2D1::RectF(colL + 14.0f, ry, colR - 180.0f, ry + 46.0f), brush.Get());
                }
                brush->SetColor(toD2D(hoveredHitIndex_ == static_cast<int>(btnHit) ? ink.withAlpha(0.14f) : wash));
                ctx->FillRoundedRectangle(D2D1::RoundedRect(bR, 7.0f, 7.0f), brush.Get());
                if (fmt12) {
                    fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    brush->SetColor(toD2D(design::Palette::unsafe.resolve(isDark)));
                    ctx->DrawText(actionLabel, static_cast<UINT32>(wcslen(actionLabel)), fmt12.Get(), bR, brush.Get());
                    fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                }
            };
            drawSweepRow(y, L"History", L"Clear", HitItem::Kind::ClearHistory);
            drawSweepRow(y + 46.0f, L"Cookies and sign-ins", L"Sign out of everything", HitItem::Kind::ClearCookies);
            drawSweepRow(y + 92.0f, L"Cache", L"Clear", HitItem::Kind::ClearCache);
            brush->SetColor(toD2D(hairline));
            ctx->DrawRoundedRectangle(D2D1::RoundedRect(sheetR, cardRadius, cardRadius), brush.Get(), 1.0f);
            y += 148.0f;
        }
    } else if (page.kind == core::InternalPageKind::Bookmarks) {
        drawHuntBar(L"Search bookmarks");
        const D2D1_RECT_F impBtn = D2D1::RectF(colR - 118.0f, stageDip.top + topPad - scrollY_, colR,
                                               stageDip.top + topPad - scrollY_ + 28.0f);
        const size_t impHit = hits_.size();
        hits_.push_back(HitItem{HitItem::Kind::ImportBookmarks, "", impBtn});
        brush->SetColor(toD2D(hoveredHitIndex_ == static_cast<int>(impHit) ? ink.withAlpha(0.14f) : wash));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(impBtn, 7.0f, 7.0f), brush.Get());
        if (fmt12) {
            fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            brush->SetColor(toD2D(ink));
            ctx->DrawText(L"Import HTML\x2026", 12, fmt12.Get(), impBtn, brush.Get());
            fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        if (queryCache_.empty()) {
            std::function<void(const std::vector<models::Bookmark>&, int)> drawTree =
                [&](const std::vector<models::Bookmark>& nodes, int depth) {
                    for (const auto& n : nodes) {
                        const float indent = static_cast<float>(depth) * 18.0f;
                        const D2D1_RECT_F rowR = D2D1::RectF(colL, y, colR, y + rowHeight);
                        const D2D1_RECT_F remR = D2D1::RectF(colR - 68.0f, y + 7.0f, colR - 10.0f, y + rowHeight - 7.0f);
                        const size_t rowHit = hits_.size();
                        hits_.push_back(HitItem{
                            n.isFolder() ? HitItem::Kind::BookmarkFolderToggle : HitItem::Kind::BookmarkRow,
                            n.isFolder() ? n.id : n.url.value_or(""),
                            rowR});
                        size_t remHit = rowHit;
                        if (!n.isFolder()) {
                            remHit = hits_.size();
                            hits_.push_back(HitItem{HitItem::Kind::BookmarkRemove, n.id, remR});
                        }

                        if (hoveredHitIndex_ == static_cast<int>(rowHit) ||
                            (!n.isFolder() && hoveredHitIndex_ == static_cast<int>(remHit))) {
                            brush->SetColor(toD2D(hover));
                            ctx->FillRoundedRectangle(D2D1::RoundedRect(rowR, 8.0f, 8.0f), brush.Get());
                        }
                        if (n.isFolder()) {
                            const bool expanded = expandedFolderIds_.contains(n.id);
                            const std::wstring prefix = expanded ? L"\x25BE " : L"\x25B8 ";
                            const std::wstring labelW = prefix + utf8ToWide(n.title);
                            if (fmt13) {
                                brush->SetColor(toD2D(ink));
                                ctx->DrawText(labelW.c_str(), static_cast<UINT32>(labelW.size()), fmt13.Get(),
                                              D2D1::RectF(colL + indent + 10.0f, y, colR - 74.0f, y + rowHeight),
                                              brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                            }
                            y += rowHeight;
                            if (expanded && n.children) drawTree(*n.children, depth + 1);
                        } else if (n.url) {
                            drawIcon16(colL + indent + 10.0f, y, *n.url);
                            if (fmt13) {
                                const std::wstring labelW = utf8ToWide(core::Bookmarks::label(n));
                                brush->SetColor(toD2D(ink));
                                ctx->DrawText(labelW.c_str(), static_cast<UINT32>(labelW.size()), fmt13.Get(),
                                              D2D1::RectF(colL + indent + 34.0f, y, colR - 74.0f, y + rowHeight),
                                              brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                            }
                            if (fmt12 && (hoveredHitIndex_ == static_cast<int>(rowHit) ||
                                          hoveredHitIndex_ == static_cast<int>(remHit))) {
                                fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                                brush->SetColor(toD2D(design::Palette::unsafe.resolve(isDark)));
                                ctx->DrawText(L"Remove", 6, fmt12.Get(), remR, brush.Get());
                                fmt12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                            }
                            y += rowHeight;
                        }
                    }
                };
            const auto r = bookmarks.roots();
            if (r.empty() && fmt13) {
                brush->SetColor(toD2D(muted));
                ctx->DrawText(L"No bookmarks yet.", 17, fmt13.Get(), D2D1::RectF(colL, y, colR, y + 32.0f), brush.Get());
                y += 40.0f;
            } else {
                drawTree(r, 0);
            }
        } else {
            const auto found = bookmarks.matches(queryCache_);
            for (const auto& m : found) {
                if (!m.bookmark.url) continue;
                const D2D1_RECT_F rowR = D2D1::RectF(colL, y, colR, y + rowHeight);
                const size_t hitIdx = hits_.size();
                hits_.push_back(HitItem{HitItem::Kind::BookmarkRow, *m.bookmark.url, rowR});
                if (hoveredHitIndex_ == static_cast<int>(hitIdx)) {
                    brush->SetColor(toD2D(hover));
                    ctx->FillRoundedRectangle(D2D1::RoundedRect(rowR, 8.0f, 8.0f), brush.Get());
                }
                drawIcon16(colL + 10.0f, y, *m.bookmark.url);
                if (fmt13) {
                    const std::wstring w = utf8ToWide(core::Bookmarks::label(m.bookmark));
                    brush->SetColor(toD2D(ink));
                    ctx->DrawText(w.c_str(), static_cast<UINT32>(w.size()), fmt13.Get(),
                                  D2D1::RectF(colL + 34.0f, y, colR - 12.0f, y + rowHeight),
                                  brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
                y += rowHeight;
            }
        }
    } else if (page.kind == core::InternalPageKind::Archive) {
        drawHuntBar(L"Search the tabs Search closed");
        const auto& archLayout = archiveView_.computeLayout(colL, colR, y, queryCache_, archive, prefs);
        archiveView_.render(ctx, dwrite, brush.Get(), prefs, favicons, isDark);
        y = archLayout.bottomY;
    } else if (page.kind == core::InternalPageKind::Settings) {
        drawHuntBar(L"Search settings");
        const auto found = queryCache_.empty() ? std::vector<const settings::SettingsItem*>{}
                                               : settings::SettingsIndex::find(queryCache_);
        if (!queryCache_.empty()) {
            for (size_t i = 0; i < found.size() && i < 20; ++i) {
                const auto* item = found[i];
                if (fmt13) {
                    const std::wstring w = utf8ToWide(item->title);
                    brush->SetColor(toD2D(ink));
                    ctx->DrawText(w.c_str(), static_cast<UINT32>(w.size()), fmt13.Get(),
                                  D2D1::RectF(colL + 10.0f, y, colR - 10.0f, y + 28.0f), brush.Get());
                }
                y += 30.0f;
            }
        } else if (fmt13) {
            const std::wstring detailW = utf8ToWide(
                page.detail ? ("Section: " + *page.detail) : "All Settings groups indexed cleanly.");
            brush->SetColor(toD2D(muted));
            ctx->DrawText(detailW.c_str(), static_cast<UINT32>(detailW.size()), fmt13.Get(),
                          D2D1::RectF(colL, y, colR, y + 32.0f), brush.Get());
            y += 40.0f;
        }
    } else {
        if (fmt13) {
            brush->SetColor(toD2D(muted));
            const std::wstring noteW = L"Native " + utf8ToWide(page.title()) + L" view ready.";
            ctx->DrawText(noteW.c_str(), static_cast<UINT32>(noteW.size()), fmt13.Get(),
                          D2D1::RectF(colL, y, colR, y + 32.0f), brush.Get());
        }
        y += 40.0f;
    }

    contentHeight_ = (y + scrollY_) - stageDip.top + 40.0f;
    const float viewH = std::max(0.0f, stageDip.bottom - stageDip.top);
    scrollY_ = std::clamp(scrollY_, 0.0f, std::max(0.0f, contentHeight_ - viewH));
    ctx->PopAxisAlignedClip();
}

bool InternalPageView::onMouseMove(float xDip, float yDip) {
    if (huntField_.onMouseMove(xDip)) {
        return true;
    }
    bool archiveChanged = false;
    if (currentKind_ == core::InternalPageKind::Archive) {
        archiveChanged = archiveView_.onMouseMove(xDip, yDip);
    }
    int next = -1;
    // Iterate reverse so nested small buttons (e.g. Remove inside Row) win hit test!
    for (size_t i = hits_.size(); i-- > 0;) {
        if (pointInRect(xDip, yDip, hits_[i].rect)) {
            next = static_cast<int>(i);
            break;
        }
    }
    if (next != hoveredHitIndex_) {
        hoveredHitIndex_ = next;
        return true;
    }
    return archiveChanged;
}

bool InternalPageView::onLeftClick(float xDip,
                                   float yDip,
                                   bool ctrlHeld,
                                   const core::InternalPage& page,
                                   core::History& history,
                                   core::Bookmarks& bookmarks,
                                   const Callbacks& cb,
                                   bool doubleClick,
                                   core::Archive* archive) {
    currentKind_ = page.kind;
    for (size_t i = hits_.size(); i-- > 0;) {
        const auto& h = hits_[i];
        if (!pointInRect(xDip, yDip, h.rect)) continue;
        switch (h.kind) {
        case HitItem::Kind::HuntBox:
            huntField_.onLeftDown(xDip, doubleClick);
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        case HitItem::Kind::HistoryRemove:
            huntField_.setFocused(false);
            history.forget(h.payload);
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        case HitItem::Kind::HistoryRow:
        case HitItem::Kind::BookmarkRow:
            huntField_.setFocused(false);
            if (cb.onOpenUrl) cb.onOpenUrl(h.payload, ctrlHeld);
            return true;
        case HitItem::Kind::ToggleClearSheet:
            huntField_.setFocused(false);
            clearSheetOpen_ = !clearSheetOpen_;
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        case HitItem::Kind::ClearHistory:
            huntField_.setFocused(false);
            history.clearAll();
            if (cb.onHistoryCleared) cb.onHistoryCleared();
            clearSheetOpen_ = false;
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        case HitItem::Kind::ClearCookies:
            huntField_.setFocused(false);
            if (cb.onClearCookies) cb.onClearCookies();
            clearSheetOpen_ = false;
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        case HitItem::Kind::ClearCache:
            huntField_.setFocused(false);
            if (cb.onClearCache) cb.onClearCache();
            clearSheetOpen_ = false;
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        case HitItem::Kind::BookmarkFolderToggle:
            huntField_.setFocused(false);
            if (expandedFolderIds_.contains(h.payload)) expandedFolderIds_.erase(h.payload);
            else expandedFolderIds_.insert(h.payload);
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        case HitItem::Kind::BookmarkRemove:
            huntField_.setFocused(false);
            bookmarks.remove(h.payload);
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        case HitItem::Kind::ImportBookmarks:
            huntField_.setFocused(false);
            if (cb.onRequestImportBookmarks) cb.onRequestImportBookmarks();
            return true;
        }
    }
    if (page.kind == core::InternalPageKind::Archive) {
        ArchiveView::Callbacks archCb;
        archCb.onReopenUrl = cb.onOpenUrl;
        archiveView_.setCallbacks(std::move(archCb));
        if (archiveView_.onLeftClick(xDip, yDip, ctrlHeld, archive)) {
            huntField_.setFocused(false);
            if (cb.onInvalidate) cb.onInvalidate();
            return true;
        }
    }
    if (huntField_.isFocused()) {
        huntField_.setFocused(false);
        if (cb.onInvalidate) cb.onInvalidate();
    }
    return false;
}

bool InternalPageView::onRightClick(HWND hwnd, float xDip, float yDip, float dpiScale, const Callbacks& cb) {
    if (!pointInRect(xDip, yDip, lastHuntRect_)) return false;
    bool changed = false;
    huntField_.showContextMenu(hwnd, xDip, yDip, dpiScale, 0, changed);
    if (changed) {
        queryCache_ = huntField_.textUtf8();
        scrollY_ = 0.0f;
    }
    if (cb.onInvalidate) cb.onInvalidate();
    return true;
}

bool InternalPageView::onMouseWheel(int wheelDelta, const D2D1_RECT_F& stageDip) {
    const float viewH = std::max(0.0f, stageDip.bottom - stageDip.top);
    const float maxScroll = std::max(0.0f, contentHeight_ - viewH);
    const float prev = scrollY_;
    scrollY_ = std::clamp(scrollY_ - (static_cast<float>(wheelDelta) / WHEEL_DELTA) * 48.0f, 0.0f, maxScroll);
    return std::abs(scrollY_ - prev) > 0.5f;
}

bool InternalPageView::handleKeyDown(HWND hwnd, UINT vk, bool ctrlHeld, bool shiftHeld, const Callbacks& cb) {
    if (vk == VK_ESCAPE && clearSheetOpen_) {
        clearSheetOpen_ = false;
        if (cb.onInvalidate) cb.onInvalidate();
        return true;
    }
    if (vk == VK_ESCAPE && huntField_.isFocused() && !huntField_.empty()) {
        huntField_.setTextUtf8("", false);
        queryCache_.clear();
        scrollY_ = 0.0f;
        if (cb.onInvalidate) cb.onInvalidate();
        return true;
    }
    bool textChanged = false;
    if (huntField_.handleKeyDown(hwnd, vk, ctrlHeld, shiftHeld, 0, textChanged)) {
        if (textChanged) {
            queryCache_ = huntField_.textUtf8();
            scrollY_ = 0.0f;
        }
        if (cb.onInvalidate) cb.onInvalidate();
        return true;
    }
    return false;
}

bool InternalPageView::handleChar(wchar_t ch, const Callbacks& cb) {
    if (!huntField_.handleChar(ch)) return false;
    queryCache_ = huntField_.textUtf8();
    scrollY_ = 0.0f;
    if (cb.onInvalidate) cb.onInvalidate();
    return true;
}

} // namespace search::ui
