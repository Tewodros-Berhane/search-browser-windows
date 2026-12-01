#include "engine/WebViewHost.hpp"
#include "engine/SleepScheduler.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <mutex>
#include <unordered_map>

#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
#include <WebView2EnvironmentOptions.h>
#include <objidl.h>
#include <shlwapi.h>
#include <windowsx.h>
#include <wrl.h>
#endif

namespace search::engine {

namespace {

std::wstring utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
struct CoTaskMemWStr {
    LPWSTR ptr = nullptr;
    ~CoTaskMemWStr() {
        if (ptr) {
            CoTaskMemFree(ptr);
        }
    }
    std::wstring str() const { return ptr ? std::wstring(ptr) : std::wstring{}; }
};

struct EnvCacheEntry {
    Microsoft::WRL::ComPtr<ICoreWebView2Environment> env;
    HRESULT lastHr = S_OK;
    bool inFlight = false;
    std::vector<WebViewEnvironmentCache::EnvReadyCallback> waiters;
};

std::mutex g_envMutex;
std::unordered_map<std::wstring, EnvCacheEntry> g_envCache;

COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS toWv2VirtualKeys(WPARAM wp) noexcept {
    int keys = COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_NONE;
    if (wp & MK_LBUTTON) keys |= COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_LEFT_BUTTON;
    if (wp & MK_RBUTTON) keys |= COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_RIGHT_BUTTON;
    if (wp & MK_MBUTTON) keys |= COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_MIDDLE_BUTTON;
    if (wp & MK_SHIFT) keys |= COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_SHIFT;
    if (wp & MK_CONTROL) keys |= COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_CONTROL;
    if (wp & MK_XBUTTON1) keys |= COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_X_BUTTON1;
    if (wp & MK_XBUTTON2) keys |= COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_X_BUTTON2;
    return static_cast<COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS>(keys);
}
#endif

} // namespace

// ---------------------------------------------------------------------------
// FrameRatePolicy
// ---------------------------------------------------------------------------

bool FrameRatePolicy::isOnAcPower() noexcept {
    SYSTEM_POWER_STATUS sps{};
    if (!GetSystemPowerStatus(&sps)) {
        return true;
    }
    return sps.ACLineStatus != 0;
}

bool FrameRatePolicy::shouldAllowFastFrames(FrameRateMode mode, bool onAcPower) noexcept {
    switch (mode) {
    case FrameRateMode::Always:
        return true;
    case FrameRateMode::OnPower:
        return onAcPower;
    case FrameRateMode::Never:
    default:
        return false;
    }
}

FrameRateMode FrameRatePolicy::parseMode(std::string_view value) noexcept {
    if (value == "always") return FrameRateMode::Always;
    if (value == "onPower") return FrameRateMode::OnPower;
    return FrameRateMode::Never;
}

std::string_view FrameRatePolicy::toString(FrameRateMode mode) noexcept {
    switch (mode) {
    case FrameRateMode::Always: return "always";
    case FrameRateMode::OnPower: return "onPower";
    case FrameRateMode::Never:
    default: return "never";
    }
}

// ---------------------------------------------------------------------------
// WebViewScriptRegistry
// ---------------------------------------------------------------------------

std::wstring WebViewScriptRegistry::frameZoomScript() {
    // Exact port of Sources/Search/FrameZoom.swift: attach to initially zero-sized iframes and
    // force restyle via adoptedStyleSheets when rendered width diverges from laid width (> 0.004).
    return LR"JS((() => {
  if (window === window.top || window.__searchFrameZoom) return;
  if (innerWidth && innerHeight) return;
  window.__searchFrameZoom = true;
  const sheet = new CSSStyleSheet();
  const fix = () => {
    if (!innerWidth || !innerHeight) return;
    const root = document.documentElement;
    if (!root) return;
    const laid = root.offsetWidth;
    if (!laid) return;
    removeEventListener('resize', fix);
    const drawn = root.getBoundingClientRect().width;
    if (!drawn || Math.abs(drawn / laid - 1) <= 0.004) return;
    document.adoptedStyleSheets = [...document.adoptedStyleSheets, sheet];
    requestAnimationFrame(() => {
      document.adoptedStyleSheets = document.adoptedStyleSheets.filter(s => s !== sheet);
    });
  };
  addEventListener('resize', fix);
})();)JS";
}

std::wstring WebViewScriptRegistry::keptScrollScript() {
    // Exact port of Sources/Search/KeptScroll.swift: save scroll only on bfcache + manual restoration,
    // skip [0,0], and restore only when the page itself stayed at [0,0].
    return LR"JS((() => {
  if (window !== window.top || window.__searchKeptScroll) return;
  window.__searchKeptScroll = true;
  let kept = null;
  addEventListener('pagehide', (e) => {
    if (!e.persisted || history.scrollRestoration !== 'manual') { kept = null; return; }
    if (scrollX || scrollY) kept = [scrollX, scrollY];
    else kept = null;
  });
  addEventListener('pageshow', (e) => {
    const pos = kept;
    kept = null;
    if (e.persisted && pos && !scrollX && !scrollY) {
      scrollTo(pos[0], pos[1]);
    }
  });
})();)JS";
}

std::wstring WebViewScriptRegistry::swipeWatchScript() {
    // Port of Sources/Search/Swipe.swift adapted to WebView2 postMessage:
    // tracks horizontal edge resting state, root/element overscroll-behavior-x/y, pinch panning,
    // 100ms throttled taken signal, and 50ms defaultPrevented check for canvases/maps.
    return LR"JS((() => {
  if (window.__searchSwipeWatch) return;
  window.__searchSwipeWatch = true;
  const post = (kind, side) => {
    try {
      window.chrome?.webview?.postMessage({ type: 'search.scroll', kind, side });
    } catch {}
  };
  const restAt = new WeakMap();
  const lastPos = new WeakMap();
  addEventListener('scroll', (e) => {
    const t = e.target === document ? document.documentElement : e.target;
    if (!t || t.nodeType !== 1) return;
    const x = t.scrollLeft || 0;
    const prev = lastPos.get(t);
    lastPos.set(t, x);
    if (prev !== undefined && Math.abs(x - prev) >= 1) {
      restAt.set(t, performance.now());
    }
  }, { passive: true, capture: true });
  const held = (v) => v === 'none' || v === 'contain';
  const atEdge = (start, dx) => {
    let el = start && start.nodeType !== 1 ? start.parentElement : start;
    const now = performance.now();
    for (; el && el !== document.documentElement && el !== document.body; el = el.parentElement) {
      if (el.scrollWidth <= el.clientWidth + 1) continue;
      const st = getComputedStyle(el);
      if (st.overflowX !== 'auto' && st.overflowX !== 'scroll' && st.overflowX !== 'overlay') continue;
      if (held(st.overscrollBehaviorX) && !held(st.overscrollBehaviorY)) return false;
      const rested = restAt.get(el);
      if (rested && now - rested < 400) return false;
      if (dx < 0 && el.scrollLeft > 0) return false;
      if (dx > 0 && el.scrollLeft + el.clientWidth < el.scrollWidth - 1) return false;
    }
    const vv = window.visualViewport;
    if (vv && vv.scale > 1.01) {
      if (dx < 0 && vv.offsetLeft > 1) return false;
      if (dx > 0 && vv.offsetLeft + vv.width < innerWidth - 1) return false;
    }
    const rootStyle = document.documentElement ? getComputedStyle(document.documentElement) : null;
    if (rootStyle && held(rootStyle.overscrollBehaviorX) && !held(rootStyle.overscrollBehaviorY)) {
      return false;
    }
    return true;
  };
  let lastTaken = 0;
  let pendingTimer = 0;
  addEventListener('wheel', (e) => {
    if (Math.abs(e.deltaX) <= Math.abs(e.deltaY) || e.deltaX === 0) return;
    const side = e.deltaX < 0 ? 'left' : 'right';
    if (!atEdge(e.target, e.deltaX)) {
      const now = performance.now();
      if (now - lastTaken >= 100) {
        lastTaken = now;
        post('taken', side);
      }
      return;
    }
    clearTimeout(pendingTimer);
    pendingTimer = setTimeout(() => {
      if (e.defaultPrevented) post('taken', side);
      else post('free', side);
    }, 50);
  }, { passive: true, capture: true });
})();)JS";
}

std::wstring WebViewScriptRegistry::scrollRelayScript() {
    // Port of ScrollRelay (Tab.swift:2670-2705): posts normalized progress (0..1) and viewport screens.
    return LR"JS((() => {
  if (window !== window.top || window.__searchScrollRelay) return;
  window.__searchScrollRelay = true;
  let queued = false;
  const emit = () => {
    queued = false;
    const doc = document.documentElement;
    if (!doc) return;
    const h = Math.max(1, innerHeight);
    const span = Math.max(0, doc.scrollHeight - h);
    const p = span > 0 ? Math.min(1, Math.max(0, scrollY / span)) : 0;
    const sc = span > 0 ? Math.round((scrollY / h) * 10) / 10 : 0;
    try {
      window.chrome?.webview?.postMessage({ type: 'search.scrollProgress', progress: p, screens: sc });
    } catch {}
  };
  addEventListener('scroll', () => {
    if (!queued) {
      queued = true;
      requestAnimationFrame(emit);
    }
  }, { passive: true });
  if (document.readyState !== 'loading') emit();
  else addEventListener('DOMContentLoaded', emit, { once: true });
})();)JS";
}

std::wstring WebViewScriptRegistry::middleRelayScript() {
    // Port of MiddleRelay (Tab.swift:2589-2671): main-frame middle/Ctrl-click link relay respecting defaultPrevented.
    return LR"JS((() => {
  if (window !== window.top || window.__searchMiddleRelay) return;
  window.__searchMiddleRelay = true;
  const linkUrl = (e) => {
    const path = typeof e.composedPath === 'function' ? e.composedPath() : [];
    for (const node of path) {
      if (!node || node.nodeType !== 1) continue;
      const tag = node.tagName ? node.tagName.toLowerCase() : '';
      if (tag === 'a' || tag === 'area') {
        const raw = typeof node.href === 'string' ? node.href : (node.href && node.href.baseVal ? node.href.baseVal : '');
        if (raw) {
          try { return new URL(raw, location.href).href; } catch {}
        }
      }
    }
    let el = e.target && e.target.nodeType !== 1 ? e.target.parentElement : e.target;
    const a = el ? el.closest('a[href], area[href]') : null;
    if (a && a.href) {
      try { return new URL(typeof a.href === 'string' ? a.href : a.href.baseVal, location.href).href; } catch {}
    }
    return '';
  };
  const onClick = (e) => {
    if (!e.isTrusted) return;
    const middle = (e.button === 1);
    const ctrlLeft = (e.button === 0 && e.ctrlKey && !e.altKey && !e.metaKey);
    if (!middle && !ctrlLeft) return;
    const href = linkUrl(e);
    if (!href) return;
    setTimeout(() => {
      if (e.defaultPrevented) return;
      try {
        window.chrome?.webview?.postMessage({ type: 'search.middleLink', url: href, shift: !!e.shiftKey });
      } catch {}
    }, 0);
  };
  addEventListener('auxclick', onClick, { passive: true });
  addEventListener('click', onClick, { passive: true });
})();)JS";
}

std::wstring WebViewScriptRegistry::backspaceNavScript() {
    // Port of Tab.swift Backspace-to-go-back: ignores Backspace inside editable controls or IME composition.
    return LR"JS((() => {
  if (window !== window.top || window.__searchBackspaceNav) return;
  window.__searchBackspaceNav = true;
  addEventListener('keydown', (e) => {
    if (!e.isTrusted || e.isComposing || e.key !== 'Backspace' || e.metaKey || e.ctrlKey || e.altKey || e.shiftKey) return;
    const path = typeof e.composedPath === 'function' ? e.composedPath() : [e.target];
    for (const el of path) {
      if (!el || el.nodeType !== 1) continue;
      if (el.isContentEditable) return;
      const tag = el.tagName ? el.tagName.toLowerCase() : '';
      if (tag === 'textarea' || tag === 'select') return;
      if (tag === 'input') {
        const tp = (el.type || 'text').toLowerCase();
        if (tp !== 'button' && tp !== 'checkbox' && tp !== 'radio' && tp !== 'submit' && tp !== 'reset') return;
      }
    }
    e.preventDefault();
    try { window.chrome?.webview?.postMessage({ type: 'search.backspace' }); } catch {}
  });
})();)JS";
}

std::wstring WebViewScriptRegistry::pageDraftsScript() {
    return utf8ToWide(PageDrafts::script());
}

std::wstring WebViewScriptRegistry::scrollbarsScript(bool fadeOverlay) {
    if (fadeOverlay) {
        return LR"JS((() => {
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
})();)JS";
    }
    return LR"JS((() => {
  window.__searchFadeScrollbars = false;
  const el = document.getElementById('search-fade-scrollbars');
  if (el) el.remove();
})();)JS";
}

std::wstring WebViewScriptRegistry::iconRelayScript() {
    return LR"JS((() => {
  if (window !== window.top || window.__searchIconRelay) return;
  window.__searchIconRelay = true;
  let timer = 0;
  const collect = () => {
    const links = Array.from(document.querySelectorAll('link[rel]')).filter(el => {
      const r = (el.getAttribute('rel') || '').toLowerCase().split(/\s+/);
      return r.includes('icon') || r.includes('apple-touch-icon') || r.includes('apple-touch-icon-precomposed');
    }).map(el => ({
      href: el.href || el.getAttribute('href') || '',
      rel: el.getAttribute('rel') || '',
      sizes: el.getAttribute('sizes') || '',
      type: el.getAttribute('type') || '',
      media: el.getAttribute('media') || ''
    })).filter(x => x.href);
    try {
      window.chrome?.webview?.postMessage({ type: 'search.icons', url: location.href, icons: links });
    } catch {}
  };
  const schedule = () => { clearTimeout(timer); timer = setTimeout(collect, 650); };
  if (document.readyState !== 'loading') collect();
  else addEventListener('DOMContentLoaded', collect, { once: true });
  addEventListener('load', collect);
  const obs = new MutationObserver(schedule);
  if (document.head) obs.observe(document.head, { childList: true, subtree: true, attributes: true });
  else addEventListener('DOMContentLoaded', () => {
    if (document.head) obs.observe(document.head, { childList: true, subtree: true, attributes: true });
  }, { once: true });
})();)JS";
}

std::wstring WebViewScriptRegistry::openSearchScript() {
    return LR"JS((() => {
  if (window !== window.top || window.__searchOpenSearchProbe) return;
  window.__searchOpenSearchProbe = true;
  const run = () => {
    if (location.protocol !== 'https:') return;
    if (location.pathname !== '/' && location.pathname !== '') return;
    const link = document.querySelector('link[rel~="search"][type="application/opensearchdescription+xml"][href]');
    if (!link || !link.href) return;
    try {
      window.chrome?.webview?.postMessage({ type: 'search.opensearch', pageUrl: location.href, href: link.href });
    } catch {}
  };
  if (document.readyState !== 'loading') run();
  else addEventListener('DOMContentLoaded', run, { once: true });
})();)JS";
}

std::vector<DocumentScript> WebViewScriptRegistry::buildDefaultScripts(const Options& options) {
    std::vector<DocumentScript> out;
    if (options.frameZoom) {
        out.push_back({"frame_zoom", frameZoomScript()});
    }
    if (options.keptScroll) {
        out.push_back({"kept_scroll", keptScrollScript()});
    }
    if (options.swipeEdge) {
        out.push_back({"swipe_edge", swipeWatchScript()});
    }
    if (options.scrollRelay) {
        out.push_back({"scroll_relay", scrollRelayScript()});
    }
    if (options.middleRelay) {
        out.push_back({"middle_relay", middleRelayScript()});
    }
    if (options.pageDrafts) {
        out.push_back({"page_drafts", pageDraftsScript()});
    }
    if (options.backspaceNav) {
        out.push_back({"backspace_nav", backspaceNavScript()});
    }
    if (options.iconRelay) {
        out.push_back({"icon_relay", iconRelayScript()});
    }
    if (options.openSearchProbe) {
        out.push_back({"open_search_probe", openSearchScript()});
    }
    out.push_back({"scrollbars", scrollbarsScript(options.fadeScrollbars)});
    if (!options.sessionRestoreScript.empty()) {
        out.push_back({"sleep_session", utf8ToWide(options.sessionRestoreScript)});
    }
    if (!options.placeRestoreScript.empty()) {
        out.push_back({"sleep_place", utf8ToWide(options.placeRestoreScript)});
    }
    return out;
}

ScriptDiff WebViewScriptRegistry::diffScripts(const std::vector<DocumentScript>& current,
                                              const std::vector<DocumentScript>& desired) {
    ScriptDiff diff;
    for (const auto& cur : current) {
        const auto it = std::find_if(desired.begin(), desired.end(),
                                     [&](const DocumentScript& d) { return d.id == cur.id; });
        if (it == desired.end() || it->source != cur.source) {
            diff.removeIds.push_back(cur.id);
        }
    }
    for (const auto& des : desired) {
        const auto it = std::find_if(current.begin(), current.end(),
                                     [&](const DocumentScript& c) { return c.id == des.id; });
        if (it == current.end() || it->source != des.source) {
            diff.addScripts.push_back(des);
        }
    }
    return diff;
}

// ---------------------------------------------------------------------------
// WebViewEnvironmentCache
// ---------------------------------------------------------------------------

#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
void WebViewEnvironmentCache::acquire(const std::wstring& userDataFolder, EnvReadyCallback cb) {
    using Microsoft::WRL::Callback;
    using Microsoft::WRL::ComPtr;

    ComPtr<ICoreWebView2Environment> cachedEnv;
    bool needCreate = false;
    {
        std::lock_guard<std::mutex> lock(g_envMutex);
        auto& entry = g_envCache[userDataFolder];
        if (entry.env) {
            cachedEnv = entry.env;
        } else {
            if (cb) {
                entry.waiters.push_back(std::move(cb));
            }
            if (!entry.inFlight) {
                entry.inFlight = true;
                needCreate = true;
            }
        }
    }

    if (cachedEnv) {
        if (cb) {
            cb(S_OK, cachedEnv.Get());
        }
        return;
    }

    if (!needCreate) {
        return;
    }

    auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    if (options) {
        options->put_AllowSingleSignOnUsingOSPrimaryAccount(TRUE);
    }

    const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr,
        userDataFolder.empty() ? nullptr : userDataFolder.c_str(),
        options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [key = userDataFolder](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
                std::vector<EnvReadyCallback> waiters;
                ComPtr<ICoreWebView2Environment> resolved;
                {
                    std::lock_guard<std::mutex> lock(g_envMutex);
                    auto it = g_envCache.find(key);
                    if (it != g_envCache.end()) {
                        it->second.inFlight = false;
                        it->second.lastHr = result;
                        if (SUCCEEDED(result) && env) {
                            it->second.env = env;
                            resolved = env;
                        } else {
                            waiters = std::move(it->second.waiters);
                            g_envCache.erase(it);
                            for (auto& w : waiters) {
                                if (w) w(result, nullptr);
                            }
                            return S_OK;
                        }
                        waiters = std::move(it->second.waiters);
                    }
                }
                for (auto& w : waiters) {
                    if (w) w(result, resolved.Get());
                }
                return S_OK;
            })
            .Get());

    if (FAILED(hr)) {
        std::vector<EnvReadyCallback> waiters;
        {
            std::lock_guard<std::mutex> lock(g_envMutex);
            auto it = g_envCache.find(userDataFolder);
            if (it != g_envCache.end()) {
                waiters = std::move(it->second.waiters);
                g_envCache.erase(it);
            }
        }
        for (auto& w : waiters) {
            if (w) w(hr, nullptr);
        }
    }
}

void WebViewEnvironmentCache::evict(const std::wstring& userDataFolder) {
    std::lock_guard<std::mutex> lock(g_envMutex);
    g_envCache.erase(userDataFolder);
}

void WebViewEnvironmentCache::clearForTesting() {
    std::lock_guard<std::mutex> lock(g_envMutex);
    g_envCache.clear();
}
#endif

// ---------------------------------------------------------------------------
// WebViewHost
// ---------------------------------------------------------------------------

WebViewHost::~WebViewHost() {
    close();
}

void WebViewHost::setCallbacks(Callbacks callbacks) {
    callbacks_ = std::move(callbacks);
}

std::wstring WebViewHost::resolveProfileName(const Config& config) {
    if (config.isPrivate && config.privateIsolationId != 0) {
        return L"Private-" + std::to_wstring(config.privateIsolationId);
    }
    return config.profileName.empty() ? L"Personal" : config.profileName;
}

void WebViewHost::close() {
    if (alive_) {
        *alive_ = false;
        alive_ = std::make_shared<bool>(true);
    }
    unregisterEvents();
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    activeScripts_.clear();
    if (controller_) {
        controller_->Close();
        controller_.Reset();
    }
    compController_.Reset();
    webview_.Reset();
    env_.Reset();
#endif
    ready_ = false;
    mouseCaptured_ = false;
}

void WebViewHost::unregisterEvents() {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (controller_) {
        if (tokZoomChanged_.value) {
            controller_->remove_ZoomFactorChanged(tokZoomChanged_);
            tokZoomChanged_ = {};
        }
        if (tokAccelerator_.value) {
            controller_->remove_AcceleratorKeyPressed(tokAccelerator_);
            tokAccelerator_ = {};
        }
        if (tokGotFocus_.value) {
            controller_->remove_GotFocus(tokGotFocus_);
            tokGotFocus_ = {};
        }
        if (tokLostFocus_.value) {
            controller_->remove_LostFocus(tokLostFocus_);
            tokLostFocus_ = {};
        }
    }
    if (compController_ && tokCursorChanged_.value) {
        compController_->remove_CursorChanged(tokCursorChanged_);
        tokCursorChanged_ = {};
    }
    if (!webview_) {
        return;
    }
    if (tokNavStarting_.value) {
        webview_->remove_NavigationStarting(tokNavStarting_);
        tokNavStarting_ = {};
    }
    if (tokNavCompleted_.value) {
        webview_->remove_NavigationCompleted(tokNavCompleted_);
        tokNavCompleted_ = {};
    }
    if (tokTitleChanged_.value) {
        webview_->remove_DocumentTitleChanged(tokTitleChanged_);
        tokTitleChanged_ = {};
    }
    if (tokSourceChanged_.value) {
        webview_->remove_SourceChanged(tokSourceChanged_);
        tokSourceChanged_ = {};
    }
    if (tokHistoryChanged_.value) {
        webview_->remove_HistoryChanged(tokHistoryChanged_);
        tokHistoryChanged_ = {};
    }
    if (tokFullScreen_.value) {
        webview_->remove_ContainsFullScreenElementChanged(tokFullScreen_);
        tokFullScreen_ = {};
    }
    if (tokProcessFailed_.value) {
        webview_->remove_ProcessFailed(tokProcessFailed_);
        tokProcessFailed_ = {};
    }
    if (tokNewWindow_.value) {
        webview_->remove_NewWindowRequested(tokNewWindow_);
        tokNewWindow_ = {};
    }
    if (tokWindowClose_.value) {
        webview_->remove_WindowCloseRequested(tokWindowClose_);
        tokWindowClose_ = {};
    }
    if (tokWebMessage_.value) {
        webview_->remove_WebMessageReceived(tokWebMessage_);
        tokWebMessage_ = {};
    }
    if (hasFrameCreated_) {
        for (auto& sf : subframes_) {
            if (sf.frame) {
                if (sf.destroyTok.value) {
                    sf.frame->remove_Destroyed(sf.destroyTok);
                }
                Microsoft::WRL::ComPtr<ICoreWebView2Frame2> f2;
                if (sf.msgTok.value && SUCCEEDED(sf.frame.As(&f2)) && f2) {
                    f2->remove_WebMessageReceived(sf.msgTok);
                }
            }
        }
        subframes_.clear();
        Microsoft::WRL::ComPtr<ICoreWebView2_4> wv4;
        if (SUCCEEDED(webview_.As(&wv4)) && wv4 && tokFrameCreated_.value) {
            wv4->remove_FrameCreated(tokFrameCreated_);
            tokFrameCreated_ = {};
        }
        hasFrameCreated_ = false;
    }
    if (hasPermissionEvent_) {
        Microsoft::WRL::ComPtr<ICoreWebView2_2> wv2;
        if (SUCCEEDED(webview_.As(&wv2)) && wv2 && tokPermissionRequested_.value) {
            wv2->remove_PermissionRequested(tokPermissionRequested_);
            tokPermissionRequested_ = {};
        }
        hasPermissionEvent_ = false;
    }
    cachedRendererPids_.clear();
    mainFrameId_ = 0;
    if (hasAudioEvents_) {
        Microsoft::WRL::ComPtr<ICoreWebView2_8> wv8;
        if (SUCCEEDED(webview_.As(&wv8)) && wv8) {
            if (tokAudioChanged_.value) {
                wv8->remove_IsDocumentPlayingAudioChanged(tokAudioChanged_);
                tokAudioChanged_ = {};
            }
            if (tokMutedChanged_.value) {
                wv8->remove_IsMutedChanged(tokMutedChanged_);
                tokMutedChanged_ = {};
            }
        }
        hasAudioEvents_ = false;
    }
#endif
}

PageEndReason WebViewHost::mapProcessFailed(int kind, int reason) noexcept {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (reason == COREWEBVIEW2_PROCESS_FAILED_REASON_OUT_OF_MEMORY) {
        return PageEndReason::MemoryLimit;
    }
    if (reason == COREWEBVIEW2_PROCESS_FAILED_REASON_UNRESPONSIVE ||
        kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE) {
        return PageEndReason::CpuLimit;
    }
    if (reason == COREWEBVIEW2_PROCESS_FAILED_REASON_TERMINATED) {
        return PageEndReason::OnRequest;
    }
    if (reason == COREWEBVIEW2_PROCESS_FAILED_REASON_CRASHED ||
        kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED ||
        kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {
        return PageEndReason::Crash;
    }
    return PageEndReason::Unknown;
#else
    (void)kind;
    (void)reason;
    return PageEndReason::Unknown;
#endif
}

void WebViewHost::initialize(HWND hwnd, IDCompositionVisual* containerVisual, const Config& config,
                             std::function<void(bool ok)> onReady) {
    if (onReady) {
        callbacks_.onReady = std::move(onReady);
    }
    zoomFactor_ = std::clamp(config.zoomFactor, 0.25, 6.0);
    muted_ = config.muted;
    pendingUrl_ = config.initialUrl;
    userDataFolder_ = config.userDataFolder;

    if (config.injectDefaultScripts) {
        WebViewScriptRegistry::Options opts;
        opts.fadeScrollbars = config.fadeScrollbars;
        desiredScripts_ = WebViewScriptRegistry::buildDefaultScripts(opts);
        desiredScripts_.insert(desiredScripts_.end(), config.extraScripts.begin(), config.extraScripts.end());
    } else {
        desiredScripts_ = config.extraScripts;
    }

#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    using Microsoft::WRL::Callback;
    using Microsoft::WRL::ComPtr;

    auto life = alive_;
    const std::wstring profileName = resolveProfileName(config);
    WebViewEnvironmentCache::acquire(
        config.userDataFolder,
        [this, life, hwnd, containerVisual, config, profileName](HRESULT result, ICoreWebView2Environment* env) {
            if (!*life) return;
            if (FAILED(result) || !env) {
                if (callbacks_.onReady) callbacks_.onReady(false);
                return;
            }
            env_ = env;

            ComPtr<ICoreWebView2Environment10> env10;
            if (SUCCEEDED(env_.As(&env10)) && env10) {
                ComPtr<ICoreWebView2ControllerOptions> ctrlOpts;
                if (SUCCEEDED(env10->CreateCoreWebView2ControllerOptions(&ctrlOpts)) && ctrlOpts) {
                    ctrlOpts->put_ProfileName(profileName.c_str());
                    ctrlOpts->put_IsInPrivateModeEnabled(config.isPrivate ? TRUE : FALSE);
                    env10->CreateCoreWebView2CompositionControllerWithOptions(
                        hwnd, ctrlOpts.Get(),
                        Callback<ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler>(
                            [this, life, containerVisual](HRESULT r2, ICoreWebView2CompositionController* comp) -> HRESULT {
                                if (!*life) return S_OK;
                                if (FAILED(r2) || !comp) {
                                    if (callbacks_.onReady) callbacks_.onReady(false);
                                    return S_OK;
                                }

                                compController_ = comp;
                                compController_.As(&controller_);
                                if (controller_) {
                                    controller_->get_CoreWebView2(&webview_);
                                    ComPtr<ICoreWebView2Controller2> controller2;
                                    if (SUCCEEDED(controller_.As(&controller2)) && controller2) {
                                        controller2->put_DefaultBackgroundColor({0, 0, 0, 0});
                                    }
                                    if (pendingBoundsPx_.right > pendingBoundsPx_.left &&
                                        pendingBoundsPx_.bottom > pendingBoundsPx_.top) {
                                        controller_->put_Bounds(pendingBoundsPx_);
                                    }
                                    if (std::abs(zoomFactor_ - 1.0) > 1e-4) {
                                        controller_->put_ZoomFactor(zoomFactor_);
                                    }
                                    controller_->put_IsVisible(visible_ ? TRUE : FALSE);

                                    controller_->add_ZoomFactorChanged(
                                        Callback<ICoreWebView2ZoomFactorChangedEventHandler>(
                                            [this, life](ICoreWebView2Controller* sender, IUnknown*) -> HRESULT {
                                                if (!*life || !sender) return S_OK;
                                                double z = zoomFactor_;
                                                if (SUCCEEDED(sender->get_ZoomFactor(&z))) {
                                                    zoomFactor_ = z;
                                                    if (callbacks_.onZoomFactorChanged) {
                                                        callbacks_.onZoomFactorChanged(z);
                                                    }
                                                }
                                                return S_OK;
                                            }).Get(),
                                        &tokZoomChanged_);

                                    controller_->add_AcceleratorKeyPressed(
                                        Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
                                            [this, life](ICoreWebView2Controller*,
                                                         ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
                                                if (!*life || !args || !callbacks_.onAcceleratorKeyPressed) return S_OK;
                                                COREWEBVIEW2_KEY_EVENT_KIND kind = COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN;
                                                UINT vk = 0;
                                                INT lp = 0;
                                                args->get_KeyEventKind(&kind);
                                                args->get_VirtualKey(&vk);
                                                args->get_KeyEventLParam(&lp);
                                                if (callbacks_.onAcceleratorKeyPressed(vk, static_cast<int>(kind), lp)) {
                                                    args->put_Handled(TRUE);
                                                }
                                                return S_OK;
                                            }).Get(),
                                        &tokAccelerator_);

                                    controller_->add_GotFocus(
                                        Callback<ICoreWebView2FocusChangedEventHandler>(
                                            [this, life](ICoreWebView2Controller*, IUnknown*) -> HRESULT {
                                                if (!*life || !callbacks_.onFocusChanged) return S_OK;
                                                callbacks_.onFocusChanged(true);
                                                return S_OK;
                                            }).Get(),
                                        &tokGotFocus_);

                                    controller_->add_LostFocus(
                                        Callback<ICoreWebView2FocusChangedEventHandler>(
                                            [this, life](ICoreWebView2Controller*, IUnknown*) -> HRESULT {
                                                if (!*life || !callbacks_.onFocusChanged) return S_OK;
                                                callbacks_.onFocusChanged(false);
                                                return S_OK;
                                            }).Get(),
                                        &tokLostFocus_);
                                }

                                if (containerVisual) {
                                    compController_->put_RootVisualTarget(containerVisual);
                                }
                                compController_->add_CursorChanged(
                                    Callback<ICoreWebView2CursorChangedEventHandler>(
                                        [this, life](ICoreWebView2CompositionController*, IUnknown*) -> HRESULT {
                                            if (!*life || !callbacks_.onCursorChanged) return S_OK;
                                            callbacks_.onCursorChanged();
                                            return S_OK;
                                        }).Get(),
                                    &tokCursorChanged_);

                                if (webview_) {
                                    ComPtr<ICoreWebView2Settings> settings;
                                    if (SUCCEEDED(webview_->get_Settings(&settings)) && settings) {
                                        settings->put_AreDefaultContextMenusEnabled(TRUE);
                                        settings->put_IsStatusBarEnabled(FALSE);
                                        settings->put_IsBuiltInErrorPageEnabled(FALSE);
                                        ComPtr<ICoreWebView2Settings4> settings4;
                                        if (SUCCEEDED(settings.As(&settings4)) && settings4) {
                                            settings4->put_IsPasswordAutosaveEnabled(FALSE);
                                            settings4->put_IsGeneralAutofillEnabled(FALSE);
                                        }
                                        ComPtr<ICoreWebView2Settings6> settings6;
                                        if (SUCCEEDED(settings.As(&settings6)) && settings6) {
                                            settings6->put_IsSwipeNavigationEnabled(FALSE);
                                        }
                                    }

                                    ComPtr<ICoreWebView2_20> wv20;
                                    if (SUCCEEDED(webview_.As(&wv20)) && wv20) {
                                        UINT32 fid = 0;
                                        if (SUCCEEDED(wv20->get_FrameId(&fid))) {
                                            mainFrameId_ = fid;
                                        }
                                    }

                                    webview_->add_NavigationStarting(
                                        Callback<ICoreWebView2NavigationStartingEventHandler>(
                                            [this, life](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                                                if (!*life || !args || !callbacks_.onNavigationStarting) return S_OK;
                                                CoTaskMemWStr uri;
                                                BOOL userInit = FALSE;
                                                BOOL redir = FALSE;
                                                args->get_Uri(&uri.ptr);
                                                args->get_IsUserInitiated(&userInit);
                                                args->get_IsRedirected(&redir);
                                                callbacks_.onNavigationStarting(uri.str(), userInit != FALSE, redir != FALSE);
                                                return S_OK;
                                            }).Get(),
                                        &tokNavStarting_);

                                    webview_->add_NavigationCompleted(
                                        Callback<ICoreWebView2NavigationCompletedEventHandler>(
                                            [this, life](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                                                if (!*life || !args || !callbacks_.onNavigationCompleted) return S_OK;
                                                BOOL ok = FALSE;
                                                COREWEBVIEW2_WEB_ERROR_STATUS status = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
                                                UINT64 navId = 0;
                                                args->get_IsSuccess(&ok);
                                                args->get_WebErrorStatus(&status);
                                                args->get_NavigationId(&navId);
                                                refreshRendererProcessPids();
                                                callbacks_.onNavigationCompleted(ok != FALSE, static_cast<int>(status), navId);
                                                return S_OK;
                                            }).Get(),
                                        &tokNavCompleted_);

                                    webview_->add_DocumentTitleChanged(
                                        Callback<ICoreWebView2DocumentTitleChangedEventHandler>(
                                            [this, life](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                                                if (!*life || !sender || !callbacks_.onTitleChanged) return S_OK;
                                                CoTaskMemWStr title;
                                                if (SUCCEEDED(sender->get_DocumentTitle(&title.ptr))) {
                                                    callbacks_.onTitleChanged(title.str());
                                                }
                                                return S_OK;
                                            }).Get(),
                                        &tokTitleChanged_);

                                    webview_->add_SourceChanged(
                                        Callback<ICoreWebView2SourceChangedEventHandler>(
                                            [this, life](ICoreWebView2* sender, ICoreWebView2SourceChangedEventArgs* args) -> HRESULT {
                                                if (!*life || !sender || !args || !callbacks_.onSourceChanged) return S_OK;
                                                CoTaskMemWStr src;
                                                BOOL isNewDoc = FALSE;
                                                sender->get_Source(&src.ptr);
                                                args->get_IsNewDocument(&isNewDoc);
                                                callbacks_.onSourceChanged(src.str(), isNewDoc != FALSE);
                                                return S_OK;
                                            }).Get(),
                                        &tokSourceChanged_);

                                    webview_->add_HistoryChanged(
                                        Callback<ICoreWebView2HistoryChangedEventHandler>(
                                            [this, life](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                                                if (!*life || !sender) return S_OK;
                                                BOOL back = FALSE, fwd = FALSE;
                                                sender->get_CanGoBack(&back);
                                                sender->get_CanGoForward(&fwd);
                                                canGoBack_ = (back != FALSE);
                                                canGoForward_ = (fwd != FALSE);
                                                if (callbacks_.onHistoryChanged) {
                                                    callbacks_.onHistoryChanged(canGoBack_, canGoForward_);
                                                }
                                                return S_OK;
                                            }).Get(),
                                        &tokHistoryChanged_);

                                    webview_->add_ContainsFullScreenElementChanged(
                                        Callback<ICoreWebView2ContainsFullScreenElementChangedEventHandler>(
                                            [this, life](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                                                if (!*life || !sender) return S_OK;
                                                BOOL fs = FALSE;
                                                sender->get_ContainsFullScreenElement(&fs);
                                                fullScreen_ = (fs != FALSE);
                                                if (callbacks_.onFullScreenChanged) {
                                                    callbacks_.onFullScreenChanged(fullScreen_);
                                                }
                                                return S_OK;
                                            }).Get(),
                                        &tokFullScreen_);

                                    webview_->add_ProcessFailed(
                                        Callback<ICoreWebView2ProcessFailedEventHandler>(
                                            [this, life](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* args) -> HRESULT {
                                                if (!*life || !args) return S_OK;
                                                COREWEBVIEW2_PROCESS_FAILED_KIND kind = COREWEBVIEW2_PROCESS_FAILED_KIND_UNKNOWN_PROCESS_EXITED;
                                                args->get_ProcessFailedKind(&kind);
                                                if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED &&
                                                    !userDataFolder_.empty()) {
                                                    WebViewEnvironmentCache::evict(userDataFolder_);
                                                }
                                                if (!callbacks_.onProcessFailed) return S_OK;
                                                int nativeReason = 0;
                                                ComPtr<ICoreWebView2ProcessFailedEventArgs2> args2;
                                                if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&args2))) && args2) {
                                                    COREWEBVIEW2_PROCESS_FAILED_REASON reason = COREWEBVIEW2_PROCESS_FAILED_REASON_UNEXPECTED;
                                                    if (SUCCEEDED(args2->get_Reason(&reason))) {
                                                        nativeReason = static_cast<int>(reason);
                                                    }
                                                }
                                                callbacks_.onProcessFailed(
                                                    mapProcessFailed(static_cast<int>(kind), nativeReason),
                                                    static_cast<int>(kind),
                                                    nativeReason);
                                                return S_OK;
                                            }).Get(),
                                        &tokProcessFailed_);

                                    webview_->add_NewWindowRequested(
                                        Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                                            [this, life](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                                                if (!*life || !args || !callbacks_.onNewWindowRequested) return S_OK;
                                                CoTaskMemWStr uri;
                                                BOOL userInit = FALSE;
                                                args->get_Uri(&uri.ptr);
                                                args->get_IsUserInitiated(&userInit);
                                                WindowFeaturesInfo feat;
                                                ComPtr<ICoreWebView2WindowFeatures> wf;
                                                if (SUCCEEDED(args->get_WindowFeatures(&wf)) && wf) {
                                                    BOOL hp = FALSE, hs = FALSE;
                                                    wf->get_HasPosition(&hp);
                                                    wf->get_HasSize(&hs);
                                                    feat.hasPosition = (hp != FALSE);
                                                    feat.hasSize = (hs != FALSE);
                                                    if (feat.hasPosition) {
                                                        wf->get_Left(&feat.left);
                                                        wf->get_Top(&feat.top);
                                                    }
                                                    if (feat.hasSize) {
                                                        wf->get_Width(&feat.width);
                                                        wf->get_Height(&feat.height);
                                                    }
                                                }
                                                if (callbacks_.onNewWindowRequested(uri.str(), userInit != FALSE, feat)) {
                                                    args->put_Handled(TRUE);
                                                }
                                                return S_OK;
                                            }).Get(),
                                        &tokNewWindow_);

                                    webview_->add_WindowCloseRequested(
                                        Callback<ICoreWebView2WindowCloseRequestedEventHandler>(
                                            [this, life](ICoreWebView2*, IUnknown*) -> HRESULT {
                                                if (!*life || !callbacks_.onWindowCloseRequested) return S_OK;
                                                callbacks_.onWindowCloseRequested();
                                                return S_OK;
                                            }).Get(),
                                        &tokWindowClose_);

                                    webview_->add_WebMessageReceived(
                                        Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                            [this, life](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                                                if (!*life || !args || !callbacks_.onWebMessageReceived) return S_OK;
                                                CoTaskMemWStr msg;
                                                if (SUCCEEDED(args->get_WebMessageAsJson(&msg.ptr))) {
                                                    callbacks_.onWebMessageReceived(msg.str());
                                                }
                                                return S_OK;
                                            }).Get(),
                                        &tokWebMessage_);

                                    ComPtr<ICoreWebView2_2> wv2Perm;
                                    if (SUCCEEDED(webview_.As(&wv2Perm)) && wv2Perm) {
                                        hasPermissionEvent_ = true;
                                        wv2Perm->add_PermissionRequested(
                                            Callback<ICoreWebView2PermissionRequestedEventHandler>(
                                                [this, life](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* pargs) -> HRESULT {
                                                    if (!*life || !pargs) return S_OK;
                                                    COREWEBVIEW2_PERMISSION_KIND kind = COREWEBVIEW2_PERMISSION_KIND_UNKNOWN_PERMISSION;
                                                    COREWEBVIEW2_PERMISSION_STATE state = COREWEBVIEW2_PERMISSION_STATE_DEFAULT;
                                                    pargs->get_PermissionKind(&kind);
                                                    pargs->get_State(&state);
                                                    if ((kind == COREWEBVIEW2_PERMISSION_KIND_MICROPHONE ||
                                                         kind == COREWEBVIEW2_PERMISSION_KIND_CAMERA) &&
                                                        state != COREWEBVIEW2_PERMISSION_STATE_DENY &&
                                                        callbacks_.onCallCaptureChanged) {
                                                        callbacks_.onCallCaptureChanged(true);
                                                    }
                                                    return S_OK;
                                                }).Get(),
                                            &tokPermissionRequested_);
                                    }

                                    ComPtr<ICoreWebView2_4> wv4;
                                    if (SUCCEEDED(webview_.As(&wv4)) && wv4) {
                                        hasFrameCreated_ = true;
                                        wv4->add_FrameCreated(
                                            Callback<ICoreWebView2FrameCreatedEventHandler>(
                                                [this, life](ICoreWebView2*, ICoreWebView2FrameCreatedEventArgs* args) -> HRESULT {
                                                    if (!*life || !args) return S_OK;
                                                    ComPtr<ICoreWebView2Frame> frame;
                                                    if (SUCCEEDED(args->get_Frame(&frame)) && frame) {
                                                        SubframeEntry entry;
                                                        entry.frame = frame;
                                                        ComPtr<ICoreWebView2Frame5> frame5;
                                                        if (SUCCEEDED(frame.As(&frame5)) && frame5) {
                                                            UINT32 fid = 0;
                                                            if (SUCCEEDED(frame5->get_FrameId(&fid))) {
                                                                entry.frameId = fid;
                                                            }
                                                        }
                                                        ComPtr<ICoreWebView2Frame2> frame2;
                                                        if (SUCCEEDED(frame.As(&frame2)) && frame2) {
                                                            frame2->add_WebMessageReceived(
                                                                Callback<ICoreWebView2FrameWebMessageReceivedEventHandler>(
                                                                    [this, life](ICoreWebView2Frame*, ICoreWebView2WebMessageReceivedEventArgs* margs) -> HRESULT {
                                                                        if (!*life || !margs || !callbacks_.onWebMessageReceived) return S_OK;
                                                                        CoTaskMemWStr msg;
                                                                        if (SUCCEEDED(margs->get_WebMessageAsJson(&msg.ptr))) {
                                                                            callbacks_.onWebMessageReceived(msg.str());
                                                                        }
                                                                        return S_OK;
                                                                    }).Get(),
                                                                &entry.msgTok);
                                                        }
                                                        ICoreWebView2Frame* rawFrame = frame.Get();
                                                        frame->add_Destroyed(
                                                            Callback<ICoreWebView2FrameDestroyedEventHandler>(
                                                                [this, life, rawFrame](ICoreWebView2Frame*, IUnknown*) -> HRESULT {
                                                                    if (!*life) return S_OK;
                                                                    subframes_.erase(
                                                                        std::remove_if(subframes_.begin(), subframes_.end(),
                                                                                       [rawFrame](const SubframeEntry& e) {
                                                                                           return e.frame.Get() == rawFrame;
                                                                                       }),
                                                                        subframes_.end());
                                                                    return S_OK;
                                                                }).Get(),
                                                            &entry.destroyTok);
                                                        subframes_.push_back(std::move(entry));
                                                        refreshRendererProcessPids();
                                                    }
                                                    return S_OK;
                                                }).Get(),
                                            &tokFrameCreated_);
                                    }

                                    ComPtr<ICoreWebView2_8> wv8;
                                    if (SUCCEEDED(webview_.As(&wv8)) && wv8) {
                                        hasAudioEvents_ = true;
                                        wv8->put_IsMuted(muted_ ? TRUE : FALSE);
                                        wv8->add_IsDocumentPlayingAudioChanged(
                                            Callback<ICoreWebView2IsDocumentPlayingAudioChangedEventHandler>(
                                                [this, life](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                                                    if (!*life || !sender) return S_OK;
                                                    ComPtr<ICoreWebView2_8> w8;
                                                    if (SUCCEEDED(sender->QueryInterface(IID_PPV_ARGS(&w8))) && w8) {
                                                        BOOL playing = FALSE;
                                                        w8->get_IsDocumentPlayingAudio(&playing);
                                                        playingAudio_ = (playing != FALSE);
                                                        if (callbacks_.onAudioPlayingChanged) {
                                                            callbacks_.onAudioPlayingChanged(playingAudio_);
                                                        }
                                                    }
                                                    return S_OK;
                                                }).Get(),
                                            &tokAudioChanged_);

                                        wv8->add_IsMutedChanged(
                                            Callback<ICoreWebView2IsMutedChangedEventHandler>(
                                                [this, life](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                                                    if (!*life || !sender) return S_OK;
                                                    ComPtr<ICoreWebView2_8> w8;
                                                    if (SUCCEEDED(sender->QueryInterface(IID_PPV_ARGS(&w8))) && w8) {
                                                        BOOL muted = FALSE;
                                                        w8->get_IsMuted(&muted);
                                                        muted_ = (muted != FALSE);
                                                        if (callbacks_.onMutedChanged) {
                                                            callbacks_.onMutedChanged(muted_);
                                                        }
                                                    }
                                                    return S_OK;
                                                }).Get(),
                                            &tokMutedChanged_);
                                    }

                                    applyPendingScripts();

                                    if (!pendingUrl_.empty() && pendingUrl_ != L"about:blank") {
                                        webview_->Navigate(pendingUrl_.c_str());
                                    }
                                }

                                ready_ = true;
                                if (callbacks_.onReady) callbacks_.onReady(true);
                                return S_OK;
                            }).Get());
                    return;
                }
            }
            if (callbacks_.onReady) callbacks_.onReady(false);
        });
#else
    (void)hwnd;
    (void)containerVisual;
    ready_ = false;
    if (callbacks_.onReady) {
        callbacks_.onReady(false);
    }
#endif
}

void WebViewHost::setBounds(const RECT& physicalPxRect) {
    pendingBoundsPx_ = physicalPxRect;
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (controller_) {
        controller_->put_Bounds(physicalPxRect);
    }
#endif
}

void WebViewHost::moveFocus(bool forward) {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (controller_) {
        controller_->MoveFocus(forward ? COREWEBVIEW2_MOVE_FOCUS_REASON_NEXT
                                       : COREWEBVIEW2_MOVE_FOCUS_REASON_PREVIOUS);
    }
#else
    (void)forward;
#endif
}

bool WebViewHost::sendMouseMessage(UINT msg, WPARAM wParam, LPARAM lParam, HWND hwnd) {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (!compController_ || !visible_) {
        return false;
    }

    if (msg == WM_MOUSELEAVE) {
        mouseCaptured_ = false;
        POINT zero{0, 0};
        compController_->SendMouseInput(
            COREWEBVIEW2_MOUSE_EVENT_KIND_LEAVE,
            COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_NONE,
            0,
            zero);
        return false;
    }

    POINT clientPt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {
        if (hwnd) {
            ScreenToClient(hwnd, &clientPt);
        }
    }

    const bool inside = PtInRect(&pendingBoundsPx_, clientPt) != FALSE;
    if (!inside && !mouseCaptured_) {
        return false;
    }

    POINT localPt{clientPt.x - pendingBoundsPx_.left, clientPt.y - pendingBoundsPx_.top};
    UINT32 mouseData = 0;
    COREWEBVIEW2_MOUSE_EVENT_KIND kind = COREWEBVIEW2_MOUSE_EVENT_KIND_MOVE;

    switch (msg) {
    case WM_MOUSEMOVE: kind = COREWEBVIEW2_MOUSE_EVENT_KIND_MOVE; break;
    case WM_LBUTTONDOWN:
        kind = COREWEBVIEW2_MOUSE_EVENT_KIND_LEFT_BUTTON_DOWN;
        mouseCaptured_ = true;
        moveFocus(true);
        if (callbacks_.onFirstInputOrInteract) callbacks_.onFirstInputOrInteract();
        break;
    case WM_LBUTTONUP:
        kind = COREWEBVIEW2_MOUSE_EVENT_KIND_LEFT_BUTTON_UP;
        mouseCaptured_ = false;
        break;
    case WM_LBUTTONDBLCLK:
        kind = COREWEBVIEW2_MOUSE_EVENT_KIND_LEFT_BUTTON_DOUBLE_CLICK;
        break;
    case WM_RBUTTONDOWN:
        kind = COREWEBVIEW2_MOUSE_EVENT_KIND_RIGHT_BUTTON_DOWN;
        mouseCaptured_ = true;
        moveFocus(true);
        if (callbacks_.onFirstInputOrInteract) callbacks_.onFirstInputOrInteract();
        break;
    case WM_RBUTTONUP:
        kind = COREWEBVIEW2_MOUSE_EVENT_KIND_RIGHT_BUTTON_UP;
        mouseCaptured_ = false;
        break;
    case WM_RBUTTONDBLCLK:
        kind = COREWEBVIEW2_MOUSE_EVENT_KIND_RIGHT_BUTTON_DOUBLE_CLICK;
        break;
    case WM_MBUTTONDOWN:
        kind = COREWEBVIEW2_MOUSE_EVENT_KIND_MIDDLE_BUTTON_DOWN;
        mouseCaptured_ = true;
        if (callbacks_.onFirstInputOrInteract) callbacks_.onFirstInputOrInteract();
        break;
    case WM_MBUTTONUP:
        kind = COREWEBVIEW2_MOUSE_EVENT_KIND_MIDDLE_BUTTON_UP;
        mouseCaptured_ = false;
        break;
    case WM_MBUTTONDBLCLK:
        kind = COREWEBVIEW2_MOUSE_EVENT_KIND_MIDDLE_BUTTON_DOUBLE_CLICK;
        break;
    case WM_MOUSEWHEEL:
        kind = COREWEBVIEW2_MOUSE_EVENT_KIND_WHEEL;
        mouseData = static_cast<UINT32>(GET_WHEEL_DELTA_WPARAM(wParam));
        break;
    case WM_MOUSEHWHEEL:
        kind = COREWEBVIEW2_MOUSE_EVENT_KIND_HORIZONTAL_WHEEL;
        mouseData = static_cast<UINT32>(GET_WHEEL_DELTA_WPARAM(wParam));
        break;
    default:
        return false;
    }

    compController_->SendMouseInput(
        kind,
        toWv2VirtualKeys(GET_KEYSTATE_WPARAM(wParam)),
        mouseData,
        localPt);
    return inside || mouseCaptured_;
#else
    (void)msg;
    (void)wParam;
    (void)lParam;
    (void)hwnd;
    return false;
#endif
}

bool WebViewHost::applyCursorIfInBounds(POINT clientPtPx) const {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (!compController_ || !visible_ || PtInRect(&pendingBoundsPx_, clientPtPx) == FALSE) {
        return false;
    }
    HCURSOR cur = nullptr;
    if (SUCCEEDED(compController_->get_Cursor(&cur)) && cur) {
        SetCursor(cur);
        return true;
    }
#else
    (void)clientPtPx;
#endif
    return false;
}

void WebViewHost::navigate(const std::wstring& url) {
    pendingUrl_ = url;
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (webview_) {
        setVisible(true);
        suspended_ = false;
        webview_->Navigate(url.c_str());
    }
#else
    (void)url;
#endif
}

void WebViewHost::goBack() {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (webview_) webview_->GoBack();
#endif
}

void WebViewHost::goForward() {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (webview_) webview_->GoForward();
#endif
}

void WebViewHost::reload() {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (webview_) {
        suspended_ = false;
        webview_->Reload();
    }
#endif
}

void WebViewHost::stop() {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (webview_) webview_->Stop();
#endif
}

void WebViewHost::setVisible(bool visible) {
    visible_ = visible;
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (controller_) {
        controller_->put_IsVisible(visible ? TRUE : FALSE);
    }
#endif
}

void WebViewHost::setZoomFactor(double factor) {
    zoomFactor_ = std::clamp(factor, 0.25, 6.0);
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (controller_) {
        controller_->put_ZoomFactor(zoomFactor_);
    }
#endif
}

void WebViewHost::setMuted(bool muted) {
    muted_ = muted;
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    Microsoft::WRL::ComPtr<ICoreWebView2_8> wv8;
    if (webview_ && SUCCEEDED(webview_.As(&wv8)) && wv8) {
        wv8->put_IsMuted(muted ? TRUE : FALSE);
    }
#endif
}

void WebViewHost::executeScript(const std::wstring& js,
                              std::function<void(HRESULT hr, const std::wstring& jsonResult)> cb) {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (!webview_) {
        if (cb) cb(E_FAIL, {});
        return;
    }
    auto life = alive_;
    webview_->ExecuteScript(
        js.c_str(),
        Microsoft::WRL::Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
            [life, cb](HRESULT hr, LPCWSTR resultJson) -> HRESULT {
                if (!*life) return S_OK;
                if (cb) cb(hr, resultJson ? std::wstring(resultJson) : std::wstring{});
                return S_OK;
            })
            .Get());
#else
    (void)js;
    if (cb) cb(E_NOTIMPL, {});
#endif
}

void WebViewHost::executeScriptInAllFrames(const std::wstring& js, std::function<void()> onDone) {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (!webview_) {
        if (onDone) onDone();
        return;
    }
    struct FanState {
        size_t remaining = 0;
        std::function<void()> done;
    };
    auto st = std::make_shared<FanState>();
    st->done = std::move(onDone);

    std::vector<Microsoft::WRL::ComPtr<ICoreWebView2Frame2>> targets;
    for (const auto& sf : subframes_) {
        Microsoft::WRL::ComPtr<ICoreWebView2Frame2> f2;
        if (sf.frame && SUCCEEDED(sf.frame.As(&f2)) && f2) {
            targets.push_back(std::move(f2));
        }
    }
    st->remaining = 1 + targets.size();

    auto life = alive_;
    auto onOne = [life, st](HRESULT, LPCWSTR) {
        if (!*life) return;
        if (--(st->remaining) == 0 && st->done) {
            auto fn = std::move(st->done);
            fn();
        }
    };

    webview_->ExecuteScript(
        js.c_str(),
        Microsoft::WRL::Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
            [onOne](HRESULT hr, LPCWSTR res) -> HRESULT {
                onOne(hr, res);
                return S_OK;
            })
            .Get());

    for (auto& f2 : targets) {
        f2->ExecuteScript(
            js.c_str(),
            Microsoft::WRL::Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                [onOne](HRESULT hr, LPCWSTR res) -> HRESULT {
                    onOne(hr, res);
                    return S_OK;
                })
                .Get());
    }
#else
    (void)js;
    if (onDone) onDone();
#endif
}

void WebViewHost::queryAnyFrameTrue(const std::wstring& js, std::function<void(bool anyTrue)> cb) {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (!webview_) {
        if (cb) cb(false);
        return;
    }
    struct FanState {
        size_t remaining = 0;
        bool matched = false;
        std::function<void(bool)> done;
    };
    auto st = std::make_shared<FanState>();
    st->done = std::move(cb);

    std::vector<Microsoft::WRL::ComPtr<ICoreWebView2Frame2>> targets;
    for (const auto& sf : subframes_) {
        Microsoft::WRL::ComPtr<ICoreWebView2Frame2> f2;
        if (sf.frame && SUCCEEDED(sf.frame.As(&f2)) && f2) {
            targets.push_back(std::move(f2));
        }
    }
    st->remaining = 1 + targets.size();

    auto life = alive_;
    auto onOne = [life, st](HRESULT hr, LPCWSTR res) {
        if (!*life) return;
        if (SUCCEEDED(hr) && res && std::wstring_view(res) == L"true") {
            st->matched = true;
        }
        if (--(st->remaining) == 0 && st->done) {
            auto fn = std::move(st->done);
            fn(st->matched);
        }
    };

    webview_->ExecuteScript(
        js.c_str(),
        Microsoft::WRL::Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
            [onOne](HRESULT hr, LPCWSTR resultJson) -> HRESULT {
                onOne(hr, resultJson);
                return S_OK;
            })
            .Get());

    for (auto& f2 : targets) {
        f2->ExecuteScript(
            js.c_str(),
            Microsoft::WRL::Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                [onOne](HRESULT hr, LPCWSTR resultJson) -> HRESULT {
                    onOne(hr, resultJson);
                    return S_OK;
                })
                .Get());
    }
#else
    (void)js;
    if (cb) cb(false);
#endif
}

void WebViewHost::capturePreviewJpeg(std::function<void(std::vector<uint8_t> jpegBytes)> cb) {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (!webview_) {
        if (cb) cb({});
        return;
    }
    Microsoft::WRL::ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) || !stream) {
        if (cb) cb({});
        return;
    }
    auto life = alive_;
    webview_->CapturePreview(
        COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_JPEG,
        stream.Get(),
        Microsoft::WRL::Callback<ICoreWebView2CapturePreviewCompletedHandler>(
            [life, stream, cb](HRESULT hr) -> HRESULT {
                if (!*life) return S_OK;
                std::vector<uint8_t> out;
                if (SUCCEEDED(hr)) {
                    STATSTG stat{};
                    if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) && stat.cbSize.QuadPart > 0) {
                        LARGE_INTEGER zero{};
                        stream->Seek(zero, STREAM_SEEK_SET, nullptr);
                        const size_t len = static_cast<size_t>(stat.cbSize.QuadPart);
                        out.resize(len);
                        ULONG readBytes = 0;
                        if (FAILED(stream->Read(out.data(), static_cast<ULONG>(len), &readBytes))) {
                            out.clear();
                        } else {
                            out.resize(readBytes);
                        }
                    }
                }
                if (cb) cb(std::move(out));
                return S_OK;
            })
            .Get());
#else
    if (cb) cb({});
#endif
}

void WebViewHost::trySuspend(std::function<void(bool ok)> cb) {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    Microsoft::WRL::ComPtr<ICoreWebView2_3> webview3;
    if (webview_ && SUCCEEDED(webview_.As(&webview3)) && webview3) {
        auto life = alive_;
        webview3->TrySuspend(
            Microsoft::WRL::Callback<ICoreWebView2TrySuspendCompletedHandler>(
                [this, life, cb](HRESULT hr, BOOL isSuccessful) -> HRESULT {
                    if (!*life) return S_OK;
                    const bool ok = SUCCEEDED(hr) && isSuccessful != FALSE;
                    if (ok) suspended_ = true;
                    if (cb) cb(ok);
                    return S_OK;
                })
                .Get());
        return;
    }
#endif
    if (cb) cb(false);
}

void WebViewHost::resume() {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    Microsoft::WRL::ComPtr<ICoreWebView2_3> webview3;
    if (webview_ && SUCCEEDED(webview_.As(&webview3)) && webview3) {
        if (SUCCEEDED(webview3->Resume())) {
            suspended_ = false;
        }
    }
#endif
}

void WebViewHost::updateDocumentScripts(const std::vector<DocumentScript>& desired) {
    desiredScripts_ = desired;
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (webview_) {
        applyPendingScripts();
    }
#endif
}

void WebViewHost::applyPendingScripts() {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (!webview_) {
        return;
    }

    std::vector<DocumentScript> current;
    current.reserve(activeScripts_.size());
    for (const auto& entry : activeScripts_) {
        current.push_back({entry.first, entry.second.first});
    }

    const ScriptDiff diff = WebViewScriptRegistry::diffScripts(current, desiredScripts_);

    for (const auto& rmId : diff.removeIds) {
        auto it = std::find_if(activeScripts_.begin(), activeScripts_.end(),
                               [&](const auto& e) { return e.first == rmId; });
        if (it != activeScripts_.end()) {
            if (!it->second.second.empty()) {
                webview_->RemoveScriptToExecuteOnDocumentCreated(it->second.second.c_str());
            }
            activeScripts_.erase(it);
        }
    }

    auto life = alive_;
    for (const auto& script : diff.addScripts) {
        activeScripts_.push_back({script.id, {script.source, L""}});
        webview_->AddScriptToExecuteOnDocumentCreated(
            script.source.c_str(),
            Microsoft::WRL::Callback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
                [this, life, id = script.id](HRESULT hr, LPCWSTR comId) -> HRESULT {
                    if (!*life || FAILED(hr) || !comId) return S_OK;
                    for (auto& entry : activeScripts_) {
                        if (entry.first == id) {
                            entry.second.second = comId;
                            break;
                        }
                    }
                    return S_OK;
                })
                .Get());
    }
#endif
}

uint32_t WebViewHost::browserProcessId() const noexcept {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    if (webview_) {
        UINT32 pid = 0;
        if (SUCCEEDED(webview_->get_BrowserProcessId(&pid))) {
            return pid;
        }
    }
#endif
    return 0;
}

void WebViewHost::refreshRendererProcessPids() {
#if defined(SEARCH_HAS_WEBVIEW2) && SEARCH_HAS_WEBVIEW2
    Microsoft::WRL::ComPtr<ICoreWebView2Environment13> env13;
    if (!env_ || FAILED(env_.As(&env13)) || !env13) {
        return;
    }
    std::vector<uint32_t> ownedFrameIds;
    if (mainFrameId_ != 0) {
        ownedFrameIds.push_back(mainFrameId_);
    }
    for (const auto& sf : subframes_) {
        if (sf.frameId != 0) {
            ownedFrameIds.push_back(sf.frameId);
        }
    }
    if (ownedFrameIds.empty()) {
        return;
    }
    auto life = alive_;
    env13->GetProcessExtendedInfos(
        Microsoft::WRL::Callback<ICoreWebView2GetProcessExtendedInfosCompletedHandler>(
            [this, life, ownedFrameIds = std::move(ownedFrameIds)](
                HRESULT hr, ICoreWebView2ProcessExtendedInfoCollection* col) -> HRESULT {
                if (!*life || FAILED(hr) || !col) return S_OK;
                std::vector<uint32_t> nextPids;
                UINT32 count = 0;
                if (SUCCEEDED(col->get_Count(&count))) {
                    for (UINT32 i = 0; i < count; ++i) {
                        Microsoft::WRL::ComPtr<ICoreWebView2ProcessExtendedInfo> ext;
                        if (FAILED(col->GetValueAtIndex(i, &ext)) || !ext) continue;
                        Microsoft::WRL::ComPtr<ICoreWebView2ProcessInfo> info;
                        if (FAILED(ext->get_ProcessInfo(&info)) || !info) continue;
                        COREWEBVIEW2_PROCESS_KIND kind = COREWEBVIEW2_PROCESS_KIND_BROWSER;
                        INT32 pid = 0;
                        if (FAILED(info->get_Kind(&kind)) || kind != COREWEBVIEW2_PROCESS_KIND_RENDERER ||
                            FAILED(info->get_ProcessId(&pid)) || pid <= 0) {
                            continue;
                        }
                        Microsoft::WRL::ComPtr<ICoreWebView2FrameInfoCollection> frames;
                        if (FAILED(ext->get_AssociatedFrameInfos(&frames)) || !frames) continue;
                        Microsoft::WRL::ComPtr<ICoreWebView2FrameInfoCollectionIterator> it;
                        if (FAILED(frames->GetIterator(&it)) || !it) continue;
                        BOOL hasCurrent = FALSE;
                        bool matched = false;
                        while (SUCCEEDED(it->get_HasCurrent(&hasCurrent)) && hasCurrent) {
                            Microsoft::WRL::ComPtr<ICoreWebView2FrameInfo> fi;
                            if (SUCCEEDED(it->GetCurrent(&fi)) && fi) {
                                Microsoft::WRL::ComPtr<ICoreWebView2FrameInfo2> fi2;
                                if (SUCCEEDED(fi.As(&fi2)) && fi2) {
                                    UINT32 fid = 0;
                                    if (SUCCEEDED(fi2->get_FrameId(&fid)) &&
                                        std::find(ownedFrameIds.begin(), ownedFrameIds.end(), fid) != ownedFrameIds.end()) {
                                        matched = true;
                                        break;
                                    }
                                }
                            }
                            BOOL moved = FALSE;
                            if (FAILED(it->MoveNext(&moved)) || !moved) break;
                        }
                        if (matched) {
                            nextPids.push_back(static_cast<uint32_t>(pid));
                        }
                    }
                }
                cachedRendererPids_ = std::move(nextPids);
                return S_OK;
            })
            .Get());
#endif
}

std::vector<uint32_t> WebViewHost::rendererProcessPids() const {
    return cachedRendererPids_;
}

} // namespace search::engine
