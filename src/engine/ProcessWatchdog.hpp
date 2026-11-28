#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <vector>

namespace search::engine {

/// Watches closed/sleeping renderer PIDs for 10s and terminates wedged unshared loops >=80% CPU (`Stuck.swift` parity).
class ProcessWatchdog {
public:
    using Clock = std::chrono::steady_clock;
    using IsSharedFn = std::function<bool(uint32_t pid)>;

    static constexpr double settleWaitSeconds = 10.0;
    static constexpr double cpuBusyRatio = 0.8;

    /// Pure CPU-runaway decision (`endCpu100Ns - startCpu100Ns >= elapsed * 0.8s`).
    static bool isRunaway(uint64_t startCpu100Ns,
                          uint64_t endCpu100Ns,
                          double elapsedSeconds,
                          bool sameProcessStart,
                          bool stillShared,
                          bool isExtensionProcess) noexcept;

    struct Sample {
        uint64_t creationTime100Ns = 0;
        uint64_t cpuTime100Ns = 0;
    };

    static bool queryProcessSample(uint32_t pid, Sample& out) noexcept;

    /// Begins a 10s watch on `pid` (skipped if `isExtensionProcess` or process invalid).
    void watch(uint32_t pid,
               bool isExtensionProcess = false,
               Clock::time_point now = Clock::now());

    /// Evaluates elapsed watches (`now >= deadline`), terminating unshared wedged processes (`>= 80%` CPU).
    /// Returns PIDs terminated during this tick.
    std::vector<uint32_t> tick(const IsSharedFn& isShared,
                               Clock::time_point now = Clock::now());

    size_t pendingCount() const noexcept { return watched_.size(); }

private:
    struct Watched {
        uint32_t pid = 0;
        Sample start{};
        Clock::time_point startedAt{};
        Clock::time_point deadline{};
    };

    std::vector<Watched> watched_;
};

} // namespace search::engine
