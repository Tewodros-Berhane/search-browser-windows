#include "ui/SidebarView.hpp"

#include "core/AtRest.hpp"
#include "ui/AtRestLine.hpp"

#include <algorithm>
#include <cmath>

namespace search::ui {

namespace {

bool isInteractiveTabHit(SidebarView::HitKind kind) noexcept {
    using K = SidebarView::HitKind;
    return kind == K::PinSquare || kind == K::ListedPinRow || kind == K::LooseRow || kind == K::IconTile;
}

std::vector<const SidebarTabItem*> childrenForFolder(const std::vector<SidebarTabItem>& listedPins,
                                                     std::optional<std::string_view> folderId) {
    std::vector<const SidebarTabItem*> out;
    for (const auto& p : listedPins) {
        const bool match = folderId.has_value() ? (p.pinFolderId && *p.pinFolderId == *folderId)
                                                : (!p.pinFolderId.has_value());
        if (match) {
            out.push_back(&p);
        }
    }
    return out;
}

} // namespace

void SidebarView::setCallbacks(Callbacks cb) {
    callbacks_ = std::move(cb);
}

SidebarTabItem SidebarView::buildTabItem(const engine::Tab& t,
                                         const engine::TabChromeController& chrome,
                                         const core::Preferences& prefs,
                                         uint64_t activeId,
                                         const std::unordered_map<std::string, int>& shortcutMap) {
    const auto& selected = chrome.selectedChromeIds();
    SidebarTabItem item;
    item.tabId = t.id();
    item.chromeId = t.chromeId();
    item.url = (t.url().empty() && t.internalPage()) ? t.internalPage()->url : t.url();
    item.pinHomeUrl = t.pinHomeUrl().value_or("");
    item.title = t.title();
    item.label = t.label();
    item.pinLetter = t.pinLetter().value_or("");
    item.monogram = t.monogram();
    if (!t.isAsleep() && prefs.showsPinCounts()) {
        item.unreadCount = core::UnreadBadge::count(t.title());
    }
    item.pinFolderId = t.pinFolder();
    item.groupId = t.groupId();
    if (const auto it = shortcutMap.find(t.chromeId()); it != shortcutMap.end()) {
        item.shortcutNumber = it->second;
    }
    item.active = (t.id() == activeId);
    item.selected = selected.contains(t.chromeId());
    item.pinned = t.isPinned();
    item.listed = t.pinListed();
    item.wandered = t.isPinned() && !item.pinHomeUrl.empty() && !engine::Tab::samePage(t.url(), item.pinHomeUrl);
    item.asleep = t.isAsleep();
    item.putAway = item.groupId.has_value() && item.asleep;
    item.dim = item.putAway || (prefs.dimsSleepingTabs() && item.asleep && !item.active);
    item.loading = t.isLoading();
    item.muted = t.isMuted();
    item.playingAudio = t.isPlayingAudio() || t.isNoisy();
    item.isPrivate = t.isPrivate();
    item.openerScript = (t.openerTabId() != 0);
    item.recording = t.hasActiveCallCapture();
    item.showClose = !(item.pinned && t.isAsleep());
    item.putAwayOnClose = (item.pinned || (chrome.putsAway(t) && !item.asleep));
    item.readingProgress = t.readingProgress();
    return item;
}

SidebarSnapshot SidebarView::buildSnapshot(const engine::TabManager& tabManager,
                                           const engine::TabChromeController& chrome,
                                           const core::Preferences& prefs,
                                           const core::PinFolders& pinFolders,
                                           const engine::LiveFolders* liveFolders,
                                           const std::vector<SidebarSpaceItem>& spaces,
                                           bool fullScreen,
                                           bool isDark,
                                           bool hasBookmarksBelow,
                                           bool hasSeveralProfiles,
                                           bool modifierCtrlHeld) {
    SidebarSnapshot snap;
    snap.spaceId = chrome.spaceId();
    snap.sameSpace = true;
    snap.fullScreen = fullScreen;
    snap.isDark = isDark;
    snap.hasBookmarksBelow = hasBookmarksBelow;
    snap.hasSeveralProfiles = hasSeveralProfiles;
    snap.modifierCtrlHeld = modifierCtrlHeld;
    snap.spaces = spaces;
    snap.tabGroups = chrome.tabGroups();
    snap.ghostCount = tabManager.closedTabGhosts().size();

    if (const auto* act = tabManager.activeTab()) {
        snap.canGoBack = act->canGoBack();
        snap.canGoForward = act->canGoForward();
    }

    const auto shortcutMap = chrome.shortcutNumbers(modifierCtrlHeld);
    snap.groupShortcutNumbers = shortcutMap;
    const uint64_t activeId = tabManager.activeTabId();

    for (const auto& tPtr : tabManager.tabs()) {
        if (!tPtr) {
            continue;
        }
        SidebarTabItem item = buildTabItem(*tPtr, chrome, prefs, activeId, shortcutMap);
        if (item.loading) {
            snap.anyLoading = true;
        }
        if (item.pinned && !item.listed) {
            snap.squarePins.push_back(std::move(item));
        } else if (item.pinned && item.listed && prefs.showsPinRows()) {
            snap.listedPins.push_back(std::move(item));
        } else {
            snap.looseAndGroupedTabs.push_back(std::move(item));
        }
    }

    if (prefs.showsPinFolders()) {
        const auto sanitized = core::PinTree::sanitized(pinFolders.spaceFolders(chrome.spaceId()));
        std::function<void(std::optional<std::string_view>, int)> walk = [&](std::optional<std::string_view> parentId,
                                                                            int depth) {
            for (const auto& f : sanitized) {
                const bool match =
                    parentId.has_value() ? (f.parent && *f.parent == *parentId) : (!f.parent.has_value());
                if (!match) {
                    continue;
                }
                SidebarFolderEntry entry;
                entry.folder = f;
                entry.depth = depth;
                entry.isLive = f.isLive();
                entry.liveFailed = liveFolders ? liveFolders->hasFailed(f.id) : false;
                if (f.feed && !f.feed->empty()) {
                    entry.feedHost = TabChromeDraw::formatAtRestText(*f.feed);
                }
                snap.folders.push_back(entry);

                if (f.isLive() && !f.collapsed && f.items.has_value()) {
                    const size_t limit = std::min(f.items->size(), core::Feed::maxItems);
                    for (size_t i = 0; i < limit; ++i) {
                        snap.feedItems.push_back(SidebarFeedRow{f.id, (*f.items)[i], depth + 1});
                    }
                }
                walk(f.id, depth + 1);
            }
        };
        walk(std::nullopt, 0);
    }

    return snap;
}

float SidebarView::liveColumnWidthDip(const core::Preferences& prefs) const noexcept {
    if (draggingResize_ && resizer_.dragging()) {
        return resizer_.liveNarrowed() ? design::Metrics::iconColumn : static_cast<float>(resizer_.liveWidthDip());
    }
    return static_cast<float>(prefs.columnWidth());
}

const SidebarView::Layout& SidebarView::computeLayout(float clientWidthDip,
                                                      float clientHeightDip,
                                                      const core::Preferences& prefs,
                                                      const SidebarSnapshot& snap,
                                                      IDWriteFactory* dwrite) {
    (void)dwrite;
    Layout out;
    out.isDark = snap.isDark;
    const bool showCardFrame = snap.fullScreen ? prefs.cardsInFullScreen() : prefs.cards();
    const bool isGlassy = !snap.fullScreen && prefs.glass();
    out.isFrameSurface = !isGlassy && showCardFrame;

    const float colW = liveColumnWidthDip(prefs);
    const bool visible = fold_.sidebarVisible();
    out.shell = TabChromeLayout::computeShell(clientWidthDip,
                                              clientHeightDip,
                                              prefs,
                                              snap.fullScreen,
                                              colW,
                                              visible,
                                              false,
                                              static_cast<int>(snap.spaces.size()),
                                              snap.hasSeveralProfiles,
                                              draggingResize_,
                                              previousDoorsUp_);
    previousDoorsUp_ = out.shell.doorsUp;

    const auto& sh = out.shell;
    if (!sh.hasSidebar || sh.effectiveColumnWidth <= 0.0f) {
        lastLayout_ = std::move(out);
        return lastLayout_;
    }

    auto pushHit = [&](HitKind kind, const ChromeBox& r, uint64_t tabId = 0, std::string_view itemId = {},
                       size_t idx = 0) {
        if (!r.empty()) {
            out.hits.push_back(HitTarget{kind, r, tabId, std::string(itemId), idx});
        }
    };

    const bool iconMode = sh.iconColumn;
    const float rowH = static_cast<float>(prefs.sideRow());
    const float colLeft = sh.sidebarFrame.left;
    const float colRight = sh.sidebarFrame.right;
    const design::SidebarPosition sidePos = prefs.sidePosition();
    const bool rightSide = (sidePos == design::SidebarPosition::Right);

    // 1. Background Column Hit (ensures right-click anywhere on sidebar empty space/header/gaps opens ColumnMenu)
    pushHit(HitKind::DragStrip, sh.sidebarFrame);

    // 1a. Brand Logo, Fold door & Helm / Top Foot doors
    if (!sh.logoFrame.empty()) {
        out.logoRect = sh.logoFrame;
        pushHit(HitKind::LogoHome, out.logoRect);
    }
    if (sh.foldButtonShown && !sh.foldButtonFrame.empty()) {
        pushHit(HitKind::FoldDoor, sh.foldButtonFrame);
    }

    if (!iconMode && !prefs.toolbar() && !sh.helmFrame.empty()) {
        const float doorSz = 26.0f;
        const float topY = sh.helmFrame.top + (sh.helmFrame.height() - doorSz) * 0.5f;
        float x = sh.helmFrame.right;
        if (!prefs.hidesReload()) {
            x -= doorSz;
            out.helmReloadRect = ChromeBox{x, topY, x + doorSz, topY + doorSz};
            pushHit(HitKind::HelmReload, out.helmReloadRect);
            x -= 4.0f;
        }
        if (!prefs.hidesForward()) {
            x -= doorSz;
            out.helmForwardRect = ChromeBox{x, topY, x + doorSz, topY + doorSz};
            pushHit(HitKind::HelmForward, out.helmForwardRect);
            x -= 4.0f;
        }
        if (!prefs.hidesBack()) {
            x -= doorSz;
            out.helmBackRect = ChromeBox{x, topY, x + doorSz, topY + doorSz};
            pushHit(HitKind::HelmBack, out.helmBackRect);
        }
    }

    // 2. Inline Sidebar AddressLine (starts flush with the `36` DIP top card edge in left sidebar mode)
    const bool collidesWithCaption = (!snap.fullScreen && rightSide && colRight > sh.captionExclusion.left);
    const bool headerHasVisibleControls =
        sh.foldButtonShown || sh.doorsUp || (!iconMode && !prefs.toolbar() && !sh.helmFrame.empty());
    float bodyStartY = (!snap.fullScreen && !collidesWithCaption)
                           ? design::Metrics::stripCompact
                           : (headerHasVisibleControls ? (sh.sidebarHeaderFrame.bottom + 6.0f)
                                                       : sh.sidebarHeaderFrame.top);
    if (!iconMode && prefs.addressLine() && !prefs.toolbar()) {
        out.addressBarRect = ChromeBox{colLeft + 10.0f, bodyStartY, std::max(colLeft + 10.0f, colRight - 10.0f),
                                       bodyStartY + rowH};
        out.siteCardRect = ChromeBox{std::max(out.addressBarRect.left, out.addressBarRect.right - 24.0f),
                                     out.addressBarRect.top + (rowH - 22.0f) * 0.5f,
                                     out.addressBarRect.right - 2.0f,
                                     out.addressBarRect.top + (rowH + 22.0f) * 0.5f};
        pushHit(HitKind::AddressBar, out.addressBarRect);
        pushHit(HitKind::SiteCardButton, out.siteCardRect);
        bodyStartY = out.addressBarRect.bottom + 6.0f;
    }

    // 3. PinGrid (square pins; full sidebar lays out multi-column grid, icons strip shows centered tiles)
    const float padH = 10.0f;
    const float gridW = std::max(20.0f, colRight - colLeft - padH * 2.0f);
    float yCursor = bodyStartY;

    if (!iconMode && !snap.squarePins.empty()) {
        const PinGridLayout pgl =
            PinGridLayout::compute(static_cast<int>(snap.squarePins.size()), gridW, prefs.roomyTabs());
        for (size_t i = 0; i < snap.squarePins.size() && i < pgl.cells.size(); ++i) {
            const auto& cell = pgl.cells[i];
            RenderedPinSquare rsq;
            rsq.tab = snap.squarePins[i];
            rsq.rect = ChromeBox{colLeft + padH + cell.rect.left, yCursor + cell.rect.top,
                                 colLeft + padH + cell.rect.right, yCursor + cell.rect.bottom};
            const float icSz = cell.iconSize;
            rsq.iconRect = ChromeBox{rsq.rect.midX() - icSz * 0.5f, rsq.rect.midY() - icSz * 0.5f,
                                     rsq.rect.midX() + icSz * 0.5f, rsq.rect.midY() + icSz * 0.5f};
            rsq.hovered = (hoveredTarget_.kind == HitKind::PinSquare && hoveredTarget_.tabId == rsq.tab.tabId);
            rsq.hoveredSpeaker =
                (hoveredTarget_.kind == HitKind::PinSquareSpeaker && hoveredTarget_.tabId == rsq.tab.tabId);
            rsq.editingLetter = (editKind_ == EditKind::PinLetter && editTabId_ == rsq.tab.tabId);
            if (rsq.tab.playingAudio || rsq.tab.muted) {
                rsq.speakerRect = ChromeBox{rsq.rect.right - 10.0f, rsq.rect.bottom - 10.0f,
                                            rsq.rect.right + 3.0f, rsq.rect.bottom + 3.0f};
            }
            pushHit(HitKind::PinSquare, rsq.rect, rsq.tab.tabId, rsq.tab.chromeId, i);
            if (!rsq.speakerRect.empty()) {
                pushHit(HitKind::PinSquareSpeaker, rsq.speakerRect, rsq.tab.tabId, rsq.tab.chromeId, i);
            }
            out.pinSquares.push_back(std::move(rsq));
        }
        yCursor += pgl.totalHeight + 10.0f;
    } else if (iconMode && !snap.squarePins.empty()) {
        for (size_t i = 0; i < snap.squarePins.size(); ++i) {
            RenderedRow tile;
            tile.tab = snap.squarePins[i];
            tile.isIconTile = true;
            tile.rect = ChromeBox{colLeft + 10.0f, yCursor, colLeft + 10.0f + design::Metrics::iconTile,
                                  yCursor + design::Metrics::iconTile};
            tile.iconRect = ChromeBox{tile.rect.midX() - 8.0f, tile.rect.midY() - 8.0f,
                                      tile.rect.midX() + 8.0f, tile.rect.midY() + 8.0f};
            tile.hovered = (hoveredTarget_.kind == HitKind::IconTile && hoveredTarget_.tabId == tile.tab.tabId);
            if (tile.tab.playingAudio || tile.tab.muted) {
                tile.speakerRect = ChromeBox{tile.rect.right - 10.0f, tile.rect.bottom - 10.0f,
                                             tile.rect.right + 3.0f, tile.rect.bottom + 3.0f};
            }
            pushHit(HitKind::IconTile, tile.rect, tile.tab.tabId, tile.tab.chromeId, i);
            if (!tile.speakerRect.empty()) {
                pushHit(HitKind::IconTileSpeaker, tile.speakerRect, tile.tab.tabId, tile.tab.chromeId, i);
            }
            out.iconPinTiles.push_back(std::move(tile));
            yCursor += design::Metrics::iconTile + design::Metrics::sideGap;
        }
        yCursor += 4.0f;
    }

    struct FootSpec {
        HitKind kind = HitKind::None;
        std::string id;
        std::wstring glyph;
        std::optional<design::RGBA> tint;
        bool active = false;
        bool dimmed = false;
    };
    std::vector<FootSpec> footSpecs;
    if (!sh.sideFootFrame.empty()) {
        if (prefs.showsProfileDoor(snap.hasSeveralProfiles)) {
            footSpecs.push_back(FootSpec{HitKind::FootProfile, "profile", L"👤", std::nullopt, false, false});
        }
        if (prefs.usesSpaces()) {
            std::wstring dotGlyph = L"●";
            std::optional<design::RGBA> dotTint;
            for (const auto& sp : snap.spaces) {
                if (sp.active) {
                    dotGlyph = sp.glyph;
                    if (sp.colourIndex.has_value()) {
                        dotTint = TabChromeDraw::spaceAccentColor(*sp.colourIndex, snap.isDark);
                    }
                    break;
                }
            }
            footSpecs.push_back(FootSpec{HitKind::FootSpaceDot, "space-dot", dotGlyph, dotTint, true, false});
        }
        if (prefs.footPuzzle() && sh.footExtensionSlots >= 0) {
            footSpecs.push_back(FootSpec{HitKind::FootExtensions, "extensions", L"🧩", std::nullopt, false, false});
        }
        if (!prefs.hidesBookmarksDoor()) {
            footSpecs.push_back(
                FootSpec{HitKind::FootBookmarks, "bookmarks", L"🔖", std::nullopt, snap.hasBookmarksBelow, false});
        }
        if (prefs.showsSpaceButtons()) {
            for (const auto& sp : snap.spaces) {
                std::optional<design::RGBA> tint;
                if (sp.colourIndex.has_value()) {
                    tint = TabChromeDraw::spaceAccentColor(*sp.colourIndex, snap.isDark);
                }
                footSpecs.push_back(FootSpec{HitKind::FootSpaceButton, sp.id, sp.glyph, tint, sp.active, !sp.active});
            }
        }
        if (snap.showFetchDoor) {
            footSpecs.push_back(FootSpec{HitKind::FootDownloads, "downloads", L"⬇", std::nullopt, snap.fetchActive, false});
        }
    }

    if (iconMode && !sh.doorsUp && !footSpecs.empty()) {
        const float doorSz = 26.0f;
        const float stackH = static_cast<float>(footSpecs.size()) * doorSz +
                             static_cast<float>(footSpecs.size() - 1) * 2.0f;
        const float footBottom = std::max(bodyStartY + stackH, clientHeightDip - 8.0f);
        const float footTop = std::max(sh.sidebarHeaderFrame.bottom + 4.0f, footBottom - stackH);
        out.shell.sideFootFrame =
            ChromeBox{colLeft + 10.0f, footTop, std::max(colLeft + 10.0f, colRight - 10.0f), footBottom};
    }

    // 4. Scrollable Rows Region (Folders -> Listed Pins -> KeepLine -> TabGroups + Loose Rows)
    float playerBandTop = out.shell.playerFrame.top - 4.0f;
    if (snap.playerHeightDip >= 0.0f || iconMode) {
        const float bodyBottom =
            sh.doorsUp ? (clientHeightDip - 8.0f) : (out.shell.sideFootFrame.top - 6.0f);
        const float effPlayerH = (!iconMode && snap.playerHeightDip >= 0.0f) ? snap.playerHeightDip : 0.0f;
        playerBandTop = (effPlayerH > 0.0f) ? (bodyBottom - effPlayerH - 4.0f) : bodyBottom;
        out.shell.playerFrame = ChromeBox{colLeft + 8.0f, std::max(yCursor, bodyBottom - effPlayerH),
                                          std::max(colLeft + 8.0f, colRight - 8.0f), bodyBottom};
    }
    const float vpInset = iconMode ? 2.0f : 6.0f;
    const ChromeBox rowsViewport{colLeft + vpInset, yCursor, std::max(colLeft + vpInset, colRight - vpInset),
                                 std::max(yCursor, playerBandTop)};
    out.dropZoneRect = rowsViewport;
    auto pushViewportHit = [&](HitKind kind, const ChromeBox& r, uint64_t tabId = 0, std::string_view itemId = {}) {
        if (r.empty() || rowsViewport.empty()) {
            return;
        }
        const ChromeBox clipped{std::max(r.left, rowsViewport.left), std::max(r.top, rowsViewport.top),
                                std::min(r.right, rowsViewport.right), std::min(r.bottom, rowsViewport.bottom)};
        if (!clipped.empty()) {
            pushHit(kind, clipped, tabId, itemId);
        }
    };
    const float rowLeft = iconMode ? (colLeft + 10.0f) : (colLeft + 10.0f);
    const float rowRight = iconMode ? (colLeft + 10.0f + design::Metrics::iconTile) : (colRight - 10.0f);
    const float scrollOffset = scrollY_;
    out.scrollOffset = scrollOffset;

    float contentY = 0.0f;
    auto addRowHelper = [&](const SidebarTabItem& t, float yPos, int depth, bool listedPin, bool inGroup) {
        RenderedRow rr;
        rr.tab = t;
        rr.depth = depth;
        rr.isListedPin = listedPin;
        rr.isIconTile = iconMode;
        const float indentDip = iconMode ? 0.0f : (static_cast<float>(depth) * 14.0f);
        const float rightInset = (!iconMode && inGroup) ? design::Metrics::groupInset : 0.0f;
        const float h = iconMode ? design::Metrics::iconTile : rowH;
        rr.rect = ChromeBox{rowLeft + indentDip, rowsViewport.top + yPos - scrollOffset,
                            std::max(rowLeft + indentDip, rowRight - rightInset),
                            rowsViewport.top + yPos - scrollOffset + h};

        if (rr.rect.bottom >= rowsViewport.top - 40.0f && rr.rect.top <= rowsViewport.bottom + 40.0f) {
            if (iconMode) {
                rr.iconRect = ChromeBox{rr.rect.midX() - 8.0f, rr.rect.midY() - 8.0f,
                                        rr.rect.midX() + 8.0f, rr.rect.midY() + 8.0f};
                rr.hovered = (hoveredTarget_.kind == HitKind::IconTile && hoveredTarget_.tabId == t.tabId);
                if (t.active && !t.pinned && iconCloseCrossReady_) {
                    rr.closeRect = ChromeBox{rr.rect.left - 3.0f, rr.rect.top - 3.0f,
                                             rr.rect.left + 10.0f, rr.rect.top + 10.0f};
                }
                if (t.playingAudio || t.muted) {
                    rr.speakerRect = ChromeBox{rr.rect.right - 10.0f, rr.rect.bottom - 10.0f,
                                               rr.rect.right + 3.0f, rr.rect.bottom + 3.0f};
                }
                pushViewportHit(HitKind::IconTile, rr.rect, t.tabId, t.chromeId);
                if (!rr.closeRect.empty()) {
                    pushViewportHit(HitKind::IconTileClose, rr.closeRect, t.tabId, t.chromeId);
                }
                if (!rr.speakerRect.empty()) {
                    pushViewportHit(HitKind::IconTileSpeaker, rr.speakerRect, t.tabId, t.chromeId);
                }
            } else {
                const float iconSz = prefs.roomyTabs() ? 17.0f : 15.0f;
                const float padL = rr.rect.left + 10.0f;
                rr.iconRect = ChromeBox{padL, rr.rect.midY() - iconSz * 0.5f,
                                        padL + iconSz, rr.rect.midY() + iconSz * 0.5f};
                if (t.wandered && listedPin) {
                    rr.returnHomeRect = ChromeBox{rr.iconRect.left - 3.0f, rr.iconRect.top - 3.0f,
                                                  rr.iconRect.right + 3.0f, rr.iconRect.bottom + 3.0f};
                }
                const HitKind rowHitKind = listedPin ? HitKind::ListedPinRow : HitKind::LooseRow;
                rr.hovered = ((hoveredTarget_.kind == rowHitKind || hoveredTarget_.kind == HitKind::RowCloseButton ||
                               hoveredTarget_.kind == HitKind::RowSpeakerButton ||
                               hoveredTarget_.kind == HitKind::PinReturnHome) &&
                              hoveredTarget_.tabId == t.tabId);
                rr.pressedGive = (prefs.tabsGive() && pressedTarget_.tabId == t.tabId && givePressRemainingSec_ > 0.0);

                float rightLimit = rr.rect.right - 7.0f;
                if (rr.hovered && t.showClose) {
                    rr.closeRect = ChromeBox{rr.rect.right - 30.0f, rr.rect.top, rr.rect.right, rr.rect.bottom};
                    rightLimit -= 22.0f;
                }
                if (t.playingAudio || t.muted) {
                    rr.speakerRect = ChromeBox{rightLimit - 17.0f, rr.rect.midY() - 7.5f,
                                               rightLimit, rr.rect.midY() + 7.5f};
                    rightLimit -= 20.0f;
                }
                rr.textRect = ChromeBox{rr.iconRect.right + 8.0f, rr.rect.top,
                                        std::max(rr.iconRect.right + 8.0f, rightLimit), rr.rect.bottom};

                pushViewportHit(rowHitKind, rr.rect, t.tabId, t.chromeId);
                if (!rr.returnHomeRect.empty()) {
                    pushViewportHit(HitKind::PinReturnHome, rr.returnHomeRect, t.tabId, t.chromeId);
                }
                if (!rr.speakerRect.empty()) {
                    pushViewportHit(HitKind::RowSpeakerButton, rr.speakerRect, t.tabId, t.chromeId);
                }
                if (!rr.closeRect.empty()) {
                    pushViewportHit(HitKind::RowCloseButton, rr.closeRect, t.tabId, t.chromeId);
                }
            }
            if (t.active) {
                out.activeRowRect = rr.rect;
            }
            out.rows.push_back(std::move(rr));
        }
    };

    // 4a. PinFolders + LiveFolders + Listed Pins (`PinTree` traversal matching Swift `PinFolderViews.swift`)
    if (prefs.showsPinRows()) {
        std::function<void(std::optional<std::string_view>, int)> emitPinBranch =
            [&](std::optional<std::string_view> parentId, int depth) {
                for (const auto& f : snap.folders) {
                    const bool match = parentId.has_value()
                                           ? (f.folder.parent && *f.folder.parent == *parentId)
                                           : (!f.folder.parent.has_value());
                    if (!match) {
                        continue;
                    }
                    const float fh = iconMode ? TabGroupView::compactHeight : rowH;
                    const float indent = iconMode ? 0.0f : static_cast<float>(depth) * 14.0f;
                    const ChromeBox hRect{rowLeft + indent, rowsViewport.top + contentY - scrollOffset,
                                          std::max(rowLeft + indent, rowRight),
                                          rowsViewport.top + contentY - scrollOffset + fh};
                    if (hRect.bottom >= rowsViewport.top - 40.0f && hRect.top <= rowsViewport.bottom + 40.0f) {
                        RenderedFolder rf;
                        rf.entry = f;
                        rf.rect = hRect;
                        rf.hovered =
                            (hoveredTarget_.kind == HitKind::PinFolderHeading && hoveredTarget_.itemId == f.folder.id);
                        rf.isDropTarget = draggingTab_ && rf.rect.contains(lastHoverX_, lastHoverY_);
                        rf.editing = (editKind_ == EditKind::FolderName && editStringId_ == f.folder.id);
                        pushViewportHit(HitKind::PinFolderHeading, rf.rect, 0, f.folder.id);
                        out.folderHeadings.push_back(std::move(rf));
                    }
                    contentY += fh + design::Metrics::sideGap;

                    if (!f.folder.collapsed) {
                        if (f.isLive) {
                            for (const auto& fi : snap.feedItems) {
                                if (fi.folderId != f.folder.id) {
                                    continue;
                                }
                                const float itemH = iconMode ? design::Metrics::iconTile : rowH;
                                const float fiIndent = iconMode ? 0.0f : static_cast<float>(fi.depth) * 14.0f;
                                const ChromeBox fRect{rowLeft + fiIndent, rowsViewport.top + contentY - scrollOffset,
                                                      std::max(rowLeft + fiIndent, rowRight),
                                                      rowsViewport.top + contentY - scrollOffset + itemH};
                                if (fRect.bottom >= rowsViewport.top - 40.0f &&
                                    fRect.top <= rowsViewport.bottom + 40.0f) {
                                    RenderedFeedRow rfr;
                                    rfr.row = fi;
                                    rfr.rect = fRect;
                                    rfr.hovered = (hoveredTarget_.kind == HitKind::FeedItem &&
                                                   hoveredTarget_.itemId == fi.item.link);
                                    pushViewportHit(HitKind::FeedItem, fRect, 0, fi.item.link);
                                    out.feedRows.push_back(std::move(rfr));
                                }
                                contentY += itemH + design::Metrics::sideGap;
                            }
                        } else {
                            emitPinBranch(f.folder.id, depth + 1);
                            for (const auto* pin : childrenForFolder(snap.listedPins, f.folder.id)) {
                                addRowHelper(*pin, contentY, depth + 1, true, false);
                                contentY += (iconMode ? design::Metrics::iconTile : rowH) + design::Metrics::sideGap;
                            }
                        }
                    } else {
                        // Even when folder is collapsed, surface any active pin directly inside it (`activeShowing`).
                        for (const auto* pin : childrenForFolder(snap.listedPins, f.folder.id)) {
                            if (pin->active) {
                                addRowHelper(*pin, contentY, depth + 1, true, false);
                                contentY += (iconMode ? design::Metrics::iconTile : rowH) + design::Metrics::sideGap;
                            }
                        }
                    }
                }
            };
        emitPinBranch(std::nullopt, 0);
        for (const auto* rootPin : childrenForFolder(snap.listedPins, std::nullopt)) {
            addRowHelper(*rootPin, contentY, 0, true, false);
            contentY += (iconMode ? design::Metrics::iconTile : rowH) + design::Metrics::sideGap;
        }
    }

    // 4b. KeepLine (`Side.swift` + `SideDividerTests` anti-doubling)
    const size_t keptCount = snap.squarePins.size() + snap.listedPins.size();
    size_t nonBlankLooseCount = 0;
    for (const auto& t : snap.looseAndGroupedTabs) {
        if (!t.url.empty() || !t.title.empty()) {
            ++nonBlankLooseCount;
        }
    }
    const bool showKeep = prefs.showsPinRows() && keptCount > 0 && nonBlankLooseCount > 0;
    out.showsKeepLine = showKeep;
    out.suppressesBookmarksBottomRule = TabChromeDraw::suppressesBookmarksBottomRule(showKeep);
    if (showKeep && !iconMode) {
        const float ky = rowsViewport.top + contentY - scrollOffset;
        const bool keepHover =
            (hoveredTarget_.kind == HitKind::KeepLineClear) ||
            (lastHoverY_ >= ky && lastHoverY_ <= ky + design::Metrics::keepLineHeight &&
             lastHoverX_ >= rowLeft && lastHoverX_ <= rowRight);
        out.keepLine = TabGroupView::computeKeepLine(rowLeft, rowRight, ky, keepHover, !snap.looseAndGroupedTabs.empty());
        if (!out.keepLine.clearButtonRect.empty()) {
            pushViewportHit(HitKind::KeepLineClear, out.keepLine.clearButtonRect);
        }
        contentY += design::Metrics::keepLineHeight + design::Metrics::sideGap;
    }

    // 4b-2. Fixed-position `+ New Tab  Ctrl+T` action row directly above Today tabs (`Arc` parity)
    {
        const float newTabRelY = contentY;
        const float newTabTop = rowsViewport.top + newTabRelY - scrollOffset;
        const float newTabH = iconMode ? design::Metrics::iconTile : rowH;
        if (iconMode) {
            const float tileW = std::min(rowRight - rowLeft, design::Metrics::iconTile);
            const float tileL = rowLeft + (rowRight - rowLeft - tileW) * 0.5f;
            out.newTabRowRect = ChromeBox{tileL, newTabTop, tileL + tileW, newTabTop + newTabH};
        } else {
            out.newTabRowRect = ChromeBox{rowLeft, newTabTop, rowRight, newTabTop + newTabH};
        }
        out.newTabRowHovered = (hoveredTarget_.kind == HitKind::NewTabRow);
        pushViewportHit(HitKind::NewTabRow, out.newTabRowRect);
        contentY = newTabRelY + newTabH + design::Metrics::sideGap;
    }

    // 4c. ColumnPlan + ColumnWindow Virtualization for TabGroups & Loose Tabs (bounds 400+ rows)
    std::vector<core::ChromeTabRef> chromeRefs;
    std::unordered_map<std::string, const SidebarTabItem*> tabByChromeId;
    chromeRefs.reserve(snap.looseAndGroupedTabs.size());
    std::string activeChromeId;
    for (const auto& t : snap.looseAndGroupedTabs) {
        core::ChromeTabRef r;
        r.id = t.chromeId;
        r.groupID = t.groupId;
        r.title = t.title;
        r.asleep = t.asleep;
        r.privateTab = t.isPrivate;
        if (t.active) {
            activeChromeId = t.chromeId;
        }
        tabByChromeId[t.chromeId] = &t;
        chromeRefs.push_back(std::move(r));
    }

    const float planRowH = iconMode ? design::Metrics::iconTile : rowH;
    const ColumnPlan plan = ColumnPlan::build(chromeRefs, snap.tabGroups, planRowH, false, snap.ghostCount);
    const float groupBaseY = contentY;
    plan.buildDropFrames(std::max(1.0f, rowRight - rowLeft), out.looseDropFrames, out.groupDropFrames);
    for (auto& lf : out.looseDropFrames) {
        lf.rect.minY += rowsViewport.top + groupBaseY - scrollOffset;
        lf.rect.maxY += rowsViewport.top + groupBaseY - scrollOffset;
    }
    for (auto& gf : out.groupDropFrames) {
        gf.headingRect.minY += rowsViewport.top + groupBaseY - scrollOffset;
        gf.headingRect.maxY += rowsViewport.top + groupBaseY - scrollOffset;
        for (auto& m : gf.members) {
            m.rect.minY += rowsViewport.top + groupBaseY - scrollOffset;
            m.rect.maxY += rowsViewport.top + groupBaseY - scrollOffset;
        }
    }

    const float relativeScrollTop = std::max(0.0f, scrollOffset - groupBaseY);
    const std::vector<size_t> shownUnits =
        ColumnWindow::visibleIndices(plan, rowsViewport.height(), relativeScrollTop, activeChromeId, snap.sameSpace);

    const auto& units = plan.units();
    // Compute group wash band extents cleanly from full plan coordinates
    for (const auto& g : snap.tabGroups) {
        float gMinY = 1e9f;
        float gMaxY = -1e9f;
        for (const auto& u : units) {
            const bool isHeading = (u.kind == ColumnUnit::Kind::GroupHeading && u.id == g.id);
            const bool isMember = (u.kind == ColumnUnit::Kind::Row && u.groupId && *u.groupId == g.id);
            if (isHeading || isMember) {
                gMinY = std::min(gMinY, u.y);
                gMaxY = std::max(gMaxY, u.y + u.height);
            }
        }
        if (gMaxY > gMinY) {
            const ChromeBox bandRect{rowLeft, rowsViewport.top + groupBaseY + gMinY - scrollOffset,
                                     rowRight, rowsViewport.top + groupBaseY + gMaxY - scrollOffset};
            if (bandRect.bottom >= rowsViewport.top - 40.0f && bandRect.top <= rowsViewport.bottom + 40.0f) {
                if (iconMode) {
                    const float bracketX =
                        rightSide ? (colLeft + 7.0f) : (rowLeft - TabGroupView::iconBracketOffset);
                    const ChromeBox bracket{bracketX, bandRect.top + 2.0f,
                                            bracketX + TabGroupView::iconBracketWidth,
                                            bandRect.bottom - 2.0f};
                    out.iconGroupBrackets.push_back(bracket);
                    out.iconGroupBracketsCollapsed.push_back(g.collapsed);
                } else {
                    out.groupBandRects.push_back(bandRect);
                    out.groupBandColours.push_back(g.colour);
                }
            }
        }
    }

    for (size_t idx : shownUnits) {
        const ColumnUnit& u = units[idx];
        const float absY = groupBaseY + u.y;
        if (u.kind == ColumnUnit::Kind::GroupHeading) {
            for (const auto& g : snap.tabGroups) {
                if (g.id != u.id) {
                    continue;
                }
                TabGroupView::GroupVisualItem gvi;
                gvi.group = g;
                gvi.headingRect =
                    TabGroupView::computeVerticalHeading(rowLeft, rowRight, rowsViewport.top + absY - scrollOffset, iconMode);
                if (const auto git = snap.groupShortcutNumbers.find(g.id); git != snap.groupShortcutNumbers.end()) {
                    gvi.shortcutNumber = git->second;
                }
                gvi.isHovered = (hoveredTarget_.kind == HitKind::GroupHeading && hoveredTarget_.itemId == g.id);
                gvi.isDropTarget = draggingTab_ && gvi.headingRect.contains(lastHoverX_, lastHoverY_);
                gvi.editingName = (editKind_ == EditKind::GroupName && editStringId_ == g.id);
                pushViewportHit(HitKind::GroupHeading, gvi.headingRect, 0, g.id);
                out.groupHeadings.push_back(std::move(gvi));
                break;
            }
        } else if (u.kind == ColumnUnit::Kind::Row) {
            if (const auto it = tabByChromeId.find(u.id); it != tabByChromeId.end()) {
                const bool inGroup = it->second->groupId.has_value();
                addRowHelper(*it->second, absY, inGroup ? 1 : 0, false, inGroup);
            }
        }
    }

    contentY = groupBaseY + plan.totalHeight();
    out.scrollContentHeight = contentY;
    const float maxScroll = std::max(0.0f, out.scrollContentHeight - rowsViewport.height());
    scrollY_ = std::clamp(scrollY_, 0.0f, maxScroll);
    {
        uint64_t actId = 0;
        for (const auto& t : snap.looseAndGroupedTabs) {
            if (t.active) { actId = t.tabId; break; }
        }
        if (actId == 0) {
            for (const auto& t : snap.listedPins) {
                if (t.active) { actId = t.tabId; break; }
            }
        }
        if (actId != 0 && actId != lastActiveTabId_) {
            lastActiveTabId_ = actId;
            for (const auto& rr : out.rows) {
                if (rr.tab.tabId == actId) {
                    if (rr.rect.top < rowsViewport.top) {
                        scrollY_ = std::clamp(scrollY_ - (rowsViewport.top - rr.rect.top) - 4.0f, 0.0f, maxScroll);
                    } else if (rr.rect.bottom > rowsViewport.bottom) {
                        scrollY_ = std::clamp(scrollY_ + (rr.rect.bottom - rowsViewport.bottom) + 4.0f, 0.0f, maxScroll);
                    }
                    break;
                }
            }
        } else if (actId == 0) {
            lastActiveTabId_ = 0;
        }
    }
    out.scrollOffset = scrollY_;
    out.visibleScrollBottom = rowsViewport.top + std::min(rowsViewport.height(), contentY - out.scrollOffset);

    if (draggingTab_) {
        if (!out.pinSquares.empty() && lastHoverY_ <= out.pinSquares.back().rect.bottom + 8.0f) {
            float lineX = out.pinSquares.front().rect.left;
            float bestD = 1e9f;
            ChromeBox bestBox = out.pinSquares.front().rect;
            for (const auto& ps : out.pinSquares) {
                const float d = std::hypot(lastHoverX_ - ps.rect.midX(), lastHoverY_ - ps.rect.midY());
                if (d < bestD) {
                    bestD = d;
                    bestBox = ps.rect;
                    lineX = (lastHoverX_ > ps.rect.midX()) ? (ps.rect.right + 1.0f) : (ps.rect.left - 3.0f);
                }
            }
            out.tabDropIndicatorLine = ChromeBox{lineX, bestBox.top + 2.0f, lineX + 2.0f, bestBox.bottom - 2.0f};
        } else if (rowsViewport.contains(lastHoverX_, lastHoverY_)) {
            float lineY = rowsViewport.top;
            float bestD = 1e9f;
            for (const auto& rr : out.rows) {
                const float d = std::abs(lastHoverY_ - rr.rect.midY());
                if (d < bestD) {
                    bestD = d;
                    lineY = (lastHoverY_ > rr.rect.midY()) ? (rr.rect.bottom + 0.5f) : (rr.rect.top - 1.5f);
                }
            }
            if (out.rows.empty() && !out.folderHeadings.empty()) {
                lineY = out.folderHeadings.back().rect.bottom + 1.0f;
            }
            out.tabDropIndicatorLine = ChromeBox{rowLeft + 2.0f, lineY, std::max(rowLeft + 4.0f, rowRight - 2.0f), lineY + 2.0f};
        }
    }

    if (out.visibleScrollBottom < rowsViewport.bottom) {
        out.dragStripRect = ChromeBox{colLeft, out.visibleScrollBottom, colRight, rowsViewport.bottom};
        pushHit(HitKind::DragStrip, out.dragStripRect);
    }

    // 5. SideFoot (`ProfileBadge`, `SpaceDot`, `SpaceButtons`, `BookmarkDoor`, `ExtensionSlot`, `FetchDoor`)
    if (!out.shell.sideFootFrame.empty() && !footSpecs.empty()) {
        const bool vertical = iconMode;
        const ChromeBox& sf = out.shell.sideFootFrame;
        float fx = sf.left;
        float fy = sf.top;
        const float doorSz = 26.0f;

        for (const auto& sp : footSpecs) {
            ChromeBox box;
            if (vertical) {
                if (fy + doorSz > sf.bottom + 0.5f) {
                    break;
                }
                box = ChromeBox{sf.midX() - doorSz * 0.5f, fy, sf.midX() + doorSz * 0.5f, fy + doorSz};
                fy += doorSz + 2.0f;
            } else {
                if (fx + doorSz > sf.right + 0.5f) {
                    break;
                }
                box = ChromeBox{fx, sf.midY() - doorSz * 0.5f, fx + doorSz, sf.midY() + doorSz * 0.5f};
                fx += doorSz + 2.0f;
            }
            RenderedFootButton fb;
            fb.kind = sp.kind;
            fb.id = sp.id;
            fb.glyph = sp.glyph;
            fb.tint = sp.tint;
            fb.rect = box;
            fb.active = sp.active;
            fb.dimmed = sp.dimmed;
            fb.hovered = (hoveredTarget_.kind == fb.kind && hoveredTarget_.itemId == fb.id);
            pushHit(fb.kind, box, 0, fb.id);
            out.footButtons.push_back(std::move(fb));
        }
    }

    // 6. Inner Resize Edge (`12` DIP hit band, `EdgeGrip` pill 4x28 rest / 4x40 lit)
    const float edgeX = rightSide ? colLeft : colRight;
    out.resizeEdgeRect = ChromeBox{edgeX - design::Metrics::resizeEdgeHitDip * 0.5f,
                                   sh.sidebarFrame.top,
                                   edgeX + design::Metrics::resizeEdgeHitDip * 0.5f,
                                   sh.sidebarFrame.bottom};
    out.edgeGripLit = draggingResize_ || (hoveredTarget_.kind == HitKind::ResizeEdge);
    if (!iconMode || out.edgeGripLit) {
        const float gripH = out.edgeGripLit ? design::Metrics::gripLit : design::Metrics::gripRest;
        const float gripCenterY = sh.sidebarFrame.midY();
        const float gripX = rightSide ? (colLeft + 2.0f) : (colRight - 2.0f - design::Metrics::gripWidth);
        out.edgeGripRect = ChromeBox{gripX, gripCenterY - gripH * 0.5f, gripX + design::Metrics::gripWidth,
                                     gripCenterY + gripH * 0.5f};
    }
    pushHit(HitKind::ResizeEdge, out.resizeEdgeRect);

    lastLayout_ = std::move(out);
    return lastLayout_;
}

void SidebarView::render(ID2D1DeviceContext* ctx,
                         IDWriteFactory* dwrite,
                         const core::Preferences& prefs,
                         const SidebarSnapshot& snap,
                         const engine::FaviconStore* favicons,
                         const motion::MotionPolicy& policy,
                         float dpiScale) {
    const float clientW = ctx ? ctx->GetSize().width : static_cast<float>(design::Metrics::defaultWindowWidth);
    const float clientH = ctx ? ctx->GetSize().height : static_cast<float>(design::Metrics::defaultWindowHeight);
    const Layout& layout = computeLayout(clientW, clientH, prefs, snap, dwrite);

    if (!ctx || !dwrite || !layout.shell.hasSidebar || layout.shell.effectiveColumnWidth <= 0.0f) {
        return;
    }

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(ctx->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &brush))) {
        return;
    }

    const bool isDark = snap.isDark;
    const auto& greys = layout.isFrameSurface ? design::Greys::frameGround() : design::Greys::whiteGround();
    const float strokePx = 1.0f / std::max(1.0f, dpiScale);

    // 1. Sidebar Surface + Inner Hairline (peeking sidebar renders frosted backdrop even when glassy)
    const bool showCardFrame = snap.fullScreen ? prefs.cardsInFullScreen() : prefs.cards();
    const bool isGlassy = !snap.fullScreen && prefs.glass();
    const ChromeBox colSnapped = TabChromeDraw::snapBox(layout.shell.sidebarFrame, dpiScale);
    if (!isGlassy || fold_.state().peeking) {
        design::RGBA bg =
            layout.isFrameSurface ? design::Palette::frame.resolve(isDark) : design::Palette::ground.resolve(isDark);
        if (isGlassy && fold_.state().peeking) {
            bg = design::Palette::frame.resolve(isDark).withAlpha(isDark ? 0.90f : 0.92f);
        }
        brush->SetColor(TabChromeDraw::toColor(bg));
        ctx->FillRectangle(TabChromeDraw::toD2D(colSnapped), brush.Get());
    }
    if (!showCardFrame) {
        const float lineX = layout.shell.rightSide ? colSnapped.left : (colSnapped.right - strokePx);
        brush->SetColor(TabChromeDraw::toColor(design::Palette::hairline.resolve(isDark)));
        ctx->FillRectangle(D2D1::RectF(lineX, colSnapped.top, lineX + strokePx, colSnapped.bottom), brush.Get());
    }

    // 2. Top Controls: Brand Logo + FoldDoor + Helm + AddressLine
    if (!layout.logoRect.empty()) {
        TabChromeDraw::drawLogomark(ctx, brush.Get(), layout.logoRect, hoveredTarget_.kind == HitKind::LogoHome, isDark);
    }
    if (layout.shell.foldButtonShown && !layout.shell.foldButtonFrame.empty()) {
        TabChromeDraw::drawSymbolDoor(ctx, dwrite, brush.Get(), layout.shell.foldButtonFrame, L"◧",
                                      fold_.state().peeking, hoveredTarget_.kind == HitKind::FoldDoor, false,
                                      std::nullopt, isDark, layout.isFrameSurface);
    }
    if (!layout.helmBackRect.empty()) {
        TabChromeDraw::drawSymbolDoor(ctx, dwrite, brush.Get(), layout.helmBackRect, L"‹", false,
                                      hoveredTarget_.kind == HitKind::HelmBack, !snap.canGoBack, std::nullopt, isDark,
                                      layout.isFrameSurface);
    }
    if (!layout.helmForwardRect.empty()) {
        TabChromeDraw::drawSymbolDoor(ctx, dwrite, brush.Get(), layout.helmForwardRect, L"›", false,
                                      hoveredTarget_.kind == HitKind::HelmForward, !snap.canGoForward, std::nullopt,
                                      isDark, layout.isFrameSurface);
    }
    if (!layout.helmReloadRect.empty()) {
        TabChromeDraw::drawSymbolDoor(ctx, dwrite, brush.Get(), layout.helmReloadRect,
                                      snap.anyLoading ? L"✕" : L"↻", false,
                                      hoveredTarget_.kind == HitKind::HelmReload, false, std::nullopt, isDark,
                                      layout.isFrameSurface);
    }

    if (!layout.addressBarRect.empty()) {
        brush->SetColor(TabChromeDraw::toColor(greys.hover.resolve(isDark)));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(layout.addressBarRect), 9.0f, 9.0f),
                                  brush.Get());
        std::string shownText = "Search or enter address";
        bool hasUrl = false;
        for (const auto& t : snap.looseAndGroupedTabs) {
            if (t.active && !t.url.empty()) {
                shownText = TabChromeDraw::formatAtRestText(t.url);
                hasUrl = true;
                break;
            }
        }
        if (!hasUrl) {
            for (const auto& t : snap.squarePins) {
                if (t.active && !t.url.empty()) {
                    shownText = TabChromeDraw::formatAtRestText(t.url);
                    hasUrl = true;
                    break;
                }
            }
        }
        if (!hasUrl) {
            for (const auto& t : snap.listedPins) {
                if (t.active && !t.url.empty()) {
                    shownText = TabChromeDraw::formatAtRestText(t.url);
                    hasUrl = true;
                    break;
                }
            }
        }
        const ChromeBox addrTextRect{layout.addressBarRect.left + 10.0f, layout.addressBarRect.top,
                                     std::max(layout.addressBarRect.left + 10.0f, layout.siteCardRect.left - 4.0f),
                                     layout.addressBarRect.bottom};
        const design::RGBA textCol =
            hasUrl ? design::Palette::muted.resolve(isDark) : design::Palette::faint.resolve(isDark);
        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), textkit::utf8ToWide(shownText), addrTextRect,
                                          12.0f, false, DWRITE_TEXT_ALIGNMENT_LEADING, TabChromeDraw::toColor(textCol));
        TabChromeDraw::drawSymbolDoor(ctx, dwrite, brush.Get(), layout.siteCardRect, L"☰", false,
                                      hoveredTarget_.kind == HitKind::SiteCardButton, false, std::nullopt, isDark,
                                      layout.isFrameSurface, 6.0f);
    }

    // 3. PinGrid Squares
    const design::RGBA groundCol =
        layout.isFrameSurface ? design::Palette::frame.resolve(isDark) : design::Palette::ground.resolve(isDark);
    for (const auto& ps : layout.pinSquares) {
        ChromeBox psDraw = ps.rect;
        if (prefs.tabsGive() && pressedTarget_.tabId == ps.tab.tabId && givePressRemainingSec_ > 0.0) {
            const float ix = psDraw.width() * (1.0f - static_cast<float>(motion::givePressScale)) * 0.5f;
            const float iy = psDraw.height() * (1.0f - static_cast<float>(motion::givePressScale)) * 0.5f;
            psDraw = ChromeBox{psDraw.left + ix, psDraw.top + iy, psDraw.right - ix, psDraw.bottom - iy};
        }
        const auto app = TabHighlightAppearance::resolve(prefs.liquidTabs(), isDark, layout.isFrameSurface,
                                                         ps.tab.selected, ps.hovered, ps.tab.active, false, policy);
        const float r = psDraw.height() * (9.0f / 34.0f);
        if (ps.tab.active || ps.tab.selected || ps.hovered) {
            brush->SetColor(TabChromeDraw::toColor(app.fill));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(psDraw), r, r), brush.Get());
        } else {
            brush->SetColor(TabChromeDraw::toColor(greys.tile.resolve(isDark)));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(psDraw), r, r), brush.Get());
        }
        if (app.borderWidthDip > 0.0f) {
            brush->SetColor(TabChromeDraw::toColor(app.border));
            ctx->DrawRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(psDraw), r, r), brush.Get(),
                                      app.borderWidthDip);
        }

        if (ps.editingLetter) {
            inlineEditor_.render(ctx, dwrite, brush.Get(), TabChromeDraw::toD2D(ps.rect), 12.0f, L"",
                                 TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)),
                                 TabChromeDraw::toColor(design::Palette::muted.resolve(isDark)),
                                 TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.12f)),
                                 TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)));
        } else if (ps.tab.shortcutNumber.has_value()) {
            TabChromeDraw::drawSingleLineText(
                ctx, dwrite, brush.Get(), std::to_wstring(*ps.tab.shortcutNumber), ps.rect, 11.0f, true,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.65f)), false);
        } else if (ps.tab.loading) {
            TabChromeDraw::drawLoadingRing(ctx, brush.Get(), ps.iconRect, spinPhaseRad_,
                                           design::Palette::muted.resolve(isDark));
        } else if (!ps.tab.pinLetter.empty()) {
            const design::RGBA letterCol =
                ps.tab.active ? design::Palette::ink.resolve(isDark)
                              : ((ps.hovered || prefs.highContrastText())
                                     ? design::Palette::ink.resolve(isDark).withAlpha(prefs.highContrastText() ? 1.0f : 0.7f)
                                     : greys.muted.resolve(isDark).withAlpha(ps.tab.asleep ? 0.45f : 1.0f));
            TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), textkit::utf8ToWide(ps.tab.pinLetter), ps.rect,
                                              12.0f, true, DWRITE_TEXT_ALIGNMENT_CENTER,
                                              TabChromeDraw::toColor(letterCol), false);
        } else {
            TabChromeDraw::drawFaviconOrMonogram(ctx, dwrite, brush.Get(), bitmapCache_, favicons, ps.iconRect,
                                                 ps.tab.url, ps.tab.monogram, 1.0f, isDark, ps.tab.isPrivate,
                                                 ps.tab.asleep);
        }

        if (ps.tab.unreadCount.has_value() && !ps.editingLetter && !ps.tab.shortcutNumber.has_value()) {
            TabChromeDraw::drawUnreadBadge(ctx, dwrite, brush.Get(), ps.iconRect, *ps.tab.unreadCount, groundCol);
        }
        if (ps.tab.peeked) {
            TabChromeDraw::drawPeekBadge(ctx, brush.Get(), ps.rect, ps.rect.height() * (16.0f / 34.0f), isDark);
        }
        if (!ps.speakerRect.empty()) {
            TabChromeDraw::drawCornerSpeaker(ctx, brush.Get(), ps.speakerRect, ps.tab.muted, isDark, ps.hoveredSpeaker);
        }
    }
    for (const auto& tile : layout.iconPinTiles) {
        const auto app = TabHighlightAppearance::resolve(prefs.liquidTabs(), isDark, layout.isFrameSurface,
                                                         tile.tab.selected, tile.hovered, tile.tab.active, false, policy);
        const float r = 9.0f;
        if (tile.tab.active || tile.tab.selected || tile.hovered) {
            brush->SetColor(TabChromeDraw::toColor(app.fill));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(tile.rect), r, r), brush.Get());
        } else {
            brush->SetColor(TabChromeDraw::toColor(greys.tile.resolve(isDark)));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(tile.rect), r, r), brush.Get());
        }
        if (app.borderWidthDip > 0.0f) {
            brush->SetColor(TabChromeDraw::toColor(app.border));
            ctx->DrawRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(tile.rect), r, r), brush.Get(),
                                      app.borderWidthDip);
        }
        if (tile.tab.shortcutNumber.has_value()) {
            TabChromeDraw::drawSingleLineText(
                ctx, dwrite, brush.Get(), std::to_wstring(*tile.tab.shortcutNumber), tile.rect, 11.0f, true,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.65f)), false);
        } else if (tile.tab.loading) {
            TabChromeDraw::drawLoadingRing(ctx, brush.Get(), tile.iconRect, spinPhaseRad_,
                                           design::Palette::muted.resolve(isDark));
        } else {
            const float icAlpha = (tile.tab.active || tile.hovered) ? 1.0f : 0.85f;
            TabChromeDraw::drawFaviconOrMonogram(ctx, dwrite, brush.Get(), bitmapCache_, favicons, tile.iconRect,
                                                 tile.tab.url, tile.tab.monogram, icAlpha, isDark,
                                                 tile.tab.isPrivate, tile.tab.asleep);
        }
        if (tile.tab.unreadCount.has_value() && !tile.tab.shortcutNumber.has_value()) {
            TabChromeDraw::drawUnreadBadge(ctx, dwrite, brush.Get(), tile.iconRect, *tile.tab.unreadCount, groundCol);
        }
        if (tile.tab.peeked) {
            TabChromeDraw::drawPeekBadge(ctx, brush.Get(), tile.rect, 12.0f, isDark);
        }
        if (!tile.speakerRect.empty()) {
            TabChromeDraw::drawCornerSpeaker(ctx, brush.Get(), tile.speakerRect, tile.tab.muted, isDark,
                                             hoveredTarget_.kind == HitKind::IconTileSpeaker &&
                                                 hoveredTarget_.tabId == tile.tab.tabId);
        }
    }

    // 4. Virtualized Scrollable Rows Area (Clipped)
    if (!layout.dropZoneRect.empty()) {
        ctx->PushAxisAlignedClip(TabChromeDraw::toD2D(layout.dropZoneRect), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        // 4a. Group Backdrops & Icon Brackets
        for (size_t i = 0; i < layout.groupBandRects.size(); ++i) {
            TabGroupView::renderVerticalGroupBackdrop(ctx, brush.Get(), layout.groupBandRects[i],
                                                      layout.groupBandColours[i], isDark, false, false);
        }
        for (size_t i = 0; i < layout.iconGroupBrackets.size(); ++i) {
            TabGroupView::renderIconGroupBracket(ctx, brush.Get(), layout.iconGroupBrackets[i],
                                                 layout.iconGroupBracketsCollapsed[i], isDark);
        }

        // 4b. Animated Liquid Lens Highlight behind active row (clear if pin is active)
        if (layout.activeRowRect.has_value()) {
            for (const auto& rr : layout.rows) {
                if (rr.tab.active) {
                    lens_.aim(rr.rect, rr.tab.chromeId, snap.spaceId, policy);
                    break;
                }
            }
        } else {
            bool pinIsActive = false;
            for (const auto& ps : layout.pinSquares) {
                if (ps.tab.active) { pinIsActive = true; break; }
            }
            if (!pinIsActive) {
                for (const auto& tp : layout.iconPinTiles) {
                    if (tp.tab.active) { pinIsActive = true; break; }
                }
            }
            if (pinIsActive) {
                lens_.reset();
            }
        }
        if (lens_.hasTarget()) {
            const ChromeBox lensBox = lens_.currentBox();
            if (!lensBox.empty() && lensBox.bottom >= layout.dropZoneRect.top - 10.0f &&
                lensBox.top <= layout.dropZoneRect.bottom + 10.0f) {
                const auto activeApp = TabHighlightAppearance::resolve(
                    prefs.liquidTabs(), isDark, layout.isFrameSurface, true, false, false, false, policy);
                const auto [wScale, hScale] = lens_.stretchScale();
                const float halfW = lensBox.width() * 0.5f * static_cast<float>(wScale);
                const float halfH = lensBox.height() * 0.5f * static_cast<float>(hScale);
                const ChromeBox stretched{lensBox.midX() - halfW, lensBox.midY() - halfH,
                                          lensBox.midX() + halfW, lensBox.midY() + halfH};
                brush->SetColor(TabChromeDraw::toColor(activeApp.fill));
                ctx->FillRoundedRectangle(
                    D2D1::RoundedRect(TabChromeDraw::toD2D(stretched), activeApp.cornerRadiusDip,
                                      activeApp.cornerRadiusDip),
                    brush.Get());
                if (activeApp.useLiquidGlass && !isDark) {
                    brush->SetColor(TabChromeDraw::toColor(activeApp.lightTint));
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(TabChromeDraw::toD2D(stretched), activeApp.cornerRadiusDip,
                                          activeApp.cornerRadiusDip),
                        brush.Get());
                }
                if (activeApp.borderWidthDip > 0.0f) {
                    brush->SetColor(TabChromeDraw::toColor(activeApp.border));
                    ctx->DrawRoundedRectangle(
                        D2D1::RoundedRect(TabChromeDraw::toD2D(stretched), activeApp.cornerRadiusDip,
                                          activeApp.cornerRadiusDip),
                        brush.Get(), activeApp.borderWidthDip);
                }
            }
        }

        // 4c. PinFolders + LiveFolders Headings & Feed Item Rows
        for (const auto& rf : layout.folderHeadings) {
            if (rf.isDropTarget) {
                brush->SetColor(TabChromeDraw::toColor(greys.wash.resolve(isDark)));
                const float fr = layout.shell.iconColumn ? 6.0f : 9.0f;
                ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(rf.rect), fr, fr), brush.Get());
            } else if (rf.hovered) {
                brush->SetColor(TabChromeDraw::toColor(greys.hover.resolve(isDark)));
                const float fr = layout.shell.iconColumn ? 6.0f : 9.0f;
                ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(rf.rect), fr, fr), brush.Get());
            }
            const design::RGBA textCol =
                prefs.highContrastText() ? design::Palette::ink.resolve(isDark)
                                         : (rf.hovered ? design::Palette::ink.resolve(isDark).withAlpha(0.7f)
                                                       : design::Palette::muted.resolve(isDark));
            if (layout.shell.iconColumn) {
                const std::wstring ch = textkit::utf8ToWide(TabChromeDraw::firstUpperLetter(rf.entry.folder.name));
                TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), ch, rf.rect, 9.5f, true,
                                                  DWRITE_TEXT_ALIGNMENT_CENTER, TabChromeDraw::toColor(textCol), false);
            } else {
                const ChromeBox chev{rf.rect.left + 6.0f, rf.rect.midY() - 5.0f, rf.rect.left + 16.0f,
                                     rf.rect.midY() + 5.0f};
                TabChromeDraw::drawChevron(ctx, brush.Get(), chev, !rf.entry.folder.collapsed, 1.3f, textCol);
                const ChromeBox glyphBox{chev.right + 4.0f, rf.rect.top, chev.right + 20.0f, rf.rect.bottom};
                const std::wstring folderGlyph =
                    rf.entry.isLive ? (rf.entry.liveFailed ? L"⚠" : L"◎") : (rf.entry.folder.collapsed ? L"📁" : L"📂");
                TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), folderGlyph, glyphBox, 11.5f, false,
                                                  DWRITE_TEXT_ALIGNMENT_CENTER, TabChromeDraw::toColor(textCol), false);
                const ChromeBox titleRect{glyphBox.right + 4.0f, rf.rect.top, std::max(glyphBox.right + 4.0f, rf.rect.right - 6.0f),
                                          rf.rect.bottom};
                if (rf.editing) {
                    inlineEditor_.render(ctx, dwrite, brush.Get(), TabChromeDraw::toD2D(titleRect),
                                         static_cast<float>(prefs.sideTitle()), L"Folder name",
                                         TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)),
                                         TabChromeDraw::toColor(design::Palette::muted.resolve(isDark)),
                                         TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.14f)),
                                         TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)));
                } else {
                    TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), textkit::utf8ToWide(rf.entry.folder.name),
                                                      titleRect, static_cast<float>(prefs.sideTitle()), true,
                                                      DWRITE_TEXT_ALIGNMENT_LEADING, TabChromeDraw::toColor(textCol));
                }
            }
        }

        for (const auto& rfr : layout.feedRows) {
            if (rfr.hovered) {
                brush->SetColor(TabChromeDraw::toColor(greys.hover.resolve(isDark)));
                ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(rfr.rect), 9.0f, 9.0f), brush.Get());
            }
            const design::RGBA col =
                (prefs.highContrastText() || rfr.hovered)
                    ? design::Palette::ink.resolve(isDark)
                    : design::Palette::ink.resolve(isDark).withAlpha(0.75f);
            if (layout.shell.iconColumn) {
                TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), L"▤", rfr.rect, 11.0f, false,
                                                  DWRITE_TEXT_ALIGNMENT_CENTER, TabChromeDraw::toColor(col), false);
            } else {
                const ChromeBox docIcon{rfr.rect.left + 10.0f, rfr.rect.top, rfr.rect.left + 25.0f, rfr.rect.bottom};
                TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), L"▤", docIcon, 10.0f, false,
                                                  DWRITE_TEXT_ALIGNMENT_CENTER, TabChromeDraw::toColor(col), false);
                const ChromeBox textRect{docIcon.right + 8.0f, rfr.rect.top,
                                         std::max(docIcon.right + 8.0f, rfr.rect.right - 8.0f), rfr.rect.bottom};
                TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), textkit::utf8ToWide(rfr.row.item.title),
                                                  textRect, static_cast<float>(prefs.sideTitle()), false,
                                                  DWRITE_TEXT_ALIGNMENT_LEADING, TabChromeDraw::toColor(col));
            }
        }

        // 4d. KeepLine & GroupHeadings
        if (layout.keepLine.visible) {
            TabGroupView::renderKeepLine(ctx, dwrite, brush.Get(), layout.keepLine, true, isDark);
        }
        for (const auto& gh : layout.groupHeadings) {
            TabGroupView::renderVerticalHeading(ctx, dwrite, brush.Get(), gh, layout.shell.iconColumn,
                                                prefs.highContrastText(), isDark, layout.isFrameSurface,
                                                gh.editingName ? &inlineEditor_ : nullptr);
        }

        // 4e. Rows & Icon Tiles
        for (const auto& rr : layout.rows) {
            ChromeBox drawRect = rr.rect;
            if (rr.pressedGive) {
                const float insetX = drawRect.width() * (1.0f - static_cast<float>(motion::givePressScale)) * 0.5f;
                const float insetY = drawRect.height() * (1.0f - static_cast<float>(motion::givePressScale)) * 0.5f;
                drawRect = ChromeBox{drawRect.left + insetX, drawRect.top + insetY,
                                     drawRect.right - insetX, drawRect.bottom - insetY};
            }

            if (!rr.tab.active && (rr.tab.selected || rr.hovered)) {
                const auto rowApp = TabHighlightAppearance::resolve(
                    prefs.liquidTabs(), isDark, layout.isFrameSurface, rr.tab.selected, rr.hovered, false, false,
                    policy);
                brush->SetColor(TabChromeDraw::toColor(rowApp.fill));
                ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(drawRect), 9.0f, 9.0f), brush.Get());
                if (rowApp.borderWidthDip > 0.0f) {
                    brush->SetColor(TabChromeDraw::toColor(rowApp.border));
                    ctx->DrawRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(drawRect), 9.0f, 9.0f),
                                              brush.Get(), rowApp.borderWidthDip);
                }
            }

            // ReadingFill progress fill inside active full row (`Side.swift` parity: omitted in IconTile mode)
            bool drewActiveReading = false;
            if (!rr.isIconTile && rr.tab.active && prefs.showsReading() && rr.tab.readingProgress > 0.0) {
                readingFill_.setReading(true, policy);
                drewActiveReading = true;
                const float w = drawRect.width() * static_cast<float>(std::clamp(rr.tab.readingProgress, 0.0, 1.0));
                const ChromeBox prog{drawRect.left, drawRect.top, drawRect.left + w, drawRect.bottom};
                Microsoft::WRL::ComPtr<ID2D1Factory> factory;
                ctx->GetFactory(&factory);
                Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> rrGeo;
                if (factory && SUCCEEDED(factory->CreateRoundedRectangleGeometry(
                                   D2D1::RoundedRect(TabChromeDraw::toD2D(drawRect), 9.0f, 9.0f), &rrGeo))) {
                    D2D1_LAYER_PARAMETERS1 lp1 = D2D1::LayerParameters1(
                        TabChromeDraw::toD2D(drawRect), rrGeo.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                    ctx->PushLayer(&lp1, nullptr);
                    brush->SetColor(TabChromeDraw::toColor(readingFill_.fill(isDark)));
                    ctx->FillRectangle(TabChromeDraw::toD2D(prog), brush.Get());
                    ctx->PopLayer();
                } else {
                    brush->SetColor(TabChromeDraw::toColor(readingFill_.fill(isDark)));
                    ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(prog), 9.0f, 9.0f), brush.Get());
                }
            }
            if (rr.tab.active && !drewActiveReading) {
                readingFill_.setReading(false, policy);
            }

            const bool editingThisRow = (editKind_ == EditKind::TabTitle && editTabId_ == rr.tab.tabId);
            if (rr.isIconTile) {
                if (rr.tab.shortcutNumber.has_value()) {
                    TabChromeDraw::drawSingleLineText(
                        ctx, dwrite, brush.Get(), std::to_wstring(*rr.tab.shortcutNumber), drawRect, 11.0f, true,
                        DWRITE_TEXT_ALIGNMENT_CENTER,
                        TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.65f)), false);
                } else if (rr.tab.loading) {
                    TabChromeDraw::drawLoadingRing(ctx, brush.Get(), rr.iconRect, spinPhaseRad_,
                                                   design::Palette::muted.resolve(isDark));
                } else {
                    const float icAlpha = (rr.tab.active || rr.hovered) ? 1.0f : 0.85f;
                    TabChromeDraw::drawFaviconOrMonogram(ctx, dwrite, brush.Get(), bitmapCache_, favicons,
                                                         rr.iconRect, rr.tab.url, rr.tab.monogram, icAlpha, isDark,
                                                         rr.tab.isPrivate, rr.tab.asleep);
                }
                if (!rr.closeRect.empty()) {
                    TabChromeDraw::drawCloseOrPutAwayButton(ctx, brush.Get(), rr.closeRect, rr.tab.putAwayOnClose,
                                                            hoveredTarget_.kind == HitKind::IconTileClose, true, isDark,
                                                            0.85f);
                }
                if (rr.tab.recording) {
                    brush->SetColor(D2D1::ColorF(0.92f, 0.24f, 0.22f, 1.0f));
                    ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(drawRect.right - 5.0f, drawRect.top + 5.0f), 3.0f, 3.0f),
                                     brush.Get());
                } else if (rr.tab.peeked) {
                    TabChromeDraw::drawPeekBadge(ctx, brush.Get(), drawRect, 12.0f, isDark);
                }
                if (!rr.speakerRect.empty()) {
                    TabChromeDraw::drawCornerSpeaker(ctx, brush.Get(), rr.speakerRect, rr.tab.muted, isDark,
                                                     hoveredTarget_.kind == HitKind::IconTileSpeaker &&
                                                         hoveredTarget_.tabId == rr.tab.tabId);
                }
            } else {
                // Full row: TabShortcutHint / Wandered PinIconHome / Favicon / Signs / TitleAtRest / Speaker / Close
                if (rr.tab.shortcutNumber.has_value() && !editingThisRow) {
                    TabChromeDraw::drawSingleLineText(
                        ctx, dwrite, brush.Get(), std::to_wstring(*rr.tab.shortcutNumber), rr.iconRect, 11.0f, true,
                        DWRITE_TEXT_ALIGNMENT_CENTER,
                        TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.75f)), false);
                } else if (rr.tab.wandered && rr.isListedPin && !rr.returnHomeRect.empty() && !editingThisRow &&
                           hoveredTarget_.kind == HitKind::PinReturnHome && hoveredTarget_.tabId == rr.tab.tabId) {
                    TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), L"↩", rr.iconRect, 11.0f, true,
                                                      DWRITE_TEXT_ALIGNMENT_CENTER,
                                                      TabChromeDraw::toColor(design::Palette::muted.resolve(isDark)),
                                                      false);
                } else if (rr.tab.loading) {
                    TabChromeDraw::drawLoadingRing(ctx, brush.Get(), rr.iconRect, spinPhaseRad_,
                                                   design::Palette::muted.resolve(isDark));
                } else {
                    TabChromeDraw::drawFaviconOrMonogram(ctx, dwrite, brush.Get(), bitmapCache_, favicons,
                                                         rr.iconRect, rr.tab.url, rr.tab.monogram, 1.0f, isDark,
                                                         rr.tab.isPrivate, rr.tab.dim && !rr.hovered);
                }

                if (rr.tab.pinned && rr.tab.unreadCount.has_value() && !editingThisRow &&
                    !rr.tab.shortcutNumber.has_value()) {
                    TabChromeDraw::drawUnreadBadge(ctx, dwrite, brush.Get(), rr.iconRect, *rr.tab.unreadCount,
                                                   groundCol);
                }

                design::RGBA textCol =
                    rr.tab.active
                        ? design::Palette::ink.resolve(isDark)
                        : ((rr.hovered || prefs.highContrastText())
                               ? design::Palette::ink.resolve(isDark).withAlpha(prefs.highContrastText() ? 1.0f : 0.7f)
                               : greys.muted.resolve(isDark));
                if (rr.tab.dim && !rr.hovered) {
                    textCol = textCol.withAlpha(textCol.a * 0.45f);
                }

                if (editingThisRow) {
                    inlineEditor_.render(ctx, dwrite, brush.Get(), TabChromeDraw::toD2D(rr.textRect),
                                         static_cast<float>(prefs.sideTitle()), L"Title or address",
                                         TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)),
                                         TabChromeDraw::toColor(design::Palette::muted.resolve(isDark)),
                                         TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.14f)),
                                         TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)));
                } else if (rr.tab.active && !rr.hovered && prefs.showsAddress() && !rr.tab.url.empty()) {
                    const AtRestPlan plan = AtRestLine::build(
                        rr.tab.url, prefs.showsAddress(), false, static_cast<float>(prefs.sideTitle()),
                        rr.textRect.width(), dwrite);
                    if (plan.visible && !plan.segments.empty()) {
                        AtRestLine::render(ctx, dwrite, brush.Get(), rr.textRect, plan,
                                           static_cast<float>(prefs.sideTitle()), textCol.a, isDark);
                    } else {
                        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), textkit::utf8ToWide(rr.tab.label),
                                                          rr.textRect, static_cast<float>(prefs.sideTitle()), false,
                                                          DWRITE_TEXT_ALIGNMENT_LEADING, TabChromeDraw::toColor(textCol));
                    }
                } else {
                    TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), textkit::utf8ToWide(rr.tab.label),
                                                      rr.textRect, static_cast<float>(prefs.sideTitle()), false,
                                                      DWRITE_TEXT_ALIGNMENT_LEADING, TabChromeDraw::toColor(textCol));
                }

                if (!rr.speakerRect.empty()) {
                    TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), rr.tab.muted ? L"🔇" : L"🔊",
                                                      rr.speakerRect, 9.5f, false, DWRITE_TEXT_ALIGNMENT_CENTER,
                                                      TabChromeDraw::toColor(design::Palette::muted.resolve(isDark)),
                                                      false);
                }
                if (!rr.closeRect.empty()) {
                    const ChromeBox xIcon{rr.closeRect.midX() - 7.5f, rr.closeRect.midY() - 7.5f,
                                          rr.closeRect.midX() + 7.5f, rr.closeRect.midY() + 7.5f};
                    TabChromeDraw::drawCloseOrPutAwayButton(
                        ctx, brush.Get(), xIcon, rr.tab.putAwayOnClose,
                        hoveredTarget_.kind == HitKind::RowCloseButton && hoveredTarget_.tabId == rr.tab.tabId, true,
                        isDark);
                }
            }
        }

        // 4f. `+ New Tab   Ctrl+T` action row above Today tabs (`Arc` parity)
        if (!layout.newTabRowRect.empty() && layout.newTabRowRect.bottom >= layout.dropZoneRect.top - 2.0f &&
            layout.newTabRowRect.top <= layout.dropZoneRect.bottom + 2.0f) {
            if (layout.newTabRowHovered) {
                brush->SetColor(TabChromeDraw::toColor(greys.hover.resolve(isDark)));
                ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(layout.newTabRowRect), 9.0f, 9.0f),
                                          brush.Get());
            }
            const design::RGBA newTabFg =
                (layout.newTabRowHovered || prefs.highContrastText())
                    ? design::Palette::ink.resolve(isDark).withAlpha(prefs.highContrastText() ? 1.0f : 0.78f)
                    : greys.muted.resolve(isDark);
            brush->SetColor(TabChromeDraw::toColor(newTabFg));
            const float plusCx = layout.shell.iconColumn
                                     ? layout.newTabRowRect.midX()
                                     : (layout.newTabRowRect.left + design::Metrics::tabLead + 7.5f);
            const float plusCy = layout.newTabRowRect.midY();
            const float arm = 4.5f;
            ctx->DrawLine(D2D1::Point2F(plusCx - arm, plusCy), D2D1::Point2F(plusCx + arm, plusCy), brush.Get(), 1.3f);
            ctx->DrawLine(D2D1::Point2F(plusCx, plusCy - arm), D2D1::Point2F(plusCx, plusCy + arm), brush.Get(), 1.3f);
            if (!layout.shell.iconColumn) {
                float textRight = layout.newTabRowRect.right - design::Metrics::tabTrail;
                if (layout.newTabRowRect.width() >= 150.0f) {
                    const float hintW = 46.0f;
                    const ChromeBox hintRect{textRight - hintW, layout.newTabRowRect.top,
                                             textRight, layout.newTabRowRect.bottom};
                    const design::RGBA hintCol =
                        layout.newTabRowHovered ? newTabFg.withAlpha(newTabFg.a * 0.75f)
                                                : greys.muted.resolve(isDark).withAlpha(0.70f);
                    TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), L"Ctrl+T", hintRect, 11.0f, false,
                                                      DWRITE_TEXT_ALIGNMENT_TRAILING, TabChromeDraw::toColor(hintCol));
                    textRight -= (hintW + 4.0f);
                }
                const ChromeBox titleRect{plusCx + 7.5f + design::Metrics::tabSpacing, layout.newTabRowRect.top,
                                          std::max(plusCx + 7.5f + design::Metrics::tabSpacing, textRight),
                                          layout.newTabRowRect.bottom};
                TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), L"New Tab", titleRect,
                                                  static_cast<float>(prefs.sideTitle()), false,
                                                  DWRITE_TEXT_ALIGNMENT_LEADING, TabChromeDraw::toColor(newTabFg));
            }
        }

        if (layout.tabDropIndicatorLine.has_value() && !layout.tabDropIndicatorLine->empty() &&
            layout.tabDropIndicatorLine->top >= layout.dropZoneRect.top - 4.0f) {
            brush->SetColor(TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.75f)));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(*layout.tabDropIndicatorLine), 1.0f, 1.0f),
                                      brush.Get());
        }

        ctx->PopAxisAlignedClip();
    }
    if (layout.tabDropIndicatorLine.has_value() && !layout.tabDropIndicatorLine->empty() &&
        !layout.pinSquares.empty() && layout.tabDropIndicatorLine->top <= layout.pinSquares.back().rect.bottom + 8.0f) {
        brush->SetColor(TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.75f)));
        ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(*layout.tabDropIndicatorLine), 1.0f, 1.0f),
                                  brush.Get());
    }

    // 5. SideFoot Doors
    for (const auto& fb : layout.footButtons) {
        TabChromeDraw::drawSymbolDoor(ctx, dwrite, brush.Get(), fb.rect, fb.glyph, fb.active, fb.hovered, fb.dimmed,
                                      fb.tint, isDark, layout.isFrameSurface);
    }

    // 6. EdgeGrip Pill on inner resize boundary
    if (layout.edgeGripRect.has_value() && !layout.edgeGripRect->empty()) {
        const design::RGBA gripCol =
            layout.edgeGripLit ? design::Palette::muted.resolve(isDark) : design::Palette::faint.resolve(isDark);
        brush->SetColor(TabChromeDraw::toColor(gripCol));
        const float r = layout.edgeGripRect->width() * 0.5f;
        ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(*layout.edgeGripRect), r, r), brush.Get());
    }
}

void SidebarView::beginRenameTab(uint64_t tabId, std::string_view initialText) {
    editKind_ = EditKind::TabTitle;
    editTabId_ = tabId;
    editStringId_.clear();
    inlineEditor_.setTextUtf8(initialText, true);
    inlineEditor_.setFocused(true);
    fold_.setEditingTab(true);
}

void SidebarView::beginEditPinLetter(uint64_t tabId, std::string_view initialLetter) {
    editKind_ = EditKind::PinLetter;
    editTabId_ = tabId;
    editStringId_.clear();
    inlineEditor_.setTextUtf8(initialLetter, true);
    inlineEditor_.setFocused(true);
    fold_.setEditingTab(true);
}

void SidebarView::beginRenameFolder(std::string_view folderId, std::string_view initialName) {
    editKind_ = EditKind::FolderName;
    editTabId_ = 0;
    editStringId_.assign(folderId);
    inlineEditor_.setTextUtf8(initialName, true);
    inlineEditor_.setFocused(true);
}

void SidebarView::beginRenameGroup(std::string_view groupId, std::string_view initialName) {
    editKind_ = EditKind::GroupName;
    editTabId_ = 0;
    editStringId_.assign(groupId);
    inlineEditor_.setTextUtf8(initialName, true);
    inlineEditor_.setFocused(true);
}

bool SidebarView::handleKeyDown(HWND hwnd, UINT vk, bool ctrlHeld, bool shiftHeld) {
    if (editKind_ == EditKind::None) {
        return false;
    }
    if (vk == VK_RETURN) {
        commitEdit();
        return true;
    }
    if (vk == VK_ESCAPE) {
        cancelEdit();
        return true;
    }
    bool changed = false;
    const size_t maxBytes = (editKind_ == EditKind::PinLetter) ? 4 : 256;
    return inlineEditor_.handleKeyDown(hwnd, vk, ctrlHeld, shiftHeld, maxBytes, changed);
}

bool SidebarView::handleChar(wchar_t ch) {
    if (editKind_ == EditKind::None) {
        return false;
    }
    if (ch == L'\r' || ch == L'\n') {
        commitEdit();
        return true;
    }
    if (ch == 0x1B) {
        cancelEdit();
        return true;
    }
    const size_t maxBytes = (editKind_ == EditKind::PinLetter) ? 4 : 256;
    return inlineEditor_.handleChar(ch, maxBytes);
}

void SidebarView::commitEdit() {
    if (editKind_ == EditKind::None) {
        return;
    }
    const std::string val = inlineEditor_.textUtf8();
    const EditKind k = editKind_;
    const uint64_t tid = editTabId_;
    const std::string sid = editStringId_;
    cancelEdit();

    if (k == EditKind::TabTitle && callbacks_.onCommitRenameTab) {
        callbacks_.onCommitRenameTab(tid, val);
    } else if (k == EditKind::PinLetter && callbacks_.onCommitPinLetter) {
        callbacks_.onCommitPinLetter(tid, val);
    } else if (k == EditKind::FolderName && callbacks_.onCommitRenameFolder) {
        callbacks_.onCommitRenameFolder(sid, val);
    } else if (k == EditKind::GroupName && callbacks_.onCommitRenameGroup) {
        callbacks_.onCommitRenameGroup(sid, val);
    }
}

void SidebarView::cancelEdit() noexcept {
    editKind_ = EditKind::None;
    editTabId_ = 0;
    editStringId_.clear();
    inlineEditor_.setFocused(false);
    fold_.setEditingTab(false);
}

SidebarView::HitTarget SidebarView::hitTest(float xDip, float yDip) const noexcept {
    for (size_t i = lastLayout_.hits.size(); i-- > 0;) {
        if (lastLayout_.hits[i].rect.contains(xDip, yDip)) {
            return lastLayout_.hits[i];
        }
    }
    return HitTarget{};
}

bool SidebarView::onMouseMove(float xDip, float yDip, const core::Preferences& prefs,
                              const motion::MotionPolicy& policy, bool leftMouseDown, bool insideWindow,
                              float windowW, float windowH, bool keepPeekOpen) {
    const float dx = (lastHoverX_ >= 0.0f) ? (xDip - lastHoverX_) : 0.0f;
    const float dy = (lastHoverY_ >= 0.0f) ? (yDip - lastHoverY_) : 0.0f;
    lastHoverX_ = xDip;
    lastHoverY_ = yDip;

    if (draggingResize_) {
        resizer_.updateDrag(xDip - dragStartX_, prefs.sidePosition(), prefs.narrowsToIcons());
        return true;
    }

    if (leftMouseDown && isInteractiveTabHit(pressedTarget_.kind) && !draggingTab_) {
        if (std::hypot(xDip - dragStartX_, yDip - dragStartY_) >= dragThresholdDip) {
            if (isEditing()) cancelEdit();
            draggingTab_ = true;
            draggedTabId_ = pressedTarget_.tabId;
        }
    }

    if (windowW > 0.0f && windowH > 0.0f) {
        SidebarFold::PointerSample sample;
        sample.xDip = xDip;
        sample.yDip = yDip;
        sample.dxDip = dx;
        sample.dyDip = dy;
        sample.windowWidthDip = windowW;
        sample.windowHeightDip = windowH;
        sample.insideWindow = insideWindow;
        sample.leftMouseDown = leftMouseDown;
        sample.fullScreen = false;
        sample.onOwnPanel = keepPeekOpen || lastLayout_.shell.sidebarFrame.contains(xDip, yDip);
        fold_.followPointer(sample, prefs, policy, lastLayout_.shell.effectiveColumnWidth,
                            prefs.cards());
    }

    const HitTarget hit = hitTest(xDip, yDip);
    const bool changed = (hit.kind != hoveredTarget_.kind || hit.tabId != hoveredTarget_.tabId ||
                          hit.itemId != hoveredTarget_.itemId);
    hoveredTarget_ = hit;

    // Maintain 500ms close-cross dwell on live active unpinned IconTile (`SideIcons.crossDwell`).
    if (hit.kind == HitKind::IconTile || hit.kind == HitKind::IconTileClose) {
        bool hitIsActive = false;
        for (const auto& rr : lastLayout_.rows) {
            if (rr.tab.tabId == hit.tabId && rr.tab.active && !rr.tab.pinned) {
                hitIsActive = true;
                break;
            }
        }
        if (hitIsActive) {
            if (iconDwellTabId_ != hit.tabId) {
                iconDwellTabId_ = hit.tabId;
                iconCloseDwellTimer_ = iconCloseDwellSec;
                iconCloseCrossReady_ = false;
            }
        } else {
            iconDwellTabId_ = 0;
            iconCloseDwellTimer_ = 0.0;
            iconCloseCrossReady_ = false;
        }
    } else if (changed) {
        iconDwellTabId_ = 0;
        iconCloseDwellTimer_ = 0.0;
        iconCloseCrossReady_ = false;
    }

    return changed || draggingTab_;
}

bool SidebarView::onLeftDown(float xDip, float yDip, bool doubleClick, bool shiftHeld, bool ctrlHeld,
                             core::Preferences& prefs) {
    const HitTarget hit = hitTest(xDip, yDip);
    pressedTarget_ = hit;
    dragStartX_ = xDip;
    dragStartY_ = yDip;

    if (hit.kind == HitKind::ResizeEdge) {
        if (doubleClick) {
            resizer_.doubleClickReset(prefs);
            draggingResize_ = false;
            if (callbacks_.onWidthChanged) {
                callbacks_.onWidthChanged();
            }
            return true;
        }
        draggingResize_ = true;
        resizer_.startDrag(prefs.narrowStrip(), prefs.sideWidth());
        return true;
    }

    if (hit.kind == HitKind::PinSquareSpeaker || hit.kind == HitKind::RowSpeakerButton ||
        hit.kind == HitKind::IconTileSpeaker) {
        if (callbacks_.onToggleMute) {
            callbacks_.onToggleMute(hit.tabId);
        }
        return true;
    }
    if (hit.kind == HitKind::RowCloseButton || hit.kind == HitKind::IconTileClose) {
        if (callbacks_.onCloseTab) {
            callbacks_.onCloseTab(hit.tabId);
        }
        return true;
    }
    if (hit.kind == HitKind::PinReturnHome) {
        if (callbacks_.onReturnPinHome) {
            callbacks_.onReturnPinHome(hit.tabId);
        }
        return true;
    }

    if (isInteractiveTabHit(hit.kind)) {
        if (shiftHeld || ctrlHeld) {
            if (callbacks_.onExtendSelection) {
                callbacks_.onExtendSelection(hit.itemId, shiftHeld, ctrlHeld);
            }
            return true;
        }
        bool wasAlreadyActive = false;
        for (const auto& ps : lastLayout_.pinSquares) {
            if (ps.tab.tabId == hit.tabId && ps.tab.active) {
                wasAlreadyActive = true;
            }
        }
        for (const auto& ip : lastLayout_.iconPinTiles) {
            if (ip.tab.tabId == hit.tabId && ip.tab.active) {
                wasAlreadyActive = true;
            }
        }
        for (const auto& rr : lastLayout_.rows) {
            if (rr.tab.tabId == hit.tabId && rr.tab.active) {
                wasAlreadyActive = true;
            }
        }
        if (doubleClick && hit.kind == HitKind::PinSquare) {
            bool wandered = false;
            std::string existingLetter;
            for (const auto& ps : lastLayout_.pinSquares) {
                if (ps.tab.tabId == hit.tabId) {
                    wandered = ps.tab.wandered;
                    existingLetter = ps.tab.pinLetter;
                    break;
                }
            }
            if (wandered && callbacks_.onReturnPinHome) {
                callbacks_.onReturnPinHome(hit.tabId);
            } else {
                beginEditPinLetter(hit.tabId, existingLetter);
            }
            return true;
        }
        if (doubleClick && hit.kind == HitKind::IconTile && wasAlreadyActive && callbacks_.onRequestModalPinOrTabEdit) {
            callbacks_.onRequestModalPinOrTabEdit(hit.tabId);
            return true;
        }
        if (!wasAlreadyActive) {
            if (prefs.tabsGive()) {
                givePressRemainingSec_ = giveReleaseSec;
            }
            if (callbacks_.onSelectTab) {
                callbacks_.onSelectTab(hit.tabId);
            }
        }
        return true;
    }

    switch (hit.kind) {
    case HitKind::LogoHome:
        if (callbacks_.onLogoHome) callbacks_.onLogoHome();
        return true;
    case HitKind::FoldDoor:
        if (callbacks_.onToggleFold) callbacks_.onToggleFold();
        return true;
    case HitKind::HelmBack:
        if (callbacks_.onBack) callbacks_.onBack();
        return true;
    case HitKind::HelmForward:
        if (callbacks_.onForward) callbacks_.onForward();
        return true;
    case HitKind::HelmReload:
        if (callbacks_.onReload) callbacks_.onReload();
        return true;
    case HitKind::AddressBar:
        if (callbacks_.onOpenAddressBar) callbacks_.onOpenAddressBar();
        return true;
    case HitKind::SiteCardButton:
        if (callbacks_.onOpenSiteCard) callbacks_.onOpenSiteCard();
        return true;
    case HitKind::PinFolderHeading:
        if (callbacks_.onToggleFolder) callbacks_.onToggleFolder(hit.itemId);
        return true;
    case HitKind::FeedItem:
        if (callbacks_.onOpenFeedItem) callbacks_.onOpenFeedItem({}, hit.itemId);
        return true;
    case HitKind::GroupHeading:
        if (callbacks_.onToggleGroup) callbacks_.onToggleGroup(hit.itemId);
        return true;
    case HitKind::KeepLineClear:
        if (callbacks_.onClearTabs) callbacks_.onClearTabs();
        return true;
    case HitKind::NewTabRow:
        if (callbacks_.onNewTab) callbacks_.onNewTab();
        return true;
    case HitKind::FootProfile:
        if (callbacks_.onProfileDoor) callbacks_.onProfileDoor();
        return true;
    case HitKind::FootSpaceDot:
    case HitKind::FootSpaceButton:
        if (callbacks_.onSwitchSpace) callbacks_.onSwitchSpace(hit.itemId);
        return true;
    case HitKind::FootBookmarks:
        if (callbacks_.onBookmarksDoor) callbacks_.onBookmarksDoor();
        return true;
    case HitKind::FootDownloads:
        if (callbacks_.onDownloadsDoor) callbacks_.onDownloadsDoor();
        return true;
    case HitKind::FootExtensions:
        if (callbacks_.onExtensionsDoor) callbacks_.onExtensionsDoor();
        return true;
    case HitKind::DragStrip:
        if (doubleClick && callbacks_.onNewTab) {
            callbacks_.onNewTab();
        }
        return doubleClick;
    default:
        return false;
    }
}

bool SidebarView::onLeftUp(float xDip, float yDip, core::Preferences& prefs) {
    pressedTarget_ = HitTarget{};
    if (draggingResize_) {
        draggingResize_ = false;
        resizer_.endDrag(prefs);
        if (callbacks_.onWidthChanged) {
            callbacks_.onWidthChanged();
        }
        return true;
    }
    if (draggingTab_) {
        const uint64_t tid = draggedTabId_;
        draggingTab_ = false;
        draggedTabId_ = 0;
        if (callbacks_.onTabDropped) {
            callbacks_.onTabDropped(tid, xDip, yDip);
        }
        return true;
    }
    return false;
}

bool SidebarView::onMiddleClick(float xDip, float yDip) {
    const HitTarget hit = hitTest(xDip, yDip);
    if (isInteractiveTabHit(hit.kind) && callbacks_.onMiddleClickTab) {
        callbacks_.onMiddleClickTab(hit.tabId);
        return true;
    }
    return false;
}

bool SidebarView::onRightClick(float xDip, float yDip) {
    const HitTarget hit = hitTest(xDip, yDip);
    if (hit.kind != HitKind::None && callbacks_.onContextMenu) {
        callbacks_.onContextMenu(hit, xDip, yDip);
        return true;
    }
    return false;
}

bool SidebarView::onMouseWheel(float xDip, float yDip, int wheelDelta) {
    if (!lastLayout_.dropZoneRect.contains(xDip, yDip)) {
        return false;
    }
    const float step = (static_cast<float>(wheelDelta) / static_cast<float>(WHEEL_DELTA)) * 48.0f;
    const float maxScroll = std::max(0.0f, lastLayout_.scrollContentHeight - lastLayout_.dropZoneRect.height());
    scrollY_ = std::clamp(scrollY_ - step, 0.0f, maxScroll);
    return true;
}

void SidebarView::clearHover() noexcept {
    hoveredTarget_ = HitTarget{};
    iconDwellTabId_ = 0;
    iconCloseDwellTimer_ = 0.0;
    iconCloseCrossReady_ = false;
}

void SidebarView::cancelInteractions(core::Preferences& prefs) {
    pressedTarget_ = HitTarget{};
    if (draggingResize_) {
        draggingResize_ = false;
        resizer_.endDrag(prefs);
    }
    draggingTab_ = false;
    draggedTabId_ = 0;
}

bool SidebarView::tick(double dtSeconds, const core::Preferences& prefs, const motion::MotionPolicy& policy) {
    bool anim = false;
    fold_.tick(dtSeconds, prefs, policy);
    if (lens_.step(dtSeconds, policy)) {
        anim = true;
    }
    if (readingFill_.step(dtSeconds, policy)) {
        anim = true;
    }
    if (editKind_ != EditKind::None && inlineEditor_.tick(dtSeconds, policy.reduced())) {
        anim = true;
    }
    if (iconDwellTabId_ != 0 && !iconCloseCrossReady_) {
        iconCloseDwellTimer_ = std::max(0.0, iconCloseDwellTimer_ - dtSeconds);
        if (iconCloseDwellTimer_ == 0.0) {
            iconCloseCrossReady_ = true;
        }
        anim = true;
    }
    if (givePressRemainingSec_ > 0.0) {
        givePressRemainingSec_ = std::max(0.0, givePressRemainingSec_ - dtSeconds);
        anim = true;
    }
    spinPhaseRad_ += dtSeconds * 7.39; // ~0.85s full revolution (`2*pi / 0.85`)
    if (spinPhaseRad_ > 6.28318530718) {
        spinPhaseRad_ = std::fmod(spinPhaseRad_, 6.28318530718);
    }
    anyAnimating_ = anim;
    return anim;
}

bool SidebarView::wantsHandCursor(float xDip, float yDip) const noexcept {
    const HitKind k = hitTest(xDip, yDip).kind;
    return k != HitKind::None && k != HitKind::ResizeEdge && k != HitKind::DragStrip && k != HitKind::AddressBar;
}

bool SidebarView::wantsIBeamCursor(float xDip, float yDip) const noexcept {
    const HitTarget hit = hitTest(xDip, yDip);
    if (hit.kind == HitKind::AddressBar) {
        return true;
    }
    if (editKind_ == EditKind::TabTitle && hit.tabId == editTabId_) {
        return true;
    }
    if (editKind_ == EditKind::FolderName && hit.kind == HitKind::PinFolderHeading && hit.itemId == editStringId_) {
        return true;
    }
    if (editKind_ == EditKind::GroupName && hit.kind == HitKind::GroupHeading && hit.itemId == editStringId_) {
        return true;
    }
    return false;
}

bool SidebarView::wantsResizeCursor(float xDip, float yDip) const noexcept {
    return draggingResize_ || hitTest(xDip, yDip).kind == HitKind::ResizeEdge;
}

} // namespace search::ui
