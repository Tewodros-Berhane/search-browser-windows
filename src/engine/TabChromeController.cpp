#include "engine/TabChromeController.hpp"

#include "core/Address.hpp"
#include "core/History.hpp"
#include "core/TabSessionCodec.hpp"
#include "engine/DNSRetry.hpp"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace search::engine {

namespace {

std::string trimCopy(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
    return std::string(sv);
}

std::string hostOf(std::string_view url) {
    return DNSRetryPolicy::parseUrl(url).hostLower;
}

bool sameSchemeHttpOrFile(std::string_view url) {
    const auto parsed = core::Address::parseUrl(url);
    return parsed && (parsed->scheme == "http" || parsed->scheme == "https" || parsed->scheme == "file");
}

std::string upperFirstCodepointUtf8(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int wn = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (wn <= 0) return {};
    std::wstring w(static_cast<size_t>(wn), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), w.data(), wn);
    const size_t cpLen = (w.size() >= 2 && w[0] >= 0xD800 && w[0] <= 0xDBFF && w[1] >= 0xDC00 && w[1] <= 0xDFFF)
                             ? 2
                             : 1;
    std::wstring first = w.substr(0, cpLen);
    CharUpperBuffW(first.data(), static_cast<DWORD>(first.size()));
    const int u8n = WideCharToMultiByte(CP_UTF8, 0, first.data(), static_cast<int>(first.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (u8n <= 0) return {};
    std::string out(static_cast<size_t>(u8n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, first.data(), static_cast<int>(first.size()), out.data(), u8n, nullptr, nullptr);
    return out;
}

} // namespace

TabChromeController::TabChromeController(TabManager& tabManager,
                                         core::Preferences& prefs,
                                         core::Pins* pins,
                                         core::PinFolders* pinFolders,
                                         core::Archive* archive)
    : tabManager_(tabManager),
      prefs_(prefs),
      pins_(pins),
      pinFolders_(pinFolders),
      archive_(archive),
      ownerToken_(core::TabSessionCodec::newUuid()) {
    TabManager::ChromeSink sink;
    sink.onTabLeft = [this](std::string_view leftChromeId, bool wasWeb) {
        switcher_.left(leftChromeId, wasWeb, [this](std::string_view cid) {
            const Tab* t = tabManager_.findTabByChromeId(cid);
            return t && !t->isAsleep();
        });
    };
    sink.onTabOpenedBehind = [this](std::string_view openedChromeId) {
        switcher_.openedBehind(openedChromeId);
    };
    sink.onTabRemoved = [this](std::string_view closedChromeId) {
        switcher_.remove(closedChromeId);
    };
    sink.onTabSelected = [this](const Tab& selectedTab, bool unfoldGroup) {
        if (unfoldGroup && selectedTab.groupId()) {
            if (models::TabGroup* g = findTabGroup(*selectedTab.groupId()); g && g->collapsed) {
                g->collapsed = false;
            }
        }
    };
    tabManager_.setChromeSink(std::move(sink));
}

TabChromeController::~TabChromeController() {
    tabManager_.setChromeSink({});
    retired_ = true;
    if (alive_) *alive_ = false;
}

void TabChromeController::setSpace(std::string_view spaceId, std::string_view profileId) {
    if (const auto normSpace = models::normalizeUuid(spaceId); normSpace && !normSpace->empty()) {
        spaceId_ = *normSpace;
    }
    if (const auto normProfile = models::normalizeUuid(profileId); normProfile && !normProfile->empty()) {
        profileId_ = *normProfile;
    }
}

double TabChromeController::currentUnix() const noexcept {
    return nowUnixFn_ ? nowUnixFn_() : core::History::currentUnixSeconds();
}

void TabChromeController::setTabGroups(std::vector<models::TabGroup> groups) {
    tabGroups_ = std::move(groups);
}

models::TabGroup* TabChromeController::findTabGroup(std::string_view groupId) noexcept {
    const auto norm = models::normalizeUuid(groupId);
    for (auto& g : tabGroups_) {
        if (g.id == groupId || (norm && g.id == *norm)) return &g;
    }
    return nullptr;
}

const models::TabGroup* TabChromeController::findTabGroup(std::string_view groupId) const noexcept {
    const auto norm = models::normalizeUuid(groupId);
    for (const auto& g : tabGroups_) {
        if (g.id == groupId || (norm && g.id == *norm)) return &g;
    }
    return nullptr;
}

std::vector<core::ChromeTabRef> TabChromeController::chromeRefs() const {
    std::vector<core::ChromeTabRef> out;
    out.reserve(tabManager_.tabs().size());
    for (const auto& t : tabManager_.tabs()) {
        if (t) out.push_back(t->toChromeRef());
    }
    return out;
}

std::vector<core::ShortcutTarget> TabChromeController::shortcutTargets() const {
    std::optional<std::string_view> actChrome;
    if (const Tab* act = tabManager_.activeTab()) {
        actChrome = act->chromeId();
    }
    return core::TabChromeState::shortcutTargets(chromeRefs(), tabGroups_, actChrome, prefs_.usesTabGroups());
}

std::unordered_map<std::string, int> TabChromeController::shortcutNumbers(bool modifierHeld) const {
    return core::TabChromeState::shortcutNumbers(shortcutTargets(), prefs_.showsTabShortcuts(), modifierHeld);
}

bool TabChromeController::selectShortcutIndex(size_t zeroBasedIndex) {
    const auto targets = shortcutTargets();
    if (targets.empty()) return false;
    const size_t clamped = (zeroBasedIndex >= 8 && targets.size() > 8) ? (targets.size() - 1) : zeroBasedIndex;
    if (clamped >= targets.size()) return false;
    const Tab* picked = tabManager_.findTabByChromeId(targets[clamped].tabId);
    if (!picked) return false;
    const uint64_t pickedId = picked->id();

    if (prefs_.pinNumberGoesBack() && picked->isPinned() && tabManager_.activeTabId() == pickedId) {
        const auto rowIds = core::TabChromeState::tabBeforeCandidates(chromeRefs(), false);
        if (const auto backChromeId = switcher_.lastLeft(rowIds, picked->chromeId())) {
            if (const Tab* prev = tabManager_.findTabByChromeId(*backChromeId)) {
                return tabManager_.selectTab(prev->id(), TabManager::Clock::now(), false);
            }
        }
    }
    return tabManager_.selectTab(pickedId, TabManager::Clock::now(), false);
}

void TabChromeController::clearSelection() noexcept {
    selectedChromeIds_.clear();
    selectionAnchorChromeId_.reset();
}

void TabChromeController::extendSelection(std::string_view clickedChromeId, bool shiftHeld, bool ctrlHeld) {
    std::vector<std::string> order;
    order.reserve(tabManager_.tabs().size());
    for (const auto& t : tabManager_.tabs()) {
        if (t && !t->isPairedOff()) order.push_back(t->chromeId());
    }
    std::optional<std::string_view> actChrome;
    if (const Tab* act = tabManager_.activeTab()) actChrome = act->chromeId();
    core::TabChromeState::extendSelection(
        order, actChrome, clickedChromeId, shiftHeld, ctrlHeld, selectedChromeIds_, selectionAnchorChromeId_);
}

std::vector<std::string> TabChromeController::pickedChromeIds() const {
    std::vector<std::string> order;
    for (const auto& t : tabManager_.tabs()) {
        if (t && !t->isPairedOff()) order.push_back(t->chromeId());
    }
    return core::TabChromeState::pickedIds(order, selectedChromeIds_);
}

std::vector<std::string> TabChromeController::carriedChromeIds(std::string_view anchorChromeId) const {
    return core::TabChromeState::carriedIds(chromeRefs(), pickedChromeIds(), anchorChromeId);
}

std::string TabChromeController::currentMoveScene() const {
    const auto folders = pinFolders_ ? pinFolders_->spaceFolders(spaceId_) : std::vector<models::PinFolder>{};
    return core::TabChromeState::computeMoveScene(spaceId_, chromeRefs(), tabGroups_, folders);
}

bool TabChromeController::canUndoMove() const noexcept {
    return core::TabChromeState::canUndoMove(lastMove_, ownerToken_, spaceId_, currentMoveScene());
}

void TabChromeController::recordMoveUndoIfChanged(const core::MoveUndoSnapshot& before) {
    if (retired_) return;
    const std::string nowScene = currentMoveScene();
    if (nowScene == before.resultScene) return;
    lastMove_ = before;
    lastMove_->resultScene = nowScene;
    lastUndoKind_ = UndoKind::Move;
}

void TabChromeController::undoableMove(const std::function<bool()>& body) {
    if (insideMoveTransaction_) {
        body();
        return;
    }
    const auto folders = pinFolders_ ? pinFolders_->spaceFolders(spaceId_) : std::vector<models::PinFolder>{};
    auto snapshot = core::TabChromeState::captureMoveUndo(ownerToken_, spaceId_, chromeRefs(), tabGroups_, folders);
    insideMoveTransaction_ = true;
    const bool mutated = body();
    insideMoveTransaction_ = false;
    if (mutated) {
        recordMoveUndoIfChanged(snapshot);
    }
}

bool TabChromeController::undoMove() {
    if (!canUndoMove() || !lastMove_) return false;
    const core::MoveUndoSnapshot snap = *lastMove_;
    lastMove_.reset();
    lastUndoKind_ = UndoKind::None;

    tabGroups_ = snap.groups;
    if (pinFolders_) {
        pinFolders_->set(spaceId_, snap.folders);
    }

    std::vector<uint64_t> restoredOrder;
    restoredOrder.reserve(snap.rowIds.size());
    for (const auto& cid : snap.rowIds) {
        if (Tab* t = tabManager_.findTabByChromeId(cid)) {
            if (auto it = snap.groupOf.find(cid); it != snap.groupOf.end()) {
                t->setGroupId(it->second);
            }
            if (auto it = snap.folderOf.find(cid); it != snap.folderOf.end()) {
                t->setPinFolder(it->second);
            }
            restoredOrder.push_back(t->id());
        }
    }
    tabManager_.reorderTabs(restoredOrder);
    saveSpacePins(false);
    return true;
}

bool TabChromeController::canUndo() const noexcept {
    if (lastUndoKind_ == UndoKind::Move && canUndoMove()) return true;
    if (!tabManager_.closedTabGhosts().empty()) return true;
    return false;
}

bool TabChromeController::undo() {
    if (lastUndoKind_ == UndoKind::Move && canUndoMove()) {
        return undoMove();
    }
    return reopen();
}

size_t TabChromeController::pinnedCount() const noexcept {
    size_t count = 0;
    for (const auto& t : tabManager_.tabs()) {
        if (t && t->isPinned()) ++count;
    }
    return count;
}

size_t TabChromeController::sharedPinnedCount() const noexcept {
    size_t count = 0;
    for (const auto& t : tabManager_.tabs()) {
        if (t && t->isPinned() && t->pinEverywhere()) ++count;
    }
    return count;
}

void TabChromeController::reorderAllTabsStable() {
    std::vector<const Tab*> unpinned;
    std::vector<const Tab*> sharedSquares;
    std::vector<const Tab*> ownSquares;
    std::vector<const Tab*> sharedListed;
    std::vector<const Tab*> ownListed;

    // Preserve `keepBlocks` parity: `shared` before `own` in both squares and rows (`Browser.swift:3970`).
    for (const auto& t : tabManager_.tabs()) {
        if (!t) continue;
        if (!t->isPinned()) {
            unpinned.push_back(t.get());
        } else if (!t->pinListed()) {
            if (t->pinEverywhere()) sharedSquares.push_back(t.get());
            else ownSquares.push_back(t.get());
        } else {
            if (t->pinEverywhere()) sharedListed.push_back(t.get());
            else ownListed.push_back(t.get());
        }
    }

    if (prefs_.pinFolders() && pinFolders_) {
        std::vector<core::PinTree::PinRef> ownRefs;
        std::unordered_map<std::string, const Tab*> byChrome;
        for (const Tab* t : ownListed) {
            ownRefs.push_back({t->chromeId(), t->pinFolder(), std::nullopt});
            byChrome[t->chromeId()] = t;
        }
        const auto folders = pinFolders_->spaceFolders(spaceId_);
        const auto orderedIds = core::PinTree::orderedPinIds(ownRefs, folders);
        std::vector<const Tab*> arrangedOwn;
        arrangedOwn.reserve(ownListed.size());
        for (const auto& id : orderedIds) {
            if (auto it = byChrome.find(id); it != byChrome.end()) {
                arrangedOwn.push_back(it->second);
            }
        }
        ownListed = std::move(arrangedOwn);
    }

    std::vector<uint64_t> desired;
    desired.reserve(tabManager_.tabs().size());
    for (const Tab* t : sharedSquares) desired.push_back(t->id());
    for (const Tab* t : ownSquares) desired.push_back(t->id());
    for (const Tab* t : sharedListed) desired.push_back(t->id());
    for (const Tab* t : ownListed) desired.push_back(t->id());

    if (prefs_.usesTabGroups() && !tabGroups_.empty()) {
        for (const auto& g : tabGroups_) {
            for (const Tab* t : unpinned) {
                if (t->groupId() == g.id) desired.push_back(t->id());
            }
        }
        for (const Tab* t : unpinned) {
            if (!t->groupId().has_value() || !findTabGroup(*t->groupId())) {
                desired.push_back(t->id());
            }
        }
    } else {
        for (const Tab* t : unpinned) desired.push_back(t->id());
    }

    bool changed = (desired.size() != tabManager_.tabs().size());
    if (!changed) {
        for (size_t i = 0; i < desired.size(); ++i) {
            if (tabManager_.tabs()[i]->id() != desired[i]) {
                changed = true;
                break;
            }
        }
    }
    if (changed) {
        tabManager_.reorderTabs(desired);
    }
}

void TabChromeController::settlePinOrder(uint64_t tabId, bool firstListed) {
    reorderAllTabsStable();
    if (!firstListed) return;
    const Tab* target = tabManager_.findTab(tabId);
    if (!target || !target->isPinned() || !target->pinListed()) return;

    size_t insertIdx = 0;
    for (const auto& t : tabManager_.tabs()) {
        if (!t || !t->isPinned()) break;
        if (!t->pinListed()) {
            ++insertIdx;
        } else if (!target->pinEverywhere() && t->pinEverywhere()) {
            ++insertIdx; // Own pin starts after shared listed pins (`keepBlocks`).
        } else {
            break;
        }
    }
    tabManager_.moveTabToIndex(tabId, insertIdx);
}

bool TabChromeController::pin(uint64_t tabId, bool listed) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || tab->isPrivate() || !tab->isWeb() || tab->isPinned()) {
        return false;
    }
    const auto prevGroup = tab->groupId();
    tab->setGroupId(std::nullopt, 0.0);
    tab->setLetGoWallUnix(std::nullopt);
    removeEmptyGroup(prevGroup);

    const std::string home = tab->url();
    const std::string letter = tab->monogram();
    // Leave `pinTitle_` unset until `settlePinTitle` resolves cleanly (`Browser.swift:2265`).
    tab->setPin(core::TabSessionCodec::newUuid(), std::nullopt,
                home.empty() ? std::nullopt : std::optional<std::string>(home));
    tab->setPinLetter(letter);
    tab->setPinListed(listed);
    tab->setPinEverywhere(false);
    tab->setPinTitleExplicit(false);

    settlePinOrder(tabId, false);
    saveSpacePins(false);
    tabManager_.notifyTabUpdatedPublic(*tab);
    return true;
}

bool TabChromeController::setListed(uint64_t tabId, bool listed) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || !tab->isPinned() || tab->pinListed() == listed || tab->pairId().has_value()) {
        return false;
    }
    tab->setPinListed(listed);
    if (!listed) {
        tab->setPinFolder(std::nullopt);
    }
    settlePinOrder(tabId, listed);
    saveSpacePins(false);
    tabManager_.notifyTabUpdatedPublic(*tab);
    return true;
}

bool TabChromeController::unpin(uint64_t tabId) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || !tab->isPinned()) return false;
    const bool wasEverywhere = tab->pinEverywhere();
    const std::optional<std::string> sharedId = tab->pinId();

    tab->clearPinFields(currentUnix());

    if (wasEverywhere && pins_ && sharedId) {
        auto shared = pins_->sharedPins(profileId_);
        shared.erase(std::remove_if(shared.begin(), shared.end(),
                                    [&](const models::PinDef& d) { return d.id == *sharedId; }),
                     shared.end());
        pins_->setSharedPins(profileId_, std::move(shared));
        pins_->save(false);
    }

    const size_t looseStart = pinnedCount();
    tabManager_.moveTabToIndex(tabId, looseStart);
    reorderAllTabsStable();
    saveSpacePins(false);
    tabManager_.notifyTabUpdatedPublic(*tab);
    return true;
}

bool TabChromeController::goHome(uint64_t tabId) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || !tab->isPinned()) return false;
    const auto& home = tab->pinHomeUrl();
    if (home.has_value() && !home->empty() && !Tab::samePage(*home, tab->url())) {
        tabManager_.navigate(tabId, *home);
        return true;
    }
    if (hooks_.onRequestEditPinLetter) {
        hooks_.onRequestEditPinLetter(tabId);
    }
    return false;
}

bool TabChromeController::commandClickPin(uint64_t tabId) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || !tab->isPinned()) return false;
    const std::string home = (tab->pinHomeUrl() && !tab->pinHomeUrl()->empty()) ? *tab->pinHomeUrl() : tab->url();
    if (home.empty()) return false;
    const auto oldIdxOpt = tabManager_.indexOf(tabId);
    if (!oldIdxOpt) return false;

    const bool wandered = !tab->url().empty() && !Tab::samePage(home, tab->url());
    if (!wandered) {
        NewTabOptions opts;
        opts.select = false;
        opts.openerTabId = tabId;
        tabManager_.newTab(home, opts);
        return true;
    }

    const bool wasActive = (tabManager_.activeTabId() == tabId);
    RestoreTabOptions ro;
    ro.pinId = tab->pinId();
    ro.pinTitle = tab->pinTitle();
    ro.pinLetter = tab->pinLetter();
    ro.pinListed = tab->pinListed();
    ro.pinEverywhere = tab->pinEverywhere();
    ro.pinFolder = tab->pinFolder();
    ro.pinTitleExplicit = tab->pinTitleExplicit();
    ro.customName = tab->customName();
    ro.insertIndex = *oldIdxOpt;
    ro.wakeNow = false;
    const uint64_t newPinId = tabManager_.restoreTab(home, tab->pinTitle().value_or(""), ro);
    if (newPinId == 0) return false;

    tab->clearPinFields(currentUnix());
    tab->setCustomName(std::nullopt, 0.0);
    tabManager_.moveTabToIndex(tabId, pinnedCount());
    tabManager_.navigate(newPinId, home);
    if (wasActive) {
        tabManager_.selectTab(newPinId);
    }
    reorderAllTabsStable();
    saveSpacePins(false);
    return true;
}

bool TabChromeController::rehome(uint64_t tabId) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || !tab->isPinned() || tab->url().empty() || !tab->isWeb()) return false;
    if (tab->pinHomeUrl() && Tab::samePage(*tab->pinHomeUrl(), tab->url())) return false;

    const std::optional<std::string> newTitle = !tab->title().empty()
                                                    ? std::optional<std::string>(tab->title())
                                                    : tab->pinTitle();
    tab->setPin(tab->pinId(), newTitle, tab->url());
    if (!tab->title().empty()) tab->setPinTitleExplicit(true);
    saveSpacePins(false);
    tabManager_.notifyTabUpdatedPublic(*tab);
    return true;
}

bool TabChromeController::setPinLetter(uint64_t tabId, std::string_view typed) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || !tab->isPinned()) return false;
    const std::string trimmed = trimCopy(typed);
    if (trimmed.empty()) return false;
    const std::string firstUpper = upperFirstCodepointUtf8(trimmed);
    if (firstUpper.empty()) return false;
    tab->setPinLetter(firstUpper);
    saveSpacePins(false);
    tabManager_.notifyTabUpdatedPublic(*tab);
    return true;
}

bool TabChromeController::settlePinTitle(uint64_t tabId) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || !tab->isPinned() || tab->isAsleep() || tab->title().empty()) return false;
    const auto& home = tab->pinHomeUrl();
    if (!home || !Tab::samePage(*home, tab->url())) return false;
    const std::string existing = tab->pinTitle().value_or("");
    const std::string host = hostOf(*home);
    if (existing.empty() || existing == host || existing == *home || !tab->pinTitleExplicit()) {
        tab->setPin(tab->pinId(), tab->title(), home);
        return true;
    }
    return false;
}

bool TabChromeController::pinsByDrag(uint64_t tabId) const noexcept {
    const Tab* tab = tabManager_.findTab(tabId);
    return tab && !tab->isPinned() && !tab->isPrivate() && tab->isWeb() && !tab->isBench();
}

size_t TabChromeController::clampPinDropSlot(bool listed,
                                             bool everywhere,
                                             size_t proposedIndex,
                                             std::optional<uint64_t> excludingTabId) const {
    const bool shareable = everywhere && prefs_.showsSharedPins();
    size_t sharedSquares = 0;
    size_t totalSquares = 0;
    size_t sharedRows = 0;
    size_t totalListed = 0;
    for (const auto& t : tabManager_.tabs()) {
        if (!t || !t->isPinned() || (excludingTabId && t->id() == *excludingTabId)) continue;
        if (!t->pinListed()) {
            ++totalSquares;
            if (t->pinEverywhere()) ++sharedSquares;
        } else {
            ++totalListed;
            if (t->pinEverywhere()) ++sharedRows;
        }
    }
    if (!listed) {
        return shareable ? std::min(proposedIndex, sharedSquares)
                         : std::clamp(proposedIndex, sharedSquares, totalSquares);
    }
    const size_t base = totalSquares;
    return shareable ? std::clamp(proposedIndex, base, base + sharedRows)
                     : std::clamp(proposedIndex, base + sharedRows, base + totalListed);
}

bool TabChromeController::pinDropped(uint64_t tabId,
                                     bool listed,
                                     size_t proposedSlot,
                                     std::optional<std::string_view> folderId) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || tab->isPrivate() || !tab->isWeb()) return false;
    if (!tab->isPinned()) {
        if (!pin(tabId, listed)) return false;
    } else if (tab->pinListed() != listed) {
        if (!setListed(tabId, listed)) return false;
    }
    if (listed) {
        if (folderId && takesFolder(*tab)) tab->setPinFolder(std::string(*folderId));
        else tab->setPinFolder(std::nullopt);
    }
    const size_t slot = clampPinDropSlot(listed, tab->pinEverywhere(), proposedSlot, tabId);
    tabManager_.moveTabToIndex(tabId, slot);
    reorderAllTabsStable();
    saveSpacePins(false);
    return true;
}

bool TabChromeController::unpinDropped(uint64_t tabId,
                                       size_t proposedSlot,
                                       std::optional<std::string_view> groupId) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || !tab->isPinned()) return false;
    const std::string chromeId = tab->chromeId();
    if (!unpin(tabId)) return false;
    if (groupId && prefs_.usesTabGroups() && findTabGroup(*groupId)) {
        moveToGroup({chromeId}, *groupId);
        return true;
    }
    const size_t minLoose = pinnedCount();
    const size_t clamped = std::max(minLoose, std::min(proposedSlot, tabManager_.tabs().size() - 1));
    tabManager_.moveTabToIndex(tabId, clamped);
    reorderAllTabsStable();
    return true;
}

bool TabChromeController::shareEverywhere(uint64_t tabId) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || !tab->isPinned() || tab->isPrivate() || tab->pinEverywhere() || !prefs_.showsSharedPins()) {
        return false;
    }
    tab->setPinEverywhere(true);
    tab->setPinFolder(std::nullopt);
    reorderAllTabsStable();
    saveSpacePins(false);
    tabManager_.notifyTabUpdatedPublic(*tab);
    return true;
}

bool TabChromeController::keepHere(uint64_t tabId) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab || !tab->isPinned() || !tab->pinEverywhere()) return false;
    tab->setPinEverywhere(false);
    reorderAllTabsStable();
    saveSpacePins(false);
    tabManager_.notifyTabUpdatedPublic(*tab);
    return true;
}

void TabChromeController::saveSpacePins(bool now) {
    if (!pins_ || isPopup_ || retired_) return;
    std::vector<models::PinDef> ownDefs;
    std::vector<models::PinDef> sharedDefs;
    for (const auto& t : tabManager_.tabs()) {
        if (!t || !t->isPinned() || t->isPrivate()) continue;
        settlePinTitle(t->id());
        models::PinDef d;
        d.id = t->pinId().value_or(core::TabSessionCodec::newUuid());
        d.letter = t->pinLetter().value_or(t->monogram());
        d.home = t->pinHomeUrl().value_or(t->url());
        d.title = t->pinTitle().has_value() ? *t->pinTitle() : t->title();
        if (t->pinTitleExplicit()) d.titled = true; // Omit false to match Pins.swift
        if (t->pinListed()) d.listed = true;        // Omit false to match Pins.swift
        d.folder = t->pinFolder();
        d.name = t->customName();
        if (t->pinEverywhere()) sharedDefs.push_back(std::move(d));
        else ownDefs.push_back(std::move(d));
    }
    pins_->setSpacePins(spaceId_, std::move(ownDefs));
    if (prefs_.showsSharedPins()) {
        pins_->setSharedPins(profileId_, std::move(sharedDefs));
    }
    pins_->save(now);
}

void TabChromeController::reconcilePins() {
    if (!pins_ || isPopup_ || retired_) return;
    const auto own = pins_->spacePins(spaceId_);
    const auto shared = pins_->sharedPins(profileId_);
    std::unordered_set<std::string> sharedIdSet;
    for (const auto& s : shared) sharedIdSet.insert(s.id);
    const auto defs = core::Pins::row(own, shared, prefs_.showsSharedPins());

    std::vector<uint64_t> existingPinnedIds;
    for (const auto& t : tabManager_.tabs()) {
        if (t && !t->isPrivate() && t->isPinned()) {
            existingPinnedIds.push_back(t->id());
        }
    }

    std::unordered_set<uint64_t> matchedTabIds;
    std::vector<uint64_t> matchedPinOrder;
    matchedPinOrder.reserve(defs.size());

    auto findMatch = [&](const models::PinDef& def) -> Tab* {
        for (uint64_t tid : existingPinnedIds) {
            if (matchedTabIds.contains(tid)) continue;
            if (Tab* t = tabManager_.findTab(tid); t && t->pinId() && *t->pinId() == def.id) {
                return t;
            }
        }
        for (uint64_t tid : existingPinnedIds) {
            if (matchedTabIds.contains(tid)) continue;
            if (Tab* t = tabManager_.findTab(tid); t && !t->pinId() &&
                t->pinLetter() == std::optional<std::string>(def.letter) &&
                t->pinHomeUrl() && Tab::samePage(*t->pinHomeUrl(), def.home)) {
                return t;
            }
        }
        for (uint64_t tid : existingPinnedIds) {
            if (matchedTabIds.contains(tid)) continue;
            if (Tab* t = tabManager_.findTab(tid); t && !t->pinId()) {
                return t;
            }
        }
        return nullptr;
    };

    for (const auto& def : defs) {
        const bool isEverywhere = sharedIdSet.contains(def.id);
        const bool isListed = def.listed.value_or(false);
        const bool isTitled = def.titled.value_or(false);
        Tab* matched = findMatch(def);
        if (!matched) {
            RestoreTabOptions ro;
            ro.pinId = def.id;
            ro.pinLetter = def.letter;
            ro.pinListed = isListed;
            ro.pinEverywhere = isEverywhere;
            ro.pinFolder = def.folder;
            ro.pinTitle = def.title;
            ro.pinTitleExplicit = isTitled;
            ro.customName = def.name;
            ro.wakeNow = false;
            const uint64_t newId = tabManager_.restoreTab(def.home.empty() ? "about:blank" : def.home, def.title, ro);
            matchedTabIds.insert(newId);
            matchedPinOrder.push_back(newId);
        } else {
            matchedTabIds.insert(matched->id());
            const std::optional<std::string> keptTitle =
                isTitled ? std::optional<std::string>(def.title)
                         : (matched->pinTitle().has_value() ? matched->pinTitle()
                                                            : (def.title.empty() ? std::nullopt : std::optional<std::string>(def.title)));
            matched->setPin(def.id, keptTitle, def.home.empty() ? std::nullopt : std::optional<std::string>(def.home));
            matched->setPinLetter(def.letter);
            matched->setPinListed(isListed);
            matched->setPinEverywhere(isEverywhere);
            matched->setPinFolder(def.folder);
            if (isTitled) matched->setPinTitleExplicit(true);
            matched->setCustomName(def.name, 0.0);
            matched->setLetGoWallUnix(std::nullopt);
            matchedPinOrder.push_back(matched->id());
        }
    }

    const uint64_t prevActive = tabManager_.activeTabId();
    for (uint64_t oldId : existingPinnedIds) {
        if (!matchedTabIds.contains(oldId)) {
            tabManager_.removeTabRow(oldId, false);
        }
    }

    std::vector<uint64_t> desired;
    desired.reserve(tabManager_.tabs().size());
    for (uint64_t pid : matchedPinOrder) desired.push_back(pid);
    for (const auto& t : tabManager_.tabs()) {
        if (t && !t->isPinned()) desired.push_back(t->id());
    }
    tabManager_.reorderTabs(desired);
    reorderAllTabsStable();

    if (prevActive != 0 && !tabManager_.findTab(prevActive)) {
        uint64_t nextSel = 0;
        for (const auto& t : tabManager_.tabs()) {
            if (t && !t->isPinned()) {
                nextSel = t->id();
                break;
            }
        }
        if (nextSel == 0 && !tabManager_.tabs().empty()) {
            nextSel = tabManager_.tabs().front()->id();
        }
        if (nextSel != 0) tabManager_.selectTab(nextSel);
        else tabManager_.newTab();
    }
}

void TabChromeController::pinsChanged(std::string_view spaceId) {
    if (isPopup_ || retired_) return;
    if (spaceId == spaceId_ || spaceId.empty()) {
        reconcilePins();
        return;
    }
    if (hooks_.parkedTabsForSpace && hooks_.afterParkedReconcile) {
        const auto parked = hooks_.parkedTabsForSpace(spaceId);
        hooks_.afterParkedReconcile(spaceId, parked);
    }
}

bool TabChromeController::takesFolder(const Tab& tab) noexcept {
    return tab.isPinned() && tab.pinListed() && !tab.pinEverywhere() && !tab.isPrivate() && !tab.pairId().has_value();
}

std::optional<std::string> TabChromeController::newPinFolder(std::string_view name,
                                                             std::optional<std::string_view> parentId,
                                                             std::optional<uint64_t> holdingTabId) {
    if (!pinFolders_) return std::nullopt;
    auto folders = pinFolders_->spaceFolders(spaceId_);
    std::optional<std::string> resolvedParent;
    bool inferredFromTab = false;
    if (parentId && !parentId->empty()) {
        if (const auto norm = models::normalizeUuid(*parentId)) {
            const bool exists = std::any_of(folders.begin(), folders.end(), [&](const auto& f) {
                return f.id == *norm;
            });
            if (exists) resolvedParent = *norm; // Normalize absent explicit parent to nil (`BrowserPinFolders.swift`).
        }
    }

    if (holdingTabId) {
        const Tab* t = tabManager_.findTab(*holdingTabId);
        if (!t || !takesFolder(*t)) return std::nullopt;
        if (!resolvedParent && t->pinFolder()) {
            resolvedParent = t->pinFolder();
            inferredFromTab = true;
        }
    }

    if (resolvedParent && !core::PinTree::canMake(*resolvedParent, folders)) {
        if (!inferredFromTab) return std::nullopt;
        std::optional<std::string> parentUp;
        for (const auto& f : folders) {
            if (f.id == *resolvedParent) {
                parentUp = f.parent;
                break;
            }
        }
        resolvedParent = parentUp;
        if (resolvedParent && !core::PinTree::canMake(*resolvedParent, folders)) {
            resolvedParent.reset();
        }
    }

    models::PinFolder created;
    created.id = core::TabSessionCodec::newUuid();
    created.name = core::PinFolders::capName(name, "New Folder");
    created.parent = resolvedParent;
    created.collapsed = false;
    folders.push_back(created);

    pinFolders_->set(spaceId_, std::move(folders));
    if (holdingTabId) {
        if (const Tab* t = tabManager_.findTab(*holdingTabId)) {
            movePins({t->chromeId()}, created.id, std::nullopt, false);
        }
    }
    pinFolders_->save(false);
    reorderAllTabsStable();
    saveSpacePins(false);
    return created.id;
}

bool TabChromeController::renamePinFolder(std::string_view folderId, std::string_view newName) {
    if (!pinFolders_) return false;
    const std::string capped = core::PinFolders::capName(newName, "");
    if (capped.empty()) return false;
    auto folders = pinFolders_->spaceFolders(spaceId_);
    bool found = false;
    for (auto& f : folders) {
        if (f.id == folderId) {
            f.name = capped;
            found = true;
            break;
        }
    }
    if (!found) return false;
    pinFolders_->set(spaceId_, std::move(folders));
    pinFolders_->save(false);
    return true;
}

bool TabChromeController::deletePinFolder(std::string_view folderId) {
    if (!pinFolders_) return false;
    if (hooks_.onForgetLiveFolder) hooks_.onForgetLiveFolder(folderId);
    const auto existing = pinFolders_->spaceFolders(spaceId_);
    const bool present = std::any_of(existing.begin(), existing.end(),
                                     [&](const auto& f) { return f.id == folderId; });
    if (!present) return false;

    std::vector<models::PinDef> defs;
    for (const auto& t : tabManager_.tabs()) {
        if (t && t->isPinned() && !t->pinEverywhere()) {
            models::PinDef d;
            d.id = t->chromeId();
            d.folder = t->pinFolder();
            defs.push_back(std::move(d));
        }
    }
    const auto res = core::PinTree::removing(folderId, existing, defs);
    for (const auto& d : res.pins) {
        if (Tab* t = tabManager_.findTabByChromeId(d.id)) {
            t->setPinFolder(d.folder);
        }
    }
    pinFolders_->set(spaceId_, res.folders, true);
    pinFolders_->save(false);
    reorderAllTabsStable();
    saveSpacePins(false);
    return true;
}

bool TabChromeController::setPinFolderFolded(std::string_view folderId, bool collapsed) {
    if (!pinFolders_) return false;
    auto folders = pinFolders_->spaceFolders(spaceId_);
    bool changed = false;
    for (auto& f : folders) {
        if (f.id == folderId) {
            if (f.collapsed == collapsed) return false;
            f.collapsed = collapsed;
            changed = true;
            break;
        }
    }
    if (!changed) return false;
    pinFolders_->set(spaceId_, std::move(folders));
    pinFolders_->save(false);
    return true;
}

bool TabChromeController::movePinFolder(std::string_view folderId, const core::PinTree::FolderPlace& place) {
    if (!pinFolders_) return false;
    const auto existing = pinFolders_->spaceFolders(spaceId_);
    const std::optional<std::string_view> parentView =
        place.parent ? std::optional<std::string_view>(*place.parent) : std::nullopt;
    if (!core::PinTree::canMove(folderId, parentView, existing)) return false;

    bool mutated = false;
    undoableMove([&]() {
        auto moved = core::PinTree::moving(folderId, place, existing);
        if (moved.empty()) return false;
        pinFolders_->set(spaceId_, std::move(moved));
        pinFolders_->save(false);
        reorderAllTabsStable();
        mutated = true;
        return true;
    });
    return mutated;
}

std::vector<uint64_t> TabChromeController::folderPeek(std::string_view folderId) const {
    if (!pinFolders_) return {};
    const auto folders = pinFolders_->spaceFolders(spaceId_);
    std::vector<core::PinTree::PinRef> refs;
    for (const auto& t : tabManager_.tabs()) {
        if (t && takesFolder(*t)) {
            refs.push_back({t->chromeId(), t->pinFolder(), t->touchedWallUnix()});
        }
    }
    const auto chromeIds = core::PinTree::peek(folderId, refs, folders);
    std::vector<uint64_t> out;
    out.reserve(chromeIds.size());
    for (const auto& cid : chromeIds) {
        if (const Tab* t = tabManager_.findTabByChromeId(cid)) {
            out.push_back(t->id());
        }
    }
    return out;
}

bool TabChromeController::movePins(const std::vector<std::string>& carriedIds,
                                   std::optional<std::string_view> intoFolderId,
                                   std::optional<std::string_view> anchorPinChromeId,
                                   bool after) {
    if (carriedIds.empty()) return false;
    if (intoFolderId && pinFolders_) {
        const auto folders = pinFolders_->spaceFolders(spaceId_);
        bool targetFound = false;
        for (const auto& f : folders) {
            if (f.id == *intoFolderId) {
                if (f.isLive()) return false;
                targetFound = true;
                break;
            }
        }
        if (!targetFound) return false;
    }

    std::unordered_set<std::string> idSet(carriedIds.begin(), carriedIds.end());
    std::vector<uint64_t> carriedTabIds;
    for (const auto& t : tabManager_.tabs()) {
        if (t && idSet.contains(t->chromeId()) && takesFolder(*t)) {
            carriedTabIds.push_back(t->id());
        }
    }
    if (carriedTabIds.empty()) return false;

    bool changed = false;
    undoableMove([&]() {
        std::optional<std::string> folderVal = intoFolderId ? std::optional<std::string>(std::string(*intoFolderId))
                                                            : std::nullopt;
        std::vector<uint64_t> remaining;
        remaining.reserve(tabManager_.tabs().size());
        for (const auto& t : tabManager_.tabs()) {
            if (t && !idSet.contains(t->chromeId())) remaining.push_back(t->id());
        }

        size_t insertAt = pinnedCount() - carriedTabIds.size();
        if (anchorPinChromeId) {
            for (size_t i = 0; i < remaining.size(); ++i) {
                if (const Tab* rt = tabManager_.findTab(remaining[i]); rt && rt->chromeId() == *anchorPinChromeId) {
                    insertAt = after ? (i + 1) : i;
                    break;
                }
            }
        }

        for (uint64_t tid : carriedTabIds) {
            if (Tab* t = tabManager_.findTab(tid)) {
                t->setPinFolder(folderVal);
            }
        }
        remaining.insert(remaining.begin() + static_cast<ptrdiff_t>(std::min(insertAt, remaining.size())),
                         carriedTabIds.begin(), carriedTabIds.end());
        tabManager_.reorderTabs(remaining);
        reorderAllTabsStable();
        saveSpacePins(false);
        changed = true;
        return true;
    });
    return changed;
}

bool TabChromeController::removeEmptyGroup(std::optional<std::string_view> groupId) {
    if (!groupId) return false;
    for (const auto& t : tabManager_.tabs()) {
        if (t && t->groupId() == *groupId) return false;
    }
    const size_t before = tabGroups_.size();
    tabGroups_.erase(
        std::remove_if(tabGroups_.begin(), tabGroups_.end(),
                       [&](const models::TabGroup& g) { return g.id == *groupId; }),
        tabGroups_.end());
    return tabGroups_.size() != before;
}

std::optional<std::string> TabChromeController::addTabGroup(std::string_view name,
                                                            const std::vector<uint64_t>& tabIds) {
    if (!prefs_.usesTabGroups()) return std::nullopt;
    std::vector<std::string> eligibleChrome;
    for (uint64_t tid : tabIds) {
        if (const Tab* t = tabManager_.findTab(tid);
            t && core::TabChromeState::canJoinGroup(t->toChromeRef())) {
            eligibleChrome.push_back(t->chromeId());
        }
    }
    if (eligibleChrome.empty()) return std::nullopt;

    std::optional<std::string> createdId;
    undoableMove([&]() {
        models::TabGroup g;
        g.id = core::TabSessionCodec::newUuid();
        const std::string trimmed = trimCopy(name);
        g.name = trimmed.empty() ? ("Group " + std::to_string(tabGroups_.size() + 1)) : trimmed;
        g.collapsed = false;
        tabGroups_.push_back(g);

        if (!moveToGroup(eligibleChrome, g.id)) {
            removeEmptyGroup(g.id);
            return false;
        }
        createdId = g.id;
        return true;
    });
    return createdId;
}

bool TabChromeController::renameTabGroup(std::string_view groupId, std::string_view newName) {
    models::TabGroup* g = findTabGroup(groupId);
    const std::string trimmed = trimCopy(newName);
    if (!g || trimmed.empty()) return false;
    g->name = trimmed;
    return true;
}

bool TabChromeController::setTabGroupColour(std::string_view groupId, std::optional<int> colour) {
    models::TabGroup* g = findTabGroup(groupId);
    if (!g) return false;
    g->colour = (colour && *colour <= 0) ? std::nullopt : colour;
    return true;
}

bool TabChromeController::setTabGroupCollapsed(std::string_view groupId, bool collapsed) {
    models::TabGroup* g = findTabGroup(groupId);
    if (!g || g->collapsed == collapsed) return false;
    g->collapsed = collapsed;
    return true;
}

bool TabChromeController::canFoldAllGroups() const noexcept {
    if (!prefs_.usesTabGroups()) return false;
    return std::any_of(tabGroups_.begin(), tabGroups_.end(), [](const auto& g) { return !g.collapsed; });
}

bool TabChromeController::canUnfoldAllGroups() const noexcept {
    if (!prefs_.usesTabGroups()) return false;
    return std::any_of(tabGroups_.begin(), tabGroups_.end(), [](const auto& g) { return g.collapsed; });
}

bool TabChromeController::foldAllGroups(bool collapsed) {
    if (!prefs_.usesTabGroups()) return false;
    bool changed = false;
    for (auto& g : tabGroups_) {
        if (g.collapsed != collapsed) {
            g.collapsed = collapsed;
            changed = true;
        }
    }
    return changed;
}

bool TabChromeController::removeTabGroup(std::string_view groupId) {
    const models::TabGroup* g = findTabGroup(groupId);
    if (!g) return false;
    const std::string gid = g->id;
    std::vector<std::string> members;
    for (const auto& t : tabManager_.tabs()) {
        if (t && t->groupId() == gid) members.push_back(t->chromeId());
    }
    if (members.empty()) {
        return removeEmptyGroup(gid);
    }
    return moveOutOfGroup(members);
}

bool TabChromeController::moveTabGroup(std::string_view groupId, size_t toIndex) {
    if (!prefs_.usesTabGroups()) return false;
    std::optional<size_t> fromOpt;
    for (size_t i = 0; i < tabGroups_.size(); ++i) {
        if (tabGroups_[i].id == groupId) {
            fromOpt = i;
            break;
        }
    }
    if (!fromOpt || tabGroups_.empty()) return false;
    const size_t to = std::min(toIndex, tabGroups_.size() - 1);
    if (*fromOpt == to) return false;

    bool mutated = false;
    undoableMove([&]() {
        models::TabGroup g = std::move(tabGroups_[*fromOpt]);
        tabGroups_.erase(tabGroups_.begin() + static_cast<ptrdiff_t>(*fromOpt));
        tabGroups_.insert(tabGroups_.begin() + static_cast<ptrdiff_t>(to), std::move(g));
        arrangeGroupedTabs();
        mutated = true;
        return true;
    });
    return mutated;
}

bool TabChromeController::moveWithinGroup(const std::vector<std::string>& carriedIds,
                                          std::string_view groupId,
                                          std::optional<std::string_view> anchorMemberChromeId,
                                          bool after) {
    return moveToGroup(carriedIds, groupId, anchorMemberChromeId, after, false);
}

uint64_t TabChromeController::newTabInGroup(std::string_view groupId, std::string_view url, bool select) {
    const models::TabGroup* g = findTabGroup(groupId);
    if (!g || !prefs_.usesTabGroups()) return 0;
    NewTabOptions opts;
    opts.select = select;
    opts.groupId = g->id;
    const uint64_t id = tabManager_.newTab(url, opts);
    arrangeGroupedTabs();
    return id;
}

bool TabChromeController::moveToGroup(const std::vector<std::string>& carriedIds,
                                      std::string_view groupId,
                                      std::optional<std::string_view> anchorMemberChromeId,
                                      bool after,
                                      bool detaching) {
    if (!prefs_.usesTabGroups() || carriedIds.empty()) return false;
    models::TabGroup* destGroup = findTabGroup(groupId);
    if (!destGroup) return false;
    const std::string destId = destGroup->id;

    std::vector<std::string> requested = carriedIds;
    if (detaching && !requested.empty()) {
        requested.resize(1);
    }
    std::unordered_set<std::string> movingSet(requested.begin(), requested.end());
    if (anchorMemberChromeId && movingSet.contains(std::string(*anchorMemberChromeId))) {
        return false;
    }
    if (anchorMemberChromeId) {
        const Tab* anchorTab = tabManager_.findTabByChromeId(*anchorMemberChromeId);
        if (!anchorTab || anchorTab->groupId() != destId) return false;
    }

    std::vector<uint64_t> movingTabIds;
    std::unordered_set<std::string> oldGroups;
    for (const auto& t : tabManager_.tabs()) {
        if (!t || !movingSet.contains(t->chromeId())) continue;
        if (!core::TabChromeState::canJoinGroup(t->toChromeRef())) return false;
        if (t->groupId()) oldGroups.insert(*t->groupId());
        movingTabIds.push_back(t->id());
    }
    if (movingTabIds.empty()) return false;

    bool mutated = false;
    undoableMove([&]() {
        std::vector<uint64_t> remaining;
        remaining.reserve(tabManager_.tabs().size());
        for (const auto& t : tabManager_.tabs()) {
            if (t && !movingSet.contains(t->chromeId())) remaining.push_back(t->id());
        }

        size_t insertAt = remaining.size();
        if (anchorMemberChromeId) {
            for (size_t i = 0; i < remaining.size(); ++i) {
                if (const Tab* rt = tabManager_.findTab(remaining[i]); rt && rt->chromeId() == *anchorMemberChromeId) {
                    insertAt = after ? (i + 1) : i;
                    break;
                }
            }
        } else {
            for (size_t i = 0; i < remaining.size(); ++i) {
                if (const Tab* rt = tabManager_.findTab(remaining[i]); rt && rt->groupId() == destId) {
                    insertAt = i + 1;
                }
            }
        }

        for (uint64_t tid : movingTabIds) {
            if (Tab* t = tabManager_.findTab(tid)) {
                t->setGroupId(destId, 0.0);
                t->setLetGoWallUnix(std::nullopt);
            }
        }
        remaining.insert(remaining.begin() + static_cast<ptrdiff_t>(std::min(insertAt, remaining.size())),
                         movingTabIds.begin(), movingTabIds.end());
        tabManager_.reorderTabs(remaining);
        destGroup->collapsed = false;
        for (const auto& og : oldGroups) {
            if (og != destId) removeEmptyGroup(og);
        }
        arrangeGroupedTabs();
        mutated = true;
        return true;
    });
    return mutated;
}

bool TabChromeController::moveOutOfGroup(const std::vector<std::string>& carriedIds,
                                         std::optional<std::string_view> beforeLooseChromeId) {
    if (!prefs_.usesTabGroups() || carriedIds.empty()) return false;
    std::unordered_set<std::string> movingSet(carriedIds.begin(), carriedIds.end());
    std::vector<uint64_t> movingIds;
    std::unordered_set<std::string> oldGroups;
    bool anyGrouped = false;
    // Move ALL eligible carried tabs (both grouped and co-selected loose tabs) as long as >= 1 was grouped.
    for (const auto& t : tabManager_.tabs()) {
        if (!t || !movingSet.contains(t->chromeId())) continue;
        if (!core::TabChromeState::canJoinGroup(t->toChromeRef())) return false;
        movingIds.push_back(t->id());
        if (t->groupId()) {
            anyGrouped = true;
            oldGroups.insert(*t->groupId());
        }
    }
    if (movingIds.empty() || !anyGrouped) return false;

    if (beforeLooseChromeId) {
        if (movingSet.contains(std::string(*beforeLooseChromeId))) return false;
        const Tab* bt = tabManager_.findTabByChromeId(*beforeLooseChromeId);
        if (!bt || bt->isPinned() || bt->groupId().has_value()) return false;
    }

    const double nowUnix = currentUnix();
    bool mutated = false;
    undoableMove([&]() {
        std::vector<uint64_t> remaining;
        remaining.reserve(tabManager_.tabs().size());
        for (const auto& t : tabManager_.tabs()) {
            if (t && !movingSet.contains(t->chromeId())) remaining.push_back(t->id());
        }
        size_t insertAt = remaining.size();
        if (beforeLooseChromeId) {
            for (size_t i = 0; i < remaining.size(); ++i) {
                if (const Tab* rt = tabManager_.findTab(remaining[i]); rt && rt->chromeId() == *beforeLooseChromeId) {
                    insertAt = i;
                    break;
                }
            }
        }
        for (uint64_t tid : movingIds) {
            if (Tab* t = tabManager_.findTab(tid); t && t->groupId().has_value()) {
                t->setGroupId(std::nullopt, nowUnix);
            }
        }
        remaining.insert(remaining.begin() + static_cast<ptrdiff_t>(std::min(insertAt, remaining.size())),
                         movingIds.begin(), movingIds.end());
        tabManager_.reorderTabs(remaining);
        for (const auto& og : oldGroups) {
            removeEmptyGroup(og);
        }
        arrangeGroupedTabs();
        mutated = true;
        return true;
    });
    return mutated;
}

bool TabChromeController::moveLooseTabs(const std::vector<std::string>& carriedIds,
                                        std::optional<std::string_view> anchorChromeId,
                                        bool after) {
    if (carriedIds.empty()) return false;
    std::unordered_set<std::string> movingSet(carriedIds.begin(), carriedIds.end());
    if (anchorChromeId && movingSet.contains(std::string(*anchorChromeId))) {
        return false;
    }

    std::vector<uint64_t> movingIds;
    for (const auto& t : tabManager_.tabs()) {
        if (!t || !movingSet.contains(t->chromeId())) continue;
        if (t->isPinned() || t->groupId().has_value()) return false;
        movingIds.push_back(t->id());
    }
    if (movingIds.empty()) return false;

    bool mutated = false;
    undoableMove([&]() {
        std::vector<uint64_t> remaining;
        remaining.reserve(tabManager_.tabs().size());
        for (const auto& t : tabManager_.tabs()) {
            if (t && !movingSet.contains(t->chromeId())) remaining.push_back(t->id());
        }

        size_t insertAt = remaining.size();
        if (anchorChromeId) {
            bool found = false;
            for (size_t i = 0; i < remaining.size(); ++i) {
                if (const Tab* rt = tabManager_.findTab(remaining[i]); rt && rt->chromeId() == *anchorChromeId) {
                    insertAt = after ? (i + 1) : i;
                    found = true;
                    break;
                }
            }
            if (!found) return false;
        } else if (!after) {
            for (size_t i = 0; i < remaining.size(); ++i) {
                if (const Tab* rt = tabManager_.findTab(remaining[i]);
                    rt && !rt->isPinned() && !rt->groupId().has_value()) {
                    insertAt = i;
                    break;
                }
            }
        }

        remaining.insert(remaining.begin() + static_cast<ptrdiff_t>(std::min(insertAt, remaining.size())),
                         movingIds.begin(), movingIds.end());
        tabManager_.reorderTabs(remaining);
        arrangeGroupedTabs();
        mutated = true;
        return true;
    });
    return mutated;
}

bool TabChromeController::arrangeGroupedTabs() {
    std::vector<uint64_t> before;
    before.reserve(tabManager_.tabs().size());
    for (const auto& t : tabManager_.tabs()) {
        if (t) before.push_back(t->id());
    }
    reorderAllTabsStable();
    if (before.size() != tabManager_.tabs().size()) return true;
    for (size_t i = 0; i < before.size(); ++i) {
        if (tabManager_.tabs()[i]->id() != before[i]) return true;
    }
    return false;
}

std::vector<uint64_t> TabChromeController::visibleTabIdsInGroup(std::string_view groupId) const {
    const models::TabGroup* g = findTabGroup(groupId);
    if (!g) return {};
    std::vector<uint64_t> out;
    if (g->collapsed) {
        if (const Tab* act = tabManager_.activeTab(); act && act->groupId() == g->id) {
            out.push_back(act->id());
        }
        return out;
    }
    for (const auto& t : tabManager_.tabs()) {
        if (t && t->groupId() == g->id && !t->isPairedOff()) {
            out.push_back(t->id());
        }
    }
    return out;
}

bool TabChromeController::putsAway(const Tab& tab) const noexcept {
    if (!prefs_.usesTabGroups() || !tab.groupId().has_value() || !findTabGroup(*tab.groupId())) {
        return false;
    }
    if (tab.isAsleep() || tab.isBlank() || tab.isBench() || tab.url().empty()) return false;
    if (tab.putAwayAt().has_value() && Tab::samePage(*tab.putAwayAt(), tab.url())) return false;
    return true;
}

void TabChromeController::leave(uint64_t tabId) {
    const Tab* leaving = tabManager_.findTab(tabId);
    const std::string leavingChrome = leaving ? leaving->chromeId() : "";
    const bool leavingPrivate = leaving ? leaving->isPrivate() : false;
    std::vector<uint64_t> looseAwake;
    std::vector<uint64_t> allAwake;
    std::vector<std::string> awakeChromeRow;
    for (const auto& t : tabManager_.tabs()) {
        if (!t || t->id() == tabId || t->isAsleep()) continue;
        allAwake.push_back(t->id());
        if (!t->isPairedOff()) awakeChromeRow.push_back(t->chromeId());
        if (!t->isPinned()) looseAwake.push_back(t->id());
    }
    if (prefs_.closeGoesBack()) {
        if (const auto last = switcher_.lastLeft(awakeChromeRow, leavingChrome)) {
            if (const Tab* bt = tabManager_.findTabByChromeId(*last); bt && !bt->isAsleep()) {
                tabManager_.selectTab(bt->id());
                return;
            }
        }
    }
    const auto& pool = !looseAwake.empty() ? looseAwake : allAwake;
    if (!pool.empty()) {
        uint64_t bestId = pool.front();
        double bestTouched = -1.0;
        for (uint64_t candId : pool) {
            if (const Tab* ct = tabManager_.findTab(candId); ct && ct->touchedWallUnix() >= bestTouched) {
                bestTouched = ct->touchedWallUnix();
                bestId = candId;
            }
        }
        tabManager_.selectTab(bestId);
        return;
    }
    tabManager_.newTab("", {.select = true, .isPrivate = leavingPrivate});
}

std::optional<uint64_t> TabChromeController::pickBeforeTab(uint64_t closingId, bool awakeOnly) const {
    const Tab* closing = tabManager_.findTab(closingId);
    if (!closing) return std::nullopt;
    const auto row = core::TabChromeState::tabBeforeCandidates(chromeRefs(), awakeOnly);
    if (const auto last = switcher_.lastLeft(row, closing->chromeId())) {
        if (const Tab* bt = tabManager_.findTabByChromeId(*last)) {
            if (prefs_.closeGoesBack() || !closing->isWeb() || bt->id() == closing->openerTabId()) {
                return bt->id();
            }
        }
    }
    return std::nullopt;
}

void TabChromeController::rememberGhost(const Tab& tab, size_t index, std::string_view batchId, std::string_view kind) {
    if (tab.isPrivate() || (tab.url().empty() && !tab.internalPage().has_value())) return;
    TabManager::ClosedTabGhost g;
    g.url = tab.internalPage() ? tab.internalPage()->url : tab.url();
    g.title = tab.title();
    g.index = index;
    g.groupId = tab.groupId();
    g.pinId = tab.pinId();
    g.pinTitle = tab.pinTitle();
    g.pinLetter = tab.pinLetter();
    g.pinListed = tab.pinListed();
    g.pinFolder = tab.pinFolder();
    g.pinHomeUrl = tab.pinHomeUrl();
    g.pinEverywhere = tab.pinEverywhere();
    g.customName = tab.customName();
    g.isMuted = tab.isMuted();
    g.keepsake = tab.keepsake();
    g.wasChromeId = tab.chromeId();
    g.partnerChromeId = tab.pairId();
    g.batchId = std::string(batchId);
    g.kind = std::string(kind);
    g.closedUnix = currentUnix();
    tabManager_.pushClosedGhost(std::move(g));

    std::unordered_set<std::string> keptGroups;
    for (const auto& ghost : tabManager_.closedTabGhosts()) {
        if (ghost.groupId) keptGroups.insert(*ghost.groupId);
    }
    for (auto it = closedGroups_.begin(); it != closedGroups_.end();) {
        if (!keptGroups.contains(it->first)) it = closedGroups_.erase(it);
        else ++it;
    }

    lastMove_.reset();
    lastUndoKind_ = UndoKind::Close;
}

void TabChromeController::keepEmpty(uint64_t tabId, const std::optional<std::string>& prevGroup) {
    const auto idxOpt = tabManager_.indexOf(tabId);
    if (!idxOpt) return;
    const Tab* tab = tabManager_.findTab(tabId);
    if (!tab) return;
    if (tab->isBlank()) {
        removeEmptyGroup(prevGroup);
        tabManager_.selectTab(tabId);
        return;
    }
    tabManager_.replaceTabWithBlank(*idxOpt, true);
    removeEmptyGroup(prevGroup);
}

bool TabChromeController::closeTab(uint64_t tabId) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab) return false;
    const bool wasActive = (tabManager_.activeTabId() == tabId);

    if (tab->isPinned()) {
        std::optional<std::string> home;
        if (prefs_.pinsGoHome() || prefs_.pinsPeek()) {
            home = tab->pinHomeUrl();
        }
        tabManager_.restTab(tabId, home);
        if (wasActive) leave(tabId);
        return true;
    }

    if (putsAway(*tab)) {
        tab->setPutAwayAt(tab->url());
        tabManager_.restTab(tabId);
        if (wasActive) leave(tabId);
        return true;
    }

    return closeRaw(tabId);
}

bool TabChromeController::closeRaw(uint64_t tabId) {
    Tab* tab = tabManager_.findTab(tabId);
    if (!tab) return false;
    if (tab->isPinned()) {
        return closeTab(tabId);
    }

    const auto idxOpt = tabManager_.indexOf(tabId);
    if (!idxOpt) return false;
    const size_t idx = *idxOpt;
    const bool wasActive = (tabManager_.activeTabId() == tabId);
    const std::string batchId = activeBatchId_.value_or("");
    const std::string kind = activeBatchKind_.value_or("single");
    const auto prevGroup = tab->groupId();

    const auto& tabs = tabManager_.tabs();
    if (tabs.size() == 1) {
        if (tab->isBlank()) {
            if (prefs_.keepWindowAfterLast()) {
                keepEmpty(tabId, prevGroup);
                return true;
            }
            tabManager_.removeTabRow(tabId, true);
            return true;
        }
        rememberGhost(*tab, 0, batchId, kind);
        tabManager_.replaceTabWithBlank(0, true);
        removeEmptyGroup(prevGroup);
        return true;
    }

    const bool besideGroups = prefs_.usesTabGroups() && std::any_of(tabs.begin(), tabs.end(), [&](const auto& t) {
        return t && t->id() != tabId && !t->isPinned() && t->groupId() && findTabGroup(*t->groupId()) != nullptr;
    });
    const bool onlyPinsBeside = std::none_of(tabs.begin(), tabs.end(), [&](const auto& t) {
        return t && t->id() != tabId && !t->isPinned();
    });
    auto isKept = [&](const Tab& t) {
        return t.isPinned() || (t.groupId().has_value() && findTabGroup(*t.groupId()) != nullptr);
    };
    const bool onlyKept = besideGroups && !isKept(*tab) && std::none_of(tabs.begin(), tabs.end(), [&](const auto& t) {
        return t && t->id() != tabId && !isKept(*t);
    });
    const bool backToPin = tab->isBlank() && !besideGroups && onlyPinsBeside &&
                           std::any_of(tabs.begin(), tabs.end(), [&](const auto& t) {
                               return t && t->id() != tabId && t->isPinned() && !t->isAsleep();
                           });

    if (wasActive && ((prefs_.newTabAfterLast() && !backToPin && onlyPinsBeside) || onlyKept)) {
        if (tab->isBlank()) {
            if (besideGroups || prefs_.keepWindowAfterLast()) {
                keepEmpty(tabId, prevGroup);
            } else {
                tabManager_.removeTabRow(tabId, true);
            }
            return true;
        }
        rememberGhost(*tab, idx, batchId, kind);
        tabManager_.replaceTabWithBlank(idx, true);
        removeEmptyGroup(prevGroup);
        return true;
    }

    const bool onlyAsleepPinsBeside = !besideGroups && std::none_of(tabs.begin(), tabs.end(), [&](const auto& t) {
        return t && t->id() != tabId && (!t->isPinned() || !t->isAsleep());
    });
    if (wasActive && tab->isBlank() && onlyAsleepPinsBeside) {
        if (prefs_.keepWindowAfterLast()) {
            keepEmpty(tabId, prevGroup);
            return true;
        }
        tabManager_.removeTabRow(tabId, false);
        tabManager_.emitLastTabClosedEmpty();
        return true;
    }

    const auto beforeCandidate = wasActive ? pickBeforeTab(tabId, true) : std::nullopt;
    rememberGhost(*tab, idx, batchId, kind);
    tabManager_.removeTabRow(tabId, false);
    removeEmptyGroup(prevGroup);

    if (tabManager_.tabs().empty()) {
        tabManager_.emitLastTabClosedEmpty();
        return true;
    }

    if (wasActive) {
        std::optional<uint64_t> nextId;
        if (backToPin) {
            for (const auto& t : tabManager_.tabs()) {
                if (t && t->isPinned() && !t->isAsleep()) {
                    nextId = t->id();
                    break;
                }
            }
        }
        if (!nextId && beforeCandidate && tabManager_.findTab(*beforeCandidate)) {
            nextId = *beforeCandidate;
        }
        if (!nextId) {
            const size_t clamped = std::min(idx, tabManager_.tabs().size() - 1);
            nextId = tabManager_.tabs()[clamped]->id();
        }
        tabManager_.selectTab(*nextId);
    }
    return true;
}

bool TabChromeController::closeTabsBatch(const std::vector<uint64_t>& ids,
                                         std::string_view kind,
                                         bool createBlankIfClearing) {
    if (ids.empty()) return false;
    std::vector<uint64_t> inactive;
    std::vector<uint64_t> visible;
    for (uint64_t id : ids) {
        if (tabManager_.isTabOnScreen(id)) visible.push_back(id);
        else inactive.push_back(id);
    }

    const std::string batchUuid = core::TabSessionCodec::newUuid();
    activeBatchId_ = batchUuid;
    activeBatchKind_ = std::string(kind);
    if (const Tab* act = tabManager_.activeTab()) activeBatchWasChromeId_ = act->chromeId();
    else activeBatchWasChromeId_.reset();

    // Close inactive BEFORE creating blank on clearTabs (`Browser.swift:5864-5874` parity).
    for (uint64_t id : inactive) closeRaw(id);

    if (createBlankIfClearing && !visible.empty()) {
        bool singleVisibleBlank = (visible.size() == 1 && tabManager_.findTab(visible[0]) && tabManager_.findTab(visible[0])->isBlank());
        if (!singleVisibleBlank) {
            const uint64_t blankId = tabManager_.newTab("", {.select = true});
            lastClear_ = BatchClearInfo{batchUuid, blankId};
        }
    }

    for (uint64_t id : visible) closeRaw(id);

    auto& ghosts = tabManager_.mutableClosedGhosts();
    for (auto it = ghosts.rbegin(); it != ghosts.rend(); ++it) {
        if (it->batchId == batchUuid) {
            if (activeBatchWasChromeId_ && it->wasChromeId == *activeBatchWasChromeId_) {
                it->front = true;
                break;
            }
        }
    }

    activeBatchId_.reset();
    activeBatchKind_.reset();
    activeBatchWasChromeId_.reset();
    return true;
}

bool TabChromeController::closeTabGroup(std::string_view groupId) {
    const models::TabGroup* g = findTabGroup(groupId);
    if (!g) return false;
    size_t gIdx = 0;
    for (size_t i = 0; i < tabGroups_.size(); ++i) {
        if (tabGroups_[i].id == g->id) {
            gIdx = i;
            break;
        }
    }
    closedGroups_[g->id] = ClosedGroupRecord{*g, gIdx};

    std::vector<uint64_t> members;
    for (const auto& t : tabManager_.tabs()) {
        if (t && t->groupId() == g->id) members.push_back(t->id());
    }
    if (members.empty()) {
        removeEmptyGroup(g->id);
        return true;
    }
    return closeTabsBatch(members, "group");
}

bool TabChromeController::clearTabs() {
    std::vector<uint64_t> going;
    for (const auto& t : tabManager_.tabs()) {
        if (t && !t->isPinned() && !t->isBench() && !t->groupId().has_value()) {
            going.push_back(t->id());
        }
    }
    if (going.empty()) return false;
    const bool singleBlankOnly = (going.size() == 1 && tabManager_.findTab(going[0]) && tabManager_.findTab(going[0])->isBlank());
    if (singleBlankOnly) return false;
    return closeTabsBatch(going, "clear", true);
}

bool TabChromeController::closeTabsBelow(uint64_t tabId) {
    const auto idxOpt = tabManager_.indexOf(tabId);
    if (!idxOpt) return false;
    std::vector<uint64_t> going;
    bool activeGoing = false;
    for (size_t i = *idxOpt + 1; i < tabManager_.tabs().size(); ++i) {
        const Tab* t = tabManager_.tabs()[i].get();
        if (t && !t->isPinned()) {
            going.push_back(t->id());
            if (t->id() == tabManager_.activeTabId()) activeGoing = true;
        }
    }
    if (going.empty()) return false;
    if (activeGoing) tabManager_.selectTab(tabId);

    std::unordered_set<std::string> goingSet;
    for (uint64_t id : going) {
        if (const Tab* t = tabManager_.findTab(id)) goingSet.insert(t->chromeId());
    }
    for (size_t i = 0; i < tabGroups_.size(); ++i) {
        bool anyLeft = false;
        bool anyGoing = false;
        for (const auto& t : tabManager_.tabs()) {
            if (t && t->groupId() == tabGroups_[i].id) {
                if (goingSet.contains(t->chromeId())) anyGoing = true;
                else anyLeft = true;
            }
        }
        if (anyGoing && !anyLeft) {
            closedGroups_[tabGroups_[i].id] = ClosedGroupRecord{tabGroups_[i], i};
        }
    }
    return closeTabsBatch(going, "below");
}

bool TabChromeController::renameTab(uint64_t tabId, std::string_view newTitle) {
    Tab* t = tabManager_.findTab(tabId);
    if (!t) return false;
    size_t start = 0;
    size_t end = newTitle.size();
    while (start < end && std::isspace(static_cast<unsigned char>(newTitle[start]))) ++start;
    while (end > start && std::isspace(static_cast<unsigned char>(newTitle[end - 1]))) --end;
    const std::string trimmed(newTitle.substr(start, end - start));

    if (trimmed.empty()) {
        if (!t->customName().has_value()) return false;
        t->setCustomName(std::nullopt);
    } else if (!t->customName().has_value() && trimmed == t->title()) {
        return false;
    } else {
        t->setCustomName(trimmed);
    }
    if (t->isPinned()) {
        t->setPin(t->pinId(), trimmed, t->pinHomeUrl());
        saveSpacePins(true);
    }
    tabManager_.notifyTabUpdatedPublic(*t);
    return true;
}

uint64_t TabChromeController::duplicateTab(uint64_t tabId) {
    const Tab* src = tabManager_.findTab(tabId);
    if (!src) return 0;
    const auto idxOpt = tabManager_.indexOf(tabId);
    const std::string url = src->internalPage() ? src->internalPage()->url : src->url();
    NewTabOptions opts;
    opts.select = true;
    opts.isPrivate = src->isPrivate();
    opts.openerTabId = src->id();
    opts.groupId = src->groupId();
    if (idxOpt) {
        opts.insertIndex = *idxOpt + 1;
    }
    const uint64_t nid = tabManager_.newTab(url, opts);
    if (nid != 0) {
        arrangeGroupedTabs();
    }
    return nid;
}

bool TabChromeController::closeOtherTabs(uint64_t anchorTabId) {
    const Tab* anchor = tabManager_.findTab(anchorTabId);
    if (!anchor) return false;

    std::unordered_set<std::string> keepChromeIds;
    if (!selectedChromeIds_.empty() && selectedChromeIds_.contains(anchor->chromeId())) {
        keepChromeIds = selectedChromeIds_;
    } else {
        keepChromeIds.insert(anchor->chromeId());
    }

    std::vector<uint64_t> going;
    bool activeGoing = false;
    for (const auto& t : tabManager_.tabs()) {
        if (t && !t->isPinned() && !keepChromeIds.contains(t->chromeId())) {
            going.push_back(t->id());
            if (t->id() == tabManager_.activeTabId()) activeGoing = true;
        }
    }
    if (going.empty()) return false;
    if (activeGoing) tabManager_.selectTab(anchorTabId);

    std::unordered_set<std::string> goingSet;
    for (uint64_t id : going) {
        if (const Tab* t = tabManager_.findTab(id)) goingSet.insert(t->chromeId());
    }
    for (size_t i = 0; i < tabGroups_.size(); ++i) {
        bool anyLeft = false;
        bool anyGoing = false;
        for (const auto& t : tabManager_.tabs()) {
            if (t && t->groupId() == tabGroups_[i].id) {
                if (goingSet.contains(t->chromeId())) anyGoing = true;
                else anyLeft = true;
            }
        }
        if (anyGoing && !anyLeft) {
            closedGroups_[tabGroups_[i].id] = ClosedGroupRecord{tabGroups_[i], i};
        }
    }
    clearSelection();
    return closeTabsBatch(going, "others");
}

bool TabChromeController::closePickedTabs() {
    const auto picked = pickedChromeIds();
    if (picked.empty()) return false;
    std::vector<uint64_t> pinsOrPutAway;
    std::vector<uint64_t> rawClosing;
    for (const auto& cid : picked) {
        if (const Tab* t = tabManager_.findTabByChromeId(cid)) {
            if (t->isPinned() || putsAway(*t)) pinsOrPutAway.push_back(t->id());
            else rawClosing.push_back(t->id());
        }
    }
    clearSelection();
    bool any = false;
    for (uint64_t id : pinsOrPutAway) any |= closeTab(id);
    if (!rawClosing.empty()) {
        any |= closeTabsBatch(rawClosing, "picked");
    }
    return any;
}

bool TabChromeController::reopenBatch(std::string_view batchId) {
    auto& ghosts = tabManager_.mutableClosedGhosts();
    std::vector<TabManager::ClosedTabGhost> members;
    for (auto it = ghosts.begin(); it != ghosts.end();) {
        if (it->batchId == batchId) {
            members.push_back(std::move(*it));
            it = ghosts.erase(it);
        } else {
            ++it;
        }
    }
    if (members.empty()) return false;

    uint64_t frontTabId = 0;
    for (auto it = members.rbegin(); it != members.rend(); ++it) {
        const auto& g = *it;
        if (g.groupId && !findTabGroup(*g.groupId)) {
            if (auto cgIt = closedGroups_.find(*g.groupId); cgIt != closedGroups_.end()) {
                models::TabGroup restored = cgIt->second.group;
                restored.collapsed = false;
                const size_t at = std::min(cgIt->second.index, tabGroups_.size());
                tabGroups_.insert(tabGroups_.begin() + static_cast<ptrdiff_t>(at), std::move(restored));
                closedGroups_.erase(cgIt);
            }
        }
        if (const auto ip = core::InternalPage::parse(g.url)) {
            bool alreadyOpen = false;
            for (const auto& t : tabManager_.tabs()) {
                if (t && !t->isPrivate() && t->internalPage() && t->internalPage()->kind == ip->kindSlug()) {
                    alreadyOpen = true;
                    break;
                }
            }
            if (alreadyOpen) continue;
        }
        RestoreTabOptions ro;
        ro.customName = g.customName;
        ro.pinId = g.pinId;
        ro.pinTitle = g.pinTitle;
        ro.pinLetter = g.pinLetter;
        ro.pinListed = g.pinListed;
        ro.pinEverywhere = g.pinEverywhere;
        ro.pinFolder = g.pinFolder;
        ro.groupId = g.groupId;
        ro.isMuted = g.isMuted;
        ro.keepsake = g.keepsake;
        ro.insertIndex = g.index;
        ro.wakeNow = false;
        const uint64_t nid = tabManager_.restoreTab(g.url, g.title, ro);
        if (g.front) frontTabId = nid;
    }

    if (frontTabId != 0) {
        tabManager_.selectTab(frontTabId);
    }
    if (lastClear_ && lastClear_->batchId == batchId && lastClear_->blankTabId != 0) {
        const uint64_t blankId = lastClear_->blankTabId;
        if (const Tab* bt = tabManager_.findTab(blankId);
            bt && bt->isBlank() && !bt->hasUnsavedDraft() && bt->id() != tabManager_.activeTabId()) {
            tabManager_.removeTabRow(blankId, false);
        }
        lastClear_.reset();
    }
    arrangeGroupedTabs();
    return true;
}

bool TabChromeController::restoreSingleGhost(TabManager::ClosedTabGhost g) {
    if (const auto ip = core::InternalPage::parse(g.url)) {
        for (const auto& t : tabManager_.tabs()) {
            if (t && !t->isPrivate() && t->internalPage() && t->internalPage()->kind == ip->kindSlug()) {
                tabManager_.selectTab(t->id());
                return true;
            }
        }
    }
    if (g.groupId && !findTabGroup(*g.groupId)) {
        if (auto cgIt = closedGroups_.find(*g.groupId); cgIt != closedGroups_.end()) {
            models::TabGroup restored = cgIt->second.group;
            restored.collapsed = false;
            const size_t at = std::min(cgIt->second.index, tabGroups_.size());
            tabGroups_.insert(tabGroups_.begin() + static_cast<ptrdiff_t>(at), std::move(restored));
            closedGroups_.erase(cgIt);
        }
    }
    RestoreTabOptions ro;
    ro.customName = g.customName;
    ro.pinId = g.pinId;
    ro.pinTitle = g.pinTitle;
    ro.pinLetter = g.pinLetter;
    ro.pinListed = g.pinListed;
    ro.pinEverywhere = g.pinEverywhere;
    ro.pinFolder = g.pinFolder;
    ro.groupId = g.groupId;
    ro.isMuted = g.isMuted;
    ro.keepsake = g.keepsake;
    ro.insertIndex = g.index;
    ro.wakeNow = true;
    const uint64_t id = tabManager_.restoreTab(g.url, g.title, ro);
    arrangeGroupedTabs();
    return id != 0;
}

bool TabChromeController::reopen() {
    auto& ghosts = tabManager_.mutableClosedGhosts();
    if (ghosts.empty()) return false;
    if (hooks_.externalLastClosedUnix) {
        if (const auto ext = hooks_.externalLastClosedUnix(); ext && *ext > ghosts.back().closedUnix) {
            return false;
        }
    }
    if (!ghosts.back().batchId.empty()) {
        const std::string bid = ghosts.back().batchId;
        return reopenBatch(bid);
    }

    TabManager::ClosedTabGhost g = std::move(ghosts.back());
    ghosts.pop_back();
    return restoreSingleGhost(std::move(g));
}

bool TabChromeController::reopenGhostAt(size_t displayIndexFromNewest) {
    auto& ghosts = tabManager_.mutableClosedGhosts();
    if (displayIndexFromNewest >= ghosts.size()) return false;
    const size_t rawIndex = ghosts.size() - 1 - displayIndexFromNewest;
    if (!ghosts[rawIndex].batchId.empty()) {
        const std::string bid = ghosts[rawIndex].batchId;
        return reopenBatch(bid);
    }
    TabManager::ClosedTabGhost g = std::move(ghosts[rawIndex]);
    ghosts.erase(ghosts.begin() + static_cast<ptrdiff_t>(rawIndex));
    return restoreSingleGhost(std::move(g));
}

std::optional<double> TabChromeController::closeAfterSeconds() const {
    const auto base = prefs_.tabLife();
    double interval = 0.0;
    switch (base) {
    case design::TabLife::Never: return std::nullopt;
    case design::TabLife::HalfDay: interval = 12.0 * 3600.0; break;
    case design::TabLife::Day: interval = 24.0 * 3600.0; break;
    case design::TabLife::Week: interval = 7.0 * 24.0 * 3600.0; break;
    case design::TabLife::Month: interval = 30.0 * 24.0 * 3600.0; break;
    }
    if (const auto ov = prefs_.store().getDouble("close.after"); ov.has_value() && *ov > 0.0) {
        return *ov;
    }
    return interval;
}

std::optional<std::string> TabChromeController::staysReason(const Tab& tab) const {
    if (tabManager_.isTabOnScreen(tab.id())) return "on screen";
    if (hooks_.isTwinOnScreen && hooks_.isTwinOnScreen(tab)) return "on screen in another window";
    if (tab.isPinned()) return "pinned";
    if (tab.customName().has_value() && !tab.customName()->empty()) return "named";
    if (tab.groupId().has_value()) return "in a group";
    if (tab.isPrivate()) return "private";
    if (tab.isBench()) return "a bench tab";
    if (tab.isBlank()) return "blank";

    const SleepTabState st = tab.toSleepState(false, false, false, false, tab.isBench());
    if (st.devToolsOpen) return "developer tools open";
    if (prefs_.keepsSitesAwake() && !tab.isPrivate()) {
        const std::string h = hostOf(tab.url());
        if (!h.empty()) {
            const auto& awake = prefs_.awakeSites();
            if (std::find(awake.begin(), awake.end(), h) != awake.end()) {
                return "kept awake";
            }
        }
    }
    if (tab.isNoisy()) return "playing audio";
    if (st.floatingVideo) return "floating video";
    if (st.cameraOrMicActive) return "camera or mic active";
    if (st.screenRecording) return "screen recording";
    if (st.downloading) return "downloading";
    if (st.pendingDialog) return "dialog open";

    if (const Tab* act = tabManager_.activeTab(); act && act->openerTabId() == tab.id()) {
        return "the page on screen came from it";
    }
    return std::nullopt;
}

void TabChromeController::archiveAndCloseTab(uint64_t tabId, bool isParked) {
    const Tab* tab = tabManager_.findTab(tabId);
    if (!tab) return;
    if (archive_ && !tab->isPrivate() && tab->isWeb() && sameSchemeHttpOrFile(tab->url())) {
        const std::string archivedTitle = !tab->title().empty() ? tab->title() : tab->label();
        archive_->add(tab->url(), archivedTitle, currentUnix());
    }
    if (isParked && hooks_.closeParkedTab) {
        hooks_.closeParkedTab(tabId);
    } else {
        // Auto-close archives instead of pushing a Reopen Closed Tab ghost, while cleaning up empty groups.
        const auto prevGroup = tab->groupId();
        const bool wasActive = (tabManager_.activeTabId() == tabId);
        leave(tabId);
        const auto nextSel = wasActive ? pickBeforeTab(tabId, false) : std::nullopt;
        tabManager_.removeTabRow(tabId, false);
        removeEmptyGroup(prevGroup);
        if (wasActive && !tabManager_.tabs().empty()) {
            tabManager_.selectTab(nextSel ? *nextSel : tabManager_.tabs().front()->id());
        }
    }
}

void TabChromeController::sweepAutoClose(std::function<void()> onDone) {
    const auto waitOpt = closeAfterSeconds();
    if (!waitOpt.has_value()) {
        if (onDone) onDone();
        return;
    }
    const double waitSec = *waitOpt;
    const double nowUnix = currentUnix();
    const double since = nowUnix - waitSec;

    std::vector<uint64_t> activeCands;
    for (const auto& t : tabManager_.tabs()) {
        if (!t) continue;
        if (t->leftSinceWallUnix() <= since && !staysReason(*t).has_value()) {
            activeCands.push_back(t->id());
        }
    }

    std::unordered_set<uint64_t> candSet(activeCands.begin(), activeCands.end());
    std::vector<std::vector<uint64_t>> batches;
    std::unordered_set<uint64_t> visited;
    for (uint64_t id : activeCands) {
        if (visited.contains(id)) continue;
        const Tab* t = tabManager_.findTab(id);
        if (!t) continue;
        std::vector<uint64_t> group = {id};
        visited.insert(id);
        if (t->pairId().has_value()) {
            if (const Tab* partner = tabManager_.findTabByChromeId(*t->pairId())) {
                if (!candSet.contains(partner->id())) continue;
                group.push_back(partner->id());
                visited.insert(partner->id());
            }
        }
        batches.push_back(std::move(group));
    }

    auto processNext = std::make_shared<std::function<void(size_t)>>();
    auto life = alive_;
    *processNext = [this, life, batches = std::move(batches), onDone = std::move(onDone), processNext](size_t idx) {
        if (!*life || retired_) return;
        if (idx >= batches.size()) {
            if (archive_) archive_->save(false);
            if (onDone) onDone();
            return;
        }
        const auto& pairIds = batches[idx];
        auto checkMember = std::make_shared<std::function<void(size_t)>>();
        *checkMember = [this, life, pairIds, idx, processNext, checkMember](size_t mIdx) {
            if (!*life || retired_) return;
            if (mIdx >= pairIds.size()) {
                const auto curWait = closeAfterSeconds();
                if (!curWait.has_value()) {
                    (*processNext)(idx + 1);
                    return;
                }
                const double recheckSince = currentUnix() - *curWait;
                for (uint64_t tid : pairIds) {
                    const Tab* t = tabManager_.findTab(tid);
                    if (!t || t->leftSinceWallUnix() > recheckSince || staysReason(*t).has_value()) {
                        (*processNext)(idx + 1);
                        return;
                    }
                }
                for (uint64_t tid : pairIds) {
                    archiveAndCloseTab(tid, false);
                }
                (*processNext)(idx + 1);
                return;
            }
            tabManager_.checkUnsavedDraftAsync(pairIds[mIdx], [life, mIdx, idx, processNext, checkMember](bool hasDraft) {
                if (!*life) return;
                if (hasDraft) {
                    (*processNext)(idx + 1);
                    return;
                }
                (*checkMember)(mIdx + 1);
            });
        };
        (*checkMember)(0);
    };
    (*processNext)(0);
}

void TabChromeController::tick(double nowSeconds) {
    if (lastTickNow_ > 0.0 && nowSeconds > lastTickNow_) {
        const double dt = std::min(1.0, nowSeconds - lastTickNow_);
        switcher_.tick(dt);
    }
    lastTickNow_ = nowSeconds;
    if (lastAutoCloseCheck_ <= 0.0 || nowSeconds - lastAutoCloseCheck_ >= 60.0) {
        lastAutoCloseCheck_ = nowSeconds;
        sweepAutoClose();
    }
}

} // namespace search::engine
