#include "ui/ScrollbarsPolicy.hpp"

namespace search::ui {

namespace {

constexpr std::string_view kOverlayScrollbarScript = R"JS(
(() => {
  if (window.__searchFadeScrollbars) return;
  window.__searchFadeScrollbars = true;
  const style = document.createElement('style');
  style.id = 'search-fade-scrollbars';
  style.textContent = `
    ::-webkit-scrollbar { width: 8px; height: 8px; background: transparent; }
    ::-webkit-scrollbar-thumb { background: rgba(128,128,128,0.28); border-radius: 4px; }
    ::-webkit-scrollbar-thumb:hover { background: rgba(128,128,128,0.52); }
    ::-webkit-scrollbar-corner { background: transparent; }
  `;
  (document.head || document.documentElement).appendChild(style);
})();
)JS";

constexpr std::string_view kRemoveScrollbarScript = R"JS(
(() => {
  window.__searchFadeScrollbars = false;
  const el = document.getElementById('search-fade-scrollbars');
  if (el) el.remove();
})();
)JS";

} // namespace

void ScrollbarsPolicy::setFade(bool enabled) {
    if (fade_ == enabled) {
        return;
    }
    fade_ = enabled;
    for (const auto& [tok, cb] : observers_) {
        (void)tok;
        if (cb) {
            cb(fade_);
        }
    }
}

uint64_t ScrollbarsPolicy::addObserver(Observer cb) {
    const uint64_t tok = ++nextToken_;
    observers_.emplace(tok, std::move(cb));
    return tok;
}

void ScrollbarsPolicy::removeObserver(uint64_t token) { observers_.erase(token); }

std::string_view ScrollbarsPolicy::webViewScript() const noexcept {
    return fade_ ? kOverlayScrollbarScript : kRemoveScrollbarScript;
}

} // namespace search::ui
