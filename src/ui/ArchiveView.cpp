#include "ui/ArchiveView.hpp"

#include "ui/TextFieldKit.hpp"

#include <algorithm>

namespace search::ui {

void ArchiveView::setCallbacks(Callbacks cb) {
    callbacks_ = std::move(cb);
}

std::string ArchiveView::emptyStateMessage(std::string_view huntQuery,
                                           const core::Preferences& prefs) noexcept {
    if (!huntQuery.empty()) {
        return "Nothing matches.";
    }
    if (!prefs.tabLifeSeconds().has_value()) {
        return "Tabs never close by themselves (Settings \xE2\x80\xBA Tabs).";
    }
    return "Nothing yet. Tabs Search closes for you land here.";
}

const ArchiveView::Layout& ArchiveView::computeLayout(float colLeftDip,
                                                      float colRightDip,
                                                      float startYDip,
                                                      std::string_view huntQuery,
                                                      const core::Archive* archive,
                                                      const core::Preferences& prefs,
                                                      std::optional<double> nowUnixOverride) {
    Layout out;
    const double nowUnix = nowUnixOverride.value_or(core::Archive::currentUnixSeconds());
    const std::vector<core::ArchivedTab> listed = archive ? archive->listed(huntQuery, nowUnix) : std::vector<core::ArchivedTab>{};

    float y = startYDip;
    if (listed.empty()) {
        out.isEmpty = true;
        out.emptyMessage = emptyStateMessage(huntQuery, prefs);
        out.emptyCardRect = ChromeBox{colLeftDip, y, colRightDip, y + 64.0f};
        y = out.emptyCardRect.bottom + 14.0f;
    } else {
        out.isEmpty = false;
        std::string currentHeader;
        for (const auto& entry : listed) {
            const std::string hdr = core::Archive::formatDayHeader(entry.closedUnix, nowUnix);
            if (out.sections.empty() || hdr != currentHeader) {
                currentHeader = hdr;
                if (!out.sections.empty()) {
                    y += 14.0f;
                }
                DaySection sec;
                sec.header = hdr;
                sec.headerRect = ChromeBox{colLeftDip + 4.0f, y, colRightDip, y + 22.0f};
                y += 24.0f;
                sec.cardRect = ChromeBox{colLeftDip, y, colRightDip, y};
                out.sections.push_back(std::move(sec));
            }
            DaySection& sec = out.sections.back();
            DaySection::Row row;
            row.entry = entry;
            row.rect = ChromeBox{colLeftDip, y, colRightDip, y + rowHeightDip};
            row.hovered = (hovered_.kind != HitKind::None && hovered_.entryId == entry.id);
            row.removeHovered = (hovered_.kind == HitKind::RemoveButton && hovered_.entryId == entry.id);
            row.clockText = core::Archive::formatClock(entry.closedUnix);

            row.iconRect = ChromeBox{colLeftDip + 14.0f, row.rect.midY() - iconSizeDip * 0.5f,
                                     colLeftDip + 14.0f + iconSizeDip, row.rect.midY() + iconSizeDip * 0.5f};

            const float trailW = row.hovered ? 64.0f : 44.0f;
            row.clockOrRemoveRect = ChromeBox{colRightDip - 14.0f - trailW, row.rect.midY() - 11.0f,
                                              colRightDip - 14.0f, row.rect.midY() + 11.0f};

            const float textLeft = row.iconRect.right + 12.0f;
            const float textRight = std::max(textLeft, row.clockOrRemoveRect.left - 8.0f);
            row.titleRect = ChromeBox{textLeft, row.rect.top + 8.0f, textRight, row.rect.top + 25.0f};
            row.siteRect = ChromeBox{textLeft, row.rect.top + 25.0f, textRight, row.rect.bottom - 7.0f};

            out.hits.push_back(HitTarget{HitKind::ArchiveRow, entry.id, entry.url, row.rect});
            if (row.hovered) {
                out.hits.push_back(HitTarget{HitKind::RemoveButton, entry.id, entry.url, row.clockOrRemoveRect});
            }

            y += rowHeightDip;
            sec.cardRect.bottom = y;
            sec.rows.push_back(std::move(row));
        }
        y += 14.0f;
    }

    const size_t totalStored = archive ? archive->count() : 0;
    const size_t shownCount = listed.size();
    out.footerRect = ChromeBox{colLeftDip + 4.0f, y, colRightDip - 4.0f, y + 30.0f};
    out.footerText = std::to_string(shownCount) + (shownCount == 1 ? " tab" : " tabs") + " \xC2\xB7 kept for 30 days";
    if (totalStored > 0) {
        out.clearButtonRect = ChromeBox{colRightDip - 74.0f, y + 2.0f, colRightDip - 4.0f, y + 28.0f};
        out.clearHovered = (hovered_.kind == HitKind::ClearButton);
        out.hits.push_back(HitTarget{HitKind::ClearButton, {}, {}, out.clearButtonRect});
    }
    y += 34.0f;
    out.bottomY = y;

    lastLayout_ = std::move(out);
    return lastLayout_;
}

void ArchiveView::render(ID2D1DeviceContext* ctx,
                       IDWriteFactory* dwrite,
                       ID2D1SolidColorBrush* brush,
                       const core::Preferences& prefs,
                       const engine::FaviconStore* favicons,
                       bool isDark) {
    (void)prefs;
    if (!ctx || !dwrite || !brush) {
        return;
    }
    const design::RGBA ground = design::Palette::ground.resolve(isDark);
    const design::RGBA ink = design::Palette::ink.resolve(isDark);
    const design::RGBA muted = design::Palette::muted.resolve(isDark);
    const design::RGBA faint = design::Palette::faint.resolve(isDark);
    const design::RGBA hairline = design::Palette::hairline.resolve(isDark);
    const design::RGBA hoverCol = design::Palette::hover.resolve(isDark);
    const design::RGBA washCol = design::Palette::wash.resolve(isDark);

    if (lastLayout_.isEmpty) {
        brush->SetColor(TabChromeDraw::toColor(ground));
        ctx->FillRoundedRectangle(
            D2D1::RoundedRect(TabChromeDraw::toD2D(lastLayout_.emptyCardRect), cardRadiusDip, cardRadiusDip), brush);
        brush->SetColor(TabChromeDraw::toColor(hairline));
        ctx->DrawRoundedRectangle(
            D2D1::RoundedRect(TabChromeDraw::toD2D(lastLayout_.emptyCardRect), cardRadiusDip, cardRadiusDip), brush,
            1.0f);
        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, textkit::utf8ToWide(lastLayout_.emptyMessage),
                                          lastLayout_.emptyCardRect, 13.0f, false, DWRITE_TEXT_ALIGNMENT_CENTER,
                                          TabChromeDraw::toColor(muted));
    } else {
        for (const auto& sec : lastLayout_.sections) {
            TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, textkit::utf8ToWide(sec.header), sec.headerRect,
                                              11.5f, true, DWRITE_TEXT_ALIGNMENT_LEADING, TabChromeDraw::toColor(muted));
            brush->SetColor(TabChromeDraw::toColor(ground));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(sec.cardRect), cardRadiusDip, cardRadiusDip),
                                      brush);

            for (size_t i = 0; i < sec.rows.size(); ++i) {
                const auto& r = sec.rows[i];
                if (r.hovered) {
                    brush->SetColor(TabChromeDraw::toColor(hoverCol));
                    ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(r.rect), 8.0f, 8.0f), brush);
                }
                TabChromeDraw::drawFaviconOrMonogram(ctx, dwrite, brush, iconCache_, favicons, r.iconRect, r.entry.url,
                                                     TabChromeDraw::firstUpperLetter(r.entry.label()), 1.0f, isDark,
                                                     false, false);
                TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, textkit::utf8ToWide(r.entry.label()), r.titleRect,
                                                  13.0f, false, DWRITE_TEXT_ALIGNMENT_LEADING,
                                                  TabChromeDraw::toColor(ink));
                TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, textkit::utf8ToWide(r.entry.site()), r.siteRect,
                                                  11.5f, false, DWRITE_TEXT_ALIGNMENT_LEADING,
                                                  TabChromeDraw::toColor(muted));
                if (r.hovered) {
                    brush->SetColor(TabChromeDraw::toColor(washCol));
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(TabChromeDraw::toD2D(r.clockOrRemoveRect), 11.0f, 11.0f), brush);
                    const design::RGBA redCol{0.85f, 0.22f, 0.20f, r.removeHovered ? 1.0f : 0.75f};
                    TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, L"Remove", r.clockOrRemoveRect, 11.5f, false,
                                                      DWRITE_TEXT_ALIGNMENT_CENTER, TabChromeDraw::toColor(redCol),
                                                      false);
                } else {
                    TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, textkit::utf8ToWide(r.clockText),
                                                      r.clockOrRemoveRect, 11.5f, false,
                                                      DWRITE_TEXT_ALIGNMENT_TRAILING, TabChromeDraw::toColor(muted),
                                                      false);
                }
                if (i + 1 < sec.rows.size()) {
                    brush->SetColor(TabChromeDraw::toColor(hairline));
                    ctx->FillRectangle(D2D1::RectF(r.rect.left + 14.0f, r.rect.bottom - 1.0f,
                                                   r.rect.right - 14.0f, r.rect.bottom),
                                       brush);
                }
            }
            brush->SetColor(TabChromeDraw::toColor(hairline));
            ctx->DrawRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(sec.cardRect), cardRadiusDip, cardRadiusDip),
                                      brush, 1.0f);
        }
    }

    // Footer count + Clear pill
    TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, textkit::utf8ToWide(lastLayout_.footerText),
                                      lastLayout_.footerRect, 12.0f, false, DWRITE_TEXT_ALIGNMENT_LEADING,
                                      TabChromeDraw::toColor(faint));
    if (!lastLayout_.clearButtonRect.empty()) {
        brush->SetColor(TabChromeDraw::toColor(lastLayout_.clearHovered ? washCol : hoverCol));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(lastLayout_.clearButtonRect), 13.0f, 13.0f),
                                  brush);
        brush->SetColor(TabChromeDraw::toColor(hairline));
        ctx->DrawRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(lastLayout_.clearButtonRect), 13.0f, 13.0f),
                                  brush, 1.0f);
        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush, L"Clear", lastLayout_.clearButtonRect, 12.0f, false,
                                          DWRITE_TEXT_ALIGNMENT_CENTER, TabChromeDraw::toColor(ink), false);
    }
}

ArchiveView::HitTarget ArchiveView::hitTest(float xDip, float yDip) const noexcept {
    for (size_t i = lastLayout_.hits.size(); i-- > 0;) {
        if (lastLayout_.hits[i].rect.contains(xDip, yDip)) {
            return lastLayout_.hits[i];
        }
    }
    return HitTarget{};
}

bool ArchiveView::onMouseMove(float xDip, float yDip) noexcept {
    const HitTarget next = hitTest(xDip, yDip);
    const bool changed = (next.kind != hovered_.kind || next.entryId != hovered_.entryId);
    hovered_ = next;
    return changed;
}

bool ArchiveView::onLeftClick(float xDip, float yDip, bool background, core::Archive* archive) {
    const HitTarget hit = hitTest(xDip, yDip);
    if (hit.kind == HitKind::ArchiveRow) {
        if (archive) {
            archive->remove(hit.entryId);
        }
        if (callbacks_.onReopenUrl) {
            callbacks_.onReopenUrl(hit.url, background);
        }
        return true;
    }
    if (hit.kind == HitKind::RemoveButton) {
        if (archive) {
            archive->remove(hit.entryId);
        }
        if (callbacks_.onRemoved) {
            callbacks_.onRemoved(hit.entryId);
        }
        return true;
    }
    if (hit.kind == HitKind::ClearButton) {
        if (archive) {
            archive->clear();
        }
        if (callbacks_.onCleared) {
            callbacks_.onCleared();
        }
        return true;
    }
    return false;
}

bool ArchiveView::wantsHandCursor(float xDip, float yDip) const noexcept {
    return hitTest(xDip, yDip).kind != HitKind::None;
}

} // namespace search::ui
