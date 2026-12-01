#include "core/PinTree.hpp"

#include "core/TabSessionCodec.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace search::core {

namespace {

bool eqCaseInsensitiveAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

const models::PinFolder* findFolder(const std::vector<models::PinFolder>& folders, std::string_view id) {
    for (const auto& f : folders) {
        if (f.id == id) return &f;
    }
    return nullptr;
}

int subtreeHeightImpl(std::string_view id,
                      const std::vector<models::PinFolder>& folders,
                      std::unordered_set<std::string>& seen) {
    if (!seen.insert(std::string(id)).second) return 0;
    int best = 0;
    for (const auto& child : folders) {
        if (child.parent && *child.parent == id) {
            best = std::max(best, subtreeHeightImpl(child.id, folders, seen));
        }
    }
    return 1 + best;
}

} // namespace

std::vector<models::PinFolder> PinTree::sanitized(const std::vector<models::PinFolder>& folders) {
    std::vector<models::PinFolder> out;
    std::unordered_set<std::string> seen;
    out.reserve(folders.size());
    for (const auto& f : folders) {
        if (seen.insert(f.id).second) {
            out.push_back(f);
        }
    }

    std::unordered_set<std::string> ids;
    std::unordered_set<std::string> live;
    for (const auto& f : out) {
        ids.insert(f.id);
        if (f.isLive()) live.insert(f.id);
    }

    for (auto& f : out) {
        if (f.parent && (!ids.contains(*f.parent) || *f.parent == f.id || live.contains(*f.parent))) {
            f.parent.reset();
        }
    }

    // Cycle break
    for (size_t i = 0; i < out.size(); ++i) {
        std::unordered_set<std::string> visited;
        visited.insert(out[i].id);
        std::optional<std::string> cur = out[i].parent;
        while (cur) {
            if (!visited.insert(*cur).second) {
                out[i].parent.reset();
                break;
            }
            const auto* pf = findFolder(out, *cur);
            cur = pf ? pf->parent : std::nullopt;
        }
    }

    // Depth clamping (Promote excess nodes cleanly to valid ancestor under maxDepth = 3)
    for (size_t i = 0; i < out.size(); ++i) {
        auto chain = ancestors(out[i].id, out);
        while (static_cast<int>(chain.size()) >= maxDepth) {
            chain.erase(chain.begin());
            out[i].parent = chain.empty() ? std::nullopt : std::optional<std::string>(chain.front());
        }
    }
    return out;
}

std::vector<std::string> PinTree::ancestors(std::string_view folderId,
                                            const std::vector<models::PinFolder>& folders) {
    std::vector<std::string> chain;
    std::unordered_set<std::string> seen;
    seen.insert(std::string(folderId));
    const auto* cur = findFolder(folders, folderId);
    while (cur && cur->parent) {
        if (!seen.insert(*cur->parent).second) break;
        const auto* p = findFolder(folders, *cur->parent);
        if (!p) break;
        chain.push_back(p->id);
        cur = p;
    }
    return chain;
}

int PinTree::depth(std::string_view folderId, const std::vector<models::PinFolder>& folders) {
    return 1 + static_cast<int>(ancestors(folderId, folders).size());
}

int PinTree::height(std::string_view folderId, const std::vector<models::PinFolder>& folders) {
    std::unordered_set<std::string> seen;
    return subtreeHeightImpl(folderId, folders, seen);
}

bool PinTree::canMove(std::string_view folderId,
                      std::optional<std::string_view> targetParent,
                      const std::vector<models::PinFolder>& folders) {
    if (!targetParent) return true;
    const auto* parent = findFolder(folders, *targetParent);
    if (!parent || parent->isLive()) return false;
    if (*targetParent == folderId) return false;
    const auto anc = ancestors(*targetParent, folders);
    for (const auto& a : anc) {
        if (a == folderId) return false;
    }
    return depth(*targetParent, folders) + height(folderId, folders) <= maxDepth;
}

bool PinTree::canMake(std::optional<std::string_view> targetParent,
                      const std::vector<models::PinFolder>& folders) {
    if (!targetParent) return true;
    const auto* parent = findFolder(folders, *targetParent);
    if (!parent || parent->isLive()) return false;
    return depth(*targetParent, folders) < maxDepth;
}

PinTree::RemoveResult PinTree::removing(std::string_view folderId,
                                        const std::vector<models::PinFolder>& folders,
                                        const std::vector<models::PinDef>& pins) {
    RemoveResult res{folders, pins};
    const auto it = std::find_if(res.folders.begin(), res.folders.end(), [&](const models::PinFolder& f) {
        return f.id == folderId;
    });
    if (it == res.folders.end()) return res;

    const std::optional<std::string> promotedParent = it->parent;
    res.folders.erase(it);

    for (auto& f : res.folders) {
        if (f.parent && *f.parent == folderId) {
            f.parent = promotedParent;
        }
    }
    for (auto& p : res.pins) {
        if (p.folder && *p.folder == folderId) {
            p.folder = promotedParent;
        }
    }
    return res;
}

std::vector<PinTree::Line> PinTree::lines(const std::vector<PinRef>& pins,
                                          const std::vector<models::PinFolder>& folders,
                                          std::optional<std::string_view> showingPinId) {
    const auto clean = sanitized(folders);
    std::unordered_set<std::string> nonLiveIds;
    for (const auto& f : clean) {
        if (!f.isLive()) nonLiveIds.insert(f.id);
    }

    auto resolvedHome = [&](const PinRef& p) -> std::string {
        if (p.folder && nonLiveIds.contains(*p.folder)) return *p.folder;
        return {};
    };

    std::vector<Line> out;
    auto walk = [&](auto& self, const std::string& parentId, int d, bool folded) -> void {
        for (const auto& f : clean) {
            const std::string fp = f.parent.value_or("");
            if (fp != parentId) continue;

            if (!folded) {
                Line fl;
                fl.kind = Line::Kind::Folder;
                fl.depth = d;
                fl.folder = f;
                out.push_back(std::move(fl));
            }
            if (f.isLive()) {
                if (!folded && !f.collapsed && f.items) {
                    for (const auto& item : *f.items) {
                        Line il;
                        il.kind = Line::Kind::FeedItem;
                        il.depth = d + 1;
                        il.item = item;
                        il.liveFolderId = f.id;
                        out.push_back(std::move(il));
                    }
                }
                continue;
            }
            self(self, f.id, d + 1, folded || f.collapsed);
        }

        for (const auto& p : pins) {
            if (resolvedHome(p) != parentId) continue;
            const bool isShowing = showingPinId && *showingPinId == p.id;
            if (!folded || isShowing) {
                Line pl;
                pl.kind = Line::Kind::Pin;
                pl.depth = d;
                pl.pinId = p.id;
                out.push_back(std::move(pl));
            }
        }
    };

    walk(walk, "", 0, false);
    return out;
}

std::vector<std::string> PinTree::orderedPinIds(const std::vector<PinRef>& pins,
                                                const std::vector<models::PinFolder>& folders) {
    auto open = folders;
    for (auto& f : open) f.collapsed = false;
    const auto ls = lines(pins, open, std::nullopt);
    std::vector<std::string> ids;
    for (const auto& l : ls) {
        if (l.kind == Line::Kind::Pin) ids.push_back(l.pinId);
    }
    return ids;
}

std::vector<std::string> PinTree::peek(std::string_view folderId,
                                       const std::vector<PinRef>& pins,
                                       const std::vector<models::PinFolder>& folders) {
    const auto clean = sanitized(folders);
    const auto* f = findFolder(clean, folderId);
    if (!f || !f->collapsed || f->isLive()) return {};

    struct Candidate {
        size_t offset = 0;
        PinRef ref;
    };
    std::vector<Candidate> hits;
    for (size_t i = 0; i < pins.size(); ++i) {
        if (pins[i].folder && *pins[i].folder == folderId) {
            hits.push_back(Candidate{i, pins[i]});
        }
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Candidate& a, const Candidate& b) {
        if (a.ref.lookedUnix && b.ref.lookedUnix) {
            if (*a.ref.lookedUnix != *b.ref.lookedUnix) return *a.ref.lookedUnix > *b.ref.lookedUnix;
            return a.offset < b.offset;
        }
        if (a.ref.lookedUnix.has_value() != b.ref.lookedUnix.has_value()) {
            return a.ref.lookedUnix.has_value();
        }
        return a.offset < b.offset;
    });

    std::vector<std::string> out;
    out.reserve(hits.size());
    for (const auto& c : hits) out.push_back(c.ref.id);
    return out;
}

std::optional<PinTree::Place> PinTree::place(
    double y,
    const std::vector<Line>& framedLines,
    const std::unordered_map<std::string, std::optional<std::string>>& pinFolderById,
    std::optional<std::string_view> carryingPinId) {
    if (framedLines.empty()) return std::nullopt;

    if (y < framedLines.front().minY) {
        std::optional<std::string> firstTop;
        for (const auto& l : framedLines) {
            if (l.kind == Line::Kind::Pin && l.depth == 0 &&
                (!carryingPinId || l.pinId != *carryingPinId)) {
                firstTop = l.pinId;
                break;
            }
        }
        return Place{std::nullopt, firstTop, false};
    }

    if (y > framedLines.back().maxY) {
        return Place{std::nullopt, std::nullopt, false};
    }

    for (const auto& l : framedLines) {
        if (carryingPinId && l.kind == Line::Kind::Pin && l.pinId == *carryingPinId) continue;
        if (y < l.minY || y > l.maxY) continue;

        if (l.kind == Line::Kind::Folder) {
            if (l.folder.isLive()) return std::nullopt;
            return Place{l.folder.id, std::nullopt, false};
        }
        if (l.kind == Line::Kind::Pin) {
            std::optional<std::string> fId;
            if (const auto it = pinFolderById.find(l.pinId); it != pinFolderById.end()) {
                fId = it->second;
            }
            return Place{fId, l.pinId, y > l.midY()};
        }
        return std::nullopt;
    }

    return std::nullopt;
}

std::optional<PinTree::FolderPlace> PinTree::folderPlace(
    double y,
    const std::vector<Line>& framedLines,
    const std::vector<models::PinFolder>& folders,
    const std::unordered_map<std::string, std::optional<std::string>>& pinFolderById,
    std::string_view carryingFolderId) {
    const auto clean = sanitized(folders);
    if (!findFolder(clean, carryingFolderId)) return std::nullopt;

    std::vector<const Line*> usable;
    usable.reserve(framedLines.size());
    for (const auto& l : framedLines) {
        if (l.kind == Line::Kind::Folder && l.folder.id == carryingFolderId) continue;
        usable.push_back(&l);
    }
    if (usable.empty()) return std::nullopt;

    auto insideTarget = [&](std::optional<std::string_view> parent) -> bool {
        if (!parent) return false;
        if (*parent == carryingFolderId) return true;
        const auto anc = ancestors(*parent, clean);
        return std::find(anc.begin(), anc.end(), carryingFolderId) != anc.end();
    };

    auto fits = [&](const FolderPlace& p) -> std::optional<FolderPlace> {
        const std::optional<std::string_view> pv =
            p.parent ? std::optional<std::string_view>(*p.parent) : std::nullopt;
        return canMove(carryingFolderId, pv, clean) ? std::optional<FolderPlace>(p) : std::nullopt;
    };

    if (y < usable.front()->minY) {
        std::optional<std::string> firstTop;
        for (const auto& f : clean) {
            if (!f.parent.has_value() && f.id != carryingFolderId) {
                firstTop = f.id;
                break;
            }
        }
        return fits(FolderPlace{std::nullopt, firstTop});
    }

    if (y > usable.back()->maxY) {
        return fits(FolderPlace{std::nullopt, std::nullopt});
    }

    for (const Line* l : usable) {
        if (y < l->minY || y > l->maxY) continue;
        if (l->kind == Line::Kind::Folder) {
            if (l->folder.id == carryingFolderId || insideTarget(l->folder.id)) return std::nullopt;
            if (l->folder.isLive() || y < l->minY + l->height() / 3.0) {
                return fits(FolderPlace{l->folder.parent, l->folder.id});
            }
            return fits(FolderPlace{l->folder.id, std::nullopt});
        }
        if (l->kind == Line::Kind::Pin) {
            std::optional<std::string> parent;
            if (const auto it = pinFolderById.find(l->pinId); it != pinFolderById.end()) {
                parent = it->second;
            }
            const std::optional<std::string_view> pv =
                parent ? std::optional<std::string_view>(*parent) : std::nullopt;
            if (insideTarget(pv)) return std::nullopt;
            return fits(FolderPlace{parent, std::nullopt});
        }
        return std::nullopt;
    }

    return std::nullopt;
}

std::vector<models::PinFolder> PinTree::moving(std::string_view folderId,
                                               const FolderPlace& target,
                                               const std::vector<models::PinFolder>& folders) {
    if (target.before && *target.before == folderId) return folders;
    auto out = folders;
    const auto it = std::find_if(out.begin(), out.end(), [&](const models::PinFolder& f) {
        return f.id == folderId;
    });
    if (it == out.end()) return folders;

    models::PinFolder moved = std::move(*it);
    out.erase(it);
    moved.parent = target.parent;

    size_t insertIdx = out.size();
    if (target.before) {
        const auto bit = std::find_if(out.begin(), out.end(), [&](const models::PinFolder& f) {
            return f.id == *target.before;
        });
        if (bit != out.end()) insertIdx = static_cast<size_t>(bit - out.begin());
    } else {
        for (size_t i = out.size(); i-- > 0;) {
            if (out[i].parent == target.parent) {
                insertIdx = i + 1;
                break;
            }
        }
    }
    out.insert(out.begin() + static_cast<ptrdiff_t>(insertIdx), std::move(moved));
    return out;
}

std::vector<models::PinFolder> PinTree::withoutEmpty(const std::vector<models::PinFolder>& folders,
                                                     const std::unordered_set<std::string>& keeping,
                                                     const std::vector<PinRef>& pins) {
    std::unordered_set<std::string> full;
    for (const auto& p : pins) {
        if (!p.folder) continue;
        full.insert(*p.folder);
        for (const auto& anc : ancestors(*p.folder, folders)) {
            full.insert(anc);
        }
    }
    std::vector<models::PinFolder> out;
    for (const auto& f : folders) {
        if (keeping.contains(f.id) || f.isLive() || full.contains(f.id)) {
            out.push_back(f);
        }
    }
    return out;
}

PinTree::ImportResult PinTree::fromArc(const std::vector<ImportNode>& nodes,
                                       std::vector<models::PinFolder> folders,
                                       std::optional<std::string_view> parent) {
    ImportResult res{std::move(folders), {}};
    const int d = parent ? depth(*parent, res.folders) : 0;

    auto walk = [&](auto& self,
                    const std::vector<ImportNode>& list,
                    std::optional<std::string> curParent,
                    int curDepth) -> void {
        for (const auto& node : list) {
            if (!node.isFolder) {
                res.placed.emplace_back(node.itemId, curParent);
                continue;
            }
            if (curDepth >= maxDepth) {
                self(self, node.children, curParent, curDepth);
                continue;
            }
            std::optional<std::string> reusedId;
            for (const auto& existing : res.folders) {
                if (existing.parent == curParent && !existing.isLive() &&
                    eqCaseInsensitiveAscii(existing.name, node.title)) {
                    reusedId = existing.id;
                    break;
                }
            }
            if (!reusedId) {
                models::PinFolder created;
                created.id = TabSessionCodec::newUuid();
                created.name = node.title;
                created.parent = curParent;
                reusedId = created.id;
                res.folders.push_back(std::move(created));
            }
            self(self, node.children, reusedId, curDepth + 1);
        }
    };

    const std::optional<std::string> pStr = parent ? std::optional<std::string>(*parent) : std::nullopt;
    walk(walk, nodes, pStr, d);
    return res;
}

std::vector<models::PinDef> PinTree::ordered(const std::vector<models::PinDef>& pins,
                                           const std::vector<models::PinFolder>& folders) {
    std::vector<PinRef> refs;
    refs.reserve(pins.size());
    std::unordered_map<std::string, models::PinDef> byId;
    byId.reserve(pins.size());
    for (const auto& p : pins) {
        refs.push_back(PinRef{p.id, p.folder, std::nullopt});
        byId.emplace(p.id, p);
    }
    const auto ids = orderedPinIds(refs, folders);
    std::vector<models::PinDef> out;
    out.reserve(ids.size());
    for (const auto& id : ids) {
        if (const auto it = byId.find(id); it != byId.end()) {
            out.push_back(it->second);
        }
    }
    return out;
}

std::vector<PinTree::MenuEntry> PinTree::folderMenuEntries(const std::vector<models::PinFolder>& folders) {
    std::vector<models::PinFolder> openNonLive;
    for (auto f : folders) {
        if (f.isLive()) continue;
        f.collapsed = false;
        openNonLive.push_back(std::move(f));
    }
    const auto ls = lines({}, openNonLive, std::nullopt);
    std::vector<MenuEntry> entries;
    for (const auto& l : ls) {
        if (l.kind != Line::Kind::Folder) continue;
        std::string indent(static_cast<size_t>(l.depth * 4), ' ');
        entries.push_back(MenuEntry{l.folder.id, indent + l.folder.name, l.depth});
    }
    return entries;
}

} // namespace search::core
