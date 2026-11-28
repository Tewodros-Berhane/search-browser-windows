#include "core/FileWatcher.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

namespace search::core {

namespace {

std::wstring toLowerWide(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        out.push_back((ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch + (L'a' - L'A')) : ch);
    }
    return out;
}

struct WinHandle {
    HANDLE h = INVALID_HANDLE_VALUE;
    WinHandle() = default;
    explicit WinHandle(HANDLE handle) noexcept : h(handle) {}
    ~WinHandle() { reset(); }
    void reset(HANDLE next = INVALID_HANDLE_VALUE) noexcept {
        if (h != INVALID_HANDLE_VALUE && h != nullptr) {
            CloseHandle(h);
        }
        h = next;
    }
    bool valid() const noexcept { return h != INVALID_HANDLE_VALUE && h != nullptr; }
    WinHandle(const WinHandle&) = delete;
    WinHandle& operator=(const WinHandle&) = delete;
};

} // namespace

struct FileWatcher::Impl {
    std::filesystem::path dirPath;
    std::wstring targetNameLower;
    Callback callback;
    WinHandle dirHandle;
    WinHandle ovEvent;
    WinHandle stopEvent;
    WinHandle readyEvent;
    std::atomic<bool> running{false};
    std::thread worker;

    ~Impl() { stop(); }

    bool start(const std::filesystem::path& file, Callback cb) {
        stop();
        dirPath = file.parent_path();
        targetNameLower = toLowerWide(file.filename().wstring());
        if (dirPath.empty() || targetNameLower.empty() || !cb) {
            return false;
        }
        std::error_code ec;
        std::filesystem::create_directories(dirPath, ec);

        dirHandle.reset(CreateFileW(
            dirPath.c_str(),
            FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
            nullptr));
        if (!dirHandle.valid()) {
            return false;
        }

        ovEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        stopEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        readyEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!ovEvent.valid() || !stopEvent.valid() || !readyEvent.valid()) {
            dirHandle.reset();
            ovEvent.reset();
            stopEvent.reset();
            readyEvent.reset();
            return false;
        }

        callback = std::move(cb);
        running.store(true);
        worker = std::thread([this] { run(); });
        WaitForSingleObject(readyEvent.h, 2000);
        return true;
    }

    void stop() {
        const bool wasRunning = running.exchange(false);
        if (stopEvent.valid()) {
            SetEvent(stopEvent.h);
        }
        if (wasRunning && worker.joinable()) {
            worker.join();
        } else if (worker.joinable()) {
            worker.join();
        }
        dirHandle.reset();
        ovEvent.reset();
        stopEvent.reset();
        readyEvent.reset();
    }

    bool bufferMatchesTarget(const std::vector<BYTE>& buf, DWORD bytesReturned) const {
        if (bytesReturned == 0) {
            return true; // Overflow: conservatively treat as potential change
        }
        size_t offset = 0;
        while (offset + sizeof(FILE_NOTIFY_INFORMATION) <= bytesReturned) {
            const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(buf.data() + offset);
            const size_t charCount = info->FileNameLength / sizeof(wchar_t);
            const std::wstring changedName = toLowerWide(std::wstring_view(info->FileName, charCount));
            // Match exact filename or atomic rename temp/target transitions
            if (changedName == targetNameLower) {
                return true;
            }
            if (info->NextEntryOffset == 0) {
                break;
            }
            offset += info->NextEntryOffset;
        }
        return false;
    }

    void run() {
        std::vector<BYTE> buffer(16 * 1024);
        bool pendingNotification = false;
        bool readPending = false;
        bool signaledReady = false;
        auto lastEventTime = std::chrono::steady_clock::now();
        constexpr auto kDebounce = std::chrono::milliseconds(40);
        OVERLAPPED ov{};

        while (running.load()) {
            if (!readPending) {
                ResetEvent(ovEvent.h);
                ov = OVERLAPPED{};
                ov.hEvent = ovEvent.h;

                DWORD bytes = 0;
                const BOOL issued = ReadDirectoryChangesW(
                    dirHandle.h,
                    buffer.data(),
                    static_cast<DWORD>(buffer.size()),
                    FALSE,
                    FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE,
                    &bytes,
                    &ov,
                    nullptr);
                if (!issued) {
                    break;
                }
                readPending = true;
                if (!signaledReady) {
                    signaledReady = true;
                    SetEvent(readyEvent.h);
                }
            }

            DWORD timeoutMs = INFINITE;
            if (pendingNotification) {
                const auto elapsed = std::chrono::steady_clock::now() - lastEventTime;
                if (elapsed >= kDebounce) {
                    timeoutMs = 0;
                } else {
                    const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(kDebounce - elapsed).count();
                    timeoutMs = static_cast<DWORD>((std::max)(static_cast<long long>(1), rem));
                }
            }

            const HANDLE waitHandles[2] = {stopEvent.h, ovEvent.h};
            const DWORD waitRes = WaitForMultipleObjects(2, waitHandles, FALSE, timeoutMs);

            if (waitRes == WAIT_OBJECT_0 || !running.load()) {
                break;
            }

            if (waitRes == WAIT_OBJECT_0 + 1) {
                readPending = false;
                DWORD transferred = 0;
                if (GetOverlappedResult(dirHandle.h, &ov, &transferred, FALSE) &&
                    bufferMatchesTarget(buffer, transferred)) {
                    pendingNotification = true;
                    lastEventTime = std::chrono::steady_clock::now();
                }
            } else if (waitRes == WAIT_TIMEOUT) {
                if (pendingNotification &&
                    (std::chrono::steady_clock::now() - lastEventTime) >= kDebounce) {
                    pendingNotification = false;
                    if (callback) {
                        callback();
                    }
                }
            } else {
                break;
            }
        }

        if (!signaledReady) {
            SetEvent(readyEvent.h);
        }
        if (readPending) {
            CancelIoEx(dirHandle.h, &ov);
            DWORD unused = 0;
            GetOverlappedResult(dirHandle.h, &ov, &unused, TRUE);
        }
    }
};

FileWatcher::FileWatcher() = default;
FileWatcher::~FileWatcher() { stop(); }

bool FileWatcher::start(const std::filesystem::path& file, Callback onChange) {
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    return impl_->start(file, std::move(onChange));
}

void FileWatcher::stop() {
    if (impl_) {
        impl_->stop();
    }
}

bool FileWatcher::isRunning() const noexcept {
    return impl_ && impl_->running.load();
}

} // namespace search::core
