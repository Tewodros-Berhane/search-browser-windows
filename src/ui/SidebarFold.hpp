#pragma once

#include "core/DesignTokens.hpp"
#include "core/Motion.hpp"
#include "core/Preferences.hpp"

#include <functional>
#include <optional>

namespace search::ui {

/// Pure Win32/DIP sidebar width drag & narrow-strip snap calculator (Side.swift parity).
class SidebarResize {
public:
    struct HeldResult {
        bool narrowed = false;
        std::optional<double> width;
    };

    /// Clamps a desired width, snapping below `narrowLine` when `narrowsToIcons` is enabled.
    static HeldResult held(double wantedWidthDip, bool narrowsToIcons) noexcept;

    void startDrag(bool narrowStrip, double currentSideWidthDip) noexcept;
    HeldResult updateDrag(double deltaXDip, design::SidebarPosition sidePos, bool narrowsToIcons) noexcept;
    void endDrag(core::Preferences& prefs);
    void doubleClickReset(core::Preferences& prefs);

    bool dragging() const noexcept { return dragging_; }
    double grabbedWidthDip() const noexcept { return grabbedWidthDip_; }
    bool liveNarrowed() const noexcept { return liveNarrowed_; }
    double liveWidthDip() const noexcept { return liveWidthDip_; }

private:
    bool dragging_ = false;
    double grabbedWidthDip_ = static_cast<double>(design::Metrics::sideDefault);
    bool liveNarrowed_ = false;
    double liveWidthDip_ = static_cast<double>(design::Metrics::sideDefault);
};

/// Headless sidebar fold, peek, hover-dwell, and edge-fling state machine (Fold.swift parity).
class SidebarFold {
public:
    struct PointerSample {
        double xDip = 0.0;
        double yDip = 0.0;
        double dxDip = 0.0;
        double dyDip = 0.0;
        double windowWidthDip = static_cast<double>(design::Metrics::defaultWindowWidth);
        double windowHeightDip = static_cast<double>(design::Metrics::defaultWindowHeight);
        bool insideWindow = true;
        bool leftMouseDown = false;
        bool fullScreen = false;
        bool againstScreenEdge = false;
        bool onOwnPanel = false;
    };

    struct State {
        bool folded = false;
        bool peeking = false;
        bool foldingAway = false;
        bool columnTurning = false;
        bool over = false;
        bool coverActive = false;
        bool glassRevealed = false;
        bool topStripPending = false;
        double dwellRemainingSec = 0.0;
        double askWaitRemainingSec = 0.0;
        double askRetryCooldownSec = 0.0;
        double graceRemainingSec = 0.0;
        double flingHoldRemainingSec = 0.0;
        double turnLockRemainingSec = 0.0;
        double pageDrawWaitRemainingSec = 0.0;
        double glassClearRemainingSec = 0.0;
    };

    /// Pure Fold.swift helpers (covered directly by unit tests).
    static constexpr float edgeZone(bool sideHides) noexcept {
        return sideHides ? design::FoldMetrics::hiddenEdge : design::FoldMetrics::edge;
    }
    static constexpr bool edgeBrings(bool leftMouseDown) noexcept { return !leftMouseDown; }
    static constexpr bool rising(double prevYDip, double nextYDip) noexcept { return nextYDip > prevYDip; }
    static bool edgeComes(double distanceDip, std::optional<bool> pageHasTarget) noexcept;
    static bool flung(double dxDip, double dyDip, double xDip, double yDip, double widthDip, double heightDip,
                      bool rightSide, bool fullScreen, double edgeDistDip = 0.0,
                      bool againstScreenEdge = false) noexcept;

    void reset(bool initialFolded = false) noexcept;

    /// Handles Cmd/Ctrl+\ fold or icon-strip turn (`shrinks()` mode).
    void toggleFold(core::Preferences& prefs, const motion::MotionPolicy& policy, bool hasPages,
                    const std::function<void()>& onCoverPages = nullptr);

    /// Completes the deferred fold hide once WebView2/page cover snapshot has drawn.
    void completePageDraw(const core::Preferences& prefs, const motion::MotionPolicy& policy) noexcept;

    /// Evaluates pointer position/delta for edge hover peek, dwell, ask-wait, top-strip, fling, and grace leave.
    void followPointer(const PointerSample& sample, const core::Preferences& prefs,
                       const motion::MotionPolicy& policy, double columnWidthDip, bool floatingCard,
                       const std::function<std::optional<bool>(double, double)>& pageTargetProbe = nullptr);

    /// Advances active deterministic timers (`dwell`, `askWait`, `grace`, `flingHold`, `turnLock`, `pageDrawWait`, `glassClear`).
    void tick(double dtSeconds, const core::Preferences& prefs, const motion::MotionPolicy& policy) noexcept;

    void setHoldingOpen(bool holding) noexcept { holdingOpen_ = holding; }
    void setEditingTab(bool editing) noexcept { editingTab_ = editing; }
    bool holdingOpen() const noexcept { return holdingOpen_; }
    bool editingTab() const noexcept { return editingTab_; }

    bool sidebarVisible() const noexcept { return !state_.folded || state_.peeking || state_.foldingAway; }
    bool columnInteractionLocked() const noexcept { return state_.columnTurning; }
    const State& state() const noexcept { return state_; }

private:
    void beginHide_(const core::Preferences& prefs, const motion::MotionPolicy& policy, bool hasPages,
                    const std::function<void()>& onCoverPages);
    void finishHide_(const core::Preferences& prefs, const motion::MotionPolicy& policy) noexcept;
    void openPeek_(const core::Preferences& prefs) noexcept;

    State state_{};
    bool holdingOpen_ = false;
    bool editingTab_ = false;
    double lastEdgeYDip_ = 0.0;
    bool hasLastEdgeY_ = false;
};

} // namespace search::ui
