#pragma once

#include "core/TabChromeState.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace search::core {

/// Pure MRU gesture switcher (`Ctrl+Tab` / `Ctrl+Shift+Tab`), 5-col candidate ring,
/// hover movement threshold (>2 DIP), delayed reveal (`0.15s`), and preview cache (`TabSwitcher.swift` parity).
class TabSwitcher {
public:
    static constexpr size_t kMaxCandidates = 10;
    static constexpr size_t kColumns = 5;
    static constexpr size_t kMaxMoons = 9;
    static constexpr double kRevealDelaySec = 0.15;
    static constexpr double kLeavePictureDelaySec = 0.40;
    static constexpr double kPreviewStaggerSec = 0.04;
    static constexpr double kSelectedPreviewDelaySec = 0.12;
    static constexpr double kPointerMoveThresholdDip = 2.0;

    enum class Arrow { Left, Right, Up, Down };
    enum class KeyAction { Close, Reload, Mute, Keep };

    struct PreviewEntry {
        std::string address;
        uint64_t imageToken = 0; // Opaque bitmap/cache handle owned by engine/UI
    };

    struct PreviewCaptureRequest {
        std::string tabId;
        double staggerDelaySec = 0.0;
    };

    struct ClickOutcome {
        bool consumed = false;
        std::optional<std::string> pickedTabId;
        bool canceled = false;
    };

    /// Preserves `[current] + recentLeft(1st valid if !behindFirst) + usedIDs + rowIds`, deduped and capped at 10.
    std::vector<std::string> ordered(const std::vector<std::string>& rowIds,
                                     std::optional<std::string_view> currentId,
                                     bool behindFirst) const;

    void left(std::string_view tabId,
              bool isWeb,
              const std::function<bool(std::string_view)>& isAlive);
    void openedBehind(std::string_view tabId);

    void step(const std::vector<std::string>& rowIds,
              std::optional<std::string_view> currentId,
              bool backwards,
              bool behindFirst,
              double pointerX = 0.0,
              double pointerY = 0.0,
              const std::vector<std::string>& moons = {});

    bool tick(double dtSeconds) noexcept;
    void show();
    void move(Arrow dir);
    void remove(std::string_view tabId);
    static std::optional<KeyAction> keyActionForKey(char upperAsciiKey, bool selectedIsMoon);

    std::optional<std::string> finish(std::optional<std::string_view> pickingId = std::nullopt);
    void cancel();
    void reset();

    /// Ignores pointer hover until Manhattan distance from `rest` point exceeds 2 DIP.
    bool hover(double x, double y, const std::vector<std::pair<std::string, ChromeRect>>& cardRects);
    ClickOutcome click(double x,
                       double y,
                       const ChromeRect& panelRect,
                       const std::vector<std::pair<std::string, ChromeRect>>& cardRects);

    // --- Memory-only preview tracking ---
    void cachePreview(std::string_view tabId,
                      std::string_view address,
                      uint64_t imageToken,
                      uint64_t captureGeneration);
    std::optional<PreviewEntry> previewFor(std::string_view tabId,
                                           std::string_view tabAddress,
                                           bool isAsleep,
                                           bool hasKeptPicture) const;
    std::vector<PreviewCaptureRequest> buildCapturePlan(
        std::optional<std::string_view> activeId,
        const std::function<std::optional<std::string>(std::string_view)>& addressOf,
        const std::function<bool(std::string_view)>& isAsleepFn,
        const std::function<bool(std::string_view)>& hasKeptPictureFn);

    std::optional<std::string> lastLeft(const std::vector<std::string>& rowIds,
                                        std::string_view otherThanId) const;

    bool isActive() const noexcept { return home_.has_value(); }
    bool isVisible() const noexcept { return visible_; }
    bool isRevealPending() const noexcept { return revealPending_; }
    uint64_t generation() const noexcept { return generation_; }
    const std::vector<std::string>& candidates() const noexcept { return candidates_; }
    const std::vector<std::string>& moons() const noexcept { return moons_; }
    std::vector<std::string> ring() const;
    const std::optional<std::string>& selectedId() const noexcept { return selectedId_; }
    const std::vector<std::string>& recentIds() const noexcept { return recentIds_; }
    const std::vector<std::string>& usedIds() const noexcept { return usedIds_; }

private:
    bool isKept(std::string_view tabId) const noexcept;
    void pruneToKept();

    std::vector<std::string> recentIds_;
    std::vector<std::string> usedIds_;

    std::vector<std::string> candidates_;
    std::vector<std::string> moons_;
    bool moonsLead_ = false;
    std::optional<std::string> home_;
    std::optional<std::string> selectedId_;
    bool visible_ = false;

    bool revealPending_ = false;
    double revealElapsed_ = 0.0;
    uint64_t generation_ = 1;

    double restX_ = 0.0;
    double restY_ = 0.0;
    bool hasRestPoint_ = false;
    bool moved_ = false;

    std::unordered_map<std::string, PreviewEntry> previews_;
    std::unordered_set<std::string> previewRequested_;
};

} // namespace search::core
