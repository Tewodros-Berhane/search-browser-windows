#include "core/InstallState.hpp"

#include "core/Store.hpp"

#include <array>

namespace search::core {

namespace {

constexpr std::array<std::string_view, 4> kInstallTraces{
    "welcomed",
    "glyph",
    "sync.folder",
    "sidebar",
};

constexpr std::array<std::string_view, 2> kSidebarTraces{
    "welcomed",
    "glyph",
};

bool anyTracePresent(const PrefsStore& store, const auto& traces) {
    for (std::string_view key : traces) {
        if (store.contains(key)) {
            return true;
        }
    }
    return false;
}

std::optional<bool> gHonouredOverride = std::nullopt;

} // namespace

bool InstallState::ranBefore(const std::filesystem::path& folder) {
    std::error_code ec;
    static constexpr std::array<const wchar_t*, 3> kSessionMarkers{
        L"session.json",
        L"windows.json",
        L"pins.json",
    };
    for (const wchar_t* name : kSessionMarkers) {
        if (std::filesystem::exists(folder / name, ec)) {
            return true;
        }
    }
    return false;
}

void InstallState::settle(PrefsStore& store, const std::filesystem::path& folder) {
    if (store.getString(installKey).has_value()) {
        return;
    }
    const bool existing = ranBefore(folder) || anyTracePresent(store, kInstallTraces);
    store.setString(installKey, std::string(existing ? existingValue : newValue));
}

bool InstallState::isNew(const PrefsStore& store) {
    return store.getString(installKey) == std::optional<std::string>(std::string(newValue));
}

void InstallState::settleLittleLinks(PrefsStore& store, const std::filesystem::path& folder) {
    if (store.contains(littleKey)) {
        return;
    }
    const bool existing = ranBefore(folder) || anyTracePresent(store, kSidebarTraces);
    store.setBool(littleKey, !existing);
}

void SidebarDefault::settle(PrefsStore& store, bool testing, const std::filesystem::path& folder) {
    if (store.boolOr(settledKey, false)) {
        return;
    }
    store.setBool(settledKey, true);
    if (!fresh(testing) || store.contains("sidebar") || store.contains("manner")) {
        return;
    }
    if (InstallState::ranBefore(folder) || anyTracePresent(store, kSidebarTraces)) {
        store.setBool("sidebar", false);
    }
}

bool Retired::honoured() noexcept {
    return gHonouredOverride.value_or(Store::testing());
}

void Retired::setHonouredForTests(std::optional<bool> overrideValue) noexcept {
    gHonouredOverride = overrideValue;
}

bool Retired::on(std::string_view key, const PrefsStore& store) {
    if (!honoured()) {
        return true;
    }
    return store.getBool(key).value_or(true);
}

bool Retired::off(std::string_view key, const PrefsStore& store) {
    if (!honoured()) {
        return false;
    }
    return store.getBool(key).value_or(false);
}

} // namespace search::core
