#include "core/TabChromeState.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

namespace search::core {

std::optional<std::string> UnreadBadge::count(std::string_view pageTitle) {
    size_t start = 0;
    size_t end = pageTitle.size();
    while (start < end && std::isspace(static_cast<unsigned char>(pageTitle[start]))) ++start;
    while (end > start && std::isspace(static_cast<unsigned char>(pageTitle[end - 1]))) --end;
    const std::string_view trimmed = pageTitle.substr(start, end - start);

    if (trimmed.empty() || trimmed.front() != '(') return std::nullopt;
    const size_t close = trimmed.find(')');
    if (close == std::string_view::npos || close <= 1) return std::nullopt;

    std::string_view inside = trimmed.substr(1, close - 1);
    while (!inside.empty() && std::isspace(static_cast<unsigned char>(inside.front()))) inside.remove_prefix(1);
    while (!inside.empty() && std::isspace(static_cast<unsigned char>(inside.back()))) inside.remove_suffix(1);
    if (inside.empty()) return std::nullopt;

    bool more = false;
    if (inside.back() == '+') {
        more = true;
        inside.remove_suffix(1);
    }
    if (inside.empty() || inside.size() > 5) return std::nullopt;

    int val = 0;
    for (char c : inside) {
        if (c < '0' || c > '9') return std::nullopt;
        val = val * 10 + (c - '0');
    }
    if (val <= 0) return std::nullopt;
    if (val > 99) return std::string("99+");
    return std::to_string(val) + (more ? "+" : "");
}

std::optional<std::string> TabChromeState::groupOf(const ChromeTabRef& tab,
                                                   const std::vector<models::TabGroup>& groups) {
    if (tab.pin.has_value() || !tab.groupID) return std::nullopt;
    for (const auto& g : groups) {
        if (g.id == *tab.groupID) return g.id;
    }
    return std::nullopt;
}

std::vector<ShortcutTarget> TabChromeState::shortcutTargets(
    const std::vector<ChromeTabRef>& displayedTabs,
    const std::vector<models::TabGroup>& groups,
    std::optional<std::string_view> activeId,
    bool usesTabGroups) {
    std::vector<ShortcutTarget> out;
    if (!usesTabGroups) {
        out.reserve(displayedTabs.size());
        for (const auto& t : displayedTabs) {
            out.push_back(ShortcutTarget{t.id, t.id});
        }
        return out;
    }

    std::vector<const ChromeTabRef*> pins;
    std::unordered_map<std::string, std::vector<const ChromeTabRef*>> grouped;
    std::vector<const ChromeTabRef*> loose;
    for (const auto& t : displayedTabs) {
        if (t.pairedOff) continue;
        if (t.pin.has_value()) {
            pins.push_back(&t);
            continue;
        }
        if (const auto gid = groupOf(t, groups)) {
            grouped[*gid].push_back(&t);
        } else {
            loose.push_back(&t);
        }
    }

    for (const auto* p : pins) {
        out.push_back(ShortcutTarget{p->id, p->id});
    }

    for (const auto& g : groups) {
        const auto it = grouped.find(g.id);
        if (it == grouped.end() || it->second.empty()) continue;
        const auto& members = it->second;
        if (!g.collapsed) {
            for (const auto* m : members) {
                if (!m->asleep || (activeId && m->id == *activeId)) {
                    out.push_back(ShortcutTarget{m->id, m->id});
                }
            }
        } else {
            const ChromeTabRef* activeMember = nullptr;
            const ChromeTabRef* latestMember = nullptr;
            bool anyAwake = false;
            for (const auto* m : members) {
                if (activeId && m->id == *activeId) activeMember = m;
                if (!m->asleep) anyAwake = true;
                if (!latestMember || m->touchedApple > latestMember->touchedApple) {
                    latestMember = m;
                }
            }
            if (activeMember || anyAwake) {
                const ChromeTabRef* chosen = activeMember ? activeMember : latestMember;
                if (chosen) out.push_back(ShortcutTarget{g.id, chosen->id});
            }
        }
    }

    for (const auto* l : loose) {
        out.push_back(ShortcutTarget{l->id, l->id});
    }
    return out;
}

std::unordered_map<std::string, int> TabChromeState::shortcutNumbers(
    const std::vector<ShortcutTarget>& targets,
    bool showsTabShortcuts,
    bool modifierHeld) {
    std::unordered_map<std::string, int> map;
    if (!showsTabShortcuts || !modifierHeld || targets.empty()) return map;
    const size_t n = std::min<size_t>(8, targets.size());
    for (size_t i = 0; i < n; ++i) {
        map[targets[i].targetId] = static_cast<int>(i + 1);
    }
    if (targets.size() > 8) {
        map[targets.back().targetId] = 9;
    }
    return map;
}

std::unordered_set<std::string> TabChromeState::spacedGroupIds(
    const std::vector<models::TabGroup>& groups,
    bool looseAfter) {
    std::unordered_set<std::string> out;
    for (size_t i = 0; i < groups.size(); ++i) {
        if (!groups[i].collapsed && (looseAfter || i + 1 < groups.size())) {
            out.insert(groups[i].id);
        }
    }
    return out;
}

static ChromeRect unionRect(const ChromeRect& a, const ChromeRect& b) noexcept {
    if (a.empty) return b;
    if (b.empty) return a;
    return ChromeRect{
        std::min(a.minX, b.minX),
        std::min(a.minY, b.minY),
        std::max(a.maxX, b.maxX),
        std::max(a.maxY, b.maxY),
        false,
    };
}

std::optional<GroupDropTarget> TabChromeState::resolveGroupDrop(
    double x,
    double y,
    const std::vector<GroupFrame>& frames,
    const std::vector<models::TabGroup>& groups,
    std::string_view excludingTabId,
    bool vertical) {
    std::unordered_map<std::string, const GroupFrame*> byId;
    for (const auto& gf : frames) byId[gf.groupId] = &gf;

    for (const auto& g : groups) {
        const auto it = byId.find(g.id);
        if (it == byId.end()) continue;
        const GroupFrame& gf = *it->second;

        std::vector<GroupMemberFrame> members;
        ChromeRect extent = gf.headingRect;
        for (const auto& m : gf.members) {
            if (m.tabId == excludingTabId) continue;
            members.push_back(m);
            extent = unionRect(extent, m.rect);
        }
        if (!extent.contains(x, y)) continue;

        if (gf.headingRect.contains(x, y) || g.collapsed || members.empty()) {
            return GroupDropTarget{g.id, std::nullopt, false};
        }
        std::sort(members.begin(), members.end(), [vertical](const auto& a, const auto& b) {
            return vertical ? (a.rect.minY < b.rect.minY) : (a.rect.minX < b.rect.minX);
        });
        const double pos = vertical ? y : x;
        for (const auto& m : members) {
            const double mid = vertical ? m.rect.midY() : m.rect.midX();
            if (pos < mid) {
                return GroupDropTarget{g.id, m.tabId, false};
            }
        }
        return GroupDropTarget{g.id, members.back().tabId, true};
    }
    return std::nullopt;
}

std::optional<LooseDropTarget> TabChromeState::resolveGroupLeavingDrop(
    double x,
    double y,
    const std::vector<GroupMemberFrame>& looseFrames,
    const std::vector<GroupFrame>& groupFrames,
    const std::vector<models::TabGroup>& groups,
    std::string_view excludingTabId,
    bool vertical) {
    ChromeRect rowCrossBounds;
    for (const auto& lf : looseFrames) rowCrossBounds = unionRect(rowCrossBounds, lf.rect);
    for (const auto& gf : groupFrames) {
        rowCrossBounds = unionRect(rowCrossBounds, gf.headingRect);
        for (const auto& m : gf.members) rowCrossBounds = unionRect(rowCrossBounds, m.rect);
    }
    if (rowCrossBounds.empty) return std::nullopt;
    if (vertical && (x < rowCrossBounds.minX || x > rowCrossBounds.maxX)) return std::nullopt;
    if (!vertical && (y < rowCrossBounds.minY || y > rowCrossBounds.maxY)) return std::nullopt;

    bool belongsToGroup = false;
    for (const auto& gf : groupFrames) {
        for (const auto& m : gf.members) {
            if (m.tabId == excludingTabId) {
                belongsToGroup = true;
                break;
            }
        }
        if (belongsToGroup) break;
    }
    if (!belongsToGroup) return std::nullopt;

    std::unordered_map<std::string, const GroupFrame*> byId;
    for (const auto& gf : groupFrames) byId[gf.groupId] = &gf;
    const double mainPos = vertical ? y : x;

    for (const auto& g : groups) {
        const auto it = byId.find(g.id);
        if (it == byId.end()) continue;
        ChromeRect run = it->second->headingRect;
        for (const auto& m : it->second->members) {
            run = unionRect(run, m.rect); // Includes `excludingTabId` so 1-tab group self-drop stays inside `run`.
        }
        if (run.empty) continue;
        if (vertical && mainPos >= run.minY && mainPos <= run.maxY) return std::nullopt;
        if (!vertical && mainPos >= run.minX && mainPos <= run.maxX) return std::nullopt;
    }

    std::vector<GroupMemberFrame> sortedLoose;
    for (const auto& lf : looseFrames) {
        if (lf.tabId != excludingTabId) sortedLoose.push_back(lf);
    }
    std::sort(sortedLoose.begin(), sortedLoose.end(), [vertical](const auto& a, const auto& b) {
        return vertical ? (a.rect.minY < b.rect.minY) : (a.rect.minX < b.rect.minX);
    });
    for (const auto& lf : sortedLoose) {
        const double mid = vertical ? lf.rect.midY() : lf.rect.midX();
        if (mainPos < mid) return LooseDropTarget{lf.tabId};
    }
    return LooseDropTarget{std::nullopt};
}

std::vector<std::string> TabChromeState::tabBeforeCandidates(const std::vector<ChromeTabRef>& tabs,
                                                               bool awakeOnly) {
    std::vector<std::string> out;
    out.reserve(tabs.size());
    for (const auto& t : tabs) {
        if (t.pairedOff) continue;
        if (awakeOnly && t.pin.has_value() && t.asleep) continue;
        out.push_back(t.id);
    }
    return out;
}

void TabChromeState::extendSelection(const std::vector<std::string>& selectableOrder,
                                     std::optional<std::string_view> activeId,
                                     std::string_view clickedId,
                                     bool shiftHeld,
                                     bool ctrlHeld,
                                     std::unordered_set<std::string>& selectedIds,
                                     std::optional<std::string>& anchorId) {
    auto indexOf = [&](std::string_view id) -> std::optional<size_t> {
        for (size_t i = 0; i < selectableOrder.size(); ++i) {
            if (selectableOrder[i] == id) return i;
        }
        return std::nullopt;
    };

    const auto clickedIdx = indexOf(clickedId);
    if (!clickedIdx) return;

    if (shiftHeld) {
        std::optional<size_t> startIdx;
        if (anchorId) startIdx = indexOf(*anchorId);
        if (!startIdx && activeId) startIdx = indexOf(*activeId);
        if (!startIdx) startIdx = clickedIdx;

        const size_t lo = std::min(*startIdx, *clickedIdx);
        const size_t hi = std::max(*startIdx, *clickedIdx);
        if (!ctrlHeld) selectedIds.clear();
        for (size_t i = lo; i <= hi; ++i) {
            selectedIds.insert(selectableOrder[i]);
        }
        anchorId = selectableOrder[*startIdx];
        return;
    }

    if (ctrlHeld) {
        if (selectedIds.empty() && activeId) {
            if (indexOf(*activeId)) selectedIds.insert(std::string(*activeId));
        }
        const std::string key(clickedId);
        if (selectedIds.contains(key)) selectedIds.erase(key);
        else selectedIds.insert(key);
        anchorId = key;
    }
}

std::vector<std::string> TabChromeState::pickedIds(const std::vector<std::string>& selectableOrder,
                                                   const std::unordered_set<std::string>& selectedIds) {
    std::vector<std::string> out;
    for (const auto& id : selectableOrder) {
        if (selectedIds.contains(id)) out.push_back(id);
    }
    return out;
}

std::vector<std::string> TabChromeState::carriedIds(const std::vector<ChromeTabRef>& allTabs,
                                                    const std::vector<std::string>& pickedInOrder,
                                                    std::string_view clickedId) {
    std::unordered_map<std::string, const ChromeTabRef*> byId;
    for (const auto& t : allTabs) byId[t.id] = &t;

    const auto clickedIt = byId.find(std::string(clickedId));
    if (clickedIt == byId.end()) return {};
    const ChromeTabRef& clicked = *clickedIt->second;

    std::unordered_set<std::string> pickedSet(pickedInOrder.begin(), pickedInOrder.end());
    std::vector<std::string> seeds;
    if (pickedInOrder.size() > 1 && pickedSet.contains(clicked.id)) {
        for (const auto& id : pickedInOrder) {
            const auto it = byId.find(id);
            if (it == byId.end()) continue;
            const ChromeTabRef& t = *it->second;
            if (clicked.pin.has_value()) {
                if (t.pin.has_value() && t.listed == clicked.listed) seeds.push_back(t.id);
            } else if (!t.pin.has_value()) {
                seeds.push_back(t.id);
            }
        }
    } else {
        seeds.push_back(clicked.id);
    }

    std::unordered_set<std::string> wanted;
    for (const auto& sid : seeds) {
        wanted.insert(sid);
        if (const auto it = byId.find(sid); it != byId.end() && it->second->pairId) {
            for (const auto& t : allTabs) {
                if (t.pairId && *t.pairId == *it->second->pairId) wanted.insert(t.id);
            }
        }
    }

    std::vector<std::string> ordered;
    for (const auto& t : allTabs) {
        if (wanted.contains(t.id)) ordered.push_back(t.id);
    }
    return ordered;
}

std::string TabChromeState::computeMoveScene(std::string_view spaceId,
                                             const std::vector<ChromeTabRef>& tabs,
                                             const std::vector<models::TabGroup>& groups,
                                             const std::vector<models::PinFolder>& folders) {
    std::ostringstream os;
    os << spaceId << "\n";
    for (const auto& t : tabs) {
        os << "T:" << t.id << "/" << t.groupID.value_or("-") << "/" << t.pinFolder.value_or("-") << "\n";
    }
    for (const auto& g : groups) {
        os << "G:" << g.id << "/" << (g.collapsed ? "1" : "0") << "\n";
    }
    for (const auto& f : folders) {
        os << "F:" << f.id << "/" << f.parent.value_or("-") << "\n";
    }
    return os.str();
}

MoveUndoSnapshot TabChromeState::captureMoveUndo(std::string_view ownerToken,
                                                 std::string_view spaceId,
                                                 const std::vector<ChromeTabRef>& tabs,
                                                 const std::vector<models::TabGroup>& groups,
                                                 const std::vector<models::PinFolder>& folders) {
    MoveUndoSnapshot snap;
    snap.ownerToken = std::string(ownerToken);
    snap.spaceId = std::string(spaceId);
    snap.groups = groups;
    snap.folders = folders;
    for (const auto& t : tabs) {
        snap.rowIds.push_back(t.id);
        snap.groupOf[t.id] = t.groupID;
        snap.folderOf[t.id] = t.pinFolder;
    }
    snap.resultScene = computeMoveScene(spaceId, tabs, groups, folders);
    return snap;
}

bool TabChromeState::canUndoMove(const std::optional<MoveUndoSnapshot>& lastMove,
                                 std::string_view ownerToken,
                                 std::string_view spaceId,
                                 std::string_view currentScene) noexcept {
    if (!lastMove) return false;
    return lastMove->ownerToken == ownerToken &&
           lastMove->spaceId == spaceId &&
           lastMove->resultScene == currentScene;
}

} // namespace search::core
