#include "ui/MainWindow.hpp"
#include "core/Address.hpp"
#include "core/Fuzzy.hpp"
#include "core/InternalPages.hpp"
#include "core/Store.hpp"

#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <fstream>

namespace search::ui {

namespace {

constexpr wchar_t kWindowClass[] = L"SearchBrowserMainWindow";
constexpr UINT_PTR kAnimTimerId = 1;
constexpr UINT_PTR kSaveFrameTimerId = 2;
constexpr UINT_PTR kTitleTimerId = 3;
constexpr UINT_PTR kEngineTickTimerId = 4;

D2D1_COLOR_F toD2D(const design::RGBA& c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

bool queryWindowsDarkTheme() noexcept {
    DWORD value = 1;
    DWORD size = sizeof(value);
    const LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &value,
        &size);
    return (st == ERROR_SUCCESS) ? (value == 0) : false;
}

float dpiScaleFor(HWND hwnd) noexcept {
    const UINT dpi = (hwnd && IsWindow(hwnd)) ? GetDpiForWindow(hwnd) : 96u;
    return dpi > 0u ? static_cast<float>(dpi) / 96.0f : 1.0f;
}

WindowRect workAreaForSavedRectPixels(const WindowRect& saved, int& outMinW, int& outMinH) noexcept {
    RECT r{saved.x, saved.y, saved.x + saved.width, saved.y + saved.height};
    HMONITOR mon = MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    double scale = 1.0;
    if (mon) {
        using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        if (HMODULE shcore = LoadLibraryW(L"shcore.dll")) {
            auto fn = reinterpret_cast<GetDpiForMonitorFn>(
                reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor")));
            UINT dx = 96, dy = 96;
            if (fn && SUCCEEDED(fn(mon, 0, &dx, &dy)) && dx > 0) {
                scale = static_cast<double>(dx) / 96.0;
            }
            FreeLibrary(shcore);
        }
    }
    outMinW = static_cast<int>(std::lround(design::Metrics::minWindowWidth * scale));
    outMinH = static_cast<int>(std::lround(design::Metrics::minWindowHeight * scale));
    if (mon && GetMonitorInfoW(mon, &mi)) {
        return {
            mi.rcWork.left,
            mi.rcWork.top,
            mi.rcWork.right - mi.rcWork.left,
            mi.rcWork.bottom - mi.rcWork.top,
            false,
        };
    }
    return {0, 0, 1920, 1040, false};
}

} // namespace

MainWindow::~MainWindow() {
    if (scrollbarsObserverToken_ != 0) {
        scrollbars_.removeObserver(scrollbarsObserverToken_);
        scrollbarsObserverToken_ = 0;
    }
    if (prefs_ && prefsObserverToken_ != 0) {
        prefs_->removeObserver(prefsObserverToken_);
        prefsObserverToken_ = 0;
    }
    if (hwnd_) {
        KillTimer(hwnd_, kAnimTimerId);
        KillTimer(hwnd_, kSaveFrameTimerId);
        KillTimer(hwnd_, kTitleTimerId);
        KillTimer(hwnd_, kEngineTickTimerId);
    }
    omniboxCtrl_.reset();
    tabManager_.reset();
    if (favicons_) favicons_->flush();
    if (siteSearch_) siteSearch_->flush();
    if (bookmarks_) bookmarks_->flush();
    if (history_) history_->flush();
    core::Disk::drain();
}

bool MainWindow::create(HINSTANCE instance,
                        int nCmdShow,
                        core::Preferences* prefs,
                        std::string_view initialUrl) {
    if (!prefs) {
        const auto rootFolder = core::Store::folder();
        ownedFallbackStore_ = std::make_unique<core::PrefsStore>(core::Store::file(L"prefs.json"));
        ownedFallbackPrefs_ = std::make_unique<core::Preferences>(*ownedFallbackStore_, rootFolder);
        prefs_ = ownedFallbackPrefs_.get();
    } else {
        prefs_ = prefs;
    }
    static std::once_flag keptPicResetOnce;
    std::call_once(keptPicResetOnce, []() {
        engine::KeptPicture::resetFolderForLaunch(engine::KeptPicture::defaultFolder());
    });
    QueryPerformanceFrequency(&qpcFreq_);
    QueryPerformanceCounter(&lastTick_);
    sysDark_ = queryWindowsDarkTheme();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = &MainWindow::wndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    // Restore persisted window placement (`windows.json`) or default to 1180x780 DIPs (App.swift parity)
    WindowRect initial{
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        static_cast<int>(std::lround(design::Metrics::defaultWindowWidth)),
        static_cast<int>(std::lround(design::Metrics::defaultWindowHeight)),
        false,
    };
    bool hasRestoredPos = false;
    bool restoredFolded = false;

    const auto savedRecords = WindowFrame::loadRecords(core::Store::file(L"windows.json"));
    if (!savedRecords.empty()) {
        if (!savedRecords[0].id.empty()) {
            windowId_ = savedRecords[0].id;
        }
        if (!savedRecords[0].space.empty()) {
            activeSpaceId_ = savedRecords[0].space;
        }
        if (savedRecords[0].folded.has_value()) {
            restoredFolded = *savedRecords[0].folded;
        }
        if (savedRecords[0].frame.has_value() && WindowFrame::isValid(*savedRecords[0].frame)) {
            int minW = 640;
            int minH = 420;
            const WindowRect wa = workAreaForSavedRectPixels(*savedRecords[0].frame, minW, minH);
            initial = WindowFrame::clampToWorkArea(*savedRecords[0].frame, wa, minW, minH);
            hasRestoredPos = true;
        }
    }

    if (!hasRestoredPos) {
        const HDC screenDc = GetDC(nullptr);
        const int sysDpi = screenDc ? GetDeviceCaps(screenDc, LOGPIXELSX) : 96;
        if (screenDc) {
            ReleaseDC(nullptr, screenDc);
        }
        const double scale = sysDpi > 0 ? static_cast<double>(sysDpi) / 96.0 : 1.0;
        initial.width = static_cast<int>(std::lround(design::Metrics::defaultWindowWidth * scale));
        initial.height = static_cast<int>(std::lround(design::Metrics::defaultWindowHeight * scale));
    }

    hwnd_ = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP,
        kWindowClass,
        L"Search",
        WS_OVERLAPPEDWINDOW,
        hasRestoredPos ? initial.x : CW_USEDEFAULT,
        hasRestoredPos ? initial.y : CW_USEDEFAULT,
        initial.width,
        initial.height,
        nullptr,
        nullptr,
        instance,
        this);
    if (!hwnd_) {
        return false;
    }

    // Force an immediate WM_NCCALCSIZE (wParam=TRUE) before creating swapchain / showing the window
    // so Win32's default title bar never flashes or paints above custom chrome on first launch.
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

    windowTitle_.setApplyCallback(WindowTitle::hwndApplier(hwnd_));
    windowTitle_.applyImmediate("", std::nullopt, false);

    scrollbarsObserverToken_ = scrollbars_.addObserver([this](bool fade) {
        if (tabManager_) {
            tabManager_->updateScrollbarsPref(fade);
        }
    });

    if (prefs_) {
        lastSidebarPref_ = prefs_->sidebar();
        sidebarOpen_ = !restoredFolded && lastSidebarPref_ && !prefs_->sideHides();
        syncFromPreferences(true);
        const HWND targetHwnd = hwnd_;
        prefsObserverToken_ = prefs_->addObserver([targetHwnd]() {
            if (targetHwnd && IsWindow(targetHwnd)) {
                PostMessageW(targetHwnd, kMsgPrefsReload, 0, 0);
            }
        });
    } else {
        sidebarWidth_.snap(design::Metrics::sideDefault);
    }

    if (!initGraphics()) {
        return false;
    }
    updateThemeBackdrop();

    tabManager_ = std::make_unique<engine::TabManager>(
        *prefs_,
        [this](std::function<void()> fn) { enqueueUiTask(std::move(fn)); });
    tabManager_->setHostContainer(hwnd_, webVisual_.Get());

    history_ = std::make_unique<core::History>(core::Store::file(core::History::storageFileName(models::Profile::personalID)));
    bookmarks_ = std::make_unique<core::Bookmarks>(
        core::Store::file(core::Bookmarks::storageFileName(models::Profile::personalID)),
        &prefs_->store());
    siteSearch_ = std::make_unique<core::SiteSearch>(core::Store::file(L"search-sites.json"));
    favicons_ = std::make_unique<engine::FaviconStore>(core::Store::folder() / L"icons");

    tabManager_->setDataStores(history_.get(), bookmarks_.get(), siteSearch_.get(), favicons_.get());
    tabManager_->setDarkUi(effectiveDark());

    omniboxCtrl_ = std::make_unique<engine::OmniboxController>(
        *prefs_, *tabManager_, history_.get(), bookmarks_.get(), siteSearch_.get());
    omniboxCtrl_->setUiDispatcher([this](std::function<void()> fn) {
        enqueueUiTask(std::move(fn));
    });
    omniboxCtrl_->setOnAsyncUpdated([this]() {
        renderFrame();
    });

    bookmarks_->setChangedCallback([this]() {
        enqueueUiTask([this]() { renderFrame(); });
    });
    history_->setRecentChangedCallback([this]() {
        enqueueUiTask([this]() { renderFrame(); });
    });

    engine::TabManager::Callbacks tmCb;
    tmCb.onActiveTabChanged = [this](engine::Tab* act) {
        pageStage_.onTabChanged(act);
        syncActiveTabMode();
        if (act && act->internalPage()) {
            if (const auto ip = core::InternalPage::parse(act->internalPage()->url)) {
                internalPageView_.onPageActivated(*ip);
            }
        }
        if (pageStage_.needsTick() || (omniboxCtrl_ && omniboxOverlay_.needsTick(*omniboxCtrl_))) {
            ensureAnimTimer();
        }
        bool domFs = false;
        if (act && tabManager_) {
            if (auto* h = tabManager_->hostFor(act->id())) {
                domFs = h->isFullScreen();
            }
        }
        if (fullScreen_.isPageFullScreen() != domFs) {
            fullScreen_.setPageFullScreen(domFs);
            updateThemeBackdrop();
        }
        syncWindowTitleSoon();
        if (tabManager_) {
            pageStage_.syncLayout(*tabManager_, lastCardBoundsPx_);
        }
        renderFrame();
    };
    tmCb.onTabUpdated = [this](const engine::Tab& tab) {
        if (tabManager_ && tab.id() == tabManager_->activeTabId()) {
            pageStage_.onTabChanged(&tab);
            if (pageStage_.needsTick()) {
                ensureAnimTimer();
            }
            pageStage_.syncLayout(*tabManager_, lastCardBoundsPx_);
            syncWindowTitleSoon();
            renderFrame();
        }
    };
    tmCb.onPageFullScreenChanged = [this](bool fs) {
        fullScreen_.setPageFullScreen(fs);
        updateThemeBackdrop();
        renderFrame();
    };
    tmCb.onCursorChanged = [this]() {
        if (!hwnd_ || !tabManager_) return;
        if (auto* host = tabManager_->activeHost()) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd_, &pt);
            host->applyCursorIfInBounds(pt);
        }
    };
    tmCb.onAcceleratorKeyPressed = [this](UINT vk, int keyEventKind, INT lp) -> bool {
        const bool isDown = (keyEventKind == 0 || keyEventKind == 2);
        const bool isUp = (keyEventKind == 1 || keyEventKind == 3);
        const bool isRepeat = (lp & (static_cast<INT>(1) << 30)) != 0;
        if (isDown && handleShortcutKey(vk, isRepeat)) {
            return true;
        }
        if (isUp && vk == VK_ESCAPE && fullScreen_.handleEscapeKeyUp()) {
            return true;
        }
        return false;
    };
    tmCb.onLastTabClosedKeepWindow = [this]() {
        if (hwnd_) {
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        }
    };
    tabManager_->setCallbacks(std::move(tmCb));

    // Seed clean blank tab or open startup URL if provided
    if (!initialUrl.empty()) {
        tabManager_->newTab(initialUrl, {.select = true});
    } else {
        tabManager_->newTab("", {.select = true});
        syncActiveTabMode();
    }
    SetTimer(hwnd_, kEngineTickTimerId, 500, nullptr);
    if (omniboxCtrl_ && omniboxOverlay_.needsTick(*omniboxCtrl_)) ensureAnimTimer();

    const int showCmd = (initial.maximized && nCmdShow == SW_SHOWNORMAL) ? SW_SHOWMAXIMIZED : nCmdShow;
    ShowWindow(hwnd_, showCmd);
    UpdateWindow(hwnd_);
    renderFrame();
    return true;
}

LRESULT CALLBACK MainWindow::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->handleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT MainWindow::handleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCCALCSIZE:
        return handleNcCalcSize(wParam, lParam);

    case WM_NCACTIVATE:
        if (!IsIconic(hwnd_)) {
            return TRUE;
        }
        break;

    case WM_GETMINMAXINFO:
        handleGetMinMaxInfo(lParam);
        return 0;

    case WM_NCHITTEST:
        return handleHitTest(lParam);

    case WM_NCMOUSEMOVE: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd_, &pt);
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        const float scale = dpiScaleFor(hwnd_);
        const auto layout = CaptionButtons::computeLayout(
            static_cast<float>(rc.right - rc.left) / scale,
            effectiveStripHeight(),
            effectiveShowCardFrame());
        const CaptionButton hit = CaptionButtons::hitTest(layout, static_cast<float>(pt.x) / scale,
                                                          static_cast<float>(pt.y) / scale);
        if (hit != captionButtons_.hovered()) {
            captionButtons_.setHovered(hit);
            renderFrame();
        }
        if (!trackingNcMouseLeave_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_NONCLIENT | TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            trackingNcMouseLeave_ = true;
        }
        break;
    }

    case WM_NCMOUSELEAVE:
        trackingNcMouseLeave_ = false;
        if (captionButtons_.hovered() != CaptionButton::None || captionButtons_.pressed() != CaptionButton::None) {
            captionButtons_.setHovered(CaptionButton::None);
            captionButtons_.setPressed(CaptionButton::None);
            renderFrame();
        }
        return 0;

    case WM_NCLBUTTONDOWN:
        if (wParam == HTMINBUTTON || wParam == HTMAXBUTTON || wParam == HTCLOSE) {
            const CaptionButton btn = (wParam == HTMINBUTTON) ? CaptionButton::Minimize
                                    : (wParam == HTMAXBUTTON) ? CaptionButton::Maximize
                                                              : CaptionButton::Close;
            captionButtons_.setPressed(btn);
            SetCapture(hwnd_);
            captionCaptured_ = true;
            renderFrame();
            return 0;
        }
        break;

    case WM_NCLBUTTONUP:
    case WM_LBUTTONUP:
        if (captionButtons_.pressed() != CaptionButton::None) {
            const CaptionButton pressed = captionButtons_.pressed();
            captionButtons_.setPressed(CaptionButton::None);
            if (captionCaptured_) {
                captionCaptured_ = false;
                ReleaseCapture();
            }
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd_, &pt);
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            const float scale = dpiScaleFor(hwnd_);
            const auto layout = CaptionButtons::computeLayout(
                static_cast<float>(rc.right - rc.left) / scale,
                effectiveStripHeight(),
                effectiveShowCardFrame());
            const CaptionButton hit = CaptionButtons::hitTest(
                layout, static_cast<float>(pt.x) / scale, static_cast<float>(pt.y) / scale);
            captionButtons_.setHovered(hit);
            renderFrame();
            if (hit == pressed && CaptionButtons::trigger(hwnd_, pressed)) {
                return 0;
            }
            return 0;
        }
        if (msg == WM_LBUTTONUP && internalPageView_.onLeftUp()) {
            renderFrame();
            return 0;
        }
        if (msg == WM_LBUTTONUP && omniboxCtrl_ && omniboxCtrl_->isShowing()) {
            const float scale = dpiScaleFor(hwnd_);
            const float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
            const float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (omniboxOverlay_.onLeftUp(xDip, yDip, ctrl, shift, *omniboxCtrl_, makeOmniboxCallbacks())) {
                renderFrame();
                return 0;
            }
        }
        if (msg == WM_LBUTTONUP && (homeView_.lastLayout().showsTiles || homeView_.editor().open) && bookmarks_ && tabManager_) {
            const float scale = dpiScaleFor(hwnd_);
            const float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
            const float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const auto* act = tabManager_->activeTab();
            const bool isPriv = act ? act->isPrivate() : false;
            if (homeView_.onMouseUp(hwnd_, xDip, yDip, ctrl, false, scale, *bookmarks_, isPriv, makeHomeViewCallbacks())) {
                if (homeView_.editor().open) omniboxOverlay_.setFocused(false);
                if (homeView_.needsTick()) ensureAnimTimer();
                renderFrame();
                return 0;
            }
        }
        if (msg == WM_LBUTTONUP && homeView_.lastLayout().showsGrid && bookmarks_ && tabManager_) {
            const float scale = dpiScaleFor(hwnd_);
            const float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
            const float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const auto* act = tabManager_->activeTab();
            if (act && act->isBlank()) {
                if (homeView_.onMouseUp(hwnd_, xDip, yDip, ctrl, false, scale, *bookmarks_, act->isPrivate(), makeHomeViewCallbacks())) {
                    return 0;
                }
            }
        }
        if (tabManager_) {
            if (auto* host = tabManager_->activeHost(); host && host->sendMouseMessage(msg, wParam, lParam, hwnd_)) {
                return 0;
            }
        }
        break;

    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONDOWN: {
        const float scale = dpiScaleFor(hwnd_);
        const float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        const float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

        if (omniboxCtrl_ && omniboxCtrl_->isShowing()) {
            if (omniboxOverlay_.onLeftDown(xDip, yDip, msg == WM_LBUTTONDBLCLK, *omniboxCtrl_, makeOmniboxCallbacks())) {
                homeView_.clearFocus();
                internalPageView_.unfocusHunt();
                SetFocus(hwnd_);
                ensureAnimTimer();
                renderFrame();
                return 0;
            }
            if (msg == WM_LBUTTONDBLCLK && hasAddressLineDip_ &&
                xDip >= lastAddressLineDip_.left && xDip <= lastAddressLineDip_.right &&
                yDip >= lastAddressLineDip_.top && yDip <= lastAddressLineDip_.bottom) {
                omniboxOverlay_.setFocused(true);
                omniboxOverlay_.selectAll(*omniboxCtrl_);
                SetFocus(hwnd_);
                ensureAnimTimer();
                renderFrame();
                return 0;
            }
            if (omniboxCtrl_->isInlineEdit()) {
                omniboxCtrl_->dismiss();
                syncActiveTabMode();
                renderFrame();
            } else if (omniboxCtrl_->isOverlay()) {
                omniboxCtrl_->dismiss();
                omniboxOverlay_.setFocused(false);
                if (tabManager_) {
                    if (auto* host = tabManager_->activeHost()) host->moveFocus(true);
                }
                renderFrame();
                return 0;
            }
        }
        if (hasAddressLineDip_ &&
            xDip >= lastAddressLineDip_.left && xDip <= lastAddressLineDip_.right &&
            yDip >= lastAddressLineDip_.top && yDip <= lastAddressLineDip_.bottom &&
            omniboxCtrl_) {
            homeView_.clearFocus();
            internalPageView_.unfocusHunt();
            omniboxCtrl_->openThisTab(true);
            omniboxOverlay_.setFocused(true);
            omniboxOverlay_.syncFromController(*omniboxCtrl_, true);
            SetFocus(hwnd_);
            ensureAnimTimer();
            renderFrame();
            return 0;
        }
        if (hasBookmarksBarDip_ && bookmarks_ &&
            xDip >= lastBookmarksBarDip_.left && xDip <= lastBookmarksBarDip_.right &&
            yDip >= lastBookmarksBarDip_.top && yDip <= lastBookmarksBarDip_.bottom) {
            if (bookmarksBar_.handleLeftClick(hwnd_, xDip, yDip, ctrl, shift, false, scale,
                                              *bookmarks_, bookmarksBar_.lastLayout(), makeBookmarksBarCallbacks())) {
                internalPageView_.unfocusHunt();
                renderFrame();
                return 0;
            }
        }
        if (tabManager_ && pageStage_.handleClick(xDip, yDip, lastCardDip_, tabManager_->activeTab())) {
            tabManager_->reload(tabManager_->activeTabId(), true);
            return 0;
        }
        if (tabManager_) {
            const auto* act = tabManager_->activeTab();
            if (act && act->isBlank() &&
                (homeView_.editor().open || (omniboxCtrl_ && omniboxCtrl_->typed().empty()))) {
                if (homeView_.onMouseDown(xDip, yDip, false, msg == WM_LBUTTONDBLCLK)) {
                    SetFocus(hwnd_);
                    if (homeView_.needsTick()) ensureAnimTimer();
                    renderFrame();
                    return 0;
                }
            }
            if (act && act->internalPage() && history_ && bookmarks_) {
                if (const auto ip = core::InternalPage::parse(act->internalPage()->url)) {
                    const bool wasHunt = internalPageView_.isHuntFocused();
                    if (internalPageView_.onLeftClick(xDip, yDip, ctrl, *ip, *history_, *bookmarks_,
                                                      makeInternalPageCallbacks(), msg == WM_LBUTTONDBLCLK)) {
                        omniboxOverlay_.setFocused(false);
                        SetFocus(hwnd_);
                        if (internalPageView_.needsTick()) ensureAnimTimer();
                        renderFrame();
                        return 0;
                    }
                    internalPageView_.unfocusHunt();
                    if (wasHunt) renderFrame();
                }
            }
        }
        if (tabManager_) {
            if (auto* host = tabManager_->activeHost(); host && host->sendMouseMessage(msg, wParam, lParam, hwnd_)) {
                return 0;
            }
        }
        break;
    }

    case WM_RBUTTONDOWN: {
        const float scale = dpiScaleFor(hwnd_);
        const float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        const float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        if (omniboxCtrl_ && omniboxCtrl_->isShowing()) {
            if (omniboxOverlay_.onRightClick(hwnd_, xDip, yDip, scale, *omniboxCtrl_, makeOmniboxCallbacks())) {
                renderFrame();
                return 0;
            }
            if (omniboxCtrl_->isInlineEdit()) {
                omniboxCtrl_->dismiss();
                syncActiveTabMode();
                renderFrame();
            } else if (omniboxCtrl_->isOverlay()) {
                omniboxCtrl_->dismiss();
                omniboxOverlay_.setFocused(false);
                if (tabManager_) {
                    if (auto* host = tabManager_->activeHost()) host->moveFocus(true);
                }
                renderFrame();
                return 0;
            }
        }
        if (hasBookmarksBarDip_ && prefs_ && bookmarks_ &&
            xDip >= lastBookmarksBarDip_.left && xDip <= lastBookmarksBarDip_.right &&
            yDip >= lastBookmarksBarDip_.top && yDip <= lastBookmarksBarDip_.bottom) {
            if (bookmarksBar_.handleRightClick(hwnd_, xDip, yDip, scale, *prefs_, *bookmarks_,
                                               bookmarksBar_.lastLayout(), makeBookmarksBarCallbacks())) {
                renderFrame();
                return 0;
            }
        }
        if (tabManager_ && bookmarks_) {
            const auto* act = tabManager_->activeTab();
            if (act && act->isBlank() &&
                homeView_.handleRightClick(hwnd_, xDip, yDip, scale, *bookmarks_, act->isPrivate(), makeHomeViewCallbacks())) {
                if (homeView_.editor().open) omniboxOverlay_.setFocused(false);
                if (homeView_.needsTick()) ensureAnimTimer();
                renderFrame();
                return 0;
            }
            if (act && act->internalPage() &&
                internalPageView_.onRightClick(hwnd_, xDip, yDip, scale, makeInternalPageCallbacks())) {
                omniboxOverlay_.setFocused(false);
                if (internalPageView_.needsTick()) ensureAnimTimer();
                renderFrame();
                return 0;
            }
        }
        if (tabManager_) {
            if (auto* host = tabManager_->activeHost(); host && host->sendMouseMessage(msg, wParam, lParam, hwnd_)) {
                return 0;
            }
        }
        break;
    }

    case WM_MBUTTONUP: {
        const float scale = dpiScaleFor(hwnd_);
        const float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        const float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (hasBookmarksBarDip_ && bookmarks_ &&
            xDip >= lastBookmarksBarDip_.left && xDip <= lastBookmarksBarDip_.right &&
            yDip >= lastBookmarksBarDip_.top && yDip <= lastBookmarksBarDip_.bottom) {
            if (bookmarksBar_.handleLeftClick(hwnd_, xDip, yDip, ctrl, shift, true, scale,
                                              *bookmarks_, bookmarksBar_.lastLayout(), makeBookmarksBarCallbacks())) {
                return 0;
            }
        }
        if (tabManager_ && bookmarks_) {
            const auto* act = tabManager_->activeTab();
            if (act && act->isBlank() &&
                homeView_.onMouseUp(hwnd_, xDip, yDip, ctrl, true, scale, *bookmarks_, act->isPrivate(), makeHomeViewCallbacks())) {
                return 0;
            }
        }
        if (tabManager_) {
            if (auto* host = tabManager_->activeHost(); host && host->sendMouseMessage(msg, wParam, lParam, hwnd_)) {
                return 0;
            }
        }
        break;
    }

    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (tabManager_) {
            const auto* act = tabManager_->activeTab();
            if (act && act->internalPage()) {
                if (internalPageView_.onMouseWheel(delta, lastCardDip_)) renderFrame();
                return 0;
            }
            if (auto* host = tabManager_->activeHost(); host && host->sendMouseMessage(msg, wParam, lParam, hwnd_)) {
                return 0;
            }
        }
        break;
    }

    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONDBLCLK:
    case WM_MOUSEHWHEEL:
        if (tabManager_) {
            if (auto* host = tabManager_->activeHost(); host && host->sendMouseMessage(msg, wParam, lParam, hwnd_)) {
                return 0;
            }
        }
        break;

    case WM_XBUTTONDOWN:
        if (tabManager_) {
            if (HIWORD(wParam) == XBUTTON1) {
                tabManager_->goBack(tabManager_->activeTabId(), false);
                return TRUE;
            }
            if (HIWORD(wParam) == XBUTTON2) {
                tabManager_->goForward(tabManager_->activeTabId());
                return TRUE;
            }
        }
        break;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd_, &pt);
            const float scale = dpiScaleFor(hwnd_);
            const float xDip = static_cast<float>(pt.x) / scale;
            const float yDip = static_cast<float>(pt.y) / scale;
            if (omniboxCtrl_ && omniboxCtrl_->isShowing()) {
                if (omniboxOverlay_.wantsIBeamCursor(xDip, yDip)) {
                    SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                    return TRUE;
                }
                if (omniboxOverlay_.wantsHandCursor(xDip, yDip)) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
                if (omniboxCtrl_->isOverlay() && !omniboxCtrl_->isInlineEdit()) {
                    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                    return TRUE;
                }
            }
            if (hasAddressLineDip_ &&
                xDip >= lastAddressLineDip_.left && xDip <= lastAddressLineDip_.right &&
                yDip >= lastAddressLineDip_.top && yDip <= lastAddressLineDip_.bottom) {
                SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                return TRUE;
            }
            if (hasBookmarksBarDip_ &&
                xDip >= lastBookmarksBarDip_.left && xDip <= lastBookmarksBarDip_.right &&
                yDip >= lastBookmarksBarDip_.top && yDip <= lastBookmarksBarDip_.bottom &&
                bookmarksBar_.wantsHandCursor(xDip, yDip, bookmarksBar_.lastLayout())) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            if (tabManager_) {
                const auto* act = tabManager_->activeTab();
                if (pageStage_.wantsHandCursor(xDip, yDip, lastCardDip_, act)) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
                if (act && act->isBlank()) {
                    if (homeView_.wantsIBeamCursor(xDip, yDip)) {
                        SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                        return TRUE;
                    }
                    if (homeView_.wantsHandCursor(xDip, yDip)) {
                        SetCursor(LoadCursorW(nullptr, IDC_HAND));
                        return TRUE;
                    }
                }
                if (act && act->internalPage()) {
                    if (internalPageView_.wantsIBeamCursor(xDip, yDip)) {
                        SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                        return TRUE;
                    }
                    if (internalPageView_.wantsHandCursor(xDip, yDip)) {
                        SetCursor(LoadCursorW(nullptr, IDC_HAND));
                        return TRUE;
                    }
                }
                if (auto* host = tabManager_->activeHost()) {
                    if (host->applyCursorIfInBounds(pt)) {
                        return TRUE;
                    }
                }
            }
        }
        break;

    case WM_CAPTURECHANGED:
        if (captionCaptured_) {
            captionCaptured_ = false;
            captionButtons_.setPressed(CaptionButton::None);
            renderFrame();
        }
        break;

    case WM_MOUSEMOVE: {
        if (captionCaptured_) {
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            const float scale = dpiScaleFor(hwnd_);
            const auto layout = CaptionButtons::computeLayout(
                static_cast<float>(rc.right - rc.left) / scale,
                effectiveStripHeight(),
                effectiveShowCardFrame());
            const CaptionButton hit = CaptionButtons::hitTest(
                layout,
                static_cast<float>(GET_X_LPARAM(lParam)) / scale,
                static_cast<float>(GET_Y_LPARAM(lParam)) / scale);
            if (hit != captionButtons_.hovered()) {
                captionButtons_.setHovered(hit);
                renderFrame();
            }
            return 0;
        }
        if (fullScreen_.isWindowFullScreen()) {
            const float scale = dpiScaleFor(hwnd_);
            const float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            const bool mouseDown = (wParam & MK_LBUTTON) != 0;
            const bool wasRevealed = fullScreen_.isBarRevealed();
            fullScreen_.onPointerMove(yDip, effectiveStripHeight(), mouseDown);
            if (fullScreen_.needsTick()) {
                ensureAnimTimer();
            }
            if (fullScreen_.isBarRevealed() != wasRevealed) {
                renderFrame();
            }
        }
        bool needRedraw = false;
        const float scale = dpiScaleFor(hwnd_);
        const float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        const float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        const bool scrimBlocks = omniboxCtrl_ && omniboxCtrl_->isOverlay() && !omniboxCtrl_->isInlineEdit();
        if (omniboxCtrl_ && omniboxCtrl_->isShowing()) {
            needRedraw |= omniboxOverlay_.onMouseMove(xDip, yDip, *omniboxCtrl_);
        }
        if (!scrimBlocks && hasBookmarksBarDip_ &&
            xDip >= lastBookmarksBarDip_.left && xDip <= lastBookmarksBarDip_.right &&
            yDip >= lastBookmarksBarDip_.top && yDip <= lastBookmarksBarDip_.bottom) {
            needRedraw |= bookmarksBar_.onMouseMove(xDip, yDip, bookmarksBar_.lastLayout());
        } else {
            bookmarksBar_.clearHover();
        }
        if (!scrimBlocks && tabManager_ && bookmarks_) {
            const auto* act = tabManager_->activeTab();
            if (act && act->isBlank()) {
                needRedraw |= homeView_.onMouseMove(xDip, yDip, *bookmarks_, makeHomeViewCallbacks());
            } else if (act && act->internalPage()) {
                needRedraw |= internalPageView_.onMouseMove(xDip, yDip);
            } else {
                internalPageView_.clearHover();
            }
        } else {
            internalPageView_.clearHover();
        }
        if (!scrimBlocks && tabManager_) {
            needRedraw |= pageStage_.onMouseMove(xDip, yDip, lastCardDip_, tabManager_->activeTab());
        } else {
            pageStage_.clearHover();
        }
        if (needRedraw) renderFrame();
        if (!scrimBlocks && tabManager_) {
            if (auto* host = tabManager_->activeHost()) {
                host->sendMouseMessage(msg, wParam, lParam, hwnd_);
            }
        }
        return 0;
    }

    case WM_CHAR: {
        const wchar_t ch = static_cast<wchar_t>(wParam);
        if (homeView_.editor().open && homeView_.handleChar(ch)) {
            if (homeView_.needsTick()) ensureAnimTimer();
            renderFrame();
            return 0;
        }
        if (omniboxCtrl_ && omniboxCtrl_->isShowing() && omniboxOverlay_.isFocused()) {
            if (omniboxOverlay_.handleChar(ch, *omniboxCtrl_, makeOmniboxCallbacks())) {
                ensureAnimTimer();
                return 0;
            }
        }
        if (tabManager_) {
            const auto* act = tabManager_->activeTab();
            if (act && act->internalPage() && internalPageView_.isHuntFocused()) {
                if (internalPageView_.handleChar(ch, makeInternalPageCallbacks())) {
                    if (internalPageView_.needsTick()) ensureAnimTimer();
                    return 0;
                }
            }
        }
        break;
    }

    case WM_MOUSELEAVE:
        bookmarksBar_.clearHover();
        omniboxOverlay_.clearHover();
        internalPageView_.clearHover();
        pageStage_.clearHover();
        if (bookmarks_) homeView_.onMouseMove(-1000.0f, -1000.0f, *bookmarks_, makeHomeViewCallbacks());
        renderFrame();
        if (tabManager_) {
            if (auto* host = tabManager_->activeHost()) {
                host->sendMouseMessage(msg, wParam, lParam, hwnd_);
            }
        }
        break;

    case WM_DPICHANGED:
        handleDpiChanged(wParam, lParam);
        return 0;

    case WM_SIZE: {
        const UINT width = LOWORD(lParam);
        const UINT height = HIWORD(lParam);
        if (width > 0 && height > 0) {
            resizeSwapChain(width, height);
            renderFrame();
            scheduleSaveFrame();
        }
        return 0;
    }

    case WM_MOVE:
        scheduleSaveFrame();
        return 0;

    case WM_ACTIVATE:
        windowActive_ = (LOWORD(wParam) != WA_INACTIVE);
        renderFrame();
        return 0;

    case WM_ACTIVATEAPP:
        if (wParam == TRUE && !core::Store::testing()) {
            fullScreen_.onActivateApp(hwnd_, true);
        }
        return 0;

    case WM_SETTINGCHANGE:
        sysDark_ = queryWindowsDarkTheme();
        updateThemeBackdrop();
        renderFrame();
        return 0;

    case WM_POWERBROADCAST:
        if (wParam == PBT_APMPOWERSTATUSCHANGE) {
            if (pageStage_.needsTick() || !sidebarWidth_.isSettled() || fullScreen_.needsTick()) {
                ensureAnimTimer();
            }
            renderFrame();
            return TRUE;
        }
        break;

    case kMsgFollowReload:
        if (prefs_) {
            prefs_->reread();
        }
        return 0;

    case kMsgDispatch:
        drainUiTasks();
        return 0;

    case kMsgPrefsReload:
        syncFromPreferences(false);
        updateThemeBackdrop();
        renderFrame();
        return 0;

    case WM_KEYDOWN: {
        const UINT vk = static_cast<UINT>(wParam);
        const bool isRepeat = (lParam & (static_cast<LPARAM>(1) << 30)) != 0;
        if (handleShortcutKey(vk, isRepeat)) {
            return 0;
        }
        if (omniboxCtrl_ && omniboxCtrl_->isShowing()) {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
            if (omniboxOverlay_.handleKeyDown(hwnd_, vk, ctrl, shift, alt, *omniboxCtrl_, makeOmniboxCallbacks())) {
                ensureAnimTimer();
                return 0;
            }
        }
        break;
    }

    case WM_SYSKEYDOWN: {
        const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
        const bool isRepeat = (lParam & (static_cast<LPARAM>(1) << 30)) != 0;
        if (alt && (wParam == VK_LEFT || wParam == VK_RIGHT || wParam == 'D') &&
            handleShortcutKey(static_cast<UINT>(wParam), isRepeat)) {
            return 0;
        }
        break;
    }

    case WM_KEYUP:
        if (wParam == VK_ESCAPE && fullScreen_.handleEscapeKeyUp()) {
            return 0;
        }
        break;

    case WM_TIMER:
        if (wParam == kAnimTimerId) {
            stepAnimations();
            return 0;
        }
        if (wParam == kSaveFrameTimerId) {
            KillTimer(hwnd_, kSaveFrameTimerId);
            saveFrameNow(false);
            return 0;
        }
        if (wParam == kTitleTimerId) {
            windowTitle_.tick();
            if (!windowTitle_.hasPending()) {
                KillTimer(hwnd_, kTitleTimerId);
            }
            return 0;
        }
        if (wParam == kEngineTickTimerId) {
            if (tabManager_) {
                tabManager_->tick();
                pageStage_.syncLayout(*tabManager_, lastCardBoundsPx_);
            }
            return 0;
        }
        break;

    case WM_CLOSE:
        if (prefs_ && prefs_->confirmsQuit()) {
            const int choice = MessageBoxW(
                hwnd_,
                L"Your windows and tabs will close.",
                L"Quit Search?",
                MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
            if (choice != IDYES) {
                return 0;
            }
        }
        saveFrameNow(true);
        if (favicons_) favicons_->flush();
        if (siteSearch_) siteSearch_->flush();
        if (bookmarks_) bookmarks_->flush();
        if (history_) history_->flush();
        core::Disk::drain();
        DestroyWindow(hwnd_);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

LRESULT MainWindow::handleNcCalcSize(WPARAM wParam, LPARAM lParam) const {
    if (wParam != TRUE) {
        return DefWindowProcW(hwnd_, WM_NCCALCSIZE, wParam, lParam);
    }
    if (IsZoomed(hwnd_) && !fullScreen_.isWindowFullScreen()) {
        auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
        const UINT dpi = GetDpiForWindow(hwnd_);
        const int pad = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        const int borderX = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + pad;
        const int borderY = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + pad;
        params->rgrc[0].left += borderX;
        params->rgrc[0].top += borderY;
        params->rgrc[0].right -= borderX;
        params->rgrc[0].bottom -= borderY;
    }
    return 0;
}

void MainWindow::handleGetMinMaxInfo(LPARAM lParam) const {
    auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
    const float scale = dpiScaleFor(hwnd_);
    mmi->ptMinTrackSize.x = static_cast<LONG>(std::lround(design::Metrics::minWindowWidth * scale));
    mmi->ptMinTrackSize.y = static_cast<LONG>(std::lround(design::Metrics::minWindowHeight * scale));
}

void MainWindow::handleDpiChanged(WPARAM wParam, LPARAM lParam) {
    (void)wParam;
    const auto* suggested = reinterpret_cast<const RECT*>(lParam);
    if (suggested) {
        SetWindowPos(hwnd_,
                     nullptr,
                     suggested->left,
                     suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    if (rc.right > rc.left && rc.bottom > rc.top) {
        resizeSwapChain(static_cast<UINT>(rc.right - rc.left), static_cast<UINT>(rc.bottom - rc.top));
        renderFrame();
    }
}

LRESULT MainWindow::handleHitTest(LPARAM lParam) const {
    const LRESULT defHit = DefWindowProcW(hwnd_, WM_NCHITTEST, 0, lParam);
    if (defHit != HTCLIENT) {
        return defHit;
    }

    POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    ScreenToClient(hwnd_, &pt);
    RECT rc{};
    GetClientRect(hwnd_, &rc);

    const float scale = dpiScaleFor(hwnd_);
    const float xDip = static_cast<float>(pt.x) / scale;
    const float yDip = static_cast<float>(pt.y) / scale;
    const float wDip = static_cast<float>(rc.right - rc.left) / scale;
    const float hDip = static_cast<float>(rc.bottom - rc.top) / scale;

    if (!IsZoomed(hwnd_) && !fullScreen_.isAnyFullScreen()) {
        constexpr float edge = 6.0f;
        const bool left = xDip < edge;
        const bool right = xDip >= wDip - edge;
        const bool top = yDip < edge;
        const bool bottom = yDip >= hDip - edge;
        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
    }

    const bool showChrome = !fullScreen_.isPageFullScreen() &&
                            (!fullScreen_.isWindowFullScreen() || fullScreen_.isBarRevealed());
    if (showChrome) {
        const float band = effectiveStripHeight();
        const auto layout = CaptionButtons::computeLayout(wDip, band, effectiveShowCardFrame());
        const CaptionButton btn = CaptionButtons::hitTest(layout, xDip, yDip);
        if (btn != CaptionButton::None) {
            return CaptionButtons::toNcHitTest(btn);
        }
        if (hasAddressLineDip_ &&
            xDip >= lastAddressLineDip_.left && xDip <= lastAddressLineDip_.right &&
            yDip >= lastAddressLineDip_.top && yDip <= lastAddressLineDip_.bottom) {
            return HTCLIENT;
        }
        if (omniboxCtrl_ && omniboxCtrl_->isOverlay() && !omniboxCtrl_->isInlineEdit()) {
            return HTCLIENT;
        }
        if (yDip < band) {
            return HTCAPTION;
        }
    }

    return HTCLIENT;
}

bool MainWindow::initGraphics() {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0,
                                   D3D11_SDK_VERSION, &d3dDevice_, nullptr, nullptr);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0,
                               D3D11_SDK_VERSION, &d3dDevice_, nullptr, nullptr);
    }
    if (FAILED(hr) || FAILED(d3dDevice_.As(&dxgiDevice_))) {
        return false;
    }

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                                 nullptr, &d2dFactory_))) {
        return false;
    }
    if (FAILED(d2dFactory_->CreateDevice(dxgiDevice_.Get(), &d2dDevice_))) {
        return false;
    }
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dContext_))) {
        return false;
    }

    if (FAILED(DCompositionCreateDevice(dxgiDevice_.Get(), IID_PPV_ARGS(&dcompDevice_)))) {
        return false;
    }
    if (FAILED(dcompDevice_->CreateTargetForHwnd(hwnd_, TRUE, &dcompTarget_))) {
        return false;
    }
    if (FAILED(dcompDevice_->CreateVisual(&rootVisual_)) ||
        FAILED(dcompDevice_->CreateVisual(&chromeVisual_)) ||
        FAILED(dcompDevice_->CreateVisual(&webVisual_))) {
        return false;
    }

    // Layer webVisual_ under chromeVisual_ so caption buttons, card borders, reminder pills, and
    // future overlays (Omnibox/Peek) render above WebView2 while the live page card punches a transparent hole.
    rootVisual_->AddVisual(webVisual_.Get(), FALSE, nullptr);
    rootVisual_->AddVisual(chromeVisual_.Get(), TRUE, webVisual_.Get());
    if (SUCCEEDED(dcompDevice_->CreateRectangleClip(&webClip_)) && webClip_) {
        webVisual_->SetClip(webClip_.Get());
    }
    dcompTarget_->SetRoot(rootVisual_.Get());

    ensureGrainResources();
    ensureTextResources();

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    resizeSwapChain(std::max<LONG>(1, rc.right - rc.left), std::max<LONG>(1, rc.bottom - rc.top));
    return true;
}

void MainWindow::ensureGrainResources() {
    if (!d2dContext_ || grainBrush_) {
        return;
    }
    constexpr int tileSize = GlassBackdrop::defaultGrainTileSize;
    const auto pixels = GlassBackdrop::generateGrainTileBGRA(tileSize);
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        192.0f,
        192.0f); // 128px @ 192 DPI -> 64x64 DIP logical tile (Grain.tile 2x Retina parity)
    const D2D1_SIZE_U sz{static_cast<UINT32>(tileSize), static_cast<UINT32>(tileSize)};
    if (SUCCEEDED(d2dContext_->CreateBitmap(sz, pixels.data(), static_cast<UINT32>(tileSize * 4), &props, &grainBitmap_)) &&
        grainBitmap_) {
        const D2D1_BITMAP_BRUSH_PROPERTIES1 brushProps = D2D1::BitmapBrushProperties1(
            D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        d2dContext_->CreateBitmapBrush(grainBitmap_.Get(), &brushProps, nullptr, &grainBrush_);
    }
}

void MainWindow::ensureTextResources() {
    if (!dwriteFactory_) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(dwriteFactory_.GetAddressOf()));
    }
    if (dwriteFactory_ && !pillTextFormat_) {
        dwriteFactory_->CreateTextFormat(
            L"Segoe UI",
            nullptr,
            DWRITE_FONT_WEIGHT_MEDIUM,
            DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,
            13.0f,
            L"en-US",
            &pillTextFormat_);
        if (pillTextFormat_) {
            pillTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            pillTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
}

void MainWindow::resizeSwapChain(UINT width, UINT height) {
    if (!dxgiDevice_ || !d2dContext_ || !dcompDevice_) {
        return;
    }

    d2dContext_->SetTarget(nullptr);

    if (!swapChain_) {
        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
        if (FAILED(dxgiDevice_->GetAdapter(&adapter)) ||
            FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
            return;
        }
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        if (FAILED(factory->CreateSwapChainForComposition(d3dDevice_.Get(), &desc, nullptr, &swapChain_))) {
            return;
        }
        chromeVisual_->SetContent(swapChain_.Get());
    } else {
        swapChain_->ResizeBuffers(2, width, height, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
    }

    Microsoft::WRL::ComPtr<IDXGISurface> surface;
    if (SUCCEEDED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) {
        const UINT dpi = GetDpiForWindow(hwnd_);
        D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi),
            static_cast<float>(dpi));
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> target;
        if (SUCCEEDED(d2dContext_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &target))) {
            d2dContext_->SetTarget(target.Get());
            d2dContext_->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
        }
    }
}

void MainWindow::renderFrame() {
    if (!d2dContext_ || !swapChain_ || !dcompDevice_) {
        return;
    }

    const float scale = dpiScaleFor(hwnd_);
    const D2D1_SIZE_F size = d2dContext_->GetSize();
    const bool isDark = effectiveDark();
    if (tabManager_) tabManager_->setDarkUi(isDark);
    const bool glassPref = prefs_ ? prefs_->glass() : false;
    const double glassClear = prefs_ ? prefs_->glassClear() : 0.5;
    const double glassGrain = prefs_ ? prefs_->glassGrain() : 0.2;
    const bool glassy = GlassBackdrop::isGlassy(glassPref, fullScreen_.isAnyFullScreen());
    const bool asCards = effectiveAsCards();
    const bool sideMode = effectiveSidebarMode();
    const bool showCardFrame = effectiveShowCardFrame();

    const bool rightSide = prefs_ && prefs_->sidePosition() == design::SidebarPosition::Right;
    const float sideW = sideMode && !fullScreen_.isPageFullScreen()
                            ? design::pixelSnapF(static_cast<float>(sidebarWidth_.value()), scale)
                            : 0.0f;
    // Dedicated top frame strip (`36px` in sidebar mode; `52/36px` in top-strip mode) gives caption buttons
    // & address bar their own clean area above the page card; collapses to 0 in fullscreen unless revealed.
    const float topBar = !fullScreen_.isAnyFullScreen()
                             ? effectiveStripHeight()
                             : fullScreen_.revealInset();

    const engine::Tab* actTab = tabManager_ ? tabManager_->activeTab() : nullptr;
    const bool showBar = prefs_ && bookmarks_ &&
                         BookmarksBar::shouldShow(*prefs_, *bookmarks_, sideMode && !sidebarOpen_,
                                                  actTab ? actTab->isBlank() : true,
                                                  fullScreen_.isPageFullScreen());
    const float barH = showBar ? BookmarksBar::height : 0.0f;
    const float gap = showCardFrame ? design::Metrics::cardGap : 0.0f;
    const float topGap = topBar + barH;
    const float radius = showCardFrame ? design::Metrics::cardRadius : 0.0f;

    const float rawLeft = (rightSide ? 0.0f : sideW) + gap;
    const float rawRight = size.width - (rightSide ? sideW : 0.0f) - gap;
    const float cardLeft = design::pixelSnapF(rawLeft, scale);
    const float cardTop = design::pixelSnapF(topGap, scale);
    const float cardRight = design::pixelSnapF(std::max(cardLeft + 1.0f, rawRight), scale);
    const float cardBottom = design::pixelSnapF(std::max(cardTop + 1.0f, size.height - gap), scale);

    hasBookmarksBarDip_ = showBar && !fullScreen_.isPageFullScreen();
    lastBookmarksBarDip_ = D2D1::RectF(cardLeft, topBar, cardRight, topBar + barH);

    const D2D1_ROUNDED_RECT pageCard = D2D1::RoundedRect(
        D2D1::RectF(cardLeft, cardTop, cardRight, cardBottom), radius, radius);

    d2dContext_->BeginDraw();

    if (glassy) {
        d2dContext_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        const float tintA = GlassBackdrop::tintAlpha(glassClear);
        if (tintA > 0.001f) {
            Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> tintBrush;
            d2dContext_->CreateSolidColorBrush(toD2D(design::Palette::frame.resolve(isDark).withAlpha(tintA)), &tintBrush);
            if (tintBrush) {
                d2dContext_->FillRectangle(D2D1::RectF(0.0f, 0.0f, size.width, size.height), tintBrush.Get());
            }
        }
        const float grainA = GlassBackdrop::grainAlpha(glassGrain);
        if (grainA > 0.001f && grainBrush_) {
            grainBrush_->SetOpacity(grainA);
            d2dContext_->FillRectangle(D2D1::RectF(0.0f, 0.0f, size.width, size.height), grainBrush_.Get());
        }
    } else {
        d2dContext_->Clear(toD2D(GlassBackdrop::opaqueGroundColor(asCards, isDark)));
    }

    const bool hasLivePage = actTab && actTab->isWeb() && !actTab->isBlank() && !actTab->failureMessage().has_value();

    // Page card fill (punches transparent hole over webVisual_ when live page active) + stage overlay + crisp 1px border
    if (!fullScreen_.isPageFullScreen()) {
        Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> cardClipGeo;
        if (showCardFrame && radius > 0.0f && d2dFactory_) {
            d2dFactory_->CreateRoundedRectangleGeometry(pageCard, &cardClipGeo);
        }

        if (hasLivePage) {
            d2dContext_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
            Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> punchBrush;
            d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f), &punchBrush);
            if (punchBrush) {
                if (showCardFrame) {
                    d2dContext_->FillRoundedRectangle(pageCard, punchBrush.Get());
                } else {
                    d2dContext_->FillRectangle(pageCard.rect, punchBrush.Get());
                }
            }
            d2dContext_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
            if (tabManager_) {
                if (cardClipGeo) {
                    d2dContext_->PushLayer(D2D1::LayerParameters(pageCard.rect, cardClipGeo.Get()), nullptr);
                }
                pageStage_.renderOverlay(
                    d2dContext_.Get(),
                    dwriteFactory_.Get(),
                    pageCard.rect,
                    isDark,
                    tabManager_->activeTab());
                if (cardClipGeo) {
                    d2dContext_->PopLayer();
                }
            }
        } else {
            if (cardClipGeo) {
                d2dContext_->PushLayer(D2D1::LayerParameters(pageCard.rect, cardClipGeo.Get()), nullptr);
            } else {
                d2dContext_->PushAxisAlignedClip(pageCard.rect, D2D1_ANTIALIAS_MODE_ALIASED);
            }

            if (actTab && actTab->internalPage() && history_ && bookmarks_ && prefs_) {
                if (const auto ip = core::InternalPage::parse(actTab->internalPage()->url)) {
                    internalPageView_.render(d2dContext_.Get(), dwriteFactory_.Get(), pageCard.rect, *ip,
                                             *history_, *bookmarks_, *prefs_, favicons_.get(), isDark);
                }
            } else {
                if (prefs_) {
                    homeView_.renderBackdrop(d2dContext_.Get(), pageCard.rect, *prefs_, isDark);
                } else {
                    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> groundBrush;
                    d2dContext_->CreateSolidColorBrush(toD2D(design::Palette::ground.resolve(isDark)), &groundBrush);
                    if (groundBrush) d2dContext_->FillRectangle(pageCard.rect, groundBrush.Get());
                }
                if (prefs_ && bookmarks_ && (!actTab || actTab->isBlank())) {
                    homeView_.renderContent(
                        d2dContext_.Get(), dwriteFactory_.Get(), pageCard.rect, *prefs_, *bookmarks_,
                        favicons_.get(), true, !omniboxCtrl_ || omniboxCtrl_->typed().empty(),
                        actTab ? actTab->isPrivate() : false, isDark);
                }
            }

            if (tabManager_) {
                pageStage_.renderOverlay(
                    d2dContext_.Get(),
                    dwriteFactory_.Get(),
                    pageCard.rect,
                    isDark,
                    tabManager_->activeTab());
            }

            if (cardClipGeo) {
                d2dContext_->PopLayer();
            } else {
                d2dContext_->PopAxisAlignedClip();
            }
        }

        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> edgeBrush;
        const auto edgeCol = showCardFrame
                                 ? design::Palette::ink.resolve(isDark).withAlpha(design::CardEdge::edgeAlpha)
                                 : design::Palette::hairline.resolve(isDark);
        d2dContext_->CreateSolidColorBrush(toD2D(edgeCol), &edgeBrush);
        if (edgeBrush) {
            const float stroke = 1.0f / std::max(1.0f, scale);
            if (showCardFrame) {
                d2dContext_->DrawRoundedRectangle(pageCard, edgeBrush.Get(), stroke);
            } else {
                if (topGap > 0.0f) {
                    d2dContext_->DrawLine({cardLeft, cardTop}, {cardRight, cardTop}, edgeBrush.Get(), stroke);
                }
                if (sideW > 0.0f) {
                    const float xDiv = rightSide ? cardRight : cardLeft;
                    d2dContext_->DrawLine({xDiv, cardTop}, {xDiv, cardBottom}, edgeBrush.Get(), stroke);
                }
            }
        }
    } else {
        if (hasLivePage) {
            d2dContext_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
            d2dContext_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
            d2dContext_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
        } else {
            d2dContext_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f));
        }
        if (tabManager_) {
            pageStage_.renderOverlay(
                d2dContext_.Get(),
                dwriteFactory_.Get(),
                pageCard.rect,
                isDark,
                tabManager_->activeTab());
        }
    }

    if (hasBookmarksBarDip_ && bookmarks_) {
        bookmarksBar_.render(
            d2dContext_.Get(), dwriteFactory_.Get(), lastBookmarksBarDip_, *bookmarks_,
            favicons_.get(), prefs_ ? prefs_->bookmarksIconsOnly() : false, isDark,
            prefs_ ? prefs_->highContrastText() : false);
    }

    const bool showCaption = !fullScreen_.isPageFullScreen() &&
                             (!fullScreen_.isWindowFullScreen() || fullScreen_.isBarRevealed());
    hasAddressLineDip_ = false;
    if (showCaption) {
        const auto cl = CaptionButtons::computeLayout(size.width, effectiveStripHeight(), showCardFrame);
        drawCaptionButtons(cl, scale);

        if (shouldShowAddressLine()) {
            lastAddressLineDip_ = addressLineRectDip(size.width, effectiveStripHeight(), showCardFrame, sideW, rightSide);
            if ((lastAddressLineDip_.right - lastAddressLineDip_.left) >= 120.0f) {
                hasAddressLineDip_ = true;
                if (!omniboxCtrl_ || !omniboxCtrl_->isInlineEdit()) {
                    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> pillBr;
                    d2dContext_->CreateSolidColorBrush(toD2D(design::Palette::hover.resolve(isDark)), &pillBr);
                    if (pillBr) {
                        d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(lastAddressLineDip_, 9.0f, 9.0f), pillBr.Get());
                        ensureTextResources();
                        if (dwriteFactory_) {
                            Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt12;
                            dwriteFactory_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                             12.0f, L"", &fmt12);
                            if (fmt12) {
                                fmt12->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                                fmt12->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                                Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
                                dwriteFactory_->CreateEllipsisTrimmingSign(fmt12.Get(), &ellipsis);
                                DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                                fmt12->SetTrimming(&trimming, ellipsis.Get());
                                std::string disp = "Search or enter address";
                                bool isPlaceholder = true;
                                if (actTab && !actTab->url().empty()) {
                                    disp = actTab->url();
                                    isPlaceholder = false;
                                } else if (actTab && actTab->internalPage()) {
                                    disp = actTab->internalPage()->url;
                                    isPlaceholder = false;
                                }
                                const std::wstring wDisp = WindowTitle::utf8ToWide(disp);
                                pillBr->SetColor(toD2D(isPlaceholder ? design::Palette::faint.resolve(isDark)
                                                                     : design::Palette::muted.resolve(isDark)));
                                d2dContext_->DrawText(
                                    wDisp.c_str(), static_cast<UINT32>(wDisp.size()), fmt12.Get(),
                                    D2D1::RectF(lastAddressLineDip_.left + 10.0f, lastAddressLineDip_.top,
                                                lastAddressLineDip_.right - 10.0f, lastAddressLineDip_.bottom),
                                    pillBr.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                            }
                        }
                    }
                }
            }
        }
    }

    if (omniboxCtrl_ && omniboxCtrl_->isShowing() && prefs_) {
        const bool homeThemed = core::HomeTheme::isBehind(prefs_->homeTheme(), prefs_->homeThemeImage());
        const D2D1_RECT_F winDip = D2D1::RectF(0.0f, 0.0f, size.width, size.height);
        const std::optional<D2D1_RECT_F> inlineAnchor =
            (omniboxCtrl_->isInlineEdit() && hasAddressLineDip_)
                ? std::optional<D2D1_RECT_F>(lastAddressLineDip_)
                : std::nullopt;
        omniboxOverlay_.render(
            d2dContext_.Get(), dwriteFactory_.Get(), pageCard.rect, winDip, inlineAnchor,
            *omniboxCtrl_, *prefs_, favicons_.get(), isDark, homeThemed);
    }

    if (fullScreen_.reminderAlpha() > 0.001f) {
        drawReminderPill(size.width);
    }

    d2dContext_->EndDraw();
    swapChain_->Present(1, 0);

    lastCardDip_ = pageCard.rect;
    RECT wvBoundsPx{
        static_cast<LONG>(std::lround(pageCard.rect.left * scale)),
        static_cast<LONG>(std::lround(pageCard.rect.top * scale)),
        static_cast<LONG>(std::lround(pageCard.rect.right * scale)),
        static_cast<LONG>(std::lround(pageCard.rect.bottom * scale)),
    };
    lastCardBoundsPx_ = wvBoundsPx;
    if (webVisual_) {
        webVisual_->SetOffsetX(static_cast<float>(wvBoundsPx.left));
        webVisual_->SetOffsetY(static_cast<float>(wvBoundsPx.top));
    }
    if (webClip_) {
        const float wPx = static_cast<float>(std::max<LONG>(0, wvBoundsPx.right - wvBoundsPx.left));
        const float hPx = static_cast<float>(std::max<LONG>(0, wvBoundsPx.bottom - wvBoundsPx.top));
        const float rPx = radius * scale;
        webClip_->SetLeft(0.0f);
        webClip_->SetTop(0.0f);
        webClip_->SetRight(wPx);
        webClip_->SetBottom(hPx);
        webClip_->SetTopLeftRadiusX(rPx);
        webClip_->SetTopLeftRadiusY(rPx);
        webClip_->SetTopRightRadiusX(rPx);
        webClip_->SetTopRightRadiusY(rPx);
        webClip_->SetBottomLeftRadiusX(rPx);
        webClip_->SetBottomLeftRadiusY(rPx);
        webClip_->SetBottomRightRadiusX(rPx);
        webClip_->SetBottomRightRadiusY(rPx);
    }
    if (tabManager_) {
        pageStage_.syncLayout(*tabManager_, wvBoundsPx);
    }
    dcompDevice_->Commit();
}

void MainWindow::drawCaptionButtons(const CaptionLayout& layout, float dpiScale) {
    const bool isDark = effectiveDark();
    const float stroke = 1.0f / std::max(1.0f, dpiScale);

    auto drawOne = [&](CaptionButton kind, const CaptionRect& r) {
        const bool hovered = captionButtons_.hovered() == kind;
        const bool pressed = captionButtons_.pressed() == kind;
        const auto bg = CaptionButtons::backgroundColor(kind, hovered, pressed, isDark);
        if (bg.a > 0.001f) {
            Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> bgBrush;
            d2dContext_->CreateSolidColorBrush(toD2D(bg), &bgBrush);
            if (bgBrush) {
                const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
                    D2D1::RectF(r.left + 2.0f, r.top + 3.0f, r.right - 2.0f, r.bottom - 3.0f), 6.0f, 6.0f);
                d2dContext_->FillRoundedRectangle(rr, bgBrush.Get());
            }
        }

        const auto fg = CaptionButtons::foregroundColor(kind, hovered, isDark, windowActive_);
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> fgBrush;
        d2dContext_->CreateSolidColorBrush(toD2D(fg), &fgBrush);
        if (!fgBrush) {
            return;
        }

        const float cx = (r.left + r.right) * 0.5f;
        const float cy = (r.top + r.bottom) * 0.5f;
        const float half = CaptionButtons::glyphSizeDip * 0.5f;

        if (kind == CaptionButton::Minimize) {
            const float y = design::pixelSnapF(cy, dpiScale);
            d2dContext_->DrawLine({cx - half, y}, {cx + half, y}, fgBrush.Get(), stroke);
        } else if (kind == CaptionButton::Maximize) {
            if (IsZoomed(hwnd_)) {
                const D2D1_RECT_F front = D2D1::RectF(cx - half + 1.0f, cy - half + 2.0f, cx + half - 1.0f, cy + half);
                d2dContext_->DrawRectangle(front, fgBrush.Get(), stroke);
                d2dContext_->DrawLine({front.left + 2.0f, front.top - 2.0f}, {front.right + 2.0f, front.top - 2.0f}, fgBrush.Get(), stroke);
                d2dContext_->DrawLine({front.right + 2.0f, front.top - 2.0f}, {front.right + 2.0f, front.bottom - 2.0f}, fgBrush.Get(), stroke);
            } else {
                const D2D1_RECT_F sq = D2D1::RectF(cx - half + 0.5f, cy - half + 0.5f, cx + half - 0.5f, cy + half - 0.5f);
                d2dContext_->DrawRectangle(sq, fgBrush.Get(), stroke);
            }
        } else if (kind == CaptionButton::Close) {
            d2dContext_->DrawLine({cx - half + 0.5f, cy - half + 0.5f}, {cx + half - 0.5f, cy + half - 0.5f}, fgBrush.Get(), stroke);
            d2dContext_->DrawLine({cx + half - 0.5f, cy - half + 0.5f}, {cx - half + 0.5f, cy + half - 0.5f}, fgBrush.Get(), stroke);
        }
    };

    drawOne(CaptionButton::Minimize, layout.minimize);
    drawOne(CaptionButton::Maximize, layout.maximize);
    drawOne(CaptionButton::Close, layout.close);
}

void MainWindow::drawReminderPill(float clientWidthDip) {
    ensureTextResources();
    if (!dwriteFactory_ || !pillTextFormat_) {
        return;
    }

    const float alpha = fullScreen_.reminderAlpha();
    const std::wstring prefix = L"Press";
    const std::wstring keycap = L"Esc";
    const std::wstring suffix = L"again to exit full screen";

    auto measureW = [&](const std::wstring& s) -> float {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> l;
        dwriteFactory_->CreateTextLayout(s.c_str(), static_cast<UINT32>(s.size()), pillTextFormat_.Get(),
                                         500.0f, FullScreenController::reminderHeightDip, &l);
        DWRITE_TEXT_METRICS m{};
        if (l) l->GetMetrics(&m);
        return m.width;
    };

    const float wPrefix = measureW(prefix);
    const float wKey = measureW(keycap) + 12.0f;
    const float wSuffix = measureW(suffix);
    const float gap = 6.0f;
    const float contentW = wPrefix + gap + wKey + gap + wSuffix;

    const auto pill = FullScreenController::layoutReminderPill(clientWidthDip, contentW, alpha);

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> bgBrush;
    d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, pill.bgAlpha), &bgBrush);
    if (bgBrush) {
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(pill.x, pill.y, pill.x + pill.width, pill.y + pill.height),
            pill.cornerRadius, pill.cornerRadius);
        d2dContext_->FillRoundedRectangle(rr, bgBrush.Get());
    }

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> textBrush;
    d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha), &textBrush);
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> keyBgBrush;
    d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f * alpha), &keyBgBrush);
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> keyBorderBrush;
    d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f * alpha), &keyBorderBrush);

    auto drawSegment = [&](const std::wstring& s, float x, float w) {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> l;
        dwriteFactory_->CreateTextLayout(s.c_str(), static_cast<UINT32>(s.size()), pillTextFormat_.Get(),
                                         w, pill.height, &l);
        if (l && textBrush) {
            d2dContext_->DrawTextLayout(D2D1::Point2F(x, pill.y), l.Get(), textBrush.Get());
        }
    };

    float curX = pill.x + FullScreenController::reminderHorizontalPadDip;
    drawSegment(prefix, curX, wPrefix);
    curX += wPrefix + gap;

    const D2D1_ROUNDED_RECT keyRect = D2D1::RoundedRect(
        D2D1::RectF(curX, pill.y + 6.0f, curX + wKey, pill.y + pill.height - 6.0f), 5.0f, 5.0f);
    if (keyBgBrush) d2dContext_->FillRoundedRectangle(keyRect, keyBgBrush.Get());
    if (keyBorderBrush) d2dContext_->DrawRoundedRectangle(keyRect, keyBorderBrush.Get(), 1.0f);
    drawSegment(keycap, curX, wKey);
    curX += wKey + gap;

    drawSegment(suffix, curX, wSuffix);
}

void MainWindow::syncFromPreferences(bool immediate) {
    if (!prefs_) {
        return;
    }
    scrollbars_.setFade(prefs_->scrollbarsFade());

    const bool sideMode = effectiveSidebarMode();
    if (!sideMode) {
        sidebarOpen_ = false;
    } else if (!lastSidebarPref_) {
        sidebarOpen_ = !prefs_->sideHides();
    }
    lastSidebarPref_ = sideMode;

    const double targetW = (sideMode && sidebarOpen_) ? prefs_->columnWidth() : 0.0;
    if (immediate) {
        sidebarWidth_.snap(targetW);
    } else {
        sidebarWidth_.setTarget(targetW, currentMotionPolicy());
        ensureAnimTimer();
    }
}

void MainWindow::updateThemeBackdrop() {
    if (!hwnd_) {
        return;
    }
    const bool isDark = effectiveDark();
    if (tabManager_) tabManager_->setDarkUi(isDark);
    const bool glassPref = prefs_ ? prefs_->glass() : false;
    const design::GlassStyle style = prefs_ ? prefs_->glassStyle() : design::GlassStyle::Frosted;
    const bool glassy = GlassBackdrop::isGlassy(glassPref, fullScreen_.isAnyFullScreen());
    const BackdropKind kind = GlassBackdrop::selectBackdropKind(glassy, style, GlassBackdrop::windowsBuildNumber());
    if (backdropInitialized_ && kind == appliedBackdrop_ && isDark == appliedDark_) {
        return;
    }
    backdropInitialized_ = true;
    appliedBackdrop_ = kind;
    appliedDark_ = isDark;
    GlassBackdrop::applyToWindow(hwnd_, isDark, kind, GlassBackdrop::opaqueGroundColor(effectiveAsCards(), isDark));
}

void MainWindow::toggleSidebar() {
    if (!effectiveSidebarMode()) {
        return;
    }
    sidebarOpen_ = !sidebarOpen_;
    const double target = sidebarOpen_ ? (prefs_ ? prefs_->columnWidth() : design::Metrics::sideDefault) : 0.0;
    sidebarWidth_.setTarget(target, currentMotionPolicy());
    ensureAnimTimer();
    scheduleSaveFrame();
}

void MainWindow::scheduleSaveFrame() {
    if (hwnd_ && !fullScreen_.isWindowFullScreen()) {
        SetTimer(hwnd_, kSaveFrameTimerId, 1000, nullptr);
    }
}

void MainWindow::saveFrameNow(bool syncNow) const {
    if (!hwnd_ || !IsWindow(hwnd_)) {
        return;
    }
    WINDOWPLACEMENT wp{sizeof(WINDOWPLACEMENT)};
    if (!GetWindowPlacement(hwnd_, &wp)) {
        return;
    }
    const RECT& n = wp.rcNormalPosition;
    // WINDOWPLACEMENT::rcNormalPosition uses workspace coords; convert to screen coords to match CreateWindowExW.
    LONG offX = 0;
    LONG offY = 0;
    RECT normalScreenTest = n;
    if (HMONITOR mon = MonitorFromRect(&normalScreenTest, MONITOR_DEFAULTTONEAREST)) {
        MONITORINFO mi{sizeof(MONITORINFO)};
        if (GetMonitorInfoW(mon, &mi)) {
            offX = mi.rcWork.left - mi.rcMonitor.left;
            offY = mi.rcWork.top - mi.rcMonitor.top;
        }
    }
    WindowRect rect{n.left + offX, n.top + offY, n.right - n.left, n.bottom - n.top, IsZoomed(hwnd_) != FALSE};
    if (!WindowFrame::isValid(rect)) {
        return;
    }
    WindowRecord rec;
    rec.id = windowId_;
    rec.frame = rect;
    rec.space = activeSpaceId_;
    if (!sidebarOpen_) {
        rec.folded = true;
    }
    const auto file = core::Store::file(L"windows.json");
    const auto existing = WindowFrame::loadRecords(file);
    const auto merged = WindowFrame::carried({rec}, existing);
    WindowFrame::saveRecords(file, merged, syncNow);
}

void MainWindow::ensureAnimTimer() {
    if (hwnd_) {
        QueryPerformanceCounter(&lastTick_);
        const auto policy = currentMotionPolicy();
        const auto fp = prefs_ ? prefs_->fastPages() : design::FastPages::Never;
        const auto mode = engine::FrameRatePolicy::parseMode(design::toString(fp));
        const bool fast = !policy.reduced() &&
                          engine::FrameRatePolicy::shouldAllowFastFrames(
                              mode, engine::FrameRatePolicy::isOnAcPower());
        SetTimer(hwnd_, kAnimTimerId, fast ? 8u : 16u, nullptr);
    }
}

void MainWindow::stepAnimations() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const double dt = static_cast<double>(now.QuadPart - lastTick_.QuadPart) /
                      static_cast<double>(qpcFreq_.QuadPart);
    lastTick_ = now;

    const auto policy = currentMotionPolicy();
    const bool sideAnim = sidebarWidth_.step(dt, policy);
    const bool fsAnim = fullScreen_.tick(dt, effectiveStripHeight(), policy);
    const bool stageAnim = pageStage_.tickAnimations(dt, policy, tabManager_ ? tabManager_->activeTab() : nullptr);
    bool omniAnim = false;
    if (omniboxCtrl_) {
        omniboxOverlay_.tick(dt, policy, *omniboxCtrl_);
        omniAnim = omniboxOverlay_.needsTick(*omniboxCtrl_);
    }
    const bool ipBlink = internalPageView_.tick(dt, policy.reduced());
    const bool ipNeedsTick = internalPageView_.needsTick();
    const bool homeBlink = homeView_.tick(dt, policy.reduced());
    const bool homeNeedsTick = homeView_.needsTick();
    if (!sideAnim && !fsAnim && !stageAnim && !omniAnim && !ipNeedsTick && !homeNeedsTick) {
        KillTimer(hwnd_, kAnimTimerId);
    }
    if (sideAnim || fsAnim || stageAnim || omniAnim || ipBlink || homeBlink) {
        renderFrame();
    }
}

void MainWindow::enqueueUiTask(std::function<void()> fn) {
    if (!fn || !hwnd_ || !IsWindow(hwnd_)) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(dispatchMutex_);
        dispatchQueue_.push_back(std::move(fn));
    }
    PostMessageW(hwnd_, kMsgDispatch, 0, 0);
}

void MainWindow::drainUiTasks() {
    std::vector<std::function<void()>> batch;
    {
        std::lock_guard<std::mutex> lock(dispatchMutex_);
        batch.swap(dispatchQueue_);
    }
    for (auto& fn : batch) {
        if (fn) fn();
    }
}

void MainWindow::syncWindowTitleSoon() {
    const engine::Tab* act = tabManager_ ? tabManager_->activeTab() : nullptr;
    if (!act) {
        windowTitle_.scheduleSoon("", std::nullopt, false);
    } else {
        const auto host = engine::DNSRetryPolicy::parseUrl(act->url()).hostLower;
        const std::string page = act->title().empty() ? act->label() : act->title();
        windowTitle_.scheduleSoon(page, act->customName(), act->isPrivate(), WindowTitle::Clock::now(), host);
    }
    if (hwnd_) {
        SetTimer(hwnd_, kTitleTimerId, 260, nullptr);
    }
}

void MainWindow::syncActiveTabMode() {
    if (!omniboxCtrl_ || !tabManager_) return;
    const engine::Tab* act = tabManager_->activeTab();
    if (act && act->isBlank()) {
        omniboxCtrl_->openBlank();
        omniboxOverlay_.setFocused(true);
        omniboxOverlay_.syncFromController(*omniboxCtrl_, false);
        if (hwnd_) SetFocus(hwnd_);
    } else if (omniboxCtrl_->mode() == engine::OmniboxController::FieldMode::Blank) {
        omniboxCtrl_->dismiss();
        omniboxOverlay_.setFocused(false);
    }
    homeView_.clearFocus();
    if (omniboxOverlay_.needsTick(*omniboxCtrl_)) ensureAnimTimer();
}

bool MainWindow::shouldShowAddressLine() const noexcept {
    // Show top AddressLine until explicitly disabled ("address.shown" = false) or until G5 TabBar renders active URLs.
    return !prefs_ || prefs_->addressLine() || !prefs_->store().contains("address.shown");
}

D2D1_RECT_F MainWindow::addressLineRectDip(float clientW, float stripH, bool showCardFrame,
                                           float sideW, bool rightSide) const noexcept {
    const auto cl = CaptionButtons::computeLayout(clientW, stripH, showCardFrame);
    const float leftBound = (!rightSide && sideW > 0.0f) ? (sideW + 12.0f) : 12.0f;
    const float rightBound = std::min(
        cl.minimize.left - 12.0f,
        (rightSide && sideW > 0.0f) ? (clientW - sideW - 12.0f) : (cl.minimize.left - 12.0f));
    const float maxW = std::max(0.0f, rightBound - leftBound);
    // Match `Toolbar.swift` generous room across top strip rather than narrow tab-strip chip.
    const float wPref = (prefs_ && prefs_->addressWidth() == design::AddressWidth::Medium) ? 740.0f : 600.0f;
    const float w = std::min(wPref, maxW);
    const float h = std::min(26.0f, std::max(18.0f, stripH - 8.0f));
    const float cardCenter = (!rightSide ? sideW : 0.0f) + (clientW - sideW) * 0.5f;
    const float left = std::clamp(cardCenter - w * 0.5f, leftBound, std::max(leftBound, rightBound - w));
    const float top = (stripH - h) * 0.5f;
    return D2D1::RectF(left, top, left + w, top + h);
}

void MainWindow::openUrlFromChrome(const std::string& url, bool background, bool foreground) {
    if (!tabManager_ || url.empty()) return;
    if (const auto ip = core::InternalPage::parse(url)) {
        tabManager_->openInternalPage(*ip, background);
        return;
    }
    const engine::Tab* act = tabManager_->activeTab();
    const bool actIsBlank = act && act->isBlank() && !act->pinId().has_value();
    if (!background && act && (actIsBlank || (act->internalPage() && act->internalPage()->kind == "bookmarks"))) {
        tabManager_->navigate(act->id(), url);
    } else if (background) {
        engine::NewTabOptions opts;
        opts.select = foreground;
        opts.openerTabId = act ? act->id() : 0;
        if (act) opts.isPrivate = act->isPrivate();
        tabManager_->newTab(url, opts);
    } else {
        tabManager_->navigate(tabManager_->activeTabId(), url);
    }
}

void MainWindow::executeAddressCommand(const core::AddressCommand& cmd) {
    if (!tabManager_) return;
    if (const std::string ipUrl = cmd.internalUrl(); !ipUrl.empty()) {
        if (const auto ip = core::InternalPage::parse(ipUrl)) {
            tabManager_->openInternalPage(*ip, false);
        }
        return;
    }
    if (cmd.id == "file.newTab") {
        tabManager_->newTab("", {.select = true});
    } else if (cmd.id == "file.newPrivateTab") {
        tabManager_->newTab("", {.select = true, .isPrivate = true});
    } else if (cmd.id == "file.closeTab") {
        tabManager_->closeTab(tabManager_->activeTabId());
    } else if (cmd.id == "file.reopen") {
        tabManager_->reopenClosedTab();
    } else if (cmd.id == "view.sidebar") {
        if (prefs_) {
            prefs_->setSidebar(!prefs_->sidebar());
            if (prefs_->sidebar()) sidebarOpen_ = true;
            syncFromPreferences(false);
            updateThemeBackdrop();
        }
    } else if (cmd.id == "view.bookmarksBar" && prefs_) {
        prefs_->setBookmarksBar(!prefs_->bookmarksBar());
    } else if (cmd.id == "view.addressBar" && prefs_) {
        prefs_->setAddressLine(!shouldShowAddressLine());
    } else if (cmd.id == "view.zoomIn") {
        tabManager_->zoomIn(tabManager_->activeTabId());
    } else if (cmd.id == "view.zoomOut") {
        tabManager_->zoomOut(tabManager_->activeTabId());
    } else if (cmd.id == "view.zoomReset") {
        tabManager_->resetZoom(tabManager_->activeTabId());
    } else if (cmd.id == "tabs.mute") {
        tabManager_->toggleMute(tabManager_->activeTabId());
    } else if (cmd.id == "bookmarks.add" && bookmarks_) {
        if (const auto* act = tabManager_->activeTab(); act && !act->isBlank() && core::History::isWeb(act->url())) {
            bookmarks_->addCurrent(act->label(), act->url());
        }
    } else if (cmd.id == "history.clearData") {
        if (const auto ip = core::InternalPage::parse("search://history")) {
            tabManager_->openInternalPage(*ip, false);
            internalPageView_.setClearingModalOpen(true);
        }
    }
    renderFrame();
}

void MainWindow::executeSubmitAction(const engine::SubmitAction& action) {
    if (!tabManager_ || !omniboxCtrl_) return;
    switch (action.type) {
    case engine::SubmitAction::Type::Refused:
        ensureAnimTimer();
        renderFrame();
        return;
    case engine::SubmitAction::Type::SwitchTab:
        omniboxCtrl_->dismiss();
        omniboxOverlay_.setFocused(false);
        tabManager_->selectTab(action.tabId);
        return;
    case engine::SubmitAction::Type::RunCommand:
        omniboxCtrl_->dismiss();
        omniboxOverlay_.setFocused(false);
        if (action.command) executeAddressCommand(*action.command);
        return;
    case engine::SubmitAction::Type::ShowInternalPage:
        omniboxCtrl_->dismiss();
        omniboxOverlay_.setFocused(false);
        if (action.internalPage) tabManager_->openInternalPage(*action.internalPage, action.aside);
        return;
    case engine::SubmitAction::Type::ExternalApp: {
        omniboxCtrl_->dismiss();
        omniboxOverlay_.setFocused(false);
        const std::wstring wUrl = WindowTitle::utf8ToWide(action.url);
        ShellExecuteW(hwnd_, L"open", wUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    case engine::SubmitAction::Type::Navigate:
        omniboxCtrl_->dismiss();
        omniboxOverlay_.setFocused(false);
        if (action.aside) {
            engine::NewTabOptions opts;
            opts.select = action.front;
            if (const auto* act = tabManager_->activeTab()) {
                opts.openerTabId = act->id();
                opts.isPrivate = act->isPrivate();
            }
            tabManager_->newTab(action.url, opts);
        } else {
            tabManager_->navigate(tabManager_->activeTabId(), action.url);
        }
        return;
    }
}

OmniboxOverlay::Callbacks MainWindow::makeOmniboxCallbacks() {
    OmniboxOverlay::Callbacks cb;
    cb.onSubmitAction = [this](const engine::SubmitAction& act) { executeSubmitAction(act); };
    cb.onDismissed = [this]() {
        if (omniboxCtrl_) omniboxCtrl_->dismiss();
        syncActiveTabMode();
        if (!omniboxCtrl_ || !omniboxCtrl_->isShowing()) {
            omniboxOverlay_.setFocused(false);
            if (tabManager_) {
                if (auto* host = tabManager_->activeHost()) host->moveFocus(true);
            }
        }
        renderFrame();
    };
    cb.onFocusHomeTiles = [this]() {
        if (homeView_.focusFirstTile()) {
            omniboxOverlay_.setFocused(false);
            SetFocus(hwnd_);
            renderFrame();
        }
    };
    cb.onInvalidate = [this]() {
        if (omniboxCtrl_ && omniboxOverlay_.needsTick(*omniboxCtrl_)) ensureAnimTimer();
        renderFrame();
    };
    return cb;
}

BookmarksBar::Callbacks MainWindow::makeBookmarksBarCallbacks() {
    BookmarksBar::Callbacks cb;
    cb.onOpenUrl = [this](const std::string& url, bool background, bool foreground) {
        openUrlFromChrome(url, background, foreground);
    };
    cb.onOpenAll = [this](const std::vector<std::string>& urls, bool) {
        for (const auto& u : urls) {
            openUrlFromChrome(u, true, false);
        }
    };
    cb.onOpenSpecial = [this](const std::string& url, bool isPrivate, bool) {
        if (tabManager_) {
            tabManager_->newTab(url, {.select = true, .isPrivate = isPrivate});
        }
    };
    cb.onShowBookmarksPage = [this]() {
        if (tabManager_) {
            if (const auto ip = core::InternalPage::parse("search://bookmarks")) {
                tabManager_->openInternalPage(*ip, false);
            }
        }
    };
    return cb;
}

HomeView::Callbacks MainWindow::makeHomeViewCallbacks() {
    HomeView::Callbacks cb;
    cb.onOpenUrl = [this](const std::string& url, bool background) {
        openUrlFromChrome(url, background, !background);
    };
    cb.onReturnFocusToOmnibox = [this]() {
        omniboxOverlay_.setFocused(true);
        SetFocus(hwnd_);
        ensureAnimTimer();
        renderFrame();
    };
    cb.onInvalidate = [this]() { renderFrame(); };
    return cb;
}

InternalPageView::Callbacks MainWindow::makeInternalPageCallbacks() {
    InternalPageView::Callbacks cb;
    cb.onOpenUrl = [this](const std::string& url, bool background) {
        openUrlFromChrome(url, background, !background);
    };
    cb.onHistoryCleared = [this]() {
        if (siteSearch_) siteSearch_->forget();
        if (favicons_) favicons_->clearAll();
    };
    cb.onClearCache = [this]() {
        if (favicons_) favicons_->clearAll();
    };
    cb.onClearCookies = []() {
        // Handled per-profile via WebView2 cookie manager in G5 Privacy
    };
    cb.onRequestImportBookmarks = [this]() {
        if (!bookmarks_ || !hwnd_) return;
        wchar_t fileBuf[MAX_PATH]{};
        OPENFILENAMEW ofn{sizeof(OPENFILENAMEW)};
        ofn.hwndOwner = hwnd_;
        ofn.lpstrFilter = L"Bookmarks HTML (*.html;*.htm)\0*.html;*.htm\0All Files (*.*)\0*.*\0";
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (GetOpenFileNameW(&ofn)) {
            std::ifstream in(fileBuf, std::ios::binary);
            if (in) {
                std::string html((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                bookmarks_->importNetscapeHtml(html, "Imported");
                renderFrame();
            }
        }
    };
    cb.onInvalidate = [this]() { renderFrame(); };
    return cb;
}

bool MainWindow::handleShortcutKey(UINT vk, bool isRepeat) {
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;

    if (bookmarks_ && tabManager_ && !alt && homeView_.editor().open) {
        const auto* act = tabManager_->activeTab();
        if (homeView_.handleKeyDown(hwnd_, vk, ctrl, shift, alt, *bookmarks_, act ? act->isPrivate() : false,
                                    makeHomeViewCallbacks())) {
            if (homeView_.needsTick()) ensureAnimTimer();
            renderFrame();
            return true;
        }
    }
    if (bookmarks_ && tabManager_ && homeView_.focusedChipIndex().has_value()) {
        const auto* act = tabManager_->activeTab();
        if (homeView_.handleKeyDown(vk, ctrl, alt, *bookmarks_, act ? act->isPrivate() : false, makeHomeViewCallbacks())) {
            renderFrame();
            return true;
        }
    }
    const bool omniOverlayActive = omniboxCtrl_ && omniboxCtrl_->isOverlay() && omniboxOverlay_.isFocused();
    if (tabManager_ && !omniOverlayActive) {
        const auto* act = tabManager_->activeTab();
        if (act && act->internalPage() && !alt &&
            (internalPageView_.isHuntFocused() || (vk == VK_ESCAPE && internalPageView_.isClearingModalOpen()))) {
            if (internalPageView_.handleKeyDown(hwnd_, vk, ctrl, shift, makeInternalPageCallbacks())) {
                if (internalPageView_.needsTick()) ensureAnimTimer();
                return true;
            }
        }
    }

    if (ctrl && shift && vk == 'S') {
        if (prefs_) {
            prefs_->setSidebar(!prefs_->sidebar());
            if (prefs_->sidebar()) sidebarOpen_ = true;
            syncFromPreferences(false);
            updateThemeBackdrop();
            renderFrame();
        }
        return true;
    }
    if (ctrl && !shift && vk == 'S') {
        toggleSidebar();
        return true;
    }
    if (ctrl && !shift && vk == 'Q') {
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        return true;
    }
    if (ctrl && !shift && vk == 'T') {
        if (isRepeat) return true;
        if (omniboxCtrl_ && tabManager_) {
            const auto* act = tabManager_->activeTab();
            if (prefs_ && prefs_->floatingNewTab() && act && !act->isBlank()) {
                omniboxCtrl_->toggleNewTab();
                omniboxOverlay_.setFocused(omniboxCtrl_->isShowing());
                if (omniboxCtrl_->isShowing()) {
                    omniboxOverlay_.syncFromController(*omniboxCtrl_, false);
                    SetFocus(hwnd_);
                    ensureAnimTimer();
                } else if (auto* host = tabManager_->activeHost()) {
                    host->moveFocus(true);
                }
                renderFrame();
            } else {
                tabManager_->newTab("", {.select = true});
                syncActiveTabMode();
                renderFrame();
            }
        }
        return true;
    }
    if (ctrl && shift && vk == 'T') {
        if (tabManager_) tabManager_->reopenClosedTab();
        return true;
    }
    if (ctrl && !shift && vk == 'K') {
        if (omniboxCtrl_) {
            omniboxCtrl_->toggleSwitcher();
            omniboxOverlay_.setFocused(omniboxCtrl_->isShowing());
            if (omniboxCtrl_->isShowing()) {
                omniboxOverlay_.syncFromController(*omniboxCtrl_, false);
                SetFocus(hwnd_);
                ensureAnimTimer();
            }
            renderFrame();
        }
        return true;
    }
    if (ctrl && !shift && (vk == 'H' || vk == 'Y')) {
        if (tabManager_) {
            if (const auto ip = core::InternalPage::parse("search://history")) {
                tabManager_->openInternalPage(*ip, false);
            }
        }
        return true;
    }
    if (ctrl && shift && vk == VK_DELETE) {
        if (tabManager_) {
            if (const auto ip = core::InternalPage::parse("search://history")) {
                tabManager_->openInternalPage(*ip, false);
                internalPageView_.setClearingModalOpen(true);
                renderFrame();
            }
        }
        return true;
    }
    if (ctrl && !shift && vk == 'D') {
        if (bookmarks_ && tabManager_) {
            if (const auto* act = tabManager_->activeTab(); act && core::History::isWeb(act->url())) {
                bookmarks_->addCurrent(act->label(), act->url());
                renderFrame();
            }
        }
        return true;
    }
    if (ctrl && shift && vk == 'B') {
        if (bookmarks_ && tabManager_) {
            if (const auto* act = tabManager_->activeTab(); act && core::History::isWeb(act->url())) {
                bookmarks_->addCurrent(act->label(), act->url());
            } else if (const auto ip = core::InternalPage::parse("search://bookmarks")) {
                tabManager_->openInternalPage(*ip, false);
            }
            renderFrame();
        }
        return true;
    }
    if (ctrl && shift && vk == 'C') {
        if (tabManager_) {
            if (const auto* act = tabManager_->activeTab(); act && !act->url().empty() && OpenClipboard(hwnd_)) {
                EmptyClipboard();
                const std::wstring w = WindowTitle::utf8ToWide(act->url());
                const SIZE_T bytes = (w.size() + 1) * sizeof(wchar_t);
                if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                    if (void* ptr = GlobalLock(mem)) {
                        std::memcpy(ptr, w.c_str(), bytes);
                        GlobalUnlock(mem);
                        SetClipboardData(CF_UNICODETEXT, mem);
                    } else {
                        GlobalFree(mem);
                    }
                }
                CloseClipboard();
            }
        }
        return true;
    }
    if (ctrl && shift && vk == 'V') {
        if (tabManager_ && OpenClipboard(hwnd_)) {
            HANDLE h = GetClipboardData(CF_UNICODETEXT);
            if (h) {
                if (const auto* ptr = static_cast<const wchar_t*>(GlobalLock(h))) {
                    const int needed = WideCharToMultiByte(CP_UTF8, 0, ptr, -1, nullptr, 0, nullptr, nullptr);
                    std::string utf8;
                    if (needed > 1) {
                        utf8.resize(static_cast<size_t>(needed - 1));
                        WideCharToMultiByte(CP_UTF8, 0, ptr, -1, utf8.data(), needed - 1, nullptr, nullptr);
                    }
                    GlobalUnlock(h);
                    if (const auto url = core::Address::url(core::Fuzzy::trimWhitespace(utf8))) {
                        CloseClipboard();
                        tabManager_->navigate(tabManager_->activeTabId(), *url);
                        return true;
                    }
                }
            }
            CloseClipboard();
        }
        return false;
    }
    if (ctrl && !shift && vk == VK_OEM_COMMA) {
        if (tabManager_) {
            if (const auto ip = core::InternalPage::parse("search://settings")) {
                tabManager_->openInternalPage(*ip, false);
            }
        }
        return true;
    }
    if (ctrl && shift && vk == 'N') {
        if (tabManager_) {
            tabManager_->newTab("", {.select = true, .isPrivate = true});
            syncActiveTabMode();
            renderFrame();
        }
        return true;
    }
    if ((ctrl && !shift && vk == 'L') || (alt && !ctrl && vk == 'D')) {
        if (omniboxCtrl_) {
            if (omniboxCtrl_->mode() == engine::OmniboxController::FieldMode::ThisTab && omniboxCtrl_->isOverlay()) {
                omniboxCtrl_->dismiss();
                omniboxOverlay_.setFocused(false);
                if (tabManager_) {
                    if (auto* host = tabManager_->activeHost()) host->moveFocus(true);
                }
            } else {
                omniboxCtrl_->openThisTab(false);
                omniboxOverlay_.setFocused(true);
                omniboxOverlay_.syncFromController(*omniboxCtrl_, true);
                SetFocus(hwnd_);
                ensureAnimTimer();
            }
            renderFrame();
        }
        return true;
    }
    if (ctrl && !shift && vk == 'W') {
        if (tabManager_) tabManager_->closeTab(tabManager_->activeTabId());
        return true;
    }
    if ((ctrl && !shift && vk == 'R') || vk == VK_F5) {
        if (tabManager_) tabManager_->reload(tabManager_->activeTabId());
        return true;
    }
    if (ctrl && !shift && vk == 'M') {
        if (tabManager_) tabManager_->toggleMute(tabManager_->activeTabId());
        return true;
    }
    if (alt && vk == VK_LEFT) {
        if (tabManager_) tabManager_->goBack(tabManager_->activeTabId(), false);
        return true;
    }
    if (alt && vk == VK_RIGHT) {
        if (tabManager_) tabManager_->goForward(tabManager_->activeTabId());
        return true;
    }
    if (ctrl && (vk == VK_OEM_PLUS || vk == VK_ADD)) {
        if (tabManager_) tabManager_->zoomIn(tabManager_->activeTabId());
        return true;
    }
    if (ctrl && (vk == VK_OEM_MINUS || vk == VK_SUBTRACT)) {
        if (tabManager_) tabManager_->zoomOut(tabManager_->activeTabId());
        return true;
    }
    if (ctrl && (vk == '0' || vk == VK_NUMPAD0)) {
        if (tabManager_) tabManager_->resetZoom(tabManager_->activeTabId());
        return true;
    }
    if (ctrl && vk == VK_TAB) {
        if (tabManager_) tabManager_->selectRelative(shift ? -1 : 1);
        return true;
    }
    if (ctrl && !shift && !alt && vk >= '1' && vk <= '9') {
        if (tabManager_) {
            const size_t idx = (vk == '9')
                                   ? (tabManager_->tabs().empty() ? 0 : tabManager_->tabs().size() - 1)
                                   : static_cast<size_t>(vk - '1');
            tabManager_->selectIndex(idx);
        }
        return true;
    }
    if (vk == VK_F11) {
        fullScreen_.toggleWindowFullScreen(hwnd_);
        updateThemeBackdrop();
        renderFrame();
        return true;
    }
    if (vk == VK_ESCAPE) {
        if (omniboxCtrl_ && omniboxCtrl_->isShowing()) {
            const auto esc = omniboxCtrl_->stepEscape();
            if (esc == engine::EscapeOutcome::ClearedSelection ||
                esc == engine::EscapeOutcome::ClearedBlankTyped ||
                esc == engine::EscapeOutcome::UnlockedSiteChip) {
                omniboxOverlay_.syncFromController(*omniboxCtrl_, false);
            } else {
                const bool stillBlank = tabManager_ && tabManager_->activeTab() && tabManager_->activeTab()->isBlank();
                if (stillBlank) {
                    omniboxCtrl_->openBlank();
                    omniboxOverlay_.setFocused(true);
                    omniboxOverlay_.syncFromController(*omniboxCtrl_, false);
                } else {
                    omniboxOverlay_.setFocused(false);
                    if (tabManager_) {
                        if (auto* host = tabManager_->activeHost()) host->moveFocus(true);
                    }
                }
            }
            renderFrame();
            return true;
        }
        const bool escapeTwice = prefs_ ? prefs_->escapeTwice() : false;
        const auto outcome = fullScreen_.handleEscapeKeyDown(
            isRepeat, escapeTwice, FullScreenController::Clock::now(), core::Store::testing());
        if (outcome == EscapeOutcome::ExitFullScreen) {
            if (fullScreen_.isPageFullScreen() && tabManager_) {
                tabManager_->exitDomFullScreen(tabManager_->activeTabId());
                return true;
            }
            if (fullScreen_.isWindowFullScreen()) {
                fullScreen_.exitWindowFullScreen(hwnd_);
            }
            updateThemeBackdrop();
            renderFrame();
            return true;
        }
        if (outcome == EscapeOutcome::Armed || outcome == EscapeOutcome::Swallow) {
            ensureAnimTimer();
            renderFrame();
            return true;
        }
    }
    return false;
}

bool MainWindow::effectiveDark() const noexcept {
    if (!prefs_) {
        return sysDark_;
    }
    switch (prefs_->look()) {
    case design::Look::Light: return false;
    case design::Look::Dark: return true;
    case design::Look::System: return sysDark_;
    }
    return sysDark_;
}

bool MainWindow::effectiveSidebarMode() const noexcept {
    return prefs_ ? prefs_->sidebar() : true;
}

bool MainWindow::effectiveAsCards() const noexcept {
    const bool side = effectiveSidebarMode();
    const bool cards = prefs_ ? prefs_->cards() : true;
    const bool cardsFS = prefs_ ? prefs_->cardsInFullScreen() : false;
    return side && cards && (!fullScreen_.isAnyFullScreen() || cardsFS);
}

bool MainWindow::effectiveShowCardFrame() const noexcept {
    return effectiveAsCards() && !(effectiveSidebarMode() && !sidebarOpen_);
}

float MainWindow::effectiveStripHeight() const noexcept {
    if (effectiveSidebarMode()) {
        return design::Metrics::stripCompact; // 36px clean top frame strip for caption buttons & address bar
    }
    const bool compact = prefs_ ? prefs_->compactStrip() : false;
    return design::Metrics::stripFor(compact, false);
}

motion::MotionPolicy MainWindow::currentMotionPolicy() const noexcept {
    const bool instant = prefs_ ? prefs_->instantMotion() : false;
    const bool light = prefs_ ? prefs_->lightMotion() : true;
    return motion::querySystemPolicy(instant, light);
}

} // namespace search::ui
