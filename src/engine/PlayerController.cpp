#include "engine/PlayerController.hpp"

#include <algorithm>

namespace search::engine {

PlayerController::PlayerController(TabManager& tabManager, core::Preferences& prefs)
    : tabManager_(tabManager), prefs_(prefs) {
    backend_.runInAllFrames = [this](uint64_t tabId, const std::wstring& js, std::function<void()> onDone) {
        if (WebViewHost* host = tabManager_.hostFor(tabId); host && host->isReady()) {
            host->executeScriptInAllFrames(js, std::move(onDone));
            return;
        }
        if (onDone) onDone();
    };
    TabManager::PlayerSink sink;
    sink.onAudioOrMuteChanged = [this](uint64_t tid, bool noisy) { heard(tid, noisy); };
    sink.onNavigatedOrRested = [this](uint64_t tid) { onTabNavigatedOrClosed(tid); };
    sink.onSelected = [this](uint64_t tid) {
        if (const Tab* t = tabManager_.findTab(tid); t && t->isStilled()) {
            handPause(tid);
        }
    };
    tabManager_.setPlayerSink(std::move(sink));
}

PlayerController::~PlayerController() {
    tabManager_.setPlayerSink({});
    if (alive_) *alive_ = false;
}

std::wstring PlayerController::stillScript() {
    return L"(() => {"
           L"  const held = window.__officeStilled || [];"
           L"  for (const el of document.querySelectorAll('audio, video')) {"
           L"    if (!el.paused) {"
           L"      el.pause();"
           L"      if (!held.includes(el)) held.push(el);"
           L"    }"
           L"  }"
           L"  window.__officeStilled = held;"
           L"})();";
}

std::wstring PlayerController::againScript() {
    return L"(() => {"
           L"  const held = window.__officeStilled;"
           L"  window.__officeStilled = null;"
           L"  if (!Array.isArray(held)) return;"
           L"  for (const el of held) {"
           L"    if (el && el.isConnected && el.paused) {"
           L"      Promise.resolve(el.play()).catch(() => {});"
           L"    }"
           L"  }"
           L"})();";
}

std::wstring PlayerController::hushScript() {
    return L"(() => {"
           L"  const played = window.__officePlayed;"
           L"  if (!played || typeof played.has !== 'function') return;"
           L"  for (const el of document.querySelectorAll('audio, video')) {"
           L"    if (!el.paused) continue;"
           L"    if (played.has(el) && !el.muted) el.muted = true;"
           L"  }"
           L"})();";
}

void PlayerController::executeFrames(uint64_t tabId, const std::wstring& js, std::function<void()> onDone) {
    if (backend_.runInAllFrames) {
        backend_.runInAllFrames(tabId, js, std::move(onDone));
    } else if (onDone) {
        onDone();
    }
}

void PlayerController::notifyChanged() {
    if (onChanged_) onChanged_();
}

void PlayerController::heard(uint64_t tabId, bool noisy) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab) {
        sounding_.erase(std::remove(sounding_.begin(), sounding_.end(), tabId), sounding_.end());
        return;
    }
    if (noisy) {
        if (tab->isStilled()) tab->setStilled(false);
        if (tab->isMediaSuspended()) {
            tab->setMediaSuspended(false);
            if (backend_.setMediaSuspendedNative) {
                backend_.setMediaSuspendedNative(tabId, false);
            }
        }
        heldMediaTabId_ = tabId;
        quietRemainingSec_ = 0.0;
        if (sounding_.empty() || sounding_.back() != tabId) {
            sounding_.erase(std::remove(sounding_.begin(), sounding_.end(), tabId), sounding_.end());
            sounding_.push_back(tabId);
        }
    } else {
        if (heldMediaTabId_ && *heldMediaTabId_ == tabId && !tab->isStilled()) {
            quietRemainingSec_ = kMediaQuietDelaySec;
        }
        if (!tab->isStilled()) {
            sounding_.erase(std::remove(sounding_.begin(), sounding_.end(), tabId), sounding_.end());
        }
    }
    notifyChanged();
}

void PlayerController::onTabNavigatedOrClosed(uint64_t tabId) {
    handPause(tabId);
    if (heldMediaTabId_ && *heldMediaTabId_ == tabId) {
        heldMediaTabId_.reset();
        quietRemainingSec_ = 0.0;
    }
}

void PlayerController::onAppDeactivated() {
    heldMediaTabId_.reset();
    quietRemainingSec_ = 0.0;
}

void PlayerController::tick(double dtSeconds) {
    if (quietRemainingSec_ > 0.0 && dtSeconds > 0.0) {
        quietRemainingSec_ -= dtSeconds;
        if (quietRemainingSec_ <= 0.0) {
            quietRemainingSec_ = 0.0;
            heldMediaTabId_.reset();
        }
    }
}

std::vector<uint64_t> PlayerController::players() const {
    if (!prefs_.showsPlayer() || !prefs_.sidebar() || prefs_.iconColumn() || sounding_.empty()) {
        return {};
    }
    std::vector<uint64_t> out;
    for (auto it = sounding_.rbegin(); it != sounding_.rend(); ++it) {
        const uint64_t tid = *it;
        if (tabManager_.isTabOnScreen(tid)) continue;
        const Tab* tab = tabManager_.findTab(tid);
        if (!tab) continue;
        if (tab->toSleepState(false, false, false).floatingVideo) continue;
        if (!tab->isNoisy() && !tab->isStilled()) continue;
        out.push_back(tid);
    }
    return out;
}

std::optional<uint64_t> PlayerController::activePlayerTabId() const {
    const auto list = players();
    if (list.empty()) return std::nullopt;
    return list.front();
}

bool PlayerController::still(uint64_t tabId) {
    if (!prefs_.showsPlayer()) return false;
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || !tab->isNoisy() || !tab->hasWebView() || tab->isAsleep()) {
        return false;
    }

    const uint64_t gen = tab->documentGeneration();
    tab->setStilled(true);
    heldMediaTabId_ = tabId;
    quietRemainingSec_ = 0.0;
    notifyChanged();

    auto life = alive_;
    executeFrames(tabId, stillScript(), [this, life, tabId, gen]() {
        if (!*life) return;
        Tab* t = tabManager_.findTab(tabId);
        // Lifetime guard: abort suspension if closed, navigated (`documentGeneration` changed), slept, or un-stilled.
        if (!t || !t->hasWebView() || t->isAsleep() || t->documentGeneration() != gen || !t->isStilled() ||
            t->isMediaSuspended()) {
            return;
        }
        if (backend_.setMediaSuspendedNative && backend_.setMediaSuspendedNative(tabId, true)) {
            t->setMediaSuspended(true);
        }
        notifyChanged();
    });
    return true;
}

bool PlayerController::playAgain(uint64_t tabId) {
    if (!prefs_.showsPlayer()) return false;
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || !tab->isStilled() || !tab->hasWebView() || tab->isAsleep()) {
        return false;
    }

    const uint64_t gen = tab->documentGeneration();
    if (tab->isMediaSuspended()) {
        tab->setMediaSuspended(false);
        if (backend_.setMediaSuspendedNative) {
            backend_.setMediaSuspendedNative(tabId, false);
        }
    }
    executeFrames(tabId, againScript(), [this, tabId, gen]() {
        if (Tab* t = tabManager_.findTab(tabId); t && t->documentGeneration() == gen) {
            t->setStilled(false);
            notifyChanged();
        }
    });
    return true;
}

bool PlayerController::handPause(uint64_t tabId) {
    sounding_.erase(std::remove(sounding_.begin(), sounding_.end(), tabId), sounding_.end());
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab) {
        notifyChanged();
        return false;
    }
    const bool wasStilled = tab->isStilled();
    const bool wasSuspended = tab->isMediaSuspended();
    tab->setStilled(false);
    tab->setMediaSuspended(false);
    if (wasSuspended && backend_.setMediaSuspendedNative) {
        // Pause DOM elements before lifting suspension so playback doesn't auto-resume (`Tab.swift:2424`).
        executeFrames(tabId, stillScript(), [this, tabId]() {
            if (backend_.setMediaSuspendedNative) {
                backend_.setMediaSuspendedNative(tabId, false);
            }
        });
    }
    notifyChanged();
    return wasStilled || wasSuspended;
}

bool PlayerController::goToPlayer(uint64_t tabId) {
    if (tabManager_.findTab(tabId)) {
        return tabManager_.selectTab(tabId);
    }
    if (switchToParkedFn_) {
        return switchToParkedFn_(tabId);
    }
    return false;
}

void PlayerController::preview(uint64_t tabId, std::function<void(std::shared_ptr<KeptPicture>)> cb, int maxWidthPx) {
    tabManager_.captureTabPreview(tabId, std::move(cb), maxWidthPx);
}

} // namespace search::engine
