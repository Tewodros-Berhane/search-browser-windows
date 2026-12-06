#pragma once

#include "core/DesignTokens.hpp"
#include "core/Models.hpp"
#include "core/Preferences.hpp"
#include "engine/FaviconStore.hpp"
#include "engine/TabChromeController.hpp"
#include "engine/TabManager.hpp"
#include "ui/CaptionButtons.hpp"
#include "ui/SidebarView.hpp"
#include "ui/TabChromeLayout.hpp"
#include "ui/TabGroupView.hpp"
#include "ui/TabHighlight.hpp"
#include "ui/TextFieldKit.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace search::ui {

struct TabStripSnapshot {
    std::string spaceId;
    bool fullScreen = false;
    bool isDark = false;
    bool hasBookmarksBelow = false;
    bool hasSeveralProfiles = false;
    bool canGoBack = false;
    bool canGoForward = false;
    bool anyLoading = false;
    bool showFetchDoor = false;
    bool fetchActive = false;
    bool modifierCtrlHeld = false;

    std::vector<SidebarSpaceItem> spaces;
    std::vector<SidebarTabItem> pinnedTabs;
    std::vector<models::TabGroup> tabGroups;
    std::vector<SidebarTabItem> looseAndGroupedTabs;
    std::unordered_map<std::string, int> groupShortcutNumbers;
};

/// Non-owning Direct2D/DirectWrite horizontal top tab strip (`TabBar.swift` parity).
class TabStripView {
public:
    static constexpr float bandHeightDip = design::Metrics::tabBarBandHeight; // 30
    static constexpr float pillHeightDip = 28.0f;
    static constexpr float plusWidthDip = design::Metrics::plusWidth;       // 30
    static constexpr float dragThresholdDip = 4.0f;

    enum class HitKind {
        None,
        LogoHome,
        HelmBack,
        HelmForward,
        HelmReload,
        ProfileDoor,
        AddressBar,
        SiteCardButton,
        SpaceDot,
        PinnedTab,
        PinnedSpeaker,
        GroupHeading,
        TabPill,
        TabCloseButton,
        TabSpeakerButton,
        NewTabPlus,
        DownloadsDoor,
        ExtensionsDoor,
        BookmarksDoor,
        SpaceButton,
        FoldDoor,
        DragStrip,
    };

    struct HitTarget {
        HitKind kind = HitKind::None;
        ChromeBox rect;
        uint64_t tabId = 0;
        std::string itemId;
    };

    struct RenderedTabPill {
        SidebarTabItem tab;
        ChromeBox rect;
        ChromeBox iconRect;
        ChromeBox textRect;
        ChromeBox speakerRect;
        ChromeBox closeRect;
        bool compact = false;
        bool hovered = false;
        bool pressedGive = false;
        bool editing = false;
    };

    struct Layout {
        bool visible = false;
        bool isDark = false;
        bool isFrameSurface = false;
        bool twoRow = false;
        float stripHeight = 0.0f;
        float tabRowHeight = 0.0f;
        CaptionLayout captions;
        TabStripMetrics metrics;
        bool pointerNearbyStrip = false;
        float totalRunWidth = 0.0f;
        float scrollOffset = 0.0f;

        ChromeBox stripRect;
        ChromeBox navRowRect;
        ChromeBox scrollViewportRect;
        ChromeBox logoRect;
        ChromeBox helmBackRect;
        ChromeBox helmForwardRect;
        ChromeBox helmReloadRect;
        ChromeBox profileRect;
        ChromeBox addressBarRect;
        ChromeBox siteCardRect;
        ChromeBox spaceDotRect;
        ChromeBox pinLineRect;
        ChromeBox plusButtonRect;
        ChromeBox downloadsRect;
        ChromeBox extensionsRect;
        ChromeBox bookmarksRect;
        ChromeBox foldDoorRect;
        std::optional<ChromeBox> dropIndicatorLine;
        std::vector<ChromeBox> spaceButtonRects;
        std::vector<SidebarSpaceItem> spaceItems;

        std::vector<RenderedTabPill> pinnedPills;
        std::vector<ChromeBox> groupBandPieces;
        std::vector<std::optional<int>> groupBandColours;
        std::vector<bool> groupBandFirst;
        std::vector<bool> groupBandLast;
        std::vector<TabGroupView::GroupVisualItem> groupHeadings;
        std::vector<RenderedTabPill> loosePills;
        std::vector<HitTarget> hits; // Paint order; reverse for top-most nested hit
        std::vector<core::GroupMemberFrame> looseDropFrames;
        std::vector<core::GroupFrame> groupDropFrames;
    };

    struct Callbacks {
        std::function<void(uint64_t tabId)> onSelectTab;
        std::function<void(uint64_t tabId)> onCloseTab;
        std::function<void(uint64_t tabId)> onMiddleClickTab;
        std::function<void(uint64_t tabId)> onToggleMute;
        std::function<void(std::string_view chromeId, bool shiftHeld, bool ctrlHeld)> onExtendSelection;
        std::function<void(uint64_t tabId, std::string_view newTitle)> onCommitRenameTab;
        std::function<void(std::string_view groupId)> onToggleGroup;
        std::function<void(std::string_view groupId, std::string_view newName)> onCommitRenameGroup;
        std::function<void()> onNewTab;
        std::function<void()> onOpenAddressBar;
        std::function<void()> onOpenSiteCard;
        std::function<void()> onBack;
        std::function<void()> onForward;
        std::function<void()> onReload;
        std::function<void()> onLogoHome;
        std::function<void(std::string_view spaceId)> onSwitchSpace;
        std::function<void()> onBookmarksDoor;
        std::function<void()> onDownloadsDoor;
        std::function<void()> onExtensionsDoor;
        std::function<void()> onProfileDoor;
        std::function<void()> onToggleSidebar;
        std::function<void(const HitTarget& target, float xDip, float yDip)> onContextMenu;
        std::function<void(uint64_t draggedTabId, float xDip, float yDip)> onTabDropped;
    };

    TabStripView() = default;

    void setCallbacks(Callbacks cb);

    static TabStripSnapshot buildSnapshot(const engine::TabManager& tabManager,
                                          const engine::TabChromeController& chrome,
                                          const core::Preferences& prefs,
                                          const std::vector<SidebarSpaceItem>& spaces,
                                          bool fullScreen,
                                          bool isDark,
                                          bool hasBookmarksBelow,
                                          bool hasSeveralProfiles,
                                          bool modifierCtrlHeld);

    const Layout& computeLayout(float clientWidthDip,
                                const core::Preferences& prefs,
                                const TabStripSnapshot& snap,
                                IDWriteFactory* dwrite = nullptr);

    void render(ID2D1DeviceContext* ctx,
                IDWriteFactory* dwrite,
                const core::Preferences& prefs,
                const TabStripSnapshot& snap,
                const engine::FaviconStore* favicons,
                const motion::MotionPolicy& policy,
                float dpiScale = 1.0f);

    /// Engages the 0.50s width hold so successive close clicks remain under the cursor (`TabBarWidthHold`).
    void notifyTabClosedHoldWidth() noexcept;

    void beginRenameTab(uint64_t tabId, std::string_view initialText);
    void beginRenameGroup(std::string_view groupId, std::string_view initialName);
    bool isEditing() const noexcept { return editingTabId_ != 0 || !editingGroupId_.empty(); }
    bool handleKeyDown(HWND hwnd, UINT vk, bool ctrlHeld, bool shiftHeld);
    bool handleChar(wchar_t ch);
    void commitEdit();
    void cancelEdit() noexcept;

    HitTarget hitTest(float xDip, float yDip) const noexcept;
    bool onMouseMove(float xDip, float yDip, bool leftMouseDown = false);
    bool onLeftDown(float xDip, float yDip, bool doubleClick, bool shiftHeld, bool ctrlHeld,
                    const core::Preferences& prefs);
    bool onLeftUp(float xDip, float yDip);
    bool onMiddleClick(float xDip, float yDip);
    bool onRightClick(float xDip, float yDip);
    bool onMouseWheel(float xDip, float yDip, int wheelDelta);
    void clearHover() noexcept;
    void cancelInteractions() noexcept;
    bool isDragging() const noexcept { return draggingTab_; }
    bool tick(double dtSeconds, const motion::MotionPolicy& policy);

    bool wantsHandCursor(float xDip, float yDip) const noexcept;
    bool wantsIBeamCursor(float xDip, float yDip) const noexcept;

    TabBarWidthHold& widthHold() noexcept { return widthHold_; }
    const TabBarWidthHold& widthHold() const noexcept { return widthHold_; }
    LensMotion& lens() noexcept { return lens_; }
    const LensMotion& lens() const noexcept { return lens_; }
    const Layout& lastLayout() const noexcept { return lastLayout_; }
    float scrollX() const noexcept { return scrollX_; }

private:
    Callbacks callbacks_;
    Layout lastLayout_;
    TabBarWidthHold widthHold_;
    LensMotion lens_;
    ReadingFillState readingFill_;
    ChromeBitmapCache bitmapCache_;
    InlineTextField inlineEditor_;

    uint64_t editingTabId_ = 0;
    std::string editingGroupId_;

    float scrollX_ = 0.0f;
    uint64_t lastActiveTabId_ = 0;
    float lastHoverX_ = -1.0f;
    float lastHoverY_ = -1.0f;
    HitTarget hoveredTarget_;
    HitTarget pressedTarget_;
    bool draggingTab_ = false;
    uint64_t draggedTabId_ = 0;
    float dragStartX_ = 0.0f;
    float dragStartY_ = 0.0f;
    double givePressRemainingSec_ = 0.0;
    double spinPhaseRad_ = 0.0;
};

} // namespace search::ui
