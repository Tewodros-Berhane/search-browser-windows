#pragma once

#include "core/Bookmarks.hpp"
#include "core/DesignTokens.hpp"
#include "core/Engine.hpp"
#include "core/History.hpp"
#include "core/Motion.hpp"
#include "core/Preferences.hpp"
#include "engine/FaviconStore.hpp"
#include "engine/OmniboxController.hpp"
#include "engine/TabManager.hpp"
#include "ui/BookmarksBar.hpp"
#include "ui/CaptionButtons.hpp"
#include "ui/FullScreenController.hpp"
#include "ui/GlassBackdrop.hpp"
#include "ui/HomeView.hpp"
#include "ui/InternalPageView.hpp"
#include "ui/OmniboxOverlay.hpp"
#include "ui/PageStage.hpp"
#include "ui/ScrollbarsPolicy.hpp"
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
    bool handleShortcutKey(UINT vk, bool isRepeat);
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

    bool effectiveDark() const noexcept;
    bool effectiveSidebarMode() const noexcept;
    bool effectiveAsCards() const noexcept;
    bool effectiveShowCardFrame() const noexcept;
    float effectiveStripHeight() const noexcept;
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
    bool hasBookmarksBarDip_ = false;
    bool hasAddressLineDip_ = false;
    RECT lastCardBoundsPx_{};

    bool sysDark_ = false;
    bool windowActive_ = true;
    bool trackingNcMouseLeave_ = false;
    bool captionCaptured_ = false;
    bool sidebarOpen_ = true;
    bool lastSidebarPref_ = true;
    std::string windowId_ = "main";
    std::string activeSpaceId_ = models::Space::firstID;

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
    std::unique_ptr<engine::FaviconStore> favicons_;
    std::unique_ptr<engine::TabManager> tabManager_;
    std::unique_ptr<engine::OmniboxController> omniboxCtrl_;
    PageStage pageStage_;
    BookmarksBar bookmarksBar_;
    HomeView homeView_;
    InternalPageView internalPageView_;
    OmniboxOverlay omniboxOverlay_;
};

} // namespace search::ui
