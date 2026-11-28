#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace search::models {

struct SpaceGradient {
    std::vector<std::string> colours;
    double angle = 135.0;
    bool grain = false;
};

struct Space {
    static constexpr const char* firstID = "00000000-0000-0000-0000-000000000001";

    std::string id;
    std::string name;
    int colour = 0;
    std::optional<std::string> icon;
    std::optional<bool> sharesSignIns;
    std::optional<std::string> downloads;
    std::optional<std::string> profile;
    std::optional<SpaceGradient> gradient;
    std::optional<std::string> strength; // "subtle" | "rich" | "vivid"
};

struct Profile {
    static constexpr const char* personalID = "00000000-0000-0000-0000-0000000000A1";

    std::string id = personalID;
    std::string name = "Personal";
    std::string home = Space::firstID;
};

struct PinDef {
    std::string id;
    std::string letter;
    std::string home;
    std::string title;
    std::optional<std::string> name;
    std::optional<bool> listed;
    std::optional<std::string> folder;
    std::optional<std::string> pair;
    std::optional<bool> titled;
};

struct FeedItem {
    std::string id;
    std::string title;
    std::string link;
};

struct PinFolder {
    static constexpr int maxDepth = 3;

    std::string id;
    std::string name;
    std::optional<std::string> parent;
    bool collapsed = false;
    std::optional<std::string> feed;
    std::optional<std::vector<FeedItem>> items;
};

struct TabGroup {
    std::string id;
    std::string name;
    bool collapsed = false;
    std::optional<int> colour;
};

struct TabSplit {
    static constexpr int most = 4;

    enum class Axis { Horizontal, Vertical };

    std::string id;
    std::vector<std::string> tabs;
    Axis axis = Axis::Horizontal;
    std::vector<double> sizes;
    std::optional<std::string> focused;

    static double leastShare(size_t count) noexcept { return count <= 2 ? 0.2 : 0.1; }

    static std::vector<double> clampSizes(const std::vector<double>& input) {
        if (input.empty()) return {};
        if (input.size() == 1) return {1.0};
        if (input.size() == 2) {
            const double raw = std::isfinite(input[0]) ? input[0] : 0.5;
            const double first = std::clamp(raw, 0.2, 0.8);
            return {first, 1.0 - first};
        }
        std::vector<double> finite(input.size(), 1.0);
        double total = 0.0;
        for (size_t i = 0; i < input.size(); ++i) {
            finite[i] = (std::isfinite(input[i]) && input[i] > 0.0) ? input[i] : 1.0;
            total += finite[i];
        }
        if (total <= 0.0) {
            return std::vector<double>(input.size(), 1.0 / static_cast<double>(input.size()));
        }
        std::vector<double> shares(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            shares[i] = finite[i] / total;
        }
        // Raise any pane under its least share, taking the difference from
        // the panes above it in proportion to what they have over theirs (Split.swift).
        const double least = leastShare(shares.size());
        double shortSum = 0.0;
        double spareSum = 0.0;
        for (double s : shares) {
            shortSum += std::max(0.0, least - s);
            spareSum += std::max(0.0, s - least);
        }
        if (shortSum > 0.0 && spareSum > 0.0) {
            for (double& s : shares) {
                s = (s < least) ? least : s - ((s - least) / spareSum) * shortSum;
            }
        }
        return shares;
    }
};

struct SessionEntry {
    std::string url;
    std::string title;
    std::optional<std::string> pin;
    std::optional<std::string> name;
    std::optional<std::string> home;
    std::optional<std::string> groupID;
    std::optional<std::string> pinID;
    std::optional<double> touched;
    std::optional<double> letGo;
    std::optional<bool> listed;
    bool muted = false;
    std::optional<std::string> twinID;
    std::optional<std::string> lifted;
    std::optional<bool> unseen;
};

struct SessionSplit {
    std::vector<int> tabs;
    TabSplit::Axis axis = TabSplit::Axis::Horizontal;
    std::vector<double> sizes;
    std::optional<int> focused;
};

struct SessionShape {
    std::vector<SessionEntry> tabs;
    int active = 0;
    std::optional<std::vector<TabGroup>> groups;
    std::vector<SessionSplit> splits;
};

struct Bookmark {
    std::string id;
    std::string title;
    std::optional<std::string> url; // nullopt = folder
    std::optional<std::vector<Bookmark>> children;

    bool isFolder() const noexcept { return !url.has_value(); }
};

enum class SleepPace { Later, Normal, Sooner };

inline constexpr std::string_view toString(SleepPace p) noexcept {
    switch (p) {
    case SleepPace::Later: return "later";
    case SleepPace::Normal: return "normal";
    case SleepPace::Sooner: return "sooner";
    }
    return "normal";
}

inline constexpr std::optional<SleepPace> sleepPaceFromString(std::string_view s) noexcept {
    if (s == "later") return SleepPace::Later;
    if (s == "normal") return SleepPace::Normal;
    if (s == "sooner") return SleepPace::Sooner;
    return std::nullopt;
}

inline constexpr int sleepWaitSeconds(SleepPace pace) noexcept {
    switch (pace) {
    case SleepPace::Later: return 2 * 60 * 60;
    case SleepPace::Normal: return 30 * 60;
    case SleepPace::Sooner: return 10 * 60;
    }
    return 30 * 60;
}

enum class Engine { Google, DuckDuckGo, Bing, Ecosia, Startpage, Kagi, Brave, Qwant, Custom };

inline constexpr std::string_view toString(Engine e) noexcept {
    switch (e) {
    case Engine::Google: return "google";
    case Engine::DuckDuckGo: return "duckduckgo";
    case Engine::Bing: return "bing";
    case Engine::Ecosia: return "ecosia";
    case Engine::Startpage: return "startpage";
    case Engine::Kagi: return "kagi";
    case Engine::Brave: return "brave";
    case Engine::Qwant: return "qwant";
    case Engine::Custom: return "custom";
    }
    return "google";
}

inline constexpr std::optional<Engine> engineFromString(std::string_view s) noexcept {
    if (s == "google") return Engine::Google;
    if (s == "duckduckgo") return Engine::DuckDuckGo;
    if (s == "bing") return Engine::Bing;
    if (s == "ecosia") return Engine::Ecosia;
    if (s == "startpage") return Engine::Startpage;
    if (s == "kagi") return Engine::Kagi;
    if (s == "brave") return Engine::Brave;
    if (s == "qwant") return Engine::Qwant;
    if (s == "custom") return Engine::Custom;
    return std::nullopt;
}

struct Keyword {
    std::string id;
    std::string keyword;
    std::string templateUrl;
    bool operator==(const Keyword&) const = default;
};

struct SpaceRoute {
    std::string site;
    std::string spaceId;
    bool operator==(const SpaceRoute&) const = default;
};

struct LinkChoice {
    std::string site;
    std::string spaceId;
    bool operator==(const LinkChoice&) const = default;
};

struct LauncherKey {
    uint32_t modifiers = 0;
    uint32_t vkCode = 0;
    bool operator==(const LauncherKey&) const = default;
};

} // namespace search::models
