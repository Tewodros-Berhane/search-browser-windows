#include "ui/TabChromeLayout.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace search::ui {

std::vector<int> PinGridLayout::computeRowCounts(int count, int maxCols) {
    if (count <= 0 || maxCols <= 0) return {};
    const int rows = (count + maxCols - 1) / maxCols;
    const int base = count / rows;
    const int extra = count % rows;
    std::vector<int> out;
    out.reserve(static_cast<size_t>(rows));
    for (int r = 0; r < rows; ++r) {
        out.push_back(base + (r < extra ? 1 : 0)); // Fuller rows first (`Side.swift:1137`).
    }
    return out;
}

PinGridLayout PinGridLayout::compute(int count, float gridWidthDip, bool roomy) {
    PinGridLayout out;
    if (count <= 0 || gridWidthDip <= 0.0f) return out;

    const float square = roomy ? design::Metrics::pinSquareRoomy : design::Metrics::pinSquareCompact;
    const float gap = design::Metrics::pinGridGap;
    const int fits = std::max(1, static_cast<int>(std::floor((gridWidthDip + gap) / (square + gap))));
    const int most = std::clamp(fits, 1, design::Metrics::pinGridMaxCols);

    out.rowCounts = computeRowCounts(count, most);
    if (out.rowCounts.empty()) return out;

    const bool singleRow = (out.rowCounts.size() == 1);
    std::vector<float> cellWidths;
    cellWidths.reserve(out.rowCounts.size());
    for (int rc : out.rowCounts) {
        // Keep 3-slot sizing for 1–2 pins in a single row (`Side.swift:1158`).
        const int slots = singleRow ? std::max(rc, std::min(3, fits)) : rc;
        const float w = std::max(design::Metrics::pinGridMinCell,
                                 (gridWidthDip - static_cast<float>(slots - 1) * gap) / static_cast<float>(slots));
        cellWidths.push_back(w);
    }

    float minW = cellWidths.front();
    for (float w : cellWidths) minW = std::min(minW, w);
    const float cellH = std::min(square, minW);

    size_t idx = 0;
    float y = 0.0f;
    for (size_t r = 0; r < out.rowCounts.size(); ++r) {
        const float cw = cellWidths[r];
        const int cols = out.rowCounts[r];
        const float scale = std::min(cw, cellH);
        float x = 0.0f;
        for (int c = 0; c < cols; ++c) {
            PinGridCell cell;
            cell.index = idx++;
            cell.rect = ChromeBox{x, y, x + cw, y + cellH};
            cell.cornerRadius = scale * (9.0f / 34.0f);
            cell.iconSize = scale * (16.0f / 34.0f);
            cell.ringSize = scale * (11.0f / 34.0f);
            cell.fontSize = scale * (12.0f / 34.0f);
            out.cells.push_back(cell);
            x += cw + gap;
        }
        y += cellH + gap;
    }
    out.totalHeight = (y > gap) ? (y - gap) : 0.0f;
    return out;
}

float TabStripMetrics::splitItemWidth(float baseWidth, int pages) {
    const int more = std::max(0, pages - 1);
    const float lo = 136.0f + 60.0f * static_cast<float>(more);
    const float hi = 210.0f + 90.0f * static_cast<float>(more);
    const float scaled = baseWidth * (1.55f + 0.65f * static_cast<float>(more));
    return std::min(hi, std::max(lo, scaled));
}

float TabStripMetrics::groupHeadingWidth(float textWidth, bool numbered) {
    return textWidth + 20.0f + (numbered ? 23.0f : 0.0f);
}

void TabBarWidthHold::hold(float widthDip) {
    width_ = widthDip;
    remaining_ = design::Metrics::tabWidthHoldSec;
    active_ = true;
}

void TabBarWidthHold::release() noexcept {
    active_ = false;
    remaining_ = 0.0;
}

void TabBarWidthHold::tick(double dtSeconds) noexcept {
    if (!active_ || dtSeconds <= 0.0) return;
    remaining_ -= dtSeconds;
    if (remaining_ <= 0.0) {
        release();
    }
}

ColumnPlan ColumnPlan::build(const std::vector<core::ChromeTabRef>& looseAndGroupedTabs,
                             const std::vector<models::TabGroup>& groups,
                             float rowHeightDip,
                             bool showKeepLine,
                             size_t ghostCount) {
    ColumnPlan plan;
    const float gap = design::Metrics::sideGap;
    float y = 0.0f;

    std::unordered_map<std::string, std::vector<const core::ChromeTabRef*>> grouped;
    std::vector<const core::ChromeTabRef*> loose;
    for (const auto& t : looseAndGroupedTabs) {
        if (t.pin.has_value() || t.pairedOff) continue;
        if (t.groupID) grouped[*t.groupID].push_back(&t);
        else loose.push_back(&t);
    }

    auto appendUnit = [&](ColumnUnit::Kind kind,
                          std::string id,
                          std::optional<std::string> groupId,
                          float h,
                          int splitCount = 1) {
        if (!plan.units_.empty()) y += gap;
        ColumnUnit u;
        u.kind = kind;
        u.id = std::move(id);
        u.groupId = std::move(groupId);
        u.splitCount = splitCount;
        u.y = y;
        u.height = h;
        plan.units_.push_back(std::move(u));
        y += h;
    };

    for (const auto& g : groups) {
        auto it = grouped.find(g.id);
        if (it == grouped.end() || it->second.empty()) continue;
        appendUnit(ColumnUnit::Kind::GroupHeading, g.id, g.id, design::Metrics::groupHeadingHeight);
        if (!g.collapsed) {
            for (const core::ChromeTabRef* t : it->second) {
                const int sc = 1;
                const float rowH = rowHeightDip * static_cast<float>(sc) + (sc > 1 ? 2.0f : 0.0f);
                appendUnit(ColumnUnit::Kind::Row, t->id, g.id, rowH, sc);
            }
        }
    }

    if (showKeepLine) {
        appendUnit(ColumnUnit::Kind::KeepLine, "keep", std::nullopt, design::Metrics::keepLineHeight);
    }

    for (const core::ChromeTabRef* t : loose) {
        appendUnit(ColumnUnit::Kind::Row, t->id, std::nullopt, rowHeightDip, 1);
    }

    for (size_t i = 0; i < ghostCount; ++i) {
        appendUnit(ColumnUnit::Kind::Ghost, "ghost-" + std::to_string(i), std::nullopt, rowHeightDip, 1);
    }

    plan.totalHeight_ = y;
    return plan;
}

std::optional<ChromeBox> ColumnPlan::activeRect(std::string_view activeTabChromeId, float rowWidthDip) const noexcept {
    if (activeTabChromeId.empty()) return std::nullopt;
    for (const auto& u : units_) {
        if (u.kind == ColumnUnit::Kind::Row && u.id == activeTabChromeId) {
            return ChromeBox{0.0f, u.y, rowWidthDip, u.y + u.height};
        }
    }
    return std::nullopt;
}

void ColumnPlan::buildDropFrames(float rowWidthDip,
                                 std::vector<core::GroupMemberFrame>& outLooseFrames,
                                 std::vector<core::GroupFrame>& outGroupFrames) const {
    outLooseFrames.clear();
    outGroupFrames.clear();
    std::unordered_map<std::string, size_t> groupIdxById;

    for (const auto& u : units_) {
        const core::ChromeRect rect{0.0, u.y, rowWidthDip, u.y + u.height, rowWidthDip <= 0.0f || u.height <= 0.0f};
        if (u.kind == ColumnUnit::Kind::GroupHeading) {
            core::GroupFrame gf;
            gf.groupId = u.id;
            gf.headingRect = rect;
            groupIdxById[u.id] = outGroupFrames.size();
            outGroupFrames.push_back(std::move(gf));
        } else if (u.kind == ColumnUnit::Kind::Row) {
            if (u.groupId) {
                if (const auto it = groupIdxById.find(*u.groupId); it != groupIdxById.end()) {
                    outGroupFrames[it->second].members.push_back(core::GroupMemberFrame{u.id, rect});
                }
            } else {
                outLooseFrames.push_back(core::GroupMemberFrame{u.id, rect});
            }
        }
    }
}

float ColumnWindow::windowRoom(float viewportHeightDip) noexcept {
    return (std::isfinite(viewportHeightDip) && viewportHeightDip > 100.0f)
               ? viewportHeightDip
               : design::Metrics::columnWindowFallbackRoom;
}

float ColumnWindow::stepForRoom(float roomDip) noexcept {
    return windowRoom(roomDip) / design::Metrics::columnWindowStepsPerRoom;
}

std::vector<size_t> ColumnWindow::visibleIndices(const ColumnPlan& plan,
                                                 float viewportHeightDip,
                                                 float scrollTopDip,
                                                 std::string_view activeTabChromeId,
                                                 bool sameSpace) {
    const float room = windowRoom(viewportHeightDip);
    const float step = room / design::Metrics::columnWindowStepsPerRoom;
    const int bandAt = static_cast<int>(std::floor(std::max(0.0f, scrollTopDip) / step));

    const float bandMinY = sameSpace ? (static_cast<float>(bandAt) * step - room * 0.5f) : (-room * 0.5f);
    const float bandMaxY = sameSpace ? (static_cast<float>(bandAt) * step + room * 1.5f + step)
                                     : (room * 1.5f + step);

    std::optional<ChromeBox> actRect;
    if (sameSpace && !activeTabChromeId.empty()) {
        actRect = plan.activeRect(activeTabChromeId, 100.0f);
    }

    std::vector<size_t> out;
    const auto& units = plan.units();
    out.reserve(std::min<size_t>(units.size(), 96));
    for (size_t i = 0; i < units.size(); ++i) {
        const float uTop = units[i].y;
        const float uBottom = units[i].y + units[i].height;
        const bool inBand = (uBottom >= bandMinY && uTop <= bandMaxY);
        const bool nearActive = actRect.has_value() &&
                                (uBottom >= actRect->top - room && uTop <= actRect->bottom + room);
        if (inBand || nearActive) {
            out.push_back(i);
        }
    }
    return out;
}

ChromeShellLayout TabChromeLayout::computeShell(float clientWidthDip,
                                                float clientHeightDip,
                                                const core::Preferences& prefs,
                                                bool fullScreen,
                                                float liveColumnWidthDip,
                                                bool columnVisible,
                                                bool showBookmarksBar,
                                                int spacesCount,
                                                bool hasSeveralProfiles,
                                                bool draggingWidth,
                                                bool previousDoorsUp) {
    ChromeShellLayout out;
    out.hasSidebar = prefs.sidebar();
    out.iconColumn = prefs.iconColumn();
    out.rightSide = (prefs.sidePosition() == design::SidebarPosition::Right);
    out.showsTopStrip = !prefs.sidebar();

    const bool showCardFrame = out.hasSidebar && (fullScreen ? prefs.cardsInFullScreen() : prefs.cards());
    const bool twoRowTopStrip = out.showsTopStrip && !fullScreen && !prefs.compactStrip() && prefs.addressLine();
    out.stripHeight =
        fullScreen ? 0.0f
                   : (out.showsTopStrip ? design::Metrics::topStripHeightFor(prefs.compactStrip(), prefs.addressLine())
                                        : design::Metrics::stripNormal);
    const float capBandH = twoRowTopStrip ? design::Metrics::tabRowHeight
                                          : (out.stripHeight > 0.0f ? out.stripHeight : 36.0f);
    out.captions = CaptionButtons::computeLayout(clientWidthDip, capBandH, showCardFrame);
    out.captionExclusion = ChromeBox{
        out.captions.group.left, out.captions.group.top, out.captions.group.right, out.captions.group.bottom};

    const float gap = showCardFrame ? design::Metrics::cardGap : 0.0f;
    const float colW = columnVisible ? std::max(0.0f, liveColumnWidthDip) : 0.0f;
    out.effectiveColumnWidth = colW;

    const float colLeft = out.rightSide ? std::max(0.0f, clientWidthDip - colW) : 0.0f;
    const float colRight = out.rightSide ? clientWidthDip : colW;
    out.sidebarFrame = ChromeBox{colLeft, 0.0f, colRight, clientHeightDip};

    if (out.showsTopStrip) {
        out.topStripFrame = ChromeBox{0.0f, 0.0f, out.captions.minimize.left - design::Metrics::tabGap, capBandH};
    }

    if (out.hasSidebar && colW > 0.0f) {
        const int helmCount = prefs.helmDoors();
        const float helmW = design::Metrics::helmFor(helmCount);
        const float helmDoorsW = design::Metrics::helmDoorsFor(helmCount);
        const bool canFoldByWidth =
            fullScreen || (colW - 20.0f - helmDoorsW - design::Metrics::foldDoorWidth >= 36.0f);
        out.foldButtonShown = prefs.foldButton() && canFoldByWidth;
        const float foldW = out.foldButtonShown ? design::Metrics::foldDoorWidth : 0.0f;

        // Right-aligned sidebar avoids Windows Minimize/Maximize/Close buttons in the top band cleanly;
        // left-aligned sidebar shares the 36 DIP top band so Logo/Fold/Helm align with CaptionButtons (`midY = 18`)
        // and the sidebar body (`bodyTop = 36`) lines up flush with `pageCard` top edge.
        const bool collidesWithCaption = (!fullScreen && out.rightSide && colRight > out.captionExclusion.left);
        const float headerTop = collidesWithCaption ? (out.captionExclusion.bottom + 4.0f) : 5.0f;
        const float headerH = 26.0f;
        out.sidebarHeaderFrame = ChromeBox{colLeft + 10.0f, headerTop, std::max(colLeft + 10.0f, colRight - 10.0f), headerTop + headerH};

        if (!fullScreen && !out.rightSide) {
            constexpr float logoW = 31.0f;
            constexpr float logoH = 14.0f;
            if (out.iconColumn) {
                const float lx = colLeft + std::max(0.0f, (colW - logoW) * 0.5f);
                const float ly = (design::Metrics::stripCompact - logoH) * 0.5f;
                out.logoFrame = ChromeBox{lx, ly, lx + logoW, ly + logoH};
            } else if (colW >= logoW + 20.0f) {
                const float lx = out.sidebarHeaderFrame.left;
                const float ly = headerTop + (headerH - logoH) * 0.5f;
                out.logoFrame = ChromeBox{lx, ly, lx + logoW, ly + logoH};
            }
        }

        const float controlsLeft =
            !out.logoFrame.empty() && !out.iconColumn ? (out.logoFrame.right + 6.0f) : out.sidebarHeaderFrame.left;

        if (out.foldButtonShown) {
            out.foldButtonFrame = ChromeBox{controlsLeft, headerTop,
                                            std::min(out.sidebarHeaderFrame.right, controlsLeft + foldW),
                                            headerTop + headerH};
        }
        if (helmCount > 0 && !out.iconColumn) {
            const float helmMinLeft = out.foldButtonShown ? (out.foldButtonFrame.right + 4.0f) : controlsLeft;
            out.helmFrame = ChromeBox{std::max(helmMinLeft, out.sidebarHeaderFrame.right - helmW),
                                      headerTop, out.sidebarHeaderFrame.right, headerTop + headerH};
        }

        const int keptDoors = (prefs.showsProfileDoor(hasSeveralProfiles) ? 1 : 0) +
                              (prefs.usesSpaces() ? 1 : 0) +
                              (prefs.footPuzzle() ? 1 : 0) +
                              (!prefs.hidesBookmarksDoor() ? 1 : 0) +
                              (prefs.showsSpaceButtons() ? std::max(0, spacesCount) : 0);
        const float keptW = std::max(0.0f, static_cast<float>(keptDoors) * design::Metrics::footButtonPitch - 2.0f);
        const float logoUsedW = (!out.logoFrame.empty() && !out.iconColumn) ? (out.logoFrame.width() + 6.0f) : 0.0f;
        const float beyondHelm = colW - 20.0f - logoUsedW - foldW - helmW;
        const float slack = draggingWidth ? design::Metrics::doorsSlack : 0.0f;
        const bool enoughForDoors = beyondHelm >= (keptW - (previousDoorsUp ? slack : -slack));
        out.doorsUp = prefs.doorsUp() && prefs.sidebar() && !out.iconColumn && enoughForDoors;

        const float freeForExt = (out.doorsUp ? colW : (colW - 20.0f)) + 2.0f -
                                 static_cast<float>(keptDoors) * design::Metrics::footButtonPitch;
        out.footExtensionSlots = out.iconColumn
                                     ? 0
                                     : std::max(0, static_cast<int>(std::floor(freeForExt / design::Metrics::footButtonPitch)));

        const float footH = out.iconColumn
                                ? std::max(design::Metrics::footBoxHeight,
                                           static_cast<float>(keptDoors) * 26.0f +
                                               static_cast<float>(std::max(0, keptDoors - 1)) * 2.0f)
                                : design::Metrics::footBoxHeight;
        if (out.doorsUp) {
            const float footStartLeft = out.foldButtonShown ? (out.foldButtonFrame.right + 4.0f) : controlsLeft;
            out.sideFootFrame = ChromeBox{footStartLeft, headerTop,
                                          std::max(footStartLeft, out.helmFrame.left - 4.0f),
                                          headerTop + headerH};
        } else {
            out.sideFootFrame = ChromeBox{colLeft + 10.0f, std::max(headerTop + headerH, clientHeightDip - footH - 8.0f),
                                          std::max(colLeft + 10.0f, colRight - 10.0f), clientHeightDip - 8.0f};
        }

        const bool headerHasVisibleControls =
            !out.logoFrame.empty() || out.foldButtonShown || out.doorsUp ||
            (helmCount > 0 && !out.iconColumn && !prefs.toolbar());
        const float bodyTop = (!fullScreen && !collidesWithCaption)
                                  ? design::Metrics::stripCompact
                                  : (headerHasVisibleControls ? (headerTop + headerH + 6.0f) : headerTop);
        const float bodyBottom = out.doorsUp ? (clientHeightDip - 8.0f) : (out.sideFootFrame.top - 6.0f);
        const float bodyH = std::max(0.0f, bodyBottom - bodyTop);
        const float playerH = (prefs.showsPlayer() && !out.iconColumn) ? 40.0f : 0.0f;
        const float pinH = std::min(bodyH * 0.4f, 160.0f);
        out.pinGridFrame = ChromeBox{colLeft + 10.0f, bodyTop, std::max(colLeft + 10.0f, colRight - 10.0f), bodyTop + pinH};
        out.playerFrame = ChromeBox{colLeft + 8.0f, std::max(bodyTop, bodyBottom - playerH),
                                    std::max(colLeft + 8.0f, colRight - 8.0f), bodyBottom};
        out.rowsFrame = ChromeBox{colLeft + 6.0f, out.pinGridFrame.bottom + 4.0f,
                                  std::max(colLeft + 6.0f, colRight - 6.0f),
                                  std::max(out.pinGridFrame.bottom + 4.0f, out.playerFrame.top - 4.0f)};
    }

    const float barH = (showBookmarksBar && !fullScreen) ? design::Metrics::tabBarBandHeight : 0.0f;
    const float pageLeft = (out.rightSide ? 0.0f : colW) + gap;
    const float pageRight = clientWidthDip - (out.rightSide ? colW : 0.0f) - gap;
    if (barH > 0.0f) {
        out.bookmarksBarFrame = ChromeBox{pageLeft, out.stripHeight, std::max(pageLeft, pageRight), out.stripHeight + barH};
    }
    const float pageTop = out.stripHeight + barH;
    out.pageStageFrame = ChromeBox{pageLeft, pageTop, std::max(pageLeft + 1.0f, pageRight),
                                   std::max(pageTop + 1.0f, clientHeightDip - gap)};
    return out;
}

TabStripMetrics TabChromeLayout::computeTopStrip(float clientWidthDip,
                                                 const CaptionLayout& captions,
                                                 const core::Preferences& prefs,
                                                 bool fullScreen,
                                                 int unpinnedItemCount,
                                                 int pinnedTabCount,
                                                 float extraGroupHeaderWidths,
                                                 int spacedGroups,
                                                 bool hasSeveralProfiles,
                                                 float heldTabWidth) {
    TabStripMetrics m;
    m.twoRow = !fullScreen && !prefs.compactStrip() && prefs.addressLine();
    m.tabRowHeight = m.twoRow ? design::Metrics::tabRowHeight
                              : design::Metrics::stripFor(prefs.compactStrip(), false);
    // Left window margin in Windows (including leading Search Logomark) + right caption-button exclusion cleanly.
    const float logoReserve = fullScreen ? 0.0f : (31.0f + 8.0f);
    m.lightsExclusion = 12.0f + logoReserve;
    m.rightExclusion = fullScreen ? 12.0f : std::max(12.0f, clientWidthDip - captions.minimize.left + 8.0f);

    const bool showDot = prefs.usesSpaces() && !prefs.showsSpaceButtons();
    m.spaceDotWidth = showDot ? (design::Metrics::spaceDotWidth + design::Metrics::tabGap) : 0.0f;

    const int doors = prefs.helmDoors();
    const bool navLeft = prefs.navigationLeft() && doors > 0;
    m.helmWidth = design::Metrics::helmFor(doors);
    float trailingDoors = 28.0f + (!prefs.hidesBookmarksDoor() ? 28.0f : 0.0f) +
                          ((!prefs.hidesExtensionsDoor() && !prefs.toolbar()) ? 28.0f : 0.0f);
    if (navLeft || m.twoRow) {
        m.farDoorsWidth = m.twoRow ? 0.0f : trailingDoors;
    } else {
        m.farDoorsWidth = trailingDoors + ((doors > 0) ? design::Metrics::helmDoorsFor(doors) : 0.0f);
    }
    if (prefs.showsProfileDoor(hasSeveralProfiles)) {
        m.profileDoorWidth = design::Metrics::profileDoorWidth + design::Metrics::tabGap;
    }
    if (prefs.addressLine()) {
        m.addressLineWidth = (prefs.addressWidth() == design::AddressWidth::Medium)
                                 ? design::Metrics::addressWidthMedium
                                 : design::Metrics::addressWidthSmall;
    }

    const float leading = m.twoRow
                              ? 0.0f
                              : ((navLeft ? (m.helmWidth - 8.0f + design::Metrics::tabGap) : 0.0f) +
                                 m.profileDoorWidth +
                                 (m.addressLineWidth > 0.0f ? (m.addressLineWidth + design::Metrics::addressAfter) : 0.0f));
    const float dotReserve = m.twoRow ? 0.0f : m.spaceDotWidth;
    m.roomWidth = std::max(0.0f,
                           clientWidthDip - m.lightsExclusion - m.rightExclusion - dotReserve - leading -
                               12.0f - design::Metrics::plusWidth - design::Metrics::tabRowHold - m.farDoorsWidth -
                               3.0f * design::Metrics::tabGap);

    const int nPins = std::max(0, pinnedTabCount);
    const int nUnpinned = std::max(1, unpinnedItemCount);
    const float pinSpent = (nPins > 0)
                               ? (static_cast<float>(nPins) * design::Metrics::pinWidth +
                                  static_cast<float>(nPins - 1) * design::Metrics::tabGap +
                                  design::Metrics::pinLineSpace)
                               : 0.0f;
    const float groupAir = static_cast<float>(std::max(0, spacedGroups)) * design::Metrics::groupBandAirSpace;
    const float spent = pinSpent + extraGroupHeaderWidths + groupAir +
                        static_cast<float>(nUnpinned - 1) * design::Metrics::tabGap;
    const float rawWidth = (m.roomWidth - spent) / static_cast<float>(nUnpinned);
    float w = std::clamp(rawWidth, design::Metrics::tabMinWidth, design::Metrics::tabWidth);
    if (heldTabWidth > 0.0f) {
        w = std::min(heldTabWidth, std::max(design::Metrics::tabMinWidth, w));
    }
    m.tabWidth = w;
    m.compactTitle = (w - design::Metrics::tabFixed) < design::Metrics::tabTitleRoom;
    const float totalContent = spent + static_cast<float>(nUnpinned) * w;
    m.overflowing = totalContent > (m.roomWidth + 0.5f);
    return m;
}

} // namespace search::ui
