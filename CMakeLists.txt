cmake_minimum_required(VERSION 3.24)
project(SearchBrowserWindows VERSION 1.0.22 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SEARCH_ENABLE_TESTS "Build search_core unit tests" ON)
option(SEARCH_FETCH_DEPS "Allow FetchContent for missing nlohmann_json / GTest" ON)

# ---------------------------------------------------------------------------
# Dependencies: nlohmann_json (optional offline header or FetchContent)
# ---------------------------------------------------------------------------
find_package(nlohmann_json CONFIG QUIET)
if(NOT nlohmann_json_FOUND AND SEARCH_FETCH_DEPS)
    include(FetchContent)
    FetchContent_Declare(
        nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()

# WebView2 SDK (downloaded by scripts/download-deps.ps1 into deps/webview2 or via vcpkg)
set(SEARCH_WEBVIEW2_DIR "${CMAKE_CURRENT_SOURCE_DIR}/deps/webview2" CACHE PATH "Path to unpacked WebView2 NuGet package")
set(SEARCH_HAS_WEBVIEW2 OFF)
if(EXISTS "${SEARCH_WEBVIEW2_DIR}/build/native/include/WebView2.h")
    set(SEARCH_HAS_WEBVIEW2 ON)
    message(STATUS "WebView2 SDK found at ${SEARCH_WEBVIEW2_DIR}")
else()
    message(WARNING "WebView2 SDK not found in ${SEARCH_WEBVIEW2_DIR}. Run scripts/download-deps.ps1; building stub host until available.")
endif()

# ---------------------------------------------------------------------------
# Pure C++20 Core Library (models, design tokens, OKLab, spring physics, settings)
# ---------------------------------------------------------------------------
add_library(search_core STATIC
    src/core/Address.cpp
    src/core/AddressCommands.cpp
    src/core/Archive.cpp
    src/core/AtRest.cpp
    src/core/Bookmarks.cpp
    src/core/Engine.cpp
    src/core/Feed.cpp
    src/core/FileWatcher.cpp
    src/core/Fuzzy.cpp
    src/core/History.cpp
    src/core/HomeTheme.cpp
    src/core/InstallState.cpp
    src/core/InternalPages.cpp
    src/core/Motion.cpp
    src/core/PinFolders.cpp
    src/core/Pins.cpp
    src/core/PinTree.cpp
    src/core/Preferences.cpp
    src/core/PrefsStore.cpp
    src/core/SettingsIndex.cpp
    src/core/Store.cpp
    src/core/TabChromeState.cpp
    src/core/TabSessionCodec.cpp
    src/core/TabSwitcher.cpp
)
target_include_directories(search_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(search_core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
if(WIN32)
    target_link_libraries(search_core PUBLIC shell32 ole32 advapi32 winhttp shlwapi)
endif()
if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(search_core PUBLIC nlohmann_json::nlohmann_json)
    target_compile_definitions(search_core PUBLIC SEARCH_HAS_NLOHMANN_JSON=1)
endif()

if(MSVC)
    target_compile_options(search_core PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
else()
    target_compile_options(search_core PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# ---------------------------------------------------------------------------
# UI Logic & Window Helpers Library (shared between Search app and G2Tests)
# ---------------------------------------------------------------------------
add_library(search_ui_base STATIC
    src/ui/CaptionButtons.cpp
    src/ui/FullScreenController.cpp
    src/ui/GlassBackdrop.cpp
    src/ui/PopoverSide.cpp
    src/ui/ScrollbarsPolicy.cpp
    src/ui/SidebarFold.cpp
    src/ui/TabChromeLayout.cpp
    src/ui/TabHighlight.cpp
    src/ui/WindowFrame.cpp
    src/ui/WindowTitle.cpp
)
target_link_libraries(search_ui_base PUBLIC search_core)
if(WIN32)
    target_link_libraries(search_ui_base PUBLIC user32 dwmapi)
endif()
if(MSVC)
    target_compile_options(search_ui_base PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
else()
    target_compile_options(search_ui_base PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# ---------------------------------------------------------------------------
# Tab Engine & WebView2 Lifecycle Library (G3+)
# ---------------------------------------------------------------------------
add_library(search_engine STATIC
    src/engine/DNSRetry.cpp
    src/engine/FaviconStore.cpp
    src/engine/FeedXmlReader.cpp
    src/engine/LiveFolders.cpp
    src/engine/LoadTurns.cpp
    src/engine/OmniboxController.cpp
    src/engine/PlayerController.cpp
    src/engine/ProcessWatchdog.cpp
    src/engine/SleepScheduler.cpp
    src/engine/Tab.cpp
    src/engine/TabChromeController.cpp
    src/engine/TabManager.cpp
    src/engine/WebViewHost.cpp
    src/ui/ArchiveView.cpp
    src/ui/AtRestLine.cpp
    src/ui/BookmarksBar.cpp
    src/ui/HomeView.cpp
    src/ui/InternalPageView.cpp
    src/ui/OmniboxOverlay.cpp
    src/ui/PageStage.cpp
    src/ui/PinOverlays.cpp
    src/ui/PlayerView.cpp
    src/ui/SidebarView.cpp
    src/ui/TabChromeMenus.cpp
    src/ui/TabGroupView.cpp
    src/ui/TabStripView.cpp
    src/ui/TabSwitcherView.cpp
    src/ui/TextFieldKit.cpp
)
target_link_libraries(search_engine PUBLIC search_core search_ui_base)
if(WIN32)
    target_link_libraries(search_engine PUBLIC iphlpapi ws2_32 ole32 shlwapi xmllite d2d1 dwrite windowscodecs bcrypt winhttp)
    if(SEARCH_HAS_WEBVIEW2)
        target_compile_definitions(search_engine PUBLIC SEARCH_HAS_WEBVIEW2=1)
        target_include_directories(search_engine PUBLIC "${SEARCH_WEBVIEW2_DIR}/build/native/include")
        if(CMAKE_SIZEOF_VOID_P EQUAL 8)
            set(WV2_ARCH "x64")
        else()
            set(WV2_ARCH "x86")
        endif()
        target_link_libraries(search_engine PUBLIC "${SEARCH_WEBVIEW2_DIR}/build/native/${WV2_ARCH}/WebView2LoaderStatic.lib")
    endif()
endif()
if(MSVC)
    target_compile_options(search_engine PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
else()
    target_compile_options(search_engine PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# ---------------------------------------------------------------------------
# Windows App Executable (Win32 + DirectComposition + Direct2D + WebView2)
# ---------------------------------------------------------------------------
if(WIN32)
    add_executable(Search WIN32
        src/app/main.cpp
        src/app/app.manifest
        src/ui/MainWindow.cpp
    )
    target_link_libraries(Search PRIVATE
        search_core
        search_ui_base
        search_engine
        d3d11
        dxgi
        dcomp
        d2d1
        dwrite
        dwmapi
        uxtheme
        shlwapi
        shell32
        crypt32
        comdlg32
        ole32
        user32
        gdi32
    )

    if(MSVC)
        target_compile_options(Search PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
        if(CMAKE_BUILD_TYPE STREQUAL "Release")
            target_compile_options(Search PRIVATE /O2 /GL)
            target_link_options(Search PRIVATE /LTCG /OPT:REF /OPT:ICF)
        endif()
    else()
        target_compile_options(Search PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
endif()

# ---------------------------------------------------------------------------
# Unit Tests
# ---------------------------------------------------------------------------
if(SEARCH_ENABLE_TESTS)
    enable_testing()
    add_executable(search_core_tests tests/CoreTests.cpp)
    target_link_libraries(search_core_tests PRIVATE search_core)
    if(MSVC)
        target_compile_options(search_core_tests PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
    else()
        target_compile_options(search_core_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME CoreTests COMMAND search_core_tests)

    add_executable(g1_tests tests/G1Tests.cpp)
    target_link_libraries(g1_tests PRIVATE search_core)
    if(MSVC)
        target_compile_options(g1_tests PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
    else()
        target_compile_options(g1_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME G1Tests COMMAND g1_tests)

    add_executable(g2_tests tests/G2Tests.cpp)
    target_link_libraries(g2_tests PRIVATE search_core search_ui_base)
    if(MSVC)
        target_compile_options(g2_tests PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
    else()
        target_compile_options(g2_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME G2Tests COMMAND g2_tests)

    add_executable(g3_tests tests/G3Tests.cpp)
    target_link_libraries(g3_tests PRIVATE search_core search_engine)
    if(MSVC)
        target_compile_options(g3_tests PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
    else()
        target_compile_options(g3_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME G3Tests COMMAND g3_tests)

    add_executable(g4_tests tests/G4Tests.cpp)
    target_link_libraries(g4_tests PRIVATE search_core search_engine)
    if(MSVC)
        target_compile_options(g4_tests PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
    else()
        target_compile_options(g4_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME G4Tests COMMAND g4_tests)

    add_executable(g5_tests tests/G5Tests.cpp)
    target_link_libraries(g5_tests PRIVATE search_core search_engine)
    if(MSVC)
        target_compile_options(g5_tests PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
    else()
        target_compile_options(g5_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME G5Tests COMMAND g5_tests)
endif()
