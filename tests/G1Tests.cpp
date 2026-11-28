#include "core/DesignTokens.hpp"
#include "core/FileWatcher.hpp"
#include "core/InstallState.hpp"
#include "core/Preferences.hpp"
#include "core/PrefsStore.hpp"
#include "core/SettingsIndex.hpp"
#include "core/Store.hpp"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            std::cerr << "CHECK failed at " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {

std::string readFileString(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

struct ScopedEnv {
    std::wstring name;
    explicit ScopedEnv(const wchar_t* k, const wchar_t* v) : name(k) {
        SetEnvironmentVariableW(k, v);
    }
    ~ScopedEnv() {
        SetEnvironmentVariableW(name.c_str(), nullptr);
    }
};

} // namespace

int main() {
    using namespace search::core;

    const auto root = std::filesystem::temp_directory_path() /
                      (L"search-g1-tests-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);

    // -----------------------------------------------------------------------
    // G1.1: Store & Disk
    // -----------------------------------------------------------------------
    {
        CHECK(Store::sanitizeWorld("") == "test");
        CHECK(Store::sanitizeWorld("1") == "test");
        CHECK(Store::sanitizeWorld("test") == "test");
        CHECK(Store::sanitizeWorld("My_World-01!") == "myworld-01");
        CHECK(Store::testing());

        ScopedEnv probeEnv(L"SEARCH_PROBE", L"Agent_One!");
        ScopedEnv rootEnv(L"SEARCH_TEST_ROOT", root.c_str());
        CHECK(Store::world() == std::optional<std::string>("agentone"));
        CHECK(Store::folder() == (root / L"Search (agentone)"));
        CHECK(Store::file(L"prefs.json") == (root / L"Search (agentone)" / L"prefs.json"));
    }

    {
        const auto target = root / L"session.json";
        std::atomic<bool> slowStarted{false};
        std::atomic<bool> releaseSlow{false};

        Disk::write(target, false, [&]() -> std::optional<std::string> {
            slowStarted.store(true);
            while (!releaseSlow.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return std::string("{\"tabs\":[\"stale\"]}");
        });

        while (!slowStarted.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }

        Disk::write(target, true, []() -> std::optional<std::string> {
            return std::string("{\"tabs\":[\"fresh\"]}");
        });
        releaseSlow.store(true);
        Disk::drain();

        CHECK(std::filesystem::exists(target));
        CHECK(readFileString(target) == "{\"tabs\":[\"fresh\"]}");

        int tempCount = 0;
        for (const auto& entry : std::filesystem::directory_iterator(root)) {
            if (entry.path().extension() == L".writing") ++tempCount;
        }
        CHECK(tempCount == 0);
    }

    {
        const auto target = root / L"ephemeral.json";
        Disk::write(target, false, []() -> std::optional<std::string> {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            return std::string("{\"v\":1}");
        });
        Disk::remove(target);
        Disk::drain();
        CHECK(!std::filesystem::exists(target));
    }

    {
        const auto bad = root / L"bookmarks.json";
        {
            std::ofstream out(bad, std::ios::binary);
            out << "{corrupt json";
        }
        const auto moved = Store::quarantine(bad);
        CHECK(moved.has_value());
        CHECK(!std::filesystem::exists(bad));
        CHECK(std::filesystem::exists(*moved));
        CHECK(moved->filename().wstring().find(L"bookmarks.unreadable-") == 0);
        CHECK(readFileString(*moved) == "{corrupt json");
        CHECK(!Store::quarantine(bad).has_value());
    }

    // -----------------------------------------------------------------------
    // G1.2: Non-Destructive PrefsStore
    // -----------------------------------------------------------------------
    {
        const auto prefsFile = root / L"prefs.json";
        // Seed with an unknown future key and a wrong-typed value
        {
            std::ofstream out(prefsFile, std::ios::binary);
            out << R"({"future.feature": "v2-only", "sidebar.width": 9999, "look": 123})";
        }

        PrefsStore store(prefsFile);
        CHECK(store.contains("future.feature"));
        CHECK(store.getString("future.feature") == std::optional<std::string>("v2-only"));
        CHECK(store.getDouble("sidebar.width") == std::optional<double>(9999.0));
        // Type mismatch returns nullopt without destroying the stored entry
        CHECK(!store.getString("look").has_value());
        CHECK(!store.contains("untouched.default"));

        // Writing an unrelated key preserves future.feature and look: 123 verbatim
        store.setBool("shield", false);
        store.setStringArray("tabs.awakeSites", {"mail.google.com", "github.com"});
        store.flush();

        PrefsStore reloaded(prefsFile);
        CHECK(reloaded.getBool("shield") == std::optional<bool>(false));
        CHECK(reloaded.getString("future.feature") == std::optional<std::string>("v2-only"));
        CHECK(reloaded.getInt("look") == std::optional<int>(123));
        const auto sites = reloaded.getStringArray("tabs.awakeSites");
        CHECK(sites.has_value() && sites->size() == 2 && (*sites)[0] == "mail.google.com");

        // External edit picked up cleanly by reload()
        {
            std::ofstream out(prefsFile, std::ios::binary);
            out << R"({"future.feature": "v2-only", "shield": true})";
        }
        CHECK(reloaded.reload());
        CHECK(reloaded.boolOr("shield") == true);
        CHECK(!reloaded.reload()); // No change -> false

        // Remove key
        reloaded.remove("shield");
        reloaded.flush();
        PrefsStore afterRemove(prefsFile);
        CHECK(!afterRemove.contains("shield"));
        CHECK(afterRemove.getString("future.feature") == std::optional<std::string>("v2-only"));
    }

    {
        // Corrupt prefs.json gets quarantined on load rather than crashing or losing trace
        const auto badPrefs = root / L"bad-prefs.json";
        {
            std::ofstream out(badPrefs, std::ios::binary);
            out << "[1, 2, 3]"; // Not an object
        }
        PrefsStore recovered(badPrefs);
        CHECK(!std::filesystem::exists(badPrefs));
        CHECK(!recovered.contains("anything"));
    }

    // -----------------------------------------------------------------------
    // G1.3: DesignTokens enums, InstallState, SidebarDefault, and Retired
    // -----------------------------------------------------------------------
    {
        using namespace search::design;
        CHECK(lookFromString(toString(Look::Dark)) == Look::Dark);
        CHECK(glyphFromString(toString(Glyph::Letters)) == Glyph::Letters);
        CHECK(peekClickFromString(toString(PeekClick::OptionCommand)) == PeekClick::OptionCommand);
        CHECK(tabLifeFromInt(12) == TabLife::HalfDay);
        CHECK(!tabLifeFromInt(99).has_value());
        CHECK(newTabPlaceFromString(toString(NewTabPlace::End)) == NewTabPlace::End);
        CHECK(downloadsOpeningFromString(toString(DownloadsOpening::Panel)) == DownloadsOpening::Panel);
        CHECK(sidebarPositionFromString(toString(SidebarPosition::Right)) == SidebarPosition::Right);
        CHECK(addressWidthFromString(toString(AddressWidth::Medium)) == AddressWidth::Medium);
        CHECK(addressPlaceFromString(toString(AddressPlace::Page)) == AddressPlace::Page);
        CHECK(glassStyleFromString(toString(GlassStyle::Liquid)) == GlassStyle::Liquid);
        CHECK(fastPagesFromString(toString(FastPages::OnPower)) == FastPages::OnPower);
        CHECK(floatStyleFromString(toString(FloatStyle::System)) == FloatStyle::System);
        CHECK(webmailFromString(toString(Webmail::Proton)) == Webmail::Proton);
    }

    {
        // Fresh install: no session files, no traces
        const auto freshDir = root / L"fresh-install";
        std::filesystem::create_directories(freshDir, ec);
        PrefsStore freshStore(freshDir / L"prefs.json");
        InstallState::settle(freshStore, freshDir);
        InstallState::settleLittleLinks(freshStore, freshDir);
        SidebarDefault::settle(freshStore, false, freshDir);

        CHECK(InstallState::isNew(freshStore));
        CHECK(freshStore.getBool(InstallState::littleKey) == std::optional<bool>(true));
        CHECK(!freshStore.contains("sidebar")); // Fresh user keeps default (true) without writing it
        CHECK(SidebarDefault::fresh(false) == true);
        CHECK(SidebarDefault::fresh(true) == false);
    }

    {
        // Existing install detected via session.json -> keeps top strip & littleLinks=false
        const auto existingDir = root / L"existing-install";
        std::filesystem::create_directories(existingDir, ec);
        {
            std::ofstream out(existingDir / L"session.json", std::ios::binary);
            out << "{}";
        }
        PrefsStore existingStore(existingDir / L"prefs.json");
        InstallState::settle(existingStore, existingDir);
        InstallState::settleLittleLinks(existingStore, existingDir);
        SidebarDefault::settle(existingStore, false, existingDir);

        CHECK(!InstallState::isNew(existingStore));
        CHECK(existingStore.getBool(InstallState::littleKey) == std::optional<bool>(false));
        CHECK(existingStore.getBool("sidebar") == std::optional<bool>(false));
    }

    {
        // Retired switches: fixed when honoured=false, read from store when honoured=true
        PrefsStore retiredStore(root / L"retired.json");
        retiredStore.setBool("sidebar.player", false);
        retiredStore.setBool("tabs.give", true);

        Retired::setHonouredForTests(false);
        CHECK(Retired::on("sidebar.player", retiredStore) == true);
        CHECK(Retired::off("tabs.give", retiredStore) == false);

        Retired::setHonouredForTests(true);
        CHECK(Retired::on("sidebar.player", retiredStore) == false);
        CHECK(Retired::off("tabs.give", retiredStore) == true);
        Retired::setHonouredForTests(std::nullopt);
    }

    // -----------------------------------------------------------------------
    // G1.4: Typed Preferences, clamping, non-destructive reread & FileWatcher
    // -----------------------------------------------------------------------
    {
        const auto prefDir = root / L"typed-prefs";
        std::filesystem::create_directories(prefDir, ec);
        const auto prefPath = prefDir / L"prefs.json";
        {
            std::ofstream out(prefPath, std::ios::binary);
            out << R"({"future.flag": true, "sidebar.width": 9999, "look": "future-theme", "sidebar": true})";
        }

        PrefsStore store(prefPath);
        Preferences prefs(store, prefDir);

        // Out-of-range sideWidth clamps in memory; unknown look falls back to System
        CHECK(prefs.sideWidth() == static_cast<double>(search::design::Metrics::sideMax));
        CHECK(prefs.look() == search::design::Look::System);
        CHECK(prefs.sidebar() == true);

        // Computed helpers
        prefs.setBookmarksBar(true);
        prefs.setBookmarksInSidebar(true);
        CHECK(prefs.sideBookmarks() == true);
        prefs.setAddressLine(true);
        prefs.setAddressPlace(search::design::AddressPlace::Page);
        CHECK(prefs.toolbar() == true);
        CHECK(prefs.rowHelmDoors() == 0);

        store.flush();

        // Raw out-of-range/unknown values from newer versions must remain untouched on disk
        PrefsStore verifyRaw(prefPath);
        CHECK(verifyRaw.getBool("future.flag") == std::optional<bool>(true));
        CHECK(verifyRaw.getDouble("sidebar.width") == std::optional<double>(9999.0));
        CHECK(verifyRaw.getString("look") == std::optional<std::string>("future-theme"));

        // Live FileWatcher reload
        std::atomic<int> notifications{0};
        const auto tok = prefs.addObserver([&]() { notifications.fetch_add(1); });
        CHECK(prefs.followFile());

        // Write updated prefs externally via a separate temp file + MoveFileExW (simulating external edit)
        const auto tmpExt = prefDir / L"prefs.ext.tmp";
        {
            std::ofstream out(tmpExt, std::ios::binary);
            out << R"({"future.flag": true, "sidebar": true, "look": "dark", "sidebar.roomy": true})";
        }
        MoveFileExW(tmpExt.c_str(), prefPath.c_str(), MOVEFILE_REPLACE_EXISTING);

        for (int i = 0; i < 40 && notifications.load() == 0; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        prefs.stopFollowing();
        prefs.removeObserver(tok);

        CHECK(notifications.load() >= 1);
        CHECK(prefs.look() == search::design::Look::Dark);
        CHECK(prefs.roomyTabs() == true);
        CHECK(prefs.sideRow() == 36.0);
    }

    // -----------------------------------------------------------------------
    // G1.5: Full SettingsIndex (search, applies(), merged controls, LikeArc)
    // -----------------------------------------------------------------------
    {
        using namespace search::settings;

        CHECK(!SettingsIndex::groups().empty());
        CHECK(!SettingsIndex::items().empty());
        CHECK(SettingsIndex::group("memory") != nullptr);
        CHECK(SettingsIndex::group("developer") != nullptr);
        CHECK(SettingsIndex::group("extensions") != nullptr);
        CHECK(SettingsIndex::item("tabs.sleep") != nullptr);
        CHECK(SettingsIndex::item("tabs.sleep")->page() == Page::Tabs);
        CHECK(SettingsIndex::item("window.glass.style") != nullptr);
        CHECK(SettingsIndex::item("tabs.liquid") != nullptr);
        CHECK(SettingsIndex::item("passkeys") != nullptr);
        CHECK(SettingsIndex::item("extensions.sites") != nullptr);
        CHECK(SettingsIndex::item("extensions.sites")->page() == Page::Extensions);
        CHECK(SettingsIndex::item("translate.target") != nullptr);

        // Search: multi-word & keyword matching
        const auto darkHits = SettingsIndex::find("dusk dark");
        CHECK(!darkHits.empty());
        bool foundDusk = false;
        for (const auto* it : darkHits) {
            if (it->id == "pages.dusk") foundDusk = true;
        }
        CHECK(foundDusk);

        // Single-letter search matches only word starts (never random mid-word 'z')
        const auto zHits = SettingsIndex::find("z");
        CHECK(!zHits.empty());
        bool foundZoom = false;
        for (const auto* it : zHits) {
            if (it->id == "pageZoom") foundZoom = true;
        }
        CHECK(foundZoom);

        // Empty / whitespace returns nothing
        CHECK(SettingsIndex::find("   ").empty());

        // applies() dependency gating
        const auto idxDir = root / L"settings-idx";
        std::filesystem::create_directories(idxDir, ec);
        PrefsStore idxStore(idxDir / L"prefs.json");
        Preferences idxPrefs(idxStore, idxDir);

        idxPrefs.setLook(search::design::Look::Light);
        idxPrefs.setDarkensPages(false);
        CHECK(!SettingsIndex::applies(*SettingsIndex::item("pages.dusk"), idxPrefs));
        idxPrefs.setDarkensPages(true);
        CHECK(SettingsIndex::applies(*SettingsIndex::item("pages.dusk"), idxPrefs));

        idxPrefs.setSidebar(false);
        CHECK(!SettingsIndex::applies(*SettingsIndex::item("layout.cards"), idxPrefs));
        CHECK(SettingsIndex::applies(*SettingsIndex::item("toolbar.left"), idxPrefs));

        idxPrefs.setSidebar(true);
        idxPrefs.setBookmarksBar(true);
        CHECK(SettingsIndex::applies(*SettingsIndex::item("bookmarks.side"), idxPrefs));
        CHECK(!SettingsIndex::applies(*SettingsIndex::item("profiles.oneWindow"), idxPrefs, false));
        CHECK(SettingsIndex::applies(*SettingsIndex::item("profiles.oneWindow"), idxPrefs, true));

        // Backfilled keys & SettingsIndex rows: passkeys, translate.target, links.ask.last, window.glass.style
        idxPrefs.setPasskeys(false);
        CHECK(!idxPrefs.passkeys());
        idxPrefs.setTranslateTarget("fr");
        CHECK(idxPrefs.translateTarget() == "fr");
        idxPrefs.setLinkChoices({{"example.com", "space-1"}});
        CHECK(idxPrefs.linkChoices().size() == 1);
        CHECK(!SettingsIndex::applies(*SettingsIndex::item("window.glass.style"), idxPrefs));
        idxPrefs.setGlass(true);
        CHECK(SettingsIndex::applies(*SettingsIndex::item("window.glass.style"), idxPrefs));

        // Merged controls & LikeArc preset + undo
        SettingsIndex::setTabsLayout(idxPrefs, TabsLayout::Top);
        CHECK(SettingsIndex::tabsLayout(idxPrefs) == TabsLayout::Top);
        CHECK(!idxPrefs.sidebar());

        LikeArc arc;
        CHECK(!arc.looksLikeArc(idxPrefs));
        const auto changed = arc.setUp(idxPrefs);
        CHECK(!changed.empty());
        CHECK(arc.looksLikeArc(idxPrefs));
        CHECK(arc.undoable(idxPrefs));

        arc.undo(idxPrefs);
        CHECK(SettingsIndex::tabsLayout(idxPrefs) == TabsLayout::Top);
        CHECK(!arc.undoable(idxPrefs));

        // G1 parity checks: Mac key schemas, home.theme validation, screenshots/translateAlways, tabs.liquid & inspection helpers
        idxPrefs.setHomeTheme("openRoad");
        CHECK(idxPrefs.homeTheme() == "off");
        idxPrefs.setHomeTheme("invalid-future-theme");
        CHECK(idxPrefs.homeTheme() == "off");
        idxPrefs.setHomeTheme("gradient");
        CHECK(idxPrefs.homeTheme() == "gradient");

        idxPrefs.setScreenshotsInDownloads(true);
        CHECK(idxPrefs.screenshotsInDownloads());
        idxPrefs.setTranslateAlways({"fr", "es", "fr"});
        CHECK(idxPrefs.translateAlways().size() == 2);
        idxPrefs.setKeywords({{"id-1", "yt", "https://youtube.com/results?search_query=%s"}});
        idxPrefs.setSpaceRoutes({{"github.com", "space-work"}});
        idxPrefs.setInstallsUpdates(false);
        idxStore.flush();
        CHECK(idxStore.contains("spaces.links.rules"));
        CHECK(idxStore.getBool("update.install") == std::optional<bool>(false));
        CHECK(!idxPrefs.developerLocal()); // Store::testing() default is false
        CHECK(SettingsIndex::item("downloads.screenshots") != nullptr);

        idxPrefs.setSidebar(true);
        idxPrefs.setSideIcons(true);
        CHECK(!SettingsIndex::applies(*SettingsIndex::item("tabs.liquid"), idxPrefs));
        idxPrefs.setSideIcons(false);
        CHECK(SettingsIndex::applies(*SettingsIndex::item("tabs.liquid"), idxPrefs));

        CHECK(SettingsIndex::apply("pins.keep", "false", idxPrefs));
        CHECK(!SettingsIndex::pinsKeepSite(idxPrefs));
        CHECK(SettingsIndex::values(idxPrefs).at("pins.keep") == "false");
        CHECK(SettingsIndex::describe(*SettingsIndex::item("extensions.sites")).page == "Extensions");
        static_assert(static_cast<int>(Page::Extensions) < static_cast<int>(Page::Keyboard));
    }

    std::filesystem::remove_all(root, ec);
    std::cout << "All G1 tests passed.\n";
    return 0;
}
