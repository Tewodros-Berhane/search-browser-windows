#include "core/History.hpp"
#include "core/Address.hpp"
#include "core/Fuzzy.hpp"
#include "core/Models.hpp"
#include "core/Store.hpp"

#if defined(SEARCH_HAS_NLOHMANN_JSON)
#include <nlohmann/json.hpp>
#endif

#include <algorithm>
#include <cmath>
#include <fstream>
#include <unordered_set>

namespace search::core {

namespace {

std::vector<std::string> buildTrail(std::string_view searchable) {
    std::vector<std::string> out;
    if (searchable.empty()) return out;
    std::unordered_set<std::string> seen;
    auto push = [&](std::string_view sv) {
        if (!sv.empty() && seen.emplace(sv).second) {
            out.emplace_back(sv);
        }
    };

    const size_t queryOrFrag = searchable.find_first_of("?#");
    const std::string_view pathPart = (queryOrFrag == std::string_view::npos) ? searchable : searchable.substr(0, queryOrFrag);

    size_t pos = 0;
    while ((pos = pathPart.find('/', pos)) != std::string_view::npos) {
        if (pos > 0) push(pathPart.substr(0, pos));
        ++pos;
    }
    if (!pathPart.empty() && pathPart.back() == '/' && pathPart.size() > 1) {
        push(pathPart.substr(0, pathPart.size() - 1));
    }
    push(pathPart);
    if (queryOrFrag != std::string_view::npos) {
        std::string_view own = searchable;
        if (own.size() > 1 && own.back() == '/') own.remove_suffix(1);
        push(own);
    }
    return out;
}

bool hostMatchesTarget(std::string_view visitHost, std::string_view targetHost) noexcept {
    if (visitHost == targetHost) return true;
    return visitHost.size() > targetHost.size() + 1 &&
           visitHost.ends_with(targetHost) &&
           visitHost[visitHost.size() - targetHost.size() - 1] == '.';
}

} // namespace

double History::currentUnixSeconds() noexcept {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration<double>(now).count();
}

std::wstring History::storageFileName(std::string_view profileId,
                                      std::string_view spaceId,
                                      bool spaceOwnsStore) {
    auto toWide = [](std::string_view s) {
        return std::wstring(s.begin(), s.end());
    };
    if (spaceOwnsStore && !spaceId.empty()) {
        return L"history-space-" + toWide(spaceId) + L".json";
    }
    if (profileId.empty() || profileId == models::Profile::personalID) {
        return L"history.json";
    }
    return L"history-" + toWide(profileId) + L".json";
}

bool History::isWeb(std::string_view url) {
    const auto p = Address::parseUrl(url);
    return p && (p->scheme == "http" || p->scheme == "https");
}

std::string History::kept(std::string_view url) {
    auto p = Address::parseUrl(url);
    if (!p) return std::string(url);
    p->userinfo.clear();
    return Address::buildUrl(*p);
}

std::string History::identity(std::string_view url) {
    auto p = Address::parseUrl(url);
    if (!p) return std::string(url);
    p->userinfo.clear();
    p->fragment.reset();
    if (p->hasAuthority && p->path.empty()) p->path = "/";
    return Address::buildUrl(*p);
}

std::string History::stripped(std::string_view address) {
    std::string lower = Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(address));
    if (lower.starts_with("https://")) lower.erase(0, 8);
    else if (lower.starts_with("http://")) lower.erase(0, 7);
    if (lower.starts_with("www.")) lower.erase(0, 4);
    return lower;
}

std::optional<std::string> History::homepageOf(std::string_view url) {
    auto p = Address::parseUrl(url);
    if (!p || (p->scheme != "http" && p->scheme != "https") || p->host.empty()) return std::nullopt;
    p->userinfo.clear();
    p->path = "/";
    p->query.reset();
    p->fragment.reset();
    return Address::buildUrl(*p);
}

HistoryPageText History::pageText(std::string_view url, std::string_view title) {
    auto p = Address::parseUrl(url);
    std::string noFrag = std::string(url);
    bool home = false;
    std::string host;
    if (p) {
        p->userinfo.clear();
        p->fragment.reset();
        home = p->path.empty() || p->path == "/";
        host = Address::withoutWWW(p->host);
        noFrag = Address::buildUrl(*p);
    }
    HistoryPageText out;
    out.address = Address::editable(noFrag);
    out.searchable = stripped(out.address);
    out.host = std::move(host);
    out.isHomepage = home;
    out.findableLower = Fuzzy::toLowerAscii(title);
    out.findableLower.push_back(' ');
    out.findableLower += out.searchable;
    out.trail = buildTrail(out.searchable);
    return out;
}

double History::visitScore(const Visit& v, double nowUnix) noexcept {
    const double days = std::max(0.0, (nowUnix - v.last) / 86400.0);
    return static_cast<double>(v.count) * std::exp(-days / 30.0);
}

const std::vector<std::pair<std::string_view, std::string_view>>& History::knownSites() {
    static const std::vector<std::pair<std::string_view, std::string_view>> kKnown = {
        {"google.com", "Google"},
        {"youtube.com", "YouTube"},
        {"github.com", "GitHub"},
        {"wikipedia.org", "Wikipedia"},
        {"reddit.com", "Reddit"},
        {"x.com", "X"},
        {"instagram.com", "Instagram"},
        {"linkedin.com", "LinkedIn"},
        {"stackoverflow.com", "Stack Overflow"},
        {"developer.mozilla.org", "MDN Web Docs"},
        {"amazon.com", "Amazon"},
        {"netflix.com", "Netflix"},
        {"spotify.com", "Spotify"},
        {"apple.com", "Apple"},
        {"microsoft.com", "Microsoft"},
        {"notion.so", "Notion"},
        {"figma.com", "Figma"},
        {"linear.app", "Linear"},
        {"vercel.com", "Vercel"},
        {"nytimes.com", "The New York Times"},
        {"bbc.com", "BBC"},
        {"theguardian.com", "The Guardian"},
        {"reuters.com", "Reuters"},
        {"apnews.com", "AP News"},
        {"news.ycombinator.com", "Hacker News"},
        {"arstechnica.com", "Ars Technica"},
        {"theverge.com", "The Verge"},
        {"wired.com", "WIRED"},
        {"bloomberg.com", "Bloomberg"},
        {"economist.com", "The Economist"},
        {"wsj.com", "Wall Street Journal"},
        {"imdb.com", "IMDb"},
        {"twitch.tv", "Twitch"},
        {"discord.com", "Discord"},
        {"slack.com", "Slack"},
        {"dropbox.com", "Dropbox"},
        {"drive.google.com", "Google Drive"},
        {"mail.google.com", "Gmail"},
        {"maps.google.com", "Google Maps"},
        {"translate.google.com", "Google Translate"},
        {"archive.org", "Internet Archive"},
        {"wikimedia.org", "Wikimedia"},
        {"python.org", "Python"},
        {"rust-lang.org", "Rust"},
        {"cppreference.com", "cppreference"},
        {"lemonde.fr", "Le Monde"},
    };
    return kKnown;
}

History::History(std::filesystem::path storageFile)
    : storageFile_(std::move(storageFile)) {
    if (!storageFile_.empty()) {
        load();
        saveThread_ = std::thread([this] {
            std::unique_lock<std::mutex> lock(mutex_);
            while (!stopping_) {
                saveCv_.wait(lock, [this] { return stopping_ || saveGeneration_ > 0; });
                if (stopping_) break;
                saveCv_.wait_for(lock, std::chrono::milliseconds(coalesceSaveMs),
                                 [this] { return stopping_; });
                if (stopping_) break;
                saveGeneration_ = 0;
                if (owed_) {
                    writeToDiskLocked(false, currentUnixSeconds());
                }
            }
        });
    }
}

History::~History() {
    {
        std::scoped_lock lock(mutex_);
        stopping_ = true;
        if (owed_) {
            writeToDiskLocked(true, currentUnixSeconds());
        }
        saveCv_.notify_all();
    }
    if (saveThread_.joinable()) saveThread_.join();
}

void History::setRecentChangedCallback(std::function<void()> cb) {
    std::scoped_lock lock(mutex_);
    onRecentChanged_ = std::move(cb);
}

void History::record(std::string_view url, std::string_view title, double nowUnix) {
    if (!isWeb(url)) return;
    const std::string clean = kept(url);
    const std::string key = identity(clean);
    const std::string trimmedTitle = Fuzzy::trimWhitespace(title);
    const auto text = pageText(clean, trimmedTitle);

    std::function<void()> cb;
    {
        std::scoped_lock lock(mutex_);
        upsertLocked(clean, key, trimmedTitle, nowUnix, false);
        if (!text.isHomepage) {
            if (const auto home = homepageOf(clean)) {
                const std::string homeKey = identity(*home);
                upsertLocked(*home, homeKey, "", nowUnix, false);
            }
        }
        pruneLocked(nowUnix);
        owed_ = true;
        scheduleSaveLocked();
        cb = onRecentChanged_;
    }
    if (cb) cb();
}

void History::retitle(std::string_view url, std::string_view title) {
    if (!isWeb(url)) return;
    const std::string clean = kept(url);
    const std::string key = identity(clean);
    const std::string trimmed = Fuzzy::trimWhitespace(title);
    if (trimmed.empty()) return;

    bool shouldSaveNow = false;
    std::function<void()> cb;
    {
        std::scoped_lock lock(mutex_);
        auto it = std::find_if(visits_.begin(), visits_.end(), [&](const Visit& v) { return v.key == key; });
        if (it == visits_.end()) return;
        shouldSaveNow = it->title.empty();
        if (it->title != trimmed) {
            it->title = trimmed;
            updatePageTextLocked(*it);
            owed_ = true;
            if (shouldSaveNow) {
                writeToDiskLocked(false, currentUnixSeconds());
            } else {
                scheduleSaveLocked();
            }
            cb = onRecentChanged_;
        }
    }
    if (cb) cb();
}

void History::forget(std::string_view key) {
    std::function<void()> cb;
    {
        std::scoped_lock lock(mutex_);
        const size_t before = visits_.size();
        visits_.erase(std::remove_if(visits_.begin(), visits_.end(), [&](const Visit& v) { return v.key == key; }),
                      visits_.end());
        if (visits_.size() == before) return;
        // Rebuild pageTexts + prefixWeights cleanly.
        pageTexts_.clear();
        prefixWeights_.clear();
        visitContrib_.clear();
        for (const auto& v : visits_) updatePageTextLocked(v);
        owed_ = true;
        scheduleSaveLocked();
        cb = onRecentChanged_;
    }
    if (cb) cb();
}

void History::clearAll() {
    std::function<void()> cb;
    {
        std::scoped_lock lock(mutex_);
        visits_.clear();
        pageTexts_.clear();
        prefixWeights_.clear();
        visitContrib_.clear();
        owed_ = false;
        saveGeneration_ = 0;
        if (!storageFile_.empty()) Disk::remove(storageFile_);
        cb = onRecentChanged_;
    }
    if (cb) cb();
}

void History::flush(double nowUnix) {
    {
        std::scoped_lock lock(mutex_);
        if (!owed_) return;
        writeToDiskLocked(true, nowUnix);
    }
    Disk::drain();
}

std::vector<Visit> History::everything(std::string_view query, bool excludeUntitledHomepages) const {
    const std::string needle = Fuzzy::toLowerAscii(Fuzzy::trimWhitespace(query));
    std::vector<Visit> out;
    std::scoped_lock lock(mutex_);
    for (const auto& v : visits_) {
        const auto ptIt = pageTexts_.find(v.key);
        const bool isHome = (ptIt != pageTexts_.end()) ? ptIt->second.isHomepage : false;
        if (excludeUntitledHomepages && v.title.empty() && isHome) continue;
        if (!needle.empty()) {
            const std::string searchable = (ptIt != pageTexts_.end()) ? ptIt->second.searchable : stripped(v.url);
            const std::string titleLower = Fuzzy::toLowerAscii(v.title);
            if (searchable.find(needle) == std::string::npos && titleLower.find(needle) == std::string::npos) {
                continue;
            }
        }
        out.push_back(v);
    }
    std::sort(out.begin(), out.end(), [](const Visit& a, const Visit& b) { return a.last > b.last; });
    return out;
}

std::vector<Visit> History::recent(size_t limit) const {
    auto all = everything("", true);
    if (all.size() > limit) all.resize(limit);
    return all;
}

size_t History::count() const {
    std::scoped_lock lock(mutex_);
    return visits_.size();
}

std::vector<HistorySuggestion> History::suggestions(std::string_view typed,
                                                    size_t limit,
                                                    double nowUnix) const {
    std::vector<HistorySuggestion> out;
    if (limit == 0) return out;
    const std::string rawTrimmed = Fuzzy::trimWhitespace(typed);
    if (rawTrimmed.empty()) return out;
    const std::string needle = stripped(rawTrimmed);
    const auto words = Fuzzy::splitWordsLower(needle);
    if (words.empty()) return out;

    const double fade = std::exp(-(nowUnix - epochUnix_) / fadingSeconds);

    struct Candidate {
        HistorySuggestion sug;
        size_t editableLen = 0;
    };
    std::vector<Candidate> exactHits;
    std::vector<Candidate> fuzzyPool;
    std::unordered_set<std::string> visitedHosts;
    std::unordered_set<std::string> seenKeys;

    auto computeFit = [&](std::string_view searchable, std::string_view findable) -> std::optional<int> {
        if (searchable.starts_with(needle)) return 4;
        const size_t sep = searchable.find_first_of("/?#");
        const std::string_view hostPart = (sep == std::string_view::npos) ? searchable : searchable.substr(0, sep);
        if (Fuzzy::startsWord(needle, hostPart)) return 3;
        if (needle.size() >= 3) {
            bool allWordStarts = true;
            bool allSubstr = true;
            for (const auto& w : words) {
                if (!Fuzzy::startsWord(w, findable)) allWordStarts = false;
                if (findable.find(w) == std::string_view::npos) {
                    allSubstr = false;
                    break;
                }
            }
            if (allSubstr) return allWordStarts ? 2 : 1;
        }
        return std::nullopt;
    };

    std::scoped_lock lock(mutex_);
    for (const auto& v : visits_) {
        const auto ptIt = pageTexts_.find(v.key);
        if (ptIt == pageTexts_.end()) continue;
        const auto& pt = ptIt->second;
        visitedHosts.insert(pt.host);

        double pop = 0.0;
        if (!pt.trail.empty()) {
            auto wIt = prefixWeights_.find(pt.trail.back());
            if (wIt != prefixWeights_.end()) pop = std::max(0.0, wIt->second * fade);
        }

        if (const auto fit = computeFit(pt.searchable, pt.findableLower)) {
            if (seenKeys.insert(v.key).second) {
                const double score = static_cast<double>(*fit) * std::log(2.0 + pop);
                exactHits.push_back(Candidate{HistorySuggestion{
                    v.key, v.url, v.title, false, pt.isHomepage, *fit, score}, pt.address.size()});
            }
        }
    }

    const double knownScoreBase = std::log(1.5);
    for (const auto& [host, title] : knownSites()) {
        const std::string hostStr(host);
        if (visitedHosts.contains(hostStr)) continue;
        const std::string fullUrl = "https://" + hostStr + "/";
        const std::string findable = Fuzzy::toLowerAscii(title) + " " + hostStr;
        if (const auto fit = computeFit(hostStr, findable)) {
            exactHits.push_back(Candidate{HistorySuggestion{
                fullUrl, fullUrl, std::string(title), true, true, *fit, static_cast<double>(*fit) * knownScoreBase},
                hostStr.size()});
        }
    }

    auto cmp = [](const Candidate& a, const Candidate& b) {
        if (a.sug.score != b.sug.score) return a.sug.score > b.sug.score;
        return a.editableLen < b.editableLen;
    };
    std::stable_sort(exactHits.begin(), exactHits.end(), cmp);
    for (auto& c : exactHits) {
        out.push_back(std::move(c.sug));
        if (out.size() >= limit) return out;
    }

    // Only scan fuzzy typos when exact/prefix hits did not fill `limit`.
    if (needle.size() >= 3) {
        for (const auto& v : visits_) {
            if (seenKeys.contains(v.key)) continue;
            const auto ptIt = pageTexts_.find(v.key);
            if (ptIt == pageTexts_.end()) continue;
            const auto& pt = ptIt->second;
            if (Fuzzy::match(words, pt.findableLower) == 0) {
                double pop = 0.0;
                if (!pt.trail.empty()) {
                    auto wIt = prefixWeights_.find(pt.trail.back());
                    if (wIt != prefixWeights_.end()) pop = std::max(0.0, wIt->second * fade);
                }
                const double score = std::log(2.0 + pop);
                fuzzyPool.push_back(Candidate{HistorySuggestion{
                    v.key, v.url, v.title, false, pt.isHomepage, 1, score}, pt.address.size()});
            }
        }
        for (const auto& [host, title] : knownSites()) {
            const std::string hostStr(host);
            if (visitedHosts.contains(hostStr)) continue;
            const std::string fullUrl = "https://" + hostStr + "/";
            const std::string findable = Fuzzy::toLowerAscii(title) + " " + hostStr;
            if (Fuzzy::match(words, findable) == 0) {
                fuzzyPool.push_back(Candidate{HistorySuggestion{
                    fullUrl, fullUrl, std::string(title), true, true, 1, knownScoreBase}, hostStr.size()});
            }
        }
        std::stable_sort(fuzzyPool.begin(), fuzzyPool.end(), cmp);
        for (auto& c : fuzzyPool) {
            if (!seenKeys.insert(c.sug.key).second) continue;
            out.push_back(std::move(c.sug));
            if (out.size() >= limit) break;
        }
    }
    return out;
}

std::optional<std::string> History::completion(std::string_view typed,
                                               const std::vector<HistorySuggestion>& among) {
    if (typed.empty() || among.empty()) return std::nullopt;
    const std::string trimmed = Fuzzy::trimWhitespace(typed);
    if (trimmed.empty()) return std::nullopt;
    const std::string typedLower = Fuzzy::toLowerAscii(typed);
    const bool single = typed.size() == 1;

    if (single && among.front().isKnown) return std::nullopt;

    const size_t limit = single ? 1 : among.size();
    for (size_t i = 0; i < limit; ++i) {
        const auto& sug = among[i];
        const auto pt = pageText(sug.url, sug.title);
        const std::string origIdentity = identity(sug.url);

        std::vector<std::pair<std::string, std::string>> endings;
        endings.emplace_back(pt.address, origIdentity);
        if (Fuzzy::toLowerAscii(pt.address).starts_with("www.")) {
            if (auto bareParts = Address::parseUrl(sug.url); bareParts && Fuzzy::toLowerAscii(bareParts->host).starts_with("www.")) {
                bareParts->host = bareParts->host.substr(4);
                const std::string bareTarget = identity(Address::buildUrl(*bareParts));
                endings.emplace_back(pt.address.substr(4), bareTarget);
            }
        }

        for (const auto& [candKey, candTarget] : endings) {
            if (candKey.size() < typed.size()) continue;
            if (single && candKey.find_first_of("/?#") != std::string::npos) continue;
            if (Fuzzy::toLowerAscii(candKey).starts_with(typedLower)) {
                const std::string rest = candKey.substr(typed.size());
                if (rest.empty()) continue;
                const auto resolved = Address::url(std::string(typed) + rest);
                if (resolved && identity(*resolved) == candTarget) {
                    return rest;
                }
            }
        }
    }
    return std::nullopt;
}

std::unordered_map<std::string, int> History::visitsTo(const std::vector<std::string>& targets) const {
    std::unordered_map<std::string, int> out;
    if (targets.empty()) return out;
    std::scoped_lock lock(mutex_);
    for (const auto& target : targets) {
        const std::string clean = Fuzzy::toLowerAscii(Address::withoutWWW(target));
        const size_t slash = clean.find('/');
        const std::string_view tHost = (slash == std::string::npos) ? std::string_view(clean) : std::string_view(clean).substr(0, slash);
        const std::string_view tPath = (slash == std::string::npos) ? std::string_view{} : std::string_view(clean).substr(slash);

        int sum = 0;
        for (const auto& v : visits_) {
            const auto parsed = Address::parseUrl(v.url);
            if (!parsed) continue;
            const std::string vHost = Address::withoutWWW(parsed->host);
            if (!hostMatchesTarget(vHost, tHost)) continue;
            if (!tPath.empty()) {
                if (!parsed->path.starts_with(tPath)) continue;
                if (parsed->path.size() > tPath.size()) {
                    const char nextCh = parsed->path[tPath.size()];
                    if (nextCh != '/' && nextCh != '?' && nextCh != '#') continue;
                }
            }
            sum += static_cast<int>(std::min<int64_t>(v.count, 1000000));
        }
        out[target] = sum;
    }
    return out;
}

void History::upsertLocked(const std::string& rawUrl,
                           const std::string& key,
                           std::string_view title,
                           double nowUnix,
                           bool retitleOnly) {
    auto it = std::find_if(visits_.begin(), visits_.end(), [&](const Visit& v) { return v.key == key; });
    if (it != visits_.end()) {
        it->url = rawUrl;
        if (!retitleOnly) {
            it->count = std::min(mostVisits, it->count + 1);
            it->last = std::max(it->last, nowUnix);
        }
        if (!title.empty()) it->title = std::string(title);
        updatePageTextLocked(*it);
        return;
    }
    if (retitleOnly) return;
    Visit v{rawUrl, key, std::string(title), 1, nowUnix};
    visits_.push_back(v);
    updatePageTextLocked(visits_.back());
}

void History::updatePageTextLocked(const Visit& v) {
    if (const auto oldPtIt = pageTexts_.find(v.key); oldPtIt != pageTexts_.end()) {
        const auto oldContribIt = visitContrib_.find(v.key);
        const double oldW = (oldContribIt != visitContrib_.end()) ? oldContribIt->second : 0.0;
        if (oldW > 0.0) {
            for (const auto& oldPrefix : oldPtIt->second.trail) {
                auto pw = prefixWeights_.find(oldPrefix);
                if (pw != prefixWeights_.end()) {
                    pw->second = std::max(0.0, pw->second - oldW);
                }
            }
        }
    }
    auto pt = pageText(v.url, v.title);
    const double w = static_cast<double>(v.count) * std::exp((v.last - epochUnix_) / fadingSeconds);
    for (const auto& prefix : pt.trail) {
        prefixWeights_[prefix] += w;
    }
    visitContrib_[v.key] = w;
    pageTexts_[v.key] = std::move(pt);
}

void History::pruneLocked(double nowUnix) {
    if (visits_.size() <= cap + slack) return;
    std::sort(visits_.begin(), visits_.end(), [](const Visit& a, const Visit& b) { return a.last > b.last; });
    std::vector<Visit> keptVisits;
    keptVisits.reserve(cap);
    for (size_t i = 0; i < slack && i < visits_.size(); ++i) {
        keptVisits.push_back(std::move(visits_[i]));
    }
    std::vector<Visit> rest;
    rest.reserve(visits_.size() - slack);
    for (size_t i = slack; i < visits_.size(); ++i) {
        rest.push_back(std::move(visits_[i]));
    }
    std::sort(rest.begin(), rest.end(), [&](const Visit& a, const Visit& b) {
        return visitScore(a, nowUnix) > visitScore(b, nowUnix);
    });
    const size_t fill = cap - keptVisits.size();
    for (size_t i = 0; i < fill && i < rest.size(); ++i) {
        keptVisits.push_back(std::move(rest[i]));
    }
    visits_ = std::move(keptVisits);
    pageTexts_.clear();
    prefixWeights_.clear();
    visitContrib_.clear();
    for (const auto& v : visits_) updatePageTextLocked(v);
}

void History::scheduleSaveLocked() {
    if (storageFile_.empty()) return;
    ++saveGeneration_;
    saveCv_.notify_all();
}

void History::writeToDiskLocked(bool now, double nowUnix) {
    if (storageFile_.empty()) return;
    owed_ = false;
    std::vector<Visit> sorted = visits_;
    std::sort(sorted.begin(), sorted.end(), [&](const Visit& a, const Visit& b) {
        return visitScore(a, nowUnix) > visitScore(b, nowUnix);
    });
    if (sorted.size() > cap) sorted.resize(cap);

#if defined(SEARCH_HAS_NLOHMANN_JSON)
    Disk::write(storageFile_, now, [sorted = std::move(sorted)]() -> std::optional<std::string> {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& v : sorted) {
            arr.push_back({
                {"url", v.url},
                {"key", v.key},
                {"title", v.title},
                {"count", v.count},
                {"last", v.last - kAppleEpochOffset},
            });
        }
        return arr.dump();
    });
#else
    (void)now;
#endif
}

void History::load() {
#if defined(SEARCH_HAS_NLOHMANN_JSON)
    std::error_code ec;
    if (!std::filesystem::exists(storageFile_, ec)) return;
    std::ifstream in(storageFile_, std::ios::binary);
    if (!in) return;
    try {
        const auto doc = nlohmann::json::parse(in);
        if (!doc.is_array()) {
            Store::quarantine(storageFile_);
            return;
        }
        std::unordered_map<std::string, Visit> mergedByKey;
        bool strippedLegacyAuth = false;
        for (const auto& item : doc) {
            if (!item.is_object()) continue;
            const std::string rawUrl = item.value("url", "");
            if (!isWeb(rawUrl)) continue;
            const std::string clean = kept(rawUrl);
            if (clean != rawUrl) strippedLegacyAuth = true;
            const std::string key = identity(clean);
            const std::string title = item.value("title", "");
            const int64_t count = std::clamp<int64_t>(item.value("count", 1LL), 1, mostVisits);
            const double rawLast = item.value("last", 0.0);
            const double unixLast = rawLast + kAppleEpochOffset;

            auto it = mergedByKey.find(key);
            if (it == mergedByKey.end()) {
                mergedByKey.emplace(key, Visit{clean, key, title, count, unixLast});
            } else {
                Visit& dst = it->second;
                const bool bNewer = unixLast >= dst.last;
                dst.last = std::max(dst.last, unixLast);
                dst.count = std::min(mostVisits, dst.count + count);
                if (bNewer && !title.empty()) dst.title = title;
                else if (dst.title.empty() && !title.empty()) dst.title = title;
                if (bNewer) dst.url = clean;
                strippedLegacyAuth = true;
            }
        }

        visits_.reserve(mergedByKey.size());
        for (auto& [k, v] : mergedByKey) {
            visits_.push_back(std::move(v));
        }
        pageTexts_.clear();
        prefixWeights_.clear();
        visitContrib_.clear();
        for (const auto& v : visits_) updatePageTextLocked(v);
        if (strippedLegacyAuth) owed_ = true;
    } catch (...) {
        Store::quarantine(storageFile_);
    }
#endif
}

} // namespace search::core
