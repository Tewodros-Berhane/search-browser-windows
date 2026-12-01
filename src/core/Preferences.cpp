#include "core/Preferences.hpp"

#include "core/InstallState.hpp"
#include "core/Store.hpp"

#include <shlobj.h>
#include <windows.h>

#include <algorithm>
#include <cmath>

namespace search::core {

namespace {

std::string defaultDownloadsPath(const std::filesystem::path& storeFolder) {
    if (Store::testing()) {
        const auto testDl = storeFolder / L"Downloads";
        std::error_code ec;
        std::filesystem::create_directories(testDl, ec);
        return testDl.string();
    }
    PWSTR raw = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_CREATE, nullptr, &raw);
    struct Guard {
        PWSTR p = nullptr;
        ~Guard() {
            if (p) CoTaskMemFree(p);
        }
    } guard{raw};
    if (SUCCEEDED(hr) && raw) {
        return std::filesystem::path(raw).string();
    }
    return (storeFolder / L"Downloads").string();
}

std::optional<double> clampedDouble(const PrefsStore& store, std::string_view key, double lo, double hi) {
    const auto val = store.getDouble(key);
    if (!val.has_value() || !std::isfinite(*val)) {
        return std::nullopt;
    }
    return std::clamp(*val, lo, hi);
}

std::optional<double> rangedDouble(const PrefsStore& store, std::string_view key, double lo, double hi) {
    const auto val = store.getDouble(key);
    if (!val.has_value() || !std::isfinite(*val) || *val < lo || *val > hi) {
        return std::nullopt;
    }
    return val;
}

template <typename EnumT, typename Parser>
std::optional<EnumT> readEnum(const PrefsStore& store, std::string_view key, Parser parser) {
    const auto s = store.getString(key);
    return s.has_value() ? parser(*s) : std::nullopt;
}

std::optional<std::string> normalizeHomeTheme(std::string_view raw) {
    if (raw == "off" || raw == "solid" || raw == "gradient" || raw == "custom") {
        return std::string(raw);
    }
    if (raw == "openRoad" || raw == "desertHighway" || raw == "coastalCliffs" ||
        raw == "mountainLake" || raw == "riceTerraces" || raw == "northernLights" ||
        raw == "saturnRise" || raw == "moonscape" || raw == "cityAtNight" ||
        raw == "monsoonForest" || raw == "stickers") {
        return std::string("off");
    }
    return std::nullopt;
}

std::vector<models::Keyword> decodeKeywords(const PrefsStore& store) {
    const auto raw = store.getRaw("search.keywords");
    if (!raw.has_value() || !raw->is_array()) return {};
    std::vector<models::Keyword> out;
    for (const auto& item : *raw) {
        if (!item.is_object()) continue;
        std::string id;
        if (item.contains("id") && item["id"].is_string()) {
            id = item["id"].get<std::string>();
        }
        if (item.contains("keyword") && item.contains("template") &&
            item["keyword"].is_string() && item["template"].is_string()) {
            out.push_back({std::move(id), item["keyword"].get<std::string>(), item["template"].get<std::string>()});
        } else if (item.contains("shortcut") && item.contains("templateUrl") &&
                   item["shortcut"].is_string() && item["templateUrl"].is_string()) {
            out.push_back({std::move(id), item["shortcut"].get<std::string>(), item["templateUrl"].get<std::string>()});
        }
    }
    return out;
}

std::vector<models::SpaceRoute> decodeRoutes(const PrefsStore& store) {
    auto raw = store.getRaw("spaces.links.rules");
    if (!raw.has_value()) {
        raw = store.getRaw("spaces.routeRules");
    }
    if (!raw.has_value() || !raw->is_array()) return {};
    std::vector<models::SpaceRoute> out;
    for (const auto& item : *raw) {
        if (!item.is_object()) continue;
        if (item.contains("site") && item.contains("space") &&
            item["site"].is_string() && item["space"].is_string()) {
            out.push_back({item["site"].get<std::string>(), item["space"].get<std::string>()});
        } else if (item.contains("host") && item.contains("spaceId") &&
                   item["host"].is_string() && item["spaceId"].is_string()) {
            out.push_back({item["host"].get<std::string>(), item["spaceId"].get<std::string>()});
        }
    }
    return out;
}

std::vector<models::LinkChoice> decodeLinkChoices(const PrefsStore& store) {
    const auto raw = store.getRaw("links.ask.last");
    if (!raw.has_value() || !raw->is_array()) return {};
    std::vector<models::LinkChoice> out;
    for (const auto& item : *raw) {
        if (item.is_object() && item.contains("site") && item.contains("space") &&
            item["site"].is_string() && item["space"].is_string()) {
            out.push_back({item["site"].get<std::string>(), item["space"].get<std::string>()});
        }
    }
    return out;
}

std::optional<models::LauncherKey> decodeLauncherKey(const PrefsStore& store) {
    const auto raw = store.getRaw("launcher.key");
    if (!raw.has_value() || !raw->is_object()) return std::nullopt;
    if (raw->contains("modifiers") && raw->contains("vkCode") &&
        (*raw)["modifiers"].is_number_unsigned() && (*raw)["vkCode"].is_number_unsigned()) {
        return models::LauncherKey{(*raw)["modifiers"].get<uint32_t>(), (*raw)["vkCode"].get<uint32_t>()};
    }
    return std::nullopt;
}

} // namespace

Preferences::Preferences(PrefsStore& store, std::filesystem::path folder)
    : store_(store), folder_(std::move(folder)) {
    // 1. Settle install kind & defaults before anything writes to prefs.json
    InstallState::settle(store_, folder_);
    InstallState::settleLittleLinks(store_, folder_);
    SidebarDefault::settle(store_, Store::testing(), folder_);

    // 2. Load Window / Look / Motion
    look_ = readEnum<design::Look>(store_, "look", design::lookFromString).value_or(design::Look::System);
    if (const auto ht = store_.getString("home.theme")) {
        homeTheme_ = normalizeHomeTheme(*ht).value_or("off");
    } else {
        homeTheme_ = "off";
    }
    homeTuning_ = store_.getString("home.tuning").value_or("");
    homeThemeImage_ = store_.getString("home.theme.image");
    glass_ = store_.boolOr("window.glass", false);
    glassGrain_ = clampedDouble(store_, "window.glass.grain", 0.0, 1.0).value_or(0.2);
    glassClear_ = clampedDouble(store_, "window.glass.clear", 0.0, 1.0).value_or(0.5);
    glassStyle_ = readEnum<design::GlassStyle>(store_, "window.glass.style", design::glassStyleFromString)
                      .value_or(design::GlassStyle::Frosted);
    liquidTabs_ = store_.boolOr("tabs.liquid", false);
    instantMotion_ = store_.boolOr("motion.instant", false);
    lightMotion_ = Retired::on("motion.light", store_);
    animatesDownloads_ = store_.boolOr("motion.downloads", false);
    cards_ = store_.boolOr("layout.cards", true);
    cardsInFullScreen_ = store_.boolOr("layout.cardsFullScreen", false);
    scrollbarsFade_ = store_.boolOr("scrollbars.fade", false);
    escapeTwice_ = store_.boolOr("fullscreen.escapeTwice", false);
    keepsWindow_ = store_.boolOr("fullscreen.keepsWindow", false);
    pageZoom_ = clampedDouble(store_, "pageZoom", 0.5, 3.0).value_or(1.0);

    // 3. Sidebar & Tabs
    if (const auto sb = store_.getBool("sidebar")) {
        sidebar_ = *sb;
    } else if (const auto manner = store_.getString("manner")) {
        sidebar_ = (*manner == "side");
    } else {
        sidebar_ = SidebarDefault::fresh(Store::testing());
    }
    sidePosition_ = readEnum<design::SidebarPosition>(store_, "sidebar.position", design::sidebarPositionFromString)
                        .value_or(design::SidebarPosition::Left);
    sideWidth_ = clampedDouble(store_, "sidebar.width", design::Metrics::sideMin, design::Metrics::sideMax)
                     .value_or(design::Metrics::sideDefault);
    sideHides_ = store_.boolOr("sidebar.hides", false);
    slidesColumn_ = store_.boolOr("sidebar.slides", false);
    roomyTabs_ = store_.boolOr("sidebar.roomy", false);
    doorsUp_ = store_.boolOr("sidebar.doorsUp", false);
    foldButton_ = store_.boolOr("sidebar.foldButton", false);
    sideIcons_ = store_.boolOr("sidebar.icons", false);
    foldsToIcons_ = store_.boolOr("sidebar.foldIcons", false);
    narrowsToIcons_ = Retired::on("sidebar.narrowIcons", store_);
    narrowed_ = store_.boolOr("sidebar.narrowed", false);
    showsPlayer_ = Retired::on("sidebar.player", store_);
    sidePanelWidth_ = clampedDouble(store_, "sidepanel.width", design::Metrics::sidePanelMin, design::Metrics::sidePanelMax)
                          .value_or(design::Metrics::sidePanelDefault);
    navigationLeft_ = store_.boolOr("toolbar.left", false);
    compactStrip_ = store_.boolOr("tabs.compact", false);
    glyph_ = readEnum<design::Glyph>(store_, "glyph", design::glyphFromString).value_or(design::Glyph::Icons);
    sleepsTabs_ = store_.boolOr("tabs.sleep", true);
    dimsSleepingTabs_ = store_.boolOr("tabs.sleep.dim", false);
    sleepPace_ = readEnum<models::SleepPace>(store_, "tabs.sleep.pace", models::sleepPaceFromString)
                     .value_or(models::SleepPace::Normal);
    tabLife_ = design::tabLifeFromInt(store_.intOr("tabs.close.after", 0)).value_or(design::TabLife::Never);
    lazyTabs_ = store_.boolOr("tabs.lazy", false);
    newTabAfterLast_ = Retired::on("tabs.newAfterLast", store_);
    keepWindowAfterLast_ = store_.boolOr("tabs.keepWindow", false);
    tabsGive_ = Retired::off("tabs.give", store_);
    closeGoesBack_ = store_.boolOr("tabs.closeGoesBack", false);
    undoReopensTab_ = Retired::on("tabs.undoReopens", store_);
    homeGrid_ = Retired::on("home.grid", store_);
    homeTiles_ = store_.boolOr("home.tiles", false);
    switcherBehindFirst_ = store_.boolOr("tabs.switcherBehindFirst", false);
    switcherLeavesOutPins_ = store_.boolOr("tabs.switcherLeavesOutPins", false);
    frontLinksBeside_ = Retired::on("tabs.frontBeside", store_);
    swipeBackCloses_ = Retired::on("tabs.swipeBackCloses", store_);
    mirrorsTabs_ = store_.boolOr("tabs.mirror", false);
    newTabPlace_ = readEnum<design::NewTabPlace>(store_, "tabs.newPlace", design::newTabPlaceFromString)
                       .value_or(design::NewTabPlace::Next);
    startsFresh_ = store_.boolOr("start.fresh", false);
    confirmsQuit_ = store_.boolOr("quit.confirm", false);
    showsTabShortcuts_ = store_.boolOr("tabs.shortcuts", false);
    showsReading_ = Retired::off("tabs.reading", store_);
    showsPinCounts_ = Retired::on("tabs.pinCounts", store_);
    highContrastText_ = store_.boolOr("tabs.highContrast", false);
    showsAddress_ = store_.boolOr("tabs.address", true);
    tabClickAddressOnly_ = Retired::off("tabs.clickAddressOnly", store_);
    tabClickKeepsName_ = store_.boolOr("tabs.clickKeepsName", false);
    tabClickRenames_ = store_.boolOr("tabs.clickRenames", false);
    showsLoadingLine_ = store_.boolOr("fold.loadingLine", false);
    splitControls_ = store_.boolOr("split.controls", false);

    // 4. Omnibox & Search
    addressLine_ = store_.boolOr("address.shown", false);
    addressWidth_ = readEnum<design::AddressWidth>(store_, "address.width", design::addressWidthFromString)
                        .value_or(design::AddressWidth::Small);
    addressPlace_ = readEnum<design::AddressPlace>(store_, "address.place", design::addressPlaceFromString)
                        .value_or(design::AddressPlace::Side);
    engine_ = readEnum<models::Engine>(store_, "search.engine", models::engineFromString)
                  .value_or(models::Engine::Google);
    customEngine_ = store_.getString("search.custom").value_or("");
    customSuggest_ = store_.getString("search.customSuggest").value_or("");
    shiftEngine_ = readEnum<models::Engine>(store_, "search.shift", models::engineFromString);
    shiftCustom_ = store_.getString("search.shiftCustom").value_or("");
    keywords_ = decodeKeywords(store_);
    engineSuggests_ = store_.boolOr("search.suggest", false);
    commandBar_ = Retired::on("commandbar", store_);
    floatingNewTab_ = store_.boolOr("newtab.floating", false);
    fieldOnWindow_ = store_.boolOr("field.window", false);
    fieldHidesPage_ = Retired::off("field.hidesPage", store_);
    recentInNewTab_ = Retired::on("newtab.recent", store_);
    arcTabPopup_ = store_.boolOr("newtab.arc", false);
    returnTakesTop_ = store_.boolOr("field.top", false);

    // 5. Spaces & Pins
    usesSpaces_ = store_.boolOr("spaces", false);
    spaceButtons_ = store_.boolOr("spaces.buttons", false);
    spacesOnCommand_ = store_.boolOr("spaces.commandNumbers", false);
    sendsLinksToSpaces_ = store_.getBool("spaces.links").value_or(store_.boolOr("spaces.routes", false));
    spaceRoutes_ = decodeRoutes(store_);
    spaceForOtherLinks_ = store_.getString("spaces.links.other");
    if (!spaceForOtherLinks_.has_value()) {
        spaceForOtherLinks_ = store_.getString("spaces.routeOther");
    }
    if (spaceForOtherLinks_) {
        if (const auto norm = models::normalizeUuid(*spaceForOtherLinks_)) {
            spaceForOtherLinks_ = *norm;
        } else {
            spaceForOtherLinks_.reset();
        }
    }
    profilesInOneWindow_ = store_.boolOr("profiles.oneWindow", false);
    listsPins_ = store_.boolOr("pins.list", false);
    pinFolders_ = Retired::on("pins.folders", store_);
    pinFolderPeek_ = store_.boolOr("pins.folderPeek", false);
    const auto homeOpt = store_.getBool("pins.home");
    const auto peekOpt = store_.getBool("pins.peek");
    const bool keepsSite = !Retired::honoured() ||
                           (!homeOpt.has_value() && !peekOpt.has_value() ? true : (homeOpt.value_or(false) || peekOpt.value_or(false)));
    pinsGoHome_ = keepsSite;
    pinsPeek_ = keepsSite;
    pinCommandOpensTab_ = store_.boolOr("pins.commandNewTab", false);
    pinLinksOpenTabs_ = store_.boolOr("pins.linksNewTab", false);

    // 6. Links, Chrome Buttons & Bookmarks
    peeksLinks_ = store_.boolOr("links.peek", true);
    peekClick_ = readEnum<design::PeekClick>(store_, "links.peekClick", design::peekClickFromString)
                     .value_or(design::PeekClick::Shift);
    peekStays_ = store_.boolOr("links.peek.stays", false);
    optionClickSplits_ = store_.boolOr("links.optionSplit", false);
    littleLinks_ = store_.boolOr("links.little", true);
    linksFindTabs_ = store_.boolOr("links.little.tabs", false);
    asksSpaceForLinks_ = store_.boolOr("links.ask", false);
    showsLinks_ = store_.boolOr("links.show", true);
    holdsHistory_ = Retired::on("swipe.history", store_);
    backspaceGoesBack_ = store_.boolOr("keys.backspaceBack", false);
    webmail_ = readEnum<design::Webmail>(store_, "mail.webmail", design::webmailFromString)
                   .value_or(design::Webmail::None);
    hidesBack_ = store_.boolOr("helm.back.hidden", false);
    hidesForward_ = store_.boolOr("helm.forward.hidden", false);
    hidesReload_ = store_.boolOr("helm.reload.hidden", false);
    hidesBookmarksDoor_ = store_.boolOr("foot.bookmarks.hidden", false);
    hidesProfileDoor_ = store_.boolOr("foot.profile.hidden", false);
    hidesExtensionsDoor_ = store_.boolOr("foot.extensions.hidden", false);
    pinPreviews_ = Retired::on("pins.preview", store_);
    readsTwins_ = Retired::off("reader.twins", store_);
    readerFollowsLook_ = Retired::on("reader.follows", store_);
    linkChoices_ = decodeLinkChoices(store_);
    translateTarget_ = store_.getString("translate.target").value_or("");
    translateAlways_ = store_.getStringArray("translate.always").value_or(std::vector<std::string>{});
    std::sort(translateAlways_.begin(), translateAlways_.end());
    translateAlways_.erase(std::unique(translateAlways_.begin(), translateAlways_.end()), translateAlways_.end());
    passkeys_ = store_.boolOr("passkeys", true);
    developerLocal_ = store_.boolOr("developer.local", !Store::testing());
    bookmarksBar_ = store_.boolOr("bookmarks.bar", false);
    bookmarksInSidebar_ = store_.boolOr("bookmarks.side", false);
    bookmarksNewTabOnly_ = store_.boolOr("bookmarks.newTabOnly", false);
    bookmarksIconsOnly_ = store_.boolOr("bookmarks.iconsOnly", false);

    // 7. Privacy, Blocking & Page Mods
    shielded_ = store_.boolOr("shield", true);
    keepsSignIns_ = store_.boolOr("sites.keep", false);
    sendsPrivacySignal_ = store_.boolOr("privacy.gpc", true);
    triesHTTPSFirst_ = store_.boolOr("privacy.httpsFirst", true);
    removesClickIDs_ = store_.boolOr("privacy.clickIDs", true);
    popupWindows_ = Retired::on("tabs.popupWindows", store_);
    popupSites_ = store_.getStringArray("privacy.popupSites").value_or(std::vector<std::string>{});
    siteNotifications_ = store_.boolOr("notifications.ask", true);
    darkensPages_ = store_.boolOr("pages.dusk", false);
    capturesPages_ = Retired::on("pages.capture", store_);
    copiesCapturesOnly_ = store_.boolOr("pages.capture.copyOnly", false);
    hidingShapes_ = store_.boolOr("hiding.shapes", false);
    sitesStyles_ = Retired::on("sites.styles", store_);
    autoScroll_ = store_.boolOr("autoscroll", false);
    videoKeys_ = Retired::on("video.keys", store_);
    meetPiP_ = Retired::on("meet.pip", store_);
    wheelGlides_ = store_.boolOr("wheel.smooth", false);
    bounces_ = Retired::off("pages.bounce", store_);
    fastPages_ = readEnum<design::FastPages>(store_, "pages.120.mode", design::fastPagesFromString)
                     .value_or(store_.boolOr("pages.120", false) ? design::FastPages::Always : design::FastPages::Never);
    awakeSites_ = store_.getStringArray("tabs.awakeSites").value_or(std::vector<std::string>{});

    // 8. Passwords, Downloads, Media, Sync, Launcher & Updates
    savesPasswords_ = store_.boolOr("passwords.save", true);
    fillsPasswords_ = store_.boolOr("passwords.fill", true);
    asksBeforeFilling_ = store_.boolOr("passwords.fill.prove", false);
    fillsContacts_ = store_.boolOr("contacts.fill", false);
    downloads_ = Store::testing() ? defaultDownloadsPath(folder_)
                                  : store_.getString("downloads").value_or(defaultDownloadsPath(folder_));
    asksWhereToSave_ = store_.boolOr("downloads.ask", false);
    alwaysShowsDownloads_ = store_.boolOr("downloads.button", false);
    screenshotsInDownloads_ = store_.boolOr("downloads.screenshots", false);
    downloadsOpening_ = readEnum<design::DownloadsOpening>(store_, "downloads.open", design::downloadsOpeningFromString)
                            .value_or(design::DownloadsOpening::Tab);
    waitsForPlay_ = store_.boolOr("media.click", false);
    floatFlicks_ = store_.boolOr("float.flicks", true);
    floatMinimizes_ = Retired::on("float.minimize", store_);
    floatsAway_ = store_.boolOr("float.away", false);
    floatsOnLeave_ = store_.boolOr("float.leave", true);
    floatStyle_ = readEnum<design::FloatStyle>(store_, "float.style", design::floatStyleFromString)
                      .value_or(design::FloatStyle::Search);
    panelSite_ = store_.getString("panel.site").value_or("");
    syncFolder_ = store_.getString("sync.folder");
    launcher_ = store_.boolOr("launcher.on", false);
    launcherLittle_ = store_.boolOr("launcher.little", false);
    launcherKey_ = decodeLauncherKey(store_);
    welcomed_ = store_.boolOr("welcomed", false) || store_.contains("glyph");
    installsUpdates_ = store_.getBool("update.install").value_or(store_.boolOr("updates.auto", true));
    showsUpdateReady_ = store_.contains("update.notice") ? Retired::on("update.notice", store_)
                                                         : Retired::on("updates.notice", store_);
    updateHiddenBuild_ = store_.getInt("update.notice.hidden").value_or(store_.intOr("updates.hiddenBuild", 0));
}

Preferences::~Preferences() { stopFollowing(); }

uint64_t Preferences::addObserver(Observer cb) {
    std::lock_guard<std::mutex> lk(observerMutex_);
    const uint64_t token = ++nextObserverToken_;
    observers_.emplace(token, std::move(cb));
    return token;
}

void Preferences::removeObserver(uint64_t token) {
    std::lock_guard<std::mutex> lk(observerMutex_);
    observers_.erase(token);
}

void Preferences::notifyObservers() {
    std::vector<Observer> list;
    {
        std::lock_guard<std::mutex> lk(observerMutex_);
        list.reserve(observers_.size());
        for (const auto& [_, fn] : observers_) {
            list.push_back(fn);
        }
    }
    for (const auto& fn : list) {
        if (fn) fn();
    }
}

bool Preferences::followFile(std::function<void(std::function<void()>)> dispatch) {
    return watcher_.start(store_.path(), [this, dispatch = std::move(dispatch)]() {
        if (dispatch) {
            dispatch([this]() { reread(); });
        } else {
            reread();
        }
    });
}

void Preferences::stopFollowing() { watcher_.stop(); }

template <typename T>
bool Preferences::take(T& member, std::string_view key, std::optional<T> read, T fallback) {
    if (read.has_value()) {
        return assign(member, *read);
    }
    if (store_.contains(key)) {
        // Key exists with an unknown/out-of-range value from a newer build: leave it untouched on disk.
        return false;
    }
    return assign(member, std::move(fallback));
}

template <typename T>
bool Preferences::assign(T& member, T value) {
    if (member == value) {
        return false;
    }
    member = std::move(value);
    return true;
}

bool Preferences::reread() {
    if (!store_.reload()) {
        return false;
    }
    bool changed = false;
    changed |= take(look_, "look", readEnum<design::Look>(store_, "look", design::lookFromString), design::Look::System);
    std::optional<std::string> themeRead;
    if (const auto ht = store_.getString("home.theme")) {
        themeRead = normalizeHomeTheme(*ht);
    }
    changed |= take(homeTheme_, "home.theme", themeRead, std::string("off"));
    changed |= assign(homeThemeImage_, store_.getString("home.theme.image"));
    changed |= take(homeTuning_, "home.tuning", store_.getString("home.tuning"), std::string(""));
    changed |= assign(navigationLeft_, store_.boolOr("toolbar.left", false));
    changed |= assign(compactStrip_, store_.boolOr("tabs.compact", false));
    const auto manner = store_.getString("manner");
    const bool sbFallback = manner.has_value() ? (*manner == "side") : SidebarDefault::fresh(Store::testing());
    changed |= take(sidebar_, "sidebar", store_.getBool("sidebar"), sbFallback);
    changed |= take(sidePosition_, "sidebar.position",
                    readEnum<design::SidebarPosition>(store_, "sidebar.position", design::sidebarPositionFromString),
                    design::SidebarPosition::Left);
    changed |= assign(sideHides_, store_.boolOr("sidebar.hides", false));
    changed |= assign(slidesColumn_, store_.boolOr("sidebar.slides", false));
    changed |= assign(roomyTabs_, store_.boolOr("sidebar.roomy", false));
    changed |= assign(doorsUp_, store_.boolOr("sidebar.doorsUp", false));
    changed |= assign(foldButton_, store_.boolOr("sidebar.foldButton", false));
    changed |= assign(sideIcons_, store_.boolOr("sidebar.icons", false));
    changed |= assign(foldsToIcons_, store_.boolOr("sidebar.foldIcons", false));
    changed |= assign(narrowsToIcons_, Retired::on("sidebar.narrowIcons", store_));
    changed |= assign(narrowed_, store_.boolOr("sidebar.narrowed", false));
    changed |= take(sideWidth_, "sidebar.width",
                    rangedDouble(store_, "sidebar.width", design::Metrics::sideMin, design::Metrics::sideMax),
                    static_cast<double>(design::Metrics::sideDefault));
    changed |= take(sidePanelWidth_, "sidepanel.width",
                    rangedDouble(store_, "sidepanel.width", design::Metrics::sidePanelMin, design::Metrics::sidePanelMax),
                    static_cast<double>(design::Metrics::sidePanelDefault));
    changed |= take(cards_, "layout.cards", store_.getBool("layout.cards"), true);
    changed |= assign(cardsInFullScreen_, store_.boolOr("layout.cardsFullScreen", false));
    changed |= assign(addressLine_, store_.boolOr("address.shown", false));
    changed |= assign(scrollbarsFade_, store_.boolOr("scrollbars.fade", false));
    changed |= take(addressWidth_, "address.width",
                    readEnum<design::AddressWidth>(store_, "address.width", design::addressWidthFromString),
                    design::AddressWidth::Small);
    changed |= take(addressPlace_, "address.place",
                    readEnum<design::AddressPlace>(store_, "address.place", design::addressPlaceFromString),
                    design::AddressPlace::Side);
    changed |= assign(glass_, store_.boolOr("window.glass", false));
    changed |= take(glassGrain_, "window.glass.grain", clampedDouble(store_, "window.glass.grain", 0.0, 1.0), 0.2);
    changed |= take(glassClear_, "window.glass.clear", clampedDouble(store_, "window.glass.clear", 0.0, 1.0), 0.5);
    changed |= take(glassStyle_, "window.glass.style",
                    readEnum<design::GlassStyle>(store_, "window.glass.style", design::glassStyleFromString),
                    design::GlassStyle::Frosted);
    changed |= assign(liquidTabs_, store_.boolOr("tabs.liquid", false));
    changed |= assign(bounces_, Retired::off("pages.bounce", store_));
    changed |= take(glyph_, "glyph", readEnum<design::Glyph>(store_, "glyph", design::glyphFromString), design::Glyph::Icons);
    changed |= assign(tabClickAddressOnly_, Retired::off("tabs.clickAddressOnly", store_));
    changed |= assign(tabClickKeepsName_, store_.boolOr("tabs.clickKeepsName", false));
    changed |= assign(tabClickRenames_, store_.boolOr("tabs.clickRenames", false));
    changed |= assign(instantMotion_, store_.boolOr("motion.instant", false));
    changed |= assign(showsTabShortcuts_, store_.boolOr("tabs.shortcuts", false));
    changed |= assign(spacesOnCommand_, store_.boolOr("spaces.commandNumbers", false));
    changed |= assign(bookmarksBar_, store_.boolOr("bookmarks.bar", false));
    changed |= assign(bookmarksInSidebar_, store_.boolOr("bookmarks.side", false));
    changed |= assign(bookmarksIconsOnly_, store_.boolOr("bookmarks.iconsOnly", false));
    changed |= assign(bookmarksNewTabOnly_, store_.boolOr("bookmarks.newTabOnly", false));
    changed |= assign(tabsGive_, Retired::off("tabs.give", store_));
    changed |= assign(hidesExtensionsDoor_, store_.boolOr("foot.extensions.hidden", false));
    changed |= assign(pinPreviews_, Retired::on("pins.preview", store_));
    changed |= assign(readsTwins_, Retired::off("reader.twins", store_));
    changed |= assign(readerFollowsLook_, Retired::on("reader.follows", store_));
    changed |= assign(translateTarget_, store_.getString("translate.target").value_or(""));
    {
        auto ta = store_.getStringArray("translate.always").value_or(std::vector<std::string>{});
        std::sort(ta.begin(), ta.end());
        ta.erase(std::unique(ta.begin(), ta.end()), ta.end());
        changed |= assign(translateAlways_, std::move(ta));
    }
    changed |= assign(developerLocal_, store_.boolOr("developer.local", !Store::testing()));
    changed |= assign(alwaysShowsDownloads_, store_.boolOr("downloads.button", false));
    changed |= assign(screenshotsInDownloads_, store_.boolOr("downloads.screenshots", false));
    changed |= assign(installsUpdates_, store_.getBool("update.install").value_or(store_.boolOr("updates.auto", true)));
    changed |= assign(showsUpdateReady_, store_.contains("update.notice") ? Retired::on("update.notice", store_)
                                                                         : Retired::on("updates.notice", store_));
    changed |= assign(updateHiddenBuild_, store_.getInt("update.notice.hidden").value_or(store_.intOr("updates.hiddenBuild", 0)));
    changed |= take(fastPages_, "pages.120.mode",
                    readEnum<design::FastPages>(store_, "pages.120.mode", design::fastPagesFromString),
                    store_.boolOr("pages.120", false) ? design::FastPages::Always : design::FastPages::Never);

    if (changed) {
        notifyObservers();
    }
    return changed;
}

double Preferences::columnWidth() const noexcept {
    if (iconColumn()) return design::Metrics::iconColumn;
    if (narrowsToIcons_) return std::max<double>(design::Metrics::narrowLine, sideWidth_);
    return sideWidth_;
}

// --- Setters ---
#define SEARCH_SET_BOOL(Method, Member, Key) \
    void Preferences::Method(bool v) { if (assign(Member, v)) { store_.setBool(Key, v); notifyObservers(); } }
#define SEARCH_SET_STR(Method, Member, Key) \
    void Preferences::Method(std::string v) { if (assign(Member, std::move(v))) { store_.setString(Key, Member); notifyObservers(); } }
#define SEARCH_SET_ENUM(Method, Type, Member, Key) \
    void Preferences::Method(Type v) { if (assign(Member, v)) { store_.setString(Key, std::string(toString(v))); notifyObservers(); } }

SEARCH_SET_ENUM(setLook, design::Look, look_, "look")
void Preferences::setHomeTheme(std::string v) {
    const auto norm = normalizeHomeTheme(v);
    if (!norm.has_value()) {
        return;
    }
    if (assign(homeTheme_, *norm)) {
        store_.setString("home.theme", homeTheme_);
        notifyObservers();
    }
}
SEARCH_SET_STR(setHomeTuning, homeTuning_, "home.tuning")
void Preferences::setHomeThemeImage(std::optional<std::string> v) {
    if (assign(homeThemeImage_, std::move(v))) {
        if (homeThemeImage_) store_.setString("home.theme.image", *homeThemeImage_);
        else store_.remove("home.theme.image");
        notifyObservers();
    }
}
SEARCH_SET_BOOL(setGlass, glass_, "window.glass")
void Preferences::setGlassGrain(double v) {
    v = std::clamp(v, 0.0, 1.0);
    if (assign(glassGrain_, v)) { store_.setDouble("window.glass.grain", v); notifyObservers(); }
}
void Preferences::setGlassClear(double v) {
    v = std::clamp(v, 0.0, 1.0);
    if (assign(glassClear_, v)) { store_.setDouble("window.glass.clear", v); notifyObservers(); }
}
SEARCH_SET_ENUM(setGlassStyle, design::GlassStyle, glassStyle_, "window.glass.style")
SEARCH_SET_BOOL(setLiquidTabs, liquidTabs_, "tabs.liquid")
SEARCH_SET_BOOL(setInstantMotion, instantMotion_, "motion.instant")
SEARCH_SET_BOOL(setLightMotion, lightMotion_, "motion.light")
SEARCH_SET_BOOL(setAnimatesDownloads, animatesDownloads_, "motion.downloads")
SEARCH_SET_BOOL(setCards, cards_, "layout.cards")
SEARCH_SET_BOOL(setCardsInFullScreen, cardsInFullScreen_, "layout.cardsFullScreen")
SEARCH_SET_BOOL(setScrollbarsFade, scrollbarsFade_, "scrollbars.fade")
SEARCH_SET_BOOL(setEscapeTwice, escapeTwice_, "fullscreen.escapeTwice")
SEARCH_SET_BOOL(setKeepsWindow, keepsWindow_, "fullscreen.keepsWindow")
void Preferences::setPageZoom(double v) {
    v = std::clamp(v, 0.5, 3.0);
    if (assign(pageZoom_, v)) { store_.setDouble("pageZoom", v); notifyObservers(); }
}

SEARCH_SET_BOOL(setSidebar, sidebar_, "sidebar")
SEARCH_SET_ENUM(setSidePosition, design::SidebarPosition, sidePosition_, "sidebar.position")
void Preferences::setSideWidth(double v) {
    v = std::clamp(v, static_cast<double>(design::Metrics::sideMin), static_cast<double>(design::Metrics::sideMax));
    if (assign(sideWidth_, v)) { store_.setDouble("sidebar.width", v); notifyObservers(); }
}
SEARCH_SET_BOOL(setSideHides, sideHides_, "sidebar.hides")
SEARCH_SET_BOOL(setSlidesColumn, slidesColumn_, "sidebar.slides")
SEARCH_SET_BOOL(setRoomyTabs, roomyTabs_, "sidebar.roomy")
SEARCH_SET_BOOL(setDoorsUp, doorsUp_, "sidebar.doorsUp")
SEARCH_SET_BOOL(setFoldButton, foldButton_, "sidebar.foldButton")
SEARCH_SET_BOOL(setSideIcons, sideIcons_, "sidebar.icons")
SEARCH_SET_BOOL(setFoldsToIcons, foldsToIcons_, "sidebar.foldIcons")
SEARCH_SET_BOOL(setNarrowed, narrowed_, "sidebar.narrowed")
void Preferences::setSidePanelWidth(double v) {
    v = std::clamp(v, static_cast<double>(design::Metrics::sidePanelMin), static_cast<double>(design::Metrics::sidePanelMax));
    if (assign(sidePanelWidth_, v)) { store_.setDouble("sidepanel.width", v); notifyObservers(); }
}
SEARCH_SET_BOOL(setNavigationLeft, navigationLeft_, "toolbar.left")
SEARCH_SET_BOOL(setCompactStrip, compactStrip_, "tabs.compact")
SEARCH_SET_ENUM(setGlyph, design::Glyph, glyph_, "glyph")
SEARCH_SET_BOOL(setSleepsTabs, sleepsTabs_, "tabs.sleep")
SEARCH_SET_BOOL(setDimsSleepingTabs, dimsSleepingTabs_, "tabs.sleep.dim")
SEARCH_SET_ENUM(setSleepPace, models::SleepPace, sleepPace_, "tabs.sleep.pace")
void Preferences::setTabLife(design::TabLife v) {
    if (assign(tabLife_, v)) { store_.setInt("tabs.close.after", static_cast<int>(v)); notifyObservers(); }
}
SEARCH_SET_BOOL(setLazyTabs, lazyTabs_, "tabs.lazy")
SEARCH_SET_BOOL(setKeepWindowAfterLast, keepWindowAfterLast_, "tabs.keepWindow")
SEARCH_SET_BOOL(setCloseGoesBack, closeGoesBack_, "tabs.closeGoesBack")
SEARCH_SET_BOOL(setSwipeBackCloses, swipeBackCloses_, "tabs.swipeBackCloses")
SEARCH_SET_BOOL(setHomeTiles, homeTiles_, "home.tiles")
SEARCH_SET_BOOL(setSwitcherBehindFirst, switcherBehindFirst_, "tabs.switcherBehindFirst")
SEARCH_SET_BOOL(setSwitcherLeavesOutPins, switcherLeavesOutPins_, "tabs.switcherLeavesOutPins")
SEARCH_SET_BOOL(setMirrorsTabs, mirrorsTabs_, "tabs.mirror")
SEARCH_SET_ENUM(setNewTabPlace, design::NewTabPlace, newTabPlace_, "tabs.newPlace")
SEARCH_SET_BOOL(setStartsFresh, startsFresh_, "start.fresh")
SEARCH_SET_BOOL(setConfirmsQuit, confirmsQuit_, "quit.confirm")
SEARCH_SET_BOOL(setShowsTabShortcuts, showsTabShortcuts_, "tabs.shortcuts")
SEARCH_SET_BOOL(setHighContrastText, highContrastText_, "tabs.highContrast")
SEARCH_SET_BOOL(setShowsAddress, showsAddress_, "tabs.address")
SEARCH_SET_BOOL(setTabClickKeepsName, tabClickKeepsName_, "tabs.clickKeepsName")
SEARCH_SET_BOOL(setTabClickRenames, tabClickRenames_, "tabs.clickRenames")
SEARCH_SET_BOOL(setShowsLoadingLine, showsLoadingLine_, "fold.loadingLine")
SEARCH_SET_BOOL(setSplitControls, splitControls_, "split.controls")

SEARCH_SET_BOOL(setAddressLine, addressLine_, "address.shown")
SEARCH_SET_ENUM(setAddressWidth, design::AddressWidth, addressWidth_, "address.width")
SEARCH_SET_ENUM(setAddressPlace, design::AddressPlace, addressPlace_, "address.place")
SEARCH_SET_ENUM(setEngine, models::Engine, engine_, "search.engine")
SEARCH_SET_STR(setCustomEngine, customEngine_, "search.custom")
SEARCH_SET_STR(setCustomSuggest, customSuggest_, "search.customSuggest")
void Preferences::setShiftEngine(std::optional<models::Engine> v) {
    if (assign(shiftEngine_, v)) {
        if (shiftEngine_) store_.setString("search.shift", std::string(models::toString(*shiftEngine_)));
        else store_.remove("search.shift");
        notifyObservers();
    }
}
SEARCH_SET_STR(setShiftCustom, shiftCustom_, "search.shiftCustom")
void Preferences::setKeywords(std::vector<models::Keyword> v) {
    if (assign(keywords_, std::move(v))) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& kw : keywords_) {
            arr.push_back({{"id", kw.id}, {"keyword", kw.keyword}, {"template", kw.templateUrl}});
        }
        store_.setRaw("search.keywords", std::move(arr));
        notifyObservers();
    }
}
SEARCH_SET_BOOL(setEngineSuggests, engineSuggests_, "search.suggest")
SEARCH_SET_BOOL(setFloatingNewTab, floatingNewTab_, "newtab.floating")
SEARCH_SET_BOOL(setFieldOnWindow, fieldOnWindow_, "field.window")
SEARCH_SET_BOOL(setArcTabPopup, arcTabPopup_, "newtab.arc")
SEARCH_SET_BOOL(setReturnTakesTop, returnTakesTop_, "field.top")

SEARCH_SET_BOOL(setUsesSpaces, usesSpaces_, "spaces")
SEARCH_SET_BOOL(setSpaceButtons, spaceButtons_, "spaces.buttons")
SEARCH_SET_BOOL(setSpacesOnCommand, spacesOnCommand_, "spaces.commandNumbers")
SEARCH_SET_BOOL(setSendsLinksToSpaces, sendsLinksToSpaces_, "spaces.links")
void Preferences::setSpaceRoutes(std::vector<models::SpaceRoute> v) {
    if (assign(spaceRoutes_, std::move(v))) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& r : spaceRoutes_) {
            arr.push_back({{"site", r.site}, {"space", r.spaceId}});
        }
        store_.setRaw("spaces.links.rules", std::move(arr));
        notifyObservers();
    }
}
void Preferences::setSpaceForOtherLinks(std::optional<std::string> v) {
    if (assign(spaceForOtherLinks_, std::move(v))) {
        if (spaceForOtherLinks_) store_.setString("spaces.links.other", *spaceForOtherLinks_);
        else store_.remove("spaces.links.other");
        notifyObservers();
    }
}
SEARCH_SET_BOOL(setProfilesInOneWindow, profilesInOneWindow_, "profiles.oneWindow")
SEARCH_SET_BOOL(setListsPins, listsPins_, "pins.list")
SEARCH_SET_BOOL(setPinFolderPeek, pinFolderPeek_, "pins.folderPeek")
SEARCH_SET_BOOL(setPinsGoHome, pinsGoHome_, "pins.home")
SEARCH_SET_BOOL(setPinsPeek, pinsPeek_, "pins.peek")
SEARCH_SET_BOOL(setPinCommandOpensTab, pinCommandOpensTab_, "pins.commandNewTab")
SEARCH_SET_BOOL(setPinLinksOpenTabs, pinLinksOpenTabs_, "pins.linksNewTab")

SEARCH_SET_BOOL(setPeeksLinks, peeksLinks_, "links.peek")
SEARCH_SET_ENUM(setPeekClick, design::PeekClick, peekClick_, "links.peekClick")
SEARCH_SET_BOOL(setPeekStays, peekStays_, "links.peek.stays")
SEARCH_SET_BOOL(setOptionClickSplits, optionClickSplits_, "links.optionSplit")
SEARCH_SET_BOOL(setLittleLinks, littleLinks_, "links.little")
SEARCH_SET_BOOL(setLinksFindTabs, linksFindTabs_, "links.little.tabs")
SEARCH_SET_BOOL(setAsksSpaceForLinks, asksSpaceForLinks_, "links.ask")
SEARCH_SET_BOOL(setShowsLinks, showsLinks_, "links.show")
SEARCH_SET_BOOL(setBackspaceGoesBack, backspaceGoesBack_, "keys.backspaceBack")
SEARCH_SET_ENUM(setWebmail, design::Webmail, webmail_, "mail.webmail")
SEARCH_SET_BOOL(setHidesBack, hidesBack_, "helm.back.hidden")
SEARCH_SET_BOOL(setHidesForward, hidesForward_, "helm.forward.hidden")
SEARCH_SET_BOOL(setHidesReload, hidesReload_, "helm.reload.hidden")
SEARCH_SET_BOOL(setHidesBookmarksDoor, hidesBookmarksDoor_, "foot.bookmarks.hidden")
SEARCH_SET_BOOL(setHidesProfileDoor, hidesProfileDoor_, "foot.profile.hidden")
SEARCH_SET_BOOL(setHidesExtensionsDoor, hidesExtensionsDoor_, "foot.extensions.hidden")
void Preferences::setLinkChoices(std::vector<models::LinkChoice> v) {
    if (assign(linkChoices_, std::move(v))) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& c : linkChoices_) {
            arr.push_back({{"site", c.site}, {"space", c.spaceId}});
        }
        store_.setRaw("links.ask.last", std::move(arr));
        notifyObservers();
    }
}
SEARCH_SET_STR(setTranslateTarget, translateTarget_, "translate.target")
void Preferences::setTranslateAlways(std::vector<std::string> v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    if (assign(translateAlways_, std::move(v))) {
        store_.setStringArray("translate.always", translateAlways_);
        notifyObservers();
    }
}
SEARCH_SET_BOOL(setPasskeys, passkeys_, "passkeys")
SEARCH_SET_BOOL(setDeveloperLocal, developerLocal_, "developer.local")
SEARCH_SET_BOOL(setBookmarksBar, bookmarksBar_, "bookmarks.bar")
SEARCH_SET_BOOL(setBookmarksInSidebar, bookmarksInSidebar_, "bookmarks.side")
SEARCH_SET_BOOL(setBookmarksNewTabOnly, bookmarksNewTabOnly_, "bookmarks.newTabOnly")
SEARCH_SET_BOOL(setBookmarksIconsOnly, bookmarksIconsOnly_, "bookmarks.iconsOnly")

SEARCH_SET_BOOL(setShielded, shielded_, "shield")
SEARCH_SET_BOOL(setKeepsSignIns, keepsSignIns_, "sites.keep")
SEARCH_SET_BOOL(setSendsPrivacySignal, sendsPrivacySignal_, "privacy.gpc")
SEARCH_SET_BOOL(setTriesHTTPSFirst, triesHTTPSFirst_, "privacy.httpsFirst")
SEARCH_SET_BOOL(setRemovesClickIDs, removesClickIDs_, "privacy.clickIDs")
void Preferences::setPopupSites(std::vector<std::string> v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    if (assign(popupSites_, std::move(v))) {
        store_.setStringArray("privacy.popupSites", popupSites_);
        notifyObservers();
    }
}
SEARCH_SET_BOOL(setSiteNotifications, siteNotifications_, "notifications.ask")
SEARCH_SET_BOOL(setDarkensPages, darkensPages_, "pages.dusk")
SEARCH_SET_BOOL(setCopiesCapturesOnly, copiesCapturesOnly_, "pages.capture.copyOnly")
SEARCH_SET_BOOL(setHidingShapes, hidingShapes_, "hiding.shapes")
SEARCH_SET_BOOL(setAutoScroll, autoScroll_, "autoscroll")
SEARCH_SET_BOOL(setWheelGlides, wheelGlides_, "wheel.smooth")
SEARCH_SET_ENUM(setFastPages, design::FastPages, fastPages_, "pages.120.mode")
void Preferences::setAwakeSites(std::vector<std::string> v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    if (assign(awakeSites_, std::move(v))) {
        store_.setStringArray("tabs.awakeSites", awakeSites_);
        notifyObservers();
    }
}

SEARCH_SET_BOOL(setSavesPasswords, savesPasswords_, "passwords.save")
SEARCH_SET_BOOL(setFillsPasswords, fillsPasswords_, "passwords.fill")
SEARCH_SET_BOOL(setAsksBeforeFilling, asksBeforeFilling_, "passwords.fill.prove")
SEARCH_SET_BOOL(setFillsContacts, fillsContacts_, "contacts.fill")
SEARCH_SET_STR(setDownloads, downloads_, "downloads")
SEARCH_SET_BOOL(setAsksWhereToSave, asksWhereToSave_, "downloads.ask")
SEARCH_SET_BOOL(setAlwaysShowsDownloads, alwaysShowsDownloads_, "downloads.button")
SEARCH_SET_BOOL(setScreenshotsInDownloads, screenshotsInDownloads_, "downloads.screenshots")
SEARCH_SET_ENUM(setDownloadsOpening, design::DownloadsOpening, downloadsOpening_, "downloads.open")
SEARCH_SET_BOOL(setWaitsForPlay, waitsForPlay_, "media.click")
SEARCH_SET_BOOL(setFloatFlicks, floatFlicks_, "float.flicks")
SEARCH_SET_BOOL(setFloatsAway, floatsAway_, "float.away")
SEARCH_SET_BOOL(setFloatsOnLeave, floatsOnLeave_, "float.leave")
SEARCH_SET_ENUM(setFloatStyle, design::FloatStyle, floatStyle_, "float.style")
SEARCH_SET_STR(setPanelSite, panelSite_, "panel.site")
void Preferences::setSyncFolder(std::optional<std::string> v) {
    if (assign(syncFolder_, std::move(v))) {
        if (syncFolder_) store_.setString("sync.folder", *syncFolder_);
        else store_.remove("sync.folder");
        notifyObservers();
    }
}
SEARCH_SET_BOOL(setLauncher, launcher_, "launcher.on")
SEARCH_SET_BOOL(setLauncherLittle, launcherLittle_, "launcher.little")
void Preferences::setLauncherKey(std::optional<models::LauncherKey> v) {
    if (assign(launcherKey_, v)) {
        if (launcherKey_) {
            store_.setRaw("launcher.key", {{"modifiers", launcherKey_->modifiers}, {"vkCode", launcherKey_->vkCode}});
        } else {
            store_.remove("launcher.key");
        }
        notifyObservers();
    }
}
SEARCH_SET_BOOL(setWelcomed, welcomed_, "welcomed")
SEARCH_SET_BOOL(setInstallsUpdates, installsUpdates_, "update.install")
void Preferences::setUpdateHiddenBuild(int v) {
    if (assign(updateHiddenBuild_, v)) { store_.setInt("update.notice.hidden", v); notifyObservers(); }
}

std::string Preferences::actualSizeTitle() const {
    const int pct = static_cast<int>(std::lround(pageZoom_ * 100.0));
    return pct == 100 ? "Actual Size" : ("Actual Size (" + std::to_string(pct) + "%)");
}

const std::vector<double>& Preferences::zoomStops() {
    static const std::vector<double> stops = []() {
        std::vector<double> out;
        for (int p = 50; p <= 300; p += 5) out.push_back(static_cast<double>(p) / 100.0);
        return out;
    }();
    return stops;
}

std::optional<double> Preferences::tabLifeSeconds() const noexcept {
    switch (tabLife_) {
    case design::TabLife::Never: return std::nullopt;
    case design::TabLife::HalfDay: return 12.0 * 3600.0;
    case design::TabLife::Day: return 24.0 * 3600.0;
    case design::TabLife::Week: return 7.0 * 24.0 * 3600.0;
    case design::TabLife::Month: return 30.0 * 24.0 * 3600.0;
    }
    return std::nullopt;
}

#define SEARCH_SET_RUNTIME(Method, Member) \
    void Preferences::Method(bool v) { if (assign(Member, v)) notifyObservers(); }

SEARCH_SET_RUNTIME(setUsesTabGroups, usesTabGroups_)
SEARCH_SET_RUNTIME(setPinNumberGoesBack, pinNumberGoesBack_)
SEARCH_SET_RUNTIME(setSharesPins, sharesPins_)
SEARCH_SET_RUNTIME(setSwitcherKeys, switcherKeys_)
SEARCH_SET_RUNTIME(setKeepsSitesAwake, keepsSitesAwake_)
SEARCH_SET_RUNTIME(setSplitView, splitView_)
SEARCH_SET_RUNTIME(setSearchesSites, searchesSites_)
SEARCH_SET_RUNTIME(setSitesInPanel, sitesInPanel_)
SEARCH_SET_RUNTIME(setShowsReading, showsReading_)
SEARCH_SET_RUNTIME(setShowsPinCounts, showsPinCounts_)
SEARCH_SET_RUNTIME(setTabClickAddressOnly, tabClickAddressOnly_)
SEARCH_SET_RUNTIME(setNarrowsToIcons, narrowsToIcons_)
SEARCH_SET_RUNTIME(setShowsPlayer, showsPlayer_)
SEARCH_SET_RUNTIME(setNewTabAfterLast, newTabAfterLast_)
SEARCH_SET_RUNTIME(setTabsGive, tabsGive_)
SEARCH_SET_RUNTIME(setUndoReopensTab, undoReopensTab_)
SEARCH_SET_RUNTIME(setHomeGrid, homeGrid_)
SEARCH_SET_RUNTIME(setFrontLinksBeside, frontLinksBeside_)
SEARCH_SET_RUNTIME(setPinFolders, pinFolders_)
SEARCH_SET_RUNTIME(setPinPreviews, pinPreviews_)

#undef SEARCH_SET_RUNTIME
#undef SEARCH_SET_BOOL
#undef SEARCH_SET_STR
#undef SEARCH_SET_ENUM

} // namespace search::core
