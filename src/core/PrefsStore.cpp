#include "core/PrefsStore.hpp"

#include "core/Store.hpp"

#include <fstream>
#include <sstream>

namespace search::core {

PrefsStore::PrefsStore() : PrefsStore(Store::file(L"prefs.json")) {}

PrefsStore::PrefsStore(std::filesystem::path filePath) : path_(std::move(filePath)) {
    loadFromDisk();
}

void PrefsStore::loadFromDisk() {
    std::lock_guard<std::mutex> lk(mutex_);
    std::error_code ec;
    if (!std::filesystem::exists(path_, ec)) {
        data_ = nlohmann::json::object();
        return;
    }
    std::ifstream in(path_, std::ios::binary);
    if (!in) {
        data_ = nlohmann::json::object();
        return;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string raw = ss.str();
    in.close();

    auto parsed = nlohmann::json::parse(raw, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        Store::quarantine(path_);
        data_ = nlohmann::json::object();
        return;
    }
    data_ = std::move(parsed);
}

bool PrefsStore::reload() {
    std::error_code ec;
    nlohmann::json next = nlohmann::json::object();
    if (std::filesystem::exists(path_, ec)) {
        std::ifstream in(path_, std::ios::binary);
        if (in) {
            std::ostringstream ss;
            ss << in.rdbuf();
            in.close();
            auto parsed = nlohmann::json::parse(ss.str(), nullptr, false);
            if (parsed.is_discarded() || !parsed.is_object()) {
                Store::quarantine(path_);
            } else {
                next = std::move(parsed);
            }
        }
    }

    std::lock_guard<std::mutex> lk(mutex_);
    if (data_ == next) {
        return false;
    }
    data_ = std::move(next);
    return true;
}

void PrefsStore::flush() {
    std::string serialized;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        serialized = data_.dump(2) + "\n";
    }
    Disk::write(path_, true, [payload = std::move(serialized)]() -> std::optional<std::string> {
        return payload;
    });
    Disk::drain();
}

void PrefsStore::scheduleSaveLocked(bool now) {
    std::string serialized = data_.dump(2) + "\n";
    Disk::write(path_, now, [payload = std::move(serialized)]() -> std::optional<std::string> {
        return payload;
    });
}

bool PrefsStore::contains(std::string_view key) const {
    std::lock_guard<std::mutex> lk(mutex_);
    return data_.contains(key);
}

std::optional<bool> PrefsStore::getBool(std::string_view key) const {
    std::lock_guard<std::mutex> lk(mutex_);
    const auto it = data_.find(key);
    if (it != data_.end() && it->is_boolean()) {
        return it->get<bool>();
    }
    return std::nullopt;
}

std::optional<int> PrefsStore::getInt(std::string_view key) const {
    std::lock_guard<std::mutex> lk(mutex_);
    const auto it = data_.find(key);
    if (it != data_.end() && it->is_number_integer()) {
        return it->get<int>();
    }
    return std::nullopt;
}

std::optional<double> PrefsStore::getDouble(std::string_view key) const {
    std::lock_guard<std::mutex> lk(mutex_);
    const auto it = data_.find(key);
    if (it != data_.end() && it->is_number()) {
        return it->get<double>();
    }
    return std::nullopt;
}

std::optional<std::string> PrefsStore::getString(std::string_view key) const {
    std::lock_guard<std::mutex> lk(mutex_);
    const auto it = data_.find(key);
    if (it != data_.end() && it->is_string()) {
        return it->get<std::string>();
    }
    return std::nullopt;
}

std::optional<std::vector<std::string>> PrefsStore::getStringArray(std::string_view key) const {
    std::lock_guard<std::mutex> lk(mutex_);
    const auto it = data_.find(key);
    if (it == data_.end() || !it->is_array()) {
        return std::nullopt;
    }
    std::vector<std::string> out;
    out.reserve(it->size());
    for (const auto& elem : *it) {
        if (!elem.is_string()) {
            return std::nullopt;
        }
        out.push_back(elem.get<std::string>());
    }
    return out;
}

std::optional<nlohmann::json> PrefsStore::getRaw(std::string_view key) const {
    std::lock_guard<std::mutex> lk(mutex_);
    const auto it = data_.find(key);
    if (it != data_.end()) {
        return *it;
    }
    return std::nullopt;
}

bool PrefsStore::boolOr(std::string_view key, bool fallback) const {
    return getBool(key).value_or(fallback);
}

int PrefsStore::intOr(std::string_view key, int fallback) const {
    return getInt(key).value_or(fallback);
}

void PrefsStore::setBool(std::string_view key, bool value) {
    setRaw(key, nlohmann::json(value));
}

void PrefsStore::setInt(std::string_view key, int value) {
    setRaw(key, nlohmann::json(value));
}

void PrefsStore::setDouble(std::string_view key, double value) {
    setRaw(key, nlohmann::json(value));
}

void PrefsStore::setString(std::string_view key, std::string value) {
    setRaw(key, nlohmann::json(std::move(value)));
}

void PrefsStore::setStringArray(std::string_view key, const std::vector<std::string>& value) {
    setRaw(key, nlohmann::json(value));
}

void PrefsStore::setRaw(std::string_view key, nlohmann::json value) {
    std::lock_guard<std::mutex> lk(mutex_);
    const std::string k(key);
    const auto it = data_.find(k);
    if (it != data_.end() && *it == value) {
        return;
    }
    data_[k] = std::move(value);
    scheduleSaveLocked();
}

void PrefsStore::remove(std::string_view key) {
    std::lock_guard<std::mutex> lk(mutex_);
    const std::string k(key);
    if (data_.erase(k) > 0) {
        scheduleSaveLocked();
    }
}

} // namespace search::core
