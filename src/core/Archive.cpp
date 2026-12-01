#include "core/Archive.hpp"

#include "core/Address.hpp"
#include "core/InternalPages.hpp"
#include "core/JsonCompat.hpp"
#include "core/Models.hpp"
#include "core/Store.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>

namespace search::core {

namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

time_t toUtcTimeT(std::tm* tmPtr) noexcept {
#ifdef _WIN32
    return _mkgmtime(tmPtr);
#else
    return timegm(tmPtr);
#endif
}

} // namespace

std::string ArchivedTab::label() const {
    if (!title.empty()) return title;
    return Address::withoutWWW(Address::editable(url));
}

std::string ArchivedTab::site() const {
    if (const auto parts = Address::parseUrl(url); parts && !parts->host.empty()) {
        std::string h = parts->host;
        if (h.size() >= 2 && h.front() == '[' && h.back() == ']') {
            h = h.substr(1, h.size() - 2);
        }
        return Address::withoutWWW(h);
    }
    return Address::withoutWWW(Address::editable(url));
}

Archive::Archive(std::filesystem::path storageFile, ClockFn clock)
    : storageFile_(std::move(storageFile)), clock_(std::move(clock)) {
    if (!storageFile_.empty()) load();
}

std::wstring Archive::storageFileName(std::string_view profileId) {
    if (profileId.empty() || profileId == models::Profile::personalID) {
        return L"archive.json";
    }
    const std::string norm = models::normalizeUuid(profileId).value_or(std::string(profileId));
    return L"archive-" + std::wstring(norm.begin(), norm.end()) + L".json";
}

double Archive::currentUnixSeconds() noexcept {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration<double>(now).count();
}

double Archive::now() const noexcept {
    return clock_ ? clock_() : currentUnixSeconds();
}

std::optional<std::string> Archive::keepUrl(std::string_view rawUrl) {
    auto parts = Address::parseUrl(rawUrl);
    if (!parts) return std::nullopt;
    parts->userinfo.clear();
    return Address::buildUrl(*parts);
}

bool Archive::isEligibleUrl(std::string_view rawUrl, bool isPrivate) noexcept {
    if (isPrivate) return false;
    if (InternalPage::parse(rawUrl).has_value()) return false;
    const auto parts = Address::parseUrl(rawUrl);
    if (!parts) return false;
    return parts->scheme == "http" || parts->scheme == "https" || parts->scheme == "file";
}

std::vector<ArchivedTab> Archive::trimmed(const std::vector<ArchivedTab>& list, double nowUnix) {
    const double since = nowUnix - lastsSeconds;
    std::vector<ArchivedTab> filtered;
    filtered.reserve(list.size());
    for (const auto& item : list) {
        if (item.closedUnix >= since) filtered.push_back(item);
    }
    std::stable_sort(filtered.begin(), filtered.end(), [](const ArchivedTab& a, const ArchivedTab& b) {
        return a.closedUnix > b.closedUnix;
    });
    if (filtered.size() > cap) filtered.resize(cap);
    return filtered;
}

std::optional<std::string> Archive::formatIso8601Utc(double unixSeconds) {
    if (!std::isfinite(unixSeconds)) return std::nullopt;
    const time_t sec = static_cast<time_t>(std::floor(unixSeconds));
    std::tm utc{};
#ifdef _WIN32
    if (gmtime_s(&utc, &sec) != 0) return std::nullopt;
#else
    if (!gmtime_r(&sec, &utc)) return std::nullopt;
#endif
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                  utc.tm_hour, utc.tm_min, utc.tm_sec);
    return std::string(buf);
}

std::optional<double> Archive::parseIso8601(std::string_view iso) {
    if (iso.size() < 19) return std::nullopt;
    auto digits = [&](size_t pos, size_t len, int& out) -> bool {
        if (pos + len > iso.size()) return false;
        int val = 0;
        for (size_t i = 0; i < len; ++i) {
            const char c = iso[pos + i];
            if (c < '0' || c > '9') return false;
            val = val * 10 + (c - '0');
        }
        out = val;
        return true;
    };

    int y = 0, m = 0, d = 0, hh = 0, mm = 0, ss = 0;
    if (iso[4] != '-' || iso[7] != '-' || (iso[10] != 'T' && iso[10] != 't') ||
        iso[13] != ':' || iso[16] != ':') {
        return std::nullopt;
    }
    if (!digits(0, 4, y) || !digits(5, 2, m) || !digits(8, 2, d) ||
        !digits(11, 2, hh) || !digits(14, 2, mm) || !digits(17, 2, ss)) {
        return std::nullopt;
    }

    size_t idx = 19;
    double frac = 0.0;
    if (idx < iso.size() && iso[idx] == '.') {
        ++idx;
        double scale = 0.1;
        while (idx < iso.size() && iso[idx] >= '0' && iso[idx] <= '9') {
            frac += static_cast<double>(iso[idx] - '0') * scale;
            scale *= 0.1;
            ++idx;
        }
    }

    int tzOffsetSec = 0;
    if (idx < iso.size()) {
        if (iso[idx] == 'Z' || iso[idx] == 'z') {
            if (idx + 1 != iso.size()) return std::nullopt;
        } else if (iso[idx] == '+' || iso[idx] == '-') {
            const int sign = (iso[idx] == '+') ? 1 : -1;
            ++idx;
            int tzh = 0, tzm = 0;
            if (!digits(idx, 2, tzh)) return std::nullopt;
            idx += 2;
            if (idx < iso.size() && iso[idx] == ':') ++idx;
            if (idx < iso.size()) {
                if (!digits(idx, 2, tzm)) return std::nullopt;
                idx += 2;
            }
            if (idx != iso.size()) return std::nullopt;
            tzOffsetSec = sign * (tzh * 3600 + tzm * 60);
        } else {
            return std::nullopt;
        }
    }

    std::tm tm{};
    tm.tm_year = y - 1900;
    tm.tm_mon = m - 1;
    tm.tm_mday = d;
    tm.tm_hour = hh;
    tm.tm_min = mm;
    tm.tm_sec = ss;
    const time_t utcSec = toUtcTimeT(&tm);
    if (utcSec == static_cast<time_t>(-1)) return std::nullopt;
    return static_cast<double>(utcSec - tzOffsetSec) + frac;
}

std::vector<ArchivedTab> Archive::decode(std::string_view jsonText) {
    std::vector<ArchivedTab> out;
#if !defined(SEARCH_HAS_NLOHMANN_JSON)
    (void)jsonText;
    return out;
#else
    const auto arr = nlohmann::json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
    if (!arr.is_array()) return out;

    for (const auto& j : arr) {
        if (!j.is_object()) continue;
        const auto id = detail::optLenientUuid(j, "id");
        const auto url = detail::optLenientUrlString(j, "url");
        auto titleIt = j.find("title");
        auto closedIt = j.find("closed");
        if (!id || !url ||
            titleIt == j.end() || !titleIt->is_string() ||
            closedIt == j.end() || !closedIt->is_string()) {
            continue;
        }
        const auto closedSec = parseIso8601(closedIt->get_ref<const std::string&>());
        if (!closedSec) continue;

        ArchivedTab item;
        item.id = *id;
        item.url = *url;
        item.title = titleIt->get<std::string>();
        item.closedUnix = *closedSec;
        item.extraJson = detail::captureUnknownJson(j, {"id", "url", "title", "closed"});
        out.push_back(std::move(item));
    }
    return out;
#endif
}

std::string Archive::encode(const std::vector<ArchivedTab>& list) {
#if !defined(SEARCH_HAS_NLOHMANN_JSON)
    (void)list;
    return "[]";
#else
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& item : list) {
        nlohmann::json j = detail::seedObjectFromExtra(item.extraJson, {"id", "url", "title", "closed"});
        j["id"] = item.id;
        j["url"] = item.url;
        j["title"] = item.title;
        j["closed"] = formatIso8601Utc(item.closedUnix).value_or("1970-01-01T00:00:00Z");
        arr.push_back(std::move(j));
    }
    return arr.dump(2);
#endif
}

void Archive::load() {
    tabs_.clear();
    if (storageFile_.empty() || !std::filesystem::exists(storageFile_)) return;
    std::ifstream in(storageFile_, std::ios::binary);
    if (!in) return;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    tabs_ = trimmed(decode(raw), now());
}

void Archive::save(bool immediate) const {
    if (storageFile_.empty() || retired_) return;
    const auto snapshot = tabs_;
    Disk::write(storageFile_, immediate, [snapshot]() -> std::optional<std::string> {
        return encode(snapshot);
    });
}

void Archive::add(std::string_view rawUrl,
                  std::string_view title,
                  std::optional<double> closedUnix) {
    if (retired_) return;
    const auto cleanUrl = keepUrl(rawUrl);
    if (!cleanUrl) return;

    const double stamp = closedUnix.value_or(now());
    std::vector<ArchivedTab> next;
    next.reserve(tabs_.size() + 1);

    ArchivedTab entry;
    entry.id = detail::makeUppercaseUuid();
    entry.url = *cleanUrl;
    entry.title = std::string(title);
    entry.closedUnix = stamp;
    next.push_back(std::move(entry));

    for (const auto& existing : tabs_) {
        if (existing.url != *cleanUrl) next.push_back(existing);
    }
    tabs_ = trimmed(next, now());
    save(false);
}

std::vector<ArchivedTab> Archive::listed(std::string_view hunt,
                                         std::optional<double> nowUnix) const {
    const auto valid = trimmed(tabs_, nowUnix.value_or(now()));
    std::vector<std::string> words;
    size_t i = 0;
    const std::string huntLower = toLowerAscii(hunt);
    while (i < huntLower.size()) {
        while (i < huntLower.size() && std::isspace(static_cast<unsigned char>(huntLower[i]))) ++i;
        size_t j = i;
        while (j < huntLower.size() && !std::isspace(static_cast<unsigned char>(huntLower[j]))) ++j;
        if (j > i) words.push_back(huntLower.substr(i, j - i));
        i = j;
    }
    if (words.empty()) return valid;

    std::vector<ArchivedTab> out;
    for (const auto& t : valid) {
        const std::string hay = toLowerAscii(t.title + " " + t.url);
        bool allMatch = true;
        for (const auto& w : words) {
            if (hay.find(w) == std::string::npos) {
                allMatch = false;
                break;
            }
        }
        if (allMatch) out.push_back(t);
    }
    return out;
}

bool Archive::remove(std::string_view id) {
    const auto it = std::find_if(tabs_.begin(), tabs_.end(), [&](const ArchivedTab& t) {
        return t.id == id;
    });
    if (it == tabs_.end()) return false;
    tabs_.erase(it);
    save(false);
    return true;
}

void Archive::clear() {
    if (tabs_.empty()) return;
    tabs_.clear();
    save(false);
}

void Archive::forget() {
    retired_ = true;
    tabs_.clear();
    if (!storageFile_.empty()) {
        Disk::remove(storageFile_);
    }
}

std::string Archive::formatDayHeader(double unixSeconds, double nowUnix) {
    const time_t tVisit = static_cast<time_t>(unixSeconds);
    const time_t tNow = static_cast<time_t>(nowUnix);
    std::tm tmVisit{};
    std::tm tmNow{};
#ifdef _WIN32
    localtime_s(&tmVisit, &tVisit);
    localtime_s(&tmNow, &tNow);
#else
    localtime_r(&tVisit, &tmVisit);
    localtime_r(&tNow, &tmNow);
#endif
    if (tmVisit.tm_year == tmNow.tm_year && tmVisit.tm_yday == tmNow.tm_yday) return "Today";
    // Compute previous calendar day via mktime so Dec 31 -> Jan 1 year rollover resolves `"Yesterday"`.
    std::tm tmYest = tmNow;
    tmYest.tm_mday -= 1;
    tmYest.tm_isdst = -1;
    if (std::mktime(&tmYest) != static_cast<time_t>(-1) &&
        tmVisit.tm_year == tmYest.tm_year && tmVisit.tm_yday == tmYest.tm_yday) {
        return "Yesterday";
    }
    char monthBuf[64]{};
    std::strftime(monthBuf, sizeof(monthBuf), "%B", &tmVisit);
    return std::to_string(tmVisit.tm_mday) + " " + monthBuf;
}

std::string Archive::formatClock(double unixSeconds) {
    const time_t t = static_cast<time_t>(unixSeconds);
    std::tm tmLocal{};
#ifdef _WIN32
    localtime_s(&tmLocal, &t);
#else
    localtime_r(&t, &tmLocal);
#endif
    char buf[16]{};
    std::strftime(buf, sizeof(buf), "%H:%M", &tmLocal);
    return std::string(buf);
}

} // namespace search::core
