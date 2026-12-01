#include "ui/TabSwitcherView.hpp"

#include "ui/TextFieldKit.hpp"

#include <algorithm>
#include <cmath>

namespace search::ui {

void TabSwitcherView::setCallbacks(Callbacks cb) {
    callbacks_ = std::move(cb);
}

std::vector<SwitcherCardEntry> TabSwitcherView::buildEntries(const core::TabSwitcher& switcher,
                                                             const engine::TabManager& tabManager) {
    std::vector<SwitcherCardEntry> out;
    const auto& ids = switcher.candidates();
    out.reserve(std::min(ids.size(), maxCandidates));
    for (size_t i = 0; i < ids.size() && i < maxCandidates; ++i) {
        if (const engine::Tab* t = tabManager.findTabByChromeId(ids[i])) {
            SwitcherCardEntry e;
            e.tabId = t->id();
            e.chromeId = t->chromeId();
            e.label = t->label();
            e.url = t->url();
            e.monogram = t->monogram();
            e.isBlank = t->isBlank();
            e.isPrivate = t->isPrivate();
            e.asleep = t->isAsleep();
            e.muted = t->isMuted();
            e.preview = t->cachedPreview() ? t->cachedPreview() : t->cover();
            out.push_back(std::move(e));
        }
    }
    return out;
}

const TabSwitcherView::Layout& TabSwitcherView::computeLayout(float clientWidthDip,
                                                              float clientHeightDip,
                                                              const core::TabSwitcher& switcher,
                                                              const core::Preferences& prefs,
                                                              const std::vector<SwitcherCardEntry>& entries) {
    Layout out;
    out.backdropRect = ChromeBox{0.0f, 0.0f, clientWidthDip, clientHeightDip};
    if (!switcher.isVisible() || entries.empty()) {
        lastLayout_ = std::move(out);
        return lastLayout_;
    }

    out.visible = true;
    const size_t shownCount = std::min(entries.size(), maxCandidates);
    const size_t colCount = std::min(columns, shownCount);
    const size_t rowCount = (shownCount + columns - 1) / columns;

    const size_t moonCount = std::min(switcher.moons().size(), maxMoons);
    const size_t moonCols = (moonCount > 0) ? ((moonCount + 2) / 3) : 0;
    const float moonRoom = (moonCols > 0) ? (8.0f + static_cast<float>(moonCols - 1) * 6.0f + 16.0f) : 0.0f;

    const float availW = std::max(minCardWidthDip, clientWidthDip - 64.0f -
                                                       static_cast<float>(colCount > 0 ? colCount - 1 : 0) * gridGapDip -
                                                       moonRoom);
    const float denom = static_cast<float>(colCount) + moonScale * static_cast<float>(moonCols);
    const float cardW = std::clamp(availW / std::max(1.0f, denom), minCardWidthDip, maxCardWidthDip);
    const float previewH = std::max(28.0f, (cardW - 16.0f) * 0.62f);
    const float cardH = previewH + 39.0f;

    const float gridW =
        static_cast<float>(colCount) * cardW + static_cast<float>(colCount > 0 ? colCount - 1 : 0) * gridGapDip;
    const float gridH =
        static_cast<float>(rowCount) * cardH + static_cast<float>(rowCount > 0 ? rowCount - 1 : 0) * gridGapDip;

    out.showLegend = prefs.switcherKeys();
    const float legendH = out.showLegend ? 24.0f : 0.0f;
    const float panelW = gridW + panelPadDip * 2.0f;
    const float panelH = gridH + panelPadDip * 2.0f + legendH;
    const float panelL = std::max(8.0f, (clientWidthDip - panelW) * 0.5f);
    const float panelT = std::max(8.0f, (clientHeightDip - panelH) * 0.5f);
    out.panelRect = ChromeBox{panelL, panelT, panelL + panelW, panelT + panelH};

    if (out.showLegend) {
        out.legendRect = ChromeBox{panelL + panelPadDip, panelT + panelPadDip + gridH + 6.0f,
                                   panelL + panelW - panelPadDip, panelT + panelH - 4.0f};
    }

    const auto selectedId = switcher.selectedId();
    for (size_t i = 0; i < shownCount; ++i) {
        const size_t c = i % columns;
        const size_t r = i / columns;
        const float x = panelL + panelPadDip + static_cast<float>(c) * (cardW + gridGapDip);
        const float y = panelT + panelPadDip + static_cast<float>(r) * (cardH + gridGapDip);

        CardLayout cl;
        cl.entry = entries[i];
        cl.rect = ChromeBox{x, y, x + cardW, y + cardH};
        cl.previewRect = ChromeBox{x + 8.0f, y + 8.0f, x + cardW - 8.0f, y + 8.0f + previewH};
        cl.selected = (selectedId.has_value() && *selectedId == cl.entry.chromeId);

        const float titleTop = cl.previewRect.bottom + 7.0f;
        const float titleBottom = cl.rect.bottom - 8.0f;
        float txL = x + 8.0f;
        float txR = x + cardW - 8.0f;

        if (prefs.glyph() == design::Glyph::Icons && !cl.entry.isBlank) {
            const float icY = (titleTop + titleBottom) * 0.5f;
            cl.iconRect = ChromeBox{txL, icY - 6.5f, txL + 13.0f, icY + 6.5f};
            txL += 19.0f;
        }
        if (cl.entry.muted) {
            const float mY = (titleTop + titleBottom) * 0.5f;
            cl.muteRect = ChromeBox{txR - 12.0f, mY - 6.0f, txR, mY + 6.0f};
            txR -= 15.0f;
        }
        cl.titleRect = ChromeBox{txL, titleTop, std::max(txL, txR), titleBottom};

        out.switcherRects.emplace_back(cl.entry.chromeId, cl.rect.toCoreRect());
        out.cards.push_back(std::move(cl));
    }

    lastLayout_ = std::move(out);
    return lastLayout_;
}

void TabSwitcherView::render(ID2D1DeviceContext* ctx,
                             IDWriteFactory* dwrite,
                             const core::TabSwitcher& switcher,
                             const core::Preferences& prefs,
                             const std::vector<SwitcherCardEntry>& entries,
                             const engine::FaviconStore* favicons,
                             const motion::MotionPolicy& policy,
                             bool isDark) {
    const float clientW = ctx ? ctx->GetSize().width : static_cast<float>(design::Metrics::defaultWindowWidth);
    const float clientH = ctx ? ctx->GetSize().height : static_cast<float>(design::Metrics::defaultWindowHeight);
    const Layout& layout = computeLayout(clientW, clientH, switcher, prefs, entries);
    if (!ctx || !dwrite || !layout.visible) {
        return;
    }

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(ctx->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &brush))) {
        return;
    }

    // 1. Soft modal backdrop + Panel
    brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f));
    ctx->FillRectangle(TabChromeDraw::toD2D(layout.backdropRect), brush.Get());

    brush->SetColor(TabChromeDraw::toColor(design::Palette::ground.resolve(isDark)));
    ctx->FillRoundedRectangle(
        D2D1::RoundedRect(TabChromeDraw::toD2D(layout.panelRect), panelRadiusDip, panelRadiusDip), brush.Get());
    brush->SetColor(TabChromeDraw::toColor(design::Palette::hairline.resolve(isDark)));
    ctx->DrawRoundedRectangle(
        D2D1::RoundedRect(TabChromeDraw::toD2D(layout.panelRect), panelRadiusDip, panelRadiusDip), brush.Get(), 1.0f);

    // 2. Animated selection ring/fill behind selected card
    for (const auto& card : layout.cards) {
        if (card.selected) {
            selectionLens_.aim(card.rect, card.entry.chromeId, "switcher", policy);
            break;
        }
    }
    if (selectionLens_.hasTarget()) {
        const ChromeBox selBox = selectionLens_.currentBox();
        brush->SetColor(TabChromeDraw::toColor(design::Palette::faint.resolve(isDark)));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(selBox), cardRadiusDip, cardRadiusDip),
                                  brush.Get());
    }

    // 3. Cards (preview thumbnail or icon/monogram fallback + title + mute glyph)
    for (const auto& card : layout.cards) {
        brush->SetColor(TabChromeDraw::toColor(design::Palette::hover.resolve(isDark)));
        ctx->FillRoundedRectangle(
            D2D1::RoundedRect(TabChromeDraw::toD2D(card.previewRect), previewRadiusDip, previewRadiusDip),
            brush.Get());

        bool drewPreview = false;
        if (!card.entry.isPrivate && card.entry.preview && (!card.entry.asleep || card.entry.preview != nullptr)) {
            auto& cache = previewCaches_[card.entry.chromeId];
            if (ID2D1Bitmap* bmp = cache.bitmapFor(ctx, card.entry.preview.get())) {
                ctx->PushAxisAlignedClip(TabChromeDraw::toD2D(card.previewRect), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                const D2D1_SIZE_F bmpSz = bmp->GetSize();
                const float scale = std::max(card.previewRect.width() / std::max(1.0f, bmpSz.width),
                                             card.previewRect.height() / std::max(1.0f, bmpSz.height));
                const D2D1_RECT_F dst = D2D1::RectF(card.previewRect.left, card.previewRect.top,
                                                    card.previewRect.left + bmpSz.width * scale,
                                                    card.previewRect.top + bmpSz.height * scale);
                ctx->DrawBitmap(bmp, dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                ctx->PopAxisAlignedClip();
                drewPreview = true;
            }
        }
        if (!drewPreview) {
            const ChromeBox centerIc{card.previewRect.midX() - 13.0f, card.previewRect.midY() - 13.0f,
                                     card.previewRect.midX() + 13.0f, card.previewRect.midY() + 13.0f};
            TabChromeDraw::drawFaviconOrMonogram(ctx, dwrite, brush.Get(), iconCache_, favicons, centerIc,
                                                 card.entry.url, card.entry.monogram, 1.0f, isDark,
                                                 card.entry.isPrivate, false);
        }

        if (!card.iconRect.empty()) {
            TabChromeDraw::drawFaviconOrMonogram(ctx, dwrite, brush.Get(), iconCache_, favicons, card.iconRect,
                                                 card.entry.url, card.entry.monogram, 1.0f, isDark,
                                                 card.entry.isPrivate, false);
        }
        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), textkit::utf8ToWide(card.entry.label),
                                          card.titleRect, 11.5f, false, DWRITE_TEXT_ALIGNMENT_LEADING,
                                          TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)));
        if (!card.muteRect.empty()) {
            TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), L"🔇", card.muteRect, 9.5f, false,
                                              DWRITE_TEXT_ALIGNMENT_CENTER,
                                              TabChromeDraw::toColor(design::Palette::muted.resolve(isDark)), false);
        }
    }

    // 4. Key-actions legend (`prefs.switcherKeys`)
    if (layout.showLegend && !layout.legendRect.empty()) {
        const std::wstring legendText = layout.selectedIsMoon
                                            ? L"Ctrl+W Close   Ctrl+R Reload   Ctrl+M Mute   Ctrl+O Open"
                                            : L"Ctrl+W Close   Ctrl+R Reload   Ctrl+M Mute";
        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), legendText, layout.legendRect, 10.5f, false,
                                          DWRITE_TEXT_ALIGNMENT_CENTER,
                                          TabChromeDraw::toColor(design::Palette::muted.resolve(isDark)), false);
    }
}

bool TabSwitcherView::onMouseMove(float xDip, float yDip, core::TabSwitcher& switcher) {
    if (!lastLayout_.visible) {
        return false;
    }
    return switcher.hover(xDip, yDip, lastLayout_.switcherRects);
}

bool TabSwitcherView::onLeftClick(float xDip, float yDip, core::TabSwitcher& switcher) {
    if (!lastLayout_.visible) {
        return false;
    }
    const auto outcome =
        switcher.click(xDip, yDip, lastLayout_.panelRect.toCoreRect(), lastLayout_.switcherRects);
    if (outcome.pickedTabId.has_value() && callbacks_.onPick) {
        callbacks_.onPick(*outcome.pickedTabId);
    } else if (outcome.canceled && callbacks_.onCancel) {
        callbacks_.onCancel();
    }
    return outcome.consumed;
}

bool TabSwitcherView::tick(double dtSeconds, const motion::MotionPolicy& policy) noexcept {
    return selectionLens_.step(dtSeconds, policy);
}

void TabSwitcherView::resetCaches() noexcept {
    iconCache_.reset();
    previewCaches_.clear();
    selectionLens_.reset();
}

} // namespace search::ui
