#pragma once

#include <functional>
#include <string_view>
#include <unordered_map>

namespace search::ui {

/// Tracks Search's overlay scrollbar fading preference and provides WebView2 CSS injection (Scrollbars.swift parity).
class ScrollbarsPolicy {
public:
    using Observer = std::function<void(bool fade)>;

    bool fade() const noexcept { return fade_; }
    void setFade(bool enabled);

    uint64_t addObserver(Observer cb);
    void removeObserver(uint64_t token);

    /// CSS / JS injection snippet enabling thin auto-hiding overlay scrollbars inside WebView2 pages when `fade()` is on.
    std::string_view webViewScript() const noexcept;

private:
    bool fade_ = false;
    uint64_t nextToken_ = 0;
    std::unordered_map<uint64_t, Observer> observers_;
};

} // namespace search::ui
