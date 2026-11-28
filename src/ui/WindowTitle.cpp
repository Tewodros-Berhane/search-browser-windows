#include "ui/WindowTitle.hpp"

#include <chrono>

namespace search::ui {

namespace {

std::string_view trimWhitespace(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

} // namespace

std::string WindowTitle::format(std::string_view pageTitle,
                                const std::optional<std::string>& customName,
                                bool isPrivate,
                                std::string_view urlHost) {
    if (isPrivate) {
        return "Private Tab";
    }
    const std::string_view raw = customName.has_value() ? std::string_view(*customName) : pageTitle;
    const std::string_view trimmed = trimWhitespace(raw);
    if (!trimmed.empty()) {
        return std::string(trimmed);
    }
    const std::string_view hostTrimmed = trimWhitespace(urlHost);
    if (!hostTrimmed.empty()) {
        return std::string(hostTrimmed);
    }
    return "Search";
}

std::wstring WindowTitle::utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
#ifdef _WIN32
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
#else
    return std::wstring(utf8.begin(), utf8.end());
#endif
}

WindowTitle::WindowTitle(ApplyCallback onApply) : onApply_(std::move(onApply)) {}

void WindowTitle::setApplyCallback(ApplyCallback onApply) { onApply_ = std::move(onApply); }

bool WindowTitle::applyImmediate(std::string_view pageTitle,
                                 const std::optional<std::string>& customName,
                                 bool isPrivate,
                                 std::string_view urlHost) {
    pending_ = false;
    const std::wstring formatted = utf8ToWide(format(pageTitle, customName, isPrivate, urlHost));
    if (formatted == current_) {
        return false;
    }
    current_ = formatted;
    if (onApply_) {
        onApply_(current_);
    }
    return true;
}

void WindowTitle::scheduleSoon(std::string_view pageTitle,
                               const std::optional<std::string>& customName,
                               bool isPrivate,
                               Clock::time_point now,
                               std::string_view urlHost) {
    pendingPage_ = std::string(pageTitle);
    pendingCustom_ = customName;
    pendingPrivate_ = isPrivate;
    pendingHost_ = std::string(urlHost);
    if (!pending_) {
        pending_ = true;
        deadline_ = now + std::chrono::milliseconds(static_cast<long long>(settleSeconds * 1000.0));
    }
}

bool WindowTitle::tick(Clock::time_point now) {
    if (!pending_ || now < deadline_) {
        return false;
    }
    const std::string page = std::move(pendingPage_);
    const std::optional<std::string> custom = std::move(pendingCustom_);
    const bool priv = pendingPrivate_;
    const std::string host = std::move(pendingHost_);
    return applyImmediate(page, custom, priv, host);
}

#ifdef _WIN32
WindowTitle::ApplyCallback WindowTitle::hwndApplier(HWND hwnd) {
    return [hwnd](const std::wstring& title) {
        if (!hwnd || !IsWindow(hwnd)) {
            return;
        }
        wchar_t existing[512]{};
        const int len = GetWindowTextW(hwnd, existing, static_cast<int>(std::size(existing)));
        if (len >= 0 && std::wstring_view(existing, static_cast<size_t>(len)) == title) {
            return;
        }
        SetWindowTextW(hwnd, title.c_str());
    };
}
#endif

} // namespace search::ui
