#include "ui/TabStripView.hpp"

#include "core/AtRest.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace search::ui {

namespace {

bool isStripTabHit(TabStripView::HitKind k) noexcept {
    using K = TabStripView::HitKind;
    return k == K::PinnedTab || k == K::TabPill;
}

} // namespace

void TabStripView::setCallbacks(Callbacks cb) {
    callbacks_ = std::move(cb);
}

TabStripSnapshot TabStripView::buildSnapshot(const engine::TabManager& tabManager,
                                             const engine::TabChromeController& chrome,
                                             const core::Preferences& prefs,
                                             const std::vector<SidebarSpaceItem>& spaces,
                                             bool fullScreen,
                                             bool isDark,
                                             bool hasBookmarksBelow,
                                             bool hasSeveralProfiles,
                                             bool modifierCtrlHeld) {
    TabStripSnapshot snap;
    snap.spaceId = chrome.spaceId();
    snap.fullScreen = fullScreen;
    snap.isDark = isDark;
    snap.hasBookmarksBelow = hasBookmarksBelow;
    snap.hasSeveralProfiles = hasSeveralProfiles;
    snap.modifierCtrlHeld = modifierCtrlHeld;
    snap.spaces = spaces;
    snap.tabGroups = chrome.tabGroups();

    if (const auto* act = tabManager.activeTab()) {
        snap.canGoBack = act->canGoBack();
        snap.canGoForward = act->canGoForward();
    }

    const auto shortcutMap = chrome.shortcutNumbers(modifierCtrlHeld);
    const uint64_t activeId = tabManager.activeTabId();

    for (const auto& tPtr : tabManager.tabs()) {
        if (!tPtr) {
            continue;
        }
        SidebarTabItem item = SidebarView::buildTabItem(*tPtr, chrome, prefs, activeId, shortcutMap);
        if (item.loading) {
            snap.anyLoading = true;
        }
        if (item.pinned) {
            snap.pinnedTabs.push_back(std::move(item));
        } else {
            snap.looseAndGroupedTabs.push_back(std::move(item));
        }
    }
    return snap;
}

const TabStripView::Layout& TabStripView::computeLayout(float clientWidthDip,
                                                        const core::Preferences& prefs,
                                                        const TabStripSnapshot& snap,
                                                        IDWriteFactory* dwrite) {
    Layout out;
    out.visible = !prefs.sidebar();
    if (!out.visible) {
        lastLayout_ = std::move(out);
        return lastLayout_;
    }

    out.isDark = snap.isDark;
    const bool showCardFrame = false; // Top-strip windows always render flat ground (`MainWindow::effectiveAsCards`).
    const bool isGlassy = !snap.fullScreen && prefs.glass();
    out.isFrameSurface = !isGlassy && showCardFrame;
    out.twoRow = !snap.fullScreen && !prefs.compactStrip() && prefs.addressLine();
    out.tabRowHeight = out.twoRow ? design::Metrics::tabRowHeight
                                  : design::Metrics::stripFor(prefs.compactStrip(), false);
    out.stripHeight = out.twoRow ? design::Metrics::stripTwoRow : out.tabRowHeight;
    out.captions = CaptionButtons::computeLayout(clientWidthDip, out.tabRowHeight, showCardFrame);
    const float usableRight = std::max(0.0f, out.captions.minimize.left - 8.0f);
    out.stripRect = ChromeBox{0.0f, 0.0f, clientWidthDip, out.stripHeight};
    out.pointerNearbyStrip =
        (lastHoverY_ >= 0.0f && lastHoverY_ <= out.tabRowHeight && lastHoverX_ >= 0.0f && lastHoverX_ <= usableRight);

    auto pushHit = [&](HitKind kind, const ChromeBox& r, uint64_t tabId = 0, std::string_view itemId = {}) {
        if (!r.empty()) {
            out.hits.push_back(HitTarget{kind, r, tabId, std::string(itemId)});
        }
    };
    pushHit(HitKind::DragStrip, out.stripRect);

    // Count extra group heading widths and spaced groups for `TabChromeLayout::computeTopStrip`
    std::vector<core::ChromeTabRef> refs;
    refs.reserve(snap.looseAndGroupedTabs.size());
    for (const auto& t : snap.looseAndGroupedTabs) {
        core::ChromeTabRef r;
        r.id = t.chromeId;
        r.groupID = t.groupId;
        refs.push_back(std::move(r));
    }
    const auto spacedIds = core::TabChromeState::spacedGroupIds(snap.tabGroups, true);
    float groupHeadWidths = 0.0f;
    for (const auto& g : snap.tabGroups) {
        const float w = TabGroupView::measureHorizontalHeadingWidth(dwrite, g, g.collapsed);
        groupHeadWidths += w + design::Metrics::tabGap;
    }
    const float heldW = widthHold_.isHeld() ? widthHold_.heldWidth() : 0.0f;
    out.metrics = TabChromeLayout::computeTopStrip(clientWidthDip,
                                                   out.captions,
                                                   prefs,
                                                   snap.fullScreen,
                                                   static_cast<int>(snap.looseAndGroupedTabs.size()),
                                                   static_cast<int>(snap.pinnedTabs.size()),
                                                   groupHeadWidths,
                                                   static_cast<int>(spacedIds.size()),
                                                   snap.hasSeveralProfiles,
                                                   heldW);

    const float bandTop = (out.tabRowHeight - bandHeightDip) * 0.5f;
    const float pillTop = bandTop + (bandHeightDip - pillHeightDip) * 0.5f;
    const float pillBottom = pillTop + pillHeightDip;
    const float doorSz = 26.0f;
    const float doorTop = bandTop + (bandHeightDip - doorSz) * 0.5f;

    float leftX = snap.fullScreen ? design::FoldMetrics::topStrip : 12.0f;
    if (!snap.fullScreen) {
        const float logoH = 14.0f;
        const float logoW = 31.0f;
        const float logoTop = bandTop + (bandHeightDip - logoH) * 0.5f;
        out.logoRect = ChromeBox{leftX, logoTop, leftX + logoW, logoTop + logoH};
        pushHit(HitKind::LogoHome, out.logoRect);
        leftX += logoW + 8.0f;
    }

    auto layoutHelmDoorsAt = [&](float& x, bool reverseFromRight, float dTop) {
        auto placeDoor = [&](HitKind kind, std::wstring_view /*glyph*/, ChromeBox& slot) {
            if (reverseFromRight) {
                x -= doorSz;
                slot = ChromeBox{x, dTop, x + doorSz, dTop + doorSz};
                x -= 2.0f;
            } else {
                slot = ChromeBox{x, dTop, x + doorSz, dTop + doorSz};
                x += doorSz + 2.0f;
            }
            pushHit(kind, slot);
        };
        if (reverseFromRight) {
            if (!prefs.hidesReload()) placeDoor(HitKind::HelmReload, L"↻", out.helmReloadRect);
            if (!prefs.hidesForward()) placeDoor(HitKind::HelmForward, L"›", out.helmForwardRect);
            if (!prefs.hidesBack()) placeDoor(HitKind::HelmBack, L"‹", out.helmBackRect);
        } else {
            if (!prefs.hidesBack()) placeDoor(HitKind::HelmBack, L"‹", out.helmBackRect);
            if (!prefs.hidesForward()) placeDoor(HitKind::HelmForward, L"›", out.helmForwardRect);
            if (!prefs.hidesReload()) placeDoor(HitKind::HelmReload, L"↻", out.helmReloadRect);
        }
    };

    float rightX = usableRight;
    if (out.twoRow) {
        // Two-row classic desktop browser bar:
        // Row 1 (`0..tabRowHeight`): Top-left Logo + Tab Run + `+` New Tab + right Windows CaptionButtons.
        // Row 2 (`tabRowHeight..stripHeight`): Left Navigation (`‹ › ↻`) + Wide Center Address Bar + Right Utilities (`🔖 ⬇ 🧩 ◧`).
        out.navRowRect = ChromeBox{0.0f, out.tabRowHeight, clientWidthDip, out.stripHeight};
        const float navMidY = out.navRowRect.midY();
        const float navDoorTop = navMidY - doorSz * 0.5f;
        const float navPillTop = navMidY - pillHeightDip * 0.5f;
        const float navPillBottom = navPillTop + pillHeightDip;

        float navX = 10.0f;
        layoutHelmDoorsAt(navX, false, navDoorTop);
        navX += 4.0f;
        if (out.metrics.profileDoorWidth > 0.0f) {
            out.profileRect = ChromeBox{navX, navDoorTop, navX + doorSz, navDoorTop + doorSz};
            pushHit(HitKind::ProfileDoor, out.profileRect, 0, "profile");
            navX += doorSz + 4.0f;
        }
        if (out.metrics.spaceDotWidth > 0.0f) {
            out.spaceDotRect = ChromeBox{navX, navDoorTop, navX + doorSz, navDoorTop + doorSz};
            pushHit(HitKind::SpaceDot, out.spaceDotRect, 0, "space-dot");
            navX += doorSz + 4.0f;
        }

        float navR = std::max(navX + 120.0f, clientWidthDip - 10.0f);
        if (prefs.showsSpaceButtons()) {
            for (size_t i = snap.spaces.size(); i-- > 0;) {
                navR -= doorSz;
                ChromeBox box{navR, navDoorTop, navR + doorSz, navDoorTop + doorSz};
                pushHit(HitKind::SpaceButton, box, 0, snap.spaces[i].id);
                out.spaceButtonRects.push_back(box);
                out.spaceItems.push_back(snap.spaces[i]);
                navR -= 2.0f;
            }
        }
        navR -= doorSz;
        out.foldDoorRect = ChromeBox{navR, navDoorTop, navR + doorSz, navDoorTop + doorSz};
        pushHit(HitKind::FoldDoor, out.foldDoorRect, 0, "sidebar-toggle");
        navR -= 2.0f;
        if (!prefs.hidesExtensionsDoor() && !prefs.toolbar()) {
            navR -= doorSz;
            out.extensionsRect = ChromeBox{navR, navDoorTop, navR + doorSz, navDoorTop + doorSz};
            pushHit(HitKind::ExtensionsDoor, out.extensionsRect, 0, "extensions");
            navR -= 2.0f;
        }
        if (snap.showFetchDoor) {
            navR -= doorSz;
            out.downloadsRect = ChromeBox{navR, navDoorTop, navR + doorSz, navDoorTop + doorSz};
            pushHit(HitKind::DownloadsDoor, out.downloadsRect, 0, "downloads");
            navR -= 2.0f;
        }
        if (!prefs.hidesBookmarksDoor()) {
            navR -= doorSz;
            out.bookmarksRect = ChromeBox{navR, navDoorTop, navR + doorSz, navDoorTop + doorSz};
            pushHit(HitKind::BookmarksDoor, out.bookmarksRect, 0, "bookmarks");
            navR -= 2.0f;
        }

        const float addrL = navX + 4.0f;
        const float addrR = std::max(addrL + 80.0f, navR - 6.0f);
        out.addressBarRect = ChromeBox{addrL, navPillTop, addrR, navPillBottom};
        out.siteCardRect = ChromeBox{std::max(out.addressBarRect.left, out.addressBarRect.right - 24.0f),
                                     navPillTop + 2.0f, out.addressBarRect.right - 2.0f, navPillBottom - 2.0f};
        pushHit(HitKind::AddressBar, out.addressBarRect);
        pushHit(HitKind::SiteCardButton, out.siteCardRect);
    } else {
        // 1. Single-row compact leading controls (`Helm` if `navigationLeft`, `ProfileBadge`, `AddressLine`, `SpaceDot`)
        if (prefs.navigationLeft() && !prefs.toolbar()) {
            layoutHelmDoorsAt(leftX, false, doorTop);
            leftX += 4.0f;
        }
        if (out.metrics.profileDoorWidth > 0.0f) {
            out.profileRect = ChromeBox{leftX, doorTop, leftX + doorSz, doorTop + doorSz};
            pushHit(HitKind::ProfileDoor, out.profileRect, 0, "profile");
            leftX += doorSz + 4.0f;
        }
        if (out.metrics.addressLineWidth > 0.0f) {
            out.addressBarRect = ChromeBox{leftX, pillTop, leftX + out.metrics.addressLineWidth, pillBottom};
            out.siteCardRect = ChromeBox{std::max(out.addressBarRect.left, out.addressBarRect.right - 24.0f),
                                         pillTop + 3.0f, out.addressBarRect.right - 2.0f, pillBottom - 3.0f};
            pushHit(HitKind::AddressBar, out.addressBarRect);
            pushHit(HitKind::SiteCardButton, out.siteCardRect);
            leftX += out.metrics.addressLineWidth + design::Metrics::addressAfter;
        }
        if (out.metrics.spaceDotWidth > 0.0f) {
            out.spaceDotRect = ChromeBox{leftX, doorTop, leftX + doorSz, doorTop + doorSz};
            pushHit(HitKind::SpaceDot, out.spaceDotRect, 0, "space-dot");
            leftX += doorSz + 4.0f;
        }

        // 2. Single-row far-end doors laid out leftward from caption-button exclusion boundary
        rightX -= doorSz;
        out.foldDoorRect = ChromeBox{rightX, doorTop, rightX + doorSz, doorTop + doorSz};
        pushHit(HitKind::FoldDoor, out.foldDoorRect, 0, "sidebar-toggle");
        rightX -= 2.0f;
        if (prefs.showsSpaceButtons()) {
            for (size_t i = snap.spaces.size(); i-- > 0;) {
                rightX -= doorSz;
                ChromeBox box{rightX, doorTop, rightX + doorSz, doorTop + doorSz};
                pushHit(HitKind::SpaceButton, box, 0, snap.spaces[i].id);
                out.spaceButtonRects.push_back(box);
                out.spaceItems.push_back(snap.spaces[i]);
                rightX -= 2.0f;
            }
        }
        if (!prefs.hidesBookmarksDoor()) {
            rightX -= doorSz;
            out.bookmarksRect = ChromeBox{rightX, doorTop, rightX + doorSz, doorTop + doorSz};
            pushHit(HitKind::BookmarksDoor, out.bookmarksRect, 0, "bookmarks");
            rightX -= 2.0f;
        }
        if (!prefs.navigationLeft() && !prefs.toolbar()) {
            layoutHelmDoorsAt(rightX, true, doorTop);
        }
        if (!prefs.hidesExtensionsDoor() && !prefs.toolbar()) {
            rightX -= doorSz;
            out.extensionsRect = ChromeBox{rightX, doorTop, rightX + doorSz, doorTop + doorSz};
            pushHit(HitKind::ExtensionsDoor, out.extensionsRect, 0, "extensions");
            rightX -= 2.0f;
        }
        if (snap.showFetchDoor) {
            rightX -= doorSz;
            out.downloadsRect = ChromeBox{rightX, doorTop, rightX + doorSz, doorTop + doorSz};
            pushHit(HitKind::DownloadsDoor, out.downloadsRect, 0, "downloads");
            rightX -= 2.0f;
        }
    }

    // 3. Scrollable Tab Run Viewport (`leftX` .. `rightX - plusReserve`)
    const float plusReserve = plusWidthDip + 8.0f;
    out.scrollViewportRect = ChromeBox{leftX, bandTop, std::max(leftX, rightX - plusReserve), bandTop + bandHeightDip};
    auto pushViewportHit = [&](HitKind kind, const ChromeBox& r, uint64_t tabId = 0, std::string_view itemId = {}) {
        if (r.empty() || out.scrollViewportRect.empty()) {
            return;
        }
        const ChromeBox clipped{std::max(r.left, out.scrollViewportRect.left), r.top,
                                std::min(r.right, out.scrollViewportRect.right), r.bottom};
        if (!clipped.empty()) {
            pushHit(kind, clipped, tabId, itemId);
        }
    };
    float runX = leftX - scrollX_;

    // 3a. Pinned Strip Tabs + PinLine
    for (const auto& pt : snap.pinnedTabs) {
        RenderedTabPill pill;
        pill.tab = pt;
        pill.compact = true;
        pill.rect = ChromeBox{runX, pillTop, runX + design::Metrics::pinWidth, pillBottom};
        pill.iconRect = ChromeBox{pill.rect.midX() - 7.5f, pill.rect.midY() - 7.5f,
                                  pill.rect.midX() + 7.5f, pill.rect.midY() + 7.5f};
        pill.hovered = ((hoveredTarget_.kind == HitKind::PinnedTab || hoveredTarget_.kind == HitKind::PinnedSpeaker) &&
                        hoveredTarget_.tabId == pt.tabId);
        if (pt.playingAudio || pt.muted) {
            pill.speakerRect = ChromeBox{pill.rect.right - 10.0f, pill.rect.bottom - 10.0f,
                                         pill.rect.right + 3.0f, pill.rect.bottom + 3.0f};
        }
        pushViewportHit(HitKind::PinnedTab, pill.rect, pt.tabId, pt.chromeId);
        if (!pill.speakerRect.empty()) {
            pushViewportHit(HitKind::PinnedSpeaker, pill.speakerRect, pt.tabId, pt.chromeId);
        }
        out.pinnedPills.push_back(std::move(pill));
        runX += design::Metrics::pinWidth + design::Metrics::tabGap;
    }

    if (!snap.pinnedTabs.empty() && !snap.looseAndGroupedTabs.empty()) {
        runX += design::Metrics::pinLineSpace - design::Metrics::tabGap;
        out.pinLineRect = ChromeBox{runX, pillTop + 4.0f, runX + 1.0f, pillBottom - 4.0f};
        runX += 1.0f + design::Metrics::pinLineSpace;
    }

    // 3b. Group Headings + Grouped Tabs + Loose Tabs
    std::unordered_map<std::string, std::vector<const SidebarTabItem*>> membersByGroup;
    std::vector<const SidebarTabItem*> looseItems;
    for (const auto& t : snap.looseAndGroupedTabs) {
        if (t.groupId.has_value()) {
            membersByGroup[*t.groupId].push_back(&t);
        } else {
            looseItems.push_back(&t);
        }
    }

    const float room = std::max(0.0f, out.scrollViewportRect.width());
    out.loosePills.reserve(snap.looseAndGroupedTabs.size());
    out.hits.reserve(snap.looseAndGroupedTabs.size() + snap.tabGroups.size() + 24);
    auto emitLoosePill = [&](const SidebarTabItem& t, float& xPos, bool inOpenGroup, bool firstPiece, bool lastPiece,
                             std::optional<int> groupColour) {
        const bool isEditing = (editingTabId_ == t.tabId);
        float w = isEditing ? std::min(340.0f, std::max(out.metrics.tabWidth, room)) : out.metrics.tabWidth;
        w = std::max(design::Metrics::tabMinWidth, w);
        RenderedTabPill pill;
        pill.tab = t;
        pill.editing = isEditing;
        pill.compact = (!isEditing && w < design::Metrics::tabTitled);
        pill.rect = ChromeBox{xPos, pillTop, xPos + w, pillBottom};
        pill.hovered = ((hoveredTarget_.kind == HitKind::TabPill || hoveredTarget_.kind == HitKind::TabCloseButton ||
                         hoveredTarget_.kind == HitKind::TabSpeakerButton) &&
                        hoveredTarget_.tabId == t.tabId);
        pill.pressedGive = (prefs.tabsGive() && pressedTarget_.tabId == t.tabId && givePressRemainingSec_ > 0.0);

        if (pill.compact) {
            pill.iconRect = ChromeBox{pill.rect.midX() - 7.5f, pill.rect.midY() - 7.5f,
                                      pill.rect.midX() + 7.5f, pill.rect.midY() + 7.5f};
            if (pill.hovered && t.active && t.showClose) {
                pill.closeRect = ChromeBox{pill.rect.midX() - 11.0f, pill.rect.midY() - 11.0f,
                                           pill.rect.midX() + 11.0f, pill.rect.midY() + 11.0f};
            }
        } else {
            const float padL = pill.rect.left + design::Metrics::tabLead;
            pill.iconRect = ChromeBox{padL, pill.rect.midY() - 7.5f, padL + design::Metrics::tabMark,
                                      pill.rect.midY() + 7.5f};
            float rightLimit = pill.rect.right - design::Metrics::tabTrail;
            if ((pill.hovered || t.active) && t.showClose) {
                pill.closeRect = ChromeBox{rightLimit - 16.0f, pill.rect.top + 3.0f,
                                           rightLimit, pill.rect.bottom - 3.0f};
                rightLimit -= 18.0f;
            }
            if (t.playingAudio || t.muted) {
                pill.speakerRect = ChromeBox{rightLimit - 16.0f, pill.rect.midY() - 7.5f,
                                             rightLimit, pill.rect.midY() + 7.5f};
                rightLimit -= 18.0f;
            }
            pill.textRect = ChromeBox{pill.iconRect.right + design::Metrics::tabSpacing, pill.rect.top,
                                      std::max(pill.iconRect.right + design::Metrics::tabSpacing, rightLimit),
                                      pill.rect.bottom};
        }

        if (inOpenGroup) {
            out.groupBandPieces.push_back(pill.rect);
            out.groupBandColours.push_back(groupColour);
            out.groupBandFirst.push_back(firstPiece);
            out.groupBandLast.push_back(lastPiece);
        }

        if (pill.rect.right >= out.scrollViewportRect.left - 36.0f &&
            pill.rect.left <= out.scrollViewportRect.right + 36.0f) {
            pushViewportHit(HitKind::TabPill, pill.rect, t.tabId, t.chromeId);
            if (!pill.speakerRect.empty()) {
                pushViewportHit(HitKind::TabSpeakerButton, pill.speakerRect, t.tabId, t.chromeId);
            }
            if (!pill.closeRect.empty()) {
                pushViewportHit(HitKind::TabCloseButton, pill.closeRect, t.tabId, t.chromeId);
            }
        }
        out.loosePills.push_back(std::move(pill));
        xPos += w + design::Metrics::tabGap;
    };

    for (const auto& g : snap.tabGroups) {
        const auto it = membersByGroup.find(g.id);
        const std::vector<const SidebarTabItem*>* members = (it != membersByGroup.end()) ? &it->second : nullptr;
        const bool showCollapsed = g.collapsed;
        const float headW = TabGroupView::measureHorizontalHeadingWidth(dwrite, g, showCollapsed);
        const ChromeBox hRect{runX, pillTop, runX + headW, pillBottom};

        TabGroupView::GroupVisualItem gvi;
        gvi.group = g;
        gvi.headingRect = hRect;
        gvi.isHovered = (hoveredTarget_.kind == HitKind::GroupHeading && hoveredTarget_.itemId == g.id);
        gvi.editingName = (editingGroupId_ == g.id);
        pushViewportHit(HitKind::GroupHeading, hRect, 0, g.id);
        out.groupHeadings.push_back(std::move(gvi));

        const bool hasMembers = (members && !members->empty() && !g.collapsed);
        if (!g.collapsed) {
            out.groupBandPieces.push_back(hRect);
            out.groupBandColours.push_back(g.colour);
            out.groupBandFirst.push_back(true);
            out.groupBandLast.push_back(!hasMembers);
        }
        runX += headW + design::Metrics::tabGap;

        if (members) {
            if (g.collapsed) {
                for (const auto* m : *members) {
                    if (m->active) {
                        emitLoosePill(*m, runX, false, false, false, g.colour);
                    }
                }
            } else {
                for (size_t mi = 0; mi < members->size(); ++mi) {
                    emitLoosePill(*(*members)[mi], runX, true, false, (mi + 1 == members->size()), g.colour);
                }
            }
        }
        if (spacedIds.contains(g.id)) {
            runX += TabGroupView::groupBandAirExtra;
        }
    }

    for (const auto* lt : looseItems) {
        emitLoosePill(*lt, runX, false, false, false, std::nullopt);
    }

    out.totalRunWidth = std::max(0.0f, (runX + scrollX_) - leftX);
    const float maxScroll = std::max(0.0f, out.totalRunWidth - out.scrollViewportRect.width());
    scrollX_ = std::clamp(scrollX_, 0.0f, maxScroll);
    out.scrollOffset = scrollX_;

    // Trailing `+` New Tab button anchored right after visible tabs (clamped inside usable strip width)
    const float maxPlusLeft = std::max(out.scrollViewportRect.left, rightX - plusWidthDip - 2.0f);
    const float plusX = std::clamp(runX + 4.0f, out.scrollViewportRect.left, maxPlusLeft);
    out.plusButtonRect = ChromeBox{plusX, pillTop, plusX + plusWidthDip, pillBottom};
    pushHit(HitKind::NewTabPlus, out.plusButtonRect);

    lastLayout_ = std::move(out);
    return lastLayout_;
}

void TabStripView::render(ID2D1DeviceContext* ctx,
                          IDWriteFactory* dwrite,
                          const core::Preferences& prefs,
                          const TabStripSnapshot& snap,
                          const engine::FaviconStore* favicons,
                          const motion::MotionPolicy& policy,
                          float dpiScale) {
    const float clientW = ctx ? ctx->GetSize().width : static_cast<float>(design::Metrics::defaultWindowWidth);
    const Layout& layout = computeLayout(clientW, prefs, snap, dwrite);
    if (!ctx || !dwrite || !layout.visible) {
        return;
    }

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(ctx->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &brush))) {
        return;
    }

    const bool isDark = snap.isDark;
    const auto& greys = layout.isFrameSurface ? design::Greys::frameGround() : design::Greys::whiteGround();
    const design::RGBA groundCol =
        layout.isFrameSurface ? design::Palette::frame.resolve(isDark) : design::Palette::ground.resolve(isDark);
    const float strokePx = 1.0f / std::max(1.0f, dpiScale);

    // 1. Strip Surface (Row 1 Tab Bar + Row 2 Navigation Toolbar when twoRow) & Hairlines
    if (snap.fullScreen || !prefs.glass()) {
        if (layout.twoRow) {
            brush->SetColor(TabChromeDraw::toColor(design::Palette::frame.resolve(isDark)));
            ctx->FillRectangle(D2D1::RectF(layout.stripRect.left, layout.stripRect.top, layout.stripRect.right,
                                           layout.tabRowHeight),
                               brush.Get());
            brush->SetColor(TabChromeDraw::toColor(design::Palette::ground.resolve(isDark)));
            ctx->FillRectangle(TabChromeDraw::toD2D(layout.navRowRect), brush.Get());
        } else {
            brush->SetColor(TabChromeDraw::toColor(groundCol));
            ctx->FillRectangle(TabChromeDraw::toD2D(layout.stripRect), brush.Get());
        }
    }
    if (!layout.isFrameSurface) {
        brush->SetColor(TabChromeDraw::toColor(design::Palette::hairline.resolve(isDark)));
        if (layout.twoRow) {
            ctx->FillRectangle(D2D1::RectF(layout.stripRect.left, layout.tabRowHeight - strokePx,
                                           layout.stripRect.right, layout.tabRowHeight),
                               brush.Get());
        }
        ctx->FillRectangle(D2D1::RectF(layout.stripRect.left, layout.stripRect.bottom - strokePx,
                                       layout.stripRect.right, layout.stripRect.bottom),
                           brush.Get());
    }

    // 2. Leading + Trailing Doors & Inline AddressLine
    auto drawDoor = [&](const ChromeBox& box, HitKind kind, std::wstring_view glyph, bool active, bool dimmed,
                        std::optional<design::RGBA> tint = std::nullopt, std::string_view itemId = {}) {
        if (box.empty()) return;
        const bool hov = (hoveredTarget_.kind == kind && (itemId.empty() || hoveredTarget_.itemId == itemId));
        TabChromeDraw::drawSymbolDoor(ctx, dwrite, brush.Get(), box, glyph, active, hov, dimmed, tint, isDark,
                                      layout.isFrameSurface);
    };

    if (!layout.logoRect.empty()) {
        TabChromeDraw::drawLogomark(ctx, brush.Get(), layout.logoRect, hoveredTarget_.kind == HitKind::LogoHome, isDark);
    }
    drawDoor(layout.helmBackRect, HitKind::HelmBack, L"‹", false, !snap.canGoBack);
    drawDoor(layout.helmForwardRect, HitKind::HelmForward, L"›", false, !snap.canGoForward);
    drawDoor(layout.helmReloadRect, HitKind::HelmReload, snap.anyLoading ? L"✕" : L"↻", false, false);
    drawDoor(layout.profileRect, HitKind::ProfileDoor, L"👤", false, false, std::nullopt, "profile");
    if (!layout.spaceDotRect.empty()) {
        std::wstring dotGlyph = L"●";
        std::optional<design::RGBA> dotTint;
        for (const auto& sp : snap.spaces) {
            if (sp.active) {
                dotGlyph = sp.glyph;
                if (sp.colourIndex.has_value()) {
                    dotTint = TabChromeDraw::spaceAccentColor(*sp.colourIndex, isDark);
                }
                break;
            }
        }
        drawDoor(layout.spaceDotRect, HitKind::SpaceDot, dotGlyph, true, false, dotTint, "space-dot");
    }

    if (!layout.addressBarRect.empty()) {
        const float addrRadius = layout.twoRow ? 10.0f : 9.0f;
        const auto addrRectD2D = D2D1::RoundedRect(TabChromeDraw::toD2D(layout.addressBarRect), addrRadius, addrRadius);
        brush->SetColor(TabChromeDraw::toColor(greys.hover.resolve(isDark)));
        ctx->FillRoundedRectangle(addrRectD2D, brush.Get());
        if (layout.twoRow) {
            const bool addrHov = (hoveredTarget_.kind == HitKind::AddressBar ||
                                  hoveredTarget_.kind == HitKind::SiteCardButton);
            brush->SetColor(TabChromeDraw::toColor(
                addrHov ? design::Palette::muted.resolve(isDark).withAlpha(0.45f)
                        : design::Palette::hairline.resolve(isDark)));
            ctx->DrawRoundedRectangle(addrRectD2D, brush.Get(), strokePx);
        }
        std::string shown = "Search or enter address";
        bool hasUrl = false;
        for (const auto& t : snap.looseAndGroupedTabs) {
            if (t.active && !t.url.empty()) {
                shown = TabChromeDraw::formatAtRestText(t.url);
                hasUrl = true;
                break;
            }
        }
        if (!hasUrl) {
            for (const auto& t : snap.pinnedTabs) {
                if (t.active && !t.url.empty()) {
                    shown = TabChromeDraw::formatAtRestText(t.url);
                    hasUrl = true;
                    break;
                }
            }
        }
        const ChromeBox textRect{layout.addressBarRect.left + 10.0f, layout.addressBarRect.top,
                                 std::max(layout.addressBarRect.left + 10.0f, layout.siteCardRect.left - 4.0f),
                                 layout.addressBarRect.bottom};
        TabChromeDraw::drawSingleLineText(
            ctx, dwrite, brush.Get(), textkit::utf8ToWide(shown), textRect, 12.0f, false, DWRITE_TEXT_ALIGNMENT_LEADING,
            TabChromeDraw::toColor(hasUrl ? design::Palette::muted.resolve(isDark)
                                          : design::Palette::faint.resolve(isDark)));
        drawDoor(layout.siteCardRect, HitKind::SiteCardButton, L"☰", false, false);
    }

    drawDoor(layout.downloadsRect, HitKind::DownloadsDoor, L"⬇", snap.fetchActive, false, std::nullopt, "downloads");
    drawDoor(layout.extensionsRect, HitKind::ExtensionsDoor, L"🧩", false, false, std::nullopt, "extensions");
    drawDoor(layout.bookmarksRect, HitKind::BookmarksDoor, L"🔖", snap.hasBookmarksBelow, false, std::nullopt,
             "bookmarks");
    drawDoor(layout.foldDoorRect, HitKind::FoldDoor, L"◧", false, false, std::nullopt, "sidebar-toggle");
    for (size_t i = 0; i < layout.spaceButtonRects.size() && i < layout.spaceItems.size(); ++i) {
        std::optional<design::RGBA> tint;
        if (layout.spaceItems[i].colourIndex.has_value()) {
            tint = TabChromeDraw::spaceAccentColor(*layout.spaceItems[i].colourIndex, isDark);
        }
        drawDoor(layout.spaceButtonRects[i], HitKind::SpaceButton, layout.spaceItems[i].glyph,
                 layout.spaceItems[i].active, !layout.spaceItems[i].active, tint, layout.spaceItems[i].id);
    }

    // 3. Clipped Tab Run (GroupBands -> LensMotion -> Pins/PinLine -> GroupHeadings -> Loose Pills)
    if (!layout.scrollViewportRect.empty()) {
        const D2D1_RECT_F runClip = D2D1::RectF(layout.scrollViewportRect.left, layout.scrollViewportRect.top - 3.0f,
                                                layout.scrollViewportRect.right, layout.scrollViewportRect.bottom + 3.0f);
        ctx->PushAxisAlignedClip(runClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        for (size_t i = 0; i < layout.groupBandPieces.size(); ++i) {
            TabGroupView::renderHorizontalBand(ctx, brush.Get(), layout.groupBandPieces[i],
                                               layout.groupBandColours[i], layout.groupBandFirst[i],
                                               layout.groupBandLast[i], isDark, layout.isFrameSurface);
        }

        // LensMotion horizontal slide target
        for (const auto& lp : layout.loosePills) {
            if (lp.tab.active) {
                lens_.aim(lp.rect, lp.tab.chromeId, snap.spaceId, policy);
                break;
            }
        }
        if (lens_.hasTarget()) {
            const ChromeBox lensBox = lens_.currentBox();
            if (!lensBox.empty()) {
                const auto app = TabHighlightAppearance::resolve(prefs.liquidTabs(), isDark, layout.isFrameSurface,
                                                                 true, false, false, false, policy);
                brush->SetColor(TabChromeDraw::toColor(app.fill));
                ctx->FillRoundedRectangle(
                    D2D1::RoundedRect(TabChromeDraw::toD2D(lensBox), app.cornerRadiusDip, app.cornerRadiusDip),
                    brush.Get());
                if (app.useLiquidGlass && !isDark) {
                    brush->SetColor(TabChromeDraw::toColor(app.lightTint));
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(TabChromeDraw::toD2D(lensBox), app.cornerRadiusDip, app.cornerRadiusDip),
                        brush.Get());
                }
                if (app.borderWidthDip > 0.0f) {
                    brush->SetColor(TabChromeDraw::toColor(app.border));
                    ctx->DrawRoundedRectangle(
                        D2D1::RoundedRect(TabChromeDraw::toD2D(lensBox), app.cornerRadiusDip, app.cornerRadiusDip),
                        brush.Get(), app.borderWidthDip);
                }
            }
        }

        for (const auto& pp : layout.pinnedPills) {
            const auto app = TabHighlightAppearance::resolve(prefs.liquidTabs(), isDark, layout.isFrameSurface,
                                                             pp.tab.selected, pp.hovered, pp.tab.active, false, policy);
            if (pp.tab.active || pp.tab.selected || pp.hovered) {
                brush->SetColor(TabChromeDraw::toColor(app.fill));
                ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(pp.rect), 9.0f, 9.0f), brush.Get());
            }
            if (app.borderWidthDip > 0.0f) {
                brush->SetColor(TabChromeDraw::toColor(app.border));
                ctx->DrawRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(pp.rect), 9.0f, 9.0f), brush.Get(),
                                          app.borderWidthDip);
            }
            if (pp.tab.loading) {
                TabChromeDraw::drawLoadingRing(ctx, brush.Get(), pp.iconRect, spinPhaseRad_,
                                               design::Palette::muted.resolve(isDark));
            } else {
                TabChromeDraw::drawFaviconOrMonogram(ctx, dwrite, brush.Get(), bitmapCache_, favicons, pp.iconRect,
                                                     pp.tab.url, pp.tab.monogram, 1.0f, isDark, pp.tab.isPrivate,
                                                     pp.tab.asleep);
            }
            if (pp.tab.unreadCount.has_value()) {
                TabChromeDraw::drawUnreadBadge(ctx, dwrite, brush.Get(), pp.iconRect, *pp.tab.unreadCount, groundCol);
            }
            if (!pp.speakerRect.empty()) {
                TabChromeDraw::drawCornerSpeaker(ctx, brush.Get(), pp.speakerRect, pp.tab.muted, isDark,
                                                 hoveredTarget_.kind == HitKind::PinnedSpeaker &&
                                                     hoveredTarget_.tabId == pp.tab.tabId);
            }
        }

        if (!layout.pinLineRect.empty()) {
            brush->SetColor(TabChromeDraw::toColor(design::Palette::hairline.resolve(isDark)));
            ctx->FillRectangle(TabChromeDraw::toD2D(layout.pinLineRect), brush.Get());
        }

        for (const auto& gh : layout.groupHeadings) {
            TabGroupView::renderHorizontalHeading(ctx, dwrite, brush.Get(), gh, prefs.highContrastText(), isDark,
                                                  layout.isFrameSurface, gh.editingName ? &inlineEditor_ : nullptr);
        }

        for (const auto& lp : layout.loosePills) {
            if (!lp.tab.active && (lp.tab.selected || lp.hovered)) {
                const auto app = TabHighlightAppearance::resolve(prefs.liquidTabs(), isDark, layout.isFrameSurface,
                                                                 lp.tab.selected, lp.hovered, false, false, policy);
                brush->SetColor(TabChromeDraw::toColor(app.fill));
                ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(lp.rect), 9.0f, 9.0f), brush.Get());
                if (app.borderWidthDip > 0.0f) {
                    brush->SetColor(TabChromeDraw::toColor(app.border));
                    ctx->DrawRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(lp.rect), 9.0f, 9.0f), brush.Get(),
                                              app.borderWidthDip);
                }
            }

            if (lp.tab.loading) {
                TabChromeDraw::drawLoadingRing(ctx, brush.Get(), lp.iconRect, spinPhaseRad_,
                                               design::Palette::muted.resolve(isDark));
            } else if (!lp.compact || !lp.hovered || !lp.tab.active) {
                TabChromeDraw::drawFaviconOrMonogram(ctx, dwrite, brush.Get(), bitmapCache_, favicons, lp.iconRect,
                                                     lp.tab.url, lp.tab.monogram, 1.0f, isDark, lp.tab.isPrivate,
                                                     lp.tab.dim);
            }

            if (!lp.compact) {
                if (lp.editing) {
                    inlineEditor_.render(ctx, dwrite, brush.Get(), TabChromeDraw::toD2D(lp.textRect), 12.5f, L"Title",
                                         TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)),
                                         TabChromeDraw::toColor(design::Palette::muted.resolve(isDark)),
                                         TabChromeDraw::toColor(design::Palette::ink.resolve(isDark).withAlpha(0.14f)),
                                         TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)));
                } else {
                    const design::RGBA textCol =
                        lp.tab.active ? design::Palette::ink.resolve(isDark)
                                      : ((lp.hovered || prefs.highContrastText())
                                             ? design::Palette::ink.resolve(isDark).withAlpha(
                                                   prefs.highContrastText() ? 1.0f : 0.7f)
                                             : greys.muted.resolve(isDark));
                    const std::string displayTitle =
                        (lp.tab.active && !lp.hovered && prefs.showsAddress() && !lp.tab.url.empty())
                            ? TabChromeDraw::formatAtRestText(lp.tab.url)
                            : lp.tab.label;
                    TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), textkit::utf8ToWide(displayTitle),
                                                      lp.textRect, 12.5f, false, DWRITE_TEXT_ALIGNMENT_LEADING,
                                                      TabChromeDraw::toColor(textCol));
                }
                if (!lp.speakerRect.empty()) {
                    TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), lp.tab.muted ? L"🔇" : L"🔊",
                                                      lp.speakerRect, 9.5f, false, DWRITE_TEXT_ALIGNMENT_CENTER,
                                                      TabChromeDraw::toColor(design::Palette::muted.resolve(isDark)),
                                                      false);
                }
            }

            if (!lp.closeRect.empty()) {
                const ChromeBox xBox{lp.closeRect.midX() - 7.0f, lp.closeRect.midY() - 7.0f,
                                     lp.closeRect.midX() + 7.0f, lp.closeRect.midY() + 7.0f};
                TabChromeDraw::drawCloseOrPutAwayButton(
                    ctx, brush.Get(), xBox, lp.tab.putAwayOnClose,
                    hoveredTarget_.kind == HitKind::TabCloseButton && hoveredTarget_.tabId == lp.tab.tabId, true,
                    isDark);
            }
        }

        ctx->PopAxisAlignedClip();
    }

    // 4. Trailing `+` New Tab button (always visible in twoRow desktop mode; hover reveal in single-row compact mode)
    if ((layout.twoRow || layout.pointerNearbyStrip) && !layout.plusButtonRect.empty()) {
        drawDoor(layout.plusButtonRect, HitKind::NewTabPlus, L"+", false, false);
    }
}

void TabStripView::notifyTabClosedHoldWidth() noexcept {
    if (lastLayout_.metrics.tabWidth > 0.0f) {
        widthHold_.hold(lastLayout_.metrics.tabWidth);
    }
}

void TabStripView::beginRenameTab(uint64_t tabId, std::string_view initialText) {
    editingTabId_ = tabId;
    editingGroupId_.clear();
    inlineEditor_.setTextUtf8(initialText, true);
    inlineEditor_.setFocused(true);
}

void TabStripView::beginRenameGroup(std::string_view groupId, std::string_view initialName) {
    editingTabId_ = 0;
    editingGroupId_.assign(groupId);
    inlineEditor_.setTextUtf8(initialName, true);
    inlineEditor_.setFocused(true);
}

bool TabStripView::handleKeyDown(HWND hwnd, UINT vk, bool ctrlHeld, bool shiftHeld) {
    if (!isEditing()) {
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
    return inlineEditor_.handleKeyDown(hwnd, vk, ctrlHeld, shiftHeld, 256, changed);
}

bool TabStripView::handleChar(wchar_t ch) {
    if (!isEditing()) {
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
    return inlineEditor_.handleChar(ch, 256);
}

void TabStripView::commitEdit() {
    if (!isEditing()) {
        return;
    }
    const std::string val = inlineEditor_.textUtf8();
    const uint64_t tid = editingTabId_;
    const std::string gid = editingGroupId_;
    cancelEdit();
    if (tid != 0 && callbacks_.onCommitRenameTab) {
        callbacks_.onCommitRenameTab(tid, val);
    } else if (!gid.empty() && callbacks_.onCommitRenameGroup) {
        callbacks_.onCommitRenameGroup(gid, val);
    }
}

void TabStripView::cancelEdit() noexcept {
    editingTabId_ = 0;
    editingGroupId_.clear();
    inlineEditor_.setFocused(false);
}

TabStripView::HitTarget TabStripView::hitTest(float xDip, float yDip) const noexcept {
    for (size_t i = lastLayout_.hits.size(); i-- > 0;) {
        if (lastLayout_.hits[i].rect.contains(xDip, yDip)) {
            return lastLayout_.hits[i];
        }
    }
    return HitTarget{};
}

bool TabStripView::onMouseMove(float xDip, float yDip, bool leftMouseDown) {
    lastHoverX_ = xDip;
    lastHoverY_ = yDip;
    if (leftMouseDown && isStripTabHit(pressedTarget_.kind) && !draggingTab_) {
        if (std::hypot(xDip - dragStartX_, yDip - dragStartY_) >= dragThresholdDip) {
            if (isEditing()) cancelEdit();
            draggingTab_ = true;
            draggedTabId_ = pressedTarget_.tabId;
        }
    }
    const HitTarget hit = hitTest(xDip, yDip);
    const bool changed = (hit.kind != hoveredTarget_.kind || hit.tabId != hoveredTarget_.tabId ||
                          hit.itemId != hoveredTarget_.itemId);
    hoveredTarget_ = hit;
    return changed || draggingTab_;
}

bool TabStripView::onLeftDown(float xDip, float yDip, bool doubleClick, bool shiftHeld, bool ctrlHeld,
                              const core::Preferences& prefs) {
    const HitTarget hit = hitTest(xDip, yDip);
    pressedTarget_ = hit;
    dragStartX_ = xDip;
    dragStartY_ = yDip;

    if (hit.kind == HitKind::TabSpeakerButton || hit.kind == HitKind::PinnedSpeaker) {
        if (callbacks_.onToggleMute) callbacks_.onToggleMute(hit.tabId);
        return true;
    }
    if (hit.kind == HitKind::TabCloseButton) {
        notifyTabClosedHoldWidth();
        if (callbacks_.onCloseTab) callbacks_.onCloseTab(hit.tabId);
        return true;
    }
    if (isStripTabHit(hit.kind)) {
        if (shiftHeld || ctrlHeld) {
            if (callbacks_.onExtendSelection) {
                callbacks_.onExtendSelection(hit.itemId, shiftHeld, ctrlHeld);
            }
            return true;
        }
        bool active = false;
        std::string curLabel;
        for (const auto& lp : lastLayout_.loosePills) {
            if (lp.tab.tabId == hit.tabId) {
                active = lp.tab.active;
                curLabel = lp.tab.url.empty() ? lp.tab.label : lp.tab.url;
                break;
            }
        }
        for (const auto& pp : lastLayout_.pinnedPills) {
            if (pp.tab.tabId == hit.tabId) {
                active = pp.tab.active;
                break;
            }
        }
        if (!active) {
            if (prefs.tabsGive()) {
                givePressRemainingSec_ = SidebarView::giveReleaseSec;
            }
            if (callbacks_.onSelectTab) callbacks_.onSelectTab(hit.tabId);
        }
        return true;
    }

    switch (hit.kind) {
    case HitKind::LogoHome:
        if (callbacks_.onLogoHome) callbacks_.onLogoHome();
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
    case HitKind::GroupHeading:
        if (callbacks_.onToggleGroup) callbacks_.onToggleGroup(hit.itemId);
        return true;
    case HitKind::NewTabPlus:
        if (callbacks_.onNewTab) callbacks_.onNewTab();
        return true;
    case HitKind::ProfileDoor:
        if (callbacks_.onProfileDoor) callbacks_.onProfileDoor();
        return true;
    case HitKind::SpaceDot:
    case HitKind::SpaceButton:
        if (callbacks_.onSwitchSpace) callbacks_.onSwitchSpace(hit.itemId);
        return true;
    case HitKind::BookmarksDoor:
        if (callbacks_.onBookmarksDoor) callbacks_.onBookmarksDoor();
        return true;
    case HitKind::DownloadsDoor:
        if (callbacks_.onDownloadsDoor) callbacks_.onDownloadsDoor();
        return true;
    case HitKind::ExtensionsDoor:
        if (callbacks_.onExtensionsDoor) callbacks_.onExtensionsDoor();
        return true;
    case HitKind::FoldDoor:
        if (callbacks_.onToggleSidebar) callbacks_.onToggleSidebar();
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

bool TabStripView::onLeftUp(float xDip, float yDip) {
    pressedTarget_ = HitTarget{};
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

bool TabStripView::onMiddleClick(float xDip, float yDip) {
    const HitTarget hit = hitTest(xDip, yDip);
    if (isStripTabHit(hit.kind)) {
        notifyTabClosedHoldWidth();
        if (callbacks_.onMiddleClickTab) {
            callbacks_.onMiddleClickTab(hit.tabId);
        }
        return true;
    }
    return false;
}

bool TabStripView::onRightClick(float xDip, float yDip) {
    const HitTarget hit = hitTest(xDip, yDip);
    if (hit.kind != HitKind::None && callbacks_.onContextMenu) {
        callbacks_.onContextMenu(hit, xDip, yDip);
        return true;
    }
    return false;
}

bool TabStripView::onMouseWheel(float xDip, float yDip, int wheelDelta) {
    if (!lastLayout_.scrollViewportRect.contains(xDip, yDip)) {
        return false;
    }
    const float step = (static_cast<float>(wheelDelta) / static_cast<float>(WHEEL_DELTA)) * 48.0f;
    const float maxScroll = std::max(0.0f, lastLayout_.totalRunWidth - lastLayout_.scrollViewportRect.width());
    scrollX_ = std::clamp(scrollX_ - step, 0.0f, maxScroll);
    return true;
}

void TabStripView::clearHover() noexcept {
    hoveredTarget_ = HitTarget{};
    lastHoverX_ = -1.0f;
    lastHoverY_ = -1.0f;
}

void TabStripView::cancelInteractions() noexcept {
    pressedTarget_ = HitTarget{};
    draggingTab_ = false;
    draggedTabId_ = 0;
}

bool TabStripView::tick(double dtSeconds, const motion::MotionPolicy& policy) {
    bool anim = false;
    widthHold_.tick(dtSeconds);
    if (widthHold_.isHeld()) {
        anim = true;
    }
    if (lens_.step(dtSeconds, policy)) {
        anim = true;
    }
    if (readingFill_.step(dtSeconds, policy)) {
        anim = true;
    }
    if (isEditing() && inlineEditor_.tick(dtSeconds, policy.reduced())) {
        anim = true;
    }
    if (givePressRemainingSec_ > 0.0) {
        givePressRemainingSec_ = std::max(0.0, givePressRemainingSec_ - dtSeconds);
        anim = true;
    }
    spinPhaseRad_ += dtSeconds * 7.39;
    if (spinPhaseRad_ > 6.28318530718) {
        spinPhaseRad_ = std::fmod(spinPhaseRad_, 6.28318530718);
    }
    return anim;
}

bool TabStripView::wantsHandCursor(float xDip, float yDip) const noexcept {
    const HitKind k = hitTest(xDip, yDip).kind;
    return k != HitKind::None && k != HitKind::DragStrip && k != HitKind::AddressBar;
}

bool TabStripView::wantsIBeamCursor(float xDip, float yDip) const noexcept {
    const HitTarget hit = hitTest(xDip, yDip);
    if (hit.kind == HitKind::AddressBar) {
        return true;
    }
    if (editingTabId_ != 0 && hit.kind == HitKind::TabPill && hit.tabId == editingTabId_) {
        return true;
    }
    if (!editingGroupId_.empty() && hit.kind == HitKind::GroupHeading && hit.itemId == editingGroupId_) {
        return true;
    }
    return false;
}

} // namespace search::ui
