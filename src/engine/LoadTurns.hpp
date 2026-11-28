#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

namespace search::engine {

/// Bounds concurrent offscreen tab loading while letting visible tabs load immediately (LoadTurns.swift parity).
class LoadTurns {
public:
    using Clock = std::chrono::steady_clock;
    using LoadFn = std::function<bool()>;

    static constexpr double stallTimeoutSeconds = 2.0;
    static constexpr double maxTurnTimeoutSeconds = 20.0;

    /// Concurrent background load limit: `clamp(cpu/2, 2..8)` or explicit `overrideTurns > 0`.
    static size_t concurrencyLimit(std::optional<int> overrideTurns = std::nullopt) noexcept;

    explicit LoadTurns(std::optional<int> overrideTurns = std::nullopt) noexcept;

    void setOverrideLimit(std::optional<int> overrideTurns) noexcept;
    size_t limit() const noexcept;

    size_t loadingCount() const noexcept { return turns_.size(); }
    size_t waitingCount() const noexcept { return waiting_.size(); }
    bool isLoading(uint64_t tabId) const noexcept { return turns_.contains(tabId); }
    bool isWaiting(uint64_t tabId) const noexcept;

    /// Schedules `load` for `tabId`: runs at once if `inSight` or a background turn is available; otherwise queues FIFO.
    void start(uint64_t tabId,
               bool inSight,
               LoadFn load,
               std::function<bool(uint64_t)> isInSightFn = nullptr,
               Clock::time_point now = Clock::now());

    /// Signals `isLoading` changes for a background turn (`started` / completion handoff).
    void notifyLoadingChanged(uint64_t tabId,
                              bool isLoadingNow,
                              std::function<bool(uint64_t)> isInSightFn = nullptr,
                              Clock::time_point now = Clock::now());

    /// Tab came into sight: frees any background turn it held and runs its queued load immediately.
    void shown(uint64_t tabId,
               std::function<bool(uint64_t)> isInSightFn = nullptr,
               Clock::time_point now = Clock::now());

    /// Cancels any active or queued turn for `tabId` (e.g., on tab close) and promotes waiting tabs.
    void cancel(uint64_t tabId,
                std::function<bool(uint64_t)> isInSightFn = nullptr,
                Clock::time_point now = Clock::now());

    /// Advances 2s stall & 20s max deadlines, releasing stalled/timed-out turns. Returns true if turns remain active.
    bool tick(Clock::time_point now = Clock::now(),
              std::function<bool(uint64_t)> isInSightFn = nullptr);

private:
    struct Turn {
        bool started = false;
        Clock::time_point stallDeadline{};
        Clock::time_point maxDeadline{};
    };

    struct WaitingEntry {
        uint64_t tabId = 0;
        LoadFn load;
    };

    void runTurn(uint64_t tabId, const LoadFn& load, Clock::time_point now, const std::function<bool(uint64_t)>& isInSightFn);
    void finishTurn(uint64_t tabId, bool advanceQueue, const std::function<bool(uint64_t)>& isInSightFn, Clock::time_point now);
    void advance(const std::function<bool(uint64_t)>& isInSightFn, Clock::time_point now);

    std::optional<int> overrideLimit_;
    std::unordered_map<uint64_t, Turn> turns_;
    std::vector<WaitingEntry> waiting_;
};

} // namespace search::engine
