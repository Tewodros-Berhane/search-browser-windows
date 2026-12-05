#pragma once

#include "core/DesignTokens.hpp"
#include "core/Models.hpp"
#include "core/Preferences.hpp"
#include "core/TabChromeState.hpp"
#include "ui/CaptionButtons.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search::ui {

struct ChromeBox {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;

    constexpr float width() const noexcept { return right > left ? (right - left) : 0.0f; }
    constexpr float height() const noexcept { return bottom > top ? (bottom - top) : 0.0f; }
    constexpr float midX() const noexcept { return (left + right) * 0.5f; }
    constexpr float midY() const noexcept { return (top + bottom) * 0.5f; }
    constexpr bool empty() const noexcept { return right <= left || bottom <= top; }
    constexpr bool contains(float x, float y) const noexcept {
        return !empty() && x >= left && x < right && y >= top && y < bottom;
    }
    constexpr core::ChromeRect toCoreRect() const noexcept {
        return core::ChromeRect{left, top, right, bottom, empty()};
    }
};

struct PinGridCell {
    size_t index = 0;
    ChromeBox rect;
    float cornerRadius = 0.0f;
    float iconSize = 0.0f;
    float ringSize = 0.0f;
    float fontSize = 0.0f;
};

struct PinGridLayout {
    std::vector<int> rowCounts;
    std::vector<PinGridCell> cells;
    float totalHeight = 0.0f;

    static std::vector<int> computeRowCounts(int count, int maxCols);
    static PinGridLayout compute(int count, float gridWidthDip, bool roomy);
};

struct TabStripMetrics {
    float lightsExclusion = 0.0f;
    float rightExclusion = 0.0f;
    float spaceDotWidth = 0.0f;
    float helmWidth = 0.0f;
    float profileDoorWidth = 0.0f;
    float addressLineWidth = 0.0f;
    float farDoorsWidth = 0.0f;
    float roomWidth = 0.0f;
    float tabWidth = 0.0f;
    float tabRowHeight = 0.0f;
    bool twoRow = false;
    bool compactTitle = false;
    bool overflowing = false;

    static float splitItemWidth(float baseWidth, int pages);
    static float groupHeadingWidth(float textWidth, bool numbered);
};

class TabBarWidthHold {
public:
    void hold(float widthDip);
    void release() noexcept;
    void tick(double dtSeconds) noexcept;

    bool isHeld() const noexcept { return active_; }
    float heldWidth() const noexcept { return width_; }
    double remainingSeconds() const noexcept { return remaining_; }

private:
    bool active_ = false;
    float width_ = 0.0f;
    double remaining_ = 0.0;
};

struct ColumnUnit {
    enum class Kind { GroupHeading, KeepLine, Row, Ghost };

    Kind kind = Kind::Row;
    std::string id; // groupId, tab chromeId, or synthetic keep/ghost id
    std::optional<std::string> groupId;
    int splitCount = 1;
    float y = 0.0f;
    float height = 0.0f;
    bool pairedOff = false;
};

class ColumnPlan {
public:
    static ColumnPlan build(const std::vector<core::ChromeTabRef>& looseAndGroupedTabs,
                            const std::vector<models::TabGroup>& groups,
                            float rowHeightDip,
                            bool showKeepLine = false,
                            size_t ghostCount = 0);

    const std::vector<ColumnUnit>& units() const noexcept { return units_; }
    float totalHeight() const noexcept { return totalHeight_; }
    std::optional<ChromeBox> activeRect(std::string_view activeTabChromeId, float rowWidthDip) const noexcept;

    /// Analytical drop frames across ALL units (including offscreen/virtualized rows) for drag targeting.
    void buildDropFrames(float rowWidthDip,
                         std::vector<core::GroupMemberFrame>& outLooseFrames,
                         std::vector<core::GroupFrame>& outGroupFrames) const;

private:
    std::vector<ColumnUnit> units_;
    float totalHeight_ = 0.0f;
};

class ColumnWindow {
public:
    static float windowRoom(float viewportHeightDip) noexcept;
    static float stepForRoom(float roomDip) noexcept;

    /// Returns indices into `plan.units()` visible in the virtualized band plus active-tab neighborhood.
    static std::vector<size_t> visibleIndices(const ColumnPlan& plan,
                                              float viewportHeightDip,
                                              float scrollTopDip,
                                              std::string_view activeTabChromeId,
                                              bool sameSpace = true);
};

struct ChromeShellLayout {
    bool hasSidebar = false;
    bool iconColumn = false;
    bool rightSide = false;
    bool showsTopStrip = false;
    bool doorsUp = false;
    bool foldButtonShown = false;

    CaptionLayout captions;
    ChromeBox captionExclusion;
    ChromeBox topStripFrame;
    ChromeBox sidebarFrame;
    ChromeBox logoFrame;
    ChromeBox sidebarHeaderFrame;
    ChromeBox foldButtonFrame;
    ChromeBox helmFrame;
    ChromeBox sideFootFrame;
    ChromeBox pinGridFrame;
    ChromeBox rowsFrame;
    ChromeBox playerFrame;
    ChromeBox bookmarksBarFrame;
    ChromeBox pageStageFrame;

    int footExtensionSlots = 0;
    float stripHeight = 0.0f;
    float effectiveColumnWidth = 0.0f;
};

/// Pure DIP geometry for Windows chrome regions with Windows caption-button exclusion (`Side.swift`, `TabBar.swift`).
class TabChromeLayout {
public:
    static ChromeShellLayout computeShell(float clientWidthDip,
                                          float clientHeightDip,
                                          const core::Preferences& prefs,
                                          bool fullScreen,
                                          float liveColumnWidthDip,
                                          bool columnVisible,
                                          bool showBookmarksBar,
                                          int spacesCount,
                                          bool hasSeveralProfiles,
                                          bool draggingWidth = false,
                                          bool previousDoorsUp = false);

    static TabStripMetrics computeTopStrip(float clientWidthDip,
                                           const CaptionLayout& captions,
                                           const core::Preferences& prefs,
                                           bool fullScreen,
                                           int unpinnedItemCount,
                                           int pinnedTabCount,
                                           float extraGroupHeaderWidths,
                                           int spacedGroups,
                                           bool hasSeveralProfiles,
                                           float heldTabWidth = 0.0f);
};

} // namespace search::ui
