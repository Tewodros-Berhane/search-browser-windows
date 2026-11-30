#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace search::engine {

struct IconLinkCandidate {
    std::string href;
    std::string rel;
    std::string sizes;
    std::string type;
    std::string media;
};

struct DecodedIcon {
    int width = 64;
    int height = 64;
    std::vector<uint8_t> pngBytes;
    std::vector<uint8_t> bgraPremul; // 64 * 64 * 4 premultiplied BGRA ready for ID2D1Bitmap
};

struct IconPageRecord {
    std::string lightIdent;
    std::string darkIdent;
    double seenUnix = 0.0;
};

/// Dark/light aware favicon pipeline & cache (`Icons.swift` parity).
/// Zero third-party favicon proxies: discovers directly via DOM `<link>` tags + `/favicon.ico`.
class FaviconStore {
public:
    static constexpr size_t maxPages = 4000;
    static constexpr size_t trimToPages = 3000;
    static constexpr size_t maxCacheBytes = 16 * 1024 * 1024;
    static constexpr double freshnessTtlSeconds = 7.0 * 86400.0;
    static constexpr size_t minFetchBytes = 61;
    static constexpr size_t maxFetchBytes = 2000000;
    static constexpr size_t maxSvgBytes = 256 * 1024;
    static constexpr int iconPixels = 64;

    explicit FaviconStore(std::filesystem::path iconsDir = {});
    ~FaviconStore();

    FaviconStore(const FaviconStore&) = delete;
    FaviconStore& operator=(const FaviconStore&) = delete;

    static std::string siteKey(std::string_view url);
    static std::string pageKey(std::string_view url);
    static std::string identHash(std::string_view input);

    /// Ranks `<link>` candidates + `<origin>/favicon.ico`, filtering opposite `prefers-color-scheme`.
    static std::vector<std::string> rankCandidates(const std::vector<IconLinkCandidate>& candidates,
                                                   std::string_view pageUrl,
                                                   bool dark);

    /// Decodes raster (PNG/ICO/JPEG/GIF/WebP/BMP, max 4096px) or SVG (<256KB JS-free D2D) into 64x64 PNG + BGRA.
    static std::optional<DecodedIcon> decodeToSquare64(const std::vector<uint8_t>& rawBytes,
                                                      std::string_view contentType = {},
                                                      bool darkScheme = false);

    std::optional<DecodedIcon> cachedIcon(std::string_view pageUrl, bool dark, bool isPrivate = false) const;

    /// Stores pre-decoded or raw icon bytes manually (e.g. from data: URI or tests).
    bool storeIconBytes(std::string_view pageUrl,
                        std::string_view iconUrl,
                        const std::vector<uint8_t>& rawBytes,
                        std::string_view contentType,
                        bool dark,
                        bool isPrivate = false);

    /// Queues background discovery fetch of ranked candidates for a loaded page.
    void ingestCandidates(std::string pageUrl,
                          std::vector<IconLinkCandidate> candidates,
                          bool dark,
                          bool isPrivate,
                          std::function<void(std::string pageUrl)> onReady = nullptr);

    void forgetShy();
    void clearAll();
    void flush();
    size_t pageCount() const;

private:
    std::optional<std::string> resolveIdentLocked(const std::unordered_map<std::string, std::unordered_map<std::string, IconPageRecord>>& idx,
                                                  const std::string& site,
                                                  const std::string& page,
                                                  bool dark) const;
    std::optional<DecodedIcon> loadFromDisk(const std::string& ident, bool darkScheme) const;
    void pruneIndexLocked();
    void saveIndex(bool now = false);
    void loadIndex();

    struct RuntimeState {
        std::filesystem::path iconsDir;
        std::mutex mutex;
        std::unordered_map<std::string, std::unordered_map<std::string, IconPageRecord>> pages;
        std::unordered_map<std::string, std::unordered_map<std::string, IconPageRecord>> shyPages;
        std::unordered_map<std::string, DecodedIcon> memCache;
        size_t memBytes = 0;
        std::unordered_map<std::string, double> unreachableUntil;
        std::unordered_set<std::string> inFlight;
        std::atomic<bool> stopping{false};
    };
    static bool storeIconBytesInState(RuntimeState& st,
                                      std::string_view pageUrl,
                                      std::string_view iconUrl,
                                      const std::vector<uint8_t>& rawBytes,
                                      std::string_view contentType,
                                      bool dark,
                                      bool isPrivate,
                                      const std::function<void()>& pruneFn,
                                      const std::function<void()>& saveFn);
    static void saveIndexOnState(RuntimeState& st, bool now);
    std::shared_ptr<RuntimeState> st_;
};

} // namespace search::engine
