#pragma once

#include "core/Archive.hpp"
#include "core/Bookmarks.hpp"
#include "core/DesignTokens.hpp"
#include "core/Engine.hpp"
#include "core/History.hpp"
#include "core/Motion.hpp"
#include "core/PinFolders.hpp"
#include "core/Pins.hpp"
#include "core/Preferences.hpp"
#include "engine/FaviconStore.hpp"
#include "engine/LiveFolders.hpp"
#include "engine/OmniboxController.hpp"
#include "engine/PlayerController.hpp"
#include "engine/TabChromeController.hpp"
#include "engine/TabManager.hpp"
#include "ui/BookmarksBar.hpp"
#include "ui/CaptionButtons.hpp"
#include "ui/FullScreenController.hpp"
#include "ui/GlassBackdrop.hpp"
#include "ui/HomeView.hpp"
#include "ui/InternalPageView.hpp"
#include "ui/OmniboxOverlay.hpp"
#include "ui/PageStage.hpp"
#include "ui/PinOverlays.hpp"
#include "ui/PlayerView.hpp"
#include "ui/ScrollbarsPolicy.hpp"
#include "ui/SidebarView.hpp"
#include "ui/TabChromeMenus.hpp"
#include "ui/TabStripView.hpp"
#include "ui/TabSwitcherView.hpp"
#include "ui/WindowFrame.hpp"
#include "ui/WindowTitle.hpp"

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace search::ui {

/// Frameless DirectComposition + Direct2D browser window wired live to Preferences,
/// GlassBackdrop, CaptionButtons, FullScreenController, WindowTitle, and WindowFrame.
class MainWindow {
public:
    static constexpr UINT kMsgPrefsReload = WM_APP + 1;
    static constexpr UINT kMsgFollowReload = WM_APP + 2;
    static constexpr UINT kMsgDispatch = WM_APP + 3;

    MainWindow() = default;
    ~MainWindow();

    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;

    bool create(HINSTANCE instance,
                int nCmdShow,
                core::Preferences* prefs = nullptr,
                std::string_view initialUrl = {});
    HWND hwnd() const noexcept { return hwnd_; }

private:
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handleMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handleHitTest(LPARAM lParam) const;
    LRESULT handleNcCalcSize(WPARAM wParam, LPARAM lParam) const;
    void handleGetMinMaxInfo(LPARAM lParam) const;
    void handleDpiChanged(WPARAM wParam, LPARAM lParam);

    bool initGraphics();
    void ensureGrainResources();
    void ensureTextResources();
    void resizeSwapChain(UINT width, UINT height);
    void renderFrame();
    void drawCaptionButtons(const CaptionLayout& layout, float dpiScale);
    void drawReminderPill(float clientWidthDip);

    void syncFromPreferences(bool immediate);
    void updateThemeBackdrop();
    void toggleSidebar();
    void scheduleSaveFrame();
    void saveFrameNow(bool syncNow = true) const;
    void ensureAnimTimer();
    void stepAnimations();
    bool handleShortcutKey(UINT vk, bool isRepeat, bool fromWebView = false);
    bool handleTabSwitcherKey(UINT vk, bool isRepeat, bool ctrl, bool shift, bool alt);
    void commitTabSwitcher(std::optional<std::string_view> pickingId = std::nullopt);
    void cancelTabSwitcher();
    std::vector<SidebarSpaceItem> currentSpaces() const;
    void enqueueUiTask(std::function<void()> fn);
    void drainUiTasks();
    void syncWindowTitleSoon();
    void executeSubmitAction(const engine::SubmitAction& action);
    void executeAddressCommand(const core::AddressCommand& cmd);
    void openUrlFromChrome(const std::string& url, bool background, bool foreground);
    void syncActiveTabMode();
    bool shouldShowAddressLine() const noexcept;
    D2D1_RECT_F addressLineRectDip(float clientW, float stripH, bool showCardFrame,
                                   float sideW = 0.0f, bool rightSide = false) const noexcept;
    OmniboxOverlay::Callbacks makeOmniboxCallbacks();
    BookmarksBar::Callbacks makeBookmarksBarCallbacks();
    HomeView::Callbacks makeHomeViewCallbacks();
    InternalPageView::Callbacks makeInternalPageCallbacks();
    void wireChromeCallbacks();
    void selectTabFromChrome(uint64_t tabId);
    void syncFoldVisibilityChange();
    void closeTabFromChrome(uint64_t tabId);
    void extendTabSelectionFromChrome(std::string_view chromeId, bool shiftHeld, bool ctrlHeld, bool isPin);
    void commitActiveInlineEdit();
    void cancelChromeDragInteractions();
    void handleTabDroppedFromChrome(uint64_t draggedTabId, float xDip, float yDip, bool fromSidebar);
    void handleSidebarContextMenu(const SidebarView::HitTarget& target, float xDip, float yDip);
    void handleTabStripContextMenu(const TabStripView::HitTarget& target, float xDip, float yDip);
    void showTabContextMenu(uint64_t tabId, bool horizontalStrip, float xDip, float yDip);
    void showColumnContextMenu(float xDip, float yDip);
    void showHelmContextMenu(bool isReload, bool isBack, float xDip, float yDip);
    void executeChromeMenuAction(const ChromeMenuEntry& chosen);
    void updateChromeHoverOverlays(float xDip, float yDip, bool leftButtonDown);
    void triggerSwitcherCaptures();
    PopoverSide::Rect currentWorkAreaDip() const noexcept;
    double engineMonotonicSec() const noexcept;
    static void writeClipboardTextUtf8(HWND hwnd, std::string_view text);

    bool effectiveDark() const noexcept;
    bool effectiveSidebarMode() const noexcept;
    bool effectiveAsCards() const noexcept;
    bool effectiveShowCardFrame() const noexcept;
    float effectiveStripHeight() const noexcept;
    float effectiveCaptionHeight() const noexcept;
    motion::MotionPolicy currentMotionPolicy() const noexcept;

    HWND hwnd_ = nullptr;
    core::Preferences* prefs_ = nullptr;
    std::unique_ptr<core::PrefsStore> ownedFallbackStore_;
    std::unique_ptr<core::Preferences> ownedFallbackPrefs_;
    uint64_t prefsObserverToken_ = 0;
    uint64_t scrollbarsObserverToken_ = 0;
    std::mutex dispatchMutex_;
    std::vector<std::function<void()>> dispatchQueue_;
    D2D1_RECT_F lastCardDip_{};
    D2D1_RECT_F lastBookmarksBarDip_{};
    D2D1_RECT_F lastAddressLineDip_{};
    D2D1_RECT_F lastLogoDip_{};
    bool hasBookmarksBarDip_ = false;
    bool hasAddressLineDip_ = false;
    bool hasLogoDip_ = false;
    RECT lastCardBoundsPx_{};

    bool sysDark_ = false;
    bool windowActive_ = true;
    bool trackingNcMouseLeave_ = false;
    bool trackingClientMouseLeave_ = false;
    bool captionCaptured_ = false;
    bool chromeCaptured_ = false;
    bool sidebarOpen_ = true;
    bool lastSidebarPref_ = true;
    bool lastSideHidesPref_ = false;
    std::string windowId_ = "main";
    std::string activeSpaceId_ = models::Space::firstID;
    std::string contextMenuFolderId_;

    motion::SpringValue sidebarWidth_{design::Metrics::sideDefault, motion::glideSpec};
    LARGE_INTEGER qpcFreq_{};
    LARGE_INTEGER lastTick_{};

    CaptionButtons captionButtons_;
    FullScreenController fullScreen_;
    WindowTitle windowTitle_;
    ScrollbarsPolicy scrollbars_;
    bool backdropInitialized_ = false;
    BackdropKind appliedBackdrop_ = BackdropKind::None;
    bool appliedDark_ = false;

    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice_;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<ID2D1Factory1> d2dFactory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> d2dContext_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwriteFactory_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> pillTextFormat_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> grainBitmap_;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush1> grainBrush_;

    Microsoft::WRL::ComPtr<IDCompositionDevice> dcompDevice_;
    Microsoft::WRL::ComPtr<IDCompositionTarget> dcompTarget_;
    Microsoft::WRL::ComPtr<IDCompositionVisual> rootVisual_;
    Microsoft::WRL::ComPtr<IDCompositionVisual> chromeVisual_;
    Microsoft::WRL::ComPtr<IDCompositionVisual> webVisual_;
    Microsoft::WRL::ComPtr<IDCompositionRectangleClip> webClip_;

    std::unique_ptr<core::History> history_;
    std::unique_ptr<core::Bookmarks> bookmarks_;
    std::unique_ptr<core::SiteSearch> siteSearch_;
    std::unique_ptr<core::Pins> pins_;
    std::unique_ptr<core::PinFolders> pinFolders_;
    std::unique_ptr<core::Archive> archive_;
    std::unique_ptr<engine::FaviconStore> favicons_;
    std::unique_ptr<engine::TabManager> tabManager_;
    std::unique_ptr<engine::TabChromeController> tabChrome_;
    std::unique_ptr<engine::LiveFolders> liveFolders_;
    std::unique_ptr<engine::PlayerController> playerCtrl_;
    std::unique_ptr<engine::OmniboxController> omniboxCtrl_;
    PageStage pageStage_;
    BookmarksBar bookmarksBar_;
    SidebarView sidebarView_;
    TabStripView tabStripView_;
    PlayerView playerView_;
    TabSwitcherView tabSwitcherView_;
    PinPreviewOverlay pinPreviewOverlay_;
    FolderPeekOverlay folderPeekOverlay_;
    HomeView homeView_;
    InternalPageView internalPageView_;
    OmniboxOverlay omniboxOverlay_;

    LARGE_INTEGER engineLastTick_{};
    bool ctrlHeld_ = false;
    bool switcherCommittedOnCtrlUp_ = false;
    std::unordered_map<std::string, std::shared_ptr<engine::KeptPicture>> switcherPreviews_;
};

} // namespace search::ui
