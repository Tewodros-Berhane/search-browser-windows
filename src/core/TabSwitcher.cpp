#include "core/TabSwitcher.hpp"

#include <algorithm>
#include <cmath>

namespace search::core {

std::vector<std::string> TabSwitcher::ring() const {
    std::vector<std::string> r;
    r.reserve(moons_.size() + candidates_.size());
    if (moonsLead_) {
        r.insert(r.end(), moons_.begin(), moons_.end());
        r.insert(r.end(), candidates_.begin(), candidates_.end());
    } else {
        r.insert(r.end(), candidates_.begin(), candidates_.end());
        r.insert(r.end(), moons_.begin(), moons_.end());
    }
    return r;
}

std::vector<std::string> TabSwitcher::ordered(const std::vector<std::string>& rowIds,
                                              std::optional<std::string_view> currentId,
                                              bool behindFirst) const {
    std::unordered_set<std::string> valid(rowIds.begin(), rowIds.end());
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;

    auto push = [&](std::string_view id) {
        if (out.size() >= kMaxCandidates) return;
        std::string s(id);
        if (valid.contains(s) && seen.insert(s).second) {
            out.push_back(std::move(s));
        }
    };

    if (currentId) push(*currentId);

    if (!behindFirst) {
        for (const auto& r : recentIds_) {
            if ((!currentId || r != *currentId) && valid.contains(r)) {
                push(r);
                break;
            }
        }
    }
    for (const auto& u : usedIds_) {
        push(u);
    }
    for (const auto& id : rowIds) {
        push(id);
    }
    return out;
}

bool TabSwitcher::isKept(std::string_view tabId) const noexcept {
    const size_t n = std::min(recentIds_.size(), kMaxCandidates);
    for (size_t i = 0; i < n; ++i) {
        if (recentIds_[i] == tabId) return true;
    }
    return false;
}

void TabSwitcher::pruneToKept() {
    for (auto it = previews_.begin(); it != previews_.end();) {
        if (!isKept(it->first)) it = previews_.erase(it);
        else ++it;
    }
}

void TabSwitcher::left(std::string_view tabId,
                       bool isWeb,
                       const std::function<bool(std::string_view)>& isAlive) {
    (void)isWeb;
    auto pushUniqueAlive = [&](std::vector<std::string>& list) {
        std::vector<std::string> next;
        next.reserve(list.size() + 1);
        next.emplace_back(tabId);
        for (const auto& existing : list) {
            if (existing != tabId && (!isAlive || isAlive(existing))) {
                next.push_back(existing);
            }
        }
        list = std::move(next);
    };
    pushUniqueAlive(recentIds_);
    pushUniqueAlive(usedIds_);
    pruneToKept();
}

void TabSwitcher::openedBehind(std::string_view tabId) {
    std::vector<std::string> next;
    next.reserve(usedIds_.size() + 1);
    next.emplace_back(tabId);
    for (const auto& existing : usedIds_) {
        if (existing != tabId) next.push_back(existing);
    }
    usedIds_ = std::move(next);
}

void TabSwitcher::step(const std::vector<std::string>& rowIds,
                       std::optional<std::string_view> currentId,
                       bool backwards,
                       bool behindFirst,
                       double pointerX,
                       double pointerY,
                       const std::vector<std::string>& moons) {
    if (!isActive()) {
        if (!currentId) return;
        const auto planet = ordered(rowIds, currentId, behindFirst);
        std::unordered_set<std::string> planetSet(planet.begin(), planet.end());
        std::vector<std::string> filteredMoons;
        for (const auto& m : moons) {
            if (!planetSet.contains(m) && filteredMoons.size() < kMaxMoons) {
                filteredMoons.push_back(m);
            }
        }
        candidates_ = planet;
        moons_ = std::move(filteredMoons);
        moonsLead_ = false;
        const auto r = ring();
        if (r.size() <= 1 || r.front() != *currentId) {
            candidates_.clear();
            moons_.clear();
            home_.reset();
            selectedId_.reset();
            return;
        }
        home_ = std::string(*currentId);
        selectedId_ = backwards ? r.back() : r[1];
        restX_ = pointerX;
        restY_ = pointerY;
        hasRestPoint_ = (pointerX != 0.0 || pointerY != 0.0);
        moved_ = false;
        previewRequested_.clear();
        revealPending_ = true;
        revealElapsed_ = 0.0;
        return;
    }

    const auto r = ring();
    if (r.empty()) return;
    size_t idx = 0;
    if (selectedId_) {
        const auto it = std::find(r.begin(), r.end(), *selectedId_);
        if (it != r.end()) idx = static_cast<size_t>(it - r.begin());
    }
    const size_t nextIdx = backwards ? ((idx + r.size() - 1) % r.size()) : ((idx + 1) % r.size());
    selectedId_ = r[nextIdx];
    show();
}

bool TabSwitcher::tick(double dtSeconds) noexcept {
    if (!revealPending_) return false;
    revealElapsed_ += dtSeconds;
    if (revealElapsed_ >= kRevealDelaySec) {
        revealPending_ = false;
        show();
        return true;
    }
    return false;
}

void TabSwitcher::show() {
    revealPending_ = false;
    revealElapsed_ = 0.0;
    const auto r = ring();
    std::unordered_set<std::string> shown(r.begin(), r.end());
    for (auto it = previews_.begin(); it != previews_.end();) {
        if (!shown.contains(it->first)) it = previews_.erase(it);
        else ++it;
    }
    visible_ = true;
}

std::optional<TabSwitcher::KeyAction> TabSwitcher::keyActionForKey(char upperAsciiKey, bool selectedIsMoon) {
    switch (upperAsciiKey) {
    case 'W': return KeyAction::Close;
    case 'R': return KeyAction::Reload;
    case 'M': return KeyAction::Mute;
    case 'O': return selectedIsMoon ? std::optional<KeyAction>(KeyAction::Keep) : std::nullopt;
    default: return std::nullopt;
    }
}

void TabSwitcher::move(Arrow dir) {
    if (!isActive() || !selectedId_) return;
    show();
    if (dir == Arrow::Left || dir == Arrow::Right) {
        const auto r = ring();
        if (r.empty()) return;
        size_t idx = 0;
        if (selectedId_) {
            const auto it = std::find(r.begin(), r.end(), *selectedId_);
            if (it != r.end()) idx = static_cast<size_t>(it - r.begin());
        }
        const size_t next = (dir == Arrow::Left)
            ? ((idx + r.size() - 1) % r.size())
            : ((idx + 1) % r.size());
        selectedId_ = r[next];
        return;
    }

    if (candidates_.empty()) return;
    size_t card = 0;
    if (selectedId_) {
        const auto it = std::find(candidates_.begin(), candidates_.end(), *selectedId_);
        if (it != candidates_.end()) card = static_cast<size_t>(it - candidates_.begin());
    }
    if (dir == Arrow::Up && card >= kColumns) {
        selectedId_ = candidates_[card - kColumns];
    } else if (dir == Arrow::Down && card < kColumns && candidates_.size() > kColumns) {
        selectedId_ = candidates_[std::min(card + kColumns, candidates_.size() - 1)];
    }
}

void TabSwitcher::remove(std::string_view tabId) {
    if (!isActive()) return;
    if (home_ && *home_ == tabId) {
        cancel();
        return;
    }
    const auto before = ring();
    std::optional<size_t> oldIdx;
    for (size_t i = 0; i < before.size(); ++i) {
        if (before[i] == tabId) {
            oldIdx = i;
            break;
        }
    }
    candidates_.erase(std::remove(candidates_.begin(), candidates_.end(), tabId), candidates_.end());
    moons_.erase(std::remove(moons_.begin(), moons_.end(), tabId), moons_.end());
    const auto after = ring();
    if (after.size() <= 1) {
        cancel();
        return;
    }
    if (selectedId_ && *selectedId_ == tabId && oldIdx) {
        selectedId_ = after[*oldIdx % after.size()];
    }
}

std::optional<std::string> TabSwitcher::finish(std::optional<std::string_view> pickingId) {
    const std::optional<std::string> target =
        pickingId ? std::optional<std::string>(*pickingId) : selectedId_;
    const auto r = ring();
    bool valid = false;
    if (target) {
        valid = std::find(r.begin(), r.end(), *target) != r.end();
    }
    cancel();
    return valid ? target : std::nullopt;
}

void TabSwitcher::cancel() {
    if (!isActive() && !revealPending_ && !visible_) return;
    revealPending_ = false;
    revealElapsed_ = 0.0;
    ++generation_;
    candidates_.clear();
    moons_.clear();
    moonsLead_ = false;
    home_.reset();
    selectedId_.reset();
    visible_ = false;
    hasRestPoint_ = false;
    moved_ = false;
    previewRequested_.clear();
    pruneToKept();
}

void TabSwitcher::reset() {
    cancel();
    recentIds_.clear();
    usedIds_.clear();
    previews_.clear();
}

bool TabSwitcher::hover(double x, double y, const std::vector<std::pair<std::string, ChromeRect>>& cardRects) {
    if (!visible_) return false;
    if (!hasRestPoint_) {
        restX_ = x;
        restY_ = y;
        hasRestPoint_ = true;
        return false;
    }
    if (!moved_) {
        if (std::abs(x - restX_) + std::abs(y - restY_) <= kPointerMoveThresholdDip) {
            return false;
        }
        moved_ = true;
    }
    for (const auto& [id, rect] : cardRects) {
        if (rect.contains(x, y)) {
            if (!selectedId_ || *selectedId_ != id) {
                selectedId_ = id;
                return true;
            }
            return false;
        }
    }
    return false;
}

TabSwitcher::ClickOutcome TabSwitcher::click(
    double x,
    double y,
    const ChromeRect& panelRect,
    const std::vector<std::pair<std::string, ChromeRect>>& cardRects) {
    if (!visible_) return ClickOutcome{false, std::nullopt, false};
    if (!panelRect.contains(x, y)) {
        cancel();
        return ClickOutcome{true, std::nullopt, true};
    }
    for (const auto& [id, rect] : cardRects) {
        if (rect.contains(x, y)) {
            return ClickOutcome{true, id, false};
        }
    }
    return ClickOutcome{true, std::nullopt, false};
}

void TabSwitcher::cachePreview(std::string_view tabId,
                               std::string_view address,
                               uint64_t imageToken,
                               uint64_t captureGeneration) {
    if (captureGeneration != generation_) return;
    const auto r = ring();
    const bool shown = visible_ && std::find(r.begin(), r.end(), tabId) != r.end();
    if (!isKept(tabId) && !shown) return;
    previews_[std::string(tabId)] = PreviewEntry{std::string(address), imageToken};
}

std::optional<TabSwitcher::PreviewEntry> TabSwitcher::previewFor(std::string_view tabId,
                                                               std::string_view tabAddress,
                                                               bool isAsleep,
                                                               bool hasKeptPicture) const {
    if (isAsleep && !hasKeptPicture) return std::nullopt;
    const auto it = previews_.find(std::string(tabId));
    if (it == previews_.end() || it->second.address != tabAddress) return std::nullopt;
    return it->second;
}

std::vector<TabSwitcher::PreviewCaptureRequest> TabSwitcher::buildCapturePlan(
    std::optional<std::string_view> activeId,
    const std::function<std::optional<std::string>(std::string_view)>& addressOf,
    const std::function<bool(std::string_view)>& isAsleepFn,
    const std::function<bool(std::string_view)>& hasKeptPictureFn) {
    std::vector<std::string> order;
    const auto r = ring();
    if (selectedId_ && std::find(r.begin(), r.end(), *selectedId_) != r.end()) {
        order.push_back(*selectedId_);
    }
    for (const auto& id : r) {
        if (!selectedId_ || id != *selectedId_) order.push_back(id);
    }

    std::vector<PreviewCaptureRequest> requests;
    size_t idx = 0;
    for (const auto& id : order) {
        if (previewRequested_.contains(id)) continue;
        const auto addr = addressOf ? addressOf(id) : std::nullopt;
        if (!addr) continue;
        const bool isCurrent = activeId && id == *activeId;
        const bool asleep = isAsleepFn ? isAsleepFn(id) : false;
        const bool keptPic = hasKeptPictureFn ? hasKeptPictureFn(id) : false;
        if (!isCurrent && previewFor(id, *addr, asleep, keptPic).has_value()) {
            continue;
        }
        previewRequested_.insert(id);
        requests.push_back(PreviewCaptureRequest{id, static_cast<double>(idx++) * kPreviewStaggerSec});
    }
    return requests;
}

std::optional<std::string> TabSwitcher::lastLeft(const std::vector<std::string>& rowIds,
                                                 std::string_view otherThanId) const {
    std::unordered_set<std::string> valid(rowIds.begin(), rowIds.end());
    for (const auto& r : recentIds_) {
        if (r != otherThanId && valid.contains(r)) return r;
    }
    return std::nullopt;
}

} // namespace search::core
