#pragma once

#include "core/Models.hpp"

#if defined(SEARCH_HAS_NLOHMANN_JSON)
#include <nlohmann/json.hpp>
#endif

#ifdef _WIN32
#include <objbase.h>
#endif

#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <random>
#include <string>
#include <string_view>

namespace search::core::detail {

inline std::string makeUppercaseUuid() {
#ifdef _WIN32
    GUID g{};
    if (SUCCEEDED(CoCreateGuid(&g))) {
        char buf[40]{};
        std::snprintf(buf, sizeof(buf), "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                      g.Data1, g.Data2, g.Data3,
                      g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
                      g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
        return std::string(buf);
    }
#endif
    static thread_local std::mt19937_64 rng{std::random_device{}()};
    uint64_t a = rng();
    uint64_t b = rng();
    a = (a & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;
    b = (b & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;
    char buf[40]{};
    std::snprintf(buf, sizeof(buf), "%08X-%04X-%04X-%04X-%012llX",
                  static_cast<unsigned>((a >> 32) & 0xFFFFFFFFU),
                  static_cast<unsigned>((a >> 16) & 0xFFFFU),
                  static_cast<unsigned>(a & 0xFFFFU),
                  static_cast<unsigned>((b >> 48) & 0xFFFFU),
                  static_cast<unsigned long long>(b & 0xFFFFFFFFFFFFULL));
    return std::string(buf);
}

inline bool isValidUrlString(std::string_view s) noexcept {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (c <= 0x20 || c == 0x7F) return false;
    }
    return true;
}

#if defined(SEARCH_HAS_NLOHMANN_JSON)

inline bool containsKey(std::initializer_list<std::string_view> list, std::string_view key) noexcept {
    for (auto item : list) {
        if (item == key) return true;
    }
    return false;
}

inline std::string captureUnknownJson(const nlohmann::json& obj,
                                      std::initializer_list<std::string_view> knownKeys,
                                      std::initializer_list<std::string_view> strippedKeys = {}) {
    if (!obj.is_object()) return {};
    nlohmann::json extra = nlohmann::json::object();
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        if (containsKey(knownKeys, it.key()) || containsKey(strippedKeys, it.key())) continue;
        extra[it.key()] = it.value();
    }
    return extra.empty() ? std::string{} : extra.dump();
}

inline nlohmann::json seedObjectFromExtra(std::string_view extraJson,
                                          std::initializer_list<std::string_view> managedKeys = {},
                                          std::initializer_list<std::string_view> strippedKeys = {}) {
    if (extraJson.empty()) return nlohmann::json::object();
    auto parsed = nlohmann::json::parse(extraJson.begin(), extraJson.end(), nullptr, false);
    if (!parsed.is_object()) return nlohmann::json::object();
    for (auto k : managedKeys) parsed.erase(std::string(k));
    for (auto k : strippedKeys) parsed.erase(std::string(k));
    return parsed;
}

inline std::optional<std::string> optLenientUuid(const nlohmann::json& obj, const char* key) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return std::nullopt;
    return models::normalizeUuid(it->get_ref<const std::string&>());
}

inline std::optional<double> optLenientFiniteDouble(const nlohmann::json& obj, const char* key) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_number()) return std::nullopt;
    const double v = it->get<double>();
    return std::isfinite(v) ? std::optional<double>(v) : std::nullopt;
}

inline std::optional<bool> optLenientBool(const nlohmann::json& obj, const char* key) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_boolean()) return std::nullopt;
    return it->get<bool>();
}

inline std::optional<int> optLenientInt(const nlohmann::json& obj, const char* key) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_number_integer()) return std::nullopt;
    return it->get<int>();
}

inline std::optional<std::string> optLenientUrlString(const nlohmann::json& obj, const char* key) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return std::nullopt;
    const auto& s = it->get_ref<const std::string&>();
    return isValidUrlString(s) ? std::optional<std::string>(s) : std::nullopt;
}

/// Strict `decodeIfPresent<string>`: absent/null -> ok(nullopt), present wrong type -> false.
inline bool strictOptString(const nlohmann::json& obj, const char* key, std::optional<std::string>& out) {
    out.reset();
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return true;
    if (!it->is_string()) return false;
    out = it->get<std::string>();
    return true;
}

#endif

} // namespace search::core::detail
