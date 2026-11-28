#include "ui/WindowFrame.hpp"
#include "core/Store.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <unordered_set>

#if defined(SEARCH_HAS_NLOHMANN_JSON) && SEARCH_HAS_NLOHMANN_JSON
#include <nlohmann/json.hpp>
#endif

namespace search::ui {

WindowRect WindowFrame::clampToWorkArea(const WindowRect& r,
                                        const WindowRect& workArea,
                                        int minWidth,
                                        int minHeight) noexcept {
    WindowRect out = r;
    const int waW = std::max(1, workArea.width);
    const int waH = std::max(1, workArea.height);
    const int effMinW = std::min(minWidth, waW);
    const int effMinH = std::min(minHeight, waH);

    out.width = std::clamp(out.width, effMinW, waW);
    out.height = std::clamp(out.height, effMinH, waH);

    const int maxX = workArea.x + waW - out.width;
    const int maxY = workArea.y + waH - out.height;
    out.x = std::clamp(out.x, workArea.x, std::max(workArea.x, maxX));
    out.y = std::clamp(out.y, workArea.y, std::max(workArea.y, maxY));
    return out;
}

std::vector<WindowRecord> WindowFrame::carried(const std::vector<WindowRecord>& open,
                                               const std::vector<WindowRecord>& stored) {
    std::vector<WindowRecord> out = open;
    std::unordered_set<std::string> seen;
    seen.reserve(open.size() + stored.size());
    for (const auto& rec : open) {
        if (!rec.id.empty()) {
            seen.insert(rec.id);
        }
    }
    for (size_t i = 1; i < stored.size(); ++i) {
        const auto& rec = stored[i];
        if (rec.id.empty() || seen.insert(rec.id).second) {
            out.push_back(rec);
        }
    }
    return out;
}

std::vector<WindowRecord> WindowFrame::loadRecords(const std::filesystem::path& file) {
#if defined(SEARCH_HAS_NLOHMANN_JSON) && SEARCH_HAS_NLOHMANN_JSON
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        return {};
    }
    std::ifstream in(file, std::ios::binary);
    if (!in.is_open()) {
        return {};
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    in.close();
    const std::string raw = ss.str();
    if (raw.empty()) {
        return {};
    }

    try {
        const auto doc = nlohmann::json::parse(raw);
        if (!doc.is_array()) {
            core::Store::quarantine(file);
            return {};
        }
        std::vector<WindowRecord> out;
        out.reserve(doc.size());
        for (const auto& item : doc) {
            if (!item.is_object()) continue;
            WindowRecord rec;
            if (item.contains("id") && item["id"].is_string()) {
                rec.id = item["id"].get<std::string>();
            }
            if (item.contains("space") && item["space"].is_string()) {
                rec.space = item["space"].get<std::string>();
            }
            if (item.contains("frame") && item["frame"].is_object()) {
                const auto& f = item["frame"];
                WindowRect rect;
                rect.x = f.value("x", 0);
                rect.y = f.value("y", 0);
                rect.width = f.value("width", 0);
                rect.height = f.value("height", 0);
                rect.maximized = f.value("maximized", false);
                if (isValid(rect)) {
                    rec.frame = rect;
                }
            }
            if (item.contains("merge") && item["merge"].is_string()) {
                rec.merge = item["merge"].get<std::string>();
            }
            if (item.contains("tucked") && item["tucked"].is_boolean()) {
                rec.tucked = item["tucked"].get<bool>();
            }
            if (item.contains("folded") && item["folded"].is_boolean()) {
                rec.folded = item["folded"].get<bool>();
            }
            if (item.contains("rows") && item["rows"].is_array()) {
                std::vector<std::string> rvec;
                for (const auto& r : item["rows"]) {
                    if (r.is_string()) {
                        rvec.push_back(r.get<std::string>());
                    }
                }
                rec.rows = std::move(rvec);
            }
            out.push_back(std::move(rec));
        }
        return out;
    } catch (...) {
        core::Store::quarantine(file);
        return {};
    }
#else
    (void)file;
    return {};
#endif
}

void WindowFrame::saveRecords(const std::filesystem::path& file,
                              const std::vector<WindowRecord>& records,
                              bool now) {
#if defined(SEARCH_HAS_NLOHMANN_JSON) && SEARCH_HAS_NLOHMANN_JSON
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& rec : records) {
        nlohmann::json obj = nlohmann::json::object();
        obj["id"] = rec.id;
        obj["space"] = rec.space;
        if (rec.frame.has_value() && isValid(*rec.frame)) {
            obj["frame"] = {
                {"x", rec.frame->x},
                {"y", rec.frame->y},
                {"width", rec.frame->width},
                {"height", rec.frame->height},
                {"maximized", rec.frame->maximized},
            };
        }
        if (rec.merge.has_value()) obj["merge"] = *rec.merge;
        if (rec.tucked.has_value()) obj["tucked"] = *rec.tucked;
        if (rec.folded.has_value()) obj["folded"] = *rec.folded;
        if (rec.rows.has_value()) obj["rows"] = *rec.rows;
        arr.push_back(std::move(obj));
    }
    const std::string payload = arr.dump(2);
    core::Disk::write(file, now, [payload]() { return payload; });
#else
    (void)file;
    (void)records;
    (void)now;
#endif
}

} // namespace search::ui
