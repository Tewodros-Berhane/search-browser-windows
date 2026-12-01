#pragma once

#include "core/Models.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace search::engine {

enum class MemoryPressure {
    None,
    Warning,
    Critical,
};

enum class AwakeReason {
    None,
    OnScreen,
    Pinned,
    PinnedNotifies,
    Bench,
    Blank,
    AlreadyAsleep,
    NoPage,
    StillLoading,
    DevToolOpen,
    KeptAwakeSite,
    PlayingAudio,
    FloatingVideo,
    ActiveCall,
    ScreenRecording,
    Downloading,
    PendingDialog,
    OpenedActiveChild,
    HoldingDraft,
};

std::string_view toString(AwakeReason reason) noexcept;

struct SleepTabState {
    uint64_t tabId = 0;
    double touchedSeconds = 0.0;
    bool visible = false;
    bool shut = false;
    bool pinned = false;
    bool inParkedSpace = false;
    bool notifiesAllowed = false;
    bool bench = false;
    bool blank = false;
    bool asleep = false;
    bool hasWebView = false;
    bool loading = false;
    bool devToolsOpen = false;
    bool keptAwakeSite = false;
    bool playingAudio = false;
    bool floatingVideo = false;
    bool cameraOrMicActive = false;
    bool screenRecording = false;
    bool downloading = false;
    bool pendingDialog = false;
    bool openerOfVisibleTab = false;
    bool hasUnsavedDraft = false;
};

/// Holds a sleeping tab's JPEG cover preview on disk (for regular tabs) or in RAM (for private tabs).
/// Matches KeptPicture in Sleep.swift (`KeptPicture`).
class KeptPicture {
public:
    KeptPicture(const std::vector<uint8_t>& jpegBytes,
                bool inMemoryOnly,
                const std::filesystem::path& folderOverride = {});
    ~KeptPicture();

    KeptPicture(const KeptPicture&) = delete;
    KeptPicture& operator=(const KeptPicture&) = delete;
    KeptPicture(KeptPicture&& other) noexcept;
    KeptPicture& operator=(KeptPicture&& other) noexcept;

    std::vector<uint8_t> bytes() const;
    bool isOnDisk() const noexcept { return !diskFile_.empty(); }
    const std::filesystem::path& diskPath() const noexcept { return diskFile_; }

    static std::filesystem::path defaultFolder();
    static void resetFolderForLaunch(const std::filesystem::path& folder);
    static std::vector<uint8_t> scaleJpegWidth(const std::vector<uint8_t>& jpegBytes,
                                               int maxWidthPx,
                                               float quality = 0.55f);

private:
    std::vector<uint8_t> memoryBytes_;
    std::filesystem::path diskFile_;
};

/// In-memory sessionStorage & inner-scroll retention across tab sleep/wake (`KeptSession` & `KeptPlace`).
class SleepStateCache {
public:
    static constexpr size_t maxSessionBytes = 512u * 1024u;
    static constexpr size_t maxPlaceBytes = 16u * 1024u;

    /// Captures serialized `[origin, [[k,v],...]]` JSON if non-private and `<= 512 KB`.
    bool storeSession(uint64_t tabId, bool isPrivate, std::string_view json);
    /// Captures serialized `[href, path, like, top, left]` JSON if `<= 16 KB`.
    bool storePlace(uint64_t tabId, std::string_view json);

    void pruneClosedTabs(const std::unordered_set<uint64_t>& openTabIds);

    std::optional<std::string> sessionRestoreScript(uint64_t tabId) const;
    std::optional<std::string> placeRestoreScript(uint64_t tabId) const;

    /// Clears stored sleep state once the woken page commits a real URL (`!= "about:blank"`).
    /// Returns true if any state was cleared (so document-start scripts should be re-armed without them).
    bool onCommitted(uint64_t tabId, std::string_view committedUrl);

    bool hasSession(uint64_t tabId) const noexcept { return sessions_.contains(tabId); }
    bool hasPlace(uint64_t tabId) const noexcept { return places_.contains(tabId); }

    static std::string_view readSessionScript() noexcept;
    static std::string_view readPlaceScript() noexcept;

private:
    std::unordered_map<uint64_t, std::string> sessions_;
    std::unordered_map<uint64_t, std::string> places_;
};

/// Dirty-form detection script (`PageDrafts.swift` parity).
struct PageDrafts {
    static std::string_view script() noexcept;
    static std::string_view queryUnsavedExpression() noexcept;
};

/// Tab sleeping timing, memory pressure scaling, and exemption policy (`Sleep.swift` parity).
class SleepScheduler {
public:
    static constexpr double batterySaverCapSeconds = 10.0 * 60.0;
    static constexpr double warningPressureWaitSeconds = 5.0 * 60.0;
    static constexpr double criticalPressureWaitSeconds = 0.0;

    static double effectiveSleepAfter(models::SleepPace pace,
                                      bool savingPower,
                                      std::optional<double> overrideSeconds = std::nullopt) noexcept;

    static double pollIntervalSeconds(double sleepAfterSeconds) noexcept;
    static double waitForPressure(double normalWaitSeconds, MemoryPressure pressure) noexcept;
    static MemoryPressure querySystemMemoryPressure() noexcept;

    static AwakeReason evaluateAwakeReason(const SleepTabState& s) noexcept;

    /// Returns eligible tab IDs sorted oldest-`touchedSeconds` first.
    static std::vector<uint64_t> selectTabsToSleep(const std::vector<SleepTabState>& candidates,
                                                   double nowSeconds,
                                                   double waitSeconds);
};

} // namespace search::engine
