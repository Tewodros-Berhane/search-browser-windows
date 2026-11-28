#include "core/Store.hpp"

#include <shlobj.h>
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cctype>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace search::core {

namespace {

std::optional<std::wstring> readEnv(const wchar_t* name) {
    wchar_t stackBuf[256]{};
    const DWORD len = GetEnvironmentVariableW(name, stackBuf, static_cast<DWORD>(std::size(stackBuf)));
    if (len == 0) {
        return std::nullopt;
    }
    if (len < std::size(stackBuf)) {
        return std::wstring(stackBuf, len);
    }
    std::wstring heapBuf(len, L'\0');
    const DWORD copied = GetEnvironmentVariableW(name, heapBuf.data(), len);
    if (copied == 0 || copied >= len) {
        return std::nullopt;
    }
    heapBuf.resize(copied);
    return heapBuf;
}

std::string wideToAsciiLower(std::wstring_view w) {
    std::string out;
    out.reserve(w.size());
    for (wchar_t ch : w) {
        if (ch >= 0 && ch <= 127) {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }
    }
    return out;
}

bool isFromBuildFolder() noexcept {
    wchar_t exePath[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len == 0) {
        return false;
    }
    std::wstring_view view(exePath, len);
    std::wstring lower;
    lower.reserve(view.size());
    for (wchar_t ch : view) {
        lower.push_back((ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch + (L'a' - L'A')) : ch);
    }
    return lower.find(L"\\build\\") != std::wstring::npos || lower.find(L"/build/") != std::wstring::npos;
}

std::filesystem::path localAppDataDir() {
    PWSTR rawPath = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &rawPath);
    struct CoTaskGuard {
        PWSTR ptr = nullptr;
        ~CoTaskGuard() {
            if (ptr) CoTaskMemFree(ptr);
        }
    } guard{rawPath};

    if (SUCCEEDED(hr) && rawPath) {
        return std::filesystem::path(rawPath);
    }
    if (auto fallback = readEnv(L"LOCALAPPDATA")) {
        return std::filesystem::path(*fallback);
    }
    return std::filesystem::temp_directory_path();
}

struct CoTaskFileHandle {
    HANDLE h = INVALID_HANDLE_VALUE;
    ~CoTaskFileHandle() {
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }
    CoTaskFileHandle(const CoTaskFileHandle&) = delete;
    CoTaskFileHandle& operator=(const CoTaskFileHandle&) = delete;
    explicit CoTaskFileHandle(HANDLE handle) noexcept : h(handle) {}
};

bool writeAllBytes(const std::filesystem::path& filePath, std::string_view data) noexcept {
    CoTaskFileHandle fh(CreateFileW(
        filePath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (fh.h == INVALID_HANDLE_VALUE) {
        return false;
    }
    size_t offset = 0;
    while (offset < data.size()) {
        const size_t remaining = data.size() - offset;
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, 1U << 20));
        DWORD written = 0;
        if (!WriteFile(fh.h, data.data() + offset, chunk, &written, nullptr) || written == 0) {
            return false;
        }
        offset += written;
    }
    return true;
}

class DiskWorker {
public:
    static DiskWorker& instance() {
        static DiskWorker worker;
        return worker;
    }

    DiskWorker() : thread_([this] { run(); }) {}

    ~DiskWorker() {
        {
            std::lock_guard<std::mutex> lk(queueMutex_);
            stopping_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    DiskWorker(const DiskWorker&) = delete;
    DiskWorker& operator=(const DiskWorker&) = delete;

    void write(const std::filesystem::path& target, bool now, Disk::EncodeFn encode) {
        const std::wstring key = normalizeKey(target);
        uint64_t turn = 0;
        {
            std::lock_guard<std::mutex> lk(stateMutex_);
            turn = ++counter_;
            newest_[key] = turn;
        }

        auto task = [this, target, key, turn, encode = std::move(encode)]() {
            if (!isCurrent(key, turn)) {
                return;
            }
            const auto payload = encode ? encode() : std::nullopt;
            if (!payload.has_value() || !isCurrent(key, turn)) {
                return;
            }

            std::error_code ec;
            const auto parent = target.parent_path();
            if (!parent.empty()) {
                std::filesystem::create_directories(parent, ec);
            }
            const std::filesystem::path tempPath =
                parent / (L"." + target.filename().wstring() + L"." + std::to_wstring(turn) + L".writing");

            if (!writeAllBytes(tempPath, *payload)) {
                std::filesystem::remove(tempPath, ec);
                return;
            }

            std::lock_guard<std::mutex> lk(stateMutex_);
            if (newest_[key] == turn &&
                MoveFileExW(tempPath.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING) != 0) {
                return;
            }
            std::filesystem::remove(tempPath, ec);
        };

        if (now) {
            task();
        } else {
            enqueue(std::move(task));
        }
    }

    void remove(const std::filesystem::path& target) {
        const std::wstring key = normalizeKey(target);
        uint64_t turn = 0;
        {
            std::lock_guard<std::mutex> lk(stateMutex_);
            turn = ++counter_;
            newest_[key] = turn;
        }

        enqueue([this, target, key, turn]() {
            std::lock_guard<std::mutex> lk(stateMutex_);
            if (newest_[key] != turn) {
                return;
            }
            std::error_code ec;
            std::filesystem::remove(target, ec);
        });
    }

    void drain() {
        std::unique_lock<std::mutex> lk(queueMutex_);
        const uint64_t targetSeq = enqueuedSeq_;
        doneCv_.wait(lk, [this, targetSeq] { return completedSeq_ >= targetSeq; });
    }

private:
    static std::wstring normalizeKey(const std::filesystem::path& p) {
        std::error_code ec;
        auto norm = std::filesystem::weakly_canonical(p, ec);
        if (ec) {
            norm = p.lexically_normal();
        }
        std::wstring s = norm.wstring();
        for (wchar_t& ch : s) {
            if (ch >= L'A' && ch <= L'Z') {
                ch = static_cast<wchar_t>(ch + (L'a' - L'A'));
            }
        }
        return s;
    }

    bool isCurrent(const std::wstring& key, uint64_t turn) {
        std::lock_guard<std::mutex> lk(stateMutex_);
        const auto it = newest_.find(key);
        return it != newest_.end() && it->second == turn;
    }

    void enqueue(std::function<void()> fn) {
        {
            std::lock_guard<std::mutex> lk(queueMutex_);
            ++enqueuedSeq_;
            queue_.push_back({enqueuedSeq_, std::move(fn)});
        }
        cv_.notify_one();
    }

    void run() {
        while (true) {
            QueuedItem item;
            {
                std::unique_lock<std::mutex> lk(queueMutex_);
                cv_.wait(lk, [this] { return stopping_ || !queue_.empty(); });
                if (stopping_ && queue_.empty()) {
                    return;
                }
                item = std::move(queue_.front());
                queue_.pop_front();
            }
            if (item.fn) {
                item.fn();
            }
            {
                std::lock_guard<std::mutex> lk(queueMutex_);
                completedSeq_ = item.seq;
            }
            doneCv_.notify_all();
        }
    }

    struct QueuedItem {
        uint64_t seq = 0;
        std::function<void()> fn;
    };

    std::mutex stateMutex_;
    std::unordered_map<std::wstring, uint64_t> newest_;
    uint64_t counter_ = 0;

    std::mutex queueMutex_;
    std::condition_variable cv_;
    std::condition_variable doneCv_;
    std::deque<QueuedItem> queue_;
    uint64_t enqueuedSeq_ = 0;
    uint64_t completedSeq_ = 0;
    bool stopping_ = false;
    std::thread thread_;
};

} // namespace

bool Store::testing() noexcept {
    static const bool fromBuild = isFromBuildFolder();
    return readEnv(L"SEARCH_PROBE").has_value() || fromBuild;
}

std::string Store::sanitizeWorld(std::string_view raw) {
    std::string cleaned;
    cleaned.reserve(raw.size());
    for (unsigned char ch : raw) {
        const char lower = static_cast<char>(std::tolower(ch));
        if ((lower >= 'a' && lower <= 'z') || (lower >= '0' && lower <= '9') || lower == '-') {
            cleaned.push_back(lower);
        }
    }
    if (cleaned.empty() || cleaned == "1" || cleaned == "test") {
        return "test";
    }
    return cleaned;
}

std::optional<std::string> Store::world() {
    if (!testing()) {
        return std::nullopt;
    }
    const auto probe = readEnv(L"SEARCH_PROBE");
    if (!probe.has_value()) {
        return std::string("test");
    }
    return sanitizeWorld(wideToAsciiLower(*probe));
}

bool Store::measuring() noexcept {
    return testing() && readEnv(L"SEARCH_MEASURE").has_value();
}

std::filesystem::path Store::folder() {
    const auto w = world();
    std::filesystem::path base;
    if (w.has_value()) {
        if (auto testRoot = readEnv(L"SEARCH_TEST_ROOT"); testRoot.has_value() && !testRoot->empty()) {
            base = std::filesystem::path(*testRoot);
        } else {
            base = localAppDataDir();
        }
        std::wstring dirName = L"Search (";
        for (char c : *w) {
            dirName.push_back(static_cast<wchar_t>(c));
        }
        dirName.push_back(L')');
        return base / dirName;
    }
    return localAppDataDir() / L"Search";
}

std::filesystem::path Store::file(std::wstring_view name) {
    return folder() / std::filesystem::path(name);
}

std::optional<std::filesystem::path> Store::quarantine(const std::filesystem::path& target) {
    std::error_code ec;
    if (!std::filesystem::exists(target, ec)) {
        return std::nullopt;
    }
    const auto nowSec = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    const std::wstring stem = target.stem().wstring();
    const std::wstring ext = target.extension().wstring();
    const std::filesystem::path dir = target.parent_path();

    for (int attempt = 0; attempt < 16; ++attempt) {
        std::wstring candidateName = stem + L".unreadable-" + std::to_wstring(nowSec);
        if (attempt > 0) {
            candidateName += L"-" + std::to_wstring(attempt);
        }
        candidateName += ext;
        const std::filesystem::path aside = dir / candidateName;
        if (!std::filesystem::exists(aside, ec)) {
            std::filesystem::rename(target, aside, ec);
            if (!ec) {
                return aside;
            }
        }
    }
    return std::nullopt;
}

void Disk::write(const std::filesystem::path& target, bool now, EncodeFn encode) {
    DiskWorker::instance().write(target, now, std::move(encode));
}

void Disk::remove(const std::filesystem::path& target) {
    DiskWorker::instance().remove(target);
}

void Disk::drain() {
    DiskWorker::instance().drain();
}

} // namespace search::core
