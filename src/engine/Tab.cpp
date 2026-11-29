#include "engine/Tab.hpp"
#include "core/PrefsStore.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace search::engine {

namespace {

std::string lowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string stripWww(std::string host) {
    if (host.rfind("www.", 0) == 0 && host.size() > 4) {
        return host.substr(4);
    }
    return host;
}

} // namespace

std::string AutoplayPolicy::keyForHost(std::string_view hostLower) {
    return "autoplay." + lowerAscii(hostLower);
}

bool AutoplayPolicy::isAllowed(const core::PrefsStore& store, std::string_view hostLower) {
    if (hostLower.empty()) {
        return false;
    }
    return store.boolOr(keyForHost(hostLower), false);
}

void AutoplayPolicy::setAllowed(core::PrefsStore& store, std::string_view hostLower, bool allow) {
    if (hostLower.empty()) {
        return;
    }
    const std::string key = keyForHost(hostLower);
    if (allow) {
        store.setBool(key, true);
    } else {
        store.remove(key);
    }
}

AutoplayDecision AutoplayPolicy::resolve(const core::PrefsStore& store,
                                         bool globalWaitsForPlay,
                                         bool isPrivate,
                                         std::string_view hostLower,
                                         bool userClickedPlay) {
    if (!isPrivate && !hostLower.empty() && isAllowed(store, hostLower)) {
        return AutoplayDecision::Allow;
    }
    if (globalWaitsForPlay) {
        return userClickedPlay ? AutoplayDecision::Allow : AutoplayDecision::AllowWithoutSound;
    }
    return AutoplayDecision::Default;
}

std::string_view pageEndMessage(PageEndReason reason) noexcept {
    switch (reason) {
    case PageEndReason::MemoryLimit: return "This page kept running out of memory.";
    default: return "This page kept crashing.";
    }
}

bool CrashCount::recordAndShouldRecover(Clock::time_point now) {
    const auto cutoff = now - std::chrono::milliseconds(static_cast<long long>(windowSeconds * 1000.0));
    timestamps_.erase(
        std::remove_if(timestamps_.begin(), timestamps_.end(), [cutoff](Clock::time_point t) {
            return t <= cutoff;
        }),
        timestamps_.end());
    timestamps_.push_back(now);
    gaveUp_ = timestamps_.size() > maxRecoveriesInWindow;
    return !gaveUp_;
}

void CrashCount::reset() noexcept {
    timestamps_.clear();
    gaveUp_ = false;
}

Tab::Tab(uint64_t id, bool isPrivate)
    : id_(id), isPrivate_(isPrivate), privateRootId_(isPrivate ? id : 0), dnsRetry_(id) {}

void Tab::setCustomName(std::optional<std::string> name) { customName_ = std::move(name); }

void Tab::setPin(std::optional<std::string> pinId,
                 std::optional<std::string> pinTitle,
                 std::optional<std::string> pinHomeUrl) {
    pinId_ = std::move(pinId);
    pinTitle_ = std::move(pinTitle);
    pinHomeUrl_ = std::move(pinHomeUrl);
}

void Tab::setGroupId(std::optional<std::string> groupId) { groupId_ = std::move(groupId); }

std::string Tab::label() const {
    if (customName_.has_value() && !customName_->empty()) {
        return *customName_;
    }
    if (internalPage_.has_value()) {
        return internalPage_->title;
    }
    if (pinId_.has_value() && asleep_ && pinTitle_.has_value() && !pinTitle_->empty() &&
        (!pinHomeUrl_.has_value() || pinHomeUrl_->empty() || url_ == *pinHomeUrl_)) {
        return *pinTitle_;
    }
    if (isPopup_) {
        const auto host = DNSRetryPolicy::parseUrl(url_).hostLower;
        if (!host.empty()) {
            return stripWww(host);
        }
    }
    if (!title_.empty()) {
        return title_;
    }
    if (!url_.empty()) {
        const auto host = DNSRetryPolicy::parseUrl(url_).hostLower;
        return host.empty() ? url_ : stripWww(host);
    }
    return "New Tab";
}

void Tab::setLoading(bool loading, double progress) noexcept {
    loading_ = loading;
    loadingProgress_ = std::clamp(progress, 0.0, 1.0);
}

void Tab::setFailure(std::optional<std::string> message, std::string_view atUrl) {
    failure_ = std::move(message);
    if (!failure_.has_value()) {
        failedUrl_.clear();
        dead_ = false;
    } else if (!atUrl.empty()) {
        failedUrl_ = std::string(atUrl);
    }
}

void Tab::markSleep(std::shared_ptr<KeptPicture> cover) {
    asleep_ = true;
    hasWebView_ = false;
    loading_ = false;
    painted_ = false;
    playingAudio_ = false;
    cameraOrMicActive_ = false;
    hasUnsavedDraft_ = false;
    userClickedPlay_ = false;
    cover_ = std::move(cover);
    ++coverVersion_;
}

void Tab::beginWake() noexcept {
    asleep_ = false;
    stale_ = false;
}

void Tab::onNavigationStarted(std::string_view targetUrl) {
    const bool sameWakeTarget = (!url_.empty() && url_ == targetUrl && cover_ != nullptr && !painted_);
    url_ = std::string(targetUrl);
    asleep_ = false;
    if (!sameWakeTarget) {
        cover_.reset();
        ++coverVersion_;
    }
    if (internalPage_.has_value()) {
        behind_ = std::move(internalPage_);
        internalPage_.reset();
    }
    // `Tab.swift:2233`: keep the failure card visible while retrying/reloading the same failed URL
    // until the navigation actually commits or completes otherwise.
    if (failedUrl_.empty() || failedUrl_ != url_ || !failure_.has_value()) {
        failure_.reset();
        failedUrl_.clear();
    }
    dead_ = false;
    painted_ = false;
    hasUnsavedDraft_ = false;
    userClickedPlay_ = false;
    showsPDF_ = false;
    loading_ = true;
}

void Tab::onNavigationCommitted(std::string_view committedUrl) {
    committedUrl_ = std::string(committedUrl);
    url_ = committedUrl_;
    ++documentGeneration_;
    painted_ = false;
    hasUnsavedDraft_ = false;
    failure_.reset();
    failedUrl_.clear();
    dead_ = false;
    stale_ = false;
    dnsRetry_.stop();
}

void Tab::onTitleChanged(std::string_view newTitle) { title_ = std::string(newTitle); }

void Tab::onHistoryChanged(bool canGoBack, bool canGoForward) {
    webCanGoBack_ = canGoBack;
    webCanGoForward_ = canGoForward;
}

double Tab::clampZoom(double value, bool isPdf) noexcept {
    const double lo = isPdf ? pdfZoomMin : regularZoomMin;
    const double hi = isPdf ? pdfZoomMax : regularZoomMax;
    return std::clamp(value, lo, hi);
}

bool Tab::setZoom(double value, core::PrefsStore* store, double defaultZoom) {
    const double wanted = clampZoom(value, showsPDF_);
    if (std::abs(wanted - zoom_) <= zoomTolerance) {
        return false;
    }
    zoom_ = wanted;
    if (!showsPDF_ && store && !isPrivate_) {
        const std::string host = DNSRetryPolicy::parseUrl(url_).hostLower;
        if (!host.empty()) {
            const std::string key = "zoom." + host;
            if (std::abs(zoom_ - defaultZoom) < defaultZoomRemoveTolerance) {
                store->remove(key);
            } else {
                store->setDouble(key, zoom_);
            }
        }
    }
    return true;
}

bool Tab::magnifyBy(double factor, core::PrefsStore* store, double defaultZoom) {
    return setZoom(zoom_ * factor, store, defaultZoom);
}

bool Tab::resetZoom(core::PrefsStore* store, double defaultZoom) {
    const double target = showsPDF_ ? 1.0 : defaultZoom;
    return setZoom(target, store, defaultZoom);
}

double Tab::applyRememberedZoom(const core::PrefsStore& store, double defaultZoom) {
    const std::string host = DNSRetryPolicy::parseUrl(url_).hostLower;
    double target = defaultZoom;
    if (!host.empty()) {
        if (const auto kept = store.getDouble("zoom." + host); kept.has_value()) {
            target = clampZoom(*kept, false);
        }
    }
    if (std::abs(target - zoom_) > zoomTolerance) {
        zoom_ = target;
    }
    return zoom_;
}

void Tab::setReadingProgress(double progress) noexcept {
    const double clamped = std::clamp(progress, 0.0, 1.0);
    readingProgress_ = std::round(clamped * 100.0) / 100.0;
}

void Tab::showInternalPage(const InternalPageRef& next, bool stepping) {
    if (internalPage_.has_value() && !(*internalPage_ == next) && stepping && internalPage_->kind != next.kind) {
        trail_.push_back(*internalPage_);
        ahead_.clear();
    }
    if (!url_.empty() || hasWebView_) {
        url_.clear();
        committedUrl_.clear();
        failedUrl_.clear();
        hasWebView_ = false;
        loading_ = false;
        painted_ = false;
        failure_.reset();
        cover_.reset();
        behind_.reset();
        trail_.clear();
        ahead_.clear();
    }
    internalPage_ = next;
    title_ = next.title;
}

bool Tab::canGoBack() const noexcept {
    if (internalPage_.has_value()) {
        return !trail_.empty();
    }
    return webCanGoBack_ || behind_.has_value() || (!failedUrl_.empty() && !committedUrl_.empty());
}

bool Tab::canGoForward() const noexcept {
    if (internalPage_.has_value()) {
        return !ahead_.empty();
    }
    return webCanGoForward_;
}

bool Tab::stepInternalBack() {
    if (!internalPage_.has_value() || trail_.empty()) {
        return false;
    }
    ahead_.push_back(*internalPage_);
    internalPage_ = std::move(trail_.back());
    trail_.pop_back();
    title_ = internalPage_->title;
    return true;
}

bool Tab::stepInternalForward() {
    if (!internalPage_.has_value() || ahead_.empty()) {
        return false;
    }
    trail_.push_back(*internalPage_);
    internalPage_ = std::move(ahead_.back());
    ahead_.pop_back();
    title_ = internalPage_->title;
    return true;
}

std::optional<InternalPageRef> Tab::takeBehindInternalPage() {
    if (!behind_.has_value()) {
        return std::nullopt;
    }
    auto out = std::move(behind_);
    behind_.reset();
    return out;
}

bool Tab::recoverFromCrash(PageEndReason reason, CrashCount::Clock::time_point now) {
    if (url_.empty()) {
        return false;
    }
    if (!crashes_.recordAndShouldRecover(now)) {
        failure_ = std::string(pageEndMessage(reason));
        dead_ = true;
        return false;
    }
    failure_.reset();
    dead_ = false;
    return true;
}

SleepTabState Tab::toSleepState(bool visible,
                                  bool shut,
                                  bool inParkedSpace,
                                  bool openerOfVisibleTab,
                                  bool bench) const noexcept {
    SleepTabState s;
    s.tabId = id_;
    s.touchedSeconds = touchedSeconds_;
    s.visible = visible;
    s.shut = shut;
    s.pinned = pinId_.has_value();
    s.inParkedSpace = inParkedSpace;
    s.notifiesAllowed = notifiesAllowed_;
    s.bench = bench;
    s.blank = isBlank();
    s.asleep = asleep_;
    s.hasWebView = hasWebView_;
    s.loading = loading_;
    s.devToolsOpen = devToolsOpen_;
    s.keptAwakeSite = keptAwake_;
    s.playingAudio = isNoisy();
    s.floatingVideo = floatingVideo_;
    s.cameraOrMicActive = cameraOrMicActive_;
    s.screenRecording = screenRecording_;
    s.downloading = downloading_;
    s.pendingDialog = pendingDialog_;
    s.openerOfVisibleTab = openerOfVisibleTab;
    s.hasUnsavedDraft = hasUnsavedDraft_;
    return s;
}

} // namespace search::engine
