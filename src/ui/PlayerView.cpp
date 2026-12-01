#include "ui/PlayerView.hpp"

#include "ui/TextFieldKit.hpp"

#include <algorithm>

namespace search::ui {

void PlayerView::setCallbacks(Callbacks cb) {
    callbacks_ = std::move(cb);
}

bool PlayerView::shouldShow(const core::Preferences& prefs,
                            const std::vector<PlayerRowEntry>& entries) noexcept {
    return prefs.showsPlayer() && prefs.sidebar() && !prefs.iconColumn() && !entries.empty();
}

std::vector<PlayerRowEntry> PlayerView::buildEntries(const engine::PlayerController& player,
                                                    const engine::TabManager& tabManager,
                                                    const core::Preferences& prefs) {
    if (!prefs.showsPlayer() || !prefs.sidebar() || prefs.iconColumn()) {
        return {};
    }
    std::vector<PlayerRowEntry> out;
    const std::vector<uint64_t> ids = player.players();
    out.reserve(ids.size());
    for (uint64_t id : ids) {
        if (const engine::Tab* t = tabManager.findTab(id)) {
            PlayerRowEntry e;
            e.tabId = t->id();
            e.label = t->label();
            e.url = t->url();
            e.monogram = t->monogram();
            e.stilled = t->isStilled();
            e.isPrivate = t->isPrivate();
            out.push_back(std::move(e));
        }
    }
    return out;
}

float PlayerView::requiredHeight(const core::Preferences& prefs, size_t count) noexcept {
    if (count == 0 || !prefs.showsPlayer() || !prefs.sidebar() || prefs.iconColumn()) {
        return 0.0f;
    }
    const float rowH = static_cast<float>(prefs.sideRow());
    return static_cast<float>(count) * rowH + static_cast<float>(count - 1) * cardGapDip + bottomGapDip;
}

const PlayerView::Layout& PlayerView::computeLayout(const ChromeBox& regionDip,
                                                    const core::Preferences& prefs,
                                                    const std::vector<PlayerRowEntry>& entries) {
    Layout out;
    if (!shouldShow(prefs, entries) || regionDip.empty()) {
        lastLayout_ = std::move(out);
        return lastLayout_;
    }

    out.visible = true;
    const float rowH = static_cast<float>(prefs.sideRow());
    const float iconSz = prefs.roomyTabs() ? 17.0f : 15.0f;
    float y = regionDip.bottom - bottomGapDip;

    // Anchor stack flush to `regionDip.bottom - playerGap` (`4` DIP above SideFoot) upward
    std::vector<ChromeBox> rects;
    rects.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        const float top = y - rowH;
        if (top < regionDip.top) {
            break;
        }
        rects.push_back(ChromeBox{regionDip.left, top, regionDip.right, y});
        y = top - cardGapDip;
    }
    std::reverse(rects.begin(), rects.end());

    float minTop = regionDip.bottom;
    for (size_t i = 0; i < rects.size() && i < entries.size(); ++i) {
        const ChromeBox& box = rects[i];
        minTop = std::min(minTop, box.top);
        const auto& e = entries[i];

        RenderedCard card;
        card.entry = e;
        card.rect = box;
        card.hovered = (hovered_.tabId == e.tabId && hovered_.kind != HitKind::None);
        card.hoveredPlayPause = (hovered_.tabId == e.tabId && hovered_.kind == HitKind::PlayPauseButton);
        card.hoveredPutAway = (hovered_.tabId == e.tabId && hovered_.kind == HitKind::PutAwayButton);

        card.iconRect = ChromeBox{box.left + 10.0f, box.midY() - iconSz * 0.5f,
                                  box.left + 10.0f + iconSz, box.midY() + iconSz * 0.5f};

        float rightLimit = box.right - 7.0f;
        // Put Away button appears on hover when `stilled` (`Player.swift` parity)
        if (e.stilled && card.hovered) {
            card.putAwayRect = ChromeBox{rightLimit - 15.0f, box.midY() - 7.5f, rightLimit, box.midY() + 7.5f};
            rightLimit -= 17.0f;
        }
        card.playPauseRect = ChromeBox{rightLimit - 15.0f, box.midY() - 7.5f, rightLimit, box.midY() + 7.5f};
        rightLimit -= 19.0f;

        card.titleRect = ChromeBox{card.iconRect.right + 8.0f, box.top,
                                   std::max(card.iconRect.right + 8.0f, rightLimit), box.bottom};

        out.hits.push_back(HitTarget{HitKind::RowCard, e.tabId, card.rect});
        out.hits.push_back(HitTarget{HitKind::PlayPauseButton, e.tabId, card.playPauseRect});
        if (!card.putAwayRect.empty()) {
            out.hits.push_back(HitTarget{HitKind::PutAwayButton, e.tabId, card.putAwayRect});
        }
        out.cards.push_back(std::move(card));
    }

    if (!out.cards.empty()) {
        out.totalRect = ChromeBox{regionDip.left, minTop, regionDip.right, regionDip.bottom};
    } else {
        out.visible = false;
    }
    lastLayout_ = std::move(out);
    return lastLayout_;
}

void PlayerView::render(ID2D1DeviceContext* ctx,
                        IDWriteFactory* dwrite,
                        const ChromeBox& regionDip,
                        const core::Preferences& prefs,
                        const std::vector<PlayerRowEntry>& entries,
                        const engine::FaviconStore* favicons,
                        bool isDark,
                        bool isFrameSurface) {
    const Layout& layout = computeLayout(regionDip, prefs, entries);
    if (!ctx || !dwrite || !layout.visible) {
        return;
    }
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(ctx->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &brush))) {
        return;
    }

    const auto& greys = isFrameSurface ? design::Greys::frameGround() : design::Greys::whiteGround();
    for (const auto& card : layout.cards) {
        if (card.hovered) {
            brush->SetColor(TabChromeDraw::toColor(greys.hover.resolve(isDark)));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(card.rect), cardRadiusDip, cardRadiusDip),
                                      brush.Get());
        }
        brush->SetColor(TabChromeDraw::toColor(design::Palette::hairline.resolve(isDark)));
        ctx->DrawRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(card.rect), cardRadiusDip, cardRadiusDip),
                                  brush.Get(), 1.0f);

        TabChromeDraw::drawFaviconOrMonogram(ctx, dwrite, brush.Get(), iconCache_, favicons, card.iconRect,
                                             card.entry.url, card.entry.monogram, 1.0f, isDark,
                                             card.entry.isPrivate, false);

        const design::RGBA textCol = card.hovered ? design::Palette::ink.resolve(isDark).withAlpha(0.7f)
                                                  : design::Palette::muted.resolve(isDark);
        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), textkit::utf8ToWide(card.entry.label),
                                          card.titleRect, static_cast<float>(prefs.sideTitle()), false,
                                          DWRITE_TEXT_ALIGNMENT_LEADING, TabChromeDraw::toColor(textCol));

        auto drawBtn = [&](const ChromeBox& r, std::wstring_view sym, bool hov) {
            if (r.empty()) return;
            if (hov) {
                brush->SetColor(TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.07f)));
                ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.midX(), r.midY()), r.width() * 0.5f, r.height() * 0.5f),
                                 brush.Get());
            }
            TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), sym, r, 8.5f, true,
                                              DWRITE_TEXT_ALIGNMENT_CENTER,
                                              TabChromeDraw::toColor(design::Palette::muted.resolve(isDark)), false);
        };
        drawBtn(card.putAwayRect, L"✕", card.hoveredPutAway);
        drawBtn(card.playPauseRect, card.entry.stilled ? L"▶" : L"❚❚", card.hoveredPlayPause);
    }
}

PlayerView::HitTarget PlayerView::hitTest(float xDip, float yDip) const noexcept {
    for (size_t i = lastLayout_.hits.size(); i-- > 0;) {
        if (lastLayout_.hits[i].rect.contains(xDip, yDip)) {
            return lastLayout_.hits[i];
        }
    }
    return HitTarget{};
}

bool PlayerView::onMouseMove(float xDip, float yDip) noexcept {
    const HitTarget next = hitTest(xDip, yDip);
    const bool changed = (next.kind != hovered_.kind || next.tabId != hovered_.tabId);
    hovered_ = next;
    return changed;
}

bool PlayerView::onLeftClick(float xDip, float yDip) {
    const HitTarget hit = hitTest(xDip, yDip);
    switch (hit.kind) {
    case HitKind::RowCard:
        if (callbacks_.onGoToPlayer) callbacks_.onGoToPlayer(hit.tabId);
        return true;
    case HitKind::PlayPauseButton:
        if (callbacks_.onToggleStill) callbacks_.onToggleStill(hit.tabId);
        return true;
    case HitKind::PutAwayButton:
        if (callbacks_.onPutAway) callbacks_.onPutAway(hit.tabId);
        return true;
    default:
        return false;
    }
}

bool PlayerView::wantsHandCursor(float xDip, float yDip) const noexcept {
    return hitTest(xDip, yDip).kind != HitKind::None;
}

} // namespace search::ui
