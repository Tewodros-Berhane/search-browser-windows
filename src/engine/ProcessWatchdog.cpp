#include "engine/ProcessWatchdog.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

namespace search::engine {

bool ProcessWatchdog::isRunaway(uint64_t startCpu100Ns,
                                uint64_t endCpu100Ns,
                                double elapsedSeconds,
                                bool sameProcessStart,
                                bool stillShared,
                                bool isExtensionProcess) noexcept {
    if (isExtensionProcess || stillShared || !sameProcessStart || elapsedSeconds <= 0.0) {
        return false;
    }
    if (endCpu100Ns < startCpu100Ns) {
        return false;
    }
    const double cpuSeconds = static_cast<double>(endCpu100Ns - startCpu100Ns) * 1e-7;
    return cpuSeconds >= (elapsedSeconds * cpuBusyRatio);
}

bool ProcessWatchdog::queryProcessSample(uint32_t pid, Sample& out) noexcept {
    if (pid == 0) {
        return false;
    }
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) {
        return false;
    }
    FILETIME ftCreate{}, ftExit{}, ftKernel{}, ftUser{};
    const BOOL ok = GetProcessTimes(h, &ftCreate, &ftExit, &ftKernel, &ftUser);
    CloseHandle(h);
    if (!ok) {
        return false;
    }
    auto toU64 = [](const FILETIME& ft) noexcept -> uint64_t {
        return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | static_cast<uint64_t>(ft.dwLowDateTime);
    };
    out.creationTime100Ns = toU64(ftCreate);
    out.cpuTime100Ns = toU64(ftKernel) + toU64(ftUser);
    return true;
#else
    (void)out;
    return false;
#endif
}

void ProcessWatchdog::watch(uint32_t pid, bool isExtensionProcess, Clock::time_point now) {
    if (isExtensionProcess || pid == 0) {
        return;
    }
    Sample start{};
    if (!queryProcessSample(pid, start)) {
        return;
    }
    Watched w;
    w.pid = pid;
    w.start = start;
    w.startedAt = now;
    w.deadline = now + std::chrono::milliseconds(static_cast<long long>(settleWaitSeconds * 1000.0));
    watched_.push_back(w);
}

std::vector<uint32_t> ProcessWatchdog::tick(const IsSharedFn& isShared, Clock::time_point now) {
    std::vector<uint32_t> terminated;
    std::vector<Watched> remaining;
    remaining.reserve(watched_.size());

    for (const auto& w : watched_) {
        if (now < w.deadline) {
            remaining.push_back(w);
            continue;
        }
        Sample end{};
        if (!queryProcessSample(w.pid, end)) {
            continue;
        }
        const bool sameProc = (end.creationTime100Ns == w.start.creationTime100Ns);
        const bool shared = isShared ? isShared(w.pid) : false;
        const double elapsed =
            std::chrono::duration<double>(now - w.startedAt).count();
        if (isRunaway(w.start.cpuTime100Ns, end.cpuTime100Ns, elapsed, sameProc, shared, false)) {
#ifdef _WIN32
            HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, w.pid);
            if (h) {
                wchar_t exeBuf[MAX_PATH]{};
                DWORD exeLen = MAX_PATH;
                bool isRendererTarget = true;
                if (QueryFullProcessImageNameW(h, 0, exeBuf, &exeLen) && exeLen > 0) {
                    std::wstring_view exeView(exeBuf, exeLen);
                    const auto slash = exeView.find_last_of(L"\\/");
                    const auto base = (slash != std::wstring_view::npos) ? exeView.substr(slash + 1) : exeView;
                    isRendererTarget = (_wcsicmp(base.data(), L"msedgewebview2.exe") == 0);
                }
                if (isRendererTarget && TerminateProcess(h, 1)) {
                    terminated.push_back(w.pid);
                }
                CloseHandle(h);
            }
#endif
        }
    }

    watched_ = std::move(remaining);
    return terminated;
}

} // namespace search::engine
