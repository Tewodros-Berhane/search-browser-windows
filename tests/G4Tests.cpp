#include "core/Address.hpp"
#include "core/AddressCommands.hpp"
#include "core/Bookmarks.hpp"
#include "core/Engine.hpp"
#include "core/Fuzzy.hpp"
#include "core/History.hpp"
#include "core/HomeTheme.hpp"
#include "core/InternalPages.hpp"
#include "core/Preferences.hpp"
#include "core/PrefsStore.hpp"
#include "core/Store.hpp"
#include "engine/FaviconStore.hpp"
#include "engine/OmniboxController.hpp"
#include "engine/TabManager.hpp"
#include "ui/BookmarksBar.hpp"
#include "ui/HomeView.hpp"
#include "ui/InternalPageView.hpp"
#include "ui/OmniboxOverlay.hpp"

#include <chrono>
#include <cmath>
#include <cstring>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unordered_map>

#define CHECK(expr)                                                              \
    do {                                                                         \
        if (!(expr)) {                                                           \
            std::cerr << "CHECK failed at " << __FILE__ << ":" << __LINE__      \
                      << ": " << #expr << "\n";                                  \
            return 1;                                                            \
        }                                                                        \
    } while (false)

using namespace search::core;

namespace {

int testAddress() {
    // Public HTTPS upgrade vs local/LAN/RFC1918 HTTP default
    CHECK(Address::url("example.com") == "https://example.com");
    CHECK(Address::url("localhost:3000/app") == "http://localhost:3000/app");
    CHECK(Address::url("mybox.local/status") == "http://mybox.local/status");
    CHECK(Address::url("127.0.0.1:8080") == "http://127.0.0.1:8080");
    CHECK(Address::url("192.168.1.5") == "http://192.168.1.5");
    CHECK(Address::url("10.0.0.2/api") == "http://10.0.0.2/api");
    CHECK(Address::url("172.16.4.1") == "http://172.16.4.1");
    CHECK(Address::url("172.32.4.1") == "https://172.32.4.1");
    CHECK(Address::url("[::1]:5173/test") == "http://[::1]:5173/test");
    CHECK(Address::url("about:blank") == "about:blank");
    CHECK(Address::url("search://history") == "search://history");

    // Non-URL queries & rejects
    CHECK(!Address::url("what is 1.2.3").has_value());
    CHECK(!Address::url("hello world").has_value());
    CHECK(!Address::url("user@example.com").has_value());
    CHECK(!Address::url("javascript:alert(1)").has_value());
    CHECK(!Address::url("http://").has_value());
    CHECK(!Address::url("http://:80").has_value());
    CHECK(!Address::url("[::1]garbage").has_value());
    CHECK(!Address::url("[::1]:abc").has_value());
    CHECK(!Address::url("https://example.com/\tbad").has_value());
    CHECK(Address::url("ABOUT:blank") == "about:blank");
    CHECK(!Address::sameSite("https://foo.github.io/a", "https://bar.github.io/b"));

    // Reachable & editable round-trip & withoutWWW / pretty
    CHECK(Address::reachable("http://0.0.0.0:8000/home") == "http://localhost:8000/home");
    CHECK(Address::editable("https://example.com/") == "example.com");
    CHECK(Address::editable("http://example.com/a") == "http://example.com/a");
    CHECK(Address::editable("http://localhost:3000/") == "localhost:3000");
    CHECK(Address::withoutWWW("WWW.github.com/org") == "github.com/org");
    CHECK(Address::pretty("https://www.reddit.com/r/cpp") == "reddit.com/r/cpp");
    CHECK(Address::sameSite("https://docs.example.co.uk/a", "https://search.example.co.uk/b"));
    CHECK(!Address::sameSite("https://a.com", "https://b.com"));

    // External app scheme + regular file path
    const auto ext = Address::otherApp("ssh://host.example", [](std::string_view, std::string_view s) {
        return s == "ssh";
    });
    CHECK(ext == "ssh://host.example");
    CHECK(!Address::otherApp("https://host.example", [](std::string_view, std::string_view) { return true; }).has_value());

    const auto tmpFile = std::filesystem::temp_directory_path() / "search_g4_addr_test.txt";
    {
        std::ofstream out(tmpFile);
        out << "ok";
    }
    const auto fUrl = Address::fileUrl(tmpFile.string());
    CHECK(fUrl.has_value() && fUrl->starts_with("file:///"));
    std::error_code ec;
    std::filesystem::remove(tmpFile, ec);
    return 0;
}

int testFuzzy() {
    CHECK(Fuzzy::startsWord("git", "open github now"));
    CHECK(!Fuzzy::startsWord("hub", "open github now"));
    CHECK(Fuzzy::abbreviates("gh", "github"));
    CHECK(!Fuzzy::abbreviates("hg", "github"));

    // Edit budget rules (<4 = 0, 4..7 = 1, >=8 = 2)
    CHECK(!Fuzzy::nearly("gti", "github"));
    CHECK(Fuzzy::nearly("gthb", "github") == false); // 2 edits on 4-char word
    CHECK(Fuzzy::nearly("gtih", "gith") == true);     // transposition on 4-char word
    CHECK(Fuzzy::nearly("gihub", "github"));          // 1 deletion on 5-char word
    CHECK(Fuzzy::nearly("develper", "developer"));    // 1 edit on 8-char word

    const auto wordsExact = Fuzzy::splitWordsLower("git browser");
    CHECK(Fuzzy::match(wordsExact, "search browser on github") == 1);
    const auto wordsTypo = Fuzzy::splitWordsLower("gihub broser");
    CHECK(Fuzzy::match(wordsTypo, "search browser on github") == 0);
    return 0;
}

int testEngineSiteSearchKeywordSuggest() {
    CHECK(EngineHelper::written("duckduckgo.com/?q={searchTerms}") == "https://duckduckgo.com/?q=%s");
    CHECK(EngineHelper::accepts("https://kagi.com/search?q=%s"));
    CHECK(!EngineHelper::accepts("https://%s.com/search"));
    const auto q = EngineHelper::searchUrl("c++20 & ranges", "https://www.google.com/search?q=%s");
    CHECK(q == "https://www.google.com/search?q=c%2B%2B20%20%26%20ranges");

    // Keywords
    const std::vector<search::models::Keyword> kws{
        {"1", "cpp", "https://en.cppreference.com/mwiki/index.php?search=%s"},
    };
    const auto kwHit = KeywordMatcher::match("cpp std::expected", kws);
    CHECK(kwHit.has_value() && kwHit->second == "std::expected");
    CHECK(!KeywordMatcher::match("cpp   ", kws).has_value());
    CHECK(!KeywordMatcher::problem("md", "developer.mozilla.org/search?q=%s", kws).has_value());
    CHECK(KeywordMatcher::problem("cpp", "https://a.com/%s", kws).has_value());

    // Zero-AI built-in SiteSearch check
    for (const auto& bi : SiteSearch::builtIn()) {
        CHECK(bi.host != "chatgpt.com" && bi.host != "claude.ai" && bi.host != "perplexity.ai");
    }

    // OpenSearch XML + FIFO search-sites.json persistence
    const auto sitesPath = std::filesystem::temp_directory_path() / "search_g4_sites_test.json";
    std::error_code ec;
    std::filesystem::remove(sitesPath, ec);
    const auto parsed = SiteSearch::parseOpenSearchXml(
        R"(<OpenSearchDescription><ShortName>ArchWiki</ShortName><Url type="text/html" template="https://wiki.archlinux.org/index.php?search={searchTerms}&amp;title=Special%3ASearch{optional?}"/></OpenSearchDescription>)");
    CHECK(parsed.has_value() && parsed->name == "ArchWiki");
    CHECK(parsed->templateUrl == "https://wiki.archlinux.org/index.php?search=%s&title=Special%3ASearch");

    SiteSearch sites(sitesPath);
    CHECK(sites.adopt("wiki.archlinux.org", parsed->templateUrl));
    CHECK(!sites.adopt("evil.example", "https://attacker.com/?q=%s")); // cross-site reject
    const auto matched = sites.match("wiki.arch", true, kws);
    CHECK(matched.has_value() && matched->host == "wiki.archlinux.org");
    sites.flush();

    // Habit override (>=10 visits && >=3x)
    const auto byAlias = sites.match("y", true, kws);
    CHECK(!byAlias.has_value()); // < 2 chars
    const auto ytMatch = sites.match("yo", true, kws, [](const std::vector<SearchSite>& pool) {
        std::unordered_map<std::string, int> v;
        for (const auto& s : pool) v[s.host] = (s.host == "youtube.com") ? 20 : 1;
        return v;
    });
    CHECK(ytMatch.has_value() && ytMatch->host == "youtube.com");

    // Past searches
    const auto past = SiteSearch::pastSearches(
        "https://www.google.com/search?q=%s",
        {"https://www.google.com/search?q=c%2B%2B+modules", "https://www.google.com/search?q=C%2B%2B+Modules",
         "https://www.google.com/search?q=win32+dcomp"});
    CHECK(past.size() == 2 && past[0] == "c++ modules" && past[1] == "win32 dcomp");
    sites.forget();
    search::core::Disk::drain();

    // EngineSuggest privacy gate & JSON parse
    CHECK(EngineSuggest::sendable("win32 direct2d tutorial"));
    CHECK(!EngineSuggest::sendable("example.com"));
    CHECK(!EngineSuggest::sendable("mailto:user@example.com"));
    CHECK(!EngineSuggest::sendable("/etc/passwd"));
    CHECK(!EngineSuggest::sendable("token abcd1234efgh5678"));
    const auto sugg = EngineSuggest::parse(R"(["rust", ["Rust", "rust lang", "rustup", "rust cargo"]])", "rust");
    CHECK(sugg.size() == 3 && sugg[0] == "rust lang" && sugg[2] == "rust cargo");
    return 0;
}

int testAddressCommands() {
    const AddressCommands::Availability avail{true, true, true};
    const auto exact = AddressCommands::matching("History", avail);
    CHECK(exact.has_value() && exact->kind == AddressCommand::Kind::History);
    CHECK(exact->internalUrl() == "search://history");

    const auto nearCmd = AddressCommands::matchNear("settng", avail);
    CHECK(nearCmd.has_value() && nearCmd->kind == AddressCommand::Kind::Settings);

    const auto list = AddressCommands::listed("appearance", avail);
    CHECK(!list.empty() && list[0].internalUrl() == "search://settings/appearance");

    // Verify AI commands do not exist
    CHECK(AddressCommands::listed("summarize", avail).empty());
    CHECK(AddressCommands::listed("ask about", avail).empty());
    return 0;
}

int testHistory() {
    const auto histPath = std::filesystem::temp_directory_path() / "search_g4_hist_test.json";
    std::error_code ec;
    std::filesystem::remove(histPath, ec);
    const double now = History::currentUnixSeconds();
    {
        History h(histPath);
        h.record("https://www.github.com/torvalds/linux", "Linux Kernel", now - 60.0);
        h.record("https://www.github.com/torvalds/linux", "", now);
        // Should credit homepage github.com silently and exclude untitled homepage from everything()
        CHECK(h.count() == 2);
        const auto all = h.everything();
        CHECK(all.size() == 1 && all[0].title == "Linux Kernel" && all[0].count == 2);

        // Completion check on visited root vs known (handles both www and non-www candidates)
        const auto sugs = h.suggestions("git", 5, now);
        CHECK(!sugs.empty());
        const auto comp = History::completion("git", sugs);
        CHECK(comp.has_value());
        CHECK(*comp == "hub.com");
        CHECK(History::completion("z", sugs) == std::nullopt);
        CHECK(History::completion("w", sugs) == "ww.github.com");
        const auto sugs1 = h.suggestions("g", 5, now);
        CHECK(!sugs1.empty() && History::completion("g", sugs1) == "ithub.com");

        // Zero-AI known sites
        for (const auto& [kHost, kTitle] : History::knownSites()) {
            CHECK(kHost != "claude.ai" && kHost != "chatgpt.com");
        }
        h.flush(now);
    }

    // Reload from Apple-epoch disk file
    {
        History reloaded(histPath);
        CHECK(reloaded.count() == 2);
        const auto vCounts = reloaded.visitsTo({"github.com", "github.com/torvalds"});
        CHECK(vCounts.at("github.com") == 4); // 2 deep + 2 homepage credits
        CHECK(vCounts.at("github.com/torvalds") == 2);
        CHECK(reloaded.visitsTo({"github.com/tor"}).at("github.com/tor") == 0);
        reloaded.retitle("https://www.github.com/torvalds/linux", "Linux");
        reloaded.retitle("https://www.github.com/torvalds/linux", "Linux Kernel");
        const auto sugsAfterRetitle = reloaded.suggestions("linux", 3, now);
        CHECK(!sugsAfterRetitle.empty() && sugsAfterRetitle[0].score < 10.0);
        reloaded.clearAll();
        Disk::drain();
    }
    return 0;
}

int testBookmarksHomeAndInternalPages() {
    const auto bmPath = std::filesystem::temp_directory_path() / "search_g4_bm_test.json";
    const auto prefsPath = std::filesystem::temp_directory_path() / "search_g4_bm_prefs.json";
    std::error_code ec;
    std::filesystem::remove(bmPath, ec);
    std::filesystem::remove(prefsPath, ec);

    PrefsStore ps(prefsPath);
    Bookmarks bm(bmPath, &ps);

    // Home tiles cap 12, duplicate reject, bidi clean, empty matches
    for (int i = 0; i < 14; ++i) {
        bm.addTile("Site " + std::to_string(i), "https://site" + std::to_string(i) + ".example");
    }
    CHECK(bm.tiles().size() == Bookmarks::maxHomeTiles);
    CHECK(!bm.addTile("Dup Site 0", "https://site0.example"));
    CHECK(Bookmarks::cleanTileName("A\xE2\x80\xAE" "B\t\tC") == "AB C");
    CHECK(bm.matches("").empty());
    CHECK(!bm.addTile("Bad", "ftp://files.example"));

    // Netscape HTML import + Personal Toolbar flattening + withdraw
    const std::string html = R"(
<!DOCTYPE NETSCAPE-Bookmark-file-1>
<DL><p>
  <DT><H3 PERSONAL_TOOLBAR_FOLDER="true">Bookmarks Bar</H3>
  <DL><p>
    <DT><A HREF="https://docs.rs/">Docs.rs &amp; Rust</A>
  </DL><p>
  <DT><H3>Work</H3>
  <DL><p>
    <DT><A HREF="https://linear.app/">Linear</A>
  </DL><p>
</DL><p>
)";
    const auto rep = bm.importNetscapeHtml(html, "Chrome");
    CHECK(rep.importedCount == 2);
    CHECK(bm.containsUrl("https://docs.rs/"));
    const auto res = bm.places("docs", 3);
    CHECK(!res.found.empty() && res.found[0].score >= 2);
    CHECK(bm.withdrawImport("Chrome") == 2);
    CHECK(!bm.containsUrl("https://docs.rs/"));
    bm.clearAll();
    Disk::drain();
    std::filesystem::remove(prefsPath, ec);

    // HomeTheme gradient & dark 0.42 scaling
    const auto bg = HomeTheme::resolve("gradient:dusk", "", std::nullopt, true);
    CHECK(bg.kind == HomeThemeKind::Gradient && bg.preset == GradientPreset::Dusk);
    CHECK(bg.colorA.r < 0.5f && bg.angleDeg == 150.0);
    CHECK(!HomeTheme::isBehind("off", std::nullopt));
    CHECK(HomeTheme::isBehind("solid", std::nullopt));

    // InternalPages routing & AI rejection
    const auto histPage = InternalPage::parse("search://history");
    CHECK(histPage && histPage->kind == InternalPageKind::History && histPage->title() == "History");
    const auto setPage = InternalPage::parse("search://settings/shortcuts");
    CHECK(setPage && setPage->url() == "search://settings/keyboard");
    CHECK(!InternalPage::parse("search://settings/ai").has_value());
    return 0;
}

int testFaviconStore() {
    using namespace search::engine;
    const auto iconsDir = std::filesystem::temp_directory_path() / "search_g4_icons_test";
    std::error_code ec;
    std::filesystem::remove_all(iconsDir, ec);

    // Keying & dark/light candidate ranking
    CHECK(FaviconStore::siteKey("https://Example.COM:443/docs") == "example.com");
    CHECK(FaviconStore::siteKey("http://localhost:3000/app") == "localhost:3000");
    CHECK(FaviconStore::pageKey("https://example.com") == "/");

    const std::vector<IconLinkCandidate> cands{
        {"/light.png", "icon", "32x32", "image/png", "(prefers-color-scheme: light)"},
        {"/dark.png", "icon", "48x48", "image/png", "(prefers-color-scheme: dark)"},
        {"/small.png", "icon", "16x16", "image/png", ""},
        {"/icon.svg", "icon", "any", "image/svg+xml", ""},
    };
    const auto darkRanked = FaviconStore::rankCandidates(cands, "https://example.com/a", true);
    CHECK(!darkRanked.empty() && darkRanked[0] == "https://example.com/dark.png");
    for (const auto& u : darkRanked) {
        CHECK(u.find("/light.png") == std::string::npos);
    }

    // SVG JS-free D2D rasterization -> 64x64 PNG + BGRA
    const std::string svgStr =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32"><rect width="32" height="32" fill="#2266cc"/></svg>)";
    const std::vector<uint8_t> svgBytes(svgStr.begin(), svgStr.end());
    const auto svgDec = FaviconStore::decodeToSquare64(svgBytes, "image/svg+xml", false);
    CHECK(svgDec.has_value() && svgDec->width == 64 && svgDec->height == 64);
    CHECK(svgDec->bgraPremul.size() == 64u * 64u * 4u);

    {
        FaviconStore store(iconsDir);
        CHECK(store.storeIconBytes("https://example.com/docs/intro", "https://example.com/icon.svg",
                                   svgBytes, "image/svg+xml", true, false));
        // Nearest lookup matches root /docs and strips www
        const auto hit = store.cachedIcon("https://www.example.com/docs/other", true, false);
        CHECK(hit.has_value() && hit->width == 64);

        // Private (shy) isolation
        CHECK(store.storeIconBytes("https://secret.test/", "https://secret.test/a.svg",
                                   svgBytes, "image/svg+xml", false, true));
        CHECK(store.cachedIcon("https://secret.test/", false, true).has_value());
        store.forgetShy();
        CHECK(!store.cachedIcon("https://secret.test/", false, true).has_value());
        store.flush();
    }

    // Reopen from disk pages.json + .png
    {
        FaviconStore reloaded(iconsDir);
        CHECK(reloaded.pageCount() == 1);
        const auto hitDisk = reloaded.cachedIcon("https://example.com/docs/intro", true, false);
        CHECK(hitDisk.has_value() && hitDisk->width == 64);
        reloaded.clearAll();
        Disk::drain();
    }
    return 0;
}

int testOmniboxAndTabManagerIntegration() {
    using namespace search::engine;
    const auto dir = std::filesystem::temp_directory_path() / "search_g4_omni_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    PrefsStore ps(dir / "prefs.json");
    Preferences prefs(ps, dir);
    History hist(dir / "history.json");
    Bookmarks bm(dir / "bookmarks.json", &ps);
    SiteSearch sites(dir / "search-sites.json");
    FaviconStore icons(dir / "icons");

    const double now = History::currentUnixSeconds();
    hist.record("https://docs.rs/tokio", "Tokio - Rust", now - 30.0);
    hist.record("https://www.google.com/search?q=c%2B%2B20", "c++20 - Google", now - 10.0);
    bm.add("Rust Book", "https://doc.rust-lang.org/book/");

    TabManager tabs(prefs);
    tabs.setDataStores(&hist, &bm, &sites, &icons);
    const uint64_t blankId = tabs.newTab();
    CHECK(tabs.activeTab()->isBlank());

    OmniboxController omni(prefs, tabs, &hist, &bm, &sites);
    CHECK(omni.mode() == OmniboxController::FieldMode::Blank);

    // Commands at index 0 + Return executes
    omni.setTyped("settings", false, false);
    CHECK(!omni.offers().empty() && omni.offers()[0].isCommand());
    const auto cmdAct = omni.submit();
    CHECK(cmdAct.type == SubmitAction::Type::RunCommand &&
          cmdAct.command && cmdAct.command->internalUrl() == "search://settings");

    // SiteSearch Tab-chip lock & unlock
    omni.setTyped("yt", false, false);
    CHECK(omni.siteOffer().has_value() && omni.siteOffer()->host == "youtube.com");
    CHECK(omni.lockSiteOffer());
    CHECK(omni.siteChip().has_value() && omni.placeholder() == "Search YouTube");
    omni.setTyped("win32 dcomp", false, false);
    const auto ytAct = omni.submit();
    CHECK(ytAct.type == SubmitAction::Type::Navigate &&
          ytAct.url == "https://www.youtube.com/results?search_query=win32%20dcomp");
    CHECK(omni.unlockSiteChip());

    // Inline completion + walk + submit + escape hierarchy
    omni.setTyped("doc", false, false);
    CHECK(!omni.offers().empty());
    CHECK(omni.walk(+1));
    CHECK(omni.picked() == 0);
    CHECK(omni.stepEscape() == EscapeOutcome::ClearedSelection);
    CHECK(omni.stepEscape() == EscapeOutcome::ClearedBlankTyped);

    // Internal page singleton + replacing blank tab in-place
    const auto hPage = InternalPage::parse("search://history");
    const uint64_t hTab = tabs.openInternalPage(*hPage);
    CHECK(hTab == blankId && tabs.tabs().size() == 1);
    CHECK(tabs.activeTab()->internalPage() && tabs.activeTab()->internalPage()->kind == "history");
    const uint64_t t2 = tabs.newTab("https://example.com");
    tabs.selectTab(t2);
    CHECK(tabs.openInternalPage(*hPage) == hTab && tabs.activeTabId() == hTab); // Reused existing tab!

    // Private tab must hide non-private recent items on empty New Tab offers & Kind::Open label/title order
    prefs.setFloatingNewTab(true);
    const uint64_t privId = tabs.newTab("", {.select = true, .isPrivate = true});
    omni.toggleNewTab();
    CHECK(omni.offers().empty());
    omni.dismiss();
    prefs.setFloatingNewTab(false);
    tabs.closeTab(privId);
    tabs.selectTab(hTab);
    const auto tabOffers = omni.buildTabOffers("example", false);
    CHECK(!tabOffers.empty() && tabOffers[0].title == "example.com");
    tabs.selectTab(t2);
    omni.openThisTab(false, {});
    CHECK(omni.typed() == "example.com");
    omni.dismiss();

    // Closed tab ghost push + reopenClosedTab
    CHECK(tabs.closeTab(t2));
    CHECK(tabs.closedTabGhosts().size() == 1);
    const uint64_t reopened = tabs.reopenClosedTab();
    CHECK(reopened != 0 && tabs.findTab(reopened)->url() == "https://example.com");

    // Verify WebViewScriptRegistry G4 probes opt-in cleanly
    WebViewScriptRegistry::Options scriptOpts;
    scriptOpts.iconRelay = true;
    scriptOpts.openSearchProbe = true;
    const auto g4Scripts = WebViewScriptRegistry::buildDefaultScripts(scriptOpts);
    bool hasIconRelay = false, hasOpenSearch = false;
    for (const auto& s : g4Scripts) {
        if (s.id == "icon_relay") hasIconRelay = true;
        if (s.id == "open_search_probe") hasOpenSearch = true;
    }
    CHECK(hasIconRelay && hasOpenSearch);

    // Clean up stores before deleting temp dir
    hist.clearAll();
    bm.clearAll();
    sites.forget();
    icons.clearAll();
    Disk::drain();
    std::filesystem::remove_all(dir, ec);
    return 0;
}

int testBookmarksBarAndHomeView() {
    using namespace search::ui;
    const auto dir = std::filesystem::temp_directory_path() / "search_g4_ui_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    PrefsStore ps(dir / "prefs.json");
    Preferences prefs(ps, dir);
    Bookmarks bm(dir / "bookmarks.json", &ps);

    // Visibility matrix checks
    prefs.setBookmarksBar(true);
    CHECK(!BookmarksBar::shouldShow(prefs, bm, false, true, false)); // empty bookmarks hidden
    const std::string workFolder = bm.addFolder("Work");
    bm.add("GitHub", "https://github.com");
    bm.add("Linear", "https://linear.app");
    bm.add("Rust Docs", "https://doc.rust-lang.org", workFolder);
    bm.add("Example", "https://example.org");
    CHECK(BookmarksBar::shouldShow(prefs, bm, false, false, false));
    CHECK(!BookmarksBar::shouldShow(prefs, bm, false, false, true)); // hidden in fullscreen

    prefs.setBookmarksNewTabOnly(true);
    CHECK(!BookmarksBar::shouldShow(prefs, bm, false, false, false));
    CHECK(!BookmarksBar::shouldShow(prefs, bm, true, true, false)); // folded & !sidebar
    prefs.setSidebar(true);
    CHECK(BookmarksBar::shouldShow(prefs, bm, true, true, false));

    // Overflow & icons-only layout math
    const auto roots = bm.roots();
    const auto fullLay = BookmarksBar::computeLayout(D2D1::RectF(0, 0, 800, 30), roots, false);
    CHECK(fullLay.shownCount == roots.size() && !fullLay.hasMore);
    const auto tightLay = BookmarksBar::computeLayout(D2D1::RectF(0, 0, 160, 30), roots, false);
    CHECK(tightLay.hasMore && tightLay.shownCount < roots.size());
    const auto iconLay = BookmarksBar::computeLayout(D2D1::RectF(0, 0, 800, 30), roots, true);
    // Folder stays wide while bookmarks collapse to bareWidth (22px)
    CHECK((iconLay.items[0].rect.right - iconLay.items[0].rect.left) > BookmarksBar::bareWidth);
    CHECK(iconLay.items[1].bare &&
          std::abs((iconLay.items[1].rect.right - iconLay.items[1].rect.left) - BookmarksBar::bareWidth) < 0.1f);

    // HomeGrid (4x4) vs HomeTiles wrapping + inline editor + keyboard reorder
    bm.addTile("One", "https://one.example");
    bm.addTile("Two", "https://two.example");
    prefs.setHomeTiles(false);
    HomeView home;
    const auto stageRect = D2D1::RectF(0, 0, 1000, 700);
    const auto gridLay = HomeView::computeLayout(stageRect, prefs, bm, true, true, false);
    CHECK(gridLay.showsGrid && !gridLay.showsTiles && gridLay.gridCells.size() == 2);

    prefs.setHomeTiles(true);
    const auto tilesLay = HomeView::computeLayout(stageRect, prefs, bm, true, true, false);
    CHECK(tilesLay.showsTiles && tilesLay.tileChips.size() == 3); // 2 tiles + Add chip
    const auto privTiles = HomeView::computeLayout(stageRect, prefs, bm, true, true, true);
    CHECK(privTiles.tileChips.size() == 2); // No Add chip in private tab

    // Add via inline editor (Name first -> Tab -> Address) + selection/double-click + moveTile reorder
    HomeView::Callbacks editCb;
    home.openAddEditor();
    for (wchar_t ch : std::wstring(L"Three")) home.handleChar(ch);
    home.handleKeyDown(nullptr, VK_LEFT, false, true, false, bm, false, editCb);
    home.handleChar(L'E');
    CHECK(home.editor().name == "ThreE");
    home.handleKeyDown(nullptr, 'A', true, false, false, bm, false, editCb);
    for (wchar_t ch : std::wstring(L"Three")) home.handleChar(ch);
    CHECK(home.editor().name == "Three");
    home.handleKeyDown(VK_TAB, false, false, bm, false, editCb);
    for (wchar_t ch : std::wstring(L"three.example")) home.handleChar(ch);
    CHECK(home.submitEditor(bm));
    CHECK(bm.tiles().size() == 3);

    HomeView::Callbacks cb;
    home.renderContent(nullptr, nullptr, stageRect, prefs, bm, nullptr, true, true, false, false);
    // Populate lastLayout cleanly via computeLayout + test keyboard reorder on bookmarks directly
    CHECK(bm.moveTile(bm.tiles()[0].id, 1));
    CHECK(bm.tiles()[1].title == "One");

    bm.clearAll();
    Disk::drain();
    std::filesystem::remove_all(dir, ec);
    return 0;
}

int testOmniboxOverlayAndInternalPageView() {
    using namespace search::ui;
    using namespace search::engine;
    const auto dir = std::filesystem::temp_directory_path() / "search_g4_overlay_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    PrefsStore ps(dir / "prefs.json");
    Preferences prefs(ps, dir);
    History hist(dir / "history.json");
    Bookmarks bm(dir / "bookmarks.json", &ps);
    SiteSearch sites(dir / "search-sites.json");
    TabManager tabs(prefs);
    tabs.newTab();

    OmniboxController ctrl(prefs, tabs, &hist, &bm, &sites);
    const D2D1_RECT_F stageR = D2D1::RectF(20.0f, 36.0f, 1020.0f, 736.0f);
    const D2D1_RECT_F winR = D2D1::RectF(0.0f, 0.0f, 1020.0f, 740.0f);

    // Blank pill layout + Breath pulse when un-themed
    const auto blankLay = OmniboxOverlay::computeLayout(stageR, winR, std::nullopt, ctrl, prefs, false);
    CHECK(blankLay.visible && !blankLay.overlay && blankLay.showBreath);
    CHECK(std::abs((blankLay.pillRect.right - blankLay.pillRect.left) - OmniboxOverlay::fieldMaxWidth) < 0.1f);

    // Inline top address bar must remain editable even when the active tab is a blank New Tab
    const D2D1_RECT_F blankAddrBarR = D2D1::RectF(100.0f, 6.0f, 320.0f, 30.0f);
    ctrl.openThisTab(true);
    CHECK(ctrl.isInlineEdit() && ctrl.isShowing());
    const auto blankInlineLay = OmniboxOverlay::computeLayout(stageR, winR, blankAddrBarR, ctrl, prefs, false);
    CHECK(blankInlineLay.visible && !blankInlineLay.overlay &&
          std::abs(blankInlineLay.pillRect.left - blankAddrBarR.left) < 0.1f);
    ctrl.openBlank();

    // fieldOnWindow centers on window @ 24% height
    tabs.navigate(tabs.activeTabId(), "https://example.com");
    prefs.setFieldOnWindow(true);
    ctrl.openThisTab(false);
    OmniboxOverlay overlay;
    overlay.setFocused(true);
    overlay.syncFromController(ctrl, true);
    CHECK(overlay.selStart() == 0 && overlay.selEnd() == std::string("example.com").size());
    OmniboxOverlay::Callbacks omniCb;
    overlay.handleChar(L'y', ctrl, omniCb);
    overlay.handleChar(L't', ctrl, omniCb);
    CHECK(ctrl.typed() == "yt" && overlay.caretPos() == 2);
    CHECK(overlay.handleKeyDown(nullptr, VK_LEFT, false, false, false, ctrl, omniCb));
    CHECK(overlay.caretPos() == 1);
    CHECK(overlay.handleKeyDown(nullptr, VK_BACK, false, false, false, ctrl, omniCb));
    CHECK(ctrl.typed() == "t" && overlay.caretPos() == 0);
    overlay.handleChar(L'y', ctrl, omniCb);
    overlay.handleKeyDown(nullptr, VK_RIGHT, false, false, false, ctrl, omniCb);
    CHECK(ctrl.typed() == "yt");
    const auto overLay = OmniboxOverlay::computeLayout(stageR, winR, std::nullopt, ctrl, prefs, false);
    CHECK(overLay.visible && overLay.overlay && !overLay.showBreath && overLay.hasSiteOffer);
    CHECK(std::abs(overLay.pillRect.top - (winR.bottom * 0.24f)) < 1.0f);
    const D2D1_RECT_F addrBarR = D2D1::RectF(100.0f, 6.0f, 320.0f, 30.0f);
    ctrl.openThisTab(true);
    ctrl.setTyped("yt", false, false);
    const auto inlineLay = OmniboxOverlay::computeLayout(stageR, winR, addrBarR, ctrl, prefs, false);
    CHECK(inlineLay.visible && !inlineLay.overlay &&
          std::abs(inlineLay.pillRect.left - addrBarR.left) < 0.1f &&
          inlineLay.listRect.top > addrBarR.bottom);

    // InlineTextField double-click & Ctrl+A selection
    InlineTextField tf;
    tf.setTextUtf8("hello world", false);
    CHECK(!tf.hasSelection());
    tf.onLeftDown(0.0f, true);
    CHECK(tf.isFocused() && tf.hasSelection() && tf.selStart() == 0 && tf.selEnd() == 11);

    // InternalPageView search, Ctrl+A selection & clear modal keyboard handling
    InternalPageView ipv;
    const auto histPage = InternalPage::parse("search://history");
    ipv.onPageActivated(*histPage);
    CHECK(!ipv.isHuntFocused());
    InternalPageView::Callbacks ipCb;
    ipv.handleChar(L'g', ipCb);
    ipv.handleChar(L'i', ipCb);
    CHECK(ipv.searchQuery() == "gi");
    ipv.handleKeyDown(VK_BACK, ipCb);
    CHECK(ipv.searchQuery() == "g");
    ipv.handleKeyDown(nullptr, 'A', true, false, ipCb);
    ipv.handleChar(L'x', ipCb);
    CHECK(ipv.searchQuery() == "x");
    ipv.setClearingModalOpen(true);
    CHECK(ipv.isClearingModalOpen());
    ipv.handleKeyDown(VK_ESCAPE, ipCb);
    CHECK(!ipv.isClearingModalOpen());

    hist.clearAll();
    bm.clearAll();
    sites.forget();
    Disk::drain();
    std::filesystem::remove_all(dir, ec);
    return 0;
}

} // namespace

int main() {
    if (testAddress() != 0) return 1;
    if (testFuzzy() != 0) return 1;
    if (testEngineSiteSearchKeywordSuggest() != 0) return 1;
    if (testAddressCommands() != 0) return 1;
    if (testHistory() != 0) return 1;
    if (testBookmarksHomeAndInternalPages() != 0) return 1;
    if (testFaviconStore() != 0) return 1;
    if (testOmniboxAndTabManagerIntegration() != 0) return 1;
    if (testBookmarksBarAndHomeView() != 0) return 1;
    if (testOmniboxOverlayAndInternalPageView() != 0) return 1;
    std::cout << "G4Tests passed.\n";
    return 0;
}
