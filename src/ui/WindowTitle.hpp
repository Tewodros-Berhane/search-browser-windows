#pragma once

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#endif

namespace search::ui {

/// Privacy-safe, 0.25s debounced window title controller (WindowTitle.swift parity).
class WindowTitle {
public:
    using Clock = std::chrono::steady_clock;
    using ApplyCallback = std::function<void(const std::wstring& title)>;

    static constexpr double settleSeconds = 0.25;

    /// Returns "Private Tab" when private, trimmed `customName` or `pageTitle`, `urlHost`, or "Search".
    static std::string format(std::string_view pageTitle,
                              const std::optional<std::string>& customName = std::nullopt,
                              bool isPrivate = false,
                              std::string_view urlHost = {});

    static std::wstring utf8ToWide(std::string_view utf8);

    explicit WindowTitle(ApplyCallback onApply = nullptr);

    void setApplyCallback(ApplyCallback onApply);

    /// Sets window title immediately if formatted text differs from current title. Returns true if applied.
    bool applyImmediate(std::string_view pageTitle,
                        const std::optional<std::string>& customName = std::nullopt,
                        bool isPrivate = false,
                        std::string_view urlHost = {});

    /// Schedules a debounced title update (`settleSeconds`), coalescing intermediate edits to the latest title.
    void scheduleSoon(std::string_view pageTitle,
                      const std::optional<std::string>& customName = std::nullopt,
                      bool isPrivate = false,
                      Clock::time_point now = Clock::now(),
                      std::string_view urlHost = {});

    /// Flushes pending debounced title update once `now >= deadline`. Returns true if title changed & applied.
    bool tick(Clock::time_point now = Clock::now());

    bool hasPending() const noexcept { return pending_; }
    const std::wstring& current() const noexcept { return current_; }

#ifdef _WIN32
    static ApplyCallback hwndApplier(HWND hwnd);
#endif

private:
    ApplyCallback onApply_;
    std::wstring current_;
    bool pending_ = false;
    Clock::time_point deadline_{};
    std::string pendingPage_;
    std::optional<std::string> pendingCustom_;
    bool pendingPrivate_ = false;
    std::string pendingHost_;
};

} // namespace search::ui
