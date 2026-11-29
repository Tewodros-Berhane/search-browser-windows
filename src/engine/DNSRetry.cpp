#include "engine/DNSRetry.hpp"

#include <algorithm>
#include <cctype>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#endif

namespace search::engine {

namespace {

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string toUpperAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::toupper(ch)));
    }
    return out;
}

} // namespace

LookupError DNSRetryPolicy::fromWebView2Status(int webErrorStatus) noexcept {
    // Exact values from WebView2.h COREWEBVIEW2_WEB_ERROR_STATUS:
    // 1..4/15 = cert errors, 6 = SERVER_UNREACHABLE, 7 = TIMEOUT, 9 = CONNECTION_ABORTED,
    // 10 = CONNECTION_RESET, 11 = DISCONNECTED, 12 = CANNOT_CONNECT, 13 = HOST_NAME_NOT_RESOLVED
    switch (webErrorStatus) {
    case 1:
    case 2:
    case 3:
    case 4:
        return LookupError::UntrustedCert;
    case 13: return LookupError::HostNotFound;
    case 9:
    case 10: return LookupError::ConnectionAborted;
    case 6:
    case 12: return LookupError::CannotConnect;
    case 11: return LookupError::Disconnected;
    case 7: return LookupError::TimedOut;
    default: return LookupError::Other;
    }
}

std::string_view DNSRetryPolicy::messageForError(LookupError err) noexcept {
    switch (err) {
    case LookupError::HostNotFound:
    case LookupError::DnsFailed:
        return "Couldn't find this site.";
    case LookupError::UntrustedCert:
        return "The connection isn't secure.";
    case LookupError::CannotConnect:
        return "The site refused the connection.";
    case LookupError::Disconnected:
        return "No connection.";
    case LookupError::TimedOut:
        return "The site took too long to answer.";
    case LookupError::ConnectionAborted:
        return "The connection was interrupted.";
    default:
        return "The page didn't load.";
    }
}

std::optional<double> DNSRetryPolicy::delayAfter(size_t done) noexcept {
    if (done < delays.size()) {
        return delays[done];
    }
    return std::nullopt;
}

DNSRetryPolicy::UrlParts DNSRetryPolicy::parseUrl(std::string_view url) {
    UrlParts parts;
    const size_t schemePos = url.find("://");
    if (schemePos == std::string_view::npos || schemePos == 0) {
        return parts;
    }
    parts.schemeLower = toLowerAscii(url.substr(0, schemePos));

    std::string_view rest = url.substr(schemePos + 3);
    const size_t slashPos = rest.find_first_of("/?#");
    if (slashPos != std::string_view::npos) {
        rest = rest.substr(0, slashPos);
    }
    const size_t atPos = rest.rfind('@');
    if (atPos != std::string_view::npos) {
        rest = rest.substr(atPos + 1);
    }
    if (!rest.empty() && rest.front() == '[') {
        const size_t closeBracket = rest.find(']');
        if (closeBracket != std::string_view::npos) {
            parts.hostLower = toLowerAscii(rest.substr(1, closeBracket - 1));
        }
        return parts;
    }
    const size_t colonPos = rest.find(':');
    if (colonPos != std::string_view::npos) {
        rest = rest.substr(0, colonPos);
    }
    parts.hostLower = toLowerAscii(rest);
    return parts;
}

bool DNSRetryPolicy::mayRetry(std::string_view url,
                              std::string_view method,
                              bool isForm,
                              bool guessed,
                              bool knownHost) {
    const UrlParts parsed = parseUrl(url);
    if (parsed.schemeLower != "http" && parsed.schemeLower != "https") {
        return false;
    }
    if (parsed.hostLower.empty()) {
        return false;
    }

    int nonEmptyLabels = 0;
    size_t start = 0;
    while (start <= parsed.hostLower.size()) {
        const size_t dot = parsed.hostLower.find('.', start);
        const size_t end = (dot == std::string::npos) ? parsed.hostLower.size() : dot;
        if (end > start) {
            ++nonEmptyLabels;
        }
        if (dot == std::string::npos) {
            break;
        }
        start = dot + 1;
    }
    if (nonEmptyLabels < 2) {
        return false;
    }

    const std::string upperMethod = method.empty() ? std::string("GET") : toUpperAscii(method);
    if ((upperMethod != "GET" && upperMethod != "HEAD") || isForm) {
        return false;
    }

    return !guessed || knownHost;
}

void DNSRetry::going(std::string_view url, std::string_view method, bool isForm) {
    askedUrl_ = std::string(url);
    askedMethod_ = method.empty() ? std::string("GET") : std::string(method);
    askedForm_ = isForm;

    const auto parsed = DNSRetryPolicy::parseUrl(url);
    if (!guessedHostLower_.empty() && guessedHostLower_ != parsed.hostLower) {
        guessedHostLower_.clear();
    }
    if (!url_.empty() && url_ != url) {
        stop();
    }
}

void DNSRetry::typedGuess(std::string_view url) {
    guessedHostLower_ = DNSRetryPolicy::parseUrl(url).hostLower;
}

std::string_view DNSRetry::failed(std::string_view url,
                                  bool inSight,
                                  const std::function<bool(std::string_view hostLower)>& isKnownHost,
                                  Clock::time_point now) {
    retrying_ = false;
    if (url_.empty() || url_ != url) {
        stop();
        url_ = std::string(url);
        done_ = 0;

        const bool hasAsked = (!askedUrl_.empty() && askedUrl_ == url);
        const std::string_view method = hasAsked ? std::string_view(askedMethod_) : std::string_view("GET");
        const bool isForm = hasAsked ? askedForm_ : false;
        const std::string hostLower = DNSRetryPolicy::parseUrl(url).hostLower;
        const bool isGuessed = !guessedHostLower_.empty() && guessedHostLower_ == hostLower;
        const bool known = isGuessed ? (isKnownHost ? isKnownHost(hostLower) : false) : true;
        eligible_ = DNSRetryPolicy::mayRetry(url, method, isForm, isGuessed, known);
    }

    timerArmed_ = false;
    nextWait_ = eligible_ ? DNSRetryPolicy::delayAfter(done_) : std::nullopt;
    if (!nextWait_.has_value()) {
        waitingForSight_ = false;
        return DNSRetryPolicy::gaveUpMessage;
    }

    if (inSight) {
        waitingForSight_ = false;
        timerArmed_ = true;
        deadline_ = now + std::chrono::milliseconds(static_cast<long long>(*nextWait_ * 1000.0));
    } else {
        waitingForSight_ = true;
    }
    return DNSRetryPolicy::tryingMessage;
}

void DNSRetry::stop() noexcept {
    timerArmed_ = false;
    waitingForSight_ = false;
    retrying_ = false;
    nextWait_.reset();
    url_.clear();
    eligible_ = false;
}

bool DNSRetry::fire(bool inSight,
                    std::string_view activeFailedUrl,
                    const ReloadFn& reloadFn) {
    if (!timerArmed_ && !waitingForSight_) {
        return false;
    }
    timerArmed_ = false;
    if (url_.empty() || activeFailedUrl.empty() || activeFailedUrl != url_) {
        stop();
        return false;
    }
    if (!inSight) {
        waitingForSight_ = true;
        return false;
    }
    waitingForSight_ = false;
    retrying_ = true;
    ++done_;
    if (reloadFn) {
        reloadFn(tabId_);
    }
    return true;
}

bool DNSRetry::tick(Clock::time_point now,
                    bool inSight,
                    std::string_view activeFailedUrl,
                    const ReloadFn& reloadFn) {
    if (timerArmed_ && now >= deadline_) {
        fire(inSight, activeFailedUrl, reloadFn);
    }
    return isPending();
}

bool DNSRetry::onShown(std::string_view activeFailedUrl, const ReloadFn& reloadFn) {
    if (!waitingForSight_) {
        return false;
    }
    return fire(true, activeFailedUrl, reloadFn);
}

bool DNSRetry::onNetworkChanged(bool inSight,
                                std::string_view activeFailedUrl,
                                const ReloadFn& reloadFn) {
    if (!timerArmed_ || !inSight) {
        return false;
    }
    return fire(true, activeFailedUrl, reloadFn);
}

std::unordered_map<std::string, int>& DNSRetry::testFailuresMap() {
    static std::unordered_map<std::string, int> kFailures;
    return kFailures;
}

void DNSRetry::setTestFailures(std::string hostLower, int count) {
    hostLower = toLowerAscii(hostLower);
    if (count <= 0) {
        testFailuresMap().erase(hostLower);
    } else {
        testFailuresMap()[std::move(hostLower)] = count;
    }
}

void DNSRetry::clearTestFailures() { testFailuresMap().clear(); }

bool DNSRetry::consumeFailureForTest(std::string_view url, bool isTesting) {
    if (!isTesting) {
        return false;
    }
    const std::string hostLower = DNSRetryPolicy::parseUrl(url).hostLower;
    if (hostLower.empty()) {
        return false;
    }
    auto& m = testFailuresMap();
    const auto it = m.find(hostLower);
    if (it == m.end() || it->second <= 0) {
        return false;
    }
    --(it->second);
    if (it->second <= 0) {
        m.erase(it);
    }
    return true;
}

DNSRetryCoordinator::~DNSRetryCoordinator() { stopNetworkMonitor(); }

void DNSRetryCoordinator::startNetworkMonitor(std::function<void()> onConnectivityRestored, DispatchFn dispatch) {
    stopNetworkMonitor();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        callback_ = std::move(onConnectivityRestored);
        dispatch_ = std::move(dispatch);
    }
#ifdef _WIN32
    initializedSeen_ = false;
    HANDLE reg = nullptr;
    auto onIpChange = [](PVOID callerContext, PMIB_IPINTERFACE_ROW row, MIB_NOTIFICATION_TYPE notifType) {
        auto* self = static_cast<DNSRetryCoordinator*>(callerContext);
        if (!self) {
            return;
        }
        if (notifType == MibInitialNotification) {
            self->initializedSeen_ = true;
            return;
        }
        // Only fire when an interface is added/updated and connected (`Connected == TRUE`), never on teardown.
        if (notifType == MibDeleteInstance || (row && row->Connected == FALSE)) {
            return;
        }
        std::function<void()> cb;
        DispatchFn disp;
        {
            std::lock_guard<std::mutex> lock(self->mutex_);
            cb = self->callback_;
            disp = self->dispatch_;
        }
        if (!cb) {
            return;
        }
        if (disp) {
            disp([cb = std::move(cb)]() {
                if (cb) cb();
            });
        } else {
            cb();
        }
    };
    if (NotifyIpInterfaceChange(AF_UNSPEC, onIpChange, this, TRUE, &reg) == NO_ERROR) {
        handle_ = reg;
    }
#endif
}

void DNSRetryCoordinator::stopNetworkMonitor() {
#ifdef _WIN32
    if (handle_) {
        CancelMibChangeNotify2(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
    }
#endif
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = nullptr;
    dispatch_ = nullptr;
}

} // namespace search::engine
