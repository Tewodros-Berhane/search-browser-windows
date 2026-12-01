#pragma once

#include "core/DesignTokens.hpp"
#include "core/FileWatcher.hpp"
#include "core/Models.hpp"
#include "core/PrefsStore.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace search::core {

/// Typed reactive preferences model with non-destructive reads and live external reload (Prefs.swift parity).
class Preferences {
public:
    using Observer = std::function<void()>;

    Preferences(PrefsStore& store, std::filesystem::path folder);
    ~Preferences();

    PrefsStore& store() noexcept { return store_; }
    const PrefsStore& store() const noexcept { return store_; }
    const std::filesystem::path& folder() const noexcept { return folder_; }

    Preferences(const Preferences&) = delete;
    Preferences& operator=(const Preferences&) = delete;

    uint64_t addObserver(Observer cb);
    void removeObserver(uint64_t token);

    /// Starts watching `store_.path()` for external changes and invokes `reread()` automatically.
    /// Optional `dispatch` lets a UI thread marshal `reread()` safely onto the window message loop.
    bool followFile(std::function<void(std::function<void()>)> dispatch = nullptr);
    void stopFollowing();

    /// Reloads live appearance/layout/tab preferences from disk without clobbering unknown/invalid values.
    /// Returns true if any tracked property changed.
    bool reread();

    // --- Window / Look / Motion ---
    design::Look look() const noexcept { return look_; }
    void setLook(design::Look v);

    std::string homeTheme() const { return homeTheme_; }
    void setHomeTheme(std::string v);

    std::string homeTuning() const { return homeTuning_; }
    void setHomeTuning(std::string v);

    std::optional<std::string> homeThemeImage() const { return homeThemeImage_; }
    void setHomeThemeImage(std::optional<std::string> v);

    bool glass() const noexcept { return glass_; }
    void setGlass(bool v);

    double glassGrain() const noexcept { return glassGrain_; }
    void setGlassGrain(double v);

    double glassClear() const noexcept { return glassClear_; }
    void setGlassClear(double v);

    design::GlassStyle glassStyle() const noexcept { return glassStyle_; }
    void setGlassStyle(design::GlassStyle v);

    bool liquidTabs() const noexcept { return liquidTabs_; }
    void setLiquidTabs(bool v);

    bool instantMotion() const noexcept { return instantMotion_; }
    void setInstantMotion(bool v);

    bool lightMotion() const noexcept { return lightMotion_; }
    void setLightMotion(bool v);

    bool animatesDownloads() const noexcept { return animatesDownloads_; }
    void setAnimatesDownloads(bool v);

    bool cards() const noexcept { return cards_; }
    void setCards(bool v);

    bool cardsInFullScreen() const noexcept { return cardsInFullScreen_; }
    void setCardsInFullScreen(bool v);

    bool scrollbarsFade() const noexcept { return scrollbarsFade_; }
    void setScrollbarsFade(bool v);

    bool escapeTwice() const noexcept { return escapeTwice_; }
    void setEscapeTwice(bool v);

    bool keepsWindow() const noexcept { return keepsWindow_; }
    void setKeepsWindow(bool v);

    double pageZoom() const noexcept { return pageZoom_; }
    void setPageZoom(double v);
    std::string actualSizeTitle() const;
    static const std::vector<double>& zoomStops();

    // --- Sidebar & Tabs ---
    bool sidebar() const noexcept { return sidebar_; }
    void setSidebar(bool v);

    design::SidebarPosition sidePosition() const noexcept { return sidePosition_; }
    void setSidePosition(design::SidebarPosition v);

    double sideWidth() const noexcept { return sideWidth_; }
    void setSideWidth(double v);

    bool sideHides() const noexcept { return sideHides_; }
    void setSideHides(bool v);

    bool slidesColumn() const noexcept { return slidesColumn_; }
    void setSlidesColumn(bool v);

    bool roomyTabs() const noexcept { return roomyTabs_; }
    void setRoomyTabs(bool v);

    bool doorsUp() const noexcept { return doorsUp_; }
    void setDoorsUp(bool v);

    bool foldButton() const noexcept { return foldButton_; }
    void setFoldButton(bool v);

    bool sideIcons() const noexcept { return sideIcons_; }
    void setSideIcons(bool v);

    bool foldsToIcons() const noexcept { return foldsToIcons_; }
    void setFoldsToIcons(bool v);

    bool narrowsToIcons() const noexcept { return narrowsToIcons_; }
    bool narrowed() const noexcept { return narrowed_; }
    void setNarrowed(bool v);

    bool showsPlayer() const noexcept { return showsPlayer_; }

    double sidePanelWidth() const noexcept { return sidePanelWidth_; }
    void setSidePanelWidth(double v);

    bool navigationLeft() const noexcept { return navigationLeft_; }
    void setNavigationLeft(bool v);

    bool compactStrip() const noexcept { return compactStrip_; }
    void setCompactStrip(bool v);

    design::Glyph glyph() const noexcept { return glyph_; }
    void setGlyph(design::Glyph v);

    bool sleepsTabs() const noexcept { return sleepsTabs_; }
    void setSleepsTabs(bool v);

    bool dimsSleepingTabs() const noexcept { return dimsSleepingTabs_; }
    void setDimsSleepingTabs(bool v);

    models::SleepPace sleepPace() const noexcept { return sleepPace_; }
    void setSleepPace(models::SleepPace v);

    design::TabLife tabLife() const noexcept { return tabLife_; }
    void setTabLife(design::TabLife v);

    bool lazyTabs() const noexcept { return lazyTabs_; }
    void setLazyTabs(bool v);

    bool newTabAfterLast() const noexcept { return newTabAfterLast_; }
    bool keepWindowAfterLast() const noexcept { return keepWindowAfterLast_; }
    void setKeepWindowAfterLast(bool v);

    bool tabsGive() const noexcept { return tabsGive_; }

    bool closeGoesBack() const noexcept { return closeGoesBack_; }
    void setCloseGoesBack(bool v);

    bool undoReopensTab() const noexcept { return undoReopensTab_; }
    bool homeGrid() const noexcept { return homeGrid_; }

    bool homeTiles() const noexcept { return homeTiles_; }
    void setHomeTiles(bool v);

    bool switcherBehindFirst() const noexcept { return switcherBehindFirst_; }
    void setSwitcherBehindFirst(bool v);

    bool switcherLeavesOutPins() const noexcept { return switcherLeavesOutPins_; }
    void setSwitcherLeavesOutPins(bool v);

    bool frontLinksBeside() const noexcept { return frontLinksBeside_; }
    bool swipeBackCloses() const noexcept { return swipeBackCloses_; }
    void setSwipeBackCloses(bool v);

    bool mirrorsTabs() const noexcept { return mirrorsTabs_; }
    void setMirrorsTabs(bool v);

    design::NewTabPlace newTabPlace() const noexcept { return newTabPlace_; }
    void setNewTabPlace(design::NewTabPlace v);

    bool startsFresh() const noexcept { return startsFresh_; }
    void setStartsFresh(bool v);

    bool confirmsQuit() const noexcept { return confirmsQuit_; }
    void setConfirmsQuit(bool v);

    bool showsTabShortcuts() const noexcept { return showsTabShortcuts_; }
    void setShowsTabShortcuts(bool v);

    bool showsReading() const noexcept { return showsReading_; }
    void setShowsReading(bool v);
    bool showsPinCounts() const noexcept { return showsPinCounts_; }
    void setShowsPinCounts(bool v);

    bool highContrastText() const noexcept { return highContrastText_; }
    void setHighContrastText(bool v);

    bool showsAddress() const noexcept { return showsAddress_; }
    void setShowsAddress(bool v);

    bool tabClickAddressOnly() const noexcept { return tabClickAddressOnly_; }
    void setTabClickAddressOnly(bool v);

    bool tabClickKeepsName() const noexcept { return tabClickKeepsName_; }
    void setTabClickKeepsName(bool v);

    bool tabClickRenames() const noexcept { return tabClickRenames_; }
    void setTabClickRenames(bool v);

    bool showsLoadingLine() const noexcept { return showsLoadingLine_; }
    void setShowsLoadingLine(bool v);

    bool splitControls() const noexcept { return splitControls_; }
    void setSplitControls(bool v);

    // --- Computed Layout Helpers (Prefs.swift parity) ---
    bool narrowStrip() const noexcept { return sidebar_ && !sideIcons_ && narrowsToIcons_ && narrowed_; }
    bool iconColumn() const noexcept { return (sidebar_ && sideIcons_) || narrowStrip(); }
    double columnWidth() const noexcept;
    double sideRow() const noexcept { return iconColumn() ? design::Metrics::iconTile : (roomyTabs_ ? 36.0 : 28.0); }
    double sideTitle() const noexcept { return roomyTabs_ ? 14.0 : 12.5; }
    bool toolbar() const noexcept { return addressLine_ && sidebar_ && addressPlace_ == design::AddressPlace::Page; }
    bool shrinks() const noexcept { return sidebar_ && foldsToIcons_ && !sideHides_; }
    bool showsPinRows() const noexcept { return listsPins_ && sidebar_; }
    bool showsPinFolders() const noexcept { return pinFolders_ && showsPinRows(); }
    bool showsSharedPins() const noexcept { return sharesPins_ && usesSpaces_; }
    bool footPuzzle() const noexcept { return !hidesExtensionsDoor_ && !toolbar(); }
    bool showsProfileDoor(bool severalProfiles) const noexcept { return severalProfiles && sidebar_; }
    std::optional<double> tabLifeSeconds() const noexcept;

    // --- Command-only Runtime Flags (`Prefs.swift`, never persisted to disk) ---
    bool usesTabGroups() const noexcept { return usesTabGroups_; }
    void setUsesTabGroups(bool v);
    bool pinNumberGoesBack() const noexcept { return pinNumberGoesBack_; }
    void setPinNumberGoesBack(bool v);
    bool sharesPins() const noexcept { return sharesPins_; }
    void setSharesPins(bool v);
    bool switcherKeys() const noexcept { return switcherKeys_; }
    void setSwitcherKeys(bool v);
    bool keepsSitesAwake() const noexcept { return keepsSitesAwake_; }
    void setKeepsSitesAwake(bool v);
    bool splitView() const noexcept { return splitView_; }
    void setSplitView(bool v);
    bool searchesSites() const noexcept { return searchesSites_; }
    void setSearchesSites(bool v);
    bool sitesInPanel() const noexcept { return sitesInPanel_; }
    void setSitesInPanel(bool v);

    // --- In-memory Test Setters for Retired G5 Flags (`Prefs.swift` parity) ---
    void setNarrowsToIcons(bool v);
    void setShowsPlayer(bool v);
    void setNewTabAfterLast(bool v);
    void setTabsGive(bool v);
    void setUndoReopensTab(bool v);
    void setHomeGrid(bool v);
    void setFrontLinksBeside(bool v);
    void setPinFolders(bool v);
    void setPinPreviews(bool v);
    bool showsSpaceButtons() const noexcept { return spaceButtons_ && usesSpaces_; }
    bool sideBookmarks() const noexcept { return sidebar_ && bookmarksBar_ && bookmarksInSidebar_; }
    int helmDoors() const noexcept { return (!hidesBack_ ? 1 : 0) + (!hidesForward_ ? 1 : 0) + (!hidesReload_ ? 1 : 0); }
    int rowHelmDoors() const noexcept { return toolbar() ? 0 : helmDoors(); }

    // --- Omnibox & Search ---
    bool addressLine() const noexcept { return addressLine_; }
    void setAddressLine(bool v);

    design::AddressWidth addressWidth() const noexcept { return addressWidth_; }
    void setAddressWidth(design::AddressWidth v);

    design::AddressPlace addressPlace() const noexcept { return addressPlace_; }
    void setAddressPlace(design::AddressPlace v);

    models::Engine engine() const noexcept { return engine_; }
    void setEngine(models::Engine v);

    std::string customEngine() const { return customEngine_; }
    void setCustomEngine(std::string v);

    std::string customSuggest() const { return customSuggest_; }
    void setCustomSuggest(std::string v);

    std::optional<models::Engine> shiftEngine() const noexcept { return shiftEngine_; }
    void setShiftEngine(std::optional<models::Engine> v);

    std::string shiftCustom() const { return shiftCustom_; }
    void setShiftCustom(std::string v);

    std::vector<models::Keyword> keywords() const { return keywords_; }
    void setKeywords(std::vector<models::Keyword> v);

    bool engineSuggests() const noexcept { return engineSuggests_; }
    void setEngineSuggests(bool v);

    bool commandBar() const noexcept { return commandBar_; }
    bool floatingNewTab() const noexcept { return floatingNewTab_; }
    void setFloatingNewTab(bool v);

    bool fieldOnWindow() const noexcept { return fieldOnWindow_; }
    void setFieldOnWindow(bool v);

    bool fieldHidesPage() const noexcept { return fieldHidesPage_; }
    bool recentInNewTab() const noexcept { return recentInNewTab_; }

    bool arcTabPopup() const noexcept { return arcTabPopup_; }
    void setArcTabPopup(bool v);

    bool returnTakesTop() const noexcept { return returnTakesTop_; }
    void setReturnTakesTop(bool v);

    // --- Spaces & Pins ---
    bool usesSpaces() const noexcept { return usesSpaces_; }
    void setUsesSpaces(bool v);

    bool spaceButtons() const noexcept { return spaceButtons_; }
    void setSpaceButtons(bool v);

    bool spacesOnCommand() const noexcept { return spacesOnCommand_; }
    void setSpacesOnCommand(bool v);

    bool sendsLinksToSpaces() const noexcept { return sendsLinksToSpaces_; }
    void setSendsLinksToSpaces(bool v);

    std::vector<models::SpaceRoute> spaceRoutes() const { return spaceRoutes_; }
    void setSpaceRoutes(std::vector<models::SpaceRoute> v);

    std::optional<std::string> spaceForOtherLinks() const { return spaceForOtherLinks_; }
    void setSpaceForOtherLinks(std::optional<std::string> v);

    bool profilesInOneWindow() const noexcept { return profilesInOneWindow_; }
    void setProfilesInOneWindow(bool v);

    bool listsPins() const noexcept { return listsPins_; }
    void setListsPins(bool v);

    bool pinFolders() const noexcept { return pinFolders_; }
    bool pinFolderPeek() const noexcept { return pinFolderPeek_; }
    void setPinFolderPeek(bool v);

    bool pinsGoHome() const noexcept { return pinsGoHome_; }
    void setPinsGoHome(bool v);

    bool pinsPeek() const noexcept { return pinsPeek_; }
    void setPinsPeek(bool v);

    bool pinCommandOpensTab() const noexcept { return pinCommandOpensTab_; }
    void setPinCommandOpensTab(bool v);

    bool pinLinksOpenTabs() const noexcept { return pinLinksOpenTabs_; }
    void setPinLinksOpenTabs(bool v);

    // --- Links, Chrome Buttons & Bookmarks ---
    bool peeksLinks() const noexcept { return peeksLinks_; }
    void setPeeksLinks(bool v);

    design::PeekClick peekClick() const noexcept { return peekClick_; }
    void setPeekClick(design::PeekClick v);

    bool peekStays() const noexcept { return peekStays_; }
    void setPeekStays(bool v);

    bool optionClickSplits() const noexcept { return optionClickSplits_; }
    void setOptionClickSplits(bool v);

    bool littleLinks() const noexcept { return littleLinks_; }
    void setLittleLinks(bool v);

    bool linksFindTabs() const noexcept { return linksFindTabs_; }
    void setLinksFindTabs(bool v);

    bool asksSpaceForLinks() const noexcept { return asksSpaceForLinks_; }
    void setAsksSpaceForLinks(bool v);

    bool showsLinks() const noexcept { return showsLinks_; }
    void setShowsLinks(bool v);

    bool holdsHistory() const noexcept { return holdsHistory_; }
    bool backspaceGoesBack() const noexcept { return backspaceGoesBack_; }
    void setBackspaceGoesBack(bool v);

    design::Webmail webmail() const noexcept { return webmail_; }
    void setWebmail(design::Webmail v);

    bool hidesBack() const noexcept { return hidesBack_; }
    void setHidesBack(bool v);
    bool hidesForward() const noexcept { return hidesForward_; }
    void setHidesForward(bool v);
    bool hidesReload() const noexcept { return hidesReload_; }
    void setHidesReload(bool v);
    bool hidesBookmarksDoor() const noexcept { return hidesBookmarksDoor_; }
    void setHidesBookmarksDoor(bool v);
    bool hidesProfileDoor() const noexcept { return hidesProfileDoor_; }
    void setHidesProfileDoor(bool v);
    bool hidesExtensionsDoor() const noexcept { return hidesExtensionsDoor_; }
    void setHidesExtensionsDoor(bool v);

    bool pinPreviews() const noexcept { return pinPreviews_; }
    bool readsTwins() const noexcept { return readsTwins_; }
    bool readerFollowsLook() const noexcept { return readerFollowsLook_; }

    std::vector<models::LinkChoice> linkChoices() const { return linkChoices_; }
    void setLinkChoices(std::vector<models::LinkChoice> v);

    std::string translateTarget() const { return translateTarget_; }
    void setTranslateTarget(std::string v);

    std::vector<std::string> translateAlways() const { return translateAlways_; }
    void setTranslateAlways(std::vector<std::string> v);

    bool passkeys() const noexcept { return passkeys_; }
    void setPasskeys(bool v);

    bool developerLocal() const noexcept { return developerLocal_; }
    void setDeveloperLocal(bool v);

    bool bookmarksBar() const noexcept { return bookmarksBar_; }
    void setBookmarksBar(bool v);
    bool bookmarksInSidebar() const noexcept { return bookmarksInSidebar_; }
    void setBookmarksInSidebar(bool v);
    bool bookmarksNewTabOnly() const noexcept { return bookmarksNewTabOnly_; }
    void setBookmarksNewTabOnly(bool v);
    bool bookmarksIconsOnly() const noexcept { return bookmarksIconsOnly_; }
    void setBookmarksIconsOnly(bool v);

    // --- Privacy, Blocking & Page Mods ---
    bool shielded() const noexcept { return shielded_; }
    void setShielded(bool v);

    bool keepsSignIns() const noexcept { return keepsSignIns_; }
    void setKeepsSignIns(bool v);

    bool sendsPrivacySignal() const noexcept { return sendsPrivacySignal_; }
    void setSendsPrivacySignal(bool v);

    bool triesHTTPSFirst() const noexcept { return triesHTTPSFirst_; }
    void setTriesHTTPSFirst(bool v);

    bool removesClickIDs() const noexcept { return removesClickIDs_; }
    void setRemovesClickIDs(bool v);

    bool popupWindows() const noexcept { return popupWindows_; }

    std::vector<std::string> popupSites() const { return popupSites_; }
    void setPopupSites(std::vector<std::string> v);

    bool siteNotifications() const noexcept { return siteNotifications_; }
    void setSiteNotifications(bool v);

    bool darkensPages() const noexcept { return darkensPages_; }
    void setDarkensPages(bool v);

    bool capturesPages() const noexcept { return capturesPages_; }

    bool copiesCapturesOnly() const noexcept { return copiesCapturesOnly_; }
    void setCopiesCapturesOnly(bool v);

    bool hidingShapes() const noexcept { return hidingShapes_; }
    void setHidingShapes(bool v);

    bool sitesStyles() const noexcept { return sitesStyles_; }

    bool autoScroll() const noexcept { return autoScroll_; }
    void setAutoScroll(bool v);

    bool videoKeys() const noexcept { return videoKeys_; }
    bool meetPiP() const noexcept { return meetPiP_; }

    bool wheelGlides() const noexcept { return wheelGlides_; }
    void setWheelGlides(bool v);

    bool bounces() const noexcept { return bounces_; }

    design::FastPages fastPages() const noexcept { return fastPages_; }
    void setFastPages(design::FastPages v);

    std::vector<std::string> awakeSites() const { return awakeSites_; }
    void setAwakeSites(std::vector<std::string> v);

    // --- Passwords, Downloads, Media, Sync, Launcher & Updates ---
    bool savesPasswords() const noexcept { return savesPasswords_; }
    void setSavesPasswords(bool v);

    bool fillsPasswords() const noexcept { return fillsPasswords_; }
    void setFillsPasswords(bool v);

    bool asksBeforeFilling() const noexcept { return asksBeforeFilling_; }
    void setAsksBeforeFilling(bool v);

    bool fillsContacts() const noexcept { return fillsContacts_; }
    void setFillsContacts(bool v);

    std::string downloads() const { return downloads_; }
    void setDownloads(std::string v);

    bool asksWhereToSave() const noexcept { return asksWhereToSave_; }
    void setAsksWhereToSave(bool v);

    bool alwaysShowsDownloads() const noexcept { return alwaysShowsDownloads_; }
    void setAlwaysShowsDownloads(bool v);

    bool screenshotsInDownloads() const noexcept { return screenshotsInDownloads_; }
    void setScreenshotsInDownloads(bool v);

    design::DownloadsOpening downloadsOpening() const noexcept { return downloadsOpening_; }
    void setDownloadsOpening(design::DownloadsOpening v);

    bool waitsForPlay() const noexcept { return waitsForPlay_; }
    void setWaitsForPlay(bool v);

    bool floatFlicks() const noexcept { return floatFlicks_; }
    void setFloatFlicks(bool v);

    bool floatMinimizes() const noexcept { return floatMinimizes_; }

    bool floatsAway() const noexcept { return floatsAway_; }
    void setFloatsAway(bool v);

    bool floatsOnLeave() const noexcept { return floatsOnLeave_; }
    void setFloatsOnLeave(bool v);

    design::FloatStyle floatStyle() const noexcept { return floatStyle_; }
    void setFloatStyle(design::FloatStyle v);

    std::string panelSite() const { return panelSite_; }
    void setPanelSite(std::string v);

    std::optional<std::string> syncFolder() const { return syncFolder_; }
    void setSyncFolder(std::optional<std::string> v);

    bool launcher() const noexcept { return launcher_; }
    void setLauncher(bool v);

    bool launcherLittle() const noexcept { return launcherLittle_; }
    void setLauncherLittle(bool v);

    std::optional<models::LauncherKey> launcherKey() const noexcept { return launcherKey_; }
    void setLauncherKey(std::optional<models::LauncherKey> v);

    bool welcomed() const noexcept { return welcomed_; }
    void setWelcomed(bool v);

    bool installsUpdates() const noexcept { return installsUpdates_; }
    void setInstallsUpdates(bool v);

    bool showsUpdateReady() const noexcept { return showsUpdateReady_; }

    int updateHiddenBuild() const noexcept { return updateHiddenBuild_; }
    void setUpdateHiddenBuild(int v);

private:
    template <typename T>
    bool take(T& member, std::string_view key, std::optional<T> read, T fallback);

    template <typename T>
    bool assign(T& member, T value);

    void notifyObservers();

    PrefsStore& store_;
    std::filesystem::path folder_;
    FileWatcher watcher_;
    std::mutex observerMutex_;
    std::unordered_map<uint64_t, Observer> observers_;
    uint64_t nextObserverToken_ = 0;

    // Members
    design::Look look_ = design::Look::System;
    std::string homeTheme_ = "off";
    std::string homeTuning_;
    std::optional<std::string> homeThemeImage_;
    bool glass_ = false;
    double glassGrain_ = 0.2;
    double glassClear_ = 0.5;
    design::GlassStyle glassStyle_ = design::GlassStyle::Frosted;
    bool liquidTabs_ = false;
    bool instantMotion_ = false;
    bool lightMotion_ = true;
    bool animatesDownloads_ = false;
    bool cards_ = true;
    bool cardsInFullScreen_ = false;
    bool scrollbarsFade_ = false;
    bool escapeTwice_ = false;
    bool keepsWindow_ = false;
    double pageZoom_ = 1.0;

    bool sidebar_ = true;
    design::SidebarPosition sidePosition_ = design::SidebarPosition::Left;
    double sideWidth_ = design::Metrics::sideDefault;
    bool sideHides_ = false;
    bool slidesColumn_ = false;
    bool roomyTabs_ = false;
    bool doorsUp_ = false;
    bool foldButton_ = false;
    bool sideIcons_ = false;
    bool foldsToIcons_ = false;
    bool narrowsToIcons_ = true;
    bool narrowed_ = false;
    bool showsPlayer_ = true;
    double sidePanelWidth_ = design::Metrics::sidePanelDefault;
    bool navigationLeft_ = false;
    bool compactStrip_ = false;
    design::Glyph glyph_ = design::Glyph::Icons;
    bool sleepsTabs_ = true;
    bool dimsSleepingTabs_ = false;
    models::SleepPace sleepPace_ = models::SleepPace::Normal;
    design::TabLife tabLife_ = design::TabLife::Never;
    bool lazyTabs_ = false;
    bool newTabAfterLast_ = true;
    bool keepWindowAfterLast_ = false;
    bool tabsGive_ = false;
    bool closeGoesBack_ = false;
    bool undoReopensTab_ = true;
    bool homeGrid_ = true;
    bool homeTiles_ = false;
    bool switcherBehindFirst_ = false;
    bool switcherLeavesOutPins_ = false;
    bool frontLinksBeside_ = true;
    bool swipeBackCloses_ = true;
    bool mirrorsTabs_ = false;
    design::NewTabPlace newTabPlace_ = design::NewTabPlace::Next;
    bool startsFresh_ = false;
    bool confirmsQuit_ = false;
    bool showsTabShortcuts_ = false;
    bool showsReading_ = false;
    bool showsPinCounts_ = true;
    bool highContrastText_ = false;
    bool showsAddress_ = true;
    bool tabClickAddressOnly_ = false;
    bool tabClickKeepsName_ = false;
    bool tabClickRenames_ = false;
    bool showsLoadingLine_ = false;
    bool splitControls_ = false;

    bool addressLine_ = false;
    design::AddressWidth addressWidth_ = design::AddressWidth::Small;
    design::AddressPlace addressPlace_ = design::AddressPlace::Side;
    models::Engine engine_ = models::Engine::Google;
    std::string customEngine_;
    std::string customSuggest_;
    std::optional<models::Engine> shiftEngine_;
    std::string shiftCustom_;
    std::vector<models::Keyword> keywords_;
    bool engineSuggests_ = false;
    bool commandBar_ = true;
    bool floatingNewTab_ = false;
    bool fieldOnWindow_ = false;
    bool fieldHidesPage_ = false;
    bool recentInNewTab_ = true;
    bool arcTabPopup_ = false;
    bool returnTakesTop_ = false;

    bool usesSpaces_ = false;
    bool spaceButtons_ = false;
    bool spacesOnCommand_ = false;
    bool sendsLinksToSpaces_ = false;
    std::vector<models::SpaceRoute> spaceRoutes_;
    std::optional<std::string> spaceForOtherLinks_;
    bool profilesInOneWindow_ = false;
    bool listsPins_ = false;
    bool pinFolders_ = true;
    bool pinFolderPeek_ = false;
    bool pinsGoHome_ = true;
    bool pinsPeek_ = true;
    bool pinCommandOpensTab_ = false;
    bool pinLinksOpenTabs_ = false;

    bool peeksLinks_ = true;
    design::PeekClick peekClick_ = design::PeekClick::Shift;
    bool peekStays_ = false;
    bool optionClickSplits_ = false;
    bool littleLinks_ = true;
    bool linksFindTabs_ = false;
    bool asksSpaceForLinks_ = false;
    bool showsLinks_ = true;
    bool holdsHistory_ = true;
    bool backspaceGoesBack_ = false;
    design::Webmail webmail_ = design::Webmail::None;
    bool hidesBack_ = false;
    bool hidesForward_ = false;
    bool hidesReload_ = false;
    bool hidesBookmarksDoor_ = false;
    bool hidesProfileDoor_ = false;
    bool hidesExtensionsDoor_ = false;
    bool pinPreviews_ = true;
    bool readsTwins_ = false;
    bool readerFollowsLook_ = true;
    std::vector<models::LinkChoice> linkChoices_;
    std::string translateTarget_;
    std::vector<std::string> translateAlways_;
    bool passkeys_ = true;
    bool developerLocal_ = true;
    bool bookmarksBar_ = false;
    bool bookmarksInSidebar_ = false;
    bool bookmarksNewTabOnly_ = false;
    bool bookmarksIconsOnly_ = false;

    bool shielded_ = true;
    bool keepsSignIns_ = false;
    bool sendsPrivacySignal_ = true;
    bool triesHTTPSFirst_ = true;
    bool removesClickIDs_ = true;
    bool popupWindows_ = true;
    std::vector<std::string> popupSites_;
    bool siteNotifications_ = true;
    bool darkensPages_ = false;
    bool capturesPages_ = true;
    bool copiesCapturesOnly_ = false;
    bool hidingShapes_ = false;
    bool sitesStyles_ = true;
    bool autoScroll_ = false;
    bool videoKeys_ = true;
    bool meetPiP_ = true;
    bool wheelGlides_ = false;
    bool bounces_ = false;
    design::FastPages fastPages_ = design::FastPages::Never;
    std::vector<std::string> awakeSites_;

    bool savesPasswords_ = true;
    bool fillsPasswords_ = true;
    bool asksBeforeFilling_ = false;
    bool fillsContacts_ = false;
    std::string downloads_;
    bool asksWhereToSave_ = false;
    bool alwaysShowsDownloads_ = false;
    bool screenshotsInDownloads_ = false;
    design::DownloadsOpening downloadsOpening_ = design::DownloadsOpening::Tab;
    bool waitsForPlay_ = false;
    bool floatFlicks_ = true;
    bool floatMinimizes_ = true;
    bool floatsAway_ = false;
    bool floatsOnLeave_ = true;
    design::FloatStyle floatStyle_ = design::FloatStyle::Search;
    std::string panelSite_;
    std::optional<std::string> syncFolder_;
    bool launcher_ = false;
    bool launcherLittle_ = false;
    std::optional<models::LauncherKey> launcherKey_;
    bool welcomed_ = false;
    bool installsUpdates_ = true;
    bool showsUpdateReady_ = true;
    int updateHiddenBuild_ = 0;

    // Command-only properties (Prefs.swift lines 430, 1218, 1263, 1274, 1324, 1330)
    bool usesTabGroups_ = true;
    bool pinNumberGoesBack_ = true;
    bool sharesPins_ = true;
    bool switcherKeys_ = true;
    bool keepsSitesAwake_ = true;
    bool splitView_ = true;
    bool searchesSites_ = true;
    bool sitesInPanel_ = true;
};

} // namespace search::core
