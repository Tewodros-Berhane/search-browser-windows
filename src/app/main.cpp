#include "core/Preferences.hpp"
#include "core/PrefsStore.hpp"
#include "core/Store.hpp"
#include "ui/MainWindow.hpp"

#include <objbase.h>
#include <windows.h>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR cmdLine, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(comHr)) {
        return 1;
    }

    const auto rootFolder = search::core::Store::folder();
    search::core::PrefsStore prefsStore(search::core::Store::file(L"prefs.json"));
    search::core::Preferences prefs(prefsStore, rootFolder);

    std::string initialUrl;
    if (cmdLine && *cmdLine) {
        std::wstring argW(cmdLine);
        while (!argW.empty() && (argW.front() == L' ' || argW.front() == L'"')) argW.erase(argW.begin());
        while (!argW.empty() && (argW.back() == L' ' || argW.back() == L'"')) argW.pop_back();
        if (!argW.empty()) {
            const int n = WideCharToMultiByte(CP_UTF8, 0, argW.data(), static_cast<int>(argW.size()),
                                              nullptr, 0, nullptr, nullptr);
            if (n > 0) {
                initialUrl.resize(static_cast<size_t>(n));
                WideCharToMultiByte(CP_UTF8, 0, argW.data(), static_cast<int>(argW.size()),
                                    initialUrl.data(), n, nullptr, nullptr);
            }
        }
    }

    search::ui::MainWindow window;
    if (!window.create(instance, nCmdShow, &prefs, initialUrl)) {
        CoUninitialize();
        return 1;
    }

    const HWND hwnd = window.hwnd();
    prefs.followFile([hwnd](std::function<void()>) {
        if (hwnd && IsWindow(hwnd)) {
            PostMessageW(hwnd, search::ui::MainWindow::kMsgFollowReload, 0, 0);
        }
    });

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    prefs.stopFollowing();
    prefsStore.flush();
    search::core::Disk::drain();
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}
