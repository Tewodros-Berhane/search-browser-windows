#pragma once

#include "core/Preferences.hpp"
#include "engine/TabManager.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace search::engine {

/// Sidebar footer audio Player coordinator (`Player.swift` + `MediaKeys.swift` subset),
/// frame-spanning on-demand media scripts (`__officeStilled`), and shared preview capture service.
///
/// Capability note (`g5-sidebar-tabbar.md`): WebView2 SDK exposes no `setAllMediaPlaybackSuspended`
/// C++ API for unattached WebAudio without mute/sleep; `PlayerController` never substitutes mute or
/// sleep for suspension, instead executing `<audio>/<video>` pause/resume across main + all `ICoreWebView2Frame2`
/// subframes cleanly with explicit SDK-blocker reporting.
class PlayerController {
public:
    static constexpr double kMediaQuietDelaySec = 10.0;

    struct MediaBackend {
        /// Executes JS across main + all subframes of tabId and invokes completion asynchronously/synchronously.
        std::function<void(uint64_t tabId, const std::wstring& js, std::function<void()> onDone)> runInAllFrames;
        /// Optional native unreachable-media suspension hook (null if WebView2 SDK lacks API).
        std::function<bool(uint64_t tabId, bool suspend)> setMediaSuspendedNative;
    };

    PlayerController(TabManager& tabManager, core::Preferences& prefs);
    ~PlayerController();

    PlayerController(const PlayerController&) = delete;
    PlayerController& operator=(const PlayerController&) = delete;

    void setBackend(MediaBackend backend) { backend_ = std::move(backend); }
    void setOnSwitchToParkedTab(std::function<bool(uint64_t)> fn) { switchToParkedFn_ = std::move(fn); }
    void setOnChanged(std::function<void()> fn) { onChanged_ = std::move(fn); }

    // --- Opt-in scripts (never registered on document creation) ---
    static std::wstring stillScript();
    static std::wstring againScript();
    static std::wstring hushScript();

    // --- State updates from Tab / Window events ---
    void heard(uint64_t tabId, bool noisy);
    void onTabNavigatedOrClosed(uint64_t tabId);
    void onAppDeactivated();
    void tick(double dtSeconds);

    // --- Eligibility & Projections ---
    std::vector<uint64_t> soundingIds() const noexcept { return sounding_; }
    std::vector<uint64_t> players() const;
    std::optional<uint64_t> activePlayerTabId() const;

    // --- Commands ---
    bool still(uint64_t tabId);
    bool playAgain(uint64_t tabId);
    bool handPause(uint64_t tabId);
    bool goToPlayer(uint64_t tabId);

    // --- MediaKeysKeeper state (G10 full SMTC hardware keys deferred; active-tab hold tracked here) ---
    std::optional<uint64_t> heldMediaKeysTabId() const noexcept { return heldMediaTabId_; }
    double quietTimerRemainingSec() const noexcept { return quietRemainingSec_; }

    // --- Shared Preview Service (`Tab.preview(width:)` without waking sleeping tabs) ---
    void preview(uint64_t tabId, std::function<void(std::shared_ptr<KeptPicture>)> cb, int maxWidthPx = 0);

    /// Reports whether installed WebView2 SDK exposes native unreachable-media suspension (false = known blocker).
    static constexpr bool hasNativeMediaSuspensionCapability() noexcept { return false; }

private:
    void executeFrames(uint64_t tabId, const std::wstring& js, std::function<void()> onDone);
    void notifyChanged();

    TabManager& tabManager_;
    core::Preferences& prefs_;
    MediaBackend backend_;
    std::function<bool(uint64_t)> switchToParkedFn_;
    std::function<void()> onChanged_;

    std::vector<uint64_t> sounding_; // Oldest at front, newest at back
    std::optional<uint64_t> heldMediaTabId_;
    double quietRemainingSec_ = 0.0;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

} // namespace search::engine
