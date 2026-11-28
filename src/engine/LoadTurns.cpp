#include "engine/LoadTurns.hpp"

#include <algorithm>
#include <thread>

namespace search::engine {

size_t LoadTurns::concurrencyLimit(std::optional<int> overrideTurns) noexcept {
    if (overrideTurns.has_value() && *overrideTurns > 0) {
        return static_cast<size_t>(*overrideTurns);
    }
    const unsigned int hw = std::thread::hardware_concurrency();
    const int half = static_cast<int>(hw / 2u);
    return static_cast<size_t>(std::clamp(half, 2, 8));
}

LoadTurns::LoadTurns(std::optional<int> overrideTurns) noexcept
    : overrideLimit_(overrideTurns) {}

void LoadTurns::setOverrideLimit(std::optional<int> overrideTurns) noexcept {
    overrideLimit_ = overrideTurns;
}

size_t LoadTurns::limit() const noexcept {
    return concurrencyLimit(overrideLimit_);
}

bool LoadTurns::isWaiting(uint64_t tabId) const noexcept {
    return std::any_of(waiting_.begin(), waiting_.end(), [tabId](const WaitingEntry& w) {
        return w.tabId == tabId;
    });
}

void LoadTurns::start(uint64_t tabId,
                      bool inSight,
                      LoadFn load,
                      std::function<bool(uint64_t)> isInSightFn,
                      Clock::time_point now) {
    waiting_.erase(
        std::remove_if(waiting_.begin(), waiting_.end(), [tabId](const WaitingEntry& w) {
            return w.tabId == tabId;
        }),
        waiting_.end());
    finishTurn(tabId, false, isInSightFn, now);

    if (inSight) {
        if (load) {
            (void)load();
        }
    } else if (turns_.size() < limit()) {
        runTurn(tabId, load, now, isInSightFn);
    } else {
        waiting_.push_back({tabId, std::move(load)});
    }
    advance(isInSightFn, now);
}

void LoadTurns::notifyLoadingChanged(uint64_t tabId,
                                     bool isLoadingNow,
                                     std::function<bool(uint64_t)> isInSightFn,
                                     Clock::time_point now) {
    const auto it = turns_.find(tabId);
    if (it == turns_.end()) {
        return;
    }
    if (isLoadingNow) {
        it->second.started = true;
    } else if (it->second.started) {
        finishTurn(tabId, true, isInSightFn, now);
    }
}

void LoadTurns::shown(uint64_t tabId,
                      std::function<bool(uint64_t)> isInSightFn,
                      Clock::time_point now) {
    finishTurn(tabId, true, isInSightFn, now);
    const auto it = std::find_if(waiting_.begin(), waiting_.end(), [tabId](const WaitingEntry& w) {
        return w.tabId == tabId;
    });
    if (it == waiting_.end()) {
        return;
    }
    LoadFn fn = std::move(it->load);
    waiting_.erase(it);
    if (fn) {
        (void)fn();
    }
}

void LoadTurns::cancel(uint64_t tabId,
                       std::function<bool(uint64_t)> isInSightFn,
                       Clock::time_point now) {
    waiting_.erase(
        std::remove_if(waiting_.begin(), waiting_.end(), [tabId](const WaitingEntry& w) {
            return w.tabId == tabId;
        }),
        waiting_.end());
    finishTurn(tabId, true, isInSightFn, now);
}

bool LoadTurns::tick(Clock::time_point now, std::function<bool(uint64_t)> isInSightFn) {
    std::vector<uint64_t> expired;
    for (const auto& [id, turn] : turns_) {
        if ((!turn.started && now >= turn.stallDeadline) || now >= turn.maxDeadline) {
            expired.push_back(id);
        }
    }
    for (uint64_t id : expired) {
        finishTurn(id, false, isInSightFn, now);
    }
    if (!expired.empty()) {
        advance(isInSightFn, now);
    }
    return !turns_.empty();
}

void LoadTurns::runTurn(uint64_t tabId,
                        const LoadFn& load,
                        Clock::time_point now,
                        const std::function<bool(uint64_t)>& isInSightFn) {
    Turn t;
    t.stallDeadline = now + std::chrono::milliseconds(static_cast<long long>(stallTimeoutSeconds * 1000.0));
    t.maxDeadline = now + std::chrono::milliseconds(static_cast<long long>(maxTurnTimeoutSeconds * 1000.0));
    turns_.emplace(tabId, t);

    const bool accepted = load ? load() : false;
    if (!accepted) {
        finishTurn(tabId, true, isInSightFn, now);
    }
}

void LoadTurns::finishTurn(uint64_t tabId,
                           bool advanceQueue,
                           const std::function<bool(uint64_t)>& isInSightFn,
                           Clock::time_point now) {
    if (turns_.erase(tabId) == 0) {
        return;
    }
    if (advanceQueue) {
        advance(isInSightFn, now);
    }
}

void LoadTurns::advance(const std::function<bool(uint64_t)>& isInSightFn, Clock::time_point now) {
    const size_t cap = limit();
    while (turns_.size() < cap && !waiting_.empty()) {
        WaitingEntry nextEntry = std::move(waiting_.front());
        waiting_.erase(waiting_.begin());
        if (isInSightFn && isInSightFn(nextEntry.tabId)) {
            if (nextEntry.load) {
                (void)nextEntry.load();
            }
        } else {
            runTurn(nextEntry.tabId, nextEntry.load, now, isInSightFn);
        }
    }
}

} // namespace search::engine
