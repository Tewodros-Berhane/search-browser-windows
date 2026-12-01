#include "engine/SleepScheduler.hpp"
#include "core/Store.hpp"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <iterator>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <propvarutil.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#endif

namespace search::engine {

namespace {

std::atomic<uint64_t> gNextPicId{1};

constexpr std::string_view kDraftsScript = R"JS(
(() => {
  if (globalThis.__officeDrafts) return;
  const fields = new Set();
  let registered = false;
  function eligible(el) {
    return el instanceof HTMLTextAreaElement || el.isContentEditable ||
      (el instanceof HTMLInputElement && ['text','email','url','tel','number'].includes(el.type));
  }
  function register() {
    if (registered || !fields.size) return;
    registered = true;
    try { window.chrome?.webview?.postMessage({ type: 'search.drafts', has: true }); } catch (e) {}
  }
  document.addEventListener('input', event => {
    const el = event.target;
    if (!event.isTrusted || !el || fields.has(el)) return;
    if (!eligible(el)) return;
    for (const old of fields) if (!old.isConnected) fields.delete(old);
    fields.add(el);
    register();
  }, true);
  globalThis.__officeDrafts = () => {
    for (const el of fields) {
      if (!el.isConnected || !eligible(el)) continue;
      if (el.isContentEditable ? el.textContent.trim()
                             : (el.value.trim() && el.value !== el.defaultValue)) return true;
    }
    fields.clear();
    registered = false;
    return false;
  };
  window.addEventListener('pageshow', event => {
    if (event.persisted) { registered = false; register(); }
  });
})();
)JS";

constexpr std::string_view kReadSessionScript = R"JS(
(() => {
  try {
    const s = sessionStorage;
    if (!s.length) return null;
    const items = [];
    for (let i = 0; i < s.length; i++) { const k = s.key(i); items.push([k, s.getItem(k)]); }
    return JSON.stringify([location.origin, items]);
  } catch (e) { return null; }
})()
)JS";

constexpr std::string_view kReadPlaceScript = R"JS(
(() => {
  try {
    const view = innerWidth * innerHeight;
    let best = null, area = 0;
    const walk = document.createTreeWalker(document.body || document.documentElement, NodeFilter.SHOW_ELEMENT);
    for (let el = walk.currentNode, n = 0; el && n < 60000; el = walk.nextNode(), n++) {
      if (el === document.body || el === document.documentElement) continue;
      if (!(el.scrollTop > 0 || el.scrollLeft > 0)) continue;
      const a = el.clientWidth * el.clientHeight;
      if (a > area) { best = el; area = a; }
    }
    if (!best || area < view / 4) return null;
    const step = (el) => {
      let i = 1;
      for (let s = el.previousElementSibling; s; s = s.previousElementSibling) if (s.tagName === el.tagName) i++;
      return el.tagName.toLowerCase() + ':nth-of-type(' + i + ')';
    };
    const parts = [];
    let el = best;
    for (; el && el !== document.documentElement; el = el.parentElement) {
      if (el.id && document.querySelectorAll('#' + CSS.escape(el.id)).length === 1) {
        parts.unshift('#' + CSS.escape(el.id));
        break;
      }
      parts.unshift(step(el));
    }
    if (!el || el === document.documentElement) parts.unshift('html');
    const classes = [...best.classList].map((c) => '.' + CSS.escape(c)).join('');
    const like = classes ? best.tagName.toLowerCase() + classes : '';
    return JSON.stringify([location.href, parts.join(' > '), like, best.scrollTop, best.scrollLeft]);
  } catch (e) { return null; }
})()
)JS";

} // namespace

std::string_view toString(AwakeReason reason) noexcept {
    switch (reason) {
    case AwakeReason::None: return "none";
    case AwakeReason::OnScreen: return "on screen";
    case AwakeReason::Pinned: return "pinned";
    case AwakeReason::PinnedNotifies: return "pinned, and its site may send notifications";
    case AwakeReason::Bench: return "a bench tab";
    case AwakeReason::Blank: return "blank";
    case AwakeReason::AlreadyAsleep: return "already asleep";
    case AwakeReason::NoPage: return "no page";
    case AwakeReason::StillLoading: return "still loading";
    case AwakeReason::DevToolOpen: return "a developer tool is open";
    case AwakeReason::KeptAwakeSite: return "kept awake for this site";
    case AwakeReason::PlayingAudio: return "playing sound";
    case AwakeReason::FloatingVideo: return "its video is out";
    case AwakeReason::ActiveCall: return "on a call";
    case AwakeReason::ScreenRecording: return "recording the screen";
    case AwakeReason::Downloading: return "downloading";
    case AwakeReason::PendingDialog: return "a question waiting";
    case AwakeReason::OpenedActiveChild: return "the page on screen came from it";
    case AwakeReason::HoldingDraft: return "holding something typed";
    }
    return "none";
}

KeptPicture::KeptPicture(const std::vector<uint8_t>& jpegBytes,
                         bool inMemoryOnly,
                         const std::filesystem::path& folderOverride) {
    if (!inMemoryOnly) {
        const std::filesystem::path dir = folderOverride.empty() ? defaultFolder() : folderOverride;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (!ec) {
            const uint64_t id = gNextPicId.fetch_add(1, std::memory_order_relaxed);
            const std::filesystem::path candidate = dir / (L"tab-" + std::to_wstring(id) + L".jpg");
            std::ofstream out(candidate, std::ios::binary | std::ios::trunc);
            if (out.is_open()) {
                out.write(reinterpret_cast<const char*>(jpegBytes.data()),
                          static_cast<std::streamsize>(jpegBytes.size()));
                out.close();
                if (!out.fail()) {
                    diskFile_ = candidate;
                    return;
                }
            }
        }
    }
    memoryBytes_ = jpegBytes;
}

KeptPicture::~KeptPicture() {
    if (!diskFile_.empty()) {
        std::error_code ec;
        std::filesystem::remove(diskFile_, ec);
    }
}

KeptPicture::KeptPicture(KeptPicture&& other) noexcept
    : memoryBytes_(std::move(other.memoryBytes_)),
      diskFile_(std::move(other.diskFile_)) {
    other.diskFile_.clear();
}

KeptPicture& KeptPicture::operator=(KeptPicture&& other) noexcept {
    if (this != &other) {
        if (!diskFile_.empty()) {
            std::error_code ec;
            std::filesystem::remove(diskFile_, ec);
        }
        memoryBytes_ = std::move(other.memoryBytes_);
        diskFile_ = std::move(other.diskFile_);
        other.diskFile_.clear();
    }
    return *this;
}

std::vector<uint8_t> KeptPicture::bytes() const {
    if (diskFile_.empty()) {
        return memoryBytes_;
    }
    std::ifstream in(diskFile_, std::ios::binary);
    if (!in.is_open()) {
        return {};
    }
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
}

std::filesystem::path KeptPicture::defaultFolder() {
    std::wstring name = L"search.sleeping";
    if (const auto world = core::Store::world(); world.has_value() && !world->empty()) {
        name += L"." + std::wstring(world->begin(), world->end());
    }
    return std::filesystem::temp_directory_path() / name;
}

void KeptPicture::resetFolderForLaunch(const std::filesystem::path& folder) {
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    std::filesystem::create_directories(folder, ec);
}

std::vector<uint8_t> KeptPicture::scaleJpegWidth(const std::vector<uint8_t>& jpegBytes,
                                                 int maxWidthPx,
                                                 float quality) {
    if (jpegBytes.empty() || maxWidthPx <= 0) return jpegBytes;
#ifdef _WIN32
    Microsoft::WRL::ComPtr<IStream> inStream;
    inStream.Attach(SHCreateMemStream(jpegBytes.data(), static_cast<UINT>(jpegBytes.size())));
    if (!inStream) return jpegBytes;

    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) || !factory) {
        return jpegBytes;
    }
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(inStream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        !decoder) {
        return jpegBytes;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return jpegBytes;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 || static_cast<int>(w) <= maxWidthPx) {
        return jpegBytes;
    }
    const UINT newW = static_cast<UINT>(maxWidthPx);
    const UINT newH = std::max<UINT>(1u, static_cast<UINT>((static_cast<uint64_t>(h) * newW) / w));

    Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame.Get(), newW, newH, WICBitmapInterpolationModeFant))) {
        return jpegBytes;
    }

    Microsoft::WRL::ComPtr<IStream> outStream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &outStream)) || !outStream) return jpegBytes;
    Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(outStream.Get(), WICBitmapEncoderNoCache))) {
        return jpegBytes;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> outFrame;
    Microsoft::WRL::ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(&outFrame, &props)) || !outFrame) return jpegBytes;
    if (props) {
        PROPBAG2 opt{};
        opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT var;
        VariantInit(&var);
        var.vt = VT_R4;
        var.fltVal = std::clamp(quality, 0.1f, 1.0f);
        props->Write(1, &opt, &var);
    }
    if (FAILED(outFrame->Initialize(props.Get())) ||
        FAILED(outFrame->SetSize(newW, newH)) ||
        FAILED(outFrame->WriteSource(scaler.Get(), nullptr)) ||
        FAILED(outFrame->Commit()) ||
        FAILED(encoder->Commit())) {
        return jpegBytes;
    }

    HGLOBAL hg = nullptr;
    if (FAILED(GetHGlobalFromStream(outStream.Get(), &hg)) || !hg) return jpegBytes;
    const SIZE_T sz = GlobalSize(hg);
    const void* ptr = GlobalLock(hg);
    if (!ptr || sz == 0) {
        if (ptr) GlobalUnlock(hg);
        return jpegBytes;
    }
    std::vector<uint8_t> scaled(static_cast<const uint8_t*>(ptr), static_cast<const uint8_t*>(ptr) + sz);
    GlobalUnlock(hg);
    return scaled;
#else
    (void)quality;
    return jpegBytes;
#endif
}

bool SleepStateCache::storeSession(uint64_t tabId, bool isPrivate, std::string_view json) {
    if (isPrivate || json.empty() || json.size() > maxSessionBytes) {
        sessions_.erase(tabId);
        return false;
    }
    sessions_[tabId] = std::string(json);
    return true;
}

bool SleepStateCache::storePlace(uint64_t tabId, std::string_view json) {
    if (json.empty() || json.size() > maxPlaceBytes) {
        places_.erase(tabId);
        return false;
    }
    places_[tabId] = std::string(json);
    return true;
}

void SleepStateCache::pruneClosedTabs(const std::unordered_set<uint64_t>& openTabIds) {
    for (auto it = sessions_.begin(); it != sessions_.end();) {
        if (!openTabIds.contains(it->first)) {
            it = sessions_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = places_.begin(); it != places_.end();) {
        if (!openTabIds.contains(it->first)) {
            it = places_.erase(it);
        } else {
            ++it;
        }
    }
}

std::optional<std::string> SleepStateCache::sessionRestoreScript(uint64_t tabId) const {
    const auto it = sessions_.find(tabId);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << "(() => { try { const [origin, items] = " << it->second
       << "; if (location.origin !== origin || sessionStorage.length) return; "
          "for (const [k, v] of items) sessionStorage.setItem(k, v); } catch (e) {} })();";
    return ss.str();
}

std::optional<std::string> SleepStateCache::placeRestoreScript(uint64_t tabId) const {
    const auto it = places_.find(tabId);
    if (it == places_.end()) {
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << "(() => { try { const [href, path, like, top, left] = " << it->second
       << "; if (location.href !== href) return; "
          "let done = false, placed = null, timer = 0; "
          "const kinds = ['wheel', 'keydown', 'mousedown', 'pointerdown', 'touchstart']; "
          "const stop = () => { done = true; clearInterval(timer); "
          "for (const t of kinds) removeEventListener(t, person, true); }; "
          "const person = (e) => { if (e.isTrusted) stop(); }; "
          "for (const t of kinds) addEventListener(t, person, true); "
          "const find = () => { let el = null; try { el = document.querySelector(path); } catch (e) {} "
          "if (!el && like) { try { const all = document.querySelectorAll(like); if (all.length === 1) el = all[0]; } catch (e) {} } return el; }; "
          "const end = Date.now() + 8000; "
          "const look = () => { if (done) return; if (Date.now() > end) return stop(); "
          "const el = find(); if (!el) return; const now = [el.scrollTop, el.scrollLeft]; "
          "if (placed ? (now[0] !== placed[0] || now[1] !== placed[1]) && (now[0] || now[1]) : (now[0] || now[1])) return stop(); "
          "if (el.scrollHeight - el.clientHeight < top || el.scrollWidth - el.clientWidth < left) return; "
          "el.scrollTop = top; el.scrollLeft = left; placed = [el.scrollTop, el.scrollLeft]; "
          "if (placed[0] === top && placed[1] === left && !look.at) look.at = Date.now(); "
          "if (look.at && Date.now() - look.at > 1500) stop(); }; "
          "timer = setInterval(look, 100); addEventListener('DOMContentLoaded', look); } catch (e) {} })();";
    return ss.str();
}

bool SleepStateCache::onCommitted(uint64_t tabId, std::string_view committedUrl) {
    if (committedUrl.empty() || committedUrl == "about:blank") {
        return false;
    }
    const bool erasedS = sessions_.erase(tabId) > 0;
    const bool erasedP = places_.erase(tabId) > 0;
    return erasedS || erasedP;
}

std::string_view SleepStateCache::readSessionScript() noexcept { return kReadSessionScript; }
std::string_view SleepStateCache::readPlaceScript() noexcept { return kReadPlaceScript; }
std::string_view PageDrafts::script() noexcept { return kDraftsScript; }
std::string_view PageDrafts::queryUnsavedExpression() noexcept { return "!!globalThis.__officeDrafts?.()"; }

double SleepScheduler::effectiveSleepAfter(models::SleepPace pace,
                                             bool savingPower,
                                             std::optional<double> overrideSeconds) noexcept {
    if (overrideSeconds.has_value() && *overrideSeconds > 0.0) {
        return *overrideSeconds;
    }
    const double wait = static_cast<double>(models::sleepWaitSeconds(pace));
    return savingPower ? std::min(wait, batterySaverCapSeconds) : wait;
}

double SleepScheduler::pollIntervalSeconds(double sleepAfterSeconds) noexcept {
    return std::clamp(sleepAfterSeconds / 4.0, 5.0, 60.0);
}

double SleepScheduler::waitForPressure(double normalWaitSeconds, MemoryPressure pressure) noexcept {
    switch (pressure) {
    case MemoryPressure::Critical: return criticalPressureWaitSeconds;
    case MemoryPressure::Warning: return std::min(normalWaitSeconds, warningPressureWaitSeconds);
    case MemoryPressure::None: return normalWaitSeconds;
    }
    return normalWaitSeconds;
}

MemoryPressure SleepScheduler::querySystemMemoryPressure() noexcept {
#ifdef _WIN32
    static const HANDLE lowMemEvent = CreateMemoryResourceNotification(LowMemoryResourceNotification);
    if (lowMemEvent) {
        BOOL signaled = FALSE;
        if (QueryMemoryResourceNotification(lowMemEvent, &signaled) && signaled) {
            MEMORYSTATUSEX ms{};
            ms.dwLength = sizeof(ms);
            if (GlobalMemoryStatusEx(&ms) && ms.dwMemoryLoad >= 92) {
                return MemoryPressure::Critical;
            }
            return MemoryPressure::Warning;
        }
    }
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        if (ms.dwMemoryLoad >= 92) {
            return MemoryPressure::Critical;
        }
        if (ms.dwMemoryLoad >= 82) {
            return MemoryPressure::Warning;
        }
    }
#endif
    return MemoryPressure::None;
}

AwakeReason SleepScheduler::evaluateAwakeReason(const SleepTabState& s) noexcept {
    if (!s.shut && s.visible) return AwakeReason::OnScreen;
    if (s.pinned) {
        if (!s.shut && !s.inParkedSpace) {
            return AwakeReason::Pinned;
        }
        if (s.notifiesAllowed) {
            return AwakeReason::PinnedNotifies;
        }
    }
    if (s.bench) return AwakeReason::Bench;
    if (s.blank) return AwakeReason::Blank;
    if (s.asleep) return AwakeReason::AlreadyAsleep;
    if (!s.hasWebView) return AwakeReason::NoPage;
    if (s.loading) return AwakeReason::StillLoading;
    if (s.devToolsOpen) return AwakeReason::DevToolOpen;
    if (s.keptAwakeSite) return AwakeReason::KeptAwakeSite;
    if (s.playingAudio) return AwakeReason::PlayingAudio;
    if (s.floatingVideo) return AwakeReason::FloatingVideo;
    if (s.cameraOrMicActive) return AwakeReason::ActiveCall;
    if (s.screenRecording) return AwakeReason::ScreenRecording;
    if (s.downloading) return AwakeReason::Downloading;
    if (s.pendingDialog) return AwakeReason::PendingDialog;
    if (s.openerOfVisibleTab) return AwakeReason::OpenedActiveChild;
    if (s.hasUnsavedDraft) return AwakeReason::HoldingDraft;
    return AwakeReason::None;
}

std::vector<uint64_t> SleepScheduler::selectTabsToSleep(const std::vector<SleepTabState>& candidates,
                                                        double nowSeconds,
                                                        double waitSeconds) {
    std::vector<const SleepTabState*> eligible;
    eligible.reserve(candidates.size());
    for (const auto& tab : candidates) {
        if ((nowSeconds - tab.touchedSeconds) >= waitSeconds && evaluateAwakeReason(tab) == AwakeReason::None) {
            eligible.push_back(&tab);
        }
    }
    std::sort(eligible.begin(), eligible.end(), [](const SleepTabState* a, const SleepTabState* b) {
        return a->touchedSeconds < b->touchedSeconds;
    });
    std::vector<uint64_t> out;
    out.reserve(eligible.size());
    for (const auto* tab : eligible) {
        out.push_back(tab->tabId);
    }
    return out;
}

} // namespace search::engine
