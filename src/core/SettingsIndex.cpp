#include "core/SettingsIndex.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <unordered_map>
#include <unordered_set>

namespace search::settings {

namespace {

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::vector<std::string> splitWhitespaceLower(std::string_view sv) {
    std::vector<std::string> tokens;
    size_t i = 0;
    while (i < sv.size()) {
        while (i < sv.size() && std::isspace(static_cast<unsigned char>(sv[i]))) {
            ++i;
        }
        const size_t start = i;
        while (i < sv.size() && !std::isspace(static_cast<unsigned char>(sv[i]))) {
            ++i;
        }
        if (i > start) {
            tokens.push_back(toLowerAscii(sv.substr(start, i - start)));
        }
    }
    return tokens;
}

struct SearchRow {
    const SettingsItem* item = nullptr;
    std::string haystack;
    std::array<bool, 256> starts{};
};

std::vector<SearchRow> buildSearchIndex() {
    const auto& allGroups = SettingsIndex::groups();
    const auto& allItems = SettingsIndex::items();

    std::unordered_map<std::string_view, size_t> groupOrder;
    std::unordered_map<std::string_view, Page> groupPage;
    std::unordered_map<std::string_view, std::string_view> groupTitle;
    for (size_t i = 0; i < allGroups.size(); ++i) {
        groupOrder.emplace(allGroups[i].id, i);
        groupPage.emplace(allGroups[i].id, allGroups[i].page);
        groupTitle.emplace(allGroups[i].id, allGroups[i].title);
    }

    struct Ranked {
        const SettingsItem* item;
        std::string hay;
        int pageRank;
        size_t groupRank;
        size_t origIdx;
    };

    std::vector<Ranked> ranked;
    ranked.reserve(allItems.size());

    for (size_t idx = 0; idx < allItems.size(); ++idx) {
        const auto& it = allItems[idx];
        const Page page = groupPage.contains(it.group) ? groupPage[it.group] : Page::General;
        const std::string_view gTitle = groupTitle.contains(it.group) ? groupTitle[it.group] : "";

        std::string hay;
        auto appendPiece = [&](std::string_view p) {
            if (p.empty()) return;
            if (!hay.empty()) hay.push_back(' ');
            hay.append(p);
        };

        appendPiece(it.title);
        appendPiece(it.detail);
        appendPiece(it.more);
        appendPiece(gTitle);
        appendPiece(pageTitle(page));
        if (it.advanced) appendPiece("advanced");
        for (auto w : it.words) appendPiece(w);
        for (auto k : it.keys) appendPiece(k);

        hay = toLowerAscii(hay);
        const size_t gRank = groupOrder.contains(it.group) ? groupOrder[it.group] : 0;
        ranked.push_back({&it, std::move(hay), static_cast<int>(page), gRank, idx});
    }

    std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
        if (a.pageRank != b.pageRank) return a.pageRank < b.pageRank;
        if (a.groupRank != b.groupRank) return a.groupRank < b.groupRank;
        return a.origIdx < b.origIdx;
    });

    std::vector<SearchRow> out;
    out.reserve(ranked.size());
    for (auto& r : ranked) {
        SearchRow row;
        row.item = r.item;
        row.haystack = std::move(r.hay);
        bool inWord = false;
        for (unsigned char ch : row.haystack) {
            const bool isAlnum = std::isalnum(ch) != 0;
            if (isAlnum && !inWord) {
                row.starts[ch] = true;
            }
            inWord = isAlnum;
        }
        out.push_back(std::move(row));
    }
    return out;
}

} // namespace

std::string_view pageTitle(Page page) noexcept {
    switch (page) {
    case Page::General: return "General";
    case Page::Appearance: return "Appearance";
    case Page::Themes: return "Themes";
    case Page::Tabs: return "Tabs";
    case Page::Browsing: return "Browsing";
    case Page::Spaces: return "Spaces & Pins";
    case Page::Passwords: return "Passwords";
    case Page::Privacy: return "Privacy";
    case Page::Extensions: return "Extensions";
    case Page::Keyboard: return "Keyboard & Mouse";
    case Page::About: return "About";
    }
    return "General";
}

Page SettingsItem::page() const noexcept {
    const auto* g = SettingsIndex::group(group);
    return g ? g->page : Page::General;
}

const std::vector<SettingsGroup>& SettingsIndex::groups() {
    static const std::vector<SettingsGroup> kGroups = {
        {"browser", Page::General, "Your browser"},
        {"devices", Page::General, "Sync and other devices"},
        {"downloads", Page::General, "Downloads"},

        {"theme", Page::Appearance, "Light and dark"},
        {"window", Page::Appearance, "Window"},
        {"tablook", Page::Appearance, "Tabs"},
        {"motion", Page::Appearance, "Motion"},

        {"themes", Page::Themes, "Home background"},

        {"newtabs", Page::Tabs, "New tabs"},
        {"closing", Page::Tabs, "Closing and switching"},
        {"memory", Page::Tabs, "Memory"},
        {"tabbar", Page::Tabs, "In the tab bar"},
        {"tabwindows", Page::Tabs, "Windows"},

        {"search", Page::Browsing, "Searching"},
        {"links", Page::Browsing, "Links"},
        {"reading", Page::Browsing, "Reading mode"},
        {"video", Page::Browsing, "Video"},
        {"pages", Page::Browsing, "Pages"},

        {"arc", Page::Spaces, "Coming from Arc?"},
        {"spaces", Page::Spaces, "Spaces and profiles"},
        {"pins", Page::Spaces, "Pins"},
        {"opening", Page::Spaces, "Opening and starting"},

        {"passwords", Page::Passwords, "Your passwords"},
        {"forms", Page::Passwords, "Filling in forms"},

        {"blocking", Page::Privacy, "Blocking"},
        {"permissions", Page::Privacy, "Site permissions"},
        {"clear", Page::Privacy, "Clear"},

        {"extensions", Page::Extensions, "Installed"},

        {"mouse", Page::Keyboard, "Mouse and trackpad"},
        {"anywhere", Page::Keyboard, "From any app"},

        {"updates", Page::About, "Updates"},
        {"developer", Page::About, "Developer"},
    };
    return kGroups;
}

const std::vector<SettingsItem>& SettingsIndex::items() {
    using K = SettingsItem::Kind;
    static const std::vector<SettingsItem> kItems = {
        // General
        {"general.default", "browser", "Open links from other apps", "Make Search the default browser on Windows",
         "", {}, {"default browser"}, K::Control, "", false, false, ""},
        {"mail.webmail", "browser", "Email links open in", "Write in Gmail or another webmail, in a tab, instead of your mail app",
         "Email (mailto:) links open the webmail's compose view in a tab beside the current page.",
         {"mail.webmail"}, {"email", "mailto", "gmail", "mail", "outlook", "fastmail", "proton", "webmail"}, K::Control, "", false, false, ""},
        {"mail.default", "browser", "Make Search open email links", "So links from other apps open your webmail too",
         "Register Search as the Windows mailto: handler in Default Apps.",
         {}, {"email", "mailto", "default email", "handler"}, K::Control, "mail.webmail", false, false, ""},
        {"general.import", "browser", "Bring things over", "Bookmarks, history, and passwords from another browser",
         "From Chrome, Edge, Brave, Arc, Firefox, or Zen on this PC, or an exported file.",
         {}, {"import", "chrome", "edge", "arc", "firefox", "zen", "migrate"}, K::Control, "", false, false, ""},
        {"general.exportSpaces", "browser", "Export spaces", "Every space, its pins, folders and open tabs, to a file",
         "Export as Netscape HTML bookmarks or Search JSON.",
         {}, {"export", "backup", "spaces", "pins", "bookmarks", "html"}, K::Control, "", true, false, ""},
        {"sync.folder", "devices", "Sync through a folder", "Share spaces, pins, bookmarks, and settings as files in a folder you pick",
         "Choose a synced folder (OneDrive, Dropbox, or iCloud Drive) shared with your Mac or other Windows PCs. Never syncs history, passwords, cookies, or private tabs.",
         {"sync.folder"}, {"sync", "folder", "onedrive", "dropbox", "icloud drive", "mac", "devices"}, K::Control, "", false, false, ""},
        {"quit.confirm", "browser", "Confirm before quitting", "Ask before Alt+F4 or Quit Search closes the browser",
         "", {"quit.confirm"}, {"quit", "exit", "close"}, K::Control, "", false, true, ""},
        {"downloads.folder", "downloads", "Save to", "Where downloaded files land by default",
         "", {"downloads"}, {"download folder"}, K::Control, "", false, false, ""},
        {"downloads.ask", "downloads", "Ask where to save each file", "A Save dialog for every download",
         "", {"downloads.ask"}, {}, K::Control, "", false, false, ""},
        {"downloads.extras", "downloads", "Downloads button", "Keep the downloads button visible even when idle",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"downloads.button", "downloads", "Always show the downloads button", "Off, it shows only while a file comes in",
         "", {"downloads.button"}, {"downloads", "button"}, K::Control, "", false, true, "downloads.extras"},
        {"downloads.screenshots", "downloads", "Recent screenshots in Downloads", "Show recent captures from your Screenshots folder",
         "", {"downloads.screenshots"}, {"screenshots", "captures", "images"}, K::Control, "", false, true, "downloads.extras"},
        {"downloads.open", "downloads", "Open Downloads", "From its button, Ctrl+Shift+J and History > Downloads",
         "In a tab, floating popover, or side panel.",
         {"downloads.open"}, {"downloads window", "popover", "side panel"}, K::Control, "", false, true, ""},

        // Themes
        {"home.theme", "themes", "Home background", "Paint the blank tab: a colour, a gradient or your own picture",
         "Off by default. Drawn once and kept, so it costs nothing while you browse.",
         {"home.theme", "home.theme.image", "home.tuning"},
         {"themes", "wallpaper", "background", "gradient", "colour", "color", "solid", "new tab", "image"}, K::Wide, "", false, false, ""},

        // Appearance
        {"look", "theme", "Appearance", "Light, dark, or follow Windows. Pages follow it too",
         "", {"look"}, {"dark mode", "light mode", "theme", "system"}, K::Wide, "", false, false, ""},
        {"pages.dusk", "theme", "Darken pages that stay light", "Pages with no dark look of their own are darkened too",
         "Sites with a dark look of their own already follow it. Ctrl+Shift+D for the site you're on.",
         {"pages.dusk"}, {"dark", "dusk", "night"}, K::Control, "look", false, false, ""},
        {"tabs.layout", "window", "Tabs", "Across the top of the window, down a side as a column, or as icons only",
         "Icons only is a narrow column of each tab's icon with tooltips.",
         {"sidebar", "sidebar.position", "sidebar.icons"},
         {"sidebar", "vertical tabs", "column", "left", "right", "top", "tab bar", "icons only", "favicons"}, K::Wide, "", false, false, ""},
        {"sidebar.hides", "window", "Hide the column until the pointer reaches the edge", "The page takes the whole window; Ctrl+S keeps the tabs out",
         "", {"sidebar.hides"}, {"auto hide", "sidebar"}, K::Control, "tabs.layout", false, false, ""},
        {"window.column", "window", "The column", "How it folds and slides, its buttons, and the card in full screen",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"sidebar.slides", "window", "Slide the column in and out", "A gentler slide when Ctrl+S or the window's edge brings the column out",
         "", {"sidebar.slides"}, {"animation", "animate", "smooth", "slide", "sidebar", "arc"}, K::Control, "", false, true, "window.column"},
        {"sidebar.foldIcons", "window", "Ctrl+S makes the column icons only", "The tabs stay in sight as a narrow column of icons",
         "", {"sidebar.foldIcons"}, {"collapse", "compact", "narrow", "hide sidebar", "icons only"}, K::Control, "", false, true, "window.column"},
        {"fold.loadingLine", "window", "Loading line along the page's top", "A thin line shows how far a page has loaded",
         "", {"fold.loadingLine"}, {"loading", "progress", "line", "bar", "indicator"}, K::Control, "", false, false, ""},
        {"layout.cards", "window", "The page as a card", "A little room around the page, with rounded corners",
         "Off, the page reaches the window's edges with a hairline divider.",
         {"layout.cards"}, {"edge to edge", "rounded", "margin"}, K::Wide, "tabs.layout", false, false, ""},
        {"layout.cardsFullScreen", "window", "Keep the card in full screen", "Off, the page goes edge to edge in full screen",
         "", {"layout.cardsFullScreen"}, {"full screen", "fullscreen", "card", "margin"}, K::Control, "", false, true, "window.column"},
        {"window.top", "window", "Tabs across the top", "Back, forward and reload on the left, and a shorter tab bar",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"toolbar.left", "window", "Back, forward and reload on the left", "Before the tabs across the top",
         "", {"toolbar.left"}, {"toolbar", "buttons", "navigation"}, K::Control, "", false, true, "window.top"},
        {"tabs.compact", "window", "Shorter tab bar", "Only a few pixels above and below the tabs, for more of the page",
         "", {"tabs.compact"}, {"compact", "slim", "thin", "height", "tab bar"}, K::Control, "", false, true, "window.top"},
        {"address.shown", "window", "Always show the address bar", "The page's full address at the top of the sidebar or before the tabs",
         "", {"address.shown"}, {"address bar", "url", "location", "omnibox"}, K::Control, "", false, false, ""},
        {"address.width", "window", "Address width", "Before the tabs across the top",
         "", {"address.width"}, {"address bar", "url", "width"}, K::Control, "address.shown", false, true, ""},
        {"address.place", "window", "Address bar position", "With the tabs down a side (Sidebar or Above the page)",
         "", {"address.place"}, {"address bar", "url", "toolbar", "above", "chrome"}, K::Control, "address.shown", false, true, ""},
        {"scrollbars.fade", "window", "Fade scroll bars when scrolling stops", "Thin overlay bars that fade when idle",
         "", {"scrollbars.fade"}, {"scrollbar", "scrollbars", "overlay", "fade"}, K::Control, "", false, true, ""},
        {"window.glass", "window", "Translucent window backdrop", "Acrylic/Mica backdrop behind the sidebar and frame",
         "", {"window.glass"}, {"glass", "acrylic", "mica", "translucent", "blur"}, K::Control, "", false, false, ""},
        {"window.glass.style", "window", "Glass style", "Frosted Acrylic, or layered Mica glass",
         "", {"window.glass.style"}, {"mica", "acrylic", "frosted", "glass"}, K::Control, "window.glass", false, false, ""},
        {"window.glass.clear", "window", "Transparency", "From the space's colour on the glass to clear glass",
         "", {"window.glass.clear"}, {"transparency", "tint", "opacity", "glass"}, K::Control, "window.glass", false, false, ""},
        {"window.glass.grain", "window", "Grain", "A still noise over the glass",
         "", {"window.glass.grain"}, {"grain", "noise", "texture", "glass"}, K::Control, "window.glass", false, true, ""},
        {"sidebar.roomy", "tablook", "Roomier tabs", "Taller rows, larger titles and bigger pinned squares",
         "", {"sidebar.roomy"}, {"bigger", "larger", "text size", "accessibility"}, K::Control, "tabs.layout", false, false, ""},
        {"tabs.liquid", "tablook", "Liquid Glass tab", "The active tab pill glides, stretches, and settles between tabs",
         "Under Reduce animations it moves directly to the tab you select.",
         {"tabs.liquid"}, {"liquid glass", "liquid", "glass", "active tab", "selected tab", "animation", "wobble"}, K::Control, "", false, true, ""},
        {"sidebar.doorsUp", "tablook", "Buttons at the top", "Bookmarks and downloads beside back, forward and reload",
         "", {"sidebar.doorsUp"}, {"minimal", "toolbar", "footer", "bottom"}, K::Control, "", false, true, "window.column"},
        {"buttons.shown", "tablook", "Buttons", "Untick any you reach with the keys: the tabs get the room",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"helm.shown", "tablook", "Back, forward and reload", "Untick any you reach with the keys",
         "", {"helm.back.hidden", "helm.forward.hidden", "helm.reload.hidden"},
         {"toolbar", "buttons", "navigation", "hide", "back", "forward", "reload"}, K::Wide, "", false, true, "buttons.shown"},
        {"foot.shown", "tablook", "Buttons under the column", "Untick bookmarks, extensions, or profile to hide its button",
         "", {"foot.bookmarks.hidden", "foot.profile.hidden", "foot.extensions.hidden"},
         {"toolbar", "buttons", "footer", "bookmarks", "extensions", "profile", "minimal"}, K::Wide, "", false, true, "buttons.shown"},
        {"sidebar.foldButton", "tablook", "Sidebar button", "Beside the window's buttons, to hide the sidebar as Ctrl+S does",
         "", {"sidebar.foldButton"}, {"hide sidebar", "collapse", "toggle", "fold"}, K::Control, "", false, true, "window.column"},
        {"sidebar.narrowIcons", "tablook", "Narrow to icons", "Pulled narrower than 200px, the sidebar becomes a strip of site icons",
         "", {"sidebar.narrowIcons"}, {"collapse", "compact", "narrow", "strip", "icons only"}, K::Note, "", true, false, ""},
        {"sidebar.player", "tablook", "What's playing in other tabs", "At the foot of the sidebar, to pause or jump to audio tabs",
         "", {"sidebar.player"}, {"media", "music", "now playing", "pause", "player", "audio"}, K::Note, "", true, false, ""},
        {"glyph", "tablook", "Tabs show", "A letter or the site's icon",
         "", {"glyph"}, {"favicon", "icons", "letters"}, K::Control, "", false, true, ""},
        {"tabs.highContrast", "tablook", "High contrast text", "Tab titles in full ink instead of soft grey",
         "", {"tabs.highContrast"}, {"contrast", "accessibility", "bold", "readable"}, K::Control, "", false, false, ""},
        {"tabs.pinCounts", "tablook", "Show counts on pins", "A pinned page's unread count from its title as a badge",
         "", {"tabs.pinCounts"}, {"badge", "unread", "count", "messages", "pinned"}, K::Note, "", true, false, ""},
        {"bookmarks.bar", "tablook", "Show the bookmarks bar", "Your bookmarks in a row above the page",
         "", {"bookmarks.bar"}, {"favorites bar"}, K::Control, "", false, false, ""},
        {"bookmarks.side", "tablook", "Show the bookmarks bar in the sidebar", "At the top of the sidebar in every space",
         "", {"bookmarks.side"}, {"favorites bar", "bookmarks toolbar", "sidebar", "folders"}, K::Control, "bookmarks.bar", false, false, ""},
        {"bookmarks.extras", "tablook", "Bookmarks bar", "Icons only, or only on new tabs",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"bookmarks.iconsOnly", "tablook", "Show icons only on the bookmarks bar", "Each bookmark as its site's icon",
         "", {"bookmarks.iconsOnly"}, {"favorites bar", "favicons", "icon only"}, K::Control, "", false, true, "bookmarks.extras"},
        {"bookmarks.newTabOnly", "tablook", "Show the bookmarks bar only on new tabs", "Hidden while a page is open",
         "", {"bookmarks.newTabOnly"}, {"favorites bar", "new tab", "only", "hide"}, K::Control, "", false, true, "bookmarks.extras"},
        {"motion.light", "motion", "Save power in Battery Saver", "Shorten springs to 0.16s ease-out and sleep tabs sooner on Battery Saver",
         "", {"motion.light"}, {"battery", "power", "animations", "motion"}, K::Note, "", true, false, ""},
        {"motion.extras", "motion", "Motion", "Fewer animations, or download flight animations",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"motion.downloads", "motion", "Animate downloads", "A new download arcs into the downloads button",
         "", {"motion.downloads"}, {"downloads", "animation", "arc", "motion"}, K::Control, "", false, true, "motion.extras"},
        {"motion.instant", "motion", "Reduce animations", "Switching tabs, spaces and panels happens immediately",
         "", {"motion.instant"}, {"animations", "motion", "instant", "faster", "reduce motion"}, K::Control, "", false, true, "motion.extras"},

        // Tabs
        {"tabs.newPlace", "newtabs", "New tab position", "Where a link or Ctrl+T's new tab goes in the row",
         "", {"tabs.newPlace"}, {"new tab", "order"}, K::Control, "", false, false, ""},
        {"tabs.frontBeside", "newtabs", "Links opened in front go beside their page", "A link opening a new tab lands right after its opener",
         "", {"tabs.frontBeside"}, {"target blank", "new tab", "order", "opener"}, K::Note, "", true, false, ""},
        {"tabs.newAfterLast", "closing", "Leave a new tab when the last tab closes", "Otherwise you land on a pinned tab",
         "", {"tabs.newAfterLast"}, {"last tab"}, K::Note, "", true, false, ""},
        {"tabs.keepWindow", "closing", "Keep the window when its last tab closes", "Ctrl+W on the last empty tab leaves the window open",
         "", {"tabs.keepWindow"}, {"last tab", "close window", "keep window"}, K::Control, "", false, true, ""},
        {"tabs.closeGoesBack", "closing", "Closing a tab goes back to the one before", "Otherwise you land on the neighbouring tab",
         "", {"tabs.closeGoesBack"}, {"close", "previous tab", "recent"}, K::Control, "", false, false, ""},
        {"tabs.swipeBackCloses", "closing", "Swipe back closes a tab a link opened", "Back closes a link-opened tab and returns to its opener",
         "", {"tabs.swipeBackCloses"}, {"swipe", "back", "close", "gesture"}, K::Note, "", true, false, ""},
        {"home.grid", "newtabs", "Show the Home bookmarks on a new tab", "Sites from your Home bookmark folder on blank tabs",
         "", {"home.grid"}, {"home", "start page", "new tab", "speed dial"}, K::Note, "", true, false, ""},
        {"home.tiles", "newtabs", "Site tiles on a new tab", "Editable site chips under the address field",
         "", {"home.tiles"}, {"shortcuts", "tiles", "speed dial", "top sites"}, K::Control, "", false, false, ""},
        {"tabs.undoReopens", "closing", "Ctrl+Z reopens a closed tab", "Reopen a tab or restore moved tabs right after closing",
         "", {"tabs.undoReopens"}, {"undo", "reopen", "closed tab", "restore"}, K::Note, "", true, false, ""},
        {"tabs.switcher", "closing", "The Ctrl+Tab switcher", "Background link order and pinned-tab visibility",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"tabs.switcherBehindFirst", "closing", "Ctrl+Tab goes to a link opened behind", "Place recently opened background links first in MRU order",
         "", {"tabs.switcherBehindFirst"}, {"ctrl tab", "switcher", "background", "recent"}, K::Control, "", false, true, "tabs.switcher"},
        {"tabs.switcherLeavesOutPins", "closing", "The Ctrl+Tab switcher leaves out pinned tabs", "Show only regular open tabs in Ctrl+Tab",
         "", {"tabs.switcherLeavesOutPins"}, {"ctrl tab", "switcher", "pins", "pinned"}, K::Control, "", false, true, "tabs.switcher"},
        {"tabs.lazy", "newtabs", "Load background tabs when you go to them", "Wait to load middle-clicked links until selected",
         "", {"tabs.lazy"}, {"lazy", "background"}, K::Control, "", false, true, ""},
        {"tabs.popupWindows", "newtabs", "Open sized pop-ups in small windows", "Sized popups open in their own mini window",
         "", {"tabs.popupWindows"}, {"popup", "pop-up", "window"}, K::Note, "", true, false, ""},
        {"tabs.sleep", "memory", "Sleep tabs you aren't using", "Suspend idle tabs via TrySuspendAsync and keep cached previews",
         "", {"tabs.sleep", "tabs.sleep.pace"}, {"memory", "discard", "suspend", "ram"}, K::Wide, "", false, false, ""},
        {"tabs.marks", "tabbar", "Sleeping tabs and tab numbers", "Dim sleeping tabs and show Ctrl+1..9 shortcut hints",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"tabs.sleep.dim", "memory", "Dim sleeping tabs", "Fade a resting tab's title and icon until focused",
         "", {"tabs.sleep.dim"}, {"sleep", "dim", "fade", "suspend"}, K::Control, "", false, true, "tabs.marks"},
        {"tabs.close.after", "memory", "Close tabs you leave alone", "Auto-archive unpinned, unnamed, ungrouped tabs after inactivity",
         "", {"tabs.close.after"}, {"auto close", "archive", "clean up"}, K::Control, "", false, false, ""},
        {"tabs.shortcuts", "tabbar", "Show tab numbers while Ctrl is held", "Show which tab Ctrl+1..9 selects",
         "", {"tabs.shortcuts"}, {"numbers", "shortcut"}, K::Control, "", false, true, "tabs.marks"},
        {"tabs.address", "tabbar", "Show the address on the tab you're on", "Show registrable site host on active tab at rest",
         "", {"tabs.address"}, {"url", "domain", "security", "address bar"}, K::Control, "", false, false, ""},
        {"tabs.click", "tabbar", "Clicking the tab you're on", "Keep its name, or double-click to rename",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"tabs.clickKeepsName", "tabbar", "Clicking the tab you're on keeps its name", "Edit the address in the address bar or with Ctrl+L",
         "", {"tabs.clickKeepsName"}, {"click", "tab name", "title", "keep name", "address bar"}, K::Control, "", false, true, "tabs.click"},
        {"tabs.clickRenames", "tabbar", "Double click to rename", "Edit the tab's name when clicking the active tab",
         "", {"tabs.clickRenames"}, {"rename", "name", "title", "double click"}, K::Control, "", false, true, "tabs.click"},
        {"tabs.mirror", "tabwindows", "Same tabs in every window", "Mirror open tabs across windows of the same profile",
         "", {"tabs.mirror"}, {"mirror", "arc", "sync tabs", "every window"}, K::Control, "", false, true, ""},

        // Browsing
        {"search.engine", "search", "Search with", "Default search engine for non-URL queries",
         "", {"search.engine", "search.custom", "search.customSuggest"},
         {"google", "duckduckgo", "engine", "kagi", "bing", "suggestions"}, K::Control, "", false, false, ""},
        {"search.shift", "search", "Shift-Enter searches with", "Alternate search engine when pressing Shift+Enter",
         "", {"search.shift", "search.shiftCustom"}, {"shift enter", "second engine", "alternate"}, K::Control, "", false, true, ""},
        {"search.suggest", "search", "Suggestions from your search engine", "Send typed query words for live search suggestions",
         "", {"search.suggest"}, {"autocomplete", "suggest"}, K::Control, "", false, false, ""},
        {"field.top", "search", "Enter takes the top suggestion", "Arc command-bar style: highlight first suggestion automatically",
         "", {"field.top"}, {"arc", "enter", "return", "first suggestion", "autocomplete"}, K::Control, "", false, true, ""},
        {"search.keywords", "search", "Site shortcuts", "A prefix word sends your query straight to that site",
         "", {"search.keywords"}, {"keyword", "bang"}, K::Control, "", false, false, ""},
        {"links.little", "links", "Open links from other apps in a small window", "Read and close, or promote into Search",
         "", {"links.little"}, {"little arc", "mini window", "small window"}, K::Control, "", false, false, ""},
        {"links.little.tabs", "links", "Go to a tab that has the page", "Switch to an existing tab instead of opening duplicates",
         "", {"links.little.tabs"}, {"switch to tab", "already open", "duplicate"}, K::Control, "", false, true, ""},
        {"reader.follows", "reading", "Reading mode follows light and dark", "Match Reader Mode paper color to the window theme",
         "", {"reader.follows"}, {"reader", "dark"}, K::Note, "", true, false, ""},
        {"float.style", "video", "The floating video", "Search's own mini window or system Picture-in-Picture",
         "", {"float.style"}, {"pip", "picture in picture", "mini player"}, K::Control, "", false, false, ""},
        {"float.own", "video", "Float the video on its own", "Pop out playing video when leaving its tab or Search",
         "", {"float.leave", "float.away"}, {"pip", "picture in picture", "switch apps"}, K::Wide, "", false, false, ""},
        {"float.minimize", "video", "Minimize the floating video", "Tuck floating PiP small to a screen edge",
         "", {"float.minimize"}, {"minimize", "pip", "collapse"}, K::Note, "", true, false, ""},
        {"meet.pip", "video", "Google Meet's own mini window", "Pop out Google Meet calls when switching tabs",
         "", {"meet.pip"}, {"google meet", "meet", "pip", "call"}, K::Note, "", true, false, ""},
        {"media.click", "video", "Videos wait for a click", "Block autoplay until clicked",
         "", {"media.click"}, {"autoplay", "auto-play"}, K::Control, "", false, false, ""},
        {"video.keys", "video", "Space and arrow keys control videos", "Space plays/pauses and Left/Right skip 5 seconds",
         "", {"video.keys"}, {"space bar", "arrow keys", "seek", "pause", "video"}, K::Note, "", true, false, ""},
        {"fullscreen.extras", "video", "Full screen", "Press Esc twice to leave full screen",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"fullscreen.escapeTwice", "video", "Press Esc twice to leave full screen", "The first press shows a reminder, as in Arc",
         "", {"fullscreen.escapeTwice"}, {"escape", "full screen"}, K::Control, "", false, true, "fullscreen.extras"},
        {"fullscreen.keepsWindow", "video", "Keep the window in use during full screen", "Its tabs stay in reach while a video plays on another virtual desktop",
         "", {"fullscreen.keepsWindow"}, {"full screen", "desktop", "space", "video"}, K::Control, "", false, true, "fullscreen.extras"},
        {"pageZoom", "pages", "Page zoom", "Default zoom level for new sites",
         "", {"pageZoom"}, {"zoom", "size", "scale"}, K::Control, "", false, false, ""},
        {"translate.target", "pages", "Translation language", "Default target language for Translate Page",
         "", {"translate.target"}, {"translate", "language"}, K::Control, "", false, false, ""},
        {"pages.capture", "pages", "Capture pages", "Capture an area, an element, or the whole page",
         "", {"pages.capture"}, {"screenshot", "capture", "snapshot", "png", "arc"}, K::Note, "", true, false, ""},
        {"pages.extras", "pages", "Capture and Hide Elements", "Copy captures only, and move or resize hidden shapes",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"pages.capture.copyOnly", "pages", "Copy captures only", "Copy screenshot to clipboard without saving a PNG file",
         "", {"pages.capture.copyOnly"}, {"screenshot", "capture", "clipboard", "copy"}, K::Control, "", false, true, "pages.extras"},
        {"hiding.shapes", "pages", "Move and resize with Hide Elements", "Drag or resize outlined page elements",
         "", {"hiding.shapes"}, {"hide elements", "move", "resize", "zap", "boost"}, K::Control, "", false, true, "pages.extras"},
        {"sites.styles", "pages", "Your own style for a site", "Custom per-site CSS applied at document start",
         "", {"sites.styles"}, {"boost", "boosts", "css", "style", "stylesheet", "custom css"}, K::Control, "", true, false, ""},
        {"pages.120", "pages", "Pages at 120 Hz", "High-refresh rendering on supported displays",
         "", {"pages.120.mode"}, {"frame rate", "fps", "smooth", "120"}, K::Control, "", false, true, ""},

        // Spaces & Pins
        {"arc.setup", "arc", "Set Up Like Arc", "Tabs on the left, spaces, pinned rows, 12h auto-close, peek, and floating video",
         "", {}, {"arc", "auto archive", "peek", "picture in picture", "swipe back"}, K::Control, "", false, false, ""},
        {"arc.import", "arc", "Bring Arc's spaces and pins over", "Import spaces, pins, and folders from Arc on Windows",
         "", {}, {"arc", "import"}, K::Control, "", false, false, ""},
        {"spaces", "spaces", "Spaces", "Separate sets of tabs, switched with Ctrl+1..9 or a trackpad swipe",
         "", {"spaces"}, {"workspaces", "containers"}, K::Control, "", false, false, ""},
        {"spaces.extras", "spaces", "More for spaces", "Shortcut swapping, one button per space, and asking where links go",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"spaces.commandNumbers", "spaces", "Alt+1..9 vs Ctrl+1..9 for spaces", "Swap space and tab number shortcut bindings",
         "", {"spaces.commandNumbers"}, {"arc", "ctrl", "alt", "spaces", "numbers", "shortcut"}, K::Control, "", false, true, "spaces.extras"},
        {"spaces.buttons", "spaces", "One button per space", "Show every space icon at the foot of the sidebar",
         "", {"spaces.buttons"}, {"arc", "spaces", "buttons", "icons", "switcher"}, K::Control, "", false, true, "spaces.extras"},
        {"profiles", "spaces", "Profiles", "Spaces with separate sign-ins, history, and bookmarks",
         "", {}, {"profile", "accounts", "work", "personal"}, K::Control, "", false, false, ""},
        {"profiles.oneWindow", "spaces", "Profiles in one window", "Switch every profile's spaces inside one window",
         "", {"profiles.oneWindow"}, {"arc", "profiles", "single window", "merge"}, K::Control, "profiles", false, true, ""},
        {"spaces.links", "spaces", "Send links to a space", "Route matching sites to their designated space automatically",
         "", {"spaces.links", "spaces.links.rules", "spaces.links.other"},
         {"arc", "air traffic control", "route", "routing", "rules", "domain"}, K::Control, "spaces", false, false, ""},
        {"links.ask", "spaces", "Ask which space for links from other apps", "Choose the target space before loading external links",
         "", {"links.ask", "links.ask.last"}, {"choose space", "which space", "ask"}, K::Control, "", false, true, "spaces.extras"},
        {"pins.keep", "pins", "Pins keep their site", "Links elsewhere open in peek, and Ctrl+W returns pins home",
         "", {"pins.home", "pins.peek"}, {"pinned tabs", "go home", "reset pin"}, K::Note, "", true, false, ""},
        {"pins.list", "pins", "Pinned rows", "Pins as rows under squares, and Clear over loose tabs",
         "", {"pins.list"}, {"arc", "pinned", "reset pin", "favicon"}, K::Control, "tabs.layout", false, false, ""},
        {"pins.preview", "pins", "Preview pins on hover", "Hover a pin for a cached thumbnail and unread count",
         "", {"pins.preview"}, {"preview", "hover", "thumbnail", "pinned", "unread"}, K::Note, "", true, false, ""},
        {"pins.folders", "pins", "Folders in pinned rows", "Nested pin folders (up to 3 levels) and RSS Live Folders",
         "", {"pins.folders"}, {"arc", "folder", "nested", "live folder", "rss", "atom"}, K::Note, "", true, false, ""},
        {"pins.clicks", "pins", "Clicks on pins", "Ctrl-click opens a tab, and links from pins open beside",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"pins.folderPeek", "pins", "Peek into folded folders", "Hover a folded folder for a quick list of its pages",
         "", {"pins.folderPeek"}, {"arc", "folder", "folded", "peek", "hover"}, K::Control, "pins.list", false, true, ""},
        {"pins.commandNewTab", "pins", "Ctrl-click on a pin opens a new tab", "Open a new tab at the pin's address",
         "", {"pins.commandNewTab"}, {"ctrl click", "pinned", "arc"}, K::Control, "", false, true, "pins.clicks"},
        {"pins.linksNewTab", "pins", "Links from pinned tabs open in a new tab", "Clicked links in pins open as loose tabs",
         "", {"pins.linksNewTab"}, {"pinned", "links", "new tab", "arc"}, K::Control, "", false, true, "pins.clicks"},
        {"newtab.floating", "opening", "New tab in a floating field", "Ctrl+T raises the address field over the page",
         "", {"newtab.floating"}, {"command bar", "ctrl t", "spotlight"}, K::Control, "", false, false, ""},
        {"field.extras", "opening", "The Ctrl+T field", "Centered on the window and matching open tabs",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"field.window", "opening", "The field in the middle of the window", "Center Ctrl+T / Ctrl+L over the entire window",
         "", {"field.window"}, {"command bar", "spotlight", "center", "arc", "zen"}, K::Control, "", false, true, "field.extras"},
        {"newtab.recent", "opening", "Recent places in the new tab", "List the last three visited sites before typing",
         "", {"newtab.recent"}, {"recent", "history", "suggestions"}, K::Note, "", true, false, ""},
        {"newtab.arc", "opening", "Ctrl+T finds your open tabs", "Prefer matching open tabs and pins on Enter",
         "", {"newtab.arc"}, {"arc", "open tabs", "switch tab", "pins"}, K::Control, "", false, true, "field.extras"},
        {"commandbar", "opening", "Address bar commands", "Type settings or downloads to jump straight there",
         "", {"commandbar"}, {"commands", "command palette"}, K::Note, "", true, false, ""},
        {"start.fresh", "opening", "Start with a fresh window", "Keep pins, groups, and named tabs; drop leftover tabs on launch",
         "", {"start.fresh"}, {"restore", "session", "startup"}, K::Control, "", false, false, ""},

        // Passwords
        {"passwords.open", "passwords", "Your passwords", "Encrypted with Windows DPAPI and gated by Windows Hello",
         "", {}, {"vault", "dpapi", "windows hello"}, K::Control, "", false, false, ""},
        {"passwords.save", "passwords", "Offer to save passwords", "Prompt once after a successful sign-in",
         "", {"passwords.save"}, {"save password"}, K::Control, "", false, false, ""},
        {"passwords.fill", "passwords", "Fill in sign-ins", "Offer saved accounts beneath sign-in inputs",
         "", {"passwords.fill"}, {"autofill", "login"}, K::Control, "", false, false, ""},
        {"passwords.fill.prove", "passwords", "Ask for Windows Hello before filling", "Verify Windows Hello / PIN with a 60s grace window",
         "", {"passwords.fill.prove"}, {"windows hello", "biometric", "fingerprint", "pin", "autofill", "secure"}, K::Control, "passwords.fill", false, false, ""},
        {"passkeys", "passwords", "Offer passkeys", "Windows Hello or device passkey, on sites that offer one",
         "", {"passkeys"}, {"webauthn", "windows hello", "fido2"}, K::Control, "", false, false, ""},
        {"contacts.fill", "forms", "Fill in your contact details", "Offer your local contact card under name, email, phone, and address boxes",
         "", {"contacts.fill"}, {"autofill", "address", "email", "phone", "name", "contact"}, K::Control, "", false, false, ""},

        // Privacy
        {"shield", "blocking", "Block ads and trackers", "Network-level third-party blocker and YouTube ad removal",
         "", {"shield"}, {"adblock", "ad blocker", "ads", "youtube"}, K::Control, "", false, false, ""},
        {"sites.keep", "blocking", "Prevent cross-site tracking", "Isolate third-party tracking state across sites",
         "", {"sites.keep"}, {"itp", "cookies", "tracking"}, K::Control, "", false, false, ""},
        {"privacy.clickIDs", "blocking", "Remove click trackers from links", "Strip gclid, fbclid and similar IDs before load",
         "", {"privacy.clickIDs"}, {"gclid", "fbclid", "click id", "link tracking"}, K::Control, "", false, false, ""},
        {"privacy.gpc", "blocking", "Tell sites not to sell or share your data", "Send Sec-GPC: 1 Global Privacy Control header",
         "", {"privacy.gpc"}, {"gpc", "do not sell", "global privacy control"}, K::Control, "", false, false, ""},
        {"privacy.httpsFirst", "blocking", "Try HTTPS first", "Upgrade http:// navigations to https:// automatically",
         "", {"privacy.httpsFirst"}, {"https", "https first", "secure", "upgrade"}, K::Control, "", false, false, ""},
        {"notifications.ask", "permissions", "Let sites ask to send notifications", "Gate site notifications before reaching Windows Toast",
         "", {"notifications.ask"}, {"notifications", "alerts", "push", "toast"}, K::Control, "", false, false, ""},
        {"privacy.forget", "permissions", "Camera, microphone, location and notifications", "Review per-site permissions",
         "", {}, {"permissions", "camera", "microphone", "location", "reset"}, K::Control, "", false, false, ""},
        {"clear.history", "clear", "History", "Clear browsing history", "", {}, {"clear history"}, K::Control, "", false, false, ""},
        {"clear.cookies", "clear", "Cookies and sign-ins", "Clear cookies and sign-ins", "", {}, {"cookies", "sign out"}, K::Control, "", false, false, ""},
        {"clear.cache", "clear", "Cache", "Clear cached web data", "", {}, {"clear cache", "cache storage"}, K::Control, "", false, false, ""},

        // Keyboard & Mouse
        {"links.peek", "mouse", "Peek at a link", "Open clicked links in an overlay panel over the current page",
         "", {"links.peek", "links.peekClick"}, {"preview", "shift click", "peek"}, K::Control, "", false, false, ""},
        {"peek.split", "mouse", "Peek and Split View", "Peek persistence, Alt-click splits, and split pane controls",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"links.peek.stays", "mouse", "Peek stays with its tab", "Hide peek on tab switch and restore when returning",
         "", {"links.peek.stays"}, {"peek", "keep peek", "switch tabs"}, K::Control, "", false, true, "peek.split"},
        {"links.optionSplit", "mouse", "Alt-click a link opens it in Split View", "Open link side by side",
         "", {"links.optionSplit"}, {"alt click", "split", "side by side", "open beside"}, K::Control, "", false, true, "peek.split"},
        {"split.controls", "mouse", "Controls over a page in Split View", "Hover capsule to swap, separate, or close split panes",
         "", {"split.controls"}, {"split", "side by side", "move page", "controls"}, K::Control, "", false, true, "peek.split"},
        {"mouse.habits", "mouse", "Mouse and key habits", "Backspace goes back, middle-button scrolling, smooth wheel",
         "", {}, {}, K::Wide, "", false, true, ""},
        {"keys.backspaceBack", "mouse", "Backspace goes back", "Backspace goes back when no input is focused",
         "", {"keys.backspaceBack"}, {"backspace", "back", "previous page", "history"}, K::Control, "", false, true, "mouse.habits"},
        {"autoscroll", "mouse", "Scroll with the middle button", "Middle-click drag scrolling",
         "", {"autoscroll"}, {"middle click", "autoscroll", "wheel"}, K::Control, "", false, true, "mouse.habits"},
        {"wheel.smooth", "mouse", "Smooth scrolling with a mouse wheel", "Ease notched mouse wheel steps smoothly",
         "", {"wheel.smooth"}, {"smooth scrolling", "mouse wheel", "notch"}, K::Control, "", false, true, "mouse.habits"},
        {"swipe.history", "mouse", "Hold a swipe to pick from history", "Pause a back/forward swipe to choose a page",
         "", {"swipe.history"}, {"gesture", "trackpad", "back"}, K::Note, "", true, false, ""},
        {"launcher.on", "anywhere", "Open the address field from any app", "Global hotkey summons a quick address bar anywhere on Windows",
         "", {"launcher.on", "launcher.key"}, {"launcher", "global", "hotkey", "shortcut", "quick search", "anywhere"}, K::Control, "", false, false, ""},
        {"launcher.key", "anywhere", "Key", "Global hotkey to summon the Launcher",
         "", {"launcher.key"}, {"hotkey", "global shortcut"}, K::Control, "launcher.on", false, false, ""},
        {"launcher.little", "anywhere", "Open in a small window", "Open Launcher results in a mini floating window",
         "", {"launcher.little"}, {"little window", "small window"}, K::Control, "launcher.on", false, true, ""},

        // About & Developer
        {"updates.version", "updates", "Updates", "Checked periodically in the background", "", {}, {"version", "update"}, K::Control, "", false, false, ""},
        {"update.install", "updates", "Install updates on its own", "Download, verify Authenticode signature, and stage updates",
         "", {"update.install"}, {"automatic updates"}, K::Control, "", false, false, ""},
        {"update.notice", "updates", "Show when an update is ready", "Notice at the foot of the sidebar when an update waits",
         "", {"update.notice"}, {"update ready", "restart to update"}, K::Note, "", true, false, ""},
        {"about.feedback", "updates", "Found something wrong?", "Opens a feedback draft with the version already filled in",
         "", {}, {"bug", "feedback", "report"}, K::Control, "", false, false, ""},
        {"about.notes", "updates", "What's new", "Every version's release notes, newest first",
         "", {}, {"release notes", "changelog"}, K::Control, "", false, false, ""},
        {"developer.local", "developer", "Developer Mode for local sites", "localhost, 127.0.0.1 and .test pages show full address and tool bar",
         "Any site can also be toggled in Developer Mode from its site card or Ctrl+Shift+Alt+I.",
         {"developer.local", "developer.sites"},
         {"developer mode", "dev mode", "localhost", "local", "127.0.0.1", "cache", "hard reload", "devtools"}, K::Control, "", false, true, ""},
        {"devtools", "developer", "Developer Tools", "Edge WebView2 DevTools inspector, console, and network panel",
         "", {"devtools.primary"},
         {"devtools", "developer tools", "elements", "styles", "console", "network", "sources", "debugger", "memory"}, K::Control, "", false, true, ""},

        // Extensions
        {"extensions.sites", "extensions", "Where an extension runs", "Each extension's Runs on: all sites, sites you name, or on click",
         "Right-click an extension's button to run it only on the site you're on.",
         {"extensions.sites"}, {"site access", "sites", "permissions", "host", "on click", "activetab", "extension"}, K::Note, "", true, false, ""},

        // Find-only notes for built-in features
        {"note.split", "window", "Split View", "Always there: drag a tab onto a page or press Ctrl+Alt+N (up to 4 panes)",
         "", {"splitView"}, {"split", "side by side"}, K::Note, "", true, false, ""},
        {"note.groups", "newtabs", "Tab groups", "Always there: right-click a tab > Add to New Group",
         "", {"tabs.groups"}, {"groups", "folders"}, K::Note, "", true, false, ""},
        {"note.panel", "links", "Websites in the side panel", "Always there: View > Side Panel or right-click a tab",
         "", {"panel.sites"}, {"side panel"}, K::Note, "", true, false, ""},
        {"note.awake", "memory", "Keep selected sites awake", "Always there: Keep This Site Awake on the site card",
         "", {"tabs.keepAwake"}, {"awake", "sleep"}, K::Note, "", true, false, ""},
        {"note.sitesearch", "search", "Search a site from the address field", "Always there: type a site name, then Tab",
         "", {"search.sites"}, {"tab to search", "site search"}, K::Note, "", true, false, ""},
        {"note.spaceGradient", "spaces", "A space's colour or gradient", "Always there with Spaces: space menu > Colour",
         "", {"spaces.gradient"}, {"gradient", "theme", "colour", "color", "tint", "grain"}, K::Note, "", true, false, ""},
        {"note.sharedpins", "pins", "Pins in every space", "Always there with Spaces: right-click a pin > Keep in Every Space",
         "", {"pins.shared"}, {"favorites", "shared pins"}, K::Note, "", true, false, ""},
        {"note.pinback", "pins", "A pin's number again goes back", "Always there: press a pin's Ctrl+number again to return home",
         "", {"pins.numberBack"}, {"ctrl 1", "toggle"}, K::Note, "", true, false, ""},
        {"note.switcher", "mouse", "Keys in the tab switcher", "Always there: Ctrl+W, Ctrl+R, Ctrl+M and Ctrl+O while Ctrl+Tab is up",
         "", {"switcher.keys"}, {"ctrl tab", "switcher"}, K::Note, "", true, false, ""},
        {"note.translate", "pages", "Translate pages", "Always there: right-click a page > Translate Page",
         "", {"translate.pages"}, {"translate", "language"}, K::Note, "", true, false, ""},
        {"note.links", "links", "Show where links go", "Always there: link preview bubble at bottom of page",
         "", {"links.show"}, {"status bar", "hover"}, K::Note, "", true, false, ""},
        {"note.flick", "video", "Flick the floating video to a corner", "Swipe/drag floating video toward a corner",
         "", {"float.flicks"}, {"flick", "corner"}, K::Note, "", true, false, ""},
    };
    return kItems;
}

const SettingsGroup* SettingsIndex::group(std::string_view id) noexcept {
    for (const auto& g : groups()) {
        if (g.id == id) return &g;
    }
    return nullptr;
}

const SettingsItem* SettingsIndex::item(std::string_view id) noexcept {
    for (const auto& it : items()) {
        if (it.id == id) return &it;
    }
    return nullptr;
}

std::vector<const SettingsGroup*> SettingsIndex::groupsOf(Page page) {
    std::vector<const SettingsGroup*> out;
    for (const auto& g : groups()) {
        if (g.page == page) out.push_back(&g);
    }
    return out;
}

std::vector<const SettingsItem*> SettingsIndex::itemsIn(std::string_view groupId) {
    std::vector<const SettingsItem*> out;
    for (const auto& it : items()) {
        if (it.group == groupId && !it.findOnly && !it.advanced && it.within.empty()) {
            out.push_back(&it);
        }
    }
    return out;
}

std::vector<const SettingsItem*> SettingsIndex::advancedOf(Page page) {
    std::vector<const SettingsItem*> out;
    for (const auto* g : groupsOf(page)) {
        for (const auto& it : items()) {
            if (it.group == g->id && it.advanced && !it.findOnly && it.within.empty()) {
                out.push_back(&it);
            }
        }
    }
    return out;
}

std::vector<const SettingsItem*> SettingsIndex::linesOf(std::string_view rowId) {
    std::vector<const SettingsItem*> out;
    for (const auto& it : items()) {
        if (it.within == rowId) out.push_back(&it);
    }
    return out;
}

std::vector<const SettingsItem*> SettingsIndex::find(std::string_view typed) {
    const auto words = splitWhitespaceLower(typed);
    if (words.empty()) {
        return {};
    }
    static const std::vector<SearchRow> kRows = buildSearchIndex();
    std::vector<const SettingsItem*> out;
    for (const auto& row : kRows) {
        const bool allMatch = std::all_of(words.begin(), words.end(), [&](const std::string& w) {
            if (w.size() == 1) {
                return row.starts[static_cast<unsigned char>(w[0])];
            }
            return row.haystack.find(w) != std::string::npos;
        });
        if (allMatch) {
            out.push_back(row.item);
        }
    }
    return out;
}

bool SettingsIndex::applies(const SettingsItem& item, const core::Preferences& prefs, bool severalProfiles) {
    if (item.within.empty()) {
        const auto children = linesOf(item.id);
        if (!children.empty()) {
            return std::any_of(children.begin(), children.end(), [&](const SettingsItem* child) {
                return applies(*child, prefs, severalProfiles);
            });
        }
    }

    const auto id = item.id;
    if (id == "pages.dusk") return prefs.look() != design::Look::Light || prefs.darkensPages();
    if (id == "tabs.liquid") return !(prefs.sidebar() && prefs.sideIcons());
    if (id == "sidebar.roomy" || id == "sidebar.player" || id == "sidebar.doorsUp" ||
        id == "sidebar.foldButton" || id == "sidebar.narrowIcons") {
        return prefs.sidebar() && !prefs.sideIcons();
    }
    if (id == "sidebar.hides" || id == "sidebar.slides" || id == "layout.cards" || id == "pins.list") {
        return prefs.sidebar();
    }
    if (id == "layout.cardsFullScreen") return prefs.sidebar() && prefs.cards();
    if (id == "address.width") return prefs.addressLine() && !prefs.sidebar();
    if (id == "address.place") return prefs.addressLine() && prefs.sidebar();
    if (id == "tabs.clickKeepsName") return prefs.addressLine() && !prefs.iconColumn() && !prefs.tabClickRenames();
    if (id == "tabs.clickRenames") return !prefs.iconColumn();
    if (id == "window.glass.clear" || id == "window.glass.grain") return prefs.glass() && !prefs.usesSpaces();
    if (id == "window.glass.style") return prefs.glass();
    if (id == "pins.folders") return prefs.sidebar() && prefs.listsPins();
    if (id == "pins.folderPeek") return prefs.sidebar() && prefs.listsPins() && prefs.pinFolders();
    if (id == "sidebar.foldIcons") return prefs.sidebar() && !prefs.sideHides();
    if (id == "bookmarks.side") return prefs.sidebar() && prefs.bookmarksBar();
    if (id == "bookmarks.iconsOnly") return prefs.bookmarksBar();
    if (id == "bookmarks.newTabOnly") return prefs.bookmarksBar() && !prefs.sideBookmarks();
    if (id == "passwords.fill.prove") return prefs.fillsPasswords();
    if (id == "toolbar.left" || id == "tabs.compact") return !prefs.sidebar();
    if (id == "profiles.oneWindow") return severalProfiles;
    if (id == "spaces.links" || id == "links.ask" || id == "spaces.buttons") return prefs.usesSpaces();
    if (id == "tabs.frontBeside") return prefs.newTabPlace() == design::NewTabPlace::Next;
    if (id == "newtab.recent" || id == "newtab.arc") return prefs.floatingNewTab();
    if (id == "mail.default") return prefs.webmail() != design::Webmail::None;
    if (id == "links.peek.stays") return prefs.peeksLinks() || prefs.pinsGoHome();
    if (id == "launcher.key" || id == "launcher.little") return prefs.launcher();
    if (id == "pages.capture.copyOnly") return prefs.capturesPages();
    return true;
}

std::string_view SettingsIndex::needs(const SettingsItem& item) noexcept {
    const auto id = item.id;
    if (id == "pages.dusk") return "Only while Search isn't set to Light";
    if (id == "toolbar.left" || id == "tabs.compact" || id == "address.width" || id == "window.top") {
        return "Only with the tabs across the top";
    }
    if (id == "bookmarks.extras") return "Only with the bookmarks bar shown";
    if (id == "tabs.click") return "Only with titles in the column or tabs across the top";
    if (id == "tabs.liquid") return "Only with titles in the column or tabs across the top";
    if (id == "sidebar.roomy" || id == "sidebar.doorsUp" || id == "sidebar.foldButton" || id == "sidebar.narrowIcons") {
        return "Only with titles in the column";
    }
    if (id == "window.glass.clear" || id == "window.glass.grain") return "Only with translucent backdrop on";
    if (id == "sidebar.foldIcons") return "Only with the column down a side and not hidden until the edge";
    if (id == "tabs.clickKeepsName") {
        return "Only with the address bar always shown, titles in the column or across the top, and Double click to rename off";
    }
    if (id == "tabs.clickRenames") return "Only with titles in the column or tabs across the top";
    if (id == "profiles.oneWindow") return "Only with more than one profile";
    if (id == "spaces.links" || id == "links.ask" || id == "spaces.buttons") return "Only with Spaces on";
    if (id == "sidebar.player") return "Only with titles in the sidebar";
    if (id == "tabs.frontBeside") return "Only with New tab position on After current";
    if (id == "newtab.recent" || id == "newtab.arc") return "Only with the new tab in a floating field";
    if (id == "mail.default") return "Only with a webmail chosen for email links";
    if (id == "links.peek.stays") return "Only when links or pins open peeks";
    if (id == "launcher.key" || id == "launcher.little") return "Only with the global Launcher on";
    if (id == "bookmarks.side") return "Only with the bookmarks bar shown and the tabs down a side";
    if (id == "pins.folderPeek") return "Only with Pinned rows on";
    return "Only with the tabs down a side";
}

TabsLayout SettingsIndex::tabsLayout(const core::Preferences& prefs) noexcept {
    if (!prefs.sidebar()) return TabsLayout::Top;
    if (prefs.sideIcons()) return TabsLayout::Icons;
    return prefs.sidePosition() == design::SidebarPosition::Right ? TabsLayout::Right : TabsLayout::Left;
}

void SettingsIndex::setTabsLayout(core::Preferences& prefs, TabsLayout layout) {
    switch (layout) {
    case TabsLayout::Top:
        prefs.setSidebar(false);
        break;
    case TabsLayout::Icons:
        prefs.setSideIcons(true);
        prefs.setSidebar(true);
        break;
    case TabsLayout::Left:
    case TabsLayout::Right:
        prefs.setSidePosition(layout == TabsLayout::Right ? design::SidebarPosition::Right
                                                          : design::SidebarPosition::Left);
        prefs.setSideIcons(false);
        prefs.setSidebar(true);
        break;
    }
}

SleepChoice SettingsIndex::sleepChoice(const core::Preferences& prefs) noexcept {
    if (!prefs.sleepsTabs()) return SleepChoice::Never;
    switch (prefs.sleepPace()) {
    case models::SleepPace::Later: return SleepChoice::Later;
    case models::SleepPace::Normal: return SleepChoice::Normal;
    case models::SleepPace::Sooner: return SleepChoice::Sooner;
    }
    return SleepChoice::Normal;
}

void SettingsIndex::setSleepChoice(core::Preferences& prefs, SleepChoice choice) {
    switch (choice) {
    case SleepChoice::Never:
        prefs.setSleepsTabs(false);
        break;
    case SleepChoice::Later:
        prefs.setSleepPace(models::SleepPace::Later);
        prefs.setSleepsTabs(true);
        break;
    case SleepChoice::Normal:
        prefs.setSleepPace(models::SleepPace::Normal);
        prefs.setSleepsTabs(true);
        break;
    case SleepChoice::Sooner:
        prefs.setSleepPace(models::SleepPace::Sooner);
        prefs.setSleepsTabs(true);
        break;
    }
}

FloatOwn SettingsIndex::floatOwn(const core::Preferences& prefs) noexcept {
    if (prefs.floatsAway()) return FloatOwn::TabsOrApps;
    return prefs.floatsOnLeave() ? FloatOwn::Tabs : FloatOwn::Never;
}

void SettingsIndex::setFloatOwn(core::Preferences& prefs, FloatOwn own) {
    prefs.setFloatsOnLeave(own != FloatOwn::Never);
    prefs.setFloatsAway(own == FloatOwn::TabsOrApps);
}

PeekChoice SettingsIndex::peekChoice(const core::Preferences& prefs) noexcept {
    if (!prefs.peeksLinks()) return PeekChoice::Off;
    switch (prefs.peekClick()) {
    case design::PeekClick::Shift: return PeekChoice::Shift;
    case design::PeekClick::OptionShift: return PeekChoice::OptionShift;
    case design::PeekClick::OptionCommand: return PeekChoice::OptionCommand;
    }
    return PeekChoice::Shift;
}

void SettingsIndex::setPeekChoice(core::Preferences& prefs, PeekChoice choice) {
    switch (choice) {
    case PeekChoice::Off:
        prefs.setPeeksLinks(false);
        break;
    case PeekChoice::Shift:
        prefs.setPeekClick(design::PeekClick::Shift);
        prefs.setPeeksLinks(true);
        break;
    case PeekChoice::OptionShift:
        prefs.setPeekClick(design::PeekClick::OptionShift);
        prefs.setPeeksLinks(true);
        break;
    case PeekChoice::OptionCommand:
        prefs.setPeekClick(design::PeekClick::OptionCommand);
        prefs.setPeeksLinks(true);
        break;
    }
}

bool SettingsIndex::pinsKeepSite(const core::Preferences& prefs) noexcept {
    return prefs.pinsGoHome() || prefs.pinsPeek();
}

void SettingsIndex::setPinsKeepSite(core::Preferences& prefs, bool keep) {
    prefs.setPinsGoHome(keep);
    prefs.setPinsPeek(keep);
}

bool LikeArc::looksLikeArc(const core::Preferences& prefs) noexcept {
    return SettingsIndex::tabsLayout(prefs) == TabsLayout::Left &&
           prefs.usesSpaces() &&
           prefs.listsPins() &&
           prefs.pinsGoHome() &&
           prefs.pinsPeek() &&
           prefs.floatingNewTab() &&
           prefs.tabLife() != design::TabLife::Never &&
           SettingsIndex::floatOwn(prefs) != FloatOwn::Never &&
           prefs.swipeBackCloses() &&
           prefs.peeksLinks();
}

std::vector<std::string> LikeArc::setUp(core::Preferences& prefs) {
    const ArcSnapshot snap{
        prefs.sidebar(),
        prefs.sideIcons(),
        prefs.sidePosition(),
        prefs.usesSpaces(),
        prefs.listsPins(),
        prefs.pinsGoHome(),
        prefs.pinsPeek(),
        prefs.floatingNewTab(),
        prefs.tabLife(),
        prefs.floatsOnLeave(),
        prefs.floatsAway(),
        prefs.swipeBackCloses(),
        prefs.peeksLinks(),
        prefs.peekClick(),
    };

    std::vector<std::string> changed;
    if (SettingsIndex::tabsLayout(prefs) != TabsLayout::Left) {
        SettingsIndex::setTabsLayout(prefs, TabsLayout::Left);
        changed.push_back("tabs on the left");
    }
    if (!prefs.usesSpaces()) {
        prefs.setUsesSpaces(true);
        changed.push_back("Spaces");
    }
    if (!prefs.listsPins()) {
        prefs.setListsPins(true);
        changed.push_back("pinned rows");
    }
    if (!(prefs.pinsGoHome() && prefs.pinsPeek())) {
        SettingsIndex::setPinsKeepSite(prefs, true);
        changed.push_back("pins keep their site");
    }
    if (!prefs.floatingNewTab()) {
        prefs.setFloatingNewTab(true);
        changed.push_back("the floating new tab");
    }
    if (prefs.tabLife() == design::TabLife::Never) {
        prefs.setTabLife(design::TabLife::HalfDay);
        changed.push_back("tabs close after 12 hours");
    }
    if (SettingsIndex::floatOwn(prefs) == FloatOwn::Never) {
        SettingsIndex::setFloatOwn(prefs, FloatOwn::Tabs);
        changed.push_back("the video floats on its own");
    }
    if (!prefs.swipeBackCloses()) {
        prefs.setSwipeBackCloses(true);
        changed.push_back("swipe back closes a link's tab");
    }
    if (!prefs.peeksLinks()) {
        SettingsIndex::setPeekChoice(prefs, PeekChoice::Shift);
        changed.push_back("Shift-click peeks at a link");
    }

    if (!changed.empty()) {
        before_ = snap;
    }
    return changed;
}

void LikeArc::undo(core::Preferences& prefs) {
    if (!before_.has_value()) {
        return;
    }
    const ArcSnapshot& b = *before_;
    prefs.setSidePosition(b.sidePosition);
    prefs.setSideIcons(b.sideIcons);
    prefs.setSidebar(b.sidebar);
    prefs.setUsesSpaces(b.spaces);
    prefs.setListsPins(b.listsPins);
    prefs.setPinsGoHome(b.pinsGoHome);
    prefs.setPinsPeek(b.pinsPeek);
    prefs.setFloatingNewTab(b.floatingNewTab);
    prefs.setTabLife(b.tabLife);
    prefs.setFloatsOnLeave(b.floatsOnLeave);
    prefs.setFloatsAway(b.floatsAway);
    prefs.setSwipeBackCloses(b.swipeBackCloses);
    prefs.setPeekClick(b.peekClick);
    prefs.setPeeksLinks(b.peeksLinks);
    before_.reset();
}

bool LikeArc::undoable(const core::Preferences& prefs) const noexcept {
    return before_.has_value() && looksLikeArc(prefs);
}

std::unordered_map<std::string, std::string> SettingsIndex::values(const core::Preferences& prefs) {
    auto layoutStr = [&]() -> std::string {
        switch (tabsLayout(prefs)) {
        case TabsLayout::Top: return "top";
        case TabsLayout::Left: return "left";
        case TabsLayout::Right: return "right";
        case TabsLayout::Icons: return "icons";
        }
        return "left";
    };
    auto sleepStr = [&]() -> std::string {
        switch (sleepChoice(prefs)) {
        case SleepChoice::Never: return "never";
        case SleepChoice::Later: return "later";
        case SleepChoice::Normal: return "normal";
        case SleepChoice::Sooner: return "sooner";
        }
        return "normal";
    };
    auto floatStr = [&]() -> std::string {
        switch (floatOwn(prefs)) {
        case FloatOwn::Never: return "never";
        case FloatOwn::Tabs: return "tabs";
        case FloatOwn::TabsOrApps: return "tabsOrApps";
        }
        return "tabs";
    };
    auto peekStr = [&]() -> std::string {
        switch (peekChoice(prefs)) {
        case PeekChoice::Off: return "off";
        case PeekChoice::Shift: return "shift";
        case PeekChoice::OptionShift: return "optionShift";
        case PeekChoice::OptionCommand: return "optionCommand";
        }
        return "shift";
    };
    auto bstr = [](bool b) -> std::string { return b ? "true" : "false"; };
    return {
        {"glyph", std::string(design::toString(prefs.glyph()))},
        {"tabs.layout", layoutStr()},
        {"tabs.sleep", sleepStr()},
        {"float.own", floatStr()},
        {"pins.keep", bstr(pinsKeepSite(prefs))},
        {"pins.home", bstr(prefs.pinsGoHome())},
        {"pins.peek", bstr(prefs.pinsPeek())},
        {"pins.linksNewTab", bstr(prefs.pinLinksOpenTabs())},
        {"keys.backspaceBack", bstr(prefs.backspaceGoesBack())},
        {"links.peek", peekStr()},
        {"pages.120", std::string(design::toString(prefs.fastPages()))},
        {"swipe.history", bstr(prefs.holdsHistory())},
        {"tabs.address", bstr(prefs.showsAddress())},
        {"links.show", bstr(prefs.showsLinks())},
        {"float.flicks", bstr(prefs.floatFlicks())},
        {"arc", bstr(LikeArc::looksLikeArc(prefs))},
        {"profiles.oneWindow", bstr(prefs.profilesInOneWindow())},
        {"tabs.mirror", bstr(prefs.mirrorsTabs())},
        {"sidebar.slides", bstr(prefs.slidesColumn())},
    };
}

bool SettingsIndex::apply(std::string_view id, std::string_view value, core::Preferences& prefs) {
    auto parseBool = [](std::string_view v) -> std::optional<bool> {
        if (v == "true" || v == "1") return true;
        if (v == "false" || v == "0") return false;
        return std::nullopt;
    };
    if (id == "tabs.layout") {
        if (value == "top") setTabsLayout(prefs, TabsLayout::Top);
        else if (value == "left") setTabsLayout(prefs, TabsLayout::Left);
        else if (value == "right") setTabsLayout(prefs, TabsLayout::Right);
        else if (value == "icons") setTabsLayout(prefs, TabsLayout::Icons);
        else return false;
        return true;
    }
    if (id == "tabs.sleep") {
        if (value == "never") setSleepChoice(prefs, SleepChoice::Never);
        else if (value == "later") setSleepChoice(prefs, SleepChoice::Later);
        else if (value == "normal") setSleepChoice(prefs, SleepChoice::Normal);
        else if (value == "sooner") setSleepChoice(prefs, SleepChoice::Sooner);
        else return false;
        return true;
    }
    if (id == "float.own") {
        if (value == "never") setFloatOwn(prefs, FloatOwn::Never);
        else if (value == "tabs") setFloatOwn(prefs, FloatOwn::Tabs);
        else if (value == "tabsOrApps") setFloatOwn(prefs, FloatOwn::TabsOrApps);
        else return false;
        return true;
    }
    if (id == "links.peek") {
        if (value == "off") setPeekChoice(prefs, PeekChoice::Off);
        else if (value == "shift") setPeekChoice(prefs, PeekChoice::Shift);
        else if (value == "optionShift") setPeekChoice(prefs, PeekChoice::OptionShift);
        else if (value == "optionCommand") setPeekChoice(prefs, PeekChoice::OptionCommand);
        else return false;
        return true;
    }
    if (id == "pins.keep") {
        const auto b = parseBool(value);
        if (!b) return false;
        setPinsKeepSite(prefs, *b);
        return true;
    }
    if (id == "tabs.mirror") {
        const auto b = parseBool(value);
        if (!b) return false;
        prefs.setMirrorsTabs(*b);
        return true;
    }
    if (id == "pins.linksNewTab") {
        const auto b = parseBool(value);
        if (!b) return false;
        prefs.setPinLinksOpenTabs(*b);
        return true;
    }
    if (id == "keys.backspaceBack") {
        const auto b = parseBool(value);
        if (!b) return false;
        prefs.setBackspaceGoesBack(*b);
        return true;
    }
    if (id == "sidebar.slides") {
        const auto b = parseBool(value);
        if (!b) return false;
        prefs.setSlidesColumn(*b);
        return true;
    }
    if (id == "profiles.oneWindow") {
        const auto b = parseBool(value);
        if (!b) return false;
        prefs.setProfilesInOneWindow(*b);
        return true;
    }
    return false;
}

SettingsIndex::DescribedItem SettingsIndex::describe(const SettingsItem& item) {
    const auto* grp = group(item.group);
    DescribedItem d;
    d.id = std::string(item.id);
    d.page = std::string(pageTitle(item.page()));
    d.group = std::string(item.group);
    d.groupTitle = grp ? std::string(grp->title) : "";
    d.title = std::string(item.title);
    d.detail = std::string(item.detail);
    for (auto k : item.keys) {
        d.keys.emplace_back(k);
    }
    d.findOnly = item.findOnly;
    d.isNote = (item.kind == SettingsItem::Kind::Note);
    d.parent = std::string(item.parent);
    d.advanced = item.advanced;
    d.within = std::string(item.within);
    return d;
}

} // namespace search::settings
