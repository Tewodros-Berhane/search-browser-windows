#include "engine/OmniboxController.hpp"
#include "core/Address.hpp"
#include "core/Fuzzy.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace search::engine {

namespace {

int tabOfferScore(const Tab& tab, const std::string& wholeLower, const std::vector<std::string>& words) {
    if (words.empty()) return 0;
    const std::string titleLower = core::Fuzzy::toLowerAscii(tab.label());
    const std::string prettyAddr = core::Address::pretty(tab.url());
    const std::string addrLower = core::Fuzzy::toLowerAscii(prettyAddr);

    if (titleLower.starts_with(wholeLower) || addrLower.starts_with(wholeLower)) return 3;

    const std::string combined = titleLower + " " + addrLower;
    std::vector<std::string_view> parts;
    size_t i = 0;
    while (i < combined.size()) {
        while (i < combined.size() && !std::isalnum(static_cast<unsigned char>(combined[i]))) ++i;
        if (i >= combined.size()) break;
        size_t j = i;
        while (j < combined.size() && std::isalnum(static_cast<unsigned char>(combined[j]))) ++j;
        parts.emplace_back(combined.data() + i, j - i);
        i = j;
    }

    bool allPrefix = true;
    for (const auto& w : words) {
        bool hit = false;
        for (const auto part : parts) {
            if (part.starts_with(w)) {
                hit = true;
                break;
            }
        }
        if (!hit) {
            allPrefix = false;
            break;
        }
    }
    if (allPrefix) return 2;

    if (wholeLower.size() >= 2) {
        bool allContain = true;
        for (const auto& w : words) {
            if (combined.find(w) == std::string::npos) {
                allContain = false;
                break;
            }
        }
        if (allContain) return 1;
    }
    return 0;
}

OmniboxOffer commandToOffer(const core::AddressCommand& cmd) {
    OmniboxOffer o;
    o.kind = OmniboxOffer::Kind::Command;
    o.key = cmd.title;
    o.title = cmd.shortcut;
    o.url = cmd.internalUrl();
    o.shortcut = cmd.shortcut;
    o.command = cmd;
    return o;
}

std::string offerDedupId(const OmniboxOffer& o) {
    if (o.kind == OmniboxOffer::Kind::Command && o.command) return "cmd:" + o.command->id;
    if (!o.url.empty() && core::History::isWeb(o.url)) return core::History::identity(o.url);
    return o.url.empty() ? o.key : o.url;
}

} // namespace

OmniboxController::OmniboxController(core::Preferences& prefs,
                                     TabManager& tabs,
                                     core::History* history,
                                     core::Bookmarks* bookmarks,
                                     core::SiteSearch* siteSearch)
    : prefs_(prefs),
      tabs_(tabs),
      history_(history),
      bookmarks_(bookmarks),
      siteSearch_(siteSearch),
      suggester_(std::make_unique<core::EngineSuggester>()) {}

OmniboxController::~OmniboxController() {
    if (alive_) *alive_ = false;
    if (suggester_) suggester_->stop();
}

void OmniboxController::setOnAsyncUpdated(std::function<void()> cb) {
    onAsyncUpdated_ = std::move(cb);
}

void OmniboxController::setUiDispatcher(std::function<void(std::function<void()>)> dispatch) {
    uiDispatch_ = std::move(dispatch);
}

OmniboxController::FieldMode OmniboxController::mode() const noexcept {
    if (summoning_) return FieldMode::Switcher;
    if (launching_) return FieldMode::NewTab;
    const Tab* active = tabs_.activeTab();
    if (!editing_ && active && active->isBlank()) return FieldMode::Blank;
    return FieldMode::ThisTab;
}

bool OmniboxController::isShowing() const noexcept {
    const Tab* active = tabs_.activeTab();
    return editing_ || (active && active->isBlank());
}

bool OmniboxController::isOverlay() const noexcept {
    return editing_;
}

std::string OmniboxController::placeholder() const {
    if (siteChip_) return "Search " + siteChip_->name;
    if (inlineEdit_) return "Enter a web address";
    switch (mode()) {
    case FieldMode::Blank: return "Enter a web address";
    case FieldMode::NewTab: return "New tab: enter a web address";
    case FieldMode::ThisTab: return "This tab: enter a web address";
    case FieldMode::Switcher: return "Switch to an open tab";
    }
    return "Enter a web address";
}

void OmniboxController::openBlank() {
    editing_ = false;
    inlineEdit_ = false;
    launching_ = false;
    summoning_ = false;
    siteChip_.reset();
    siteOffer_.reset();
    picked_.reset();
    pickedByTyping_ = false;
    ending_.reset();
    typed_.clear();
    rebuildOffers(false);
}

void OmniboxController::openThisTab(bool inlineEdit, std::string_view prefill) {
    const Tab* active = tabs_.activeTab();
    if (!inlineEdit && prefill.empty() && active && active->isBlank()) {
        openBlank();
        return;
    }
    editing_ = true;
    inlineEdit_ = inlineEdit;
    launching_ = false;
    summoning_ = false;
    siteChip_.reset();
    siteOffer_.reset();
    picked_.reset();
    pickedByTyping_ = false;
    ending_.reset();
    if (!prefill.empty()) {
        typed_ = std::string(prefill);
    } else if (active && !active->url().empty()) {
        if (auto p = core::Address::parseUrl(active->url()); p && !p->userinfo.empty()) {
            p->userinfo.clear();
            typed_ = core::Address::editable(core::Address::buildUrl(*p));
        } else {
            typed_ = core::Address::editable(active->url());
        }
    } else if (active && active->internalPage()) {
        typed_ = active->internalPage()->url;
    } else {
        typed_.clear();
    }
    rebuildOffers(false);
}

void OmniboxController::toggleNewTab() {
    if (launching_) {
        launchDraft_ = typed_;
        dismiss();
        return;
    }
    if (!prefs_.floatingNewTab()) {
        tabs_.newTab();
        openBlank();
        return;
    }
    editing_ = true;
    inlineEdit_ = false;
    launching_ = true;
    summoning_ = false;
    siteChip_.reset();
    siteOffer_.reset();
    picked_.reset();
    pickedByTyping_ = false;
    ending_.reset();
    typed_ = launchDraft_;
    rebuildOffers(false);
}

void OmniboxController::toggleSwitcher() {
    if (summoning_) {
        dismiss();
        return;
    }
    editing_ = true;
    inlineEdit_ = false;
    launching_ = false;
    summoning_ = true;
    siteChip_.reset();
    siteOffer_.reset();
    picked_.reset();
    pickedByTyping_ = false;
    ending_.reset();
    typed_.clear();
    rebuildOffers(false);
}

void OmniboxController::dismiss() {
    if (suggester_) suggester_->stop();
    if (launching_) launchDraft_ = typed_;
    editing_ = false;
    inlineEdit_ = false;
    launching_ = false;
    summoning_ = false;
    siteChip_.reset();
    siteOffer_.reset();
    picked_.reset();
    pickedByTyping_ = false;
    ending_.reset();
    offers_.clear();
    engineWords_.clear();
    switcherNote_.clear();
}

void OmniboxController::setTyped(std::string text, bool isDeletion, bool allowAsyncSuggest) {
    deleting_ = isDeletion;
    typed_ = std::move(text);
    picked_.reset();
    pickedByTyping_ = false;
    ending_.reset();
    if (deleting_) {
        if (suggester_) suggester_->stop();
    }
    rebuildOffers(allowAsyncSuggest);
    deleting_ = false;
}

void OmniboxController::stopCompleting() {
    deleting_ = true;
    ending_.reset();
}

bool OmniboxController::walk(int delta) {
    if (offers_.empty()) return false;
    const size_t n = offers_.size();
    pickedByTyping_ = false;
    if (!picked_) {
        picked_ = (delta >= 0) ? 0 : (n - 1);
    } else if (delta > 0) {
        if (*picked_ + 1 >= n) picked_.reset();
        else *picked_ += 1;
    } else if (delta < 0) {
        if (*picked_ == 0) {
            picked_.reset();
            ending_.reset();
        } else {
            *picked_ -= 1;
        }
    }
    return true;
}

bool OmniboxController::lockSiteOffer() {
    if (!siteOffer_) return false;
    siteChip_ = *siteOffer_;
    siteOffer_.reset();
    typed_.clear();
    picked_.reset();
    pickedByTyping_ = false;
    ending_.reset();
    if (suggester_) suggester_->stop();
    rebuildOffers(false);
    return true;
}

bool OmniboxController::unlockSiteChip() {
    if (!siteChip_) return false;
    siteChip_.reset();
    typed_.clear();
    picked_.reset();
    ending_.reset();
    rebuildOffers(false);
    return true;
}

EscapeOutcome OmniboxController::stepEscape() {
    if (picked_) {
        picked_.reset();
        pickedByTyping_ = false;
        return EscapeOutcome::ClearedSelection;
    }
    if (mode() == FieldMode::Blank) {
        if (!typed_.empty() || siteChip_) {
            siteChip_.reset();
            siteOffer_.reset();
            typed_.clear();
            offers_.clear();
            ending_.reset();
            return EscapeOutcome::ClearedBlankTyped;
        }
        return EscapeOutcome::None;
    }
    if (launching_) {
        launchDraft_ = typed_;
        dismiss();
        return EscapeOutcome::DismissedNewTab;
    }
    if (siteChip_) {
        unlockSiteChip();
        return EscapeOutcome::UnlockedSiteChip;
    }
    dismiss();
    return EscapeOutcome::Dismissed;
}

std::string OmniboxController::displayText() const {
    if (picked_ && *picked_ < offers_.size()) {
        return offers_[*picked_].key;
    }
    return typed_;
}

std::vector<OmniboxOffer> OmniboxController::buildTabOffers(std::string_view query, bool includePinnedSplit) const {
    const std::string whole = core::Fuzzy::toLowerAscii(core::Fuzzy::trimWhitespace(query));
    const auto words = core::Fuzzy::splitWordsLower(whole);
    const uint64_t actId = tabs_.activeTabId();

    struct ScoredTab {
        const Tab* tab = nullptr;
        int score = 0;
    };
    std::vector<ScoredTab> candidates;
    for (const auto& tPtr : tabs_.tabs()) {
        if (!tPtr || tPtr->id() == actId || tPtr->isBlank()) continue;
        if (words.empty()) {
            candidates.push_back(ScoredTab{tPtr.get(), 1});
        } else {
            const int sc = tabOfferScore(*tPtr, whole, words);
            if (sc > 0) candidates.push_back(ScoredTab{tPtr.get(), sc});
        }
    }

    std::stable_sort(candidates.begin(), candidates.end(), [](const ScoredTab& a, const ScoredTab& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.tab->touchedSeconds() > b.tab->touchedSeconds();
    });

    auto makeOffer = [](const Tab* t) {
        OmniboxOffer o;
        o.kind = OmniboxOffer::Kind::Open;
        o.key = t->label();
        o.title = core::Address::pretty(t->url());
        if (o.title.empty()) o.title = t->url();
        o.url = t->url();
        o.isPinned = t->pinId().has_value();
        o.tabId = t->id();
        return o;
    };

    std::vector<OmniboxOffer> out;
    if (!includePinnedSplit) {
        const size_t cap = words.empty() ? 6 : 3;
        for (size_t i = 0; i < candidates.size() && out.size() < cap; ++i) {
            out.push_back(makeOffer(candidates[i].tab));
        }
        return out;
    }

    std::vector<OmniboxOffer> openRows;
    std::vector<OmniboxOffer> pinRows;
    for (const auto& c : candidates) {
        if (c.tab->pinId().has_value()) {
            if (pinRows.size() < 2) pinRows.push_back(makeOffer(c.tab));
        } else {
            if (openRows.size() < 3) openRows.push_back(makeOffer(c.tab));
        }
    }
    out = std::move(openRows);
    out.insert(out.end(), std::make_move_iterator(pinRows.begin()), std::make_move_iterator(pinRows.end()));
    return out;
}

void OmniboxController::rebuildOffers(bool allowAsyncSuggest) {
    offers_.clear();
    siteOffer_.reset();
    switcherNote_.clear();

    if (summoning_) {
        buildSwitcherOffers();
        return;
    }
    if (siteChip_) {
        buildSiteChipOffers(allowAsyncSuggest);
        return;
    }
    const std::string trimmed = core::Fuzzy::trimWhitespace(typed_);
    if (trimmed.empty()) {
        engineWords_.clear();
        if (launching_ && prefs_.recentInNewTab()) {
            buildEmptyNewTabOffers();
        }
        return;
    }
    buildPlaceOffers(allowAsyncSuggest);
}

void OmniboxController::buildSwitcherOffers() {
    auto tabRows = buildTabOffers(typed_, false);
    const std::string trimmed = core::Fuzzy::trimWhitespace(typed_);
    if (tabRows.empty()) {
        switcherNote_ = trimmed.empty() ? "No other tabs open" : "No open tab matches";
        if (!trimmed.empty()) {
            const std::string engTmpl = core::EngineHelper::rawTemplate(prefs_.engine(), prefs_.customEngine());
            const auto dest = destinationForTyped(trimmed, false);
            if (dest) {
                OmniboxOffer fallback;
                fallback.kind = OmniboxOffer::Kind::Search;
                fallback.key = trimmed;
                fallback.title = std::string(core::EngineHelper::title(prefs_.engine()));
                fallback.url = *dest;
                offers_.push_back(std::move(fallback));
                picked_ = 0;
            }
            (void)engTmpl;
        }
        return;
    }
    offers_ = std::move(tabRows);
    picked_ = 0;
}

void OmniboxController::buildSiteChipOffers(bool allowAsyncSuggest) {
    const Tab* active = tabs_.activeTab();
    const bool activeIsPriv = active && active->isPrivate();
    const std::string query = core::Fuzzy::trimWhitespace(typed_);
    if (!query.empty()) {
        if (const auto u = core::EngineHelper::searchUrl(query, siteChip_->templateUrl)) {
            OmniboxOffer searchRow;
            searchRow.kind = OmniboxOffer::Kind::Search;
            searchRow.key = query;
            searchRow.title = siteChip_->name;
            searchRow.url = *u;
            offers_.push_back(std::move(searchRow));
        }
    }

    std::unordered_set<std::string> seenWords;
    if (!query.empty()) seenWords.insert(core::Fuzzy::toLowerAscii(query));

    if (history_ && !activeIsPriv) {
        std::vector<std::string> urlsNewest;
        const auto all = history_->everything();
        urlsNewest.reserve(all.size());
        for (const auto& v : all) urlsNewest.push_back(v.url);

        const auto past = core::SiteSearch::pastSearches(siteChip_->templateUrl, urlsNewest);
        const std::string qLow = core::Fuzzy::toLowerAscii(query);
        const size_t maxPast = query.empty() ? 5 : 3;
        size_t added = 0;
        for (const auto& term : past) {
            const std::string tLow = core::Fuzzy::toLowerAscii(term);
            if (!qLow.empty() && !tLow.starts_with(qLow)) continue;
            if (!seenWords.insert(tLow).second) continue;
            if (const auto u = core::EngineHelper::searchUrl(term, siteChip_->templateUrl)) {
                OmniboxOffer o;
                o.kind = OmniboxOffer::Kind::Searched;
                o.key = term;
                o.title = "";
                o.url = *u;
                offers_.push_back(std::move(o));
                if (++added >= maxPast) break;
            }
        }
    }

    const std::string defaultTmpl = core::EngineHelper::rawTemplate(prefs_.engine(), prefs_.customEngine());
    const auto defaultBare = core::EngineHelper::bareHost(defaultTmpl);
    if (defaultBare && *defaultBare == core::Address::withoutWWW(siteChip_->host)) {
        const std::string qLow = core::Fuzzy::toLowerAscii(query);
        if (!engineWords_.empty() && !qLow.empty()) {
            size_t suggAdded = 0;
            for (const auto& w : engineWords_) {
                const std::string wLow = core::Fuzzy::toLowerAscii(w);
                if (!wLow.starts_with(qLow) || !seenWords.insert(wLow).second) continue;
                if (const auto u = core::EngineHelper::searchUrl(w, siteChip_->templateUrl)) {
                    OmniboxOffer o;
                    o.kind = OmniboxOffer::Kind::Suggested;
                    o.key = w;
                    o.title = siteChip_->name;
                    o.url = *u;
                    offers_.push_back(std::move(o));
                    if (++suggAdded >= core::EngineSuggest::maxResults) break;
                }
            }
        }
        if (allowAsyncSuggest) maybeAskEngineSuggest(query);
    }
}

void OmniboxController::buildEmptyNewTabOffers() {
    const Tab* active = tabs_.activeTab();
    if (!history_ || (active && active->isPrivate())) return;
    std::unordered_set<std::string> openKeys;
    for (const auto& t : tabs_.tabs()) {
        if (t && core::History::isWeb(t->url())) {
            openKeys.insert(core::History::identity(t->url()));
        }
    }
    for (const auto& v : history_->recent(8)) {
        if (openKeys.contains(v.key)) continue;
        OmniboxOffer o;
        o.kind = OmniboxOffer::Kind::Visited;
        o.key = core::Address::editable(v.url);
        o.title = v.title;
        o.url = v.url;
        offers_.push_back(std::move(o));
        if (offers_.size() >= 3) break;
    }
}

void OmniboxController::buildPlaceOffers(bool allowAsyncSuggest) {
    const Tab* active = tabs_.activeTab();
    const bool activeIsPriv = active && active->isPrivate();
    const bool activeIsWeb = active && active->isWeb();

    // SiteSearch offer candidate (2+ chars, no `/`)
    if (siteSearch_) {
        auto visitsFn = [this](const std::vector<core::SearchSite>& pool) {
            std::unordered_map<std::string, int> counts;
            if (!history_) return counts;
            std::vector<std::string> targets;
            targets.reserve(pool.size());
            for (const auto& s : pool) targets.push_back(s.host);
            return history_->visitsTo(targets);
        };
        siteOffer_ = siteSearch_->match(typed_, !activeIsPriv, prefs_.keywords(), visitsFn);
    }

    // 1. Place rows (up to 3 total: Bookmarks + History + Bookmark slips)
    std::vector<OmniboxOffer> placeRows;
    std::unordered_set<std::string> seenIds;

    const auto histSugs = history_ ? history_->suggestions(typed_, 3) : std::vector<core::HistorySuggestion>{};
    const auto bmRes = bookmarks_ ? bookmarks_->places(typed_, 3) : core::BookmarkPlacesResult{};

    size_t bmLimit = 3;
    if (!histSugs.empty() && !bmRes.found.empty()) {
        const std::string topHistId = core::History::identity(histSugs[0].url);
        bool topInBm = false;
        for (const auto& bp : bmRes.found) {
            if (bp.bookmark.url && core::History::identity(*bp.bookmark.url) == topHistId) {
                topInBm = true;
                break;
            }
        }
        if (!topInBm) bmLimit = 2; // Keep a slot for top History front hit
    }

    for (size_t i = 0; i < bmRes.found.size() && placeRows.size() < bmLimit; ++i) {
        const auto& b = bmRes.found[i].bookmark;
        if (!b.url) continue;
        OmniboxOffer o;
        o.kind = OmniboxOffer::Kind::Bookmark;
        o.key = core::Address::editable(*b.url);
        o.title = core::Bookmarks::label(b);
        o.url = *b.url;
        if (seenIds.insert(offerDedupId(o)).second) placeRows.push_back(std::move(o));
    }

    for (const auto& h : histSugs) {
        if (placeRows.size() >= 3) break;
        OmniboxOffer o;
        o.kind = h.isKnown ? OmniboxOffer::Kind::Known : OmniboxOffer::Kind::Visited;
        o.key = core::Address::editable(h.url);
        o.title = h.title;
        o.url = h.url;
        o.isKnown = h.isKnown;
        o.isHomepage = h.isHomepage;
        if (seenIds.insert(offerDedupId(o)).second) placeRows.push_back(std::move(o));
    }

    for (const auto& s : bmRes.slips) {
        if (placeRows.size() >= 3) break;
        if (!s.bookmark.url) continue;
        OmniboxOffer o;
        o.kind = OmniboxOffer::Kind::Bookmark;
        o.key = core::Address::editable(*s.bookmark.url);
        o.title = core::Bookmarks::label(s.bookmark);
        o.url = *s.bookmark.url;
        if (seenIds.insert(offerDedupId(o)).second) placeRows.push_back(std::move(o));
    }

    offers_ = std::move(placeRows);

    // 2. Search / Keyword row when typed is not already a URL
    const auto asUrl = core::Address::url(typed_);
    const auto kwHit = core::KeywordMatcher::match(typed_, prefs_.keywords());
    if (!asUrl) {
        if (kwHit) {
            if (const auto u = core::EngineHelper::searchUrl(kwHit->second, kwHit->first.templateUrl)) {
                OmniboxOffer o;
                o.kind = OmniboxOffer::Kind::Search;
                o.key = kwHit->second;
                o.title = core::KeywordMatcher::bareName(kwHit->first);
                o.url = *u;
                offers_.push_back(std::move(o));
            }
        } else {
            const std::string tmpl = core::EngineHelper::rawTemplate(prefs_.engine(), prefs_.customEngine());
            if (const auto u = core::EngineHelper::searchUrl(typed_, tmpl)) {
                OmniboxOffer o;
                o.kind = OmniboxOffer::Kind::Search;
                o.key = core::Fuzzy::trimWhitespace(typed_);
                o.title = std::string(core::EngineHelper::title(prefs_.engine()));
                o.url = *u;
                offers_.push_back(std::move(o));
            }
        }
    }

    // 3. Address Commands (`matching` at 0, `near` appended, `listed(4)` appended)
    const auto [canFoldGroups, canUnfoldGroups] =
        groupFoldAvail_ ? groupFoldAvail_() : std::pair<bool, bool>{false, false};
    const core::AddressCommands::Availability avail{
        prefs_.commandBar(),
        activeIsWeb,
        prefs_.usesSpaces(),
        prefs_.tabLife() != design::TabLife::Never,
        prefs_.showsPinRows(),
        canFoldGroups,
        canUnfoldGroups,
    };
    std::unordered_set<std::string> takenCmdIds;
    if (const auto exactCmd = core::AddressCommands::matching(typed_, avail)) {
        takenCmdIds.insert(exactCmd->id);
        offers_.insert(offers_.begin(), commandToOffer(*exactCmd));
    }
    if (const auto nearCmd = core::AddressCommands::matchNear(typed_, avail)) {
        takenCmdIds.insert(nearCmd->id);
        offers_.push_back(commandToOffer(*nearCmd));
    }
    for (const auto& listedCmd : core::AddressCommands::listed(typed_, avail, takenCmdIds, 4)) {
        offers_.push_back(commandToOffer(listedCmd));
    }

    applyReadAsSearches();

    // 4. Optional Arc-style Tab Offers when launching
    if (launching_ && prefs_.arcTabPopup()) {
        auto tabRows = buildTabOffers(typed_, true);
        if (!tabRows.empty()) {
            std::unordered_set<std::string> tabDedup;
            for (const auto& tr : tabRows) tabDedup.insert(offerDedupId(tr));

            std::vector<OmniboxOffer> rest;
            for (auto& existing : offers_) {
                if (!tabDedup.contains(offerDedupId(existing))) rest.push_back(std::move(existing));
            }
            const bool keepCmdAtZero = !rest.empty() && rest[0].isCommand();
            std::vector<OmniboxOffer> merged;
            if (keepCmdAtZero) {
                merged.push_back(std::move(rest[0]));
                merged.insert(merged.end(), tabRows.begin(), tabRows.end());
                for (size_t i = 1; i < rest.size(); ++i) merged.push_back(std::move(rest[i]));
                offers_ = std::move(merged);
            } else {
                tabRows.insert(tabRows.end(), std::make_move_iterator(rest.begin()), std::make_move_iterator(rest.end()));
                offers_ = std::move(tabRows);
                picked_ = 0;
                pickedByTyping_ = true;
            }
        }
    }

    // 5. Optional returnTakesTop when no completion and top is place
    const bool topIsCmd = !offers_.empty() && offers_[0].isCommand();
    const bool pickedOpenTab = (picked_ == 0 && pickedByTyping_ && !offers_.empty() && offers_[0].kind == OmniboxOffer::Kind::Open);
    if (pickedOpenTab && !deleting_) {
        const std::string prettyTab = core::Address::pretty(offers_[0].url);
        const std::string tLowComp = core::Fuzzy::toLowerAscii(core::Fuzzy::trimWhitespace(typed_));
        if (!tLowComp.empty() && core::Fuzzy::toLowerAscii(prettyTab).starts_with(tLowComp) && prettyTab.size() > tLowComp.size()) {
            ending_ = prettyTab.substr(tLowComp.size());
        }
    } else if (!deleting_ && !topIsCmd && !histSugs.empty()) {
        ending_ = core::History::completion(typed_, histSugs);
    }

    if (prefs_.returnTakesTop() && !picked_ && !ending_ && !offers_.empty() && offers_[0].isPlace() && !asUrl) {
        picked_ = 0;
        pickedByTyping_ = true;
    }

    // 6. Keep matching cached engine suggestions synchronously until new round arrives
    const std::string tLow = core::Fuzzy::toLowerAscii(core::Fuzzy::trimWhitespace(typed_));
    if (!engineWords_.empty() && !tLow.empty() && !asUrl && !kwHit) {
        const std::string tmpl = core::EngineHelper::rawTemplate(prefs_.engine(), prefs_.customEngine());
        std::unordered_set<std::string> seen;
        seen.insert(tLow);
        size_t added = 0;
        for (const auto& w : engineWords_) {
            const std::string wLow = core::Fuzzy::toLowerAscii(w);
            if (wLow.starts_with(tLow) && seen.insert(wLow).second) {
                if (const auto u = core::EngineHelper::searchUrl(w, tmpl)) {
                    OmniboxOffer o;
                    o.kind = OmniboxOffer::Kind::Suggested;
                    o.key = w;
                    o.title = std::string(core::EngineHelper::title(prefs_.engine()));
                    o.url = *u;
                    offers_.push_back(std::move(o));
                    if (++added >= core::EngineSuggest::maxResults) break;
                }
            }
        }
    }

    if (allowAsyncSuggest && !kwHit) {
        maybeAskEngineSuggest(typed_);
    }
}

void OmniboxController::applyReadAsSearches() {
    const std::string defaultTmpl = core::EngineHelper::rawTemplate(prefs_.engine(), prefs_.customEngine());
    for (auto& o : offers_) {
        if (o.kind != OmniboxOffer::Kind::Visited) continue;
        if (const auto w = core::SiteSearch::wordsInSearchedUrl(o.url, defaultTmpl)) {
            o.kind = OmniboxOffer::Kind::Searched;
            o.key = *w;
            o.title = std::string(core::EngineHelper::title(prefs_.engine()));
            continue;
        }
        bool matchedSite = false;
        for (const auto& kw : prefs_.keywords()) {
            if (const auto w = core::SiteSearch::wordsInSearchedUrl(o.url, kw.templateUrl)) {
                o.kind = OmniboxOffer::Kind::Searched;
                o.key = *w;
                o.title = core::KeywordMatcher::bareName(kw);
                matchedSite = true;
                break;
            }
        }
        if (matchedSite) continue;
        for (const auto& bi : core::SiteSearch::builtIn()) {
            if (const auto w = core::SiteSearch::wordsInSearchedUrl(o.url, bi.templateUrl)) {
                o.kind = OmniboxOffer::Kind::Searched;
                o.key = *w;
                o.title = bi.name;
                matchedSite = true;
                break;
            }
        }
        if (matchedSite || !siteSearch_) continue;
        for (const auto& lr : siteSearch_->learned()) {
            if (const auto w = core::SiteSearch::wordsInSearchedUrl(o.url, lr.templateUrl)) {
                o.kind = OmniboxOffer::Kind::Searched;
                o.key = *w;
                o.title = lr.name;
                break;
            }
        }
    }
}

void OmniboxController::maybeAskEngineSuggest(std::string_view query) {
    const Tab* active = tabs_.activeTab();
    if (!prefs_.engineSuggests() || (active && active->isPrivate()) || summoning_) return;
    if (!core::EngineSuggest::sendable(query)) return;
    const std::string suggTmpl = core::EngineHelper::suggestTemplate(prefs_.engine(), prefs_.customSuggest());
    if (suggTmpl.empty()) return;

    auto life = alive_;
    const std::string askedCopy = core::Fuzzy::toLowerAscii(core::Fuzzy::trimWhitespace(query));
    const uint64_t reqRound = suggester_->ask(
        std::string(query),
        suggTmpl,
        [this, life, askedCopy](uint64_t r, std::vector<std::string> words) {
            auto applyOnUi = [this, life, r, askedCopy, words = std::move(words)]() mutable {
                if (!*life || r != lastSuggestRound_) return;
                if (core::Fuzzy::toLowerAscii(core::Fuzzy::trimWhitespace(typed_)) != askedCopy) return;
                if (picked_ && !pickedByTyping_) return;
                engineWords_ = std::move(words);
                rebuildOffers(false);
                if (onAsyncUpdated_) onAsyncUpdated_();
            };
            if (uiDispatch_) {
                uiDispatch_(std::move(applyOnUi));
            } else {
                applyOnUi();
            }
        });
    lastSuggestRound_ = reqRound;
}

std::optional<std::string> OmniboxController::destinationForTyped(std::string_view raw, bool useShiftEngine) const {
    const std::string trimmed = core::Fuzzy::trimWhitespace(raw);
    if (trimmed.empty()) return std::nullopt;

    if (useShiftEngine && prefs_.shiftEngine()) {
        const std::string tmpl = core::EngineHelper::rawTemplate(*prefs_.shiftEngine(), prefs_.shiftCustom());
        return core::EngineHelper::searchUrl(trimmed, tmpl);
    }
    if (siteChip_) {
        return core::EngineHelper::searchUrl(trimmed, siteChip_->templateUrl);
    }
    if (const auto f = core::Address::fileUrl(trimmed)) return f;
    if (const auto u = core::Address::url(trimmed)) return u;
    if (const auto kw = core::KeywordMatcher::match(trimmed, prefs_.keywords())) {
        return core::EngineHelper::searchUrl(kw->second, kw->first.templateUrl);
    }
    const std::string tmpl = core::EngineHelper::rawTemplate(prefs_.engine(), prefs_.customEngine());
    return core::EngineHelper::searchUrl(trimmed, tmpl);
}

SubmitAction OmniboxController::submit(bool aside, bool front, bool useShiftEngine) {
    SubmitAction act;
    act.aside = aside;
    act.front = front;
    const bool shiftEng = useShiftEngine && prefs_.shiftEngine().has_value();

    if (!shiftEng) {
        if (picked_ && *picked_ < offers_.size()) {
            const auto& chosen = offers_[*picked_];
            if (chosen.kind == OmniboxOffer::Kind::Open && chosen.tabId != 0) {
                act.type = SubmitAction::Type::SwitchTab;
                act.tabId = chosen.tabId;
                return act;
            }
            if (chosen.isCommand() && chosen.command) {
                act.type = SubmitAction::Type::RunCommand;
                act.command = chosen.command;
                return act;
            }
        } else if (!offers_.empty() && offers_[0].isCommand() && offers_[0].command && !ending_) {
            act.type = SubmitAction::Type::RunCommand;
            act.command = offers_[0].command;
            return act;
        }

        if (!picked_ && !ending_ && !siteChip_) {
            if (const auto ext = core::Address::otherApp(typed_)) {
                act.type = SubmitAction::Type::ExternalApp;
                act.url = *ext;
                return act;
            }
        }
    }

    std::optional<std::string> resolvedUrl;
    if (!shiftEng && picked_ && *picked_ < offers_.size() && !offers_[*picked_].url.empty()) {
        resolvedUrl = offers_[*picked_].url;
    } else if (!shiftEng && ending_) {
        resolvedUrl = core::Address::url(typed_ + *ending_);
    }
    if (!resolvedUrl) {
        resolvedUrl = destinationForTyped(typed_, shiftEng);
    }

    if (!resolvedUrl) {
        ++refusals_;
        act.type = SubmitAction::Type::Refused;
        return act;
    }

    if (const auto internal = core::InternalPage::parse(*resolvedUrl)) {
        act.type = SubmitAction::Type::ShowInternalPage;
        act.url = internal->url();
        act.internalPage = internal;
        return act;
    }

    act.type = SubmitAction::Type::Navigate;
    act.url = *resolvedUrl;
    return act;
}

} // namespace search::engine
