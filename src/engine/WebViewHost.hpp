#pragma once

#include "engine/Tab.hpp"

#include <dcomp.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
#include <WebView2.h>
#endif

namespace search::engine {

/// Frame rate preference mode (`FastPages` / `FrameRate` in FrameRate.swift).
enum class FrameRateMode {
    Never,
    OnPower,
    Always,
};

/// Evaluates whether 120Hz+ unlocked frame pacing is desired based on power state and preference.
class FrameRatePolicy {
public:
    static bool isOnAcPower() noexcept;
    static bool shouldAllowFastFrames(FrameRateMode mode, bool onAcPower) noexcept;
    static FrameRateMode parseMode(std::string_view value) noexcept;
    static std::string_view toString(FrameRateMode mode) noexcept;
};

/// Named document-start script registered via `AddScriptToExecuteOnDocumentCreated`.
struct DocumentScript {
    std::string id;
    std::wstring source;

    bool operator==(const DocumentScript& other) const noexcept = default;
};

/// Computes minimal remove/add diff between two `DocumentScript` sets.
struct ScriptDiff {
    std::vector<std::string> removeIds;
    std::vector<DocumentScript> addScripts;
};

/// Registry of WebView2 document-start & wake scripts matching Search macOS behaviors.
class WebViewScriptRegistry {
public:
    struct Options {
        bool frameZoom = true;
        bool keptScroll = true;
        bool swipeEdge = true;
        bool scrollRelay = true;
        bool middleRelay = true;
        bool pageDrafts = true;
        bool fadeScrollbars = false;
        bool backspaceNav = false;
        bool iconRelay = false;
        bool openSearchProbe = false;
        std::string sessionRestoreScript;
        std::string placeRestoreScript;
    };

    static std::wstring frameZoomScript();
    static std::wstring keptScrollScript();
    static std::wstring swipeWatchScript();
    static std::wstring scrollRelayScript();
    static std::wstring middleRelayScript();
    static std::wstring pageDraftsScript();
    static std::wstring scrollbarsScript(bool fadeOverlay);
    static std::wstring backspaceNavScript();
    static std::wstring iconRelayScript();
    static std::wstring openSearchScript();

    static std::vector<DocumentScript> buildDefaultScripts(const Options& options);
    static ScriptDiff diffScripts(const std::vector<DocumentScript>& current,
                                  const std::vector<DocumentScript>& desired);
};

/// Shared thread-safe cache of `ICoreWebView2Environment` keyed by userDataFolder so
/// multiple tabs share the exact same environment options and browser process pool.
class WebViewEnvironmentCache {
public:
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    using EnvReadyCallback = std::function<void(HRESULT hr, ICoreWebView2Environment* env)>;
    static void acquire(const std::wstring& userDataFolder, EnvReadyCallback cb);
    static void evict(const std::wstring& userDataFolder);
    static void clearForTesting();
#endif
};

/// Owns a single tab's DirectComposition-hosted `ICoreWebView2` runtime instance and COM events.
class WebViewHost {
public:
    WebViewHost() = default;
    ~WebViewHost();

    WebViewHost(const WebViewHost&) = delete;
    WebViewHost& operator=(const WebViewHost&) = delete;

    struct WindowFeaturesInfo {
        bool hasPosition = false;
        bool hasSize = false;
        uint32_t left = 0;
        uint32_t top = 0;
        uint32_t width = 0;
        uint32_t height = 0;
    };

    struct Config {
        std::wstring userDataFolder;
        std::wstring profileName = L"Personal";
        bool isPrivate = false;
        uint64_t privateIsolationId = 0;
        std::wstring initialUrl = L"about:blank";
        double zoomFactor = 1.0;
        bool muted = false;
        bool fadeScrollbars = false;
        bool injectDefaultScripts = true;
        std::vector<DocumentScript> extraScripts;
    };

    struct Callbacks {
        std::function<void(bool ok)> onReady;
        std::function<void(const std::wstring& url, bool isUserInitiated, bool isRedirect)> onNavigationStarting;
        std::function<void(bool ok, int webErrorStatus, uint64_t navigationId)> onNavigationCompleted;
        std::function<void(const std::wstring& title)> onTitleChanged;
        std::function<void(const std::wstring& url, bool isNewDocument)> onSourceChanged;
        std::function<void(bool canGoBack, bool canGoForward)> onHistoryChanged;
        std::function<void(bool playing)> onAudioPlayingChanged;
        std::function<void(bool muted)> onMutedChanged;
        std::function<void(bool active)> onCallCaptureChanged;
        std::function<void(bool fullscreen)> onFullScreenChanged;
        std::function<void(double zoom)> onZoomFactorChanged;
        std::function<void(PageEndReason reason, int kind, int nativeReason)> onProcessFailed;
        std::function<bool(const std::wstring& url, bool isUserInitiated, const WindowFeaturesInfo& features)> onNewWindowRequested;
        std::function<void()> onWindowCloseRequested;
        std::function<void(const std::wstring& jsonMessage)> onWebMessageReceived;
        std::function<bool(UINT virtualKey, int keyEventKind, INT lParam)> onAcceleratorKeyPressed;
        std::function<void()> onCursorChanged;
        std::function<void(bool focused)> onFocusChanged;
        std::function<void()> onFirstInputOrInteract;
    };

    void setCallbacks(Callbacks callbacks);
    void initialize(HWND hwnd, IDCompositionVisual* containerVisual, const Config& config,
                    std::function<void(bool ok)> onReady = nullptr);
    void close();

    void setBounds(const RECT& physicalPxRect);
    void navigate(const std::wstring& url);
    void goBack();
    void goForward();
    void reload();
    void stop();
    void setVisible(bool visible);
    void moveFocus(bool forward = true);

    /// Forwards Win32 client-area mouse/wheel messages to `ICoreWebView2CompositionController`.
    /// Returns true if the pointer event fell inside `boundsPx()` (or was a captured/leave transition).
    bool sendMouseMessage(UINT msg, WPARAM wParam, LPARAM lParam, HWND hwnd);
    bool applyCursorIfInBounds(POINT clientPtPx) const;

    void setZoomFactor(double factor);
    double zoomFactor() const noexcept { return zoomFactor_; }

    void setMuted(bool muted);
    bool isMuted() const noexcept { return muted_; }
    bool isPlayingAudio() const noexcept { return playingAudio_; }
    bool isFullScreen() const noexcept { return fullScreen_; }
    bool canGoBack() const noexcept { return canGoBack_; }
    bool canGoForward() const noexcept { return canGoForward_; }

    void executeScript(const std::wstring& js,
                       std::function<void(HRESULT hr, const std::wstring& jsonResult)> cb = nullptr);
    void executeScriptInAllFrames(const std::wstring& js, std::function<void()> onDone = nullptr);
    void queryAnyFrameTrue(const std::wstring& js,
                           std::function<void(bool anyTrue)> cb);
    void capturePreviewJpeg(std::function<void(std::vector<uint8_t> jpegBytes)> cb);

    void trySuspend(std::function<void(bool ok)> cb = nullptr);
    void resume();
    bool isSuspended() const noexcept { return suspended_; }

    void updateDocumentScripts(const std::vector<DocumentScript>& desired);
    const std::vector<DocumentScript>& documentScripts() const noexcept { return desiredScripts_; }

    void refreshRendererProcessPids();
    uint32_t browserProcessId() const noexcept;
    std::vector<uint32_t> rendererProcessPids() const;
    bool isReady() const noexcept { return ready_; }
    const RECT& boundsPx() const noexcept { return pendingBoundsPx_; }
    bool isVisible() const noexcept { return visible_; }

    /// Computes isolated profile name for non-persistent InPrivate chains.
    static std::wstring resolveProfileName(const Config& config);

    /// Pure mapping helper turning WebView2 `ProcessFailedKind` / `ProcessFailedReason` into `PageEndReason`.
    static PageEndReason mapProcessFailed(int kind, int reason) noexcept;

private:
    void applyPendingScripts();
    void unregisterEvents();

    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    Callbacks callbacks_;
    bool ready_ = false;
    bool visible_ = false;
    bool suspended_ = false;
    bool muted_ = false;
    bool playingAudio_ = false;
    bool fullScreen_ = false;
    bool canGoBack_ = false;
    bool canGoForward_ = false;
    bool mouseCaptured_ = false;
    double zoomFactor_ = 1.0;
    RECT pendingBoundsPx_{};
    std::wstring pendingUrl_;
    std::wstring userDataFolder_;
    std::vector<DocumentScript> desiredScripts_;
    std::vector<std::pair<std::string, std::pair<std::wstring, std::wstring>>> activeScripts_;

#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    struct SubframeEntry {
        Microsoft::WRL::ComPtr<ICoreWebView2Frame> frame;
        uint32_t frameId = 0;
        EventRegistrationToken msgTok{};
        EventRegistrationToken destroyTok{};
    };

    Microsoft::WRL::ComPtr<ICoreWebView2Environment> env_;
    Microsoft::WRL::ComPtr<ICoreWebView2CompositionController> compController_;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller_;
    Microsoft::WRL::ComPtr<ICoreWebView2> webview_;

    uint32_t mainFrameId_ = 0;
    std::vector<SubframeEntry> subframes_;
    std::vector<uint32_t> cachedRendererPids_;

    EventRegistrationToken tokNavStarting_{};
    EventRegistrationToken tokNavCompleted_{};
    EventRegistrationToken tokTitleChanged_{};
    EventRegistrationToken tokSourceChanged_{};
    EventRegistrationToken tokHistoryChanged_{};
    EventRegistrationToken tokFullScreen_{};
    EventRegistrationToken tokProcessFailed_{};
    EventRegistrationToken tokNewWindow_{};
    EventRegistrationToken tokWindowClose_{};
    EventRegistrationToken tokWebMessage_{};
    EventRegistrationToken tokFrameCreated_{};
    EventRegistrationToken tokPermissionRequested_{};
    EventRegistrationToken tokAudioChanged_{};
    EventRegistrationToken tokMutedChanged_{};
    EventRegistrationToken tokZoomChanged_{};
    EventRegistrationToken tokAccelerator_{};
    EventRegistrationToken tokGotFocus_{};
    EventRegistrationToken tokLostFocus_{};
    EventRegistrationToken tokCursorChanged_{};
    bool hasAudioEvents_ = false;
    bool hasFrameCreated_ = false;
    bool hasPermissionEvent_ = false;
#endif
};

} // namespace search::engine
