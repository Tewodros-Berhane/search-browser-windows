#include "ui/SidebarFold.hpp"

#include <algorithm>
#include <cmath>

namespace search::ui {

SidebarResize::HeldResult SidebarResize::held(double wantedWidthDip, bool narrowsToIcons) noexcept {
    const double minW = static_cast<double>(design::Metrics::sideMin);
    const double maxW = static_cast<double>(design::Metrics::sideMax);
    if (!narrowsToIcons) {
        return {false, std::clamp(wantedWidthDip, minW, maxW)};
    }
    if (wantedWidthDip < static_cast<double>(design::Metrics::narrowLine)) {
        return {true, std::nullopt};
    }
    return {false, std::min(maxW, wantedWidthDip)};
}

void SidebarResize::startDrag(bool narrowStrip, double currentSideWidthDip) noexcept {
    dragging_ = true;
    liveNarrowed_ = narrowStrip;
    liveWidthDip_ = std::clamp(currentSideWidthDip, static_cast<double>(design::Metrics::sideMin),
                               static_cast<double>(design::Metrics::sideMax));
    grabbedWidthDip_ = narrowStrip ? static_cast<double>(design::Metrics::narrowLine - design::Metrics::stripPull)
                                   : liveWidthDip_;
}

SidebarResize::HeldResult SidebarResize::updateDrag(double deltaXDip, design::SidebarPosition sidePos,
                                                    bool narrowsToIcons) noexcept {
    const double signedDelta = (sidePos == design::SidebarPosition::Right) ? -deltaXDip : deltaXDip;
    const HeldResult res = held(grabbedWidthDip_ + signedDelta, narrowsToIcons);
    liveNarrowed_ = res.narrowed;
    if (res.width.has_value()) {
        liveWidthDip_ = *res.width;
    }
    return res;
}

void SidebarResize::endDrag(core::Preferences& prefs) {
    if (!dragging_) {
        return;
    }
    dragging_ = false;
    prefs.setNarrowed(liveNarrowed_);
    if (!liveNarrowed_) {
        prefs.setSideWidth(liveWidthDip_);
    }
}

void SidebarResize::doubleClickReset(core::Preferences& prefs) {
    dragging_ = false;
    liveNarrowed_ = false;
    liveWidthDip_ = static_cast<double>(design::Metrics::sideDefault);
    grabbedWidthDip_ = liveWidthDip_;
    prefs.setNarrowed(false);
    prefs.setSideWidth(liveWidthDip_);
}

bool SidebarFold::edgeComes(double distanceDip, std::optional<bool> pageHasTarget) noexcept {
    if (distanceDip < static_cast<double>(design::FoldMetrics::trueEdge)) {
        return true;
    }
    return pageHasTarget.has_value() && !*pageHasTarget;
}

bool SidebarFold::flung(double dxDip, double dyDip, double xDip, double yDip, double widthDip, double heightDip,
                        bool rightSide, bool fullScreen, double edgeDistDip, bool againstScreenEdge) noexcept {
    if (againstScreenEdge || widthDip <= 0.0 || heightDip <= 0.0) {
        return false;
    }
    if (fullScreen && yDip < static_cast<double>(design::FoldMetrics::fullScreenCorner)) {
        const double corner = static_cast<double>(design::FoldMetrics::fullScreenCorner);
        if (xDip < corner || xDip > widthDip - corner) {
            return false;
        }
    }
    if (edgeDistDip > static_cast<double>(design::FoldMetrics::overshoot)) {
        return false;
    }
    const double directedX = rightSide ? dxDip : -dxDip;
    return directedX >= 8.0 && std::abs(dxDip) >= std::abs(dyDip) * 1.5;
}

void SidebarFold::reset(bool initialFolded) noexcept {
    state_ = State{};
    state_.folded = initialFolded;
    holdingOpen_ = false;
    editingTab_ = false;
    lastEdgeYDip_ = 0.0;
    hasLastEdgeY_ = false;
}

void SidebarFold::beginHide_(const core::Preferences& prefs, const motion::MotionPolicy& policy, bool hasPages,
                             const std::function<void()>& onCoverPages) {
    state_.peeking = false;
    state_.over = false;
    state_.dwellRemainingSec = 0.0;
    state_.askWaitRemainingSec = 0.0;
    state_.graceRemainingSec = 0.0;
    state_.topStripPending = false;

    const bool useCover = !motion::fadesColumn(prefs.slidesColumn(), policy) && hasPages;
    if (useCover) {
        state_.coverActive = true;
        state_.foldingAway = true;
        state_.pageDrawWaitRemainingSec = design::FoldMetrics::pageDrawWaitSec;
        if (onCoverPages) {
            onCoverPages();
        }
        return;
    }
    finishHide_(prefs, policy);
}

void SidebarFold::finishHide_(const core::Preferences& prefs, const motion::MotionPolicy& policy) noexcept {
    state_.foldingAway = false;
    state_.folded = true;
    state_.coverActive = false;
    state_.pageDrawWaitRemainingSec = 0.0;
    const double away = motion::columnAwayDuration(prefs.slidesColumn(), policy);
    if (away <= 0.0) {
        state_.glassRevealed = false;
        state_.glassClearRemainingSec = 0.0;
    } else {
        state_.glassClearRemainingSec = away + 0.1;
    }
}

void SidebarFold::openPeek_(const core::Preferences& prefs) noexcept {
    state_.peeking = true;
    state_.over = true;
    state_.foldingAway = false;
    state_.coverActive = false;
    state_.dwellRemainingSec = 0.0;
    state_.askWaitRemainingSec = 0.0;
    state_.graceRemainingSec = 0.0;
    state_.glassClearRemainingSec = 0.0;
    state_.glassRevealed = prefs.glass();
}

void SidebarFold::toggleFold(core::Preferences& prefs, const motion::MotionPolicy& policy, bool hasPages,
                             const std::function<void()>& onCoverPages) {
    if (prefs.shrinks() && !state_.folded) {
        if (prefs.narrowStrip()) {
            prefs.setNarrowed(false);
        } else {
            prefs.setSideIcons(!prefs.sideIcons());
        }
        state_.columnTurning = true;
        state_.turnLockRemainingSec = design::FoldMetrics::turnLockSec;
        return;
    }

    if (state_.folded && state_.peeking) {
        // Promote hover peek into pinned-open sidebar.
        state_.peeking = false;
        state_.folded = false;
        state_.over = false;
        state_.graceRemainingSec = 0.0;
        state_.glassClearRemainingSec = 0.0;
        state_.glassRevealed = prefs.glass();
        return;
    }

    if (state_.foldingAway) {
        state_.foldingAway = false;
        state_.coverActive = false;
        state_.folded = false;
        state_.pageDrawWaitRemainingSec = 0.0;
        state_.glassClearRemainingSec = 0.0;
        state_.glassRevealed = prefs.glass();
        return;
    }

    if (!state_.folded) {
        beginHide_(prefs, policy, hasPages, onCoverPages);
    } else {
        state_.folded = false;
        state_.peeking = false;
        state_.glassClearRemainingSec = 0.0;
        state_.glassRevealed = prefs.glass();
    }
}

void SidebarFold::completePageDraw(const core::Preferences& prefs, const motion::MotionPolicy& policy) noexcept {
    if (!state_.foldingAway) {
        return;
    }
    finishHide_(prefs, policy);
}

void SidebarFold::followPointer(const PointerSample& sample, const core::Preferences& prefs,
                                const motion::MotionPolicy& policy, double columnWidthDip, bool floatingCard,
                                const std::function<std::optional<bool>(double, double)>& pageTargetProbe) {
    if (!prefs.sidebar()) {
        return;
    }

    const bool rightSide = (prefs.sidePosition() == design::SidebarPosition::Right);
    const double edgeDist =
        rightSide ? std::max(0.0, sample.windowWidthDip - sample.xDip) : std::max(0.0, sample.xDip);

    if (state_.peeking) {
        if (!sample.insideWindow && !sample.onOwnPanel && !holdingOpen_ && !editingTab_) {
            if (state_.over) {
                state_.over = false;
                state_.graceRemainingSec = design::FoldMetrics::graceSec;
            }
            return;
        }
        const double reach = columnWidthDip + (floatingCard ? static_cast<double>(design::Metrics::cardGap) + 5.0 : 0.0);
        const bool withinReach = sample.onOwnPanel || (sample.insideWindow && edgeDist <= reach);
        if (withinReach || holdingOpen_ || editingTab_) {
            state_.over = true;
            state_.graceRemainingSec = 0.0;
        } else if (state_.flingHoldRemainingSec <= 0.0 && state_.over) {
            state_.over = false;
            state_.graceRemainingSec = design::FoldMetrics::graceSec;
        }
        return;
    }

    if (!state_.folded) {
        return;
    }

    if (!sample.insideWindow || !edgeBrings(sample.leftMouseDown)) {
        state_.dwellRemainingSec = 0.0;
        state_.askWaitRemainingSec = 0.0;
        state_.topStripPending = false;
        hasLastEdgeY_ = false;
        return;
    }

    const double zone = static_cast<double>(edgeZone(prefs.sideHides()));
    if (edgeDist > zone) {
        state_.dwellRemainingSec = 0.0;
        state_.askWaitRemainingSec = 0.0;
        state_.topStripPending = false;
        hasLastEdgeY_ = false;
        return;
    }

    // Near top-strip trigger region (`y < 12`), suppress accidental open while pointer is falling away from top.
    if (sample.yDip < static_cast<double>(design::FoldMetrics::topStrip)) {
        if (hasLastEdgeY_ && rising(lastEdgeYDip_, sample.yDip)) {
            state_.dwellRemainingSec = 0.0;
            state_.topStripPending = true;
        }
        lastEdgeYDip_ = sample.yDip;
        hasLastEdgeY_ = true;
        return;
    }
    state_.topStripPending = false;
    lastEdgeYDip_ = sample.yDip;
    hasLastEdgeY_ = true;

    if (flung(sample.dxDip, sample.dyDip, sample.xDip, sample.yDip, sample.windowWidthDip, sample.windowHeightDip,
              rightSide, sample.fullScreen, edgeDist, sample.againstScreenEdge)) {
        openPeek_(prefs);
        state_.flingHoldRemainingSec = design::FoldMetrics::flingHoldSec;
        return;
    }

    if (prefs.sideHides()) {
        std::optional<bool> pageTarget;
        if (edgeDist >= static_cast<double>(design::FoldMetrics::trueEdge) && pageTargetProbe &&
            state_.askRetryCooldownSec <= 0.0) {
            pageTarget = pageTargetProbe(sample.xDip, sample.yDip);
            state_.askRetryCooldownSec = design::FoldMetrics::askRetrySec;
        }
        if (edgeComes(edgeDist, pageTarget)) {
            openPeek_(prefs);
            return;
        }
        if (state_.askWaitRemainingSec <= 0.0) {
            state_.askWaitRemainingSec = design::FoldMetrics::askWaitSec;
        }
        return;
    }

    // Immediate dwell timer for manual folded mode (`!sideHides`).
    if (policy.reduced()) {
        openPeek_(prefs);
        return;
    }
    if (state_.dwellRemainingSec <= 0.0) {
        state_.dwellRemainingSec = design::FoldMetrics::dwellSec;
    }
}

void SidebarFold::tick(double dtSeconds, const core::Preferences& prefs, const motion::MotionPolicy& policy) noexcept {
    if (dtSeconds <= 0.0) {
        return;
    }

    auto dec = [dtSeconds](double& timer) -> bool {
        if (timer <= 0.0) {
            return false;
        }
        timer = std::max(0.0, timer - dtSeconds);
        return timer == 0.0;
    };

    if (dec(state_.turnLockRemainingSec)) {
        state_.columnTurning = false;
    }
    if (dec(state_.pageDrawWaitRemainingSec) && state_.foldingAway) {
        finishHide_(prefs, policy);
    }
    if (dec(state_.glassClearRemainingSec) && state_.folded && !state_.peeking) {
        state_.glassRevealed = false;
    }

    dec(state_.askRetryCooldownSec);
    dec(state_.flingHoldRemainingSec);

    if (state_.folded && !state_.peeking) {
        if (dec(state_.dwellRemainingSec) || dec(state_.askWaitRemainingSec)) {
            openPeek_(prefs);
        }
    }

    if (state_.peeking && !state_.over && !holdingOpen_ && !editingTab_) {
        if (dec(state_.graceRemainingSec)) {
            state_.peeking = false;
            state_.glassRevealed = false;
        }
    }
}

} // namespace search::ui
