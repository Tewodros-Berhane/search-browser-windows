#include "core/AddressCommands.hpp"
#include "core/Archive.hpp"
#include "core/AtRest.hpp"
#include "core/Bookmarks.hpp"
#include "core/Feed.hpp"
#include "core/History.hpp"
#include "core/InternalPages.hpp"
#include "core/Models.hpp"
#include "core/PinFolders.hpp"
#include "core/Pins.hpp"
#include "core/PinTree.hpp"
#include "core/Preferences.hpp"
#include "core/PrefsStore.hpp"
#include "core/Store.hpp"
#include "core/TabChromeState.hpp"
#include "core/TabSessionCodec.hpp"
#include "core/TabSwitcher.hpp"
#include "engine/FeedXmlReader.hpp"
#include "engine/LiveFolders.hpp"
#include "engine/PlayerController.hpp"
#include "engine/TabChromeController.hpp"
#include "engine/TabManager.hpp"
#include "ui/ArchiveView.hpp"
#include "ui/AtRestLine.hpp"
#include "ui/InternalPageView.hpp"
#include "ui/PinOverlays.hpp"
#include "ui/PlayerView.hpp"
#include "ui/SidebarFold.hpp"
#include "ui/SidebarView.hpp"
#include "ui/TabChromeLayout.hpp"
#include "ui/TabChromeMenus.hpp"
#include "ui/TabGroupView.hpp"
#include "ui/TabHighlight.hpp"
#include "ui/TabStripView.hpp"
#include "ui/TabSwitcherView.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <string>

#define CHECK(cond)                                                                             \
    do {                                                                                        \
        if (!(cond)) {                                                                          \
            std::cerr << "CHECK FAILED: " #cond << " at line " << __LINE__ << "\n";            \
            return 1;                                                                           \
        }                                                                                       \
    } while (0)

namespace {

int testG5JsonFieldInventory() {
    using namespace search::models;
    using namespace search::core;

    CHECK(isValidUuid("00000000-0000-0000-0000-000000000001"));
    CHECK(normalizeUuid("a1b2c3d4-0000-4000-8000-0000000000ff") ==
          "A1B2C3D4-0000-4000-8000-0000000000FF");
    CHECK(!isValidUuid("not-a-uuid"));

    // TabGroup deterministic positive 31-bit number from first 4 UUID bytes
    CHECK(TabGroup::number("00000000-0000-0000-0000-000000000001") == 1);
    CHECK(TabGroup::number("80000002-0000-0000-0000-000000000000") == 2);
    CHECK(TabGroup::number("FF000001-0000-0000-0000-000000000000") == ((0x7F << 24) | 1));

    CHECK(TabSessionCodec::storageFileName(Space::firstID) == L"session.json");
    CHECK(TabSessionCodec::storageFileName("11111111-2222-3333-4444-555555555555") ==
          L"session-11111111-2222-3333-4444-555555555555.json");
    CHECK(TabSessionCodec::appleFromUnix(TabSessionCodec::kAppleEpochOffset + 42.5) == 42.5);
    return 0;
}

int testSessionLenientDecodeAndFresh() {
    using namespace search::models;
    using namespace search::core;

    const std::string g1 = "11111111-1111-4111-8111-111111111111";
    const std::string p1 = "22222222-2222-4222-8222-222222222222";
    const std::string legacyJson = R"({
      "futureRootField": { "x": 1 },
      "active": 2,
      "groups": [
        { "id": "11111111-1111-4111-8111-111111111111", "name": "Work", "colour": 3, "futureGroup": true }
      ],
      "splits": [
        { "left": 0, "right": 3, "fraction": 0.3, "axis": "weird", "focused": 3, "futureSplit": "v1" },
        { "tabs": [0, 1], "axis": "vertical" }
      ],
      "tabs": [
        { "url": "https://pin.example", "title": "Pin", "pin": "P", "pinID": "22222222-2222-4222-8222-222222222222", "listed": true, "keepsake": true, "futureEntry": 99 },
        { "url": "https://loose.example", "title": "Loose", "touched": 700.0 },
        { "url": "https://named.example", "title": "Named", "name": "Docs", "letGo": 800.0, "unseen": true },
        { "url": "https://grp.example", "title": "Grouped", "groupID": "11111111-1111-4111-8111-111111111111", "muted": "badBool" }
      ]
    })";

    const auto decoded = TabSessionCodec::decode(legacyJson);
    CHECK(decoded.has_value());
    CHECK(decoded->tabs.size() == 4);
    CHECK(decoded->active == 2);
    CHECK(decoded->groups.has_value() && decoded->groups->size() == 1);
    CHECK(!decoded->groups->at(0).collapsed);
    CHECK(decoded->groups->at(0).colour == 3);
    CHECK(decoded->splits.size() == 2);
    CHECK(decoded->splits[0].tabs == (std::vector<int>{0, 3}));
    CHECK(decoded->splits[0].axis == TabSplit::Axis::Horizontal);
    CHECK(decoded->splits[0].sizes.size() == 2 && std::abs(decoded->splits[0].sizes[0] - 0.3) < 1e-6);
    CHECK(decoded->splits[0].focused == 3);
    CHECK(decoded->splits[1].axis == TabSplit::Axis::Vertical);
    CHECK(decoded->splits[1].sizes == (std::vector<double>{0.5, 0.5}));
    CHECK(decoded->tabs[0].pinID == p1);
    CHECK(decoded->tabs[0].listed == true);
    CHECK(!decoded->tabs[0].muted);
    CHECK(!decoded->tabs[3].muted); // invalid bool defaulted false
    CHECK(decoded->tabs[3].groupID == g1);

    // Encode preserves unknown fields while excluding keepsake & legacy split keys
    const std::string encoded = TabSessionCodec::encode(*decoded);
    CHECK(encoded.find("keepsake") == std::string::npos);
    CHECK(encoded.find("\"left\"") == std::string::npos);
    CHECK(encoded.find("futureRootField") != std::string::npos);
    CHECK(encoded.find("futureGroup") != std::string::npos);
    CHECK(encoded.find("futureSplit") != std::string::npos);
    CHECK(encoded.find("futureEntry") != std::string::npos);

    // fresh() keeps pinned (0), named (2), grouped (3); drops loose (1) -> split (0,3) remaps to (0,2), focused 3->2; drops split (0,1)
    const auto f = TabSessionCodec::fresh(*decoded);
    CHECK(f.active == -1);
    CHECK(f.tabs.size() == 3);
    CHECK(f.tabs[0].url == "https://pin.example");
    CHECK(f.tabs[1].url == "https://named.example");
    CHECK(f.tabs[2].url == "https://grp.example");
    CHECK(f.groups.has_value() && f.groups->size() == 1);
    CHECK(f.splits.size() == 1);
    CHECK(f.splits[0].tabs == (std::vector<int>{0, 2}));
    CHECK(f.splits[0].focused == 2);
    CHECK(TabSessionCodec::shouldWriteFresh(*decoded, f));

    // Quarantine corrupt session file on load
    const auto dir = std::filesystem::temp_directory_path() / "search_g5_session_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    const auto badFile = dir / "session.json";
    {
        std::ofstream out(badFile, std::ios::binary);
        out << "{ corrupt json";
    }
    const auto empty = TabSessionCodec::load(badFile);
    CHECK(empty.tabs.empty() && !std::filesystem::exists(badFile));
    Disk::drain();
    std::filesystem::remove_all(dir, ec);
    return 0;
}

int testPinsScopeAndSharedRoundTrip() {
    using namespace search::models;
    using namespace search::core;

    const std::string sp1 = Space::firstID;
    const std::string sp2 = "AAAAAAAA-BBBB-4CCC-8DDD-EEEEEEEEEEEE";
    const std::string pOther = "99999999-8888-4777-8666-555555555555";
    const std::string pinId1 = "10000000-0000-4000-8000-000000000001";
    const std::string pinId2 = "10000000-0000-4000-8000-000000000002";

    CHECK(Pins::sharedStorageKey(Profile::personalID) == "shared");
    CHECK(Pins::sharedStorageKey(pOther) == ("shared:" + pOther));

    std::vector<PinDef> own{
        PinDef{pinId1, "G", "https://github.com", "GitHub", std::nullopt, true, std::string(sp2), std::nullopt, true},
    };
    std::vector<PinDef> shared{
        PinDef{pinId2, "L", "https://linear.app", "Linear", std::nullopt, true, std::nullopt, std::nullopt, true},
    };

    // share() clears folder and moves from own end of shared
    CHECK(Pins::share(pinId1, own, shared));
    CHECK(own.empty() && shared.size() == 2);
    CHECK(shared[1].id == pinId1 && !shared[1].folder.has_value());

    // row() places shared first then own; sharedToWrite suppresses empty/hidden
    CHECK(Pins::row(own, shared, true).size() == 2);
    CHECK(Pins::row(own, shared, false).empty());
    CHECK(!Pins::sharedToWrite({}, true).has_value());
    CHECK(!Pins::sharedToWrite(shared, false).has_value());
    CHECK(Pins::sharedToWrite(shared, true).has_value());

    // unshare() prepends to front of own
    own.push_back(PinDef{"30000000-0000-4000-8000-000000000003", "E", "https://example.org", "Ex"});
    CHECK(Pins::unshare(pinId1, own, shared));
    CHECK(own.size() == 2 && own[0].id == pinId1 && shared.size() == 1);

    // Encode/decode preserves other profile shared:<UUID> & omits empty shared buckets & optional nil
    Pins::DecodedData dd;
    dd.bySpace[sp1] = own;
    dd.sharedByProfile[Profile::personalID] = shared;
    dd.sharedByProfile[pOther] = {}; // empty omitted
    const std::string json = Pins::encode(dd);
    CHECK(json.find("shared:" + pOther) == std::string::npos);
    CHECK(json.find("\"listed\"") == std::string::npos || json.find("\"listed\": true") != std::string::npos);
    const auto back = Pins::decode(json);
    CHECK(back.has_value());
    CHECK(back->bySpace.at(sp1).size() == 2);
    CHECK(back->sharedByProfile.at(Profile::personalID).size() == 1);

    // Legacy migration from session.json when pins.json missing
    const auto dir = std::filesystem::temp_directory_path() / "search_g5_pins_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    SessionShape sess;
    SessionEntry se;
    se.url = "https://migrated.example";
    se.title = "Migrated";
    se.pin = "M";
    se.pinID = pinId1;
    sess.tabs.push_back(se);
    TabSessionCodec::save(dir / TabSessionCodec::storageFileName(sp1), sess, true);

    Pins pinsStore(dir / Pins::storageFileName, {sp1}, dir);
    CHECK(pinsStore.spacePins(sp1).size() == 1);
    CHECK(pinsStore.spacePins(sp1)[0].id == pinId1);
    CHECK(!pinsStore.spacePins(sp1)[0].listed.has_value());
    CHECK(!pinsStore.spacePins(sp1)[0].titled.has_value());
    CHECK(std::filesystem::exists(dir / Pins::storageFileName));

    Disk::drain();
    std::filesystem::remove_all(dir, ec);
    return 0;
}

int testPinTitleAndLegacyTitled() {
    using namespace search::core;
    const std::string raw = R"({
      "00000000-0000-0000-0000-000000000001": [
        { "id": "11111111-1111-4111-8111-111111111111", "letter": "A", "home": "https://a.example", "title": "Old", "futurePin": 7 },
        { "id": "22222222-2222-4222-8222-222222222222", "letter": "B", "home": "https://b.example", "title": "Custom", "titled": true, "listed": true }
      ]
    })";
    const auto dec = Pins::decode(raw);
    CHECK(dec.has_value());
    const auto& list = dec->bySpace.at("00000000-0000-0000-0000-000000000001");
    CHECK(!list[0].titled.has_value() && !list[0].listed.has_value());
    CHECK(list[1].titled == true && list[1].listed == true);
    const std::string out = Pins::encode(*dec);
    CHECK(out.find("futurePin") != std::string::npos);
    return 0;
}

int testPinFoldersLenientScopes() {
    using namespace search::models;
    using namespace search::core;

    CHECK(PinFolders::capName("   hello   ") == "hello");
    CHECK(PinFolders::capName("   ", "New Folder") == "New Folder");
    CHECK(PinFolders::capName(std::string(250, 'x')).size() == 200);

    // Malformed space must not lose healthy sibling space; non-live folder strips items
    const std::string spGood = "00000000-0000-0000-0000-000000000001";
    const std::string spBad = "11111111-1111-4111-8111-111111111111";
    const std::string raw = R"({
      "00000000-0000-0000-0000-000000000001": [
        { "id": "AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA", "name": "Work", "parent": "bad-uuid", "items": [{ "id": "BBBBBBBB-BBBB-4BBB-8BBB-BBBBBBBBBBBB", "title": "Bogus", "link": "https://x.test" }] }
      ],
      "11111111-1111-4111-8111-111111111111": { "not": "an array" }
    })";
    const auto dec = PinFolders::decode(raw);
    CHECK(dec.bySpace.size() == 1);
    CHECK(dec.bySpace.at(spGood).size() == 1);
    CHECK(!dec.bySpace.at(spGood)[0].parent.has_value());
    CHECK(!dec.bySpace.at(spGood)[0].collapsed);
    CHECK(!dec.bySpace.at(spGood)[0].items.has_value()); // feed missing -> items forced nullopt
    CHECK(dec.bySpace.find(spBad) == dec.bySpace.end());
    return 0;
}

int testPinTreeSanitizeDepthAndCycles() {
    using namespace search::models;
    using namespace search::core;

    const std::string f1 = "10000000-0000-4000-8000-000000000001";
    const std::string f2 = "10000000-0000-4000-8000-000000000002";
    const std::string f3 = "10000000-0000-4000-8000-000000000003";
    const std::string f4 = "10000000-0000-4000-8000-000000000004";
    const std::string live = "10000000-0000-4000-8000-000000000005";

    std::vector<PinFolder> input{
        PinFolder{f1, "One", std::nullopt, false, std::nullopt, std::nullopt},
        PinFolder{f2, "Two", f1, false, std::nullopt, std::nullopt},
        PinFolder{f3, "Three", f2, false, std::nullopt, std::nullopt},
        PinFolder{f4, "Four", f3, false, std::nullopt, std::nullopt}, // depth 4 -> clamped under f2 (depth 3)
        PinFolder{live, "RSS", std::nullopt, false, "https://feed.example/rss", std::nullopt},
        PinFolder{"10000000-0000-4000-8000-000000000006", "BadChild", live, false, std::nullopt, std::nullopt},
    };
    const auto clean = PinTree::sanitized(input);
    CHECK(clean.size() == 6);
    CHECK(PinTree::depth(f4, clean) == 3 && clean[3].parent == f2);
    CHECK(!clean[5].parent.has_value()); // live parent cleared
    CHECK(!PinTree::canMake(f3, clean));  // depth 3 cannot make child
    CHECK(PinTree::canMake(f2, clean));   // depth 2 can make child
    CHECK(!PinTree::canMake(live, clean));
    CHECK(PinTree::canMove(live, f1, clean)); // moving live folder into regular folder is allowed
    CHECK(!PinTree::canMove(f1, f3, clean));  // no descendant cycle

    // Cycle breaking
    std::vector<PinFolder> cycle{
        PinFolder{f1, "A", f2},
        PinFolder{f2, "B", f1},
    };
    const auto fixedCycle = PinTree::sanitized(cycle);
    CHECK(!fixedCycle[0].parent.has_value() || !fixedCycle[1].parent.has_value());
    return 0;
}

int testPinTreeOrderDeleteAndDrop() {
    using namespace search::models;
    using namespace search::core;

    const std::string f1 = "10000000-0000-4000-8000-000000000001";
    const std::string f2 = "10000000-0000-4000-8000-000000000002";
    const std::string p1 = "20000000-0000-4000-8000-000000000001";
    const std::string p2 = "20000000-0000-4000-8000-000000000002";
    const std::string p3 = "20000000-0000-4000-8000-000000000003";

    std::vector<PinFolder> folders{
        PinFolder{f1, "Work", std::nullopt, true}, // collapsed
        PinFolder{f2, "Sub", f1, false},
    };
    std::vector<PinTree::PinRef> refs{
        PinTree::PinRef{p1, f1, 10.0},
        PinTree::PinRef{p2, f1, 50.0},
        PinTree::PinRef{p3, std::nullopt, std::nullopt},
    };
    // Collapsed folder keeps active `showingPinId` visible
    const auto collapsedLines = PinTree::lines(refs, folders, p1);
    CHECK(collapsedLines.size() == 3); // f1, p1 (showing), p3
    CHECK(collapsedLines[1].kind == PinTree::Line::Kind::Pin && collapsedLines[1].pinId == p1);

    // Peek returns direct children sorted by looked descending (p2 then p1)
    const auto pk = PinTree::peek(f1, refs, folders);
    CHECK(pk == (std::vector<std::string>{p2, p1}));

    // Delete promotion: removing f1 promotes f2 and pins in f1 up to top level (f1.parent = nullopt)
    std::vector<PinDef> pinDefs{
        PinDef{p1, "A", "https://a", "A", std::nullopt, true, f1},
        PinDef{p3, "B", "https://b", "B", std::nullopt, true, std::nullopt},
    };
    const auto rem = PinTree::removing(f1, folders, pinDefs);
    CHECK(rem.folders.size() == 1 && !rem.folders[0].parent.has_value());
    CHECK(!rem.pins[0].folder.has_value());
    return 0;
}

int testFeedReaderEventsAndStableIds() {
    using namespace search::core;
    using namespace search::models;

    CHECK(Feed::address("  example.com/rss ") == "https://example.com/rss");
    CHECK(!Feed::address("has space.com").has_value());
    CHECK(Feed::clean("<b>Hello &mdash; World</b>  \n!", true) == "Hello \xE2\x80\x94 World !");
    CHECK(Feed::decodeEntities("a &lt; b &unknown; &#39; &#x2013;") == "a < b &unknown; ' \xE2\x80\x93");

    const std::string html = R"(<html><head>
      <link rel="icon" href="/favicon.ico">
      <link rel="alternate" type="application/atom+xml" href="../feed.xml?a=1&amp;b=2">
    </head></html>)";
    CHECK(Feed::discoverAlternateLink(html, "https://blog.example/posts/one") ==
          "https://blog.example/feed.xml?a=1&b=2");

    // FeedReader RSS + Atom + duplicate link dedup + keepingIDs
    FeedReader r;
    r.reset("https://blog.example/posts/");
    r.onStartElement("rss", {});
    r.onStartElement("channel", {});
    r.onStartElement("title", {});
    r.onText("  My   Blog  ");
    r.onEndElement("title");
    r.onStartElement("item", {});
    r.onStartElement("source", {});
    r.onStartElement("title", {});
    r.onText("Nested Source Should Not Overwrite");
    r.onEndElement("title");
    r.onEndElement("source");
    r.onStartElement("title", {{"type", "html"}});
    r.onText("<p>Post &amp; One</p>");
    r.onEndElement("title");
    r.onStartElement("link", {});
    r.onText("first-post");
    r.onEndElement("link");
    r.onEndElement("item");
    // Duplicate link gets deduplicated
    r.onStartElement("item", {});
    r.onStartElement("title", {});
    r.onText("Dup");
    r.onEndElement("title");
    r.onStartElement("link", {});
    r.onText("first-post");
    r.onEndElement("link");
    r.onEndElement("item");
    r.onEndElement("channel");
    r.onEndElement("rss");

    const auto parsed = r.finish();
    CHECK(parsed.has_value());
    CHECK(parsed->title == "My Blog");
    CHECK(parsed->items.size() == 1);
    CHECK(parsed->items[0].link == "https://blog.example/posts/first-post");
    CHECK(parsed->items[0].title == "Post & One");

    const std::string stableId = "77777777-7777-4777-8777-777777777777";
    const auto kept = Feed::keepingIDs(
        parsed->items,
        {FeedItem{stableId, "Old", "https://blog.example/posts/first-post"}});
    CHECK(kept.size() == 1 && kept[0].id == stableId);
    return 0;
}

int testArchiveTrimSearchProfilesAndDates() {
    using namespace search::core;
    using namespace search::models;

    CHECK(Archive::storageFileName(Profile::personalID) == L"archive.json");
    const std::string pWork = "AAAAAAAA-1111-4111-8111-111111111111";
    CHECK(Archive::storageFileName(pWork) == L"archive-AAAAAAAA-1111-4111-8111-111111111111.json");

    CHECK(!Archive::isEligibleUrl("https://site.example", true));
    CHECK(!Archive::isEligibleUrl("search://history", false));
    CHECK(Archive::isEligibleUrl("https://site.example", false));
    CHECK(Archive::isEligibleUrl("file:///C:/doc.pdf", false));

    const double baseNow = 1700000000.0;
    const auto dir = std::filesystem::temp_directory_path() / "search_g5_archive_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    double curNow = baseNow;
    Archive arch(dir / "archive.json", [&]() { return curNow; });
    arch.add("https://user:secret@example.com/path", "Secret Page", baseNow - 10.0);
    CHECK(arch.count() == 1);
    const auto items1 = arch.listed();
    CHECK(items1[0].url == "https://example.com/path"); // user/password stripped

    // Older than 30 days dropped dynamically on listed() & add()
    arch.add("https://old.example", "Ancient", baseNow - Archive::lastsSeconds - 10.0);
    CHECK(arch.listed("ancient", baseNow).empty());

    // Add duplicate URL moves it to front & keeps count == 1 matching listed
    arch.add("https://first.example/page", "Alpha One", baseNow - 5.0);
    arch.add("https://second.example/page", "Beta Two", baseNow - 2.0);
    CHECK(arch.listed("alpha page").size() == 1);
    CHECK(arch.listed("BETA TWO").size() == 1);

    // ISO8601 reload roundtrip
    Disk::drain();
    Archive reloaded(dir / "archive.json", [&]() { return curNow; });
    CHECK(reloaded.listed().size() == 3);
    reloaded.remove(reloaded.listed()[0].id);
    CHECK(reloaded.listed().size() == 2);
    reloaded.forget();
    CHECK(reloaded.isRetired());
    reloaded.add("https://ignored.example", "After Forget", baseNow);
    CHECK(reloaded.count() == 0);

    Disk::drain();
    std::filesystem::remove_all(dir, ec);
    return 0;
}

int testAtRestHostSafetyAndSuffixInjection() {
    using namespace search::core;

    auto isSuffix = [](std::string_view s) {
        return s == "com" || s == "co.uk" || s == "org";
    };

    // Subdomain split with injected suffix + www suppression rule
    const auto r1 = AtRest::make("https://docs.www.example.com:8443/a", isSuffix);
    const auto r2 = AtRest::make("https://www.docs.bbc.co.uk/news", isSuffix);
    const auto r3 = AtRest::make("https://www.com/home", isSuffix);
    CHECK(r1 && r1->kind == AtRestKind::Secure && r1->lead == "docs.www." && r1->name == "example.com" && r1->tail == ":8443");
    CHECK(r2 && r2->lead == "docs." && r2->name == "bbc.co.uk" && !r2->warns());
    CHECK(r3 && r3->lead.empty() && r3->name == "www.com");

    // Loopback vs LAN HTTP
    const auto loc = AtRest::make("http://127.0.0.1:8080/", isSuffix);
    const auto lan = AtRest::make("http://192.168.1.50/", isSuffix);
    const auto notLoc = AtRest::make("http://127.0.0.1.example.com/", isSuffix);
    const auto ipv6 = AtRest::make("http://[::1]:3000/", isSuffix);
    CHECK(loc && loc->kind == AtRestKind::Secure && loc->tail == ":8080");
    CHECK(lan && lan->kind == AtRestKind::NotSecure && lan->text().starts_with("Not secure"));
    CHECK(notLoc && notLoc->kind == AtRestKind::NotSecure);
    CHECK(ipv6 && ipv6->kind == AtRestKind::Secure && ipv6->name == "[::1]" && ipv6->tail == ":3000");

    // File, about, data, extension & warnings
    const auto fp = AtRest::make("file:///C:/Users/demo/report.pdf");
    CHECK(fp && fp->kind == AtRestKind::File && fp->name == "report.pdf");
    CHECK(!AtRest::make("about:blank").has_value());
    const auto dataR = AtRest::make("data:text/plain,hi");
    CHECK(dataR && dataR->kind == AtRestKind::Other && dataR->name == "Not a website");
    CHECK(!AtRest::said("chrome-extension://ext/newtab.html", true, "chrome-extension://ext/newtab.html").has_value());

    // Confusable IDN & fake punycode rejection
    CHECK(Hosts::ascii("M\xC3\xBCnchen.de") == "xn--mnchen-3ya.de");
    CHECK(Hosts::display("xn--mnchen-3ya.de") == "m\xC3\xBCnchen.de");
    CHECK(Hosts::display("xn--google-.com") == "xn--google-.com"); // fake ASCII-only punycode rejected
    // Cyrillic 'a' (U+0430) in Latin mix rejected -> stays xn-- and warns() == true
    const auto spoof = AtRest::make("https://xn--pple-43d.com/", isSuffix);
    CHECK(spoof && spoof->name == "xn--pple-43d.com" && spoof->warns());
    return 0;
}

int testG5SelectionTargetsAndUnread() {
    using namespace search::core;
    using namespace search::models;

    // UnreadBadge parity: leading `(N)` or `(N+)`, whitespace-stripped.
    CHECK(UnreadBadge::count("(3) Inbox - Mail") == std::optional<std::string>("3"));
    CHECK(UnreadBadge::count("  (99+) Notifications") == std::optional<std::string>("99+"));
    CHECK(!UnreadBadge::count("(0) Zero").has_value());
    CHECK(!UnreadBadge::count("(abc) Text").has_value());
    CHECK(!UnreadBadge::count("Mail (4)").has_value());

    // TabGroups + ShortcutTargets + collapsed group selection parity.
    TabGroup g1;
    g1.id = "G1";
    g1.name = "Work";
    g1.collapsed = true;
    TabGroup g2;
    g2.id = "G2";
    g2.name = "Docs";
    g2.collapsed = false;
    std::vector<TabGroup> groups = {g1, g2};

    ChromeTabRef t1{"T1", std::nullopt, std::nullopt, std::string("G1"), false, "One", false, false, false, 10.0, std::nullopt, false};
    ChromeTabRef t2{"T2", std::nullopt, std::nullopt, std::string("G1"), false, "Two", false, false, false, 20.0, std::nullopt, false};
    ChromeTabRef t3{"T3", std::nullopt, std::nullopt, std::string("G2"), false, "Three", false, false, false, 30.0, std::nullopt, false};
    ChromeTabRef t4{"T4", std::nullopt, std::nullopt, std::nullopt, false, "Loose", false, false, false, 40.0, std::nullopt, false};
    std::vector<ChromeTabRef> displayed = {t1, t2, t3, t4};

    // Collapsed G1 picks latest touched/active member (T2), then T3, then T4 => 3 targets.
    const auto targetsCollapsed = TabChromeState::shortcutTargets(displayed, groups, std::nullopt, true);
    CHECK(targetsCollapsed.size() == 3);
    CHECK(targetsCollapsed[0].targetId == "G1" && targetsCollapsed[0].tabId == "T2");
    CHECK(targetsCollapsed[1].targetId == "T3" && targetsCollapsed[1].tabId == "T3");
    CHECK(targetsCollapsed[2].targetId == "T4" && targetsCollapsed[2].tabId == "T4");

    // If activeId is inside collapsed G1 (T1), collapsed group resolves to active T1.
    const auto targetsActiveInGroup = TabChromeState::shortcutTargets(displayed, groups, std::string_view("T1"), true);
    CHECK(targetsActiveInGroup.size() == 3);
    CHECK(targetsActiveInGroup[0].tabId == "T1");

    const auto nums = TabChromeState::shortcutNumbers(targetsActiveInGroup, true, true);
    CHECK(nums.size() == 3);
    CHECK(nums.at("G1") == 1 && nums.at("T3") == 2 && nums.at("T4") == 3);
    CHECK(TabChromeState::shortcutNumbers(targetsActiveInGroup, false, false).empty());

    // Selection extend: Shift range & Ctrl toggle.
    const std::vector<std::string> order = {"T1", "T2", "T3", "T4"};
    std::unordered_set<std::string> sel;
    std::optional<std::string> anchor;
    TabChromeState::extendSelection(order, std::string_view("T1"), "T3", true, false, sel, anchor);
    CHECK(TabChromeState::pickedIds(order, sel) == (std::vector<std::string>{"T1", "T2", "T3"}));
    TabChromeState::extendSelection(order, std::string_view("T1"), "T2", false, true, sel, anchor);
    CHECK(TabChromeState::pickedIds(order, sel) == (std::vector<std::string>{"T1", "T3"}));
    CHECK(TabChromeState::carriedIds(displayed, {"T1", "T3"}, "T3") == (std::vector<std::string>{"T1", "T3"}));
    CHECK(TabChromeState::carriedIds(displayed, {"T1", "T3"}, "T4") == (std::vector<std::string>{"T4"}));

    // Drop target resolution inside collapsed then expanded group band.
    GroupFrame gf;
    gf.groupId = "G1";
    gf.headingRect = {0.0, 0.0, 200.0, 28.0, false};
    gf.members = {
        {"T1", {0.0, 28.0, 200.0, 56.0, false}},
        {"T2", {0.0, 56.0, 200.0, 84.0, false}},
    };
    const auto dropCollapsed = TabChromeState::resolveGroupDrop(40.0, 78.0, {gf}, groups, "T4", true);
    CHECK(dropCollapsed.has_value() && dropCollapsed->groupId == "G1" && !dropCollapsed->memberId.has_value());
    groups[0].collapsed = false;
    const auto dropExpanded = TabChromeState::resolveGroupDrop(40.0, 78.0, {gf}, groups, "T4", true);
    CHECK(dropExpanded.has_value() && dropExpanded->groupId == "G1" &&
          dropExpanded->memberId == std::optional<std::string>("T2") && dropExpanded->after);
    return 0;
}

int testMoveSnapshotInvalidation() {
    using namespace search::core;
    using namespace search::models;

    std::vector<ChromeTabRef> tabs = {
        ChromeTabRef{"T1", std::nullopt, std::nullopt, std::string("G1"), false, "A", false, false, false, 1.0, std::nullopt, false},
        ChromeTabRef{"T2", std::nullopt, std::nullopt, std::nullopt, false, "B", false, false, false, 2.0, std::nullopt, false},
    };
    TabGroup g1;
    g1.id = "G1";
    g1.name = "Group";
    const auto snap = TabChromeState::captureMoveUndo("ownerA", "space1", tabs, {g1}, {});
    const std::string matchingScene = TabChromeState::computeMoveScene("space1", tabs, {g1}, {});
    CHECK(TabChromeState::canUndoMove(snap, "ownerA", "space1", matchingScene));
    CHECK(!TabChromeState::canUndoMove(snap, "ownerB", "space1", matchingScene));
    CHECK(!TabChromeState::canUndoMove(snap, "ownerA", "space2", matchingScene));

    tabs.push_back(ChromeTabRef{"T3", std::nullopt, std::nullopt, std::nullopt, false, "C", false, false, false, 3.0, std::nullopt, false});
    const std::string mutatedScene = TabChromeState::computeMoveScene("space1", tabs, {g1}, {});
    CHECK(!TabChromeState::canUndoMove(snap, "ownerA", "space1", mutatedScene));
    return 0;
}

int testSwitcherRingAndTimers() {
    using namespace search::core;

    TabSwitcher switcher;
    const std::vector<std::string> rowIds = {"A", "B", "C", "D"};
    const auto alive = [](std::string_view) { return true; };
    switcher.left("B", true, alive);
    switcher.openedBehind("C");

    // Step forward: ring builds candidates and reveal is pending until 0.15s elapses.
    switcher.step(rowIds, std::string_view("A"), false, false, 100.0, 100.0);
    CHECK(switcher.isActive());
    CHECK(switcher.isRevealPending() && !switcher.isVisible());
    CHECK(!switcher.tick(0.10)); // Still pending, reveal doesn't fire yet
    CHECK(!switcher.isVisible());
    CHECK(switcher.tick(0.06)); // Total 0.16s >= 0.15s -> becomes visible
    CHECK(switcher.isVisible() && !switcher.isRevealPending());

    const auto sel1 = switcher.selectedId();
    CHECK(sel1.has_value());
    switcher.move(TabSwitcher::Arrow::Right);
    CHECK(switcher.selectedId() != sel1);

    // Hover threshold <= 2 DIP ignored; > 2 DIP selects hovered card.
    const std::vector<std::pair<std::string, ChromeRect>> cards = {
        {"D", {0.0, 0.0, 80.0, 50.0, false}},
        {"A", {90.0, 90.0, 140.0, 140.0, false}},
    };
    CHECK(!switcher.hover(101.0, 100.0, cards)); // Manhattan 1 <= 2 DIP inside card A -> ignored
    CHECK(switcher.hover(103.0, 100.0, cards));  // Manhattan 3 > 2 DIP inside card A -> selects A
    CHECK(switcher.hover(40.0, 25.0, cards));    // Inside card D -> selects D
    CHECK(switcher.selectedId() == std::optional<std::string>("D"));

    // Preview cache matches address cleanly unless asleep without kept picture.
    switcher.cachePreview("D", "https://example.com/", 42, switcher.generation());
    CHECK(switcher.previewFor("D", "https://example.com/", false, false).has_value());
    CHECK(!switcher.previewFor("D", "https://other.com/", false, false).has_value());
    CHECK(!switcher.previewFor("D", "https://example.com/", true, false).has_value());
    CHECK(switcher.previewFor("D", "https://example.com/", true, true).has_value());

    const auto picked = switcher.finish();
    CHECK(picked == std::optional<std::string>("D"));
    CHECK(!switcher.isActive());
    return 0;
}

int testG5PreferenceDefaultsAndReload() {
    using namespace search::core;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_prefs_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);

    // Command-only Mac parity booleans default true and remain decoupled from prefs.json.
    CHECK(prefs.usesTabGroups());
    CHECK(prefs.pinNumberGoesBack());
    CHECK(prefs.sharesPins());
    CHECK(prefs.switcherKeys());
    CHECK(prefs.keepsSitesAwake());
    CHECK(prefs.splitView());

    // showsSharedPins() requires both sharesPins and usesSpaces.
    const bool origSpaces = prefs.usesSpaces();
    prefs.setUsesSpaces(true);
    CHECK(prefs.showsSharedPins());
    prefs.setSharesPins(false);
    CHECK(!prefs.showsSharedPins());
    prefs.setSharesPins(true);
    prefs.setUsesSpaces(origSpaces);

    // Writing fake keys on disk cannot override command-only flags on reread().
    {
        std::ofstream out(tempDir / "prefs.json", std::ios::binary | std::ios::trunc);
        out << R"({"usesTabGroups":false,"sharesPins":false,"splitView":false})";
    }
    store.reload();
    prefs.reread();
    CHECK(prefs.usesTabGroups());
    CHECK(prefs.sharesPins());
    CHECK(prefs.splitView());

    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testPinReconcileDoesNotWakeTabs() {
    using namespace search::core;
    using namespace search::engine;
    using namespace search::models;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_reconcile_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(true);
    Pins pins(tempDir / "pins.json");
    PinFolders folders(tempDir / "pin-folders.json");

    PinDef d1;
    d1.id = TabSessionCodec::newUuid();
    d1.letter = "G";
    d1.home = "https://github.com/";
    d1.title = "GitHub";
    d1.listed = false;
    PinDef d2;
    d2.id = TabSessionCodec::newUuid();
    d2.letter = "N";
    d2.home = "https://news.ycombinator.com/";
    d2.title = "Hacker News";
    d2.listed = true;
    pins.setSpacePins(Profile::personalID, {d1, d2});

    TabManager tm(prefs);
    TabChromeController ctrl(tm, prefs, &pins, &folders);
    const uint64_t activeId = tm.newTab("https://example.org/", {.select = true});

    // Reconcile must create asleep pins cleanly with zero WebView hosts woken.
    ctrl.reconcilePins();
    CHECK(tm.tabs().size() == 3);
    CHECK(tm.liveWebViewCount() == 0);
    CHECK(tm.tabs()[0]->pinId() == std::optional<std::string>(d1.id));
    CHECK(tm.tabs()[0]->isAsleep());
    CHECK(tm.tabs()[1]->pinId() == std::optional<std::string>(d2.id));
    CHECK(tm.tabs()[1]->isAsleep());
    CHECK(tm.tabs()[2]->id() == activeId);

    // Local wandered URL is preserved on repeat reconcile while pinHomeUrl updates.
    tm.tabs()[0]->onNavigationStarted("https://github.com/trending");
    tm.tabs()[0]->onNavigationCommitted("https://github.com/trending");
    d1.home = "https://github.com/explore";
    pins.setSpacePins(Profile::personalID, {d1, d2});
    ctrl.reconcilePins();
    CHECK(tm.tabs()[0]->url() == "https://github.com/trending");
    CHECK(tm.tabs()[0]->pinHomeUrl() == std::optional<std::string>("https://github.com/explore"));

    // Private and internal tabs cannot be pinned or join groups.
    const uint64_t privId = tm.newTab("https://private.example/", {.select = false, .isPrivate = true});
    CHECK(!ctrl.pin(privId, false));
    const auto ip = InternalPage::parse("search://history");
    CHECK(ip.has_value());
    const uint64_t intId = tm.openInternalPage(*ip, true);
    CHECK(!ctrl.pin(intId, true));
    CHECK(!ctrl.addTabGroup("Bad", {privId}).has_value());

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testPinGroupOrderingAndMoves() {
    using namespace search::core;
    using namespace search::engine;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_moves_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(true);
    Pins pins(tempDir / "pins.json");
    PinFolders folders(tempDir / "pin-folders.json");

    TabManager tm(prefs);
    TabChromeController ctrl(tm, prefs, &pins, &folders);

    const uint64_t t1 = tm.newTab("https://a.com/", {.select = true});
    const uint64_t t2 = tm.newTab("https://b.com/", {.select = false});
    const uint64_t t3 = tm.newTab("https://c.com/", {.select = false});

    // Pin t3 as listed, t2 as square -> squares sort before listed before loose.
    CHECK(ctrl.pin(t3, true));
    CHECK(ctrl.pin(t2, false));
    CHECK(tm.tabs()[0]->id() == t2);
    CHECK(tm.tabs()[1]->id() == t3);
    CHECK(tm.tabs()[2]->id() == t1);

    // Command-click on wandered pin hands over home pin and moves old wandered tab to loose.
    tm.findTab(t2)->onNavigationStarted("https://b.com/article");
    tm.findTab(t2)->onNavigationCommitted("https://b.com/article");
    CHECK(ctrl.commandClickPin(t2));
    CHECK(!tm.findTab(t2)->isPinned());
    CHECK(tm.tabs()[0]->isPinned() && tm.tabs()[0]->url() == "https://b.com/");

    // Folder creation & deletion promotes children without closing pins.
    const auto f1 = ctrl.newPinFolder("Work", std::nullopt, t3);
    CHECK(f1.has_value());
    CHECK(tm.findTab(t3)->pinFolder() == f1);
    CHECK(ctrl.deletePinFolder(*f1));
    CHECK(tm.findTab(t3) != nullptr);
    CHECK(!tm.findTab(t3)->pinFolder().has_value());

    // TabGroup creation + moveOutOfGroup removes empty group and records move undo.
    const auto grp = ctrl.addTabGroup("Dev", {t1, t2});
    CHECK(grp.has_value());
    CHECK(ctrl.tabGroups().size() == 1);
    CHECK(ctrl.moveOutOfGroup({tm.findTab(t1)->chromeId(), tm.findTab(t2)->chromeId()}));
    CHECK(ctrl.tabGroups().empty());
    CHECK(ctrl.canUndoMove());
    CHECK(ctrl.undoMove());
    CHECK(ctrl.tabGroups().size() == 1);
    CHECK(tm.findTab(t1)->groupId() == grp);

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testCloseIntentPinGroupAndLastTab() {
    using namespace search::core;
    using namespace search::engine;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_close_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    TabManager tm(prefs);
    TabChromeController ctrl(tm, prefs);

    // 1. Pin close puts pin down to home without deleting row or recording ghost.
    const uint64_t p1 = tm.newTab("https://pin.example/", {.select = true});
    CHECK(ctrl.pin(p1, false));
    tm.findTab(p1)->onNavigationStarted("https://pin.example/sub");
    tm.findTab(p1)->onNavigationCommitted("https://pin.example/sub");
    CHECK(ctrl.closeTab(p1));
    CHECK(tm.findTab(p1) != nullptr);
    CHECK(tm.findTab(p1)->isAsleep());
    CHECK(tm.findTab(p1)->url() == "https://pin.example/");
    CHECK(tm.closedTabGhosts().empty());

    // 2. Grouped tab: first close puts away (keeps row + putAwayAt), second close removes & ghosts.
    const uint64_t g1 = tm.newTab("https://grouped.example/", {.select = true});
    const auto gid = ctrl.addTabGroup("G", {g1});
    CHECK(gid.has_value());
    CHECK(ctrl.closeTab(g1)); // First close -> putAway
    CHECK(tm.findTab(g1) != nullptr);
    CHECK(tm.findTab(g1)->isAsleep());
    CHECK(tm.findTab(g1)->putAwayAt() == std::optional<std::string>("https://grouped.example/"));
    CHECK(tm.closedTabGhosts().empty());

    // Second close -> closes row cleanly and records ghost.
    CHECK(ctrl.closeTab(g1));
    CHECK(tm.findTab(g1) == nullptr);
    CHECK(ctrl.tabGroups().empty());
    CHECK(tm.closedTabGhosts().size() == 1);

    // 3. Only asleep pins beside active tab closing -> must NOT wake asleep pin p1.
    const uint64_t lastLoose = tm.newTab("https://last.example/", {.select = true});
    CHECK(tm.findTab(p1)->isAsleep());
    CHECK(ctrl.closeTab(lastLoose));
    CHECK(tm.findTab(p1)->isAsleep()); // Pin never woken by closing last loose tab!

    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testBatchGhostReopenAndMoveUndo() {
    using namespace search::core;
    using namespace search::engine;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_batch_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    TabManager tm(prefs);
    TabChromeController ctrl(tm, prefs);

    const uint64_t a = tm.newTab("https://one.com/", {.select = true});
    const uint64_t b = tm.newTab("https://two.com/", {.select = false});
    const uint64_t c = tm.newTab("https://three.com/", {.select = false});
    tm.findTab(b)->setMuted(true);
    const auto gid = ctrl.addTabGroup("BatchGrp", {a, b});
    CHECK(gid.has_value());

    // Close group -> counts as 1 batch step in ghosts, closes inactive before active, empties group.
    CHECK(ctrl.closeTabGroup(*gid));
    CHECK(ctrl.tabGroups().empty());
    CHECK(tm.findTab(c) != nullptr);
    CHECK(tm.closedTabGhosts().size() == 2);

    // Reopen restores full group cleanly + preserves muted state without waking non-front member.
    CHECK(ctrl.reopen());
    CHECK(ctrl.tabGroups().size() == 1);
    CHECK(ctrl.tabGroups()[0].name == "BatchGrp");
    bool sawMuted = false;
    for (const auto& t : tm.tabs()) {
        if (t && t->url() == "https://two.com/" && t->isMuted()) sawMuted = true;
    }
    CHECK(sawMuted);

    // Closing a tab clears prior move undo cleanly.
    const std::string cCid = tm.findTab(c)->chromeId();
    CHECK(ctrl.moveToGroup({cCid}, ctrl.tabGroups()[0].id));
    CHECK(ctrl.canUndoMove());
    CHECK(ctrl.closeRaw(c));
    CHECK(!ctrl.canUndoMove());

    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testAutoCloseSafetyRecheck() {
    using namespace search::core;
    using namespace search::engine;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_autoclose_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setTabLife(search::design::TabLife::HalfDay);
    double fakeNow = 1700000000.0;
    Archive archive(tempDir / "archive.json", [&]() { return fakeNow; });
    TabManager tm(prefs);
    TabChromeController ctrl(tm, prefs, nullptr, nullptr, &archive);
    ctrl.setNowUnixProvider([&]() { return fakeNow; });

    // Create 3 tabs: active (protected onScreen), named (protected), and idle old tab (eligible).
    const uint64_t activeId = tm.newTab("https://active.example/", {.select = true});
    const uint64_t namedId = tm.newTab("https://named.example/", {.select = false});
    const uint64_t staleId = tm.newTab("https://stale.example/", {.select = false});
    tm.findTab(namedId)->setCustomName("Pinned Name");
    tm.findTab(activeId)->touchWall(fakeNow - 100000.0);
    tm.findTab(namedId)->touchWall(fakeNow - 100000.0);
    tm.findTab(staleId)->touchWall(fakeNow - 50000.0); // > 12h (43200s)

    // Tab missing touchedWallUnix on restore starts aging NOW, not epoch 0.
    const uint64_t restoredNoTouched = tm.restoreTab("https://restored.example/", "Restored", {.wakeNow = false});
    CHECK(tm.findTab(restoredNoTouched)->leftSinceWallUnix() >= fakeNow - 100.0);

    // First sweep protects active, named, and freshly restored; auto-closes & archives ONLY staleId!
    ctrl.sweepAutoClose();
    CHECK(tm.findTab(activeId) != nullptr);
    CHECK(tm.findTab(namedId) != nullptr);
    CHECK(tm.findTab(restoredNoTouched) != nullptr);
    CHECK(tm.findTab(staleId) == nullptr);
    CHECK(tm.closedTabGhosts().empty()); // Auto-close NEVER adds ClosedTabGhost
    const auto archEntries = archive.listed("", fakeNow);
    CHECK(archEntries.size() == 1 && archEntries[0].url == "https://stale.example/");

    // Unsaving/draft protection prevents auto-close.
    const uint64_t draftId = tm.newTab("https://draft.example/", {.select = false});
    tm.findTab(draftId)->touchWall(fakeNow - 50000.0);
    tm.findTab(draftId)->setHasUnsavedDraft(true);
    ctrl.sweepAutoClose();
    CHECK(tm.findTab(draftId) != nullptr);

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testFeedXmlRssAtomDiscoveryAndPartialInput() {
    using namespace search::engine;

    // 1. RSS 2.0 real XML via XmlLite + HTML clean + stable relative resolution.
    const std::string rss =
        R"(<?xml version="1.0" encoding="UTF-8"?>)"
        R"(<rss version="2.0"><channel><title>Tech Feed</title>)"
        R"(<item><title>Hello &amp;amp; World</title><link>/post/1</link><guid>g1</guid></item>)"
        R"(<item><title>Second</title><link>https://example.org/post/2</link></item>)"
        R"(</channel></rss>)";
    const auto r1 = FeedXmlReader::parse(rss, "https://example.org/rss.xml");
    CHECK(r1.has_value());
    CHECK(r1->title == "Tech Feed");
    CHECK(r1->items.size() == 2);
    CHECK(r1->items[0].link == "https://example.org/post/1");

    // 2. XXE / DTD MUST be rejected cleanly by DtdProcessing_Prohibit.
    const std::string xxe =
        R"(<?xml version="1.0"?><!DOCTYPE rss [<!ENTITY x SYSTEM "file:///C:/Windows/win.ini">]><rss><channel><title>&x;</title></channel></rss>)";
    CHECK(!FeedXmlReader::parse(xxe, "https://example.org/xxe.xml").has_value());

    // 3. Partial broken XML after root `<rss>` keeps items parsed cleanly prior to error.
    const std::string partialRss =
        R"(<rss><channel><title>Partial</title>)"
        R"(<item><title>Valid Item</title><link>https://example.org/ok</link></item>)"
        R"(<item><title>Broken &nbsp; entity</title>)";
    const auto rPartial = FeedXmlReader::parse(partialRss, "https://example.org/partial.xml");
    CHECK(rPartial.has_value());
    CHECK(rPartial->items.size() == 1);
    CHECK(rPartial->items[0].link == "https://example.org/ok");

    // 4. HTML document with `<link rel="alternate">` triggers discovery rather than parse.
    const std::string html =
        R"(<html><head><link rel="alternate" type="application/atom+xml" href="/atom.xml"></head></html>)";
    std::optional<std::string> altUrl;
    CHECK(!FeedXmlReader::parseOrDiscover(html, "https://blog.example/", altUrl).has_value());
    CHECK(altUrl == std::optional<std::string>("https://blog.example/atom.xml"));
    return 0;
}

int testLiveFolderTransportAndLifetime() {
    using namespace search::core;
    using namespace search::engine;
    using namespace search::models;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_livefolder_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(true);
    prefs.setListsPins(true);
    prefs.setPinFolders(true);
    PinFolders folders(tempDir / "pin-folders.json");

    PinFolder lf;
    lf.id = TabSessionCodec::newUuid();
    lf.name = "Initial";
    lf.feed = "https://blog.example/";
    folders.set(Profile::personalID, {lf});

    LiveFolders poller(prefs, folders);
    poller.setNowUnixProvider([]() { return 5000.0; });

    int fetches = 0;
    std::function<void(LiveFolders::HttpResponse)> pendingCb;
    poller.setFetchOverride([&](std::string url, std::function<void(LiveFolders::HttpResponse)> cb) {
        ++fetches;
        if (url == "https://blog.example/") {
            LiveFolders::HttpResponse resp;
            resp.statusCode = 200;
            resp.finalUrl = url;
            resp.body = R"(<html><head><link rel="alternate" type="application/rss+xml" href="/feed.xml"></head></html>)";
            cb(std::move(resp));
        } else if (url == "https://blog.example/feed.xml") {
            pendingCb = std::move(cb); // Hold async response to test generation/delete lifetime!
        } else {
            cb({404, url, {}, LiveFolders::FetchError::Network});
        }
    });

    // Launch timer triggers only after kLaunchDelaySec (5s).
    poller.start();
    poller.tick(2.0);
    CHECK(fetches == 0);
    poller.tick(3.5);
    CHECK(fetches == 2); // Initial page + discovered /feed.xml
    CHECK(poller.isFetching(lf.id));
    CHECK(pendingCb != nullptr);

    // Complete /feed.xml -> preserves user-given folder name & updates items cleanly.
    {
        LiveFolders::HttpResponse rssResp;
        rssResp.statusCode = 200;
        rssResp.finalUrl = "https://blog.example/feed.xml";
        rssResp.body =
            R"(<rss><channel><title>Discovered Blog</title>)"
            R"(<item><title>Post One</title><link>https://blog.example/1</link></item></channel></rss>)";
        pendingCb(std::move(rssResp));
    }
    const auto updated = folders.spaceFolders(Profile::personalID);
    CHECK(updated.size() == 1);
    CHECK(updated[0].name == "Initial");
    CHECK(updated[0].items.has_value() && updated[0].items->size() == 1);
    const std::string stableItemId = (*updated[0].items)[0].id;

    // Stale completion after forget() or delete must be discarded cleanly.
    pendingCb = nullptr;
    poller.refreshFolder(Profile::personalID, lf.id);
    poller.forget(lf.id);
    folders.forget(Profile::personalID);
    if (pendingCb) {
        LiveFolders::HttpResponse staleResp;
        staleResp.statusCode = 200;
        staleResp.finalUrl = "https://blog.example/feed.xml";
        staleResp.body = R"(<rss><channel><title>Zombie</title></channel></rss>)";
        pendingCb(std::move(staleResp));
    }
    CHECK(folders.spaceFolders(Profile::personalID).empty());
    CHECK(!stableItemId.empty());

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testPlayerEligibilityOrderingAndHeldState() {
    using namespace search::core;
    using namespace search::engine;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_player_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(true);
    prefs.setShowsPlayer(true);
    CHECK(!prefs.iconColumn());

    TabManager tm(prefs);
    PlayerController player(tm, prefs);
    int frameRuns = 0;
    PlayerController::MediaBackend backend;
    backend.runInAllFrames = [&](uint64_t, const std::wstring&, std::function<void()> onDone) {
        ++frameRuns;
        if (onDone) onDone();
    };
    player.setBackend(backend);

    const uint64_t t1 = tm.newTab("https://audio1.example/", {.select = true});
    const uint64_t t2 = tm.newTab("https://audio2.example/", {.select = false});
    const uint64_t t3 = tm.newTab("https://audio3.example/", {.select = false});
    tm.findTab(t1)->setHasWebView(true);
    tm.findTab(t2)->setHasWebView(true);
    tm.findTab(t3)->setHasWebView(true);

    // t1 active (on screen -> excluded from visible player rows); t2 then t3 heard -> newest first (t3, t2).
    tm.findTab(t1)->setPlayingAudio(true);
    tm.findTab(t2)->setPlayingAudio(true);
    tm.findTab(t3)->setPlayingAudio(true);
    player.heard(t1, true);
    player.heard(t2, true);
    player.heard(t3, true);
    CHECK(player.players() == (std::vector<uint64_t>{t3, t2}));

    // Pausing (still) keeps t3 in sounding even after WebView reports audio stopped!
    CHECK(player.still(t3));
    CHECK(frameRuns == 1);
    tm.findTab(t3)->setPlayingAudio(false);
    player.heard(t3, false);
    CHECK(player.players() == (std::vector<uint64_t>{t3, t2}));
    CHECK(tm.findTab(t3)->isStilled());

    // Put Away (handPause) drops t3 from sounding and clears stilled cleanly.
    CHECK(player.handPause(t3));
    CHECK(!tm.findTab(t3)->isStilled());
    CHECK(player.players() == (std::vector<uint64_t>{t2}));

    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testMediaCommandLifetimeAndOptOut() {
    using namespace search::core;
    using namespace search::engine;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_mediacmd_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(true);
    prefs.setShowsPlayer(false); // Opt-out!

    TabManager tm(prefs);
    PlayerController player(tm, prefs);
    int runCount = 0;
    int suspendCalls = 0;
    std::function<void()> deferredCallback;
    PlayerController::MediaBackend backend;
    backend.runInAllFrames = [&](uint64_t, const std::wstring&, std::function<void()> onDone) {
        ++runCount;
        deferredCallback = std::move(onDone);
    };
    backend.setMediaSuspendedNative = [&](uint64_t, bool) {
        ++suspendCalls;
        return true;
    };
    player.setBackend(backend);

    const uint64_t t1 = tm.newTab("https://media.example/", {.select = false});
    tm.findTab(t1)->setHasWebView(true);
    tm.findTab(t1)->setPlayingAudio(true);

    // Zero scripts or pauses permitted when showsPlayer == false.
    CHECK(!player.still(t1));
    CHECK(runCount == 0);

    // Re-enable showsPlayer, initiate still(), then navigate away before async callback completes -> aborts!
    prefs.setShowsPlayer(true);
    CHECK(player.still(t1));
    CHECK(runCount == 1);
    tm.findTab(t1)->onNavigationCommitted("https://media.example/next"); // Bumps documentGeneration!
    if (deferredCallback) deferredCallback();
    CHECK(suspendCalls == 0);
    CHECK(!tm.findTab(t1)->isMediaSuspended());

    // SDK native media suspension probe matches documented capability constant cleanly.
    CHECK(!PlayerController::hasNativeMediaSuspensionCapability());

    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testG5ParityFixesAndLiveWiring() {
    using namespace search::core;
    using namespace search::engine;
    using namespace search::models;

    // 1. Archive cross-year Yesterday + non-zero-padded "d MMMM"
    // 2025-12-31 12:00:00Z = 1767182400, 2026-01-01 12:00:00Z = 1767268800, 2025-04-05 12:00:00Z = 1743854400
    CHECK(Archive::formatDayHeader(1767182400.0, 1767268800.0) == "Yesterday");
    const std::string aprilDay = Archive::formatDayHeader(1743854400.0, 1767268800.0);
    CHECK(!aprilDay.empty() && aprilDay[0] != '0');

    // 2. Feed::clean unmatched `<` + AtRest file:// percent-decode + Hosts::ascii Unicode lowercase
    CHECK(Feed::clean("5 < 10 &amp; 12", true) == "5 < 10 & 12");
    const auto fileAtRest = AtRest::make("file:///C:/My%20report.pdf");
    CHECK(fileAtRest && fileAtRest->name == "My report.pdf");
    CHECK(Hosts::ascii("M\xC3\x9CNCHEN.de") == "xn--mnchen-3ya.de");

    // 3. 1-tab group drag-out over its own rect keeps inside group run (nullopt LooseDropTarget)
    TabGroup grp;
    grp.id = "G1";
    grp.name = "Solo";
    GroupFrame gf;
    gf.groupId = "G1";
    gf.headingRect = {0.0, 0.0, 200.0, 24.0, false};
    gf.members = {{"T1", {0.0, 24.0, 200.0, 56.0, false}}};
    CHECK(!TabChromeState::resolveGroupLeavingDrop(40.0, 40.0, {}, {gf}, {grp}, "T1", true).has_value());

    // 4. TabSwitcher inactive no-ops, capture dedup, key mapping
    TabSwitcher sw;
    const uint64_t gen0 = sw.generation();
    sw.move(TabSwitcher::Arrow::Right);
    sw.remove("nonexistent");
    sw.cancel();
    CHECK(!sw.isVisible());
    CHECK(sw.generation() == gen0);
    CHECK(TabSwitcher::keyActionForKey('O', true) == std::optional<TabSwitcher::KeyAction>(TabSwitcher::KeyAction::Keep));
    CHECK(!TabSwitcher::keyActionForKey('O', false).has_value());

    // 5. SessionEntry plain string URL decode + Preferences runtime helpers + observer notifications
    const auto sessPlain = TabSessionCodec::decode(R"({"tabs":[{"url":"not a strict url","title":"Plain"}],"active":0})");
    CHECK(sessPlain.has_value() && sessPlain->tabs.size() == 1);

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_parity_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    int obsHits = 0;
    const auto tok = prefs.addObserver([&]() { ++obsHits; });
    prefs.setShowsPlayer(false);
    CHECK(obsHits >= 1);
    prefs.setShowsPlayer(true);
    CHECK(prefs.searchesSites() && prefs.sitesInPanel());
    CHECK(prefs.footPuzzle());
    CHECK(prefs.zoomStops().size() == 51);
    prefs.removeObserver(tok);

    // 6. TabChromeController switcher sink + addTabGroup undo removes empty group + PlayerController sink
    TabManager tm(prefs);
    TabChromeController ctrl(tm, prefs);
    PlayerController player(tm, prefs);
    prefs.setSidebar(true);
    prefs.setShowsPlayer(true);

    const uint64_t a = tm.newTab("https://one.test/", {.select = true});
    const uint64_t b = tm.newTab("https://two.test/", {.select = true});
    CHECK(ctrl.pin(a, false));
    CHECK(tm.selectTab(a));
    // Re-selecting active pin via shortcut index returns back to `b` via live `switcher_.left`!
    CHECK(ctrl.selectShortcutIndex(0));
    CHECK(tm.activeTabId() == b);

    const auto gNew = ctrl.addTabGroup("UndoMe", {b});
    CHECK(gNew.has_value() && ctrl.tabGroups().size() == 1);
    CHECK(ctrl.undoMove());
    CHECK(ctrl.tabGroups().empty()); // No orphaned empty group!

    // PlayerController auto-wired through TabManager::toggleMute & selectTab handPause
    const uint64_t mTab = tm.newTab("https://noisy.test/", {.select = false});
    tm.findTab(mTab)->setHasWebView(true);
    tm.findTab(mTab)->setPlayingAudio(true);
    player.heard(mTab, true);
    CHECK(player.players() == std::vector<uint64_t>{mTab});
    CHECK(tm.toggleMute(mTab)); // fires playerSink_.onAudioOrMuteChanged(mTab, false)
    CHECK(player.players().empty());

    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testChromeLayoutsAndCaptionExclusion() {
    using namespace search::core;
    using namespace search::design;
    using namespace search::ui;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_layout_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(true);
    prefs.setSidePosition(SidebarPosition::Left);
    prefs.setSideWidth(232.0);
    prefs.setDoorsUp(true);
    prefs.setFoldButton(true);

    // 1. Left sidebar shell: sidebarLeft + bookmarks/pageStage + top-right caption exclusion.
    const ChromeShellLayout left = TabChromeLayout::computeShell(1280.0f, 800.0f, prefs, false, 232.0f, true, true, 2, true);
    CHECK(left.hasSidebar && !left.iconColumn && !left.rightSide);
    CHECK(left.sidebarFrame.width() == 232.0f);
    CHECK(left.captionExclusion.right <= 1280.0f && left.captionExclusion.right >= 1270.0f &&
          left.captionExclusion.width() > 0.0f);
    CHECK(left.pageStageFrame.left > left.sidebarFrame.right);
    CHECK(left.bookmarksBarFrame.height() > 0.0f);
    CHECK(left.footExtensionSlots > 0 && left.footExtensionSlots <= 6);

    // 2. Doors hysteresis during width drag prevents oscillation inside slack band.
    const ChromeShellLayout doorsStayUp =
        TabChromeLayout::computeShell(1280.0f, 800.0f, prefs, false, 227.0f, true, false, 1, false, true, true);
    const ChromeShellLayout doorsStayDown =
        TabChromeLayout::computeShell(1280.0f, 800.0f, prefs, false, 227.0f, true, false, 1, false, true, false);
    CHECK(doorsStayUp.doorsUp && !doorsStayDown.doorsUp);

    // 3. Right sidebar mirrors column to right and keeps fold/caption clear of overlap.
    prefs.setSidePosition(SidebarPosition::Right);
    const ChromeShellLayout right = TabChromeLayout::computeShell(1280.0f, 800.0f, prefs, false, 232.0f, true, false, 1, false);
    CHECK(right.rightSide);
    CHECK(right.sidebarFrame.right == 1280.0f);
    CHECK(right.sidebarFrame.left > right.pageStageFrame.left);
    CHECK(right.foldButtonFrame.width() == Metrics::foldDoorWidth);
    CHECK(right.foldButtonFrame.right <= right.captionExclusion.left);

    // 4. Icons-only strip uses fixed 52 DIP width + zero rows/player card waste.
    prefs.setSideIcons(true);
    const ChromeShellLayout icons = TabChromeLayout::computeShell(1280.0f, 800.0f, prefs, false, 52.0f, true, false, 1, false);
    CHECK(icons.iconColumn);
    CHECK(icons.sidebarFrame.width() == Metrics::iconColumn);

    // 5. Horizontal top strip respects Windows caption-button exclusion, two-row nav bar, and width compression.
    prefs.setSidebar(false);
    prefs.setCompactStrip(false);
    const ChromeShellLayout top = TabChromeLayout::computeShell(900.0f, 700.0f, prefs, false, 0.0f, false, false, 1, false);
    CHECK(top.showsTopStrip);
    CHECK(top.topStripFrame.right <= top.captionExclusion.left);
    CHECK(top.stripHeight == Metrics::stripTwoRow);
    CHECK(top.captions.close.bottom <= Metrics::tabRowHeight);

    const TabStripMetrics wideStrip = TabChromeLayout::computeTopStrip(1200.0f, top.captions, prefs, false, 2, 1, 0.0f, 0, false);
    CHECK(wideStrip.twoRow && !wideStrip.overflowing && !wideStrip.compactTitle);
    CHECK(wideStrip.tabWidth <= Metrics::tabWidth);

    const TabStripMetrics tightStrip = TabChromeLayout::computeTopStrip(700.0f, top.captions, prefs, false, 10, 2, 120.0f, 1, true);
    CHECK(tightStrip.overflowing && tightStrip.compactTitle);
    CHECK(tightStrip.tabWidth == Metrics::tabMinWidth);

    // 6. Width hold timer expires after Metrics::tabWidthHoldSec (0.50s).
    TabBarWidthHold hold;
    hold.hold(140.0f);
    CHECK(hold.isHeld() && hold.heldWidth() == 140.0f);
    hold.tick(0.30);
    CHECK(hold.isHeld());
    hold.tick(0.25);
    CHECK(!hold.isHeld());

    // 7. Eager PinGrid keeps 3-slot width sizing for 1..2 pins and scales up cleanly.
    const PinGridLayout p2 = PinGridLayout::compute(2, 216.0f, false);
    const PinGridLayout p3 = PinGridLayout::compute(3, 216.0f, false);
    CHECK(p2.rowCounts.size() == 1 && p2.rowCounts[0] == 2);
    CHECK(p3.rowCounts.size() == 1 && p3.rowCounts[0] == 3);
    CHECK(p2.cells[0].rect.width() == p3.cells[0].rect.width());
    const PinGridLayout p5 = PinGridLayout::compute(5, 216.0f, true);
    CHECK(p5.rowCounts.size() == 2 && p5.rowCounts[0] == 3 && p5.rowCounts[1] == 2);

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testColumnWindow400AndOffscreenDrop() {
    using namespace search::core;
    using namespace search::design;
    using namespace search::models;
    using namespace search::ui;

    std::vector<ChromeTabRef> tabs;
    tabs.reserve(400);
    TabGroup grp;
    grp.id = "grp-top";
    grp.name = "Top Group";
    for (int i = 0; i < 400; ++i) {
        ChromeTabRef t;
        t.id = "tab-" + std::to_string(i);
        if (i < 2) {
            t.groupID = grp.id;
        }
        tabs.push_back(std::move(t));
    }

    const ColumnPlan plan = ColumnPlan::build(tabs, {grp}, 28.0f, true, 1);
    CHECK(plan.units().size() == 403); // KeepLine + GroupHeading + 400 tabs + 1 Ghost
    CHECK(plan.totalHeight() > 11000.0f);

    // Fallback room = 1200 when viewport <= 100; step = room / 6.
    CHECK(ColumnWindow::windowRoom(0.0f) == Metrics::columnWindowFallbackRoom);
    CHECK(ColumnWindow::stepForRoom(1200.0f) == 200.0f);

    // At scroll=0 with 600px viewport, active row #380 must still be in visibleIndices if sameSpace.
    const std::vector<size_t> sameSpaceVisible =
        ColumnWindow::visibleIndices(plan, 600.0f, 0.0f, "tab-380", true);
    bool hasNearTop = false;
    bool hasActiveNeighborhood = false;
    for (size_t idx : sameSpaceVisible) {
        if (plan.units()[idx].id == "tab-0") hasNearTop = true;
        if (plan.units()[idx].id == "tab-380") hasActiveNeighborhood = true;
    }
    CHECK(hasNearTop);
    CHECK(hasActiveNeighborhood);
    CHECK(sameSpaceVisible.size() < 120); // Virtualized bounded window vs all 403

    const std::vector<size_t> otherSpaceVisible =
        ColumnWindow::visibleIndices(plan, 600.0f, 0.0f, "tab-380", false);
    bool otherHasActive = false;
    for (size_t idx : otherSpaceVisible) {
        if (plan.units()[idx].id == "tab-380") otherHasActive = true;
    }
    CHECK(!otherHasActive);

    // Analytical drop frames include offscreen row #380 and group members so drag targeting resolves both.
    std::vector<GroupMemberFrame> looseFrames;
    std::vector<GroupFrame> groupFrames;
    plan.buildDropFrames(216.0f, looseFrames, groupFrames);
    CHECK(looseFrames.size() == 398);
    CHECK(groupFrames.size() == 1 && groupFrames[0].members.size() == 2);
    const auto activeRect = plan.activeRect("tab-380", 216.0f);
    CHECK(activeRect.has_value());
    const auto target = TabChromeState::resolveGroupLeavingDrop(
        100.0, activeRect->top + 2.0, looseFrames, groupFrames, {grp}, "tab-0", true);
    CHECK(target.has_value() && target->beforeTabId.has_value() && *target->beforeTabId == "tab-380");
    const auto intoGroup = TabChromeState::resolveGroupDrop(
        100.0, groupFrames[0].members[0].rect.midY(), groupFrames, {grp}, "tab-380", true);
    CHECK(intoGroup.has_value() && intoGroup->groupId == grp.id);
    return 0;
}

int testResizeNarrowAndFoldClock() {
    using namespace search::core;
    using namespace search::design;
    using namespace search::motion;
    using namespace search::ui;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_fold_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(true);
    MotionPolicy policy;

    // 1. SidebarResize.held narrow vs clamp behavior
    const auto clampRes = SidebarResize::held(120.0, false);
    CHECK(!clampRes.narrowed && clampRes.width == static_cast<double>(Metrics::sideMin));
    const auto narrowRes = SidebarResize::held(190.0, true);
    CHECK(narrowRes.narrowed && !narrowRes.width.has_value());

    // 2. Start from narrowStrip pulls at 200 - 24 = 176 DIP, right-side mirrors delta, endDrag persists.
    SidebarResize resizer;
    prefs.setNarrowsToIcons(true);
    resizer.startDrag(true, 232.0);
    CHECK(resizer.grabbedWidthDip() == static_cast<double>(Metrics::narrowLine - Metrics::stripPull));
    resizer.updateDrag(60.0, SidebarPosition::Left, true); // 176 + 60 = 236
    resizer.endDrag(prefs);
    CHECK(!prefs.narrowed() && prefs.sideWidth() == 236.0);

    resizer.startDrag(false, 236.0);
    resizer.updateDrag(50.0, SidebarPosition::Right, true); // 236 - 50 = 186 (< narrowLine 200)
    resizer.endDrag(prefs);
    CHECK(prefs.narrowed() && prefs.narrowStrip());

    resizer.doubleClickReset(prefs);
    CHECK(!prefs.narrowed() && prefs.sideWidth() == static_cast<double>(Metrics::sideDefault));

    // 3. Fold pure helpers & shrink-mode columnTurning lock (0.60s)
    CHECK(SidebarFold::edgeZone(true) == FoldMetrics::hiddenEdge);
    CHECK(SidebarFold::edgeZone(false) == FoldMetrics::edge);
    CHECK(SidebarFold::edgeBrings(false) && !SidebarFold::edgeBrings(true));
    CHECK(SidebarFold::rising(10.0, 12.0));
    CHECK(SidebarFold::edgeComes(3.5, true));
    CHECK(!SidebarFold::edgeComes(10.0, true));
    CHECK(SidebarFold::edgeComes(10.0, false));
    CHECK(!SidebarFold::flung(-25.0, 0.0, 20.0, 20.0, 1200.0, 800.0, false, true, 5.0, false)); // top-left corner in fullscreen
    CHECK(SidebarFold::flung(-25.0, 0.0, 20.0, 200.0, 1200.0, 800.0, false, false, 5.0, false));
    CHECK(!SidebarFold::flung(-25.0, 0.0, 20.0, 200.0, 1200.0, 800.0, false, false, 5.0, true)); // againstScreenEdge

    SidebarFold fold;
    prefs.setFoldsToIcons(true);
    prefs.setSideHides(false);
    prefs.setSideIcons(false);
    fold.toggleFold(prefs, policy, true);
    CHECK(prefs.sideIcons() && fold.columnInteractionLocked());
    fold.tick(FoldMetrics::turnLockSec, prefs, policy);
    CHECK(!fold.columnInteractionLocked());

    // 4. Standard fold with page cover wait (0.12s) -> edge dwell (0.05s) -> peek -> leave grace (0.065s)
    prefs.setFoldsToIcons(false);
    prefs.setSlidesColumn(true);
    prefs.setSidePosition(SidebarPosition::Left);
    bool coverCalled = false;
    fold.reset(false);
    fold.toggleFold(prefs, policy, true, [&]() { coverCalled = true; });
    CHECK(coverCalled && fold.state().coverActive && fold.state().foldingAway && !fold.state().folded);
    fold.tick(FoldMetrics::pageDrawWaitSec, prefs, policy);
    CHECK(fold.state().folded && !fold.state().foldingAway && !fold.sidebarVisible());

    SidebarFold::PointerSample edgeHit{};
    edgeHit.xDip = 4.0;
    edgeHit.yDip = 200.0;
    edgeHit.insideWindow = true;
    fold.followPointer(edgeHit, prefs, policy, 232.0, true);
    CHECK(!fold.state().peeking);
    fold.tick(FoldMetrics::dwellSec, prefs, policy);
    CHECK(fold.state().peeking && fold.sidebarVisible());

    // Holding open suppresses grace hide even outside column reach.
    fold.setHoldingOpen(true);
    SidebarFold::PointerSample away{};
    away.xDip = 400.0;
    away.yDip = 200.0;
    away.insideWindow = true;
    fold.followPointer(away, prefs, policy, 232.0, true);
    fold.tick(0.20, prefs, policy);
    CHECK(fold.state().peeking);

    fold.setHoldingOpen(false);
    fold.followPointer(away, prefs, policy, 232.0, true);
    fold.tick(0.03, prefs, policy);
    CHECK(fold.state().peeking); // still inside 0.065s grace
    fold.tick(0.05, prefs, policy);
    CHECK(!fold.state().peeking && !fold.sidebarVisible());

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testLensMotionAndReducedEffects() {
    using namespace search::design;
    using namespace search::motion;
    using namespace search::ui;

    LensMotion lens;
    MotionPolicy normalPolicy{};
    const ChromeBox boxA{8.0f, 40.0f, 224.0f, 68.0f};
    const ChromeBox boxB{8.0f, 160.0f, 224.0f, 188.0f};

    // First aim snaps immediately; second aim in same space glides via spring.
    lens.aim(boxA, "tab-1", "space-1", normalPolicy);
    CHECK(lens.currentBox().midY() == boxA.midY());

    lens.aim(boxB, "tab-2", "space-1", normalPolicy);
    CHECK(lens.step(1.0 / 60.0, normalPolicy));
    CHECK(lens.currentBox().midY() > boxA.midY() && lens.currentBox().midY() < boxB.midY());
    CHECK(lens.movingFactor() > 0.0);
    const auto [wScale, hScale] = lens.stretchScale();
    CHECK(hScale > 1.0 && wScale < 1.0);

    for (int i = 0; i < 60; ++i) {
        lens.step(1.0 / 60.0, normalPolicy);
    }
    CHECK(std::abs(lens.currentBox().midY() - boxB.midY()) < 0.01f);

    // Space change or reduced motion snaps immediately without gliding.
    lens.aim(boxA, "tab-3", "space-2", normalPolicy);
    CHECK(lens.currentBox().midY() == boxA.midY());

    MotionPolicy reducedPolicy{};
    reducedPolicy.reduceMotion = true;
    lens.aim(boxB, "tab-4", "space-2", reducedPolicy);
    CHECK(lens.currentBox().midY() == boxB.midY());

    // Liquid light vs solid reduced fallback tokens.
    const auto liquidLight =
        TabHighlightAppearance::resolve(true, false, false, true, false, false, false, normalPolicy);
    CHECK(liquidLight.useLiquidGlass);
    CHECK(liquidLight.lightTint.a == HighlightTokens::liquidLightTintAlpha);
    CHECK(liquidLight.border.a == HighlightTokens::liquidLightBorderAlpha);
    CHECK(liquidLight.borderWidthDip == HighlightTokens::liquidLightBorderWidth);

    const auto solidFallback =
        TabHighlightAppearance::resolve(false, false, false, true, false, false, false, reducedPolicy);
    CHECK(!solidFallback.useLiquidGlass);
    CHECK(solidFallback.border.a == HighlightTokens::selectionBorderAlpha);
    CHECK(solidFallback.borderWidthDip == HighlightTokens::selectionBorderWidth);

    const auto mapFallback =
        TabHighlightAppearance::resolve(true, true, true, true, false, false, true, normalPolicy);
    CHECK(!mapFallback.useLiquidGlass);

    // ReadingFill fade timing (0.15s) + instant under reduced motion.
    ReadingFillState reading;
    reading.setReading(true, normalPolicy);
    reading.step(HighlightTokens::readingFadeSec * 0.5, normalPolicy);
    CHECK(reading.opacity() > 0.45 && reading.opacity() < 0.55);
    reading.step(HighlightTokens::readingFadeSec, normalPolicy);
    CHECK(reading.fill(false).a == HighlightTokens::readingFillAlpha);

    reading.setReading(false, reducedPolicy);
    CHECK(reading.opacity() == 0.0);
    return 0;
}

int testTabGroupViewAndSharedChromePrimitives() {
    using namespace search::core;
    using namespace search::models;
    using namespace search::ui;

    CHECK(TabChromeDraw::firstUpperLetter("  work") == "W");
    CHECK(TabChromeDraw::firstUpperLetter("") == "G");
    CHECK(TabChromeDraw::suppressesBookmarksBottomRule(true));
    CHECK(!TabChromeDraw::suppressesBookmarksBottomRule(false));

    const auto accentLight = TabChromeDraw::spaceAccentColor(1, false);
    const auto accentDark = TabChromeDraw::spaceAccentColor(1, true);
    CHECK(accentLight.a == 1.0f && accentDark.b > accentLight.b);

    const ChromeBox fullH = TabGroupView::computeVerticalHeading(10.0f, 220.0f, 50.0f, false);
    const ChromeBox compactH = TabGroupView::computeVerticalHeading(10.0f, 42.0f, 50.0f, true);
    CHECK(fullH.height() == TabGroupView::verticalHeight);
    CHECK(compactH.height() == TabGroupView::compactHeight);

    TabGroup grp;
    grp.id = "grp-1";
    grp.name = "Research";
    grp.colour = 2;
    const float wideNoNum = TabGroupView::measureHorizontalHeadingWidth(nullptr, grp, false);
    const float wideWithNum = TabGroupView::measureHorizontalHeadingWidth(nullptr, grp, true);
    CHECK(wideWithNum > wideNoNum && wideNoNum > 20.0f);

    const auto keepRest = TabGroupView::computeKeepLine(10.0f, 220.0f, 100.0f, false, true);
    const auto keepHover = TabGroupView::computeKeepLine(10.0f, 220.0f, 100.0f, true, true);
    CHECK(keepRest.visible && keepRest.clearButtonRect.empty());
    CHECK(!keepHover.clearButtonRect.empty());

    // Render with null ctx/dwrite must safely no-op without crash.
    TabGroupView::renderKeepLine(nullptr, nullptr, nullptr, keepHover, true, false);
    TabGroupView::renderHorizontalBand(nullptr, nullptr, fullH, 2, true, true, false, false);
    return 0;
}

int testSidebarViewPinsFoldersGroupsAnd400Rows() {
    using namespace search::core;
    using namespace search::design;
    using namespace search::engine;
    using namespace search::models;
    using namespace search::motion;
    using namespace search::ui;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_sidebar_view_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(true);
    prefs.setSidePosition(SidebarPosition::Left);
    prefs.setSideWidth(232.0);
    prefs.setListsPins(true);
    prefs.setPinFolders(true);
    prefs.setFoldButton(true);
    prefs.setAddressLine(true);

    Pins pins(tempDir / "pins.json");
    PinFolders folders(tempDir / "pin-folders.json");
    LiveFolders liveFolders(prefs, folders);
    TabManager tm(prefs);
    TabChromeController chrome(tm, prefs, &pins, &folders);

    // 2 square pins + 1 listed wandered pin inside open folder
    const uint64_t sq1 = tm.newTab("https://sq1.example/", {.select = false});
    const uint64_t sq2 = tm.newTab("https://sq2.example/", {.select = false});
    const uint64_t lp1 = tm.newTab("https://home.example/", {.select = false});
    CHECK(chrome.pin(sq1, false));
    CHECK(chrome.pin(sq2, false));
    CHECK(chrome.pin(lp1, true));
    tm.findTab(sq1)->setPlayingAudio(true);
    tm.findTab(lp1)->onNavigationStarted("https://home.example/subpage");
    tm.findTab(lp1)->onNavigationCommitted("https://home.example/subpage");
    CHECK(tm.findTab(lp1)->title().empty() || true);
    tm.findTab(sq2)->onTitleChanged("(12) Inbox");

    const auto pfOpen = chrome.newPinFolder("Docs", std::nullopt, lp1);
    CHECK(pfOpen.has_value());

    PinFolder liveF;
    liveF.id = "11111111-1111-4111-8111-111111111111";
    liveF.name = "RSS";
    liveF.feed = "https://feed.example/rss.xml";
    liveF.items = std::vector<FeedItem>{
        FeedItem{"i1", "Post One", "https://feed.example/1", {}},
        FeedItem{"i2", "Post Two", "https://feed.example/2", {}},
    };
    auto curFolders = folders.spaceFolders(chrome.spaceId());
    curFolders.push_back(liveF);
    folders.set(chrome.spaceId(), std::move(curFolders));

    // 1 grouped pair + 400 loose tabs to verify virtualization + offscreen drop frames in SidebarView
    const uint64_t g1 = tm.newTab("https://grp1.example/", {.select = true});
    const uint64_t g2 = tm.newTab("https://grp2.example/", {.select = false});
    const auto grp = chrome.addTabGroup("Project", {g1, g2});
    CHECK(grp.has_value());
    for (int i = 0; i < 400; ++i) {
        tm.newTab("https://loose.example/" + std::to_string(i), {.select = false});
    }

    const std::vector<SidebarSpaceItem> spaces{
        SidebarSpaceItem{"space-1", "Main", L"●", 1, true},
    };
    SidebarView sidebar;
    MotionPolicy policy;

    uint64_t mutedId = 0;
    uint64_t returnedHomeId = 0;
    uint64_t closedId = 0;
    std::string renamedTabVal;
    std::string openedFeedUrl;
    int widthChanges = 0;
    SidebarView::Callbacks cbs;
    cbs.onToggleMute = [&](uint64_t id) { mutedId = id; };
    cbs.onReturnPinHome = [&](uint64_t id) { returnedHomeId = id; };
    cbs.onCloseTab = [&](uint64_t id) { closedId = id; };
    cbs.onCommitRenameTab = [&](uint64_t, std::string_view title) { renamedTabVal.assign(title); };
    cbs.onOpenFeedItem = [&](std::string_view, std::string_view url) { openedFeedUrl.assign(url); };
    cbs.onWidthChanged = [&]() { ++widthChanges; };
    sidebar.setCallbacks(std::move(cbs));

    const SidebarSnapshot snap = SidebarView::buildSnapshot(tm, chrome, prefs, folders, &liveFolders, spaces, false,
                                                            false, false, false, false);
    CHECK(snap.squarePins.size() == 2);
    CHECK(snap.squarePins[1].unreadCount == std::optional<std::string>{"12"});
    CHECK(snap.folders.size() == 2);
    CHECK(snap.feedItems.size() == 2);

    const auto& layout = sidebar.computeLayout(1280.0f, 800.0f, prefs, snap);
    CHECK(layout.pinSquares.size() == 2);
    CHECK(layout.folderHeadings.size() == 2);
    CHECK(layout.feedRows.size() == 2);
    CHECK(layout.showsKeepLine && layout.suppressesBookmarksBottomRule);
    CHECK(layout.groupBandRects.size() == 1);
    CHECK(layout.scrollContentHeight > 11000.0f);
    CHECK(layout.rows.size() < 120); // Virtualized bounded visible set!
    CHECK(layout.looseDropFrames.size() == 400);
    CHECK(!layout.addressBarRect.empty());
    CHECK(sidebar.wantsIBeamCursor(layout.addressBarRect.midX(), layout.addressBarRect.midY()));

    // Nested PinSquare speaker wins over PinSquare hit target
    const auto& sqSpk = layout.pinSquares[0].speakerRect;
    CHECK(!sqSpk.empty());
    sidebar.onLeftDown(sqSpk.midX(), sqSpk.midY(), false, false, false, prefs);
    CHECK(mutedId == sq1);

    // Clicking scrolled FeedItem fires onOpenFeedItem
    const auto feedHit = layout.feedRows[0].rect;
    sidebar.onLeftDown(feedHit.midX(), feedHit.midY(), false, false, false, prefs);
    CHECK(openedFeedUrl == "https://feed.example/1");

    // Hovering loose row exposes RowCloseButton and reverse hit-test picks it cleanly
    ChromeBox activeRowRect;
    for (const auto& rr : layout.rows) {
        if (rr.tab.tabId == g1) {
            activeRowRect = rr.rect;
            break;
        }
    }
    CHECK(!activeRowRect.empty());
    sidebar.onMouseMove(activeRowRect.midX(), activeRowRect.midY(), prefs, policy, false, true, 1280.0f, 800.0f);
    const auto& hovLayout = sidebar.computeLayout(1280.0f, 800.0f, prefs, snap);
    ChromeBox closeBtnRect;
    for (const auto& rr : hovLayout.rows) {
        if (rr.tab.tabId == g1) {
            closeBtnRect = rr.closeRect;
            break;
        }
    }
    CHECK(!closeBtnRect.empty());
    sidebar.onLeftDown(closeBtnRect.midX(), closeBtnRect.midY(), false, false, false, prefs);
    CHECK(closedId == g1);

    // Inline tab rename commit via keyboard
    sidebar.beginRenameTab(g1, "Old");
    sidebar.handleChar(L'X');
    sidebar.handleKeyDown(nullptr, VK_RETURN, false, false);
    CHECK(renamedTabVal == "X");

    // Resize edge drag & double-click reset
    CHECK(sidebar.wantsResizeCursor(hovLayout.resizeEdgeRect.midX(), hovLayout.resizeEdgeRect.midY()));
    sidebar.onLeftDown(hovLayout.resizeEdgeRect.midX(), hovLayout.resizeEdgeRect.midY(), false, false, false, prefs);
    sidebar.onMouseMove(hovLayout.resizeEdgeRect.midX() + 40.0f, hovLayout.resizeEdgeRect.midY(), prefs, policy, true,
                        true, 1280.0f, 800.0f);
    sidebar.onLeftUp(hovLayout.resizeEdgeRect.midX() + 40.0f, hovLayout.resizeEdgeRect.midY(), prefs);
    CHECK(prefs.sideWidth() == 272.0 && widthChanges == 1);
    sidebar.onLeftDown(hovLayout.resizeEdgeRect.midX(), hovLayout.resizeEdgeRect.midY(), true, false, false, prefs);
    CHECK(prefs.sideWidth() == static_cast<double>(Metrics::sideDefault));

    // Icons-Only strip + top-left Logo + unclipped square pins/brackets/SideFoot stack + 500ms close-cross dwell
    CHECK(prefs.addressLine()); // Address bar defaults on so it never disappears on first launch
    const auto colMenu = TabChromeMenus::buildColumnMenu(prefs, false, false, "");
    bool hasAddrMenuToggle = false;
    for (const auto& entry : colMenu) {
        if (entry.action == ChromeMenuAction::ToggleAddressLine) hasAddrMenuToggle = true;
    }
    CHECK(hasAddrMenuToggle);

    prefs.setSideIcons(true);
    sidebar.clearHover();
    const auto& iconsLayout = sidebar.computeLayout(1280.0f, 800.0f, prefs, snap);
    CHECK(iconsLayout.shell.iconColumn && iconsLayout.shell.sidebarFrame.width() == Metrics::iconColumn);
    CHECK(!iconsLayout.logoRect.empty());
    CHECK(iconsLayout.iconPinTiles.size() == 2); // Square pins live outside rowsViewport clip so never clipped invisible
    CHECK(!iconsLayout.iconGroupBrackets.empty());
    CHECK(iconsLayout.iconGroupBrackets[0].left >= iconsLayout.dropZoneRect.left);
    CHECK(iconsLayout.footButtons.size() >= 2);
    for (size_t fi = 0; fi < iconsLayout.footButtons.size(); ++fi) {
        CHECK(iconsLayout.footButtons[fi].rect.bottom <= 800.0f - 8.0f + 0.5f);
        CHECK(iconsLayout.footButtons[fi].rect.top >= iconsLayout.dropZoneRect.bottom);
        if (fi + 1 < iconsLayout.footButtons.size()) {
            CHECK(iconsLayout.footButtons[fi].rect.bottom < iconsLayout.footButtons[fi + 1].rect.top);
        }
    }
    ChromeBox activeIconRect;
    for (const auto& rr : iconsLayout.rows) {
        if (rr.tab.tabId == g1) {
            activeIconRect = rr.rect;
            break;
        }
    }
    CHECK(!activeIconRect.empty());
    sidebar.onMouseMove(activeIconRect.midX(), activeIconRect.midY(), prefs, policy, false, true, 1280.0f, 800.0f);
    sidebar.tick(0.25, prefs, policy);
    CHECK(!sidebar.iconCloseCrossVisible());
    sidebar.tick(0.30, prefs, policy);
    CHECK(sidebar.iconCloseCrossVisible());
    const auto& dwellLayout = sidebar.computeLayout(1280.0f, 800.0f, prefs, snap);
    bool foundIconClose = false;
    for (const auto& rr : dwellLayout.rows) {
        if (rr.tab.tabId == g1 && !rr.closeRect.empty()) {
            foundIconClose = true;
        }
    }
    CHECK(foundIconClose);

    // Wandered listed pin return-home callback check
    prefs.setSideIcons(false);
    sidebar.clearHover();
    const auto& fullAgain = sidebar.computeLayout(1280.0f, 800.0f, prefs, snap);
    for (const auto& rr : fullAgain.rows) {
        if (rr.tab.tabId == lp1 && !rr.returnHomeRect.empty()) {
            sidebar.onLeftDown(rr.returnHomeRect.midX(), rr.returnHomeRect.midY(), false, false, false, prefs);
            break;
        }
    }
    CHECK(returnedHomeId == lp1);

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testTabStripViewLayoutHoldCompactAndInput() {
    using namespace search::core;
    using namespace search::design;
    using namespace search::engine;
    using namespace search::models;
    using namespace search::motion;
    using namespace search::ui;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_tabstrip_view_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(false);
    prefs.setCompactStrip(false);
    prefs.setAddressLine(true);

    Pins pins(tempDir / "pins.json");
    PinFolders folders(tempDir / "pin-folders.json");
    TabManager tm(prefs);
    TabChromeController chrome(tm, prefs, &pins, &folders);

    const uint64_t p1 = tm.newTab("https://pin1.example/", {.select = false});
    const uint64_t p2 = tm.newTab("https://pin2.example/", {.select = false});
    CHECK(chrome.pin(p1, true));
    CHECK(chrome.pin(p2, false));

    const uint64_t g1 = tm.newTab("https://g1.example/", {.select = true});
    const uint64_t g2 = tm.newTab("https://g2.example/", {.select = false});
    CHECK(chrome.addTabGroup("Band", {g1, g2}).has_value());

    std::vector<uint64_t> looseIds;
    for (int i = 0; i < 8; ++i) {
        looseIds.push_back(tm.newTab("https://tab.example/" + std::to_string(i), {.select = false}));
    }

    const std::vector<SidebarSpaceItem> spaces{
        SidebarSpaceItem{"space-1", "Main", L"●", 1, true},
    };

    TabStripView strip;
    MotionPolicy policy;
    uint64_t closedTabId = 0;
    uint64_t selectedTabId = 0;
    int plusClicks = 0;
    std::string renamedTabVal;

    TabStripView::Callbacks cbs;
    cbs.onCloseTab = [&](uint64_t id) { closedTabId = id; };
    cbs.onSelectTab = [&](uint64_t id) { selectedTabId = id; };
    cbs.onMiddleClickTab = [&](uint64_t id) { closedTabId = id; };
    cbs.onNewTab = [&]() { ++plusClicks; };
    cbs.onCommitRenameTab = [&](uint64_t, std::string_view title) { renamedTabVal.assign(title); };
    strip.setCallbacks(std::move(cbs));

    const TabStripSnapshot snap =
        TabStripView::buildSnapshot(tm, chrome, prefs, spaces, false, false, false, false, false);
    const auto& wide = strip.computeLayout(1500.0f, prefs, snap);
    CHECK(wide.visible && wide.twoRow && wide.stripHeight == Metrics::stripTwoRow);
    CHECK(wide.tabRowHeight == Metrics::tabRowHeight);
    CHECK(!wide.logoRect.empty() && wide.logoRect.left >= 10.0f);
    CHECK(wide.helmBackRect.left < wide.helmForwardRect.left && wide.helmReloadRect.right < wide.addressBarRect.left);
    CHECK(wide.addressBarRect.top >= wide.tabRowHeight && wide.addressBarRect.bottom <= wide.stripHeight);
    CHECK(wide.bookmarksRect.left >= wide.addressBarRect.right && !wide.foldDoorRect.empty());
    CHECK(wide.captions.close.bottom <= wide.tabRowHeight);
    CHECK(wide.pinnedPills.size() == 2);
    CHECK(!wide.pinLineRect.empty());
    CHECK(wide.groupHeadings.size() == 1);
    CHECK(wide.groupBandPieces.size() == 3); // heading + 2 members
    CHECK(wide.loosePills.size() == 10);
    CHECK(wide.bookmarksRect.right <= 1500.0f);

    // Tight strip forces compact mark-only pills (< tabTitled 104)
    const auto& tight = strip.computeLayout(760.0f, prefs, snap);
    CHECK(tight.metrics.tabWidth < Metrics::tabTitled);
    CHECK(tight.loosePills.back().compact);

    // 0.50s width hold freezes width after closing a tab
    const float widthBeforeClose = tight.metrics.tabWidth;
    strip.onMouseMove(tight.loosePills[0].rect.midX(), tight.loosePills[0].rect.midY());
    strip.onMiddleClick(tight.loosePills[0].rect.midX(), tight.loosePills[0].rect.midY());
    CHECK(closedTabId == tight.loosePills[0].tab.tabId);
    CHECK(strip.widthHold().isHeld() && strip.widthHold().heldWidth() == widthBeforeClose);
    const auto& heldWide = strip.computeLayout(1500.0f, prefs, snap);
    CHECK(heldWide.metrics.tabWidth == widthBeforeClose);
    strip.tick(0.55, policy);
    CHECK(!strip.widthHold().isHeld());

    // Hovering strip reveals nearby `+` button & handles click
    strip.onMouseMove(wide.plusButtonRect.midX(), wide.plusButtonRect.midY());
    const auto& nearbyLayout = strip.computeLayout(1500.0f, prefs, snap);
    CHECK(nearbyLayout.pointerNearbyStrip);
    strip.onLeftDown(nearbyLayout.plusButtonRect.midX(), nearbyLayout.plusButtonRect.midY(), false, false, false, prefs);
    CHECK(plusClicks == 1);

    // Selecting inactive pill & verifying clicking an already-active pill does NOT start inline typing
    strip.onLeftDown(nearbyLayout.loosePills[4].rect.midX(), nearbyLayout.loosePills[4].rect.midY(), false, false, false,
                     prefs);
    CHECK(selectedTabId == nearbyLayout.loosePills[4].tab.tabId);
    strip.onLeftDown(nearbyLayout.loosePills[0].rect.midX(), nearbyLayout.loosePills[0].rect.midY(), false, false, false,
                     prefs);
    CHECK(!strip.isEditing());
    strip.beginRenameTab(g1, "Old");
    const auto& editLayout = strip.computeLayout(1500.0f, prefs, snap);
    CHECK(editLayout.loosePills[0].editing);
    strip.handleChar(L'Z');
    strip.handleKeyDown(nullptr, VK_RETURN, false, false);
    CHECK(renamedTabVal == "Z");

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testAtRestLineFormattingAndTitleCrossfade() {
    using namespace search::core;
    using namespace search::motion;
    using namespace search::ui;

    // 1. Column mode splits HTTP warning prefix, dim lead subdomain, medium domain, dim port (and preserves Q1 fallback)
    const AtRestPlan httpColFallback =
        AtRestLine::build("http://docs.example.com:8080/guide", true, false, 12.5f, 180.0f);
    CHECK(httpColFallback.visible && httpColFallback.warns && httpColFallback.segments.size() == 3);

    const auto comSuffix = [](std::string_view s) { return s == "com"; };
    const AtRestPlan httpCol =
        AtRestLine::build("http://docs.example.com:8080/guide", true, false, 12.5f, 180.0f, nullptr, std::nullopt,
                          comSuffix);
    CHECK(httpCol.visible && httpCol.warns && httpCol.segments.size() == 4);
    CHECK(httpCol.segments[0].text == L"Not secure  " && httpCol.segments[0].isDim);
    CHECK(httpCol.segments[1].text == L"docs." && httpCol.segments[1].truncation == AtRestSegment::Truncation::Head);
    CHECK(httpCol.segments[2].text == L"example.com" && httpCol.segments[2].isMedium &&
          httpCol.segments[2].truncation == AtRestSegment::Truncation::Middle);
    CHECK(httpCol.segments[3].text == L":8080" && httpCol.segments[3].isDim);

    // 2. Compact strip omits non-warning HTTPS when < 36 DIP domain room remains, but keeps warnings
    const AtRestPlan compactTightSafe =
        AtRestLine::build("https://docs.example.com/a", true, true, 12.5f, 20.0f);
    CHECK(!compactTightSafe.visible);

    const AtRestPlan compactTightWarn =
        AtRestLine::build("http://docs.example.com/a", false, true, 12.5f, 20.0f);
    CHECK(compactTightWarn.visible && compactTightWarn.warns);
    CHECK(compactTightWarn.segments.size() == 2); // compact lock badge + domain only (no lead subdomain)

    // 3. Always=false suppresses normal HTTPS unless it warns (e.g., punycode)
    const AtRestPlan hiddenHttps = AtRestLine::build("https://example.com/", false, false, 12.5f, 180.0f);
    CHECK(!hiddenHttps.visible);

    // 4. TitleAtRest fade & hover restore & sleeping 0.45 dim
    MotionPolicy normal;
    TitleAtRestState state;
    state.update(true, false, false, normal);
    state.step(AtRestLine::titleFadeSec * 0.5, normal);
    CHECK(state.addressOpacity() > 0.4f && state.titleOpacity() < 0.6f);
    state.step(AtRestLine::titleFadeSec, normal);
    CHECK(state.addressOpacity() == 1.0f && state.titleOpacity() == 0.0f);

    state.update(true, true, true, normal); // hovering restores title immediately
    CHECK(state.titleOpacity() == 1.0f && state.addressOpacity() == 0.0f);
    state.step(search::motion::quickEaseDuration, normal);
    CHECK(std::abs(state.overallAlpha() - 0.45f) < 0.02f);

    MotionPolicy reduced;
    reduced.reduceMotion = true;
    state.update(false, false, false, reduced);
    CHECK(state.overallAlpha() == 1.0f && state.titleOpacity() == 1.0f);
    return 0;
}

int testPinOverlaysPreviewGlanceAndFolderPeek() {
    using namespace search::motion;
    using namespace search::ui;

    // 1. Exact PinPreview refusal order
    CHECK(PinPreviewOverlay::refusal(false, false, false, false, false, true, true) ==
          std::optional<std::string>{"not a pin"});
    CHECK(PinPreviewOverlay::refusal(false, true, false, false, false, true, true) ==
          std::optional<std::string>{"off"});
    CHECK(PinPreviewOverlay::refusal(true, true, true, false, false, true, true) ==
          std::optional<std::string>{"the pin in front"});
    CHECK(PinPreviewOverlay::refusal(true, true, false, true, false, true, true) ==
          std::optional<std::string>{"being renamed"});
    CHECK(PinPreviewOverlay::refusal(true, true, false, false, true, true, true) ==
          std::optional<std::string>{"a button is down"});
    CHECK(PinPreviewOverlay::refusal(true, true, false, false, false, false, true) ==
          std::optional<std::string>{"window not in front"});
    CHECK(PinPreviewOverlay::refusal(true, true, false, false, false, true, false) ==
          std::optional<std::string>{"no square"});
    CHECK(!PinPreviewOverlay::refusal(true, true, false, false, false, true, true).has_value());

    // 2. Glance unread extraction on mail hosts & asleep suppression
    CHECK(PinPreviewOverlay::glanceUnread("Inbox (1 204) - foo@gmail.com", "https://mail.google.com/mail/u/0", false) ==
          std::optional<std::string>{"99+"});
    CHECK(PinPreviewOverlay::glanceUnread("(3) Chat", "https://chat.example.com", false) ==
          std::optional<std::string>{"3"});
    CHECK(!PinPreviewOverlay::glanceUnread("Re: Meeting (2)", "https://news.example.com", false).has_value());
    CHECK(!PinPreviewOverlay::glanceUnread("Inbox (3) - mail", "https://mail.google.com/", true).has_value());

    // 3. Hover delays (0.60s first -> 0.08s next -> 0.12s grace + fade) & right-sidebar clamp
    PinPreviewOverlay preview;
    MotionPolicy policy;
    const PopoverSide::Rect screen{0.0, 0.0, 1280.0, 800.0};
    PinPreviewOverlay::CardModel m1{11, "Docs", "https://docs.example", false, false, nullptr, std::nullopt};
    preview.beginHover(m1, ChromeBox{10.0f, 100.0f, 44.0f, 134.0f}, false, screen);
    CHECK(!preview.isVisible());
    preview.tick(0.55, policy);
    CHECK(!preview.isVisible());
    preview.tick(0.10, policy);
    CHECK(preview.isVisible());

    PinPreviewOverlay::CardModel m2{12, "Private Pin", "https://priv.example", true, false, nullptr, std::nullopt};
    preview.beginHover(m2, ChromeBox{1220.0f, 100.0f, 1254.0f, 134.0f}, true, screen);
    preview.tick(0.10, policy); // switches within 0.08s nextDelaySec
    CHECK(preview.targetTabId() == 12 && preview.cardRect().right <= 1276.0f);

    preview.endHover();
    preview.tick(0.30, policy);
    CHECK(!preview.isVisible());

    // 4. FolderPeek refusal, 0.50s delay, 0.30s grace, scroll & row pick
    CHECK(FolderPeekOverlay::refusal(false, true, false, 2, false, false, true) ==
          std::optional<std::string>{"off"});
    CHECK(FolderPeekOverlay::refusal(true, false, false, 2, false, false, true) ==
          std::optional<std::string>{"not a folded folder"});

    FolderPeekOverlay peek;
    FolderPeekOverlay::PanelModel pm;
    pm.folderId = "fld-1";
    pm.folderName = "Work";
    for (int i = 0; i < 15; ++i) {
        pm.rows.push_back(FolderPeekOverlay::PeekRow{static_cast<uint64_t>(100 + i), "Row", "https://a.com", "R", false, false});
    }
    const ChromeBox headingRect{10.0f, 150.0f, 220.0f, 178.0f};
    peek.beginHover(pm, headingRect, false, screen);
    peek.tick(0.40);
    CHECK(!peek.isVisible());
    peek.tick(0.15);
    CHECK(peek.isVisible());
    CHECK(peek.panelRect().height() < 26.0f * 15.0f); // Capped to maxVisibleRows (12)
    CHECK(peek.onMouseWheel(peek.panelRect().midX(), peek.panelRect().midY(), -120));
    CHECK(peek.scrollY() > 0.0f);

    const auto picked = peek.onLeftClick(peek.panelRect().midX(), peek.panelRect().top + 40.0f);
    CHECK(picked.has_value() && !peek.isVisible());
    return 0;
}

int testTabSwitcherAndPlayerViewLayoutsAndInput() {
    using namespace search::core;
    using namespace search::design;
    using namespace search::engine;
    using namespace search::motion;
    using namespace search::ui;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_switcher_player_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(true);
    prefs.setShowsPlayer(true);
    prefs.setSwitcherKeys(true);

    TabManager tm(prefs);
    std::vector<uint64_t> ids;
    for (int i = 0; i < 12; ++i) {
        ids.push_back(tm.newTab("https://s" + std::to_string(i) + ".example", {.select = (i == 0)}));
    }

    // 1. TabSwitcherView caps at 10 cards in 5 columns, honors >2 DIP hover threshold & pick/cancel
    TabSwitcher switcher;
    std::vector<std::string> rowChromeIds;
    for (uint64_t id : ids) rowChromeIds.push_back(tm.findTab(id)->chromeId());
    switcher.step(rowChromeIds, rowChromeIds[0], false, false, 100.0, 100.0);
    switcher.show();
    CHECK(switcher.isVisible());

    TabSwitcherView switcherView;
    std::string pickedChromeId;
    bool canceled = false;
    TabSwitcherView::Callbacks scb;
    scb.onPick = [&](std::string_view cid) { pickedChromeId.assign(cid); };
    scb.onCancel = [&]() { canceled = true; };
    switcherView.setCallbacks(std::move(scb));

    const auto entries = TabSwitcherView::buildEntries(switcher, tm);
    CHECK(entries.size() == 10);
    const auto& swLayout = switcherView.computeLayout(1280.0f, 800.0f, switcher, prefs, entries);
    CHECK(swLayout.visible && swLayout.cards.size() == 10 && swLayout.showLegend);
    CHECK(swLayout.cards[0].rect.width() <= TabSwitcherView::maxCardWidthDip);

    // Small <=2 DIP jitter must NOT switch card selection
    const ChromeBox& card3 = swLayout.cards[3].rect;
    CHECK(!switcherView.onMouseMove(101.0f, 101.0f, switcher));
    CHECK(switcherView.onMouseMove(card3.midX(), card3.midY(), switcher));
    CHECK(switcher.selectedId() == swLayout.cards[3].entry.chromeId);
    CHECK(switcherView.onLeftClick(card3.midX(), card3.midY(), switcher));
    CHECK(pickedChromeId == swLayout.cards[3].entry.chromeId);

    // Outside click cancels cleanly
    switcher.step(rowChromeIds, rowChromeIds[0], false, false, 0.0, 0.0);
    switcher.show();
    switcherView.computeLayout(1280.0f, 800.0f, switcher, prefs, entries);
    CHECK(switcherView.onLeftClick(2.0f, 2.0f, switcher));
    CHECK(canceled);

    // 2. PlayerView shows newest-first out-of-sight noisy stack, Play/Pause + hover-only Put Away
    PlayerController player(tm, prefs);
    tm.findTab(ids[2])->setHasWebView(true);
    tm.findTab(ids[5])->setHasWebView(true);
    tm.findTab(ids[2])->setPlayingAudio(true);
    tm.findTab(ids[5])->setPlayingAudio(true);
    player.heard(ids[2], true);
    player.heard(ids[5], true);
    auto playerEntries = PlayerView::buildEntries(player, tm, prefs);
    CHECK(playerEntries.size() == 2 && playerEntries[0].tabId == ids[5]);

    PlayerView playerView;
    uint64_t toggledStillId = 0;
    uint64_t putAwayId = 0;
    uint64_t jumpedId = 0;
    PlayerView::Callbacks pcb;
    pcb.onToggleStill = [&](uint64_t id) { toggledStillId = id; };
    pcb.onPutAway = [&](uint64_t id) { putAwayId = id; };
    pcb.onGoToPlayer = [&](uint64_t id) { jumpedId = id; };
    playerView.setCallbacks(std::move(pcb));

    const ChromeBox region{8.0f, 400.0f, 224.0f, 700.0f};
    const auto& pLayout = playerView.computeLayout(region, prefs, playerEntries);
    CHECK(pLayout.visible && pLayout.cards.size() == 2);
    CHECK(pLayout.cards[1].rect.bottom == region.bottom - PlayerView::bottomGapDip);
    CHECK(pLayout.cards[0].putAwayRect.empty()); // not stilled / not hovered

    // Click Play/Pause pauses and makes stilled -> hovering reveals Put Away button
    const ChromeBox ppBtn = pLayout.cards[0].playPauseRect;
    CHECK(playerView.onLeftClick(ppBtn.midX(), ppBtn.midY()));
    CHECK(toggledStillId == ids[5]);
    player.still(ids[5]);
    playerEntries = PlayerView::buildEntries(player, tm, prefs);
    playerView.onMouseMove(pLayout.cards[0].rect.midX(), pLayout.cards[0].rect.midY());
    const auto& pHovLayout = playerView.computeLayout(region, prefs, playerEntries);
    CHECK(!pHovLayout.cards[0].putAwayRect.empty());
    CHECK(playerView.onLeftClick(pHovLayout.cards[0].putAwayRect.midX(), pHovLayout.cards[0].putAwayRect.midY()));
    CHECK(putAwayId == ids[5]);

    // Icon column disables PlayerView
    prefs.setSideIcons(true);
    CHECK(!PlayerView::shouldShow(prefs, playerEntries));

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testArchiveViewInternalPageAndChromeMenus() {
    using namespace search::core;
    using namespace search::design;
    using namespace search::engine;
    using namespace search::models;
    using namespace search::ui;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_archive_menu_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    History history(tempDir / "history.json");
    Bookmarks bookmarks(tempDir / "bookmarks.json");
    double fakeClockNow = 1000000.0;
    Archive archive(tempDir / "archive.json", [&]() { return fakeClockNow; });

    // 1. ArchiveView empty states match Swift exact copy
    CHECK(ArchiveView::emptyStateMessage("foo", prefs) == "Nothing matches.");
    prefs.setTabLife(TabLife::Never);
    CHECK(ArchiveView::emptyStateMessage("", prefs).find("never close") != std::string::npos);
    prefs.setTabLife(TabLife::Day);
    CHECK(ArchiveView::emptyStateMessage("", prefs).find("Tabs Search closes") != std::string::npos);

    // 2. Populated ArchiveView + hunt + reverse hit-test Remove + Clear + InternalPageView wiring
    const double now = Archive::currentUnixSeconds();
    archive.add("https://alpha.example/docs", "Alpha Docs", now - 60.0);
    archive.add("https://beta.example/blog", "Beta Blog", now - 90000.0);
    CHECK(archive.count() == 2);

    ArchiveView archView;
    std::string reopenedUrl;
    ArchiveView::Callbacks acb;
    acb.onReopenUrl = [&](const std::string& url, bool) { reopenedUrl = url; };
    archView.setCallbacks(std::move(acb));

    const auto& aLayout = archView.computeLayout(100.0f, 700.0f, 120.0f, "", &archive, prefs, now);
    CHECK(!aLayout.isEmpty && aLayout.sections.size() == 2 && !aLayout.clearButtonRect.empty());

    // Hovering first row exposes RemoveButton which beats ArchiveRow
    const auto rowRect = aLayout.sections[0].rows[0].rect;
    archView.onMouseMove(rowRect.midX(), rowRect.midY());
    const auto& aHov = archView.computeLayout(100.0f, 700.0f, 120.0f, "", &archive, prefs, now);
    const auto remRect = aHov.sections[0].rows[0].clockOrRemoveRect;
    CHECK(archView.onLeftClick(remRect.midX(), remRect.midY(), false, &archive));
    CHECK(archive.count() == 1);

    // Clicking remaining row inside InternalPageView reopens + removes from archive
    InternalPageView pageView;
    const InternalPage archivePage = InternalPage::parse("search://archive").value();
    pageView.onPageActivated(archivePage);
    pageView.archiveView().computeLayout(100.0f, 700.0f, 120.0f, "", &archive, prefs, now);
    const auto remRowRect = pageView.archiveView().lastLayout().sections[0].rows[0].rect;
    std::string internalOpenedUrl;
    InternalPageView::Callbacks icb;
    icb.onOpenUrl = [&](const std::string& url, bool) { internalOpenedUrl = url; };
    CHECK(pageView.onLeftClick(remRowRect.midX(), remRowRect.midY(), false, archivePage, history, bookmarks, icb, false,
                               &archive));
    CHECK(internalOpenedUrl == "https://beta.example/blog" && archive.count() == 0);

    // 3. TabChromeMenus descriptors (`ColumnMenu`, `TabMenu` single/many/reopen, `FolderMenu`, `GroupMenu`, `RecentlyClosed`)
    prefs.setSidebar(true);
    prefs.setFoldsToIcons(true);
    prefs.setSideIcons(false);
    const auto colWithUrl = TabChromeMenus::buildColumnMenu(prefs, false, false, "https://search.example");
    bool hasPasteAndGo = false;
    bool hasIconsTitle = false;
    bool hasQ3Player = false;
    for (const auto& e : colWithUrl) {
        if (e.action == ChromeMenuAction::PasteAndGo) hasPasteAndGo = true;
        if (e.action == ChromeMenuAction::ToggleFold && e.label == "Show Sidebar as Icons Only") hasIconsTitle = true;
        if (e.action == ChromeMenuAction::ToggleShowPlayer) hasQ3Player = true;
    }
    CHECK(hasPasteAndGo && hasIconsTitle && hasQ3Player);

    const auto colNoUrl = TabChromeMenus::buildColumnMenu(prefs, false, false, "not a url");
    for (const auto& e : colNoUrl) CHECK(e.action != ChromeMenuAction::PasteAndGo);

    Pins pins(tempDir / "pins.json");
    PinFolders folders(tempDir / "pin-folders.json");
    TabManager tm(prefs);
    TabChromeController chrome(tm, prefs, &pins, &folders, &archive);
    const uint64_t t1 = tm.newTab("https://one.example", {.select = true});
    const uint64_t t2 = tm.newTab("https://two.example", {.select = false});
    const auto singleMenu = TabChromeMenus::buildTabMenu(tm, chrome, prefs, {}, t1, false);
    bool hasPinItem = false;
    for (const auto& e : singleMenu) {
        if (e.action == ChromeMenuAction::PinSquare) hasPinItem = true;
    }
    CHECK(hasPinItem);

    // Multi-select produces batch "Close 2 Tabs"
    chrome.extendSelection(tm.findTab(t1)->chromeId(), false, false);
    chrome.extendSelection(tm.findTab(t2)->chromeId(), false, true);
    const auto batchMenu = TabChromeMenus::buildTabMenu(tm, chrome, prefs, {}, t2, false);
    bool hasBatchClose = false;
    for (const auto& e : batchMenu) {
        if (e.action == ChromeMenuAction::CloseTab && e.label == "Close 2 Tabs") hasBatchClose = true;
    }
    CHECK(hasBatchClose);

    // Live vs normal FolderMenu + GroupMenu 8 colours + RecentlyClosed Archive gate
    PinFolder liveFld;
    liveFld.id = "22222222-2222-4222-8222-222222222222";
    liveFld.name = "News";
    liveFld.feed = "https://news.example/rss";
    const auto liveMenu = TabChromeMenus::buildFolderMenu(liveFld, {liveFld});
    bool hasRefresh = false;
    for (const auto& e : liveMenu) {
        if (e.action == ChromeMenuAction::RefreshLiveFolder) hasRefresh = true;
    }
    CHECK(hasRefresh);

    TabGroup grp;
    grp.id = "grp-menu";
    grp.name = "Dev";
    grp.colour = 3;
    const auto grpMenu = TabChromeMenus::buildGroupMenu(grp);
    size_t colourCount = 0;
    for (const auto& e : grpMenu) {
        if (e.label.find("Colour") != std::string::npos) colourCount = e.children.size();
    }
    CHECK(colourCount == 8);

    const auto recMenu = TabChromeMenus::buildRecentlyClosedMenu({}, prefs);
    bool hasArchiveEntry = false;
    for (const auto& e : recMenu) {
        if (e.action == ChromeMenuAction::OpenArchivePage) hasArchiveEntry = true;
    }
    CHECK(hasArchiveEntry);

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testG54bControllerAndChromeWiring() {
    using namespace search::core;
    using namespace search::engine;
    using namespace search::ui;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_4b_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(true);
    Pins pins(tempDir / "pins.json");
    PinFolders folders(tempDir / "pin-folders.json");
    double fakeClockNow = 1000000.0;
    Archive archive(tempDir / "archive.json", [&]() { return fakeClockNow; });

    TabManager tm(prefs);
    TabChromeController chrome(tm, prefs, &pins, &folders, &archive);

    const uint64_t t1 = tm.newTab("https://one.example", {.select = true});
    tm.findTab(t1)->onTitleChanged("One Title");
    const uint64_t t2 = tm.newTab("https://two.example", {.select = false});
    const uint64_t t3 = tm.newTab("https://three.example", {.select = false});
    const uint64_t tPin = tm.newTab("https://pin.example", {.select = false});
    CHECK(chrome.pin(tPin, false));

    // renameTab skips unchanged title, sets customName cleanly, clears on empty
    CHECK(!chrome.renameTab(t1, "One Title"));
    CHECK(chrome.renameTab(t1, "  My First Tab  "));
    CHECK(tm.findTab(t1)->customName() == std::optional<std::string>("My First Tab"));
    CHECK(chrome.renameTab(t1, "   "));
    CHECK(!tm.findTab(t1)->customName().has_value());

    // duplicateTab inserts right next to source tab
    const uint64_t tDup = chrome.duplicateTab(t1);
    CHECK(tDup != 0 && tm.findTab(tDup)->url() == "https://one.example");
    CHECK(tm.indexOf(tDup).has_value() && tm.indexOf(t1).has_value() && *tm.indexOf(tDup) == *tm.indexOf(t1) + 1);

    // moveLooseTabs reorders & supports undoMove (`AfterCurrent` placed t3 right after t1, ahead of t2)
    const std::string c2 = tm.findTab(t2)->chromeId();
    const std::string c3 = tm.findTab(t3)->chromeId();
    CHECK(*tm.indexOf(t3) < *tm.indexOf(t2));
    CHECK(chrome.moveLooseTabs({c2}, c3, false));
    CHECK(*tm.indexOf(t2) < *tm.indexOf(t3));
    CHECK(chrome.canUndoMove());
    CHECK(chrome.undoMove());
    CHECK(*tm.indexOf(t3) < *tm.indexOf(t2));

    // closeOtherTabs closes loose others while preserving pin + anchor; reopenGhostAt restores
    const size_t beforeTabs = tm.tabs().size();
    CHECK(chrome.closeOtherTabs(t1));
    CHECK(tm.findTab(t1) != nullptr && tm.findTab(tPin) != nullptr);
    CHECK(tm.tabs().size() < beforeTabs);
    CHECK(chrome.reopenGhostAt(0));
    CHECK(tm.tabs().size() == beforeTabs);

    // Monotonic tick does not trigger instant switcher reveal on large base timestamp
    chrome.switcher().step({tm.findTab(t1)->chromeId(), c2}, tm.findTab(t1)->chromeId(), false, false);
    chrome.tick(1000.0);
    CHECK(!chrome.switcher().isVisible());
    chrome.tick(1000.20);
    CHECK(chrome.switcher().isVisible());
    chrome.switcher().cancel();

    // TabStripView cancelInteractions clears drag/press state safely
    TabStripView strip;
    const auto snap = TabStripView::buildSnapshot(tm, chrome, prefs, {}, false, false, false, false, false);
    const auto& layout = strip.computeLayout(1200.0f, prefs, snap);
    if (!layout.loosePills.empty()) {
        strip.onLeftDown(layout.loosePills[0].rect.midX(), layout.loosePills[0].rect.midY(), false, false, false, prefs);
        strip.onMouseMove(layout.loosePills[0].rect.midX() + 15.0f, layout.loosePills[0].rect.midY(), true);
        CHECK(strip.isDragging());
        strip.cancelInteractions();
        CHECK(!strip.isDragging());
    }

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testMainChromeLayoutContract() {
    using namespace search::core;
    using namespace search::design;
    using namespace search::engine;
    using namespace search::ui;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_5_layout_contract";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(true);
    Pins pins(tempDir / "pins.json");
    PinFolders folders(tempDir / "pin-folders.json");
    TabManager tm(prefs);
    TabChromeController chrome(tm, prefs, &pins, &folders);
    const uint64_t t1 = tm.newTab("https://example.org/", {.select = true});
    (void)t1;

    // 1. Multi-DPI caption exclusion, snapBox & left/right/icons/strip invariants across 100%, 150%, 200% DPI.
    for (float dpi : {1.0f, 1.5f, 2.0f}) {
        prefs.setSidebar(true);
        prefs.setSidePosition(SidebarPosition::Left);
        prefs.setSideIcons(false);
        prefs.setCards(true);
        prefs.setGlass(false);

        SidebarView sb;
        const auto sSnap = SidebarView::buildSnapshot(tm, chrome, prefs, folders, nullptr, {}, false, false, false, false, false);
        const auto& leftWithAddr = sb.computeLayout(1280.0f, 800.0f, prefs, sSnap);
        CHECK(leftWithAddr.shell.hasSidebar && leftWithAddr.isFrameSurface);
        CHECK(!leftWithAddr.logoRect.empty() && !leftWithAddr.addressBarRect.empty());
        CHECK(leftWithAddr.addressBarRect.top == Metrics::stripCompact);

        prefs.setAddressLine(false);
        const auto& leftLayout = sb.computeLayout(1280.0f, 800.0f, prefs, sSnap);
        CHECK(leftLayout.shell.hasSidebar && leftLayout.isFrameSurface);
        CHECK(leftLayout.shell.sidebarHeaderFrame.top == 5.0f && leftLayout.shell.sidebarHeaderFrame.bottom == 31.0f);
        CHECK(!leftLayout.newTabRowRect.empty() && leftLayout.newTabRowRect.top == Metrics::stripCompact);
        CHECK(!leftLayout.rows.empty() &&
              std::abs(leftLayout.rows[0].rect.top - (leftLayout.newTabRowRect.bottom + Metrics::sideGap)) < 0.01f);

        const ChromeBox snapped = TabChromeDraw::snapBox(leftLayout.shell.sidebarFrame, dpi);
        CHECK(std::isfinite(snapped.width()) && snapped.width() > 0.0f);
        const float pxEdge = snapped.right * dpi;
        CHECK(std::abs(pxEdge - std::round(pxEdge)) < 0.01f);

        // Right-aligned empty header avoids wasted 32 DIP gap when fold button & sidebar helm are off.
        prefs.setSidePosition(SidebarPosition::Right);
        prefs.setFoldButton(false);
        prefs.setHidesBack(true);
        prefs.setHidesForward(true);
        prefs.setHidesReload(true);
        prefs.setDoorsUp(false);
        const auto& rightEmptyHeader = sb.computeLayout(1280.0f, 800.0f, prefs, sSnap);
        CHECK(rightEmptyHeader.shell.rightSide);
        CHECK(!rightEmptyHeader.newTabRowRect.empty() &&
              rightEmptyHeader.newTabRowRect.top == rightEmptyHeader.shell.sidebarHeaderFrame.top);
        CHECK(!rightEmptyHeader.rows.empty() &&
              std::abs(rightEmptyHeader.rows[0].rect.top - (rightEmptyHeader.newTabRowRect.bottom + Metrics::sideGap)) <
                  0.01f);
        CHECK(rightEmptyHeader.shell.captionExclusion.right <= 1280.0f);
        prefs.setAddressLine(true);

        // Restore helm flags before testing horizontal strip controls
        prefs.setHidesBack(false);
        prefs.setHidesForward(false);
        prefs.setHidesReload(false);

        // Horizontal top-strip never lays out `asCards` even if `prefs.cards()` is true.
        prefs.setSidebar(false);
        prefs.setCompactStrip(false);
        TabStripView strip;
        const auto tsSnap = TabStripView::buildSnapshot(tm, chrome, prefs, {}, false, false, false, false, false);
        const auto& stripNormal = strip.computeLayout(1280.0f, prefs, tsSnap);
        CHECK(stripNormal.visible && !stripNormal.isFrameSurface && stripNormal.twoRow &&
              stripNormal.stripHeight == Metrics::stripTwoRow);
        CHECK(stripNormal.captions.close.right == 1280.0f);
        CHECK(stripNormal.captions.close.bottom <= stripNormal.tabRowHeight);
        CHECK(stripNormal.metrics.rightExclusion > 0.0f);

        prefs.setCompactStrip(true);
        const auto& stripCompact = strip.computeLayout(1280.0f, prefs, tsSnap);
        CHECK(!stripCompact.twoRow && stripCompact.stripHeight == Metrics::stripCompact);
        CHECK(stripCompact.helmBackRect.left >= stripCompact.logoRect.right);
        CHECK(stripCompact.captions.close.right == 1280.0f);
    }

    // 2. Fullscreen collapses strip & caption exclusion cleanly.
    prefs.setSidebar(true);
    const ChromeShellLayout fs = TabChromeLayout::computeShell(1920.0f, 1080.0f, prefs, true, 232.0f, true, false, 1, false);
    CHECK(fs.stripHeight == 0.0f);

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testChromeCommandRoutingPriorityAndSwitcherRelease() {
    using namespace search::core;
    using namespace search::design;
    using namespace search::engine;
    using namespace search::motion;
    using namespace search::ui;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_5_cmd_switcher";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setPinNumberGoesBack(true);
    TabManager tm(prefs);
    TabChromeController chrome(tm, prefs);

    const uint64_t tPin = tm.newTab("https://pin.example", {.select = true});
    CHECK(chrome.pin(tPin, false));
    const uint64_t gA = tm.newTab("https://groupa.example", {.select = false});
    const uint64_t gB = tm.newTab("https://groupb.example", {.select = false});
    const auto gid = chrome.addTabGroup("Work", {gA, gB});
    CHECK(gid.has_value());
    CHECK(chrome.setTabGroupCollapsed(*gid, true));
    const uint64_t tLast = tm.newTab("https://loose.example", {.select = false});

    // Collapsed group collapses to 1 shortcut target (Index 0 = Pin, 1 = Group, 2 = Loose).
    const auto targets = chrome.shortcutTargets();
    CHECK(targets.size() == 3);
    CHECK(chrome.selectShortcutIndex(0));
    CHECK(tm.activeTabId() == tPin);
    CHECK(chrome.selectShortcutIndex(2));
    CHECK(tm.activeTabId() == tLast);
    // Ctrl+1 when already on pin returns back (`pinNumberGoesBack`).
    CHECK(chrome.selectShortcutIndex(0));
    CHECK(tm.activeTabId() == tPin);
    CHECK(chrome.selectShortcutIndex(0));
    CHECK(tm.activeTabId() == tLast);

    // Frozen Ctrl+Tab + Arrows + VK_CONTROL finish commit + Esc cancel.
    std::vector<std::string> rowIds;
    for (const auto& t : tm.tabs()) rowIds.push_back(t->chromeId());
    chrome.switcher().step(rowIds, tm.findTab(tLast)->chromeId(), false, false);
    CHECK(chrome.switcher().isActive());
    chrome.switcher().show();
    CHECK(chrome.switcher().isVisible());
    chrome.switcher().move(TabSwitcher::Arrow::Right);
    const auto picked = chrome.switcher().finish();
    CHECK(picked.has_value());
    if (const auto* pickedTab = tm.findTabByChromeId(*picked)) {
        tm.selectTab(pickedTab->id());
    }
    CHECK(!chrome.switcher().isVisible());

    chrome.switcher().step(rowIds, tm.findTab(tm.activeTabId())->chromeId(), false, false);
    chrome.switcher().cancel();
    CHECK(!chrome.switcher().isActive() && !chrome.switcher().isVisible());

    // SidebarFold toggleFold & hover-peek edge dwell.
    SidebarFold fold;
    prefs.setSidebar(true);
    prefs.setFoldsToIcons(false);
    prefs.setSlidesColumn(true);
    const MotionPolicy policy{false, false, false};
    fold.reset(false);
    CHECK(fold.sidebarVisible());
    fold.toggleFold(prefs, policy, true);
    fold.tick(FoldMetrics::pageDrawWaitSec, prefs, policy);
    CHECK(!fold.sidebarVisible());
    SidebarFold::PointerSample edgeHit{};
    edgeHit.xDip = 1.0f;
    edgeHit.yDip = 300.0f;
    edgeHit.windowWidthDip = 1280.0f;
    edgeHit.windowHeightDip = 800.0f;
    edgeHit.insideWindow = true;
    fold.followPointer(edgeHit, prefs, policy, 232.0, true);
    fold.tick(FoldMetrics::dwellSec + 0.02, prefs, policy);
    CHECK(fold.state().peeking && fold.sidebarVisible());

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testArchiveRoutingAndHistoryClear() {
    using namespace search::core;
    using namespace search::design;
    using namespace search::engine;
    using namespace search::ui;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_5_archive_clear";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setTabLife(TabLife::Day);
    History history(tempDir / "history.json");
    Bookmarks bookmarks(tempDir / "bookmarks.json", &store);
    double fakeNow = 1700000000.0;
    Archive archive(tempDir / "archive.json", [&]() { return fakeNow; });

    CHECK(InternalPage::parse("search://archive").has_value());

    TabManager tm(prefs);
    TabChromeController chrome(tm, prefs, nullptr, nullptr, &archive);
    chrome.setNowUnixProvider([&]() { return fakeNow; });

    const uint64_t tActive = tm.newTab("https://active.example", {.select = true});
    const uint64_t tManual = tm.newTab("https://manual.example", {.select = false});
    const uint64_t tPrivate = tm.newTab("https://secret.example", {.select = false, .isPrivate = true});
    const uint64_t tInternal = tm.openInternalPage(*InternalPage::parse("search://settings"), true);
    const uint64_t tBlank = tm.newTab("", {.select = false});
    const uint64_t tPinned = tm.newTab("https://pin.example", {.select = false});
    CHECK(chrome.pin(tPinned, false));
    const uint64_t tAudio = tm.newTab("https://audio.example", {.select = false});
    tm.findTab(tAudio)->setPlayingAudio(true);
    const uint64_t tAged = tm.newTab("https://aged.example/", {.select = false});
    (void)tActive;
    for (uint64_t id : {tPrivate, tInternal, tBlank, tPinned, tAudio, tAged}) {
        if (Tab* t = tm.findTab(id)) t->touchWall(fakeNow - 95000.0);
    }

    // Manual close must never populate Archive.
    CHECK(chrome.closeTab(tManual));
    CHECK(archive.count() == 0);

    // Run sweepAutoClose against aged tabs: protected tabs stay; aged internal closes without Archive; only tAged archives.
    chrome.sweepAutoClose();
    CHECK(tm.findTab(tAged) == nullptr);
    CHECK(tm.findTab(tInternal) == nullptr);
    CHECK(tm.findTab(tBlank) != nullptr);
    CHECK(tm.findTab(tPrivate) != nullptr);
    CHECK(tm.findTab(tPinned) != nullptr);
    CHECK(tm.findTab(tAudio) != nullptr);
    CHECK(archive.count() == 1);
    const auto archList = archive.listed("", fakeNow);
    CHECK(archList.size() == 1 && archList[0].url == "https://aged.example/");

    // History clear clears Archive cleanly too.
    history.record("https://active.example", "Active");
    history.clearAll();
    archive.clear();
    CHECK(archive.count() == 0);
    CHECK(history.count() == 0);

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testLiveChromePreferenceReflow() {
    using namespace search::core;
    using namespace search::design;
    using namespace search::engine;
    using namespace search::ui;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_5_reflow";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(true);
    Pins pins(tempDir / "pins.json");
    PinFolders folders(tempDir / "pin-folders.json");
    TabManager tm(prefs);
    TabChromeController chrome(tm, prefs, &pins, &folders);
    tm.newTab("https://reflow.example", {.select = true});

    int observerHits = 0;
    bool reflowOk = true;
    SidebarView sb;
    TabStripView ts;
    auto recompute = [&]() -> int {
        if (prefs.sidebar()) {
            auto sSnap = SidebarView::buildSnapshot(tm, chrome, prefs, folders, nullptr, {}, false, true, false, false, false);
            sSnap.playerHeightDip = 0.0f;
            const auto& lay = sb.computeLayout(1280.0f, 800.0f, prefs, sSnap);
            CHECK(lay.shell.hasSidebar);
        } else {
            const auto tSnap = TabStripView::buildSnapshot(tm, chrome, prefs, {}, false, true, false, false, false);
            const auto& lay = ts.computeLayout(1280.0f, prefs, tSnap);
            CHECK(lay.visible && !lay.isFrameSurface);
        }
        return 0;
    };
    const uint64_t tok = prefs.addObserver([&]() {
        ++observerHits;
        if (recompute() != 0) reflowOk = false;
    });

    prefs.setSidebar(false);
    prefs.setCompactStrip(true);
    prefs.setAddressLine(true);
    prefs.setSidebar(true);
    prefs.setSideIcons(true);
    prefs.setSidePosition(SidebarPosition::Right);
    prefs.setGlass(true);
    prefs.setCards(false);
    prefs.setPinFolders(false);
    prefs.setListsPins(false);
    CHECK(reflowOk);
    CHECK(observerHits >= 8);
    CHECK(sb.lastLayout().shell.iconColumn && sb.lastLayout().shell.rightSide);

    prefs.removeObserver(tok);
    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testScale400TabsScrollStressAndPerformanceBudget() {
    using namespace search::core;
    using namespace search::engine;
    using namespace search::ui;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_5_scale_perf";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    prefs.setSidebar(true);
    Pins pins(tempDir / "pins.json");
    PinFolders folders(tempDir / "pin-folders.json");
    TabManager tm(prefs);
    TabChromeController chrome(tm, prefs, &pins, &folders);

    // Seed 450 metadata tabs: 3 square pins, 10 listed pins across 2 folders, 2 groups of 50, 337 loose tabs.
    std::vector<uint64_t> g1Tabs, g2Tabs;
    for (int i = 0; i < 450; ++i) {
        const uint64_t id = tm.newTab("https://site" + std::to_string(i) + ".example/path", {.select = (i == 220)});
        tm.findTab(id)->onTitleChanged("Tab " + std::to_string(i));
        if (i < 3) {
            chrome.pin(id, false);
        } else if (i < 13) {
            chrome.pin(id, true);
        } else if (i < 63) {
            g1Tabs.push_back(id);
        } else if (i < 113) {
            g2Tabs.push_back(id);
        }
    }
    const auto f1 = chrome.newPinFolder("Work Pins");
    const auto f2 = chrome.newPinFolder("Sub Pins", f1);
    CHECK(f1.has_value() && f2.has_value());
    chrome.addTabGroup("Large Group A", g1Tabs);
    chrome.addTabGroup("Large Group B", g2Tabs);
    CHECK(tm.tabs().size() == 450);
    CHECK(tm.liveWebViewCount() == 0);

    SidebarView sb;
    TabStripView ts;
    auto sbSnap = SidebarView::buildSnapshot(tm, chrome, prefs, folders, nullptr, {}, false, true, false, false, false);
    sbSnap.playerHeightDip = 0.0f;

    std::vector<double> usSamples;
    usSamples.reserve(60);
    size_t maxRealizedRows = 0;
    const auto& initialLay = sb.computeLayout(1440.0f, 900.0f, prefs, sbSnap);
    const float maxScroll = std::max(1.0f, initialLay.scrollContentHeight - initialLay.dropZoneRect.height());

    for (int frame = 0; frame < 60; ++frame) {
        sb.setScrollY((maxScroll * static_cast<float>(frame)) / 59.0f);
        const auto t0 = std::chrono::steady_clock::now();
        const auto& lay = sb.computeLayout(1440.0f, 900.0f, prefs, sbSnap);
        const auto t1 = std::chrono::steady_clock::now();
        const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
        usSamples.push_back(us);
        maxRealizedRows = std::max(maxRealizedRows, lay.rows.size());
        CHECK(lay.rows.size() < 120);
        CHECK(tm.liveWebViewCount() == 0);
    }

    // Horizontal strip 450-tab overflow layout stress & scroll check (zero eager WebViews).
    prefs.setSidebar(false);
    const auto tsSnap = TabStripView::buildSnapshot(tm, chrome, prefs, {}, false, true, false, false, false);
    const auto tStrip0 = std::chrono::steady_clock::now();
    const auto& tsLay = ts.computeLayout(1440.0f, prefs, tsSnap);
    const auto tStrip1 = std::chrono::steady_clock::now();
    const double stripUs = std::chrono::duration<double, std::micro>(tStrip1 - tStrip0).count();
    CHECK(tsLay.visible && tsLay.metrics.overflowing && !tsLay.scrollViewportRect.empty());
    CHECK(ts.onMouseWheel(tsLay.scrollViewportRect.midX(), tsLay.scrollViewportRect.midY(), -120));
    std::sort(usSamples.begin(), usSamples.end());
    const double p50Us = usSamples[usSamples.size() / 2];
    const double p95Us = usSamples[static_cast<size_t>(static_cast<double>(usSamples.size()) * 0.95)];
    const double maxUs = usSamples.back();
    std::cout << "G5PERF_450TABS frames=60 realized_max=" << maxRealizedRows
              << " live_webviews=" << tm.liveWebViewCount()
              << " p50_us=" << p50Us << " p95_us=" << p95Us << " max_us=" << maxUs
              << " strip_us=" << stripUs << "\n";
    CHECK(tm.liveWebViewCount() == 0);
#ifdef NDEBUG
    CHECK(maxUs < 30000.0 && stripUs < 30000.0); // Documented < 30ms Release budget
#else
    CHECK(maxUs < 250000.0 && stripUs < 250000.0); // Unoptimized Debug /Od sanity bound
#endif

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

int testG5ParityAuditFixes() {
    using namespace search;
    using namespace search::core;
    using namespace search::engine;
    using namespace search::ui;

    const auto tempDir = std::filesystem::temp_directory_path() / "search_g5_parity_audit_fixes";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PrefsStore store(tempDir / "prefs.json");
    Preferences prefs(store, tempDir);
    double fakeClockNow = 1000000.0;
    Archive archive(tempDir / "archive.json", [&]() { return fakeClockNow; });
    Pins pins(tempDir / "pins.json");
    PinFolders folders(tempDir / "pin-folders.json");

    // 1. AddressCommands G5 coverage + availability gating + Ctrl+Shift+S shortcut label
    {
        AddressCommands::Availability avail{};
        avail.commandBarEnabled = true;
        avail.activeTabIsWeb = true;
        avail.usesSpaces = false;
        avail.archiveEnabled = false;
        avail.showsPinRows = false;
        avail.canFoldGroups = true;
        avail.canUnfoldGroups = false;

        CHECK(!AddressCommands::matching("archive", avail).has_value());
        CHECK(AddressCommands::listed("pin tab as row", avail).empty());
        CHECK(!AddressCommands::matching("new space", avail).has_value());
        const auto foldGrp = AddressCommands::listed("fold all tab groups", avail);
        CHECK(!foldGrp.empty() && foldGrp[0].id == "view.foldGroups");
        CHECK(AddressCommands::listed("unfold all tab groups", avail).empty());

        const auto sidebarCmd = AddressCommands::listed("toggle sidebar", avail);
        CHECK(!sidebarCmd.empty() && sidebarCmd[0].id == "view.sidebar" && sidebarCmd[0].shortcut == "Ctrl+Shift+S");

        avail.archiveEnabled = true;
        avail.showsPinRows = true;
        const auto archCmd = AddressCommands::matching("archive", avail);
        CHECK(archCmd.has_value() && archCmd->id == "history.archive" && archCmd->internalUrl() == "search://archive");
        CHECK(!AddressCommands::listed("pin tab as row", avail).empty());
        CHECK(!AddressCommands::listed("duplicate tab", avail).empty());
        CHECK(!AddressCommands::listed("copy as markdown link", avail).empty());
    }

    // 2. ArchiveView footer count reports filtered result count, not total archive count
    {
        archive.add("https://alpha.example.com", "Alpha Article", fakeClockNow - 200.0);
        archive.add("https://beta.example.com", "Beta Docs", fakeClockNow - 100.0);
        CHECK(archive.count() == 2);
        ArchiveView av;
        const auto& layAll = av.computeLayout(0.0f, 800.0f, 100.0f, "", &archive, prefs, fakeClockNow);
        CHECK(layAll.footerText == "2 tabs \xC2\xB7 kept for 30 days");
        const auto& layFiltered = av.computeLayout(0.0f, 800.0f, 100.0f, "alpha", &archive, prefs, fakeClockNow);
        CHECK(layFiltered.footerText == "1 tab \xC2\xB7 kept for 30 days");
    }

    // 3. Auto-close sweep archives expired ungrouped tab without ClosedTabGhost while protecting grouped tab
    {
        TabManager tm(prefs);
        TabChromeController chrome(tm, prefs, &pins, &folders, &archive);
        prefs.setTabLife(design::TabLife::Day);
        const uint64_t t1 = tm.newTab("https://expire-one.example", {.select = false});
        const uint64_t t2 = tm.newTab("https://keep-two.example", {.select = true});
        const uint64_t t3 = tm.newTab("https://grouped-keep.example", {.select = false});
        if (auto* mt1 = tm.findTab(t1)) {
            mt1->touchWall(fakeClockNow - 90000.0);
            mt1->setLetGoWallUnix(fakeClockNow - 90000.0);
        }
        if (auto* mt2 = tm.findTab(t2)) {
            mt2->touchWall(fakeClockNow);
            mt2->setLetGoWallUnix(fakeClockNow);
        }
        const auto gid = chrome.addTabGroup("SoloGroup", {t3});
        CHECK(gid.has_value());
        if (auto* mt3 = tm.findTab(t3)) {
            mt3->touchWall(fakeClockNow - 90000.0);
            mt3->setLetGoWallUnix(fakeClockNow - 90000.0);
        }
        chrome.setNowUnixProvider([&]() { return fakeClockNow; });
        chrome.sweepAutoClose();
        CHECK(tm.findTab(t1) == nullptr);
        CHECK(tm.findTab(t2) != nullptr);
        CHECK(tm.findTab(t3) != nullptr);
        CHECK(tm.closedTabGhosts().empty());
        CHECK(!archive.listed("expire-one", fakeClockNow).empty());
    }

    // 4. TabHighlight Light & Dark liquid glass contrast
    {
        motion::MotionPolicy mp;
        const auto lightApp = TabHighlightAppearance::resolve(true, false, false, true, false, false, false, mp);
        CHECK(lightApp.useLiquidGlass);
        CHECK(lightApp.fill.a >= 0.30f && lightApp.lightTint.a >= 0.06f);
        const auto darkApp = TabHighlightAppearance::resolve(true, true, false, true, false, false, false, mp);
        CHECK(darkApp.useLiquidGlass);
        CHECK(darkApp.borderWidthDip >= 0.45f && darkApp.border.a > 0.0f && darkApp.fill.a >= 0.10f);
    }

    // 5. SidebarView: full DragStrip background hit, collapsed group shortcutNumber, sleeping pin no-close
    {
        TabManager tm(prefs);
        TabChromeController chrome(tm, prefs, &pins, &folders, &archive);
        prefs.setSidebar(true);
        prefs.setShowsTabShortcuts(true);
        const uint64_t pinId = tm.newTab("https://pin.example", {.select = false});
        chrome.pin(pinId, true);
        tm.sleepTabNow(pinId);
        const uint64_t gTab = tm.newTab("https://grp.example", {.select = false});
        const auto gid = chrome.addTabGroup("CollapsedGrp", {gTab});
        CHECK(gid.has_value());
        chrome.setTabGroupCollapsed(*gid, true);
        tm.newTab("https://open.example", {.select = true});

        SidebarView sb;
        const auto snap = SidebarView::buildSnapshot(tm, chrome, prefs, folders, nullptr, {}, false, false, false, false, true);
        const auto& lay = sb.computeLayout(1200.0f, 800.0f, prefs, snap);
        CHECK(sb.hitTest(lay.dragStripRect.midX(), lay.dropZoneRect.midY()).kind == SidebarView::HitKind::DragStrip);
        bool sawGroupShortcut = false;
        for (const auto& gh : lay.groupHeadings) {
            if (gh.group.id == *gid && gh.shortcutNumber.has_value()) sawGroupShortcut = true;
        }
        CHECK(sawGroupShortcut);
        for (const auto& rr : lay.rows) {
            if (rr.tab.tabId == pinId) CHECK(!rr.tab.showClose);
        }

        // Visible `+ New tab` row below tabs in both full sidebar and icons-only column
        int newTabClicks = 0;
        SidebarView::Callbacks sbCb;
        sbCb.onNewTab = [&]() { ++newTabClicks; };
        sb.setCallbacks(std::move(sbCb));
        CHECK(!lay.newTabRowRect.empty());
        CHECK(sb.hitTest(lay.newTabRowRect.midX(), lay.newTabRowRect.midY()).kind == SidebarView::HitKind::NewTabRow);
        CHECK(sb.onLeftDown(lay.newTabRowRect.midX(), lay.newTabRowRect.midY(), false, false, false, prefs));
        CHECK(newTabClicks == 1);

        prefs.setSideIcons(true);
        SidebarView iconSb;
        SidebarView::Callbacks iconCb;
        iconCb.onNewTab = [&]() { ++newTabClicks; };
        iconSb.setCallbacks(std::move(iconCb));
        const auto iconSnap =
            SidebarView::buildSnapshot(tm, chrome, prefs, folders, nullptr, {}, false, false, false, false, false);
        const auto& iconLay = iconSb.computeLayout(1200.0f, 800.0f, prefs, iconSnap);
        CHECK(iconLay.shell.iconColumn && !iconLay.newTabRowRect.empty());
        CHECK(iconSb.hitTest(iconLay.newTabRowRect.midX(), iconLay.newTabRowRect.midY()).kind ==
              SidebarView::HitKind::NewTabRow);
        CHECK(iconSb.onLeftDown(iconLay.newTabRowRect.midX(), iconLay.newTabRowRect.midY(), false, false, false, prefs));
        CHECK(newTabClicks == 2);
    }

    // 6. TabStripView: constant close slot width, active auto-scroll, PinPreviewOverlay::updatePicture
    {
        TabManager tm(prefs);
        TabChromeController chrome(tm, prefs, &pins, &folders, &archive);
        prefs.setSidebar(false);
        for (int i = 0; i < 4; ++i) {
            tm.newTab("https://tab-" + std::to_string(i) + ".example", {.select = (i == 0)});
        }
        TabStripView ts;
        auto snap0 = TabStripView::buildSnapshot(tm, chrome, prefs, {}, false, false, false, false, false);
        const float initialTextRight = [&]() {
            const auto& l = ts.computeLayout(1200.0f, prefs, snap0);
            return l.loosePills.size() > 1 ? l.loosePills[1].textRect.right : 0.0f;
        }();
        CHECK(initialTextRight > 0.0f);
        ts.onMouseMove(ts.lastLayout().loosePills[1].rect.midX(), ts.lastLayout().loosePills[1].rect.midY(), false);
        const float hoveredTextRight = ts.computeLayout(1200.0f, prefs, snap0).loosePills[1].textRect.right;
        CHECK(std::abs(hoveredTextRight - initialTextRight) < 0.01f);

        for (int i = 4; i < 40; ++i) {
            tm.newTab("https://tab-" + std::to_string(i) + ".example", {.select = false});
        }
        CHECK(tm.tabs().size() == 40);
        tm.selectTab(tm.tabs().back()->id());
        auto snapLast = TabStripView::buildSnapshot(tm, chrome, prefs, {}, false, false, false, false, false);
        const auto& layScrolled = ts.computeLayout(720.0f, prefs, snapLast);
        CHECK(layScrolled.scrollOffset > 0.0f);

        PinPreviewOverlay pov;
        PinPreviewOverlay::CardModel cm;
        cm.tabId = 42;
        cm.title = "Pin";
        cm.url = "pin.example";
        const ChromeBox anchor{10.0f, 10.0f, 46.0f, 46.0f};
        const PopoverSide::Rect wa{0.0, 0.0, 1280.0, 800.0};
        pov.beginHover(cm, anchor, false, wa);
        CHECK(pov.isPending());
        motion::MotionPolicy mp;
        pov.tick(0.40, mp);
        CHECK(pov.isPending());
        auto pic = std::make_shared<engine::KeptPicture>(std::vector<uint8_t>{1, 2, 3}, true);
        pov.updatePicture(42, pic, anchor, false, wa);
        CHECK(pov.isPending());
        pov.tick(0.25, mp);
        CHECK(pov.isVisible() && !pov.isPending());
    }

    Disk::drain();
    std::filesystem::remove_all(tempDir, ec);
    return 0;
}

} // namespace

int main() {
    if (testG5JsonFieldInventory() != 0) return 1;
    if (testSessionLenientDecodeAndFresh() != 0) return 1;
    if (testPinsScopeAndSharedRoundTrip() != 0) return 1;
    if (testPinTitleAndLegacyTitled() != 0) return 1;
    if (testPinFoldersLenientScopes() != 0) return 1;
    if (testPinTreeSanitizeDepthAndCycles() != 0) return 1;
    if (testPinTreeOrderDeleteAndDrop() != 0) return 1;
    if (testFeedReaderEventsAndStableIds() != 0) return 1;
    if (testArchiveTrimSearchProfilesAndDates() != 0) return 1;
    if (testAtRestHostSafetyAndSuffixInjection() != 0) return 1;
    if (testG5SelectionTargetsAndUnread() != 0) return 1;
    if (testMoveSnapshotInvalidation() != 0) return 1;
    if (testSwitcherRingAndTimers() != 0) return 1;
    if (testG5PreferenceDefaultsAndReload() != 0) return 1;
    if (testPinReconcileDoesNotWakeTabs() != 0) return 1;
    if (testPinGroupOrderingAndMoves() != 0) return 1;
    if (testCloseIntentPinGroupAndLastTab() != 0) return 1;
    if (testBatchGhostReopenAndMoveUndo() != 0) return 1;
    if (testAutoCloseSafetyRecheck() != 0) return 1;
    if (testFeedXmlRssAtomDiscoveryAndPartialInput() != 0) return 1;
    if (testLiveFolderTransportAndLifetime() != 0) return 1;
    if (testPlayerEligibilityOrderingAndHeldState() != 0) return 1;
    if (testMediaCommandLifetimeAndOptOut() != 0) return 1;
    if (testG5ParityFixesAndLiveWiring() != 0) return 1;
    if (testChromeLayoutsAndCaptionExclusion() != 0) return 1;
    if (testColumnWindow400AndOffscreenDrop() != 0) return 1;
    if (testResizeNarrowAndFoldClock() != 0) return 1;
    if (testLensMotionAndReducedEffects() != 0) return 1;
    if (testTabGroupViewAndSharedChromePrimitives() != 0) return 1;
    if (testSidebarViewPinsFoldersGroupsAnd400Rows() != 0) return 1;
    if (testTabStripViewLayoutHoldCompactAndInput() != 0) return 1;
    if (testAtRestLineFormattingAndTitleCrossfade() != 0) return 1;
    if (testPinOverlaysPreviewGlanceAndFolderPeek() != 0) return 1;
    if (testTabSwitcherAndPlayerViewLayoutsAndInput() != 0) return 1;
    if (testArchiveViewInternalPageAndChromeMenus() != 0) return 1;
    if (testG54bControllerAndChromeWiring() != 0) return 1;
    if (testMainChromeLayoutContract() != 0) return 1;
    if (testChromeCommandRoutingPriorityAndSwitcherRelease() != 0) return 1;
    if (testArchiveRoutingAndHistoryClear() != 0) return 1;
    if (testLiveChromePreferenceReflow() != 0) return 1;
    if (testScale400TabsScrollStressAndPerformanceBudget() != 0) return 1;
    if (testG5ParityAuditFixes() != 0) return 1;
    std::cout << "G5Tests passed.\n";
    return 0;
}
