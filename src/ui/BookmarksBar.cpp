#include "ui/BookmarksBar.hpp"

#include "core/Address.hpp"
#include "core/DesignTokens.hpp"
#include "core/Fuzzy.hpp"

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

D2D1_COLOR_F toD2D(const design::RGBA& c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

bool pointInRect(float x, float y, const D2D1_RECT_F& r) noexcept {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

float measureTextWidthDip(IDWriteFactory* dwrite, const std::wstring& text, float fontSize) {
    if (text.empty()) return 0.0f;
    if (!dwrite) {
        return std::min(BookmarksBar::maxLabelWidth, static_cast<float>(text.size()) * (fontSize * 0.56f));
    }
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                        fontSize, L"", &fmt))) {
        return std::min(BookmarksBar::maxLabelWidth, static_cast<float>(text.size()) * (fontSize * 0.56f));
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt.Get(),
                                        2000.0f, 40.0f, &layout))) {
        return std::min(BookmarksBar::maxLabelWidth, static_cast<float>(text.size()) * (fontSize * 0.56f));
    }
    DWRITE_TEXT_METRICS tm{};
    layout->GetMetrics(&tm);
    return std::min(BookmarksBar::maxLabelWidth, std::ceil(tm.widthIncludingTrailingWhitespace));
}

void collectDirectUrls(const models::Bookmark& folder, std::vector<std::string>& out) {
    if (!folder.children) return;
    for (const auto& c : *folder.children) {
        if (!c.isFolder() && c.url && !c.url->empty()) out.push_back(*c.url);
    }
}

void copyTextToClipboard(HWND hwnd, std::string_view utf8) {
    const std::wstring w = utf8ToWide(utf8);
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    const SIZE_T bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        if (void* ptr = GlobalLock(mem)) {
            std::memcpy(ptr, w.c_str(), bytes);
            GlobalUnlock(mem);
            SetClipboardData(CF_UNICODETEXT, mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

} // namespace

bool BookmarksBar::shouldShow(const core::Preferences& prefs,
                              const core::Bookmarks& bookmarks,
                              bool foldedSidebar,
                              bool activeTabIsBlank,
                              bool hasFullScreenTab) noexcept {
    if (!prefs.bookmarksBar() || prefs.sideBookmarks() || bookmarks.isEmpty() || hasFullScreenTab) {
        return false;
    }
    if (foldedSidebar) {
        return prefs.sidebar() && prefs.bookmarksNewTabOnly() && activeTabIsBlank;
    }
    return !prefs.bookmarksNewTabOnly() || activeTabIsBlank;
}

BookmarksBarLayout BookmarksBar::computeLayout(const D2D1_RECT_F& barRectDip,
                                               const std::vector<models::Bookmark>& roots,
                                               bool iconsOnly,
                                               IDWriteFactory* dwrite) {
    BookmarksBarLayout out;
    const float barWidth = std::max(0.0f, barRectDip.right - barRectDip.left);
    const float openWidth = std::max(0.0f, barWidth - 2.0f * air);
    const float itemTop = barRectDip.top + (height - itemHeight) * 0.5f;

    std::vector<float> widths;
    widths.reserve(roots.size());
    float totalWidth = 0.0f;

    for (size_t i = 0; i < roots.size(); ++i) {
        const auto& node = roots[i];
        const bool bare = core::Bookmarks::isUnnamed(node) || (iconsOnly && !node.isFolder());
        float w = bareWidth;
        if (!bare) {
            const std::wstring labelW = utf8ToWide(core::Bookmarks::label(node));
            const float textW = measureTextWidthDip(dwrite, labelW, 12.0f);
            if (node.isFolder()) {
                // 8 padL + 13 folder + 6 gap + textW + 6 gap + 9 chevron + 8 padR
                w = 8.0f + 13.0f + 6.0f + textW + 6.0f + 9.0f + 8.0f;
            } else {
                // 8 padL + 13 icon + 6 gap + textW + 8 padR
                w = 8.0f + iconSize + 6.0f + textW + 8.0f;
            }
        }
        widths.push_back(w);
        if (i > 0) totalWidth += gap;
        totalWidth += w;
    }

    size_t shown = roots.size();
    if (totalWidth > openWidth) {
        float used = 0.0f;
        shown = 0;
        const float availWithMore = std::max(0.0f, openWidth - moreReserveWidth);
        for (size_t i = 0; i < roots.size(); ++i) {
            const float step = (i == 0 ? 0.0f : gap) + widths[i];
            if (used + step > availWithMore) break;
            used += step;
            ++shown;
        }
        out.hasMore = (shown < roots.size());
    }
    out.shownCount = shown;

    float x = barRectDip.left + air;
    out.items.reserve(roots.size());
    for (size_t i = 0; i < roots.size(); ++i) {
        const bool bare = core::Bookmarks::isUnnamed(roots[i]) || (iconsOnly && !roots[i].isFolder());
        const bool visible = (i < shown);
        D2D1_RECT_F r{x, itemTop, x + widths[i], itemTop + itemHeight};
        out.items.push_back(BarItemLayout{roots[i], r, bare, visible});
        x += widths[i] + gap;
    }

    if (out.hasMore) {
        const float moreRight = barRectDip.right - (air - 4.0f);
        out.moreRect = D2D1::RectF(moreRight - moreButtonSize, itemTop, moreRight, itemTop + itemHeight);
    }
    return out;
}

ID2D1Bitmap* BookmarksBar::bitmapForIcon(ID2D1DeviceContext* ctx,
                                         const engine::DecodedIcon& icon,
                                         const std::string& cacheKey) {
    if (!ctx || icon.bgraPremul.empty()) return nullptr;
    if (cachedCtx_ != ctx) {
        iconBitmapCache_.clear();
        cachedCtx_ = ctx;
    }
    if (const auto it = iconBitmapCache_.find(cacheKey); it != iconBitmapCache_.end()) {
        return it->second.Get();
    }
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    const UINT32 pitch = static_cast<UINT32>(icon.width * 4);
    if (FAILED(ctx->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(icon.width), static_cast<UINT32>(icon.height)),
                                 icon.bgraPremul.data(), pitch, props, &bmp))) {
        return nullptr;
    }
    if (iconBitmapCache_.size() > 256) iconBitmapCache_.clear();
    ID2D1Bitmap* raw = bmp.Get();
    iconBitmapCache_.emplace(cacheKey, std::move(bmp));
    return raw;
}

void BookmarksBar::render(ID2D1DeviceContext* ctx,
                          IDWriteFactory* dwrite,
                          const D2D1_RECT_F& barRectDip,
                          const core::Bookmarks& bookmarks,
                          const engine::FaviconStore* favicons,
                          bool iconsOnly,
                          bool isDark,
                          bool highContrastText) {
    if (!ctx || !dwrite) return;
    const auto roots = bookmarks.roots();
    lastLayout_ = computeLayout(barRectDip, roots, iconsOnly, dwrite);

    const design::RGBA inkColor = design::Palette::ink.resolve(isDark);
    const design::RGBA mutedColor = highContrastText ? inkColor : design::Palette::muted.resolve(isDark);
    const design::RGBA faintColor = design::Palette::faint.resolve(isDark);
    const design::RGBA hoverFill = design::Palette::hover.resolve(isDark);
    const design::RGBA markFill = isDark ? design::gray(1.0f, 0.06f) : design::gray(0.0f, 0.06f);

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    ctx->CreateSolidColorBrush(toD2D(inkColor), &brush);
    if (!brush) return;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> textFmt;
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             12.0f, L"", &textFmt);
    if (textFmt) {
        textFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        textFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
        dwrite->CreateEllipsisTrimmingSign(textFmt.Get(), &ellipsis);
        DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        textFmt->SetTrimming(&trimming, ellipsis.Get());
    }

    Microsoft::WRL::ComPtr<IDWriteTextFormat> markFmt;
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             iconSize * 0.56f, L"", &markFmt);
    if (markFmt) {
        markFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        markFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    for (size_t i = 0; i < lastLayout_.items.size(); ++i) {
        const auto& item = lastLayout_.items[i];
        if (!item.visible) continue;

        if (static_cast<int>(i) == hoveredIndex_) {
            brush->SetColor(toD2D(hoverFill));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(item.rect, itemRadius, itemRadius), brush.Get());
        }

        const float cy = (item.rect.top + item.rect.bottom) * 0.5f;
        const float startX = item.bare ? (item.rect.left + (bareWidth - iconSize) * 0.5f) : (item.rect.left + 8.0f);

        if (item.node.isFolder()) {
            // Simple vector folder outline in muted color
            const float fw = 12.0f;
            const float fh = 9.0f;
            const float fy = cy - fh * 0.5f;
            brush->SetColor(toD2D(mutedColor));
            ctx->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(startX, fy + 1.5f, startX + fw, fy + fh), 1.5f, 1.5f),
                brush.Get(), 1.2f);
            ctx->DrawLine(D2D1::Point2F(startX + 1.0f, fy + 1.5f),
                          D2D1::Point2F(startX + 5.0f, fy + 1.5f), brush.Get(), 1.6f);

            const std::wstring titleW = utf8ToWide(core::Bookmarks::label(item.node));
            const D2D1_RECT_F textRect = D2D1::RectF(startX + 13.0f + 6.0f, item.rect.top,
                                                     item.rect.right - 17.0f, item.rect.bottom);
            if (textFmt) {
                brush->SetColor(toD2D(inkColor));
                ctx->DrawText(titleW.c_str(), static_cast<UINT32>(titleW.size()), textFmt.Get(), textRect, brush.Get());
            }

            // Trailing small chevron
            const float cx = item.rect.right - 11.0f;
            brush->SetColor(toD2D(faintColor));
            ctx->DrawLine(D2D1::Point2F(cx - 2.5f, cy - 1.2f), D2D1::Point2F(cx, cy + 1.5f), brush.Get(), 1.2f);
            ctx->DrawLine(D2D1::Point2F(cx, cy + 1.5f), D2D1::Point2F(cx + 2.5f, cy - 1.2f), brush.Get(), 1.2f);
        } else {
            const D2D1_RECT_F iconRect = D2D1::RectF(startX, cy - iconSize * 0.5f,
                                                     startX + iconSize, cy + iconSize * 0.5f);
            ID2D1Bitmap* favBmp = nullptr;
            if (favicons && item.node.url) {
                if (const auto dec = favicons->cachedIcon(*item.node.url, isDark, false)) {
                    favBmp = bitmapForIcon(ctx, *dec, (*item.node.url) + (isDark ? "#d" : "#l"));
                }
            }
            if (favBmp) {
                ctx->DrawBitmap(favBmp, iconRect);
            } else {
                const float r = iconSize * 0.22f;
                brush->SetColor(toD2D(markFill));
                ctx->FillRoundedRectangle(D2D1::RoundedRect(iconRect, r, r), brush.Get());

                std::wstring letter = L"\x2022";
                if (item.node.url) {
                    const std::string h = core::Address::hostWithoutWWW(*item.node.url);
                    if (!h.empty()) {
                        letter = std::wstring(1, static_cast<wchar_t>(std::towupper(static_cast<unsigned char>(h[0]))));
                    }
                }
                if (markFmt) {
                    brush->SetColor(toD2D(mutedColor));
                    ctx->DrawText(letter.c_str(), static_cast<UINT32>(letter.size()), markFmt.Get(), iconRect, brush.Get());
                }
            }

            if (!item.bare && textFmt) {
                const std::wstring titleW = utf8ToWide(core::Bookmarks::label(item.node));
                const D2D1_RECT_F textRect = D2D1::RectF(startX + iconSize + 6.0f, item.rect.top,
                                                         item.rect.right - 8.0f, item.rect.bottom);
                brush->SetColor(toD2D(inkColor));
                ctx->DrawText(titleW.c_str(), static_cast<UINT32>(titleW.size()), textFmt.Get(), textRect, brush.Get());
            }
        }
    }

    if (lastLayout_.hasMore) {
        if (hoveredMore_) {
            brush->SetColor(toD2D(hoverFill));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(lastLayout_.moreRect, itemRadius, itemRadius), brush.Get());
        }
        const float cx = (lastLayout_.moreRect.left + lastLayout_.moreRect.right) * 0.5f;
        const float cy = (lastLayout_.moreRect.top + lastLayout_.moreRect.bottom) * 0.5f;
        brush->SetColor(toD2D(mutedColor));
        // Draw double chevron >>
        for (float dx : {-2.5f, 1.5f}) {
            ctx->DrawLine(D2D1::Point2F(cx + dx - 1.5f, cy - 2.5f),
                          D2D1::Point2F(cx + dx + 1.5f, cy), brush.Get(), 1.3f);
            ctx->DrawLine(D2D1::Point2F(cx + dx + 1.5f, cy),
                          D2D1::Point2F(cx + dx - 1.5f, cy + 2.5f), brush.Get(), 1.3f);
        }
    }
}

bool BookmarksBar::onMouseMove(float xDip, float yDip, const BookmarksBarLayout& layout) {
    int nextIdx = -1;
    bool nextMore = false;
    if (layout.hasMore && pointInRect(xDip, yDip, layout.moreRect)) {
        nextMore = true;
    } else {
        for (size_t i = 0; i < layout.items.size(); ++i) {
            if (layout.items[i].visible && pointInRect(xDip, yDip, layout.items[i].rect)) {
                nextIdx = static_cast<int>(i);
                break;
            }
        }
    }
    if (nextIdx != hoveredIndex_ || nextMore != hoveredMore_) {
        hoveredIndex_ = nextIdx;
        hoveredMore_ = nextMore;
        return true;
    }
    return false;
}

void BookmarksBar::clearHover() noexcept {
    hoveredIndex_ = -1;
    hoveredMore_ = false;
}

bool BookmarksBar::wantsHandCursor(float xDip, float yDip, const BookmarksBarLayout& layout) const noexcept {
    if (layout.hasMore && pointInRect(xDip, yDip, layout.moreRect)) {
        return true;
    }
    for (const auto& item : layout.items) {
        if (item.visible && pointInRect(xDip, yDip, item.rect)) {
            return true;
        }
    }
    return false;
}

std::optional<std::string> BookmarksBar::tooltipAt(float xDip,
                                                   float yDip,
                                                   const BookmarksBarLayout& layout,
                                                   bool iconsOnly) const {
    if (layout.hasMore && pointInRect(xDip, yDip, layout.moreRect)) {
        return "More Bookmarks";
    }
    for (const auto& item : layout.items) {
        if (!item.visible || !pointInRect(xDip, yDip, item.rect)) continue;
        if (iconsOnly && !item.node.isFolder()) return core::Bookmarks::label(item.node);
        return item.node.url ? *item.node.url : item.node.title;
    }
    return std::nullopt;
}

void BookmarksBar::showFolderMenu(HWND hwnd,
                                  float screenDipX,
                                  float screenDipY,
                                  float dpiScale,
                                  const std::vector<models::Bookmark>& children,
                                  const std::string& menuTitle,
                                  const Callbacks& callbacks) {
    (void)menuTitle;
    struct CmdAction {
        std::optional<std::string> url;
        std::vector<std::string> allUrls;
    };
    std::vector<CmdAction> actions;
    actions.push_back({}); // 1-based menu IDs

    std::function<HMENU(const std::vector<models::Bookmark>&)> buildMenu =
        [&](const std::vector<models::Bookmark>& nodes) -> HMENU {
            HMENU h = CreatePopupMenu();
            if (nodes.empty()) {
                AppendMenuW(h, MF_STRING | MF_GRAYED, 0, L"Empty");
                return h;
            }
            std::vector<std::string> directUrls;
            for (const auto& n : nodes) {
                if (n.isFolder()) {
                    HMENU sub = buildMenu(n.children ? *n.children : std::vector<models::Bookmark>{});
                    AppendMenuW(h, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), utf8ToWide(n.title).c_str());
                } else if (n.url) {
                    directUrls.push_back(*n.url);
                    const UINT cmdId = static_cast<UINT>(actions.size());
                    actions.push_back(CmdAction{n.url, {}});
                    AppendMenuW(h, MF_STRING, cmdId, utf8ToWide(core::Bookmarks::label(n)).c_str());
                }
            }
            if (directUrls.size() > 1) {
                AppendMenuW(h, MF_SEPARATOR, 0, nullptr);
                const UINT cmdId = static_cast<UINT>(actions.size());
                actions.push_back(CmdAction{std::nullopt, std::move(directUrls)});
                AppendMenuW(h, MF_STRING, cmdId, L"Open All in New Tabs");
            }
            return h;
        };

    HMENU rootMenu = buildMenu(children);
    POINT pt{static_cast<LONG>(std::lround(screenDipX * dpiScale)),
             static_cast<LONG>(std::lround(screenDipY * dpiScale))};
    ClientToScreen(hwnd, &pt);
    const UINT chosen = static_cast<UINT>(
        TrackPopupMenuEx(rootMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, hwnd, nullptr));
    DestroyMenu(rootMenu);

    if (chosen > 0 && chosen < actions.size()) {
        const auto& act = actions[chosen];
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (act.url && callbacks.onOpenUrl) {
            callbacks.onOpenUrl(*act.url, ctrl, !ctrl || shift);
        } else if (!act.allUrls.empty() && callbacks.onOpenAll) {
            callbacks.onOpenAll(act.allUrls, false);
        }
    }
}

bool BookmarksBar::handleLeftClick(HWND hwnd,
                                   float xDip,
                                   float yDip,
                                   bool ctrlHeld,
                                   bool shiftHeld,
                                   bool middleButton,
                                   float dpiScale,
                                   core::Bookmarks& bookmarks,
                                   const BookmarksBarLayout& layout,
                                   const Callbacks& callbacks) {
    if (!middleButton && layout.hasMore && pointInRect(xDip, yDip, layout.moreRect)) {
        const auto roots = bookmarks.roots();
        std::vector<models::Bookmark> overflow;
        if (layout.shownCount < roots.size()) {
            overflow.insert(overflow.end(), roots.begin() + static_cast<ptrdiff_t>(layout.shownCount), roots.end());
        }
        showFolderMenu(hwnd, layout.moreRect.left, layout.moreRect.bottom + 2.0f,
                       dpiScale, overflow, "More Bookmarks", callbacks);
        return true;
    }

    for (const auto& item : layout.items) {
        if (!item.visible || !pointInRect(xDip, yDip, item.rect)) continue;
        if (item.node.isFolder()) {
            if (middleButton || ctrlHeld) {
                std::vector<std::string> urls;
                collectDirectUrls(item.node, urls);
                if (!urls.empty() && callbacks.onOpenAll) callbacks.onOpenAll(urls, false);
            } else {
                showFolderMenu(hwnd, item.rect.left, item.rect.bottom + 2.0f, dpiScale,
                               item.node.children ? *item.node.children : std::vector<models::Bookmark>{},
                               item.node.title, callbacks);
            }
            return true;
        }
        if (item.node.url && callbacks.onOpenUrl) {
            const bool background = middleButton || ctrlHeld;
            const bool fg = middleButton ? shiftHeld : !background;
            callbacks.onOpenUrl(*item.node.url, background, fg);
            return true;
        }
    }
    return false;
}

bool BookmarksBar::handleRightClick(HWND hwnd,
                                    float xDip,
                                    float yDip,
                                    float dpiScale,
                                    core::Preferences& prefs,
                                    core::Bookmarks& bookmarks,
                                    const BookmarksBarLayout& layout,
                                    const Callbacks& callbacks) {
    const models::Bookmark* target = nullptr;
    for (const auto& item : layout.items) {
        if (item.visible && pointInRect(xDip, yDip, item.rect)) {
            target = &item.node;
            break;
        }
    }

    enum CmdId {
        kOpenNewTab = 100,
        kOpenNewWindow,
        kOpenPrivate,
        kOpenAllTabs,
        kOpenAllWindow,
        kRename,
        kEditAddr,
        kCopyLink,
        kNewFolderInside,
        kRemove,
        kBarNewFolder,
        kToggleIconsOnly,
        kShowBookmarks,
        kHideBar,
        kMoveToBase = 1000,
    };

    HMENU menu = CreatePopupMenu();
    std::vector<std::optional<std::string>> moveTargets; // 0 = root

    if (target && !target->isFolder()) {
        AppendMenuW(menu, MF_STRING, kOpenNewTab, L"Open in New Tab");
        AppendMenuW(menu, MF_STRING, kOpenNewWindow, L"Open in New Window");
        AppendMenuW(menu, MF_STRING, kOpenPrivate, L"Open in Private Tab");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kRename, L"Rename\x2026");
        AppendMenuW(menu, MF_STRING, kEditAddr, L"Edit Address\x2026");
        AppendMenuW(menu, MF_STRING, kCopyLink, L"Copy Link");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    } else if (target && target->isFolder()) {
        AppendMenuW(menu, MF_STRING, kOpenAllTabs, L"Open All in New Tabs");
        AppendMenuW(menu, MF_STRING, kOpenAllWindow, L"Open All in New Window");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kRename, L"Rename\x2026");
        AppendMenuW(menu, MF_STRING, kNewFolderInside, L"New Folder Inside\x2026");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }

    if (target) {
        HMENU moveMenu = CreatePopupMenu();
        moveTargets.push_back(std::nullopt);
        AppendMenuW(moveMenu, MF_STRING, kMoveToBase, L"Bookmarks Root");
        std::function<bool(const models::Bookmark&, std::string_view)> hasDescendant =
            [&](const models::Bookmark& node, std::string_view needleId) -> bool {
                if (node.id == needleId) return true;
                if (node.children) {
                    for (const auto& c : *node.children) {
                        if (hasDescendant(c, needleId)) return true;
                    }
                }
                return false;
            };
        for (const auto& [fId, depth] : bookmarks.allFoldersIndented()) {
            if (hasDescendant(*target, fId)) continue;
            if (const auto f = bookmarks.find(fId)) {
                const UINT cmd = kMoveToBase + static_cast<UINT>(moveTargets.size());
                moveTargets.push_back(fId);
                std::wstring label(static_cast<size_t>(depth) * 2, L' ');
                label += utf8ToWide(f->title);
                AppendMenuW(moveMenu, MF_STRING, cmd, label.c_str());
            }
        }
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(moveMenu), L"Move to");
        AppendMenuW(menu, MF_STRING, kRemove, L"Remove");
    } else {
        AppendMenuW(menu, MF_STRING, kBarNewFolder, L"New Folder\x2026");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (prefs.bookmarksIconsOnly() ? MF_CHECKED : 0),
                    kToggleIconsOnly, L"Show Icons Only");
        AppendMenuW(menu, MF_STRING, kShowBookmarks, L"Show Bookmarks\x2026");
        AppendMenuW(menu, MF_STRING, kHideBar, L"Hide Bookmarks Bar");
    }

    POINT pt{static_cast<LONG>(std::lround(xDip * dpiScale)),
             static_cast<LONG>(std::lround(yDip * dpiScale))};
    ClientToScreen(hwnd, &pt);
    const UINT cmd = static_cast<UINT>(
        TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, hwnd, nullptr));
    DestroyMenu(menu);

    if (cmd == 0) return true;
    if (cmd == kToggleIconsOnly) {
        prefs.setBookmarksIconsOnly(!prefs.bookmarksIconsOnly());
    } else if (cmd == kHideBar) {
        prefs.setBookmarksBar(false);
    } else if (cmd == kShowBookmarks && callbacks.onShowBookmarksPage) {
        callbacks.onShowBookmarksPage();
    } else if (cmd == kBarNewFolder && callbacks.onRequestNewFolder) {
        callbacks.onRequestNewFolder(std::nullopt);
    } else if (target) {
        if (cmd == kOpenNewTab && target->url && callbacks.onOpenUrl) {
            callbacks.onOpenUrl(*target->url, true, false);
        } else if (cmd == kOpenNewWindow && target->url && callbacks.onOpenSpecial) {
            callbacks.onOpenSpecial(*target->url, false, true);
        } else if (cmd == kOpenPrivate && target->url && callbacks.onOpenSpecial) {
            callbacks.onOpenSpecial(*target->url, true, false);
        } else if ((cmd == kOpenAllTabs || cmd == kOpenAllWindow) && callbacks.onOpenAll) {
            std::vector<std::string> urls;
            collectDirectUrls(*target, urls);
            if (!urls.empty()) callbacks.onOpenAll(urls, cmd == kOpenAllWindow);
        } else if (cmd == kRename && callbacks.onRequestRename) {
            callbacks.onRequestRename(target->id);
        } else if (cmd == kEditAddr && callbacks.onRequestEditUrl) {
            callbacks.onRequestEditUrl(target->id);
        } else if (cmd == kCopyLink && target->url) {
            copyTextToClipboard(hwnd, *target->url);
        } else if (cmd == kNewFolderInside && callbacks.onRequestNewFolder) {
            callbacks.onRequestNewFolder(target->id);
        } else if (cmd == kRemove) {
            if (target->isFolder() && bookmarks.hasChildren(target->id)) {
                const int ans = MessageBoxW(
                    hwnd,
                    L"Remove this folder and all bookmarks inside it?",
                    L"Remove Folder",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
                if (ans != IDYES) return true;
            }
            bookmarks.remove(target->id);
        } else if (cmd >= kMoveToBase && cmd - kMoveToBase < moveTargets.size()) {
            bookmarks.move(target->id, moveTargets[cmd - kMoveToBase], SIZE_MAX);
        }
    }
    return true;
}

} // namespace search::ui
