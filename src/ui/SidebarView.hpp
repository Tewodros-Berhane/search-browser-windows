#pragma once

#include "core/Models.hpp"
#include "core/PinFolders.hpp"
#include "core/PinTree.hpp"
#include "core/Preferences.hpp"
#include "engine/FaviconStore.hpp"
#include "engine/LiveFolders.hpp"
#include "engine/TabChromeController.hpp"
#include "engine/TabManager.hpp"
#include "ui/SidebarFold.hpp"
#include "ui/TabChromeLayout.hpp"
#include "ui/TabGroupView.hpp"
#include "ui/TabHighlight.hpp"
#include "ui/TextFieldKit.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace search::ui {

struct SidebarSpaceItem {
    std::string id;
    std::string name;
    std::wstring glyph = L"●";
    std::optional<int> colourIndex;
    bool active = false;
};

struct SidebarTabItem {
    uint64_t tabId = 0;
    std::string chromeId;
    std::string url;
    std::string pinHomeUrl;
    std::string title;
    std::string label;
    std::string pinLetter;
    std::string monogram;
    std::optional<std::string> unreadCount;
    std::optional<std::string> pinFolderId;
    std::optional<std::string> groupId;
    std::optional<int> shortcutNumber;

    bool active = false;
    bool selected = false;
    bool pinned = false;
    bool listed = false;
    bool wandered = false;
    bool asleep = false;
    bool putAway = false;
    bool dim = false;
    bool loading = false;
    bool muted = false;
    bool playingAudio = false;
    bool isPrivate = false;
    bool openerScript = false;
    bool recording = false;
    bool blockedPopups = false;
    bool translateNotice = false;
    bool peeked = false;
    bool showClose = true;
    bool putAwayOnClose = false;
    double readingProgress = 0.0;
};

struct SidebarFolderEntry {
    models::PinFolder folder;
    int depth = 0;
    bool isLive = false;
    bool liveFailed = false;
    std::string feedHost;
};

struct SidebarFeedRow {
    std::string folderId;
    models::FeedItem item;
    int depth = 0;
};

struct SidebarSnapshot {
    std::string spaceId;
    bool sameSpace = true;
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
    int pinnedExtensionCount = 0;

    std::vector<SidebarSpaceItem> spaces;
    std::vector<SidebarTabItem> squarePins;
    std::vector<SidebarFolderEntry> folders;
    std::vector<SidebarTabItem> listedPins;
    std::vector<SidebarFeedRow> feedItems;
    std::vector<models::TabGroup> tabGroups;
    std::vector<SidebarTabItem> looseAndGroupedTabs;
    std::unordered_map<std::string, int> groupShortcutNumbers;
    size_t ghostCount = 0;
    float playerHeightDip = -1.0f; // `< 0` keeps shell reserve; `>= 0` sets dynamic player height.
};

/// Non-owning Direct2D/DirectWrite renderer and interactive state controller for Vertical Sidebar & Icons-Only Strip.
class SidebarView {
public:
    static constexpr double iconCloseDwellSec = 0.50; // SideIcons.crossDwell parity
    static constexpr double giveReleaseSec = 0.14;
    static constexpr float dragThresholdDip = 4.0f;

    enum class HitKind {
        None,
        LogoHome,
        FoldDoor,
        HelmBack,
        HelmForward,
        HelmReload,
        AddressBar,
        SiteCardButton,
        PinSquare,
        PinSquareSpeaker,
        PinFolderHeading,
        FeedItem,
        ListedPinRow,
        PinReturnHome,
        KeepLineClear,
        GroupHeading,
        LooseRow,
        RowCloseButton,
        RowSpeakerButton,
        IconTile,
        IconTileClose,
        IconTileSpeaker,
        NewTabRow,
        FootProfile,
        FootSpaceDot,
        FootSpaceButton,
        FootBookmarks,
        FootDownloads,
        FootExtensions,
        ResizeEdge,
        DragStrip,
    };

    struct HitTarget {
        HitKind kind = HitKind::None;
        ChromeBox rect;
        uint64_t tabId = 0;
        std::string itemId; // chromeId, folderId, groupId, spaceId, or feed url
        size_t index = 0;
    };

    struct RenderedRow {
        SidebarTabItem tab;
        ChromeBox rect;
        ChromeBox iconRect;
        ChromeBox closeRect;
        ChromeBox speakerRect;
        ChromeBox returnHomeRect;
        ChromeBox textRect;
        int depth = 0;
        bool isListedPin = false;
        bool isIconTile = false;
        bool hovered = false;
        bool pressedGive = false;
    };

    struct RenderedFolder {
        SidebarFolderEntry entry;
        ChromeBox rect;
        ChromeBox chevronRect;
        ChromeBox textRect;
        bool hovered = false;
        bool isDropTarget = false;
        bool editing = false;
    };

    struct RenderedFeedRow {
        SidebarFeedRow row;
        ChromeBox rect;
        bool hovered = false;
    };

    struct RenderedPinSquare {
        SidebarTabItem tab;
        ChromeBox rect;
        ChromeBox iconRect;
        ChromeBox speakerRect;
        bool hovered = false;
        bool hoveredSpeaker = false;
        bool editingLetter = false;
    };

    struct RenderedFootButton {
        HitKind kind = HitKind::None;
        std::string id;
        std::wstring glyph;
        std::optional<design::RGBA> tint;
        ChromeBox rect;
        bool active = false;
        bool dimmed = false;
        bool hovered = false;
    };

    struct Layout {
        ChromeShellLayout shell;
        bool isFrameSurface = false;
        bool isDark = false;
        bool showsKeepLine = false;
        bool suppressesBookmarksBottomRule = false;
        float scrollContentHeight = 0.0f;
        float scrollOffset = 0.0f;
        float visibleScrollBottom = 0.0f;
        std::optional<ChromeBox> activeRowRect;
        std::optional<ChromeBox> folderDropIndicatorLine;
        std::optional<ChromeBox> tabDropIndicatorLine;
        std::optional<ChromeBox> edgeGripRect;
        bool edgeGripLit = false;

        ChromeBox logoRect;
        ChromeBox helmBackRect;
        ChromeBox helmForwardRect;
        ChromeBox helmReloadRect;
        ChromeBox addressBarRect;
        ChromeBox siteCardRect;
        ChromeBox dragStripRect;
        ChromeBox resizeEdgeRect;
        ChromeBox dropZoneRect;

        std::vector<RenderedPinSquare> pinSquares;
        std::vector<RenderedRow> iconPinTiles;
        std::vector<RenderedFolder> folderHeadings;
        std::vector<RenderedFeedRow> feedRows;
        std::vector<TabGroupView::GroupVisualItem> groupHeadings;
        std::vector<ChromeBox> groupBandRects;
        std::vector<std::optional<int>> groupBandColours;
        std::vector<ChromeBox> iconGroupBrackets;
        std::vector<bool> iconGroupBracketsCollapsed;
        TabGroupView::KeepLineLayout keepLine;
        std::vector<RenderedRow> rows;
        ChromeBox newTabRowRect;
        bool newTabRowHovered = false;
        std::vector<RenderedFootButton> footButtons;
        std::vector<HitTarget> hits; // Paint order; inspect in reverse for nested hit priority

        std::vector<core::GroupMemberFrame> looseDropFrames;
        std::vector<core::GroupFrame> groupDropFrames;
    };

    struct Callbacks {
        std::function<void(uint64_t tabId)> onSelectTab;
        std::function<void(uint64_t tabId)> onCloseTab;
        std::function<void(uint64_t tabId)> onMiddleClickTab;
        std::function<void(uint64_t tabId)> onToggleMute;
        std::function<void(std::string_view chromeId, bool shiftHeld, bool ctrlHeld)> onExtendSelection;
        std::function<void(uint64_t tabId)> onReturnPinHome;
        std::function<void(uint64_t tabId, std::string_view newTitle)> onCommitRenameTab;
        std::function<void(uint64_t tabId, std::string_view newLetter)> onCommitPinLetter;
        std::function<void(uint64_t tabId)> onRequestModalPinOrTabEdit;
        std::function<void(std::string_view folderId)> onToggleFolder;
        std::function<void(std::string_view folderId, std::string_view newName)> onCommitRenameFolder;
        std::function<void(std::string_view folderId, std::string_view url)> onOpenFeedItem;
        std::function<void(std::string_view groupId)> onToggleGroup;
        std::function<void(std::string_view groupId, std::string_view newName)> onCommitRenameGroup;
        std::function<void()> onClearTabs;
        std::function<void()> onNewTab;
        std::function<void()> onOpenAddressBar;
        std::function<void()> onOpenSiteCard;
        std::function<void()> onBack;
        std::function<void()> onForward;
        std::function<void()> onReload;
        std::function<void()> onLogoHome;
        std::function<void()> onToggleFold;
        std::function<void(std::string_view spaceId)> onSwitchSpace;
        std::function<void()> onBookmarksDoor;
        std::function<void()> onDownloadsDoor;
        std::function<void()> onExtensionsDoor;
        std::function<void()> onProfileDoor;
        std::function<void(const HitTarget& target, float xDip, float yDip)> onContextMenu;
        std::function<void()> onWidthChanged;
        std::function<void(uint64_t draggedTabId, float xDip, float yDip)> onTabDropped;
    };

    SidebarView() = default;

    void setCallbacks(Callbacks cb);

    static SidebarTabItem buildTabItem(const engine::Tab& tab,
                                       const engine::TabChromeController& chrome,
                                       const core::Preferences& prefs,
                                       uint64_t activeTabId,
                                       const std::unordered_map<std::string, int>& shortcutMap);

    static SidebarSnapshot buildSnapshot(const engine::TabManager& tabManager,
                                         const engine::TabChromeController& chrome,
                                         const core::Preferences& prefs,
                                         const core::PinFolders& pinFolders,
                                         const engine::LiveFolders* liveFolders,
                                         const std::vector<SidebarSpaceItem>& spaces,
                                         bool fullScreen,
                                         bool isDark,
                                         bool hasBookmarksBelow,
                                         bool hasSeveralProfiles,
                                         bool modifierCtrlHeld);

    const Layout& computeLayout(float clientWidthDip,
                                float clientHeightDip,
                                const core::Preferences& prefs,
                                const SidebarSnapshot& snap,
                                IDWriteFactory* dwrite = nullptr);

    void render(ID2D1DeviceContext* ctx,
                IDWriteFactory* dwrite,
                const core::Preferences& prefs,
                const SidebarSnapshot& snap,
                const engine::FaviconStore* favicons,
                const motion::MotionPolicy& policy,
                float dpiScale = 1.0f);

    // Inline editing (Tab title, Pin letter, PinFolder name, TabGroup name)
    void beginRenameTab(uint64_t tabId, std::string_view initialText);
    void beginEditPinLetter(uint64_t tabId, std::string_view initialLetter);
    void beginRenameFolder(std::string_view folderId, std::string_view initialName);
    void beginRenameGroup(std::string_view groupId, std::string_view initialName);
    bool isEditing() const noexcept { return editKind_ != EditKind::None; }
    bool handleKeyDown(HWND hwnd, UINT vk, bool ctrlHeld, bool shiftHeld);
    bool handleChar(wchar_t ch);
    void commitEdit();
    void cancelEdit() noexcept;

    // Input & Lifecycle
    HitTarget hitTest(float xDip, float yDip) const noexcept;
    bool onMouseMove(float xDip, float yDip, const core::Preferences& prefs, const motion::MotionPolicy& policy,
                     bool leftMouseDown = false, bool insideWindow = true,
                     float windowW = 0.0f, float windowH = 0.0f, bool keepPeekOpen = false);
    bool onLeftDown(float xDip, float yDip, bool doubleClick, bool shiftHeld, bool ctrlHeld,
                    core::Preferences& prefs);
    bool onLeftUp(float xDip, float yDip, core::Preferences& prefs);
    bool onMiddleClick(float xDip, float yDip);
    bool onRightClick(float xDip, float yDip);
    bool onMouseWheel(float xDip, float yDip, int wheelDelta);
    void clearHover() noexcept;
    void cancelInteractions(core::Preferences& prefs);

    bool tick(double dtSeconds, const core::Preferences& prefs, const motion::MotionPolicy& policy);

    bool wantsHandCursor(float xDip, float yDip) const noexcept;
    bool wantsIBeamCursor(float xDip, float yDip) const noexcept;
    bool wantsResizeCursor(float xDip, float yDip) const noexcept;

    SidebarFold& fold() noexcept { return fold_; }
    const SidebarFold& fold() const noexcept { return fold_; }
    SidebarResize& resize() noexcept { return resizer_; }
    const SidebarResize& resize() const noexcept { return resizer_; }
    LensMotion& lens() noexcept { return lens_; }
    const LensMotion& lens() const noexcept { return lens_; }
    const Layout& lastLayout() const noexcept { return lastLayout_; }
    double iconCloseDwellRemaining() const noexcept { return iconCloseDwellTimer_; }
    bool iconCloseCrossVisible() const noexcept { return iconCloseCrossReady_; }
    float scrollY() const noexcept { return scrollY_; }
    void setScrollY(float yDip) noexcept { scrollY_ = std::max(0.0f, yDip); }
    bool isDragging() const noexcept { return draggingResize_ || draggingTab_; }
    bool isResizing() const noexcept { return draggingResize_; }

private:
    enum class EditKind { None, TabTitle, PinLetter, FolderName, GroupName };

    void updateInlineEditorTarget();
    float liveColumnWidthDip(const core::Preferences& prefs) const noexcept;

    Callbacks callbacks_;
    Layout lastLayout_;
    SidebarFold fold_;
    SidebarResize resizer_;
    LensMotion lens_;
    ReadingFillState readingFill_;
    ChromeBitmapCache bitmapCache_;
    InlineTextField inlineEditor_;

    EditKind editKind_ = EditKind::None;
    uint64_t editTabId_ = 0;
    std::string editStringId_;

    float scrollY_ = 0.0f;
    uint64_t lastActiveTabId_ = 0;
    float lastHoverX_ = -1.0f;
    float lastHoverY_ = -1.0f;
    bool previousDoorsUp_ = false;

    HitTarget hoveredTarget_;
    HitTarget pressedTarget_;
    bool draggingResize_ = false;
    bool draggingTab_ = false;
    uint64_t draggedTabId_ = 0;
    float dragStartX_ = 0.0f;
    float dragStartY_ = 0.0f;

    // Icon-column 500ms close-cross hover dwell & Give press animation
    uint64_t iconDwellTabId_ = 0;
    double iconCloseDwellTimer_ = 0.0;
    bool iconCloseCrossReady_ = false;
    double givePressRemainingSec_ = 0.0;
    double spinPhaseRad_ = 0.0;
    bool anyAnimating_ = false;
};

} // namespace search::ui
